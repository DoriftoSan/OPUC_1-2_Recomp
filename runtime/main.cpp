// Point d'entrée hôte : charge main.dol et les données de boot dans la
// mémoire invitée, puis exécute __start recompilé.
#include <windows.h>
#include <dbghelp.h>

#include <cstdio>
#include <csignal>
#include <cstdlib>
#include <string>
#include <vector>

#include "memory.h"
#include "ppc_context.h"
#include "settings.h"

static PPCCallStack g_main_cs;
PPCCallStack* g_cs = &g_main_cs;
static PPCContext* g_main_ctx;
static std::string g_root;  // .../orig/<Game ID>

// ---- table des fonctions ----------------------------------------------------
static constexpr uint32_t CODE_LO = 0x80000000u, CODE_HI = 0x80600000u;
static PPCFunc** g_table;

static void build_table() {
    g_table = (PPCFunc**)calloc((CODE_HI - CODE_LO) / 4, sizeof(PPCFunc*));
    size_t n = 0;
    for (const PPCFuncMapping* m = g_ppc_funcs; m->fn; m++, n++) g_table[(m->addr - CODE_LO) / 4] = m->fn;
    printf("[boot] %zu fonctions recompilées\n", n);
}

PPCFunc* ppc_lookup(uint32_t addr) {
    if (addr < CODE_LO || addr >= CODE_HI || (addr & 3)) return nullptr;
    return g_table[(addr - CODE_LO) / 4];
}

uint32_t game_addr(const char* name) {
    for (const PPCGameAddr* g = g_game_addrs; g->name; g++)
        if (!strcmp(g->name, name)) return g->addr;
    fprintf(stderr, "[boot] adresse « %s » absente de config/%s/game.txt%c", name, g_game_id, 10);
    abort();
}

// Nom de l'épisode (fenêtre, dossier des réglages et des sauvegardes)
const char* game_title() {
    return !strcmp(g_game_id, "RIUPAF") ? "One Piece Unlimited Cruise 2" : "One Piece Unlimited Cruise 1";
}

const char* sym_name(uint32_t addr) {
    for (const PPCFuncMapping* m = g_ppc_funcs; m->fn; m++)
        if (m->addr == addr) return m->name;
    return "?";
}

void dump_callstack() {
    PPCCallStack* cs = g_cs;
    int d = cs->depth < 1024 ? cs->depth : 1024;
    fprintf(stderr, "  pile invitée (%d) :\n", cs->depth);
    for (int i = d - 1; i >= 0 && i >= d - 24; i--) fprintf(stderr, "    0x%08X %s\n", cs->addr[i], sym_name(cs->addr[i]));
}

static void dump_regs(PPCContext& ctx) {
    for (int i = 0; i < 32; i += 4)
        fprintf(stderr, "  r%-2d %08X  r%-2d %08X  r%-2d %08X  r%-2d %08X\n", i, ctx.r[i], i + 1, ctx.r[i + 1], i + 2,
                ctx.r[i + 2], i + 3, ctx.r[i + 3]);
    fprintf(stderr, "  lr %08X ctr %08X\n", ctx.lr, ctx.ctr);
}

void ppc_bad_call(PPCContext& ctx, uint32_t addr) {
    fprintf(stderr, "[cpu] appel indirect vers 0x%08X : pas de fonction recompilée\n", addr);
    dump_regs(ctx);
    void crash_report(EXCEPTION_POINTERS*, const char*);
    crash_report(nullptr, "appel vers du code non recompilé");  // piles + fichier mémoire (crash.cpp)
    fflush(stderr);
    TerminateProcess(GetCurrentProcess(), 2);  // pas d'atexit : le rapport est complet
    for (;;) Sleep(INFINITE);
}

[[noreturn]] void ppc_unimplemented(PPCContext& ctx, uint32_t pc, const char* what) {
    fprintf(stderr, "[cpu] non implémenté à 0x%08X : %s\n", pc, what);
    dump_regs(ctx);
    void crash_report(EXCEPTION_POINTERS*, const char*);
    crash_report(nullptr, "instruction non implémentée");  // piles + fichier mémoire (crash.cpp)
    fflush(stderr);
    TerminateProcess(GetCurrentProcess(), 3);  // pas d'atexit : le rapport est complet
    for (;;) Sleep(INFINITE);
}

