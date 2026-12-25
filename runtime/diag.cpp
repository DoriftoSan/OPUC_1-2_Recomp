// diagnostic.txt : fichier écrit à chaque lancement, à côté d'opuc.ini (dossier du lanceur), pour
// comprendre à distance un problème rencontré par un joueur. Le lancement précédent est gardé dans
// diagnostic_precedent.txt. Contenu : système, carte graphique, écran, réglages (opuc.ini), manettes
// vues par XInput et SDL (y compris celles ignorées), joueurs (Wiimotes virtuelles), images par
// seconde (bilan toutes les 30 s), course des sticks, et chaque changement des boutons du joueur 1
// (boutons physiques et boutons de la Wiimote envoyés au jeu), avec la disposition jeu/menu.
// Aucune donnée personnelle (pas de nom d'utilisateur ni de chemin complet).
#include <windows.h>

#include <dxgi.h>
#include <tlhelp32.h>

#include <SDL3/SDL.h>

#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>

#include "hle.h"
#include "pads.h"

namespace {

std::mutex g_mx;
FILE* g_f = nullptr;
uint64_t g_t0 = 0;
size_t g_events = 0;
constexpr size_t kMaxEvents = 30000;  // appuis enregistrés au plus (bilans toujours écrits)

std::string dir_of_ini() {
    const char* ini = getenv("OPUC_INI");
    std::string p = ini && *ini ? ini : "opuc.ini";
    const size_t s = p.find_last_of("\\/");
    return s == std::string::npos ? std::string() : p.substr(0, s + 1);
}

void line_locked(const char* fmt, va_list ap) {
    if (!g_f) return;
    const uint64_t ms = GetTickCount64() - g_t0;
    fprintf(g_f, "[%02llu:%02llu:%02llu.%03llu] ", ms / 3600000, ms / 60000 % 60, ms / 1000 % 60, ms % 1000);
    vfprintf(g_f, fmt, ap);
    fputc('\n', g_f);
    fflush(g_f);
}

void gpus() {
    HMODULE h = LoadLibraryA("dxgi.dll");
    auto create = h ? (HRESULT(WINAPI*)(REFIID, void**))GetProcAddress(h, "CreateDXGIFactory1") : nullptr;
    IDXGIFactory1* f = nullptr;
    if (!create || FAILED(create(__uuidof(IDXGIFactory1), (void**)&f))) return;
    IDXGIAdapter1* a = nullptr;
    for (UINT i = 0; f->EnumAdapters1(i, &a) != DXGI_ERROR_NOT_FOUND; i++) {
        DXGI_ADAPTER_DESC1 d{};
        a->GetDesc1(&d);
        char name[256];
        WideCharToMultiByte(CP_UTF8, 0, d.Description, -1, name, sizeof name, nullptr, nullptr);
        fprintf(g_f, "  carte graphique %u : %s (%llu Mo%s)\n", i, name, (unsigned long long)(d.DedicatedVideoMemory >> 20),
                (d.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) ? ", logicielle" : "");
        a->Release();
    }
    f->Release();
}

void header() {
    SYSTEMTIME st;
    GetLocalTime(&st);
    fprintf(g_f, "Diagnostic One Piece Unlimited Cruise (%s), %02d/%02d/%04d %02dh%02d\n", g_game_id, st.wDay, st.wMonth, st.wYear,
            st.wHour, st.wMinute);
    fprintf(g_f, "Portage compilé le %s %s\n", __DATE__, __TIME__);
    typedef LONG(WINAPI * RtlGetVersionFn)(OSVERSIONINFOW*);
    OSVERSIONINFOW v{sizeof v};
    if (auto f = (RtlGetVersionFn)GetProcAddress(GetModuleHandleA("ntdll.dll"), "RtlGetVersion")) f(&v);
    fprintf(g_f, "Windows %lu.%lu build %lu\n", v.dwMajorVersion, v.dwMinorVersion, v.dwBuildNumber);
    gpus();
    for (DWORD i = 0;; i++) {
        DISPLAY_DEVICEA dd{sizeof dd};
        if (!EnumDisplayDevicesA(nullptr, i, &dd, 0)) break;
        if (!(dd.StateFlags & DISPLAY_DEVICE_ACTIVE)) continue;
        DEVMODEA dm{};
        dm.dmSize = sizeof dm;
        if (EnumDisplaySettingsA(dd.DeviceName, ENUM_CURRENT_SETTINGS, &dm))
            fprintf(g_f, "  écran %lu : %lux%lu, %lu Hz%s\n", i, dm.dmPelsWidth, dm.dmPelsHeight, dm.dmDisplayFrequency,
                    (dd.StateFlags & DISPLAY_DEVICE_PRIMARY_DEVICE) ? " (principal)" : "");
    }
    // logiciels connus pour créer des manettes virtuelles (manette vue deux fois)
    static const char* tools[] = {"steam.exe", "BetterJoy.exe", "BetterJoyForCemu.exe", "DS4Windows.exe", "x360ce.exe",
                                  "JoyToKey.exe", "reWASD.exe", "Joy2Key.exe"};
    std::string found;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap != INVALID_HANDLE_VALUE) {
        PROCESSENTRY32 pe{sizeof pe};
        for (BOOL ok = Process32First(snap, &pe); ok; ok = Process32Next(snap, &pe))
            for (const char* t : tools)
                if (!_stricmp(pe.szExeFile, t) && found.find(t) == std::string::npos) found += std::string(" ") + t;
        CloseHandle(snap);
    }
    fprintf(g_f, "Logiciels de manette ouverts :%s\n", found.empty() ? " aucun" : found.c_str());
    // réglages
    const char* ini = getenv("OPUC_INI");
    if (FILE* f = fopen(ini && *ini ? ini : "opuc.ini", "r")) {
        fprintf(g_f, "--- opuc.ini ---\n");
        char l[512];
        while (fgets(l, sizeof l, f)) fputs(l, g_f);
        fclose(f);
        fprintf(g_f, "--- fin d'opuc.ini ---\n");
    } else {
        fprintf(g_f, "opuc.ini absent (réglages par défaut)\n");
    }
    fprintf(g_f, "Boutons ci-dessous : « manette » = boutons physiques (noms Xbox : A bas, B droite, X gauche, Y haut,\n"
                 "LB/RB gâchettes hautes, LT/RT basses), « wiimote » = ce que reçoit le jeu ; jeu/menu = disposition.\n\n");
    fflush(g_f);
}

