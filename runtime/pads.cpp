// Manettes Xbox (XInput) et PlayStation / Switch Pro (SDL3, ouvertes par aurora) vues comme des
// manettes Xbox. Voir pads.h.
#include "pads.h"

#include <SDL3/SDL.h>

#include <atomic>
#include <cstdio>
#include <cstring>
#include <mutex>

// ---- XInput chargé dynamiquement ---------------------------------------------------
typedef DWORD(WINAPI* PFN_XInputGetState)(DWORD, XINPUT_STATE*);
typedef DWORD(WINAPI* PFN_XInputSetState)(DWORD, XINPUT_VIBRATION*);
static PFN_XInputGetState pGetState;
static PFN_XInputSetState pSetState;

static void xinput_load() {
    static std::once_flag once;
    std::call_once(once, [] {
        for (const char* dll : {"xinput1_4.dll", "xinput1_3.dll", "xinput9_1_0.dll"})
            if (HMODULE h = LoadLibraryA(dll)) {
                pGetState = (PFN_XInputGetState)GetProcAddress(h, "XInputGetState");
                pSetState = (PFN_XInputSetState)GetProcAddress(h, "XInputSetState");
                if (pGetState) {
                    fprintf(stderr, "[input] %s chargé\n", dll);
                    return;
                }
            }
        fprintf(stderr, "[input] XInput indisponible\n");
    });
}

// ---- manettes SDL (PlayStation, Switch) -------------------------------------------------
static int kind_of_type(SDL_GamepadType t) {
    switch (t) {
    case SDL_GAMEPAD_TYPE_PS3: return PADKIND_PS3;
    case SDL_GAMEPAD_TYPE_PS4: return PADKIND_PS4;
    case SDL_GAMEPAD_TYPE_PS5: return PADKIND_PS5;
    case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_PRO:
    case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_PAIR: return PADKIND_SWITCH;
    default: return -1;  // Xbox et autres : par XInput (pas de doublon)
    }
}

static std::mutex g_mx;
static SDL_JoystickID g_sdl[4] = {0, 0, 0, 0};  // ports 4..7
static int g_sdl_kind[4] = {-1, -1, -1, -1};
static bool g_xin[4] = {false, false, false, false};
static std::atomic<int> g_main_kind{PADKIND_XBOX};
static std::atomic<bool> g_ui_nintendo{false};
static uint64_t g_at = 0;

static void refresh_locked() {
    const uint64_t now = GetTickCount64();
    if (g_at && now - g_at < 1000) return;
    g_at = now;
    xinput_load();
    for (DWORD i = 0; i < 4; i++) {
        XINPUT_STATE st;
        g_xin[i] = pGetState && pGetState(i, &st) == ERROR_SUCCESS;
    }
    SDL_JoystickID ids[4] = {0, 0, 0, 0};
    int kinds[4] = {-1, -1, -1, -1};
    int n = 0;
    bool ui_nintendo = false;
    if (SDL_WasInit(SDL_INIT_GAMEPAD)) {
        int count = 0;
        if (SDL_JoystickID* all = SDL_GetGamepads(&count)) {
            for (int i = 0; i < count; i++) {
                const int k = kind_of_type(SDL_GetGamepadTypeForID(all[i]));
                if (i == 0) ui_nintendo = k == PADKIND_SWITCH;  // ImGui : première manette SDL
                if (k >= 0 && n < 4) ids[n] = all[i], kinds[n] = k, n++;
            }
            SDL_free(all);
        }
    }
    static bool prev_xin[4] = {true, true, true, true};  // premier passage : toujours écrit
    const bool xin_changed = memcmp(prev_xin, g_xin, sizeof g_xin) != 0;
    memcpy(prev_xin, g_xin, sizeof g_xin);
    static int prev_count = -1;
    int all_count = 0;
    if (SDL_WasInit(SDL_INIT_GAMEPAD))
        if (SDL_JoystickID* j = SDL_GetJoysticks(&all_count)) SDL_free(j);
    static bool prev_init = false;
    const bool init = SDL_WasInit(SDL_INIT_GAMEPAD) != 0;
    if (xin_changed || all_count != prev_count || init != prev_init) {
        void diag_pads_changed(const bool xin[4]);
        diag_pads_changed(g_xin);  // diagnostic.txt
    }
    prev_count = all_count;
    prev_init = init;
    if (memcmp(ids, g_sdl, sizeof ids) != 0) {
        for (int i = 0; i < n; i++)
            fprintf(stderr, "[input] manette SDL %d : %s (type %d)%c", i, SDL_GetGamepadNameForID(ids[i]), kinds[i], 10);
        memcpy(g_sdl, ids, sizeof ids);
        memcpy(g_sdl_kind, kinds, sizeof kinds);
    }
    g_ui_nintendo = ui_nintendo;
    int main = PADKIND_XBOX;
    bool found = false;
    for (int i = 0; i < 4 && !found; i++)
        if (g_xin[i]) found = true;
    if (!found && n > 0) main = kinds[0];
    g_main_kind = main;
}

int pads_connected(int out[8]) {
    std::lock_guard<std::mutex> l(g_mx);
    refresh_locked();
    int n = 0;
    for (int i = 0; i < 4; i++)
        if (g_xin[i]) out[n++] = i;
    for (int i = 0; i < 4; i++)
        if (g_sdl[i]) out[n++] = 4 + i;
    for (int i = n; i < 8; i++) out[i] = -1;
    return n;
}

int pad_kind(int port) {
    if (port >= 4 && port < 8) {
        std::lock_guard<std::mutex> l(g_mx);
        return g_sdl_kind[port - 4] < 0 ? PADKIND_XBOX : g_sdl_kind[port - 4];
    }
    return PADKIND_XBOX;
}