void ppc_trap(PPCContext& ctx, uint32_t pc) {
    fprintf(stderr, "[cpu] trap à 0x%08X\n", pc);
    dump_callstack();
}

void ppc_syscall(PPCContext& ctx, uint8_t*, uint32_t pc) {
    (void)pc;  // sc : utilisé par le SDK pour invalider le cache d'instructions (sans objet ici)
}

// ---- registres spéciaux -----------------------------------------------------
static LARGE_INTEGER g_qpf, g_qpc0;
static uint64_t g_tb_offset;
static constexpr double TB_HZ = 243000000.0 / 4.0;

static bool g_tb_paused;
static LARGE_INTEGER g_pause_start;

uint64_t timebase() {
    LARGE_INTEGER now;
    if (g_tb_paused) now = g_pause_start;  // temps invité figé pendant le menu
    else QueryPerformanceCounter(&now);
    return (uint64_t)((double)(now.QuadPart - g_qpc0.QuadPart) * TB_HZ / (double)g_qpf.QuadPart) + g_tb_offset;
}

// Pause (menu F10) : à la reprise, l'origine est décalée de la durée de la pause
void timebase_set_paused(bool paused) {
    if (paused == g_tb_paused) return;
    if (paused) {
        QueryPerformanceCounter(&g_pause_start);
    } else {
        LARGE_INTEGER now;
        QueryPerformanceCounter(&now);
        g_qpc0.QuadPart += now.QuadPart - g_pause_start.QuadPart;
    }
    g_tb_paused = paused;
}

uint32_t ppc_mftb(PPCContext&, uint32_t spr) {
    uint64_t tb = timebase();
    return spr == 269 ? (uint32_t)(tb >> 32) : (uint32_t)tb;
}

uint32_t ppc_mfspr(PPCContext& ctx, uint32_t spr) {
    switch (spr) {
    case 268: case 269: return ppc_mftb(ctx, spr);
    case 22: return 0xFFFFFFFF;  // DEC
    default: return ctx.spr[spr & 1023];
    }
}

void ppc_mtspr(PPCContext& ctx, uint8_t* base, uint32_t spr, uint32_t v) {
    ctx.spr[spr & 1023] = v;
    if (spr == 923 && (v & 2)) {  // DMA_L : transfert cache verrouillé <-> RAM
        uint32_t u = ctx.spr[922];
        uint32_t mem = (u & ~31u) | 0x80000000u, lc = v & ~31u;  // adresse RAM physique
        uint32_t lines = ((u & 31) << 2) | ((v >> 2) & 3);
        if (!lines) lines = 128;
        if (v & 0x10) memcpy(PPC_MEM(lc), PPC_MEM(mem), lines * 32);
        else memcpy(PPC_MEM(mem), PPC_MEM(lc), lines * 32);
        ctx.spr[923] &= ~2u;
    }
}

void ppc_update_fpscr(PPCContext&) {}

// ---- fautes mémoire ---------------------------------------------------------
// Point de surveillance en écriture (--watch ADDR) : page en lecture seule,
// rapport à chaque écriture sur le mot surveillé, puis pas-à-pas pour reprotéger.
static uint32_t g_watch_addr;
static uint8_t* g_watch_page;
static bool g_watch_rearm;

static void watch_protect(bool on) {
    DWORD old;
    VirtualProtect(g_watch_page, 4096, on ? PAGE_READONLY : PAGE_READWRITE, &old);
}