void open_locked() {
    static bool tried = false;
    if (tried) return;
    tried = true;
    g_t0 = GetTickCount64();
    const std::string d = dir_of_ini(), path = d + "diagnostic.txt", old = d + "diagnostic_precedent.txt";
    MoveFileExA(path.c_str(), old.c_str(), MOVEFILE_REPLACE_EXISTING);
    g_f = fopen(path.c_str(), "w");
    if (g_f) header();
}

}  // namespace

void diag_printf(const char* fmt, ...) {
    std::lock_guard<std::mutex> l(g_mx);
    open_locked();
    va_list ap;
    va_start(ap, fmt);
    line_locked(fmt, ap);
    va_end(ap);
}

// appuis (limités en nombre) : même format
void diag_event(const char* fmt, ...) {
    std::lock_guard<std::mutex> l(g_mx);
    open_locked();
    if (g_events >= kMaxEvents) return;
    if (++g_events == kMaxEvents) {
        fprintf(g_f, "(limite d'appuis enregistrés atteinte : seuls les bilans suivent)\n");
        return;
    }
    va_list ap;
    va_start(ap, fmt);
    line_locked(fmt, ap);
    va_end(ap);
}

// ---- images par seconde : appelé une fois par image (menu.cpp) ----------------------------------
void diag_frame() {
    static LARGE_INTEGER freq = [] { LARGE_INTEGER x; QueryPerformanceFrequency(&x); return x; }();
    static LARGE_INTEGER prev{}, start{};
    static int frames = 0, slow = 0;
    static double worst = 0;
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    if (!prev.QuadPart) {
        prev = start = now;
        diag_printf("première image");
        return;
    }
    const double dt = (double)(now.QuadPart - prev.QuadPart) / freq.QuadPart * 1000.0;
    prev = now;
    frames++;
    if (dt > worst) worst = dt;
    if (dt > 25.0) slow++;
    const double span = (double)(now.QuadPart - start.QuadPart) / freq.QuadPart;
    if (span >= 30.0) {
        diag_printf("bilan 30 s : %.1f i/s en moyenne, pire image %.0f ms, %d images de plus de 25 ms", frames / span, worst, slow);
        frames = slow = 0;
        worst = 0;
        start = now;
    }
}

// ---- manettes ---------------------------------------------------------------------------------
// liste complète vue par XInput et SDL (appelé quand elle change, pads.cpp)
void diag_pads_changed(const bool xin[4]) {
    std::string s;
    for (int i = 0; i < 4; i++)
        if (xin[i]) s += " " + std::to_string(i);
    diag_printf("XInput (manettes Xbox ou virtuelles) : ports%s", s.empty() ? " aucun" : s.c_str());
    if (!SDL_WasInit(SDL_INIT_GAMEPAD)) return;
    int n = 0;
    SDL_JoystickID* all = SDL_GetJoysticks(&n);
    diag_printf("SDL (PlayStation, Switch et autres) : %d appareil(s)", n);
    if (all) {
        for (int i = 0; i < n; i++)
            diag_printf("SDL appareil %d : « %s » type %d, vendeur %04X produit %04X%s", i, SDL_GetJoystickNameForID(all[i]),
                        (int)SDL_GetGamepadTypeForID(all[i]), SDL_GetJoystickVendorForID(all[i]), SDL_GetJoystickProductForID(all[i]),
                        SDL_IsGamepad(all[i]) ? "" : " (non reconnu comme manette)");
        SDL_free(all);
    }
}

