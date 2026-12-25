// Émulation d'IOS au niveau des requêtes IPC (__ios_Ipc2) :
// /dev/fs + fichiers NAND (dossier hôte), /dev/es, /dev/stm/*, /dev/di (disque virtuel).
#include <direct.h>
#include <sys/stat.h>
#include <windows.h>
#include <cctype>
#include <cstdint>
#include <filesystem>
#include <set>
uint64_t g_dvd_reads = 0;  // lectures disque (diagnostic des ralentissements)

#include <map>
#include <memory>
#include <string>
#include <vector>

#include "events.h"
#include "hle.h"
#include "settings.h"
#include "vdisc.h"

// diagnostic : OPUC_NAND_ROOT=<dossier> pour travailler sur une copie des sauvegardes
std::string g_nand_root = getenv("OPUC_NAND_ROOT") ? getenv("OPUC_NAND_ROOT") : "nand";
static constexpr int32_t HOLD = INT32_MIN;  // pas de réponse (requête en attente)

enum { IOS_OPEN = 1, IOS_CLOSE, IOS_READ, IOS_WRITE, IOS_SEEK, IOS_IOCTL, IOS_IOCTLV };
enum { FS_EINVAL = -101, FS_EACCESS = -102, FS_EEXIST = -105, FS_ENOENT = -106 };

static inline uint32_t virt(uint32_t phys) { return phys ? phys + 0x80000000u : 0; }
static inline uint8_t* gptr(uint32_t phys) { return g_base + virt(phys); }

struct IoctlvArg {
    uint32_t addr, len;  // adresse virtuelle
};

struct Device {
    std::string name;
    virtual ~Device() = default;
    virtual int32_t read(uint32_t, uint32_t) { return -4; }
    virtual int32_t write(uint32_t, uint32_t) { return -4; }
    virtual int32_t seek(int32_t, int32_t) { return -4; }
    virtual int32_t ioctl(uint32_t cmd, uint32_t in, uint32_t in_len, uint32_t out, uint32_t out_len) {
        fprintf(stderr, "[ios] %s : ioctl 0x%X non géré\n", name.c_str(), cmd);
        return -4;
    }
    virtual int32_t ioctlv(uint32_t cmd, std::vector<IoctlvArg>& in, std::vector<IoctlvArg>& io) {
        fprintf(stderr, "[ios] %s : ioctlv 0x%X non géré (%zu in, %zu io)\n", name.c_str(), cmd, in.size(),
                io.size());
        return -4;
    }
};

// ---- NAND ---------------------------------------------------------------------
// Dossiers de titre d'autres jeux ailleurs sur l'hôte (launcher : un NAND par épisode) :
// OPUC_NAND_LINK="524f5550=<racine>/ROUPAF/nand;..." -> /title/00010000/524f5550/... lu dans ce NAND
// (UC2 importe la sauvegarde d'UC1 au début d'une nouvelle partie).
static std::map<std::string, std::string>& nand_links() {
    static std::map<std::string, std::string> links = [] {
        std::map<std::string, std::string> m;
        const char* e = getenv("OPUC_NAND_LINK");
        std::string s = e ? e : "";
        size_t i = 0;
        while (i < s.size()) {
            size_t j = s.find(';', i);
            if (j == std::string::npos) j = s.size();
            std::string item = s.substr(i, j - i);
            size_t eq = item.find('=');
            if (eq == 8) {
                std::string id = item.substr(0, 8);
                for (auto& c : id) c = (char)tolower((unsigned char)c);
                m[id] = item.substr(9);
                fprintf(stderr, "[ios] NAND : titre %s -> %s\n", id.c_str(), m[id].c_str());
            }
            i = j + 1;
        }
        return m;
    }();
    return links;
}

static std::string host_path(const std::string& p) {
    static const std::string pre = "/title/00010000/";
    if (p.size() >= pre.size() + 8 && p.compare(0, pre.size(), pre) == 0) {
        std::string id = p.substr(pre.size(), 8);
        for (auto& c : id) c = (char)tolower((unsigned char)c);
        auto& links = nand_links();
        auto it = links.find(id);
        if (it != links.end() && (p.size() == pre.size() + 8 || p[pre.size() + 8] == '/')) return it->second + p;
    }
    return g_nand_root + p;
}