static LONG CALLBACK veh(EXCEPTION_POINTERS* ep) {
    auto* er = ep->ExceptionRecord;
    if (er->ExceptionCode == EXCEPTION_SINGLE_STEP && g_watch_rearm) {
        g_watch_rearm = false;
        uint32_t v = mem_r32(g_watch_addr);
        fprintf(stderr, "[watch] 0x%08X = %08X\n", g_watch_addr, v);
        watch_protect(true);
        return EXCEPTION_CONTINUE_EXECUTION;
    }
    if (er->ExceptionCode != EXCEPTION_ACCESS_VIOLATION) {
        if (getenv("OPUC_LOGEXC"))
            fprintf(stderr, "[exc] code %08lX à %p\n", er->ExceptionCode, er->ExceptionAddress);
        return EXCEPTION_CONTINUE_SEARCH;
    }
    uint8_t* p = (uint8_t*)er->ExceptionInformation[1];
    bool gx_fifo_stray_write(uint8_t* p);
    if (er->ExceptionInformation[0] == 1 && gx_fifo_stray_write(p)) return EXCEPTION_CONTINUE_EXECUTION;
    if (g_watch_page && er->ExceptionInformation[0] == 1 && p >= g_watch_page && p < g_watch_page + 4096) {
        watch_protect(false);
        uint32_t ga = (uint32_t)(p - g_base);
        if (ga + 8 > g_watch_addr && ga < g_watch_addr + 4) {
            fprintf(stderr, "[watch] écriture à 0x%08X (avant : %08X)\n", ga, mem_r32(g_watch_addr));
            dump_callstack();
        }
        g_watch_rearm = true;
        ep->ContextRecord->EFlags |= 0x100;  // TF
        return EXCEPTION_CONTINUE_EXECUTION;
    }
    if (mem_is_guest(p))
        fprintf(stderr, "[mem] accès %s invalide à l'adresse invitée 0x%08X\n",
                er->ExceptionInformation[0] ? "en écriture" : "en lecture", (uint32_t)(p - g_base));
    if (mem_is_guest(p)) {
        // OPUC_DUMPMEM=ADDR:LEN -> vidage hexadécimal de la mémoire invitée
        if (const char* d = getenv("OPUC_DUMPMEM")) {
            uint32_t a = strtoul(d, nullptr, 16), len = 0x100;
            if (const char* c = strchr(d, ':')) len = strtoul(c + 1, nullptr, 16);
            for (uint32_t o = 0; o < len; o += 16) {
                fprintf(stderr, "  %08X:", a + o);
                for (int k = 0; k < 16; k += 4) fprintf(stderr, " %08X", mem_r32(a + o + k));
                fprintf(stderr, "\n");
            }
        }
    }
    else
    {
        HMODULE mod = nullptr;
        char name[MAX_PATH] = "?";
        GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           (LPCSTR)er->ExceptionAddress, &mod);
        if (mod) GetModuleFileNameA(mod, name, MAX_PATH);
        fprintf(stderr, "[mem] faute hôte à %p (rip = %s+0x%llx)\n", p, name,
                (unsigned long long)((uint8_t*)er->ExceptionAddress - (uint8_t*)mod));
        void* frames[32];
        USHORT n = RtlCaptureStackBackTrace(0, 32, frames, nullptr);
        for (USHORT i = 0; i < n; i++) {
            HMODULE m = nullptr;
            char mn[MAX_PATH] = "?";
            GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                               (LPCSTR)frames[i], &m);
            if (m) GetModuleFileNameA(m, mn, MAX_PATH);
            const char* b = strrchr(mn, '\\');
            fprintf(stderr, "    #%d %s+0x%llx\n", i, b ? b + 1 : mn,
                    (unsigned long long)((uint8_t*)frames[i] - (uint8_t*)m));
        }
    }
    if (g_main_ctx) dump_regs(*g_main_ctx);
    void crash_report(EXCEPTION_POINTERS*, const char*);
    crash_report(ep, "faute mémoire");  // résumé + fichier mémoire (crash.cpp)
    fflush(stderr);
    TerminateProcess(GetCurrentProcess(), 4);  // pas d'atexit : le rapport est complet
    for (;;) Sleep(INFINITE);
}

// ---- chargement -------------------------------------------------------------
static std::vector<uint8_t> read_file(const std::string& path) {
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) { fprintf(stderr, "impossible d'ouvrir %s\n", path.c_str()); exit(1); }
    fseek(f, 0, SEEK_END);
    std::vector<uint8_t> d(ftell(f));
    fseek(f, 0, SEEK_SET);
    fread(d.data(), 1, d.size(), f);
    fclose(f);
    return d;
}

static uint32_t be32(const uint8_t* p) { return (p[0] << 24) | (p[1] << 16) | (p[2] << 8) | p[3]; }

static uint32_t load_dol(const std::string& path) {
    auto d = read_file(path);
    // la plage BSS du header englobe .sdata/.sdata2 : effacer avant de charger
    uint32_t bss = be32(&d[0xD8]), bss_size = be32(&d[0xDC]);
    memset(g_base + bss, 0, bss_size);
    for (int i = 0; i < 18; i++) {
        uint32_t off = be32(&d[i * 4]), addr = be32(&d[0x48 + i * 4]), size = be32(&d[0x90 + i * 4]);
        if (size) memcpy(g_base + addr, &d[off], size);
    }
    return be32(&d[0xE0]);
}