int pads_main_kind() {
    int tmp[8];
    pads_connected(tmp);
    return g_main_kind;
}

bool pads_ui_nintendo() {
    int tmp[8];
    pads_connected(tmp);
    return g_ui_nintendo;
}

static SDL_Gamepad* sdl_pad(int port) {
    if (port < 4 || port >= 8) return nullptr;
    SDL_JoystickID id;
    {
        std::lock_guard<std::mutex> l(g_mx);
        id = g_sdl[port - 4];
    }
    return id ? SDL_GetGamepadFromID(id) : nullptr;  // ouverte par aurora
}

static SHORT axis(SDL_Gamepad* p, SDL_GamepadAxis a, bool flip) {
    int v = SDL_GetGamepadAxis(p, a);
    if (flip) v = -v;
    return (SHORT)(v > 32767 ? 32767 : v < -32768 ? -32768 : v);
}

bool pad_read(int port, XINPUT_GAMEPAD& g) {
    memset(&g, 0, sizeof g);
    if (port >= 0 && port < 4) {
        xinput_load();
        XINPUT_STATE st{};
        if (!pGetState || pGetState((DWORD)port, &st) != ERROR_SUCCESS) return false;
        g = st.Gamepad;
        return true;
    }
    SDL_Gamepad* p = sdl_pad(port);
    if (!p || !SDL_GamepadConnected(p)) return false;
    WORD b = 0;
    // boutons de face : d'après le nom imprimé (Switch : A à droite)
    static const SDL_GamepadButton face[4] = {SDL_GAMEPAD_BUTTON_SOUTH, SDL_GAMEPAD_BUTTON_EAST, SDL_GAMEPAD_BUTTON_WEST,
                                              SDL_GAMEPAD_BUTTON_NORTH};
    static const WORD pos[4] = {XINPUT_GAMEPAD_A, XINPUT_GAMEPAD_B, XINPUT_GAMEPAD_X, XINPUT_GAMEPAD_Y};
    for (int i = 0; i < 4; i++) {
        if (!SDL_GetGamepadButton(p, face[i])) continue;
        switch (SDL_GetGamepadButtonLabel(p, face[i])) {
        case SDL_GAMEPAD_BUTTON_LABEL_A:
        case SDL_GAMEPAD_BUTTON_LABEL_CROSS: b |= XINPUT_GAMEPAD_A; break;
        case SDL_GAMEPAD_BUTTON_LABEL_B:
        case SDL_GAMEPAD_BUTTON_LABEL_CIRCLE: b |= XINPUT_GAMEPAD_B; break;
        case SDL_GAMEPAD_BUTTON_LABEL_X:
        case SDL_GAMEPAD_BUTTON_LABEL_SQUARE: b |= XINPUT_GAMEPAD_X; break;
        case SDL_GAMEPAD_BUTTON_LABEL_Y:
        case SDL_GAMEPAD_BUTTON_LABEL_TRIANGLE: b |= XINPUT_GAMEPAD_Y; break;
        default: b |= pos[i]; break;
        }
    }
    static const struct { SDL_GamepadButton s; WORD x; } other[] = {
        {SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, XINPUT_GAMEPAD_LEFT_SHOULDER},
        {SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, XINPUT_GAMEPAD_RIGHT_SHOULDER},
        {SDL_GAMEPAD_BUTTON_LEFT_STICK, XINPUT_GAMEPAD_LEFT_THUMB},
        {SDL_GAMEPAD_BUTTON_RIGHT_STICK, XINPUT_GAMEPAD_RIGHT_THUMB},
        {SDL_GAMEPAD_BUTTON_START, XINPUT_GAMEPAD_START},
        {SDL_GAMEPAD_BUTTON_BACK, XINPUT_GAMEPAD_BACK},
        {SDL_GAMEPAD_BUTTON_DPAD_UP, XINPUT_GAMEPAD_DPAD_UP},
        {SDL_GAMEPAD_BUTTON_DPAD_DOWN, XINPUT_GAMEPAD_DPAD_DOWN},
        {SDL_GAMEPAD_BUTTON_DPAD_LEFT, XINPUT_GAMEPAD_DPAD_LEFT},
        {SDL_GAMEPAD_BUTTON_DPAD_RIGHT, XINPUT_GAMEPAD_DPAD_RIGHT},
    };
    for (const auto& o : other)
        if (SDL_GetGamepadButton(p, o.s)) b |= o.x;
    g.wButtons = b;
    g.bLeftTrigger = (BYTE)(SDL_GetGamepadAxis(p, SDL_GAMEPAD_AXIS_LEFT_TRIGGER) * 255 / 32767);
    g.bRightTrigger = (BYTE)(SDL_GetGamepadAxis(p, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER) * 255 / 32767);
    g.sThumbLX = axis(p, SDL_GAMEPAD_AXIS_LEFTX, false);
    g.sThumbLY = axis(p, SDL_GAMEPAD_AXIS_LEFTY, true);  // SDL : vers le bas positif
    g.sThumbRX = axis(p, SDL_GAMEPAD_AXIS_RIGHTX, false);
    g.sThumbRY = axis(p, SDL_GAMEPAD_AXIS_RIGHTY, true);
    return true;
}

void pad_rumble(int port, WORD low, WORD high) {
    if (port >= 0 && port < 4) {
        xinput_load();
        if (pSetState) {
            XINPUT_VIBRATION v{low, high};
            pSetState((DWORD)port, &v);
        }
        return;
    }
    if (SDL_Gamepad* p = sdl_pad(port)) SDL_RumbleGamepad(p, low, high, (low || high) ? 5000 : 0);
}