std::string nand_host_path(const std::string& p) { return host_path(p); }

static void mkdirs(const std::string& path) {
    for (size_t i = 1; i <= path.size(); i++)
        if (i == path.size() || path[i] == '/') _mkdir(path.substr(0, i).c_str());
}

// SYSCONF synthétique (réglages console)
// Langue de la console (SC_LANG_*) : réglage « language » (opuc.ini / OPUC_LANG)
static uint8_t sc_language() {
    static const struct { const char* code; uint8_t sc; } langs[] = {
        {"en", 1}, {"de", 2}, {"fr", 3}, {"es", 4}, {"it", 5}};
    for (auto& e : langs)
        if (g_settings.language == e.code) return e.sc;
    return 1;
}

static std::vector<uint8_t> make_sysconf() {
    struct Item { std::string name; int type; std::vector<uint8_t> data; };
    auto b = [](uint8_t v) { return std::vector<uint8_t>{v}; };
    auto l = [](uint32_t v) { return std::vector<uint8_t>{(uint8_t)(v >> 24), (uint8_t)(v >> 16), (uint8_t)(v >> 8), (uint8_t)v}; };
    std::vector<Item> items = {
        {"IPL.LNG", 3, b(sc_language())},
        {"IPL.AR", 3, b(g_settings.widescreen ? 1 : 0)},  // 16:9 / 4:3
        {"IPL.PGS", 3, b(1)},    // progressif
        {"IPL.E60", 3, b(1)},    // 60 Hz autorisé
        {"IPL.SND", 3, b(1)},    // stéréo
        {"IPL.SSV", 3, b(0)},
        {"IPL.CB", 5, l(0)},
        {"IPL.UPT", 3, b(2)},
        {"IPL.EULA", 7, b(1)},
        {"IPL.CD", 7, b(1)},
        {"IPL.CD2", 7, b(1)},
        {"IPL.IDL", 2, {0, 1}},
        {"IPL.NIK", 2, std::vector<uint8_t>(0x16, 0)},
        {"IPL.PC", 2, std::vector<uint8_t>(0x4A, 0)},
        {"IPL.SADR", 1, std::vector<uint8_t>(0x1007, 0)},
        {"BT.BAR", 3, b(0)},
        {"BT.SENS", 5, l(3)},
        {"BT.SPKV", 3, b(0x58)},
        {"BT.MOT", 3, b(1)},
        {"BT.DINF", 1, std::vector<uint8_t>(0x461, 0)},
        {"BT.CDIF", 1, std::vector<uint8_t>(0x205, 0)},
        {"NET.CTPC", 5, l(0)},
        {"NET.WCFG", 5, l(0)},
        {"DEV.BTM", 3, b(0)},
    };
    items[14].data[0] = 0x4E;  // pays (France)
    std::vector<uint8_t> f(0x4000, 0);
    memcpy(&f[0], "SCv0", 4);
    uint16_t n = (uint16_t)items.size();
    f[4] = n >> 8; f[5] = n & 0xFF;
    uint32_t pos = 6 + 2 * (n + 1);
    for (int i = 0; i < n; i++) {
        f[6 + 2 * i] = pos >> 8; f[7 + 2 * i] = pos & 0xFF;
        auto& it = items[i];
        f[pos++] = (uint8_t)((it.type << 5) | (it.name.size() - 1));
        memcpy(&f[pos], it.name.data(), it.name.size());
        pos += (uint32_t)it.name.size();
        if (it.type == 1) {  // BIGARRAY : longueur-1 sur 16 bits
            uint16_t L = (uint16_t)(it.data.size() - 1);
            f[pos++] = L >> 8; f[pos++] = L & 0xFF;
        } else if (it.type == 2) {
            f[pos++] = (uint8_t)(it.data.size() - 1);
        }
        memcpy(&f[pos], it.data.data(), it.data.size());
        pos += (uint32_t)it.data.size();
    }
    f[6 + 2 * n] = pos >> 8; f[7 + 2 * n] = pos & 0xFF;
    memcpy(&f[0x3FFC], "SCed", 4);
    return f;
}