// Globals bas de mémoire normalement posés par l'apploader / IOS.
static void init_lowmem() {
    auto boot = read_file(g_root + "/sys/boot.bin");
    memcpy(g_base + 0x80000000u, boot.data(), 0x20);  // ID disque
    mem_w32(0x80000020, 0x0D15EA5E);                  // magic boot
    mem_w32(0x80000024, 1);
    mem_w32(0x80000028, MEM1_SIZE);
    mem_w32(0x8000002C, 0x00000023);                  // Wii retail
    mem_w32(0x800000CC, 1);                           // PAL
    mem_w32(0x800000F0, MEM1_SIZE);
    mem_w32(0x800000F8, 243000000);                   // bus
    mem_w32(0x800000FC, 729000000);                   // CPU

    // FST en haut de MEM1
    auto fst = read_file(g_root + "/sys/fst.bin");
    uint32_t fst_addr = (0x81800000u - (uint32_t)fst.size() - 0x40) & ~31u;
    memcpy(g_base + fst_addr, fst.data(), fst.size());
    mem_w32(0x80000038, fst_addr);
    mem_w32(0x8000003C, (uint32_t)fst.size());
    mem_w32(0x80000030, 0);                           // ArenaLo (défini par le DOL)
    mem_w32(0x80000034, fst_addr);                    // ArenaHi

    // Infos Wii (0x80003100+)
    mem_w32(0x80003100, MEM1_SIZE);
    mem_w32(0x80003104, MEM1_SIZE);
    mem_w32(0x80003108, MEM1_SIZE);
    mem_w32(0x8000310C, 0);
    mem_w32(0x80003110, fst_addr);
    mem_w32(0x80003118, MEM2_SIZE);
    mem_w32(0x8000311C, MEM2_SIZE);
    mem_w32(0x80003120, 0x93400000);
    mem_w32(0x80003124, 0x90000800);                  // MEM2 arena lo
    mem_w32(0x80003128, 0x933E0000);                  // MEM2 arena hi
    mem_w32(0x80003130, 0x933E0000);                  // IPC lo
    mem_w32(0x80003134, 0x93400000);                  // IPC hi
    mem_w32(0x80003138, 0x00000011);                  // Hollywood
    mem_w32(0x80003140, 0x00240000 | 0x1F);           // IOS36 v31 (indicatif)
    mem_w32(0x80003188, 0x00240000 | 0x1F);
    mem_w16(0x800030E6, 0x8000);                      // console : Wii
    memcpy(g_base + 0x80003180, boot.data(), 4);      // game ID
}

// Pile hôte (diagnostic) : thread principal suspendu, ou thread courant
static HANDLE g_main_thread;
static void print_host_stack(CONTEXT c, HANDLE thread) {
    static bool sym_ok = (SymSetOptions(SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS | SYMOPT_LOAD_LINES),
                          SymInitialize(GetCurrentProcess(), nullptr, TRUE));
    if (!sym_ok) return;
    STACKFRAME64 sf{};
    sf.AddrPC.Offset = c.Rip; sf.AddrPC.Mode = AddrModeFlat;
    sf.AddrFrame.Offset = c.Rbp; sf.AddrFrame.Mode = AddrModeFlat;
    sf.AddrStack.Offset = c.Rsp; sf.AddrStack.Mode = AddrModeFlat;
    fprintf(stderr, "  pile hôte :\n");
    for (int i = 0; i < 32; i++) {
        if (!StackWalk64(IMAGE_FILE_MACHINE_AMD64, GetCurrentProcess(), thread, &sf, &c, nullptr,
                         SymFunctionTableAccess64, SymGetModuleBase64, nullptr) || !sf.AddrPC.Offset)
            break;
        char buf[sizeof(SYMBOL_INFO) + 256];
        auto* si = (SYMBOL_INFO*)buf;
        si->SizeOfStruct = sizeof(SYMBOL_INFO);
        si->MaxNameLen = 255;
        DWORD64 disp = 0;
        if (SymFromAddr(GetCurrentProcess(), sf.AddrPC.Offset, &disp, si))
            fprintf(stderr, "    #%d %s+0x%llx\n", i, si->Name, (unsigned long long)disp);
        else
            fprintf(stderr, "    #%d %p\n", i, (void*)sf.AddrPC.Offset);
    }
}

