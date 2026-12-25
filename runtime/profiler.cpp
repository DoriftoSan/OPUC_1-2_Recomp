// Profileur par échantillonnage (diagnostic, OPUC_PROFILE=1) : un thread suspend le thread du
// jeu ~1000 fois par seconde, relève son adresse d'exécution et compte les échantillons par
// fonction (symboles du PDB via DbgHelp). Résultat écrit dans opuc_profile.txt toutes les 15 s.
#include <windows.h>
#include <dbghelp.h>
#include <timeapi.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <unordered_map>
#include <vector>

#pragma comment(lib, "dbghelp.lib")
#pragma comment(lib, "winmm.lib")

static HANDLE g_target = nullptr;
static std::atomic<bool> g_started{false};
static std::atomic<bool> g_only_slow{false};
extern std::atomic<bool> g_profile_slow_frame;  // gfx.cpp : l'image précédente était lente
std::atomic<bool> g_profile_slow_frame{false};

static void dump(const std::unordered_map<DWORD64, unsigned>& hits, unsigned total) {
    static bool symInit = false;
    HANDLE proc = GetCurrentProcess();
    if (!symInit) {
        SymSetOptions(SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS);
        SymInitialize(proc, nullptr, TRUE);
        symInit = true;
    }
    std::unordered_map<std::string, unsigned> byFn;
    alignas(SYMBOL_INFO) char buf[sizeof(SYMBOL_INFO) + 256];
    for (const auto& [addr, n] : hits) {
        auto* sym = reinterpret_cast<SYMBOL_INFO*>(buf);
        sym->SizeOfStruct = sizeof(SYMBOL_INFO);
        sym->MaxNameLen = 255;
        DWORD64 disp = 0;
        std::string name;
        if (SymFromAddr(proc, addr, &disp, sym)) {
            name = sym->Name;
            if (disp > 0x400) {  // symbole exporté le plus proche, probablement faux : module+offset
                char tmp[64];
                snprintf(tmp, sizeof tmp, "+0x%llx", (unsigned long long)(disp & ~0xFFull));
                name += tmp;
            }
        } else {
            HMODULE mod = nullptr;
            char path[MAX_PATH] = "?";
            if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                   reinterpret_cast<LPCSTR>(addr), &mod))
                GetModuleFileNameA(mod, path, MAX_PATH);
            const char* base = strrchr(path, '\\');
            name = std::string("[") + (base ? base + 1 : path) + "]";
        }
        byFn[name] += n;
    }
    std::vector<std::pair<std::string, unsigned>> v(byFn.begin(), byFn.end());
    std::sort(v.begin(), v.end(), [](auto& a, auto& b) { return a.second > b.second; });
    if (FILE* f = fopen("opuc_profile.txt", "w")) {
        fprintf(f, "%u échantillons%s\n", total, g_only_slow ? " (images lentes seulement)" : "");
        for (size_t i = 0; i < v.size() && i < 80; ++i)
            fprintf(f, "%6.2f %%  %7u  %s\n", 100.0 * v[i].second / std::max(1u, total), v[i].second, v[i].first.c_str());
        fclose(f);
    }
}

// Table à adressage ouvert, sans allocation : le thread du jeu est suspendu pendant
// l'échantillonnage et peut détenir le verrou du tas (malloc ici = interblocage).
static constexpr size_t kSlots = 1 << 18;
static DWORD64 g_addr[kSlots];
static unsigned g_count[kSlots];

static void record(DWORD64 a) {
    size_t h = (size_t)((a * 0x9E3779B97F4A7C15ull) >> 46) & (kSlots - 1);
    for (size_t i = 0; i < kSlots; i++, h = (h + 1) & (kSlots - 1)) {
        if (g_addr[h] == a) { g_count[h]++; return; }
        if (!g_addr[h]) { g_addr[h] = a; g_count[h] = 1; return; }
    }
}

static DWORD WINAPI profiler_thread(LPVOID) {
    timeBeginPeriod(1);
    unsigned total = 0;
    DWORD lastDump = GetTickCount();
    for (;;) {
        Sleep(1);
        if (g_only_slow && !g_profile_slow_frame.load(std::memory_order_relaxed)) continue;
        if (SuspendThread(g_target) == (DWORD)-1) break;
        CONTEXT c{};
        c.ContextFlags = CONTEXT_CONTROL;
        BOOL ok = GetThreadContext(g_target, &c);
        ResumeThread(g_target);  // relâché avant toute autre opération
        if (ok) {
            record(c.Rip);
            total++;
        }
        if (GetTickCount() - lastDump > 15000) {
            std::unordered_map<DWORD64, unsigned> hits;
            for (size_t i = 0; i < kSlots; i++)
                if (g_addr[i]) hits[g_addr[i]] = g_count[i];
            dump(hits, total);
            lastDump = GetTickCount();
        }
    }
    return 0;
}

// Appelé depuis le thread du jeu (premier VIFlush).
void profiler_start_on_this_thread() {
    const char* e = getenv("OPUC_PROFILE");
    if (!e || g_started.exchange(true)) return;
    g_only_slow = strcmp(e, "lent") == 0;
    DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &g_target,
                    THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE, 0);
    CreateThread(nullptr, 0, profiler_thread, nullptr, 0, nullptr);
    fprintf(stderr, "[profil] échantillonnage actif%s -> opuc_profile.txt\n", g_only_slow ? " (images lentes)" : "");
}