void nand_init() {
    mkdirs(host_path("/shared2/sys"));
    mkdirs(host_path("/tmp"));
    {  // IOS vide /tmp au démarrage : un fichier temporaire de sauvegarde resté là (jeu fermé
       // pendant une écriture) fait échouer sa recréation (EEXIST) et le jeu attend sans fin
       // après l'écran de la Wiimote. Seul /tmp/sys (écritures de sauvegarde) est vidé : les
       // copies de fichiers du disque (*.aar, *.brstm) sont gardées.
        std::error_code ec;
        std::filesystem::remove_all(std::filesystem::u8path(host_path("/tmp/sys")), ec);
    }
    {  // dossier de sauvegarde du jeu (TitleID tiré du Game ID)
        char t[64];
        snprintf(t, sizeof t, "/title/00010000/%02x%02x%02x%02x/data", (uint8_t)g_game_id[0], (uint8_t)g_game_id[1],
                 (uint8_t)g_game_id[2], (uint8_t)g_game_id[3]);
        mkdirs(host_path(t));
    }
    std::string sc = host_path("/shared2/sys/SYSCONF");
    {  // régénéré à chaque lancement : la langue peut changer d'une partie à l'autre
        auto d = make_sysconf();
        FILE* f = fopen(sc.c_str(), "wb");
        fwrite(d.data(), 1, d.size(), f);
        fclose(f);
    }
}

// ---- diagnostic OPUC_WATCH_SAVE : qui lit le tampon d'un fichier de sauvegarde ----------
// Après la lecture de system.bin / userNN.bin, les pages du tampon invité deviennent
// inaccessibles ; chaque accès est journalisé (décalage dans le fichier + pile invitée)
// puis la page est réarmée après une instruction (pas à pas).
static uint8_t* g_watch_lo = nullptr;
static uint8_t* g_watch_hi = nullptr;
static uintptr_t g_watch_page = 0;
static int g_watch_logs = 0;
static FILE* g_watch_out = nullptr;
static LONG CALLBACK watch_veh(EXCEPTION_POINTERS* e) {
    const DWORD code = e->ExceptionRecord->ExceptionCode;
    if (code == EXCEPTION_ACCESS_VIOLATION && g_watch_lo) {
        uint8_t* a = (uint8_t*)e->ExceptionRecord->ExceptionInformation[1];
        const uintptr_t lo = (uintptr_t)g_watch_lo & ~(uintptr_t)0xFFF, hi = ((uintptr_t)g_watch_hi + 0xFFF) & ~(uintptr_t)0xFFF;
        if ((uintptr_t)a < lo || (uintptr_t)a >= hi) return EXCEPTION_CONTINUE_SEARCH;
        if (a >= g_watch_lo && a < g_watch_hi && g_watch_logs < 4000 && g_watch_out) {
            char line[160];
            int n = snprintf(line, sizeof line, "%c %05X", e->ExceptionRecord->ExceptionInformation[0] ? 'W' : 'R',
                             (unsigned)(a - g_watch_lo));
            if (g_cs)
                for (int i = g_cs->depth - 1, k = 0; i >= 0 && k < 6; i--, k++)
                    n += snprintf(line + n, sizeof line - n, " %08X", g_cs->addr[i]);
            static std::set<std::string> seen;  // une ligne par accès distinct
            if (seen.insert(line).second) {
                g_watch_logs++;
                fprintf(g_watch_out, "%s%c", line, 10);
                fflush(g_watch_out);
            }
        }
        DWORD old;
        g_watch_page = (uintptr_t)a & ~(uintptr_t)0xFFF;
        VirtualProtect((void*)g_watch_page, 0x1000, PAGE_READWRITE, &old);
        e->ContextRecord->EFlags |= 0x100;  // pas à pas
        return EXCEPTION_CONTINUE_EXECUTION;
    }
    if (code == EXCEPTION_SINGLE_STEP && g_watch_page) {
        DWORD old;
        if (g_watch_lo) VirtualProtect((void*)g_watch_page, 0x1000, PAGE_NOACCESS, &old);
        g_watch_page = 0;
        return EXCEPTION_CONTINUE_EXECUTION;
    }
    return EXCEPTION_CONTINUE_SEARCH;
}
static void watch_arm(const std::string& name, uint32_t buf, int32_t len) {
    static const char* want = getenv("OPUC_WATCH_SAVE");
    if (!want || len <= 0 || name.find(want) == std::string::npos) return;
    static bool once = false;
    if (once) return;
    once = true;
    AddVectoredExceptionHandler(1, watch_veh);
    g_watch_out = fopen("opuc_watch.txt", "w");
    fprintf(g_watch_out, "# %s tampon %08X taille %d%c", name.c_str(), buf, len, 10);
    g_watch_lo = g_base + buf;
    g_watch_hi = g_watch_lo + len;
    const uintptr_t lo = (uintptr_t)g_watch_lo & ~(uintptr_t)0xFFF, hi = ((uintptr_t)g_watch_hi + 0xFFF) & ~(uintptr_t)0xFFF;
    DWORD old;
    VirtualProtect((void*)lo, hi - lo, PAGE_NOACCESS, &old);
    fprintf(stderr, "[watch] %s : tampon %08X (%d octets) surveillé%c", name.c_str(), buf, len, 10);
}