// course des sticks par port (valeurs brutes, 32767 = bord) : bilan toutes les 60 s s'il y a eu du mouvement
void diag_pad_raw(int port, const XINPUT_GAMEPAD& g) {
    if (port < 0 || port >= 8) return;
    static WORD prev_b[8];
    static BYTE prev_lt[8], prev_rt[8];
    static int max_l[8], max_r[8], max_x[8], max_y[8];
    static uint64_t at[8];
    const bool lt = g.bLeftTrigger > 64, rt = g.bRightTrigger > 64;
    if (g.wButtons != prev_b[port] || lt != (prev_lt[port] > 64) || rt != (prev_rt[port] > 64)) {
        static const struct { WORD m; const char* n; } names[] = {
            {XINPUT_GAMEPAD_A, "A"}, {XINPUT_GAMEPAD_B, "B"}, {XINPUT_GAMEPAD_X, "X"}, {XINPUT_GAMEPAD_Y, "Y"},
            {XINPUT_GAMEPAD_LEFT_SHOULDER, "LB"}, {XINPUT_GAMEPAD_RIGHT_SHOULDER, "RB"}, {XINPUT_GAMEPAD_LEFT_THUMB, "L3"},
            {XINPUT_GAMEPAD_RIGHT_THUMB, "R3"}, {XINPUT_GAMEPAD_START, "START"}, {XINPUT_GAMEPAD_BACK, "BACK"},
            {XINPUT_GAMEPAD_DPAD_UP, "haut"}, {XINPUT_GAMEPAD_DPAD_DOWN, "bas"}, {XINPUT_GAMEPAD_DPAD_LEFT, "gauche"},
            {XINPUT_GAMEPAD_DPAD_RIGHT, "droite"}};
        std::string s;
        for (auto& n : names)
            if (g.wButtons & n.m) s += std::string(" ") + n.n;
        if (lt) s += " LT";
        if (rt) s += " RT";
        diag_event("manette port %d :%s", port, s.empty() ? " (rien)" : s.c_str());
        prev_b[port] = g.wButtons;
    }
    prev_lt[port] = g.bLeftTrigger;
    prev_rt[port] = g.bRightTrigger;
    const int l = (int)std::sqrt((double)g.sThumbLX * g.sThumbLX + (double)g.sThumbLY * g.sThumbLY);
    const int r = (int)std::sqrt((double)g.sThumbRX * g.sThumbRX + (double)g.sThumbRY * g.sThumbRY);
    if (l > max_l[port]) max_l[port] = l;
    if (r > max_r[port]) max_r[port] = r;
    if (std::abs(g.sThumbLX) > max_x[port]) max_x[port] = std::abs(g.sThumbLX);
    if (std::abs(g.sThumbLY) > max_y[port]) max_y[port] = std::abs(g.sThumbLY);
    const uint64_t now = GetTickCount64();
    if (!at[port]) at[port] = now;
    if (now - at[port] >= 60000) {
        if (max_l[port] > 8000)
            diag_printf("port %d, 60 s : stick gauche jusqu'à %d %% (horizontal %d %%, vertical %d %%), stick droit %d %%", port,
                        max_l[port] * 100 / 32767, max_x[port] * 100 / 32767, max_y[port] * 100 / 32767, max_r[port] * 100 / 32767);
        max_l[port] = max_r[port] = max_x[port] = max_y[port] = 0;
        at[port] = now;
    }
}

// ce que reçoit le jeu (Wiimote virtuelle du joueur chan)
void diag_remote(int chan, uint32_t hold, bool shake_remote, bool shake_nunchuk, bool game, bool dodging) {
    if (chan < 0 || chan >= 4) return;
    static uint32_t prev[4];
    static bool prev_sr[4], prev_sn[4], prev_game[4], prev_dodge[4];
    if (hold == prev[chan] && shake_remote == prev_sr[chan] && shake_nunchuk == prev_sn[chan] && game == prev_game[chan] &&
        dodging == prev_dodge[chan])
        return;
    static const struct { uint32_t m; const char* n; } names[] = {
        {0x0800, "A"}, {0x0400, "B"}, {0x0200, "1"}, {0x0100, "2"}, {0x2000, "Z"}, {0x4000, "C"}, {0x0010, "+"}, {0x1000, "-"},
        {0x0008, "haut"}, {0x0004, "bas"}, {0x0001, "gauche"}, {0x0002, "droite"}};
    std::string s;
    for (auto& n : names)
        if (hold & n.m) s += std::string(" ") + n.n;
    if (shake_remote) s += " secoue-wiimote";
    if (shake_nunchuk) s += " secoue-nunchuk";
    diag_event("wiimote %d [%s%s] :%s", chan + 1, game ? "jeu" : "menu", dodging ? ", esquive en cours" : "", s.empty() ? " (rien)" : s.c_str());
    prev[chan] = hold;
    prev_sr[chan] = shake_remote;
    prev_sn[chan] = shake_nunchuk;
    prev_game[chan] = game;
    prev_dodge[chan] = dodging;
}