static void dump_host_stack() {
    if (SuspendThread(g_main_thread) == (DWORD)-1) return;
    CONTEXT c{};
    c.ContextFlags = CONTEXT_FULL;
    GetThreadContext(g_main_thread, &c);
    print_host_stack(c, g_main_thread);
    ResumeThread(g_main_thread);
}

static void dump_current_host_stack() {
    CONTEXT c{};
    RtlCaptureContext(&c);
    print_host_stack(c, GetCurrentThread());
}

// Fins anormales : abort (assertions Aurora/CRT), exit inattendu
static void on_abort(int) {
    fprintf(stderr, "[abort]\n");
    void crash_report(EXCEPTION_POINTERS*, const char*);
    crash_report(nullptr, "abort (assertion ou erreur fatale)");  // piles + fichier mémoire (crash.cpp)
    fflush(stderr);
    TerminateProcess(GetCurrentProcess(), 3);
}

static void on_exit_hook() {
    fprintf(stderr, "[sortie]\n");
    dump_callstack();
    dump_current_host_stack();
    fflush(stderr);
}

// Chien de garde (OPUC_WATCHDOG=secondes) : affiche la pile invitée courante
void raw_err(const char* fmt, ...);
static DWORD WINAPI watchdog(void* p) {
    DWORD ms = (DWORD)(uintptr_t)p;
    for (;;) {
        Sleep(ms);
        raw_err("[watchdog]\n");
        // échantillons de la pile d'appels active (où tourne le code invité)
        for (int s = 0; s < 8; s++) {
            PPCCallStack* cs = g_cs;
            int d = cs ? (cs->depth < 1024 ? cs->depth : 1024) : 0;
            raw_err("  [échantillon %d] profondeur %d :", s, d);
            for (int i = d - 1; i >= 0 && i >= d - 24; i--) raw_err(" %s", sym_name(cs->addr[i]));
            raw_err("\n");
            Sleep(37);
        }
        void threads_dump();
        threads_dump();
        if (!getenv("OPUC_WATCHDOG_NOHOST")) dump_host_stack();
    }
}

int main(int argc, char** argv) {
    DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &g_main_thread, 0, FALSE,
                    DUPLICATE_SAME_ACCESS);
    void crash_init();
    crash_init();
    signal(SIGABRT, on_abort);
    _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
    atexit(on_exit_hook);
    if (const char* w = getenv("OPUC_WATCHDOG"))
        CreateThread(nullptr, 0, watchdog, (void*)(uintptr_t)(atoi(w) * 1000), 0, nullptr);
    g_root = argc > 1 ? argv[1] : std::string("orig/") + g_game_id;
    setvbuf(stdout, nullptr, _IONBF, 0);
    QueryPerformanceFrequency(&g_qpf);
    QueryPerformanceCounter(&g_qpc0);
    settings_load();
    void crash_banner();
    crash_banner();
    AddVectoredExceptionHandler(1, veh);

    mem_init();
    build_table();
    uint32_t entry = load_dol(g_root + "/sys/main.dol");
    init_lowmem();
    bool vdisc_init(const std::string&);
    void nand_init();
    vdisc_init(g_root);
    nand_init();
    void gx_fifo_init();
    gx_fifo_init();
    void gfx_init(int argc, char** argv);
    gfx_init(argc, argv);
    void audio_init();
    audio_init();
    printf("[boot] DOL chargé, entrée 0x%08X\n", entry);
    for (int i = 2; i + 1 < argc; i++)
        if (!strcmp(argv[i], "--watch")) {
            g_watch_addr = strtoul(argv[i + 1], nullptr, 16);
            g_watch_page = g_base + (g_watch_addr & ~0xFFFu);
            fprintf(stderr, "[watch] 0x%08X = %08X\n", g_watch_addr, mem_r32(g_watch_addr));
            watch_protect(true);
        }

    static PPCContext ctx;
    g_main_ctx = &ctx;
    void threads_init(PPCContext*);
    threads_init(&ctx);
    ctx.msr = 0x00002032;
    PPCFunc* f = ppc_lookup(entry);
    if (!f) { fprintf(stderr, "pas de fonction à l'entrée\n"); return 1; }
    f(ctx, g_base);
    printf("[boot] __start est revenu (r3=%08X)\n", ctx.r[3]);
    return 0;
}