// diagnostic : surveiller une zone quelconque de la mémoire invitée (appelé par OPUC_SCRIPT, ligne WATCH)
void watch_mem(uint32_t addr, int32_t len) {
    static bool once = false;
    if (once) return;
    once = true;
    AddVectoredExceptionHandler(1, watch_veh);
    g_watch_out = fopen("opuc_watch.txt", "w");
    fprintf(g_watch_out, "# zone %08X taille %d%c", addr, len, 10);
    g_watch_lo = g_base + addr;
    g_watch_hi = g_watch_lo + len;
    const uintptr_t lo = (uintptr_t)g_watch_lo & ~(uintptr_t)0xFFF, hi = ((uintptr_t)g_watch_hi + 0xFFF) & ~(uintptr_t)0xFFF;
    DWORD old;
    VirtualProtect((void*)lo, hi - lo, PAGE_NOACCESS, &old);
}

struct NandFile : Device {
    FILE* f = nullptr;
    int32_t read(uint32_t buf, uint32_t len) override {
        int32_t n = (int32_t)fread(g_base + buf, 1, len, f);
        watch_arm(name, buf, n);
        return n;
    }
    int32_t write(uint32_t buf, uint32_t len) override {
        int32_t n = (int32_t)fwrite(g_base + buf, 1, len, f);
        fflush(f);
        return n;
    }
    int32_t seek(int32_t where, int32_t whence) override {
        if (fseek(f, where, whence == 0 ? SEEK_SET : whence == 1 ? SEEK_CUR : SEEK_END)) return FS_EINVAL;
        return (int32_t)ftell(f);
    }
    int32_t ioctl(uint32_t cmd, uint32_t in, uint32_t in_len, uint32_t out, uint32_t out_len) override {
        if (cmd == 11) {  // GetFileStats
            long pos = ftell(f);
            fseek(f, 0, SEEK_END);
            long size = ftell(f);
            fseek(f, pos, SEEK_SET);
            mem_w32(out, (uint32_t)size);
            mem_w32(out + 4, (uint32_t)pos);
            return 0;
        }
        return Device::ioctl(cmd, in, in_len, out, out_len);
    }
    ~NandFile() override { if (f) fclose(f); }
};

