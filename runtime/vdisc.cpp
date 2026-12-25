// Disque virtuel : reconstitue l'espace d'adresses de la partition de données
// Wii à partir des fichiers extraits par dtk (sys/*, files/*) et de la FST.
#include "vdisc.h"

#include <algorithm>
#include <cstdio>
#include <string>
#include <vector>

struct Extent {
    uint64_t off, size;
    std::string path;
};
static std::vector<Extent> g_ext;  // trié par offset

static uint32_t be32(const uint8_t* p) { return (p[0] << 24) | (p[1] << 16) | (p[2] << 8) | p[3]; }

static std::vector<uint8_t> slurp(const std::string& p) {
    std::vector<uint8_t> d;
    FILE* f = fopen(p.c_str(), "rb");
    if (!f) return d;
    fseek(f, 0, SEEK_END);
    d.resize(ftell(f));
    fseek(f, 0, SEEK_SET);
    fread(d.data(), 1, d.size(), f);
    fclose(f);
    return d;
}

static uint64_t file_size(const std::string& p) {
    FILE* f = fopen(p.c_str(), "rb");
    if (!f) return 0;
    _fseeki64(f, 0, SEEK_END);
    uint64_t s = _ftelli64(f);
    fclose(f);
    return s;
}

std::string g_disc_root;  // dossier du jeu extrait (lu aussi par test_items.cpp)
bool vdisc_init(const std::string& root) {
    g_disc_root = root;
    auto boot = slurp(root + "/sys/boot.bin");
    auto fst = slurp(root + "/sys/fst.bin");
    if (boot.size() < 0x440 || fst.empty()) return false;
    uint64_t dol_off = (uint64_t)be32(&boot[0x420]) << 2;
    uint64_t fst_off = (uint64_t)be32(&boot[0x424]) << 2;
    auto add = [](uint64_t off, const std::string& p) { g_ext.push_back({off, file_size(p), p}); };
    add(0, root + "/sys/boot.bin");
    add(0x440, root + "/sys/bi2.bin");
    add(0x2440, root + "/sys/apploader.img");
    add(dol_off, root + "/sys/main.dol");
    add(fst_off, root + "/sys/fst.bin");

    uint32_t count = be32(&fst[8]);
    const char* names = (const char*)&fst[count * 12];
    // parcours : pile de (fin_de_dossier, chemin)
    std::vector<std::pair<uint32_t, std::string>> dirs = {{count, root + "/files"}};
    for (uint32_t i = 1; i < count; i++) {
        while (!dirs.empty() && i >= dirs.back().first) dirs.pop_back();
        const uint8_t* e = &fst[i * 12];
        bool is_dir = e[0] != 0;
        std::string name = names + (be32(e) & 0x00FFFFFF);
        std::string path = dirs.back().second + "/" + name;
        if (is_dir) {
            dirs.push_back({be32(e + 8), path});
        } else {
            g_ext.push_back({(uint64_t)be32(e + 4) << 2, be32(e + 8), path});
        }
    }
    std::sort(g_ext.begin(), g_ext.end(), [](const Extent& a, const Extent& b) { return a.off < b.off; });
    fprintf(stderr, "[disque] %zu fichiers mappés\n", g_ext.size());
    return true;
}

// Cache d'un fichier ouvert (lectures souvent séquentielles)
static FILE* g_cf = nullptr;
static std::string g_cpath;

const char* vdisc_read(uint64_t off, uint32_t len, uint8_t* dst) {
    memset(dst, 0, len);
    auto it = std::upper_bound(g_ext.begin(), g_ext.end(), off,
                               [](uint64_t o, const Extent& e) { return o < e.off; });
    if (it != g_ext.begin()) --it;
    const char* first = nullptr;
    for (; it != g_ext.end() && it->off < off + len; ++it) {
        uint64_t a = std::max(off, it->off), b = std::min(off + len, it->off + it->size);
        if (a >= b) continue;
        if (g_cpath != it->path) {
            if (g_cf) fclose(g_cf);
            g_cf = fopen(it->path.c_str(), "rb");
            g_cpath = it->path;
        }
        if (!g_cf) continue;
        _fseeki64(g_cf, (int64_t)(a - it->off), SEEK_SET);
        fread(dst + (a - off), 1, (size_t)(b - a), g_cf);
        if (!first) first = it->path.c_str() + it->path.find("/files/") + 1;
    }
    return first;
}
