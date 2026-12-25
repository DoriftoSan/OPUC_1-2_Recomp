// Rapports de plantage. Toute fin anormale (exception non gérée, faute mémoire, abort, terminate,
// paramètre invalide de la CRT) écrit dans la sortie d'erreur un résumé (exception, module + décalage,
// pile invitée, pile hôte avec symboles) et, si OPUC_CRASH_DIR est défini (lanceur « One Piece
// Unlimited Cruise N.exe » : <racine>\logs\plantages), un fichier mémoire <ID>_<date>.dmp. La ligne
// « [plantage] fichier : <nom> » permet au lanceur d'enregistrer le journal à côté (<nom>.log).
// Le travail se fait dans un fil à part : il marche aussi après un débordement de pile.
#include <windows.h>
#include <dbghelp.h>

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <string>

#include "memory.h"
#include "ppc_context.h"
#include "settings.h"

void dump_callstack();

static const char* exc_name(DWORD c) {
    switch (c) {
    case EXCEPTION_ACCESS_VIOLATION: return "violation d'accès";
    case EXCEPTION_STACK_OVERFLOW: return "débordement de pile";
    case EXCEPTION_ILLEGAL_INSTRUCTION: return "instruction illégale";
    case EXCEPTION_INT_DIVIDE_BY_ZERO: return "division entière par zéro";
    case EXCEPTION_IN_PAGE_ERROR: return "erreur de page";
    case EXCEPTION_PRIV_INSTRUCTION: return "instruction privilégiée";
    case EXCEPTION_BREAKPOINT: return "point d'arrêt";
    case 0xE06D7363: return "exception C++ non attrapée";
    case 0xC0000409: return "arrêt immédiat (fail fast)";
    default: return "exception";
    }
}

static void module_of(const void* a, char* out, size_t n, unsigned long long* off) {
    HMODULE m = nullptr;
    char path[MAX_PATH] = "?";
    GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)a, &m);
    if (m) GetModuleFileNameA(m, path, MAX_PATH);
    const char* b = strrchr(path, '\\');
    snprintf(out, n, "%s", b ? b + 1 : path);
    *off = m ? (unsigned long long)((const uint8_t*)a - (const uint8_t*)m) : (unsigned long long)(uintptr_t)a;
}

static void host_stack(CONTEXT c, HANDLE thread) {
    static bool sym_ok = (SymSetOptions(SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS), SymInitialize(GetCurrentProcess(), nullptr, TRUE));
    STACKFRAME64 sf{};
    sf.AddrPC.Offset = c.Rip, sf.AddrPC.Mode = AddrModeFlat;
    sf.AddrFrame.Offset = c.Rbp, sf.AddrFrame.Mode = AddrModeFlat;
    sf.AddrStack.Offset = c.Rsp, sf.AddrStack.Mode = AddrModeFlat;
    fprintf(stderr, "  pile hôte :\n");
    for (int i = 0; i < 40; i++) {
        if (!StackWalk64(IMAGE_FILE_MACHINE_AMD64, GetCurrentProcess(), thread, &sf, &c, nullptr, SymFunctionTableAccess64,
                         SymGetModuleBase64, nullptr) ||
            !sf.AddrPC.Offset)
            break;
        char mod[MAX_PATH];
        unsigned long long off;
        module_of((void*)sf.AddrPC.Offset, mod, sizeof mod, &off);
        char buf[sizeof(SYMBOL_INFO) + 256];
        auto* si = (SYMBOL_INFO*)buf;
        si->SizeOfStruct = sizeof(SYMBOL_INFO);
        si->MaxNameLen = 255;
        DWORD64 disp = 0;
        if (sym_ok && SymFromAddr(GetCurrentProcess(), sf.AddrPC.Offset, &disp, si))
            fprintf(stderr, "    #%d %s+0x%llx (%s)\n", i, si->Name, (unsigned long long)disp, mod);
        else
            fprintf(stderr, "    #%d %s+0x%llx\n", i, mod, off);
    }
}