struct FsDevice : Device {
    int32_t ioctl(uint32_t cmd, uint32_t in, uint32_t in_len, uint32_t out, uint32_t out_len) override {
        switch (cmd) {
        case 3: case 9: {  // CreateDir / CreateFile (attributs : path à +6)
            std::string p = mem_str(in + 6);
            std::string hp = host_path(p);
            struct stat st;
            if (stat(hp.c_str(), &st) == 0) return FS_EEXIST;
            if (cmd == 3) { _mkdir(hp.c_str()); return 0; }
            FILE* f = fopen(hp.c_str(), "wb");
            if (!f) return FS_ENOENT;
            fclose(f);
            return 0;
        }
        case 5: return 0;  // SetAttr
        case 6: {          // GetAttr
            std::string p = mem_str(in);
            struct stat st;
            if (stat(host_path(p).c_str(), &st) != 0) return FS_ENOENT;
            memset(g_base + out, 0, out_len);
            mem_w32(out, 0x1000);
            mem_w16(out + 4, 0x3031);
            strncpy(mem_str(out + 6), p.c_str(), 0x40);
            g_base[out + 0x46] = 3; g_base[out + 0x47] = 3; g_base[out + 0x48] = 3;
            return 0;
        }
        case 7: {  // Delete
            std::string hp = host_path(mem_str(in));
            if (remove(hp.c_str()) == 0 || _rmdir(hp.c_str()) == 0) return 0;
            return FS_ENOENT;
        }
        case 8: {  // Rename
            std::string a = host_path(mem_str(in)), b = host_path(mem_str(in + 0x40));
            remove(b.c_str());
            return rename(a.c_str(), b.c_str()) == 0 ? 0 : FS_ENOENT;
        }
        case 2:  // GetStats
            memset(g_base + out, 0, out_len);
            mem_w32(out, 0x4000);         // taille de cluster
            mem_w32(out + 4, 0x8000);     // clusters libres
            return 0;
        }
        return Device::ioctl(cmd, in, in_len, out, out_len);
    }
    int32_t ioctlv(uint32_t cmd, std::vector<IoctlvArg>& in, std::vector<IoctlvArg>& io) override {
        if (cmd == 12) {  // GetUsage
            if (io.size() >= 2) { mem_w32(io[0].addr, 1); mem_w32(io[1].addr, 1); }
            return 0;
        }
        if (cmd == 4) {  // ReadDir
            std::string p = mem_str(in[0].addr);
            std::string pat = host_path(p) + "/*";
            WIN32_FIND_DATAA fd;
            HANDLE h = FindFirstFileA(pat.c_str(), &fd);
            if (h == INVALID_HANDLE_VALUE) return FS_ENOENT;
            std::vector<std::string> names;
            do {
                if (strcmp(fd.cFileName, ".") && strcmp(fd.cFileName, "..")) names.push_back(fd.cFileName);
            } while (FindNextFileA(h, &fd));
            FindClose(h);
            if (in.size() >= 2 && io.size() >= 2) {  // liste des noms
                uint32_t max = mem_r32(in[1].addr), dst = io[0].addr, n = 0;
                for (auto& s : names) {
                    if (n >= max) break;
                    strcpy(mem_str(dst), s.c_str());
                    dst += (uint32_t)s.size() + 1;
                    n++;
                }
                mem_w32(io[1].addr, n);
            } else if (!io.empty()) {
                mem_w32(io[0].addr, (uint32_t)names.size());
            }
            return 0;
        }
        return Device::ioctlv(cmd, in, io);
    }
};

// ---- ES ----------------------------------------------------------------------
// TitleID du disque : 00010000 + les 4 premiers caractères du Game ID (ROUP, RIUP…)
static const uint64_t TITLE_ID = 0x0001000000000000ull | ((uint64_t)(uint8_t)g_game_id[0] << 24) |
                                 ((uint64_t)(uint8_t)g_game_id[1] << 16) | ((uint64_t)(uint8_t)g_game_id[2] << 8) |
                                 (uint8_t)g_game_id[3];

struct EsDevice : Device {
    int32_t ioctlv(uint32_t cmd, std::vector<IoctlvArg>& in, std::vector<IoctlvArg>& io) override {
        switch (cmd) {
        case 0x20:  // GetTitleID
            mem_w32(io[0].addr, (uint32_t)(TITLE_ID >> 32));
            mem_w32(io[0].addr + 4, (uint32_t)TITLE_ID);
            return 0;
        case 0x1D: {  // GetDataDir
            uint64_t tid = ((uint64_t)mem_r32(in[0].addr) << 32) | mem_r32(in[0].addr + 4);
            snprintf(mem_str(io[0].addr), io[0].len, "/title/%08x/%08x/data", (uint32_t)(tid >> 32), (uint32_t)tid);
            return 0;
        }
        }
        return Device::ioctlv(cmd, in, io);
    }
};

// ---- STM (alimentation / bouton reset) ----------------------------------------
struct StmDevice : Device {
    bool eventhook;
    explicit StmDevice(bool e) : eventhook(e) {}
    int32_t ioctl(uint32_t cmd, uint32_t, uint32_t, uint32_t out, uint32_t out_len) override {
        if (eventhook && cmd == 0x1000) return HOLD;  // attend un événement (bouton power…)
        if (out && out_len) memset(g_base + out, 0, out_len);
        return 0;
    }
};

// ---- DI (lecteur DVD) ---------------------------------------------------------
struct DiDevice : Device {
    int32_t ioctl(uint32_t cmd, uint32_t in, uint32_t in_len, uint32_t out, uint32_t out_len) override {
        uint32_t c = in ? g_base[in] : cmd;
        switch (c) {
        case 0x12:  // Inquiry
            memset(g_base + out, 0, out_len);
            mem_w32(out, 0x00000002);
            mem_w32(out + 4, 0x20060526);
            return 1;
        case 0x70:  // ReadDiskID
            vdisc_read(0, out_len < 0x20 ? out_len : 0x20, g_base + out);
            return 1;
        case 0x71: {  // Read (len, offset>>2)
            uint32_t len = mem_r32(in + 4);
            uint64_t off = (uint64_t)mem_r32(in + 8) << 2;
            const char* f = vdisc_read(off, len, g_base + out);
            static bool trace = getenv("OPUC_TRACE_DVD") != nullptr;
            uint64_t vi_count();
            extern uint64_t g_dvd_reads;
            g_dvd_reads++;
            if (trace) fprintf(stderr, "[dvd] t=%.2f vi=%llu lecture 0x%09llX +0x%X -> %08X (%s)\n", GetTickCount64() / 1000.0, (unsigned long long)vi_count(),
                               (unsigned long long)off, len, out, f ? f : "?");
            return 1;
        }
        case 0x7A:  // GetCoverRegister
        case 0x88:  // GetStatusRegister
        case 0x86:  // ClearCoverInterrupt
        case 0x8E:  // EnableDVDVideo / SetSpinupFlag
        case 0x8C:  // ClosePartition
        case 0xE3:  // StopMotor
        case 0xE4:  // AudioBufferConfig
        case 0x8D:  // UnencryptedRead (zone non chiffrée)
        case 0x96:  // Reset
        case 0x8A:  // Reset (variante)
            if (out && out_len) memset(g_base + out, 0, out_len);
            return 1;
        case 0xE0:  // RequestError
            if (out && out_len) memset(g_base + out, 0, out_len);
            return 1;
        }
        fprintf(stderr, "[ios] /dev/di : commande 0x%02X non gérée\n", c);
        if (out && out_len) memset(g_base + out, 0, out_len);
        return 1;
    }
    int32_t ioctlv(uint32_t cmd, std::vector<IoctlvArg>& in, std::vector<IoctlvArg>& io) override {
        uint32_t c = in.empty() ? cmd : g_base[in[0].addr];
        if (c == 0x8B) {  // OpenPartition : renvoie un TMD vide
            for (auto& a : io) memset(g_base + a.addr, 0, a.len);
            return 1;
        }
        fprintf(stderr, "[ios] /dev/di : ioctlv 0x%02X non géré\n", c);
        for (auto& a : io) memset(g_base + a.addr, 0, a.len);
        return 1;
    }
};

// ---- table des descripteurs ----------------------------------------------------
static std::map<int32_t, std::unique_ptr<Device>> g_fds;
static const bool g_trace_fs = getenv("OPUC_TRACE_FS") != nullptr;  // diagnostic : appels /dev/fs et /dev/es
static int32_t g_next_fd = 3;

static int32_t ios_open(const std::string& path, uint32_t mode) {
    std::unique_ptr<Device> d;
    if (path == "/dev/fs") d = std::make_unique<FsDevice>();
    else if (path == "/dev/es") d = std::make_unique<EsDevice>();
    else if (path == "/dev/stm/immediate") d = std::make_unique<StmDevice>(false);
    else if (path == "/dev/stm/eventhook") d = std::make_unique<StmDevice>(true);
    else if (path == "/dev/di") d = std::make_unique<DiDevice>();
    else if (path.rfind("/dev/", 0) == 0) {
        fprintf(stderr, "[ios] open %s : périphérique absent\n", path.c_str());
        return -6;
    } else {
        std::string hp = host_path(path);
        FILE* f = fopen(hp.c_str(), (mode & 2) ? "r+b" : "rb");
        if (!f) {
            fprintf(stderr, "[ios] open %s : introuvable\n", path.c_str());
            return FS_ENOENT;
        }
        auto nf = std::make_unique<NandFile>();
        nf->f = f;
        d = std::move(nf);
    }
    d->name = path;
    int32_t fd = g_next_fd++;
    fprintf(stderr, "[ios] open %s -> %d\n", path.c_str(), fd);
    g_fds[fd] = std::move(d);
    return fd;
}