struct CrashJob {
    EXCEPTION_POINTERS* ep;
    DWORD tid;
    const char* why;
};

static DWORD WINAPI crash_writer(void* p) {
    const CrashJob& j = *(CrashJob*)p;
    SYSTEMTIME t;
    GetLocalTime(&t);
    fprintf(stderr, "\n[plantage] %02d/%02d/%04d %02dh%02dm%02ds : %s\n", t.wDay, t.wMonth, t.wYear, t.wHour, t.wMinute, t.wSecond,
            j.why);
    HANDLE thread = OpenThread(THREAD_ALL_ACCESS, FALSE, j.tid);
    if (j.ep && j.ep->ExceptionRecord) {
        const EXCEPTION_RECORD* er = j.ep->ExceptionRecord;
        char mod[MAX_PATH];
        unsigned long long off;
        module_of(er->ExceptionAddress, mod, sizeof mod, &off);
        fprintf(stderr, "  exception %08lX (%s) à %s+0x%llx", er->ExceptionCode, exc_name(er->ExceptionCode), mod, off);
        if (er->ExceptionCode == EXCEPTION_ACCESS_VIOLATION && er->NumberParameters >= 2) {
            const uint8_t* a = (const uint8_t*)er->ExceptionInformation[1];
            fprintf(stderr, ", %s de %p", er->ExceptionInformation[0] == 1 ? "écriture" : er->ExceptionInformation[0] == 8 ? "exécution" : "lecture",
                    a);
            if (a >= g_base && a < g_base + 0x100000000ull) fprintf(stderr, " (adresse invitée 0x%08X)", (uint32_t)(a - g_base));
        }
        fprintf(stderr, "\n");
    }
    if (g_cs) dump_callstack();
    if (j.ep && j.ep->ContextRecord)
        host_stack(*j.ep->ContextRecord, thread);
    else if (thread && j.tid != GetCurrentThreadId()) {
        // abort, terminate… : pile du fil arrêté (attend ce fil-ci)
        CONTEXT c{};
        c.ContextFlags = CONTEXT_FULL;
        if (GetThreadContext(thread, &c)) host_stack(c, thread);
    }
    fflush(stderr);

    // fichier mémoire (minidump) pour le lanceur
    if (const char* dir = getenv("OPUC_CRASH_DIR")) {
        CreateDirectoryA(dir, nullptr);
        char name[96];
        snprintf(name, sizeof name, "%s_%04d-%02d-%02d_%02dh%02dm%02ds", g_game_id, t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute,
                 t.wSecond);
        const std::string path = std::string(dir) + "\\" + name + ".dmp";
        HANDLE f = CreateFileA(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (f != INVALID_HANDLE_VALUE) {
            MINIDUMP_EXCEPTION_INFORMATION mei{j.tid, j.ep, FALSE};
            // mémoire pointée par les registres et la pile : utile, mais énorme après un débordement de pile
            const bool overflow = j.ep && j.ep->ExceptionRecord && j.ep->ExceptionRecord->ExceptionCode == EXCEPTION_STACK_OVERFLOW;
            const auto type = (MINIDUMP_TYPE)(MiniDumpWithThreadInfo | MiniDumpWithUnloadedModules |
                                              (overflow ? 0 : MiniDumpWithIndirectlyReferencedMemory));
            const BOOL ok = MiniDumpWriteDump(GetCurrentProcess(), GetCurrentProcessId(), f, type, j.ep ? &mei : nullptr, nullptr,
                                              nullptr);
            CloseHandle(f);
            if (!ok) DeleteFileA(path.c_str());
        }
        fprintf(stderr, "[plantage] fichier : %s\n", name);
        fflush(stderr);
    }
    if (thread) CloseHandle(thread);
    return 0;
}

// une seule fois ; la suite (sortie) revient à l'appelant
void crash_report(EXCEPTION_POINTERS* ep, const char* why) {
    static std::atomic<bool> done{false};
    if (done.exchange(true)) return;
    CrashJob j{ep, GetCurrentThreadId(), why};
    if (HANDLE h = CreateThread(nullptr, 1 << 20, crash_writer, &j, 0, nullptr)) {
        WaitForSingleObject(h, 30000);
        CloseHandle(h);
    }
}

static LONG WINAPI unhandled(EXCEPTION_POINTERS* ep) {
    crash_report(ep, "exception non gérée");
    TerminateProcess(GetCurrentProcess(), ep && ep->ExceptionRecord ? ep->ExceptionRecord->ExceptionCode : 5);
    return EXCEPTION_EXECUTE_HANDLER;
}

static void on_terminate() {
    crash_report(nullptr, "std::terminate (exception C++ non attrapée)");
    TerminateProcess(GetCurrentProcess(), 6);
}

static void on_invalid_param(const wchar_t*, const wchar_t*, const wchar_t*, unsigned, uintptr_t) {
    crash_report(nullptr, "paramètre invalide (bibliothèque C)");
    TerminateProcess(GetCurrentProcess(), 7);
}

static void on_purecall() {
    crash_report(nullptr, "appel de fonction virtuelle pure");
    TerminateProcess(GetCurrentProcess(), 8);
}

// Version de Windows (sans le manifeste de compatibilité, GetVersionEx ment)
static void windows_version(char* out, size_t n) {
    typedef LONG(WINAPI * RtlGetVersionFn)(OSVERSIONINFOW*);
    OSVERSIONINFOW v{sizeof v};
    if (auto f = (RtlGetVersionFn)GetProcAddress(GetModuleHandleA("ntdll.dll"), "RtlGetVersion")) f(&v);
    snprintf(out, n, "%lu.%lu build %lu", v.dwMajorVersion, v.dwMinorVersion, v.dwBuildNumber);
}

// essai (OPUC_CRASH_TEST=faute|abort|pile|exception) : plantage volontaire 8 s après le démarrage
static volatile int g_sink;
static int recurse(int n) {
    volatile char pad[4096];
    pad[0] = (char)n;
    return recurse(n + 1) + pad[0];
}
static DWORD WINAPI crash_test(void* p) {
    Sleep(8000);
    const std::string w = (const char*)p;
    if (w == "faute") g_sink = *(volatile int*)(uintptr_t)8;
    else if (w == "abort") abort();
    else if (w == "pile") g_sink = recurse(0);
    else RaiseException(0xE0000001, 0, 0, nullptr);
    return 0;
}

void crash_init() {
    if (const char* t = getenv("OPUC_CRASH_TEST")) CreateThread(nullptr, 0, crash_test, (void*)t, 0, nullptr);
    SetUnhandledExceptionFilter(unhandled);
    std::set_terminate(on_terminate);
    _set_invalid_parameter_handler(on_invalid_param);
    _set_purecall_handler(on_purecall);
    ULONG guarantee = 64 * 1024;  // de quoi lancer le fil d'écriture après un débordement de pile
    SetThreadStackGuarantee(&guarantee);
}

// en-tête du journal (après le chargement des réglages)
void crash_banner() {
    char win[64];
    windows_version(win, sizeof win);
    fprintf(stderr, "[info] OPUC compilé le %s %s | jeu %s | Windows %s\n", __DATE__, __TIME__, g_game_id, win);
    fprintf(stderr, "[info] réglages : Kaizo %d, Nuzlocke %d, langue %s, 16:9 %d, rendu %d, plein écran %d\n", (int)g_settings.mod_kaizo,
            (int)g_settings.mod_nuzlocke, g_settings.language.c_str(), (int)g_settings.widescreen, g_settings.render_height,
            (int)g_settings.fullscreen);
}