static int32_t ios_process(uint32_t req) {
    uint32_t cmd = mem_r32(req), fd = mem_r32(req + 8);
    uint32_t a0 = mem_r32(req + 0xC), a1 = mem_r32(req + 0x10), a2 = mem_r32(req + 0x14),
             a3 = mem_r32(req + 0x18), a4 = mem_r32(req + 0x1C);
    if (cmd == IOS_OPEN) return ios_open(mem_str(virt(a0)), a1);
    auto it = g_fds.find((int32_t)fd);
    if (it == g_fds.end()) return -4;
    Device& d = *it->second;
    switch (cmd) {
    case IOS_CLOSE: g_fds.erase(it); return 0;
    case IOS_READ: return d.read(virt(a0), a1);
    case IOS_WRITE: return d.write(virt(a0), a1);
    case IOS_SEEK: return d.seek((int32_t)a0, (int32_t)a1);
    case IOS_IOCTL: {
        int32_t r = d.ioctl(a0, virt(a1), a2, virt(a3), a4);
        if (g_trace_fs && d.name == "/dev/fs")
            fprintf(stderr, "[fs] ioctl %u « %s » -> %d\n", a0, a2 ? mem_str(virt(a1)) : "", r);
        return r;
    }
    case IOS_IOCTLV: {
        std::vector<IoctlvArg> in, io;
        uint32_t argv = virt(a3);
        for (uint32_t i = 0; i < a1 + a2; i++) {
            IoctlvArg arg{virt(mem_r32(argv + i * 8)), mem_r32(argv + i * 8 + 4)};
            (i < a1 ? in : io).push_back(arg);
        }
        int32_t r = d.ioctlv(a0, in, io);
        if (g_trace_fs && (d.name == "/dev/fs" || d.name == "/dev/es")) {
            fprintf(stderr, "[fs] %s ioctlv %u « %s » -> %d", d.name.c_str(), a0, !in.empty() && in[0].len ? mem_str(in[0].addr) : "", r);
            for (auto& o : io) if (o.len >= 4) fprintf(stderr, " [%08X]", mem_r32(o.addr));
            fprintf(stderr, "\n");
        }
        return r;
    }
    }
    return -4;
}

static void free_req(PPCContext& ctx, uint32_t req) {
    uint8_t* base = g_base;
    uint32_t r3 = ctx.r[3], r4 = ctx.r[4];
    ctx.r[3] = mem_r32(game_addr("IPC_HEAP_HID"));  // hid (tas IPC)
    ctx.r[4] = req;
    ppc_iosFree(ctx, base);
    ctx.r[3] = r3;
    ctx.r[4] = r4;
}

// __ios_Ipc2(req, async) : traitement immédiat côté hôte
HLE(__ios_Ipc2) {
    uint32_t req = ctx.r[3], async = ctx.r[4];
    if (!req) { ctx.r[3] = (uint32_t)-4; return; }
    int32_t res = ios_process(req);
    if (res == HOLD) {
        if (!async) { fprintf(stderr, "[ios] requête synchrone bloquante\n"); dump_callstack(); exit(7); }
        ctx.r[3] = 0;
        return;
    }
    mem_w32(req + 4, (uint32_t)res);
    if (!async) {
        free_req(ctx, req);
        ctx.r[3] = (uint32_t)res;
        return;
    }
    uint32_t cb = mem_r32(req + 0x20), usr = mem_r32(req + 0x24);
    events_post([req, cb, usr, res](PPCContext& c) {
        if (cb) {
            c.r[3] = (uint32_t)res;
            c.r[4] = usr;
            guest_call(c, cb);
        }
        free_req(c, req);
    });
    ctx.r[3] = 0;
}

