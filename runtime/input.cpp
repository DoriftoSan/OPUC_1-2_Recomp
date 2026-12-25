// Wiimote + Nunchuk virtuels pilotés par une manette XInput (Xbox), avec
// repli clavier. Remplace KPAD/WPAD : la pile Bluetooth n'est jamais lancée.
//
// Correspondance (manette Xbox -> Wii) :
//   stick gauche  -> stick du Nunchuk          en jeu : X -> A, A -> B, B -> secouer
//   croix         -> croix de la Wiimote       menus  : A -> A, B -> B, X -> A
//   Y             -> secouer le Nunchuk        LB -> C        clic stick gauche -> Z
//   LT            -> esquive (A + B ensemble), en jeu seulement
//   RB            -> 1          RT -> lancer de ligne   Start -> +     Back -> -
//   stick droit -> inclinaison de la Wiimote (pas de bouton HOME)
// Plusieurs joueurs : la Wiimote du canal N est la N-ième manette Xbox branchée (dans l'ordre des
// ports XInput) ; le clavier sert au joueur 1 sans manette (test : OPUC_KBD_P2=1, Tab = clavier au joueur 1 / 2).
// Clavier (repli) : ZQSD/flèches = stick, Espace = A, Maj = B, E = secouer,
//   R = secouer Nunchuk, A = esquive, C = C, Ctrl = Z, 1/2, Entrée = +, Retour = -,
//   IJKL = croix, F = lancer de ligne.
// Ce sont les touches par défaut : toutes se réassignent dans le menu F10 (bindings.h).
#include <windows.h>
#include <xinput.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <vector>

#include "events.h"
#include "memory.h"
#include "hle.h"
#include "settings.h"

// ---- boutons WPAD ---------------------------------------------------------------
enum : uint32_t {
    BTN_LEFT = 0x0001, BTN_RIGHT = 0x0002, BTN_DOWN = 0x0004, BTN_UP = 0x0008, BTN_PLUS = 0x0010,
    BTN_2 = 0x0100, BTN_1 = 0x0200, BTN_B = 0x0400, BTN_A = 0x0800, BTN_MINUS = 0x1000,
    BTN_Z = 0x2000, BTN_C = 0x4000, BTN_HOME = 0x8000,
};
enum : uint8_t { DEV_CORE = 0, DEV_FREESTYLE = 1, DEV_NOT_FOUND = 0xFD };

// ---- manettes : pads.cpp (Xbox par XInput, PlayStation et Switch Pro par SDL) ------------
#include "pads.h"

struct VirtualRemote {
    uint32_t hold = 0;
    float stick_x = 0, stick_y = 0;    // Nunchuk, -1..1
    float tilt_x = 0, tilt_y = 0;      // inclinaison de la Wiimote (stick droit), -1..1
    bool shake_remote = false, shake_nunchuk = false;
    bool cast = false;                 // lancer de ligne (pêche) : RT / F
};

static float deadzone(SHORT v, int dz) {
    if (std::abs(v) < dz) return 0.f;
    float f = (v > 0 ? v - dz : v + dz) / (32767.f - dz);
    return std::fmax(-1.f, std::fmin(1.f, f));
}

static bool key(int vk) { return vk > 0 && (GetAsyncKeyState(vk) & 0x8000) != 0; }

// En jeu : X = A, A = B, B = secouer. Dans les menus (tout ce qui n'est pas le jeu : menus,
// écran titre, dialogues…) : A = A, B = B. Voir in_gameplay() plus bas. Un bouton garde la
// disposition en vigueur au moment de l'appui jusqu'à son relâchement.
static bool in_gameplay();

// Manettes branchées (pads.cpp : Xbox puis PlayStation / Switch), revues environ une fois par seconde
// (interroger un port XInput vide coûte cher). Wiimote du canal N = N-ième manette de la liste.
static const bool g_kbd_only = getenv("OPUC_KBD") != nullptr;   // diagnostic : ignorer les manettes
static const bool g_kbd_p2 = getenv("OPUC_KBD_P2") != nullptr;  // test : Tab passe le clavier au joueur 2
static int g_pads[4] = {-1, -1, -1, -1};
static uint64_t g_pads_at = ~0ull;
static uint64_t g_kpad_reads = 0;  // lectures KPAD du joueur 1 (une par image)

static void refresh_pads() {
    if (g_pads_at != ~0ull && g_kpad_reads - g_pads_at < 60) return;
    g_pads_at = g_kpad_reads;
    int all[8], pads[4] = {-1, -1, -1, -1};
    const int n = g_kbd_only ? 0 : std::min(4, pads_connected(all));
    for (int i = 0; i < n; i++) pads[i] = all[i];
    static bool first = true;
    if (first || memcmp(pads, g_pads, sizeof pads) != 0) {
        first = false;
        fprintf(stderr, "[input] manettes : %d (ports %d %d %d %d ; 0-3 XInput, 4-7 SDL)\n", n, pads[0], pads[1], pads[2], pads[3]);
        void diag_printf(const char* fmt, ...);
        diag_printf("joueurs (une Wiimote virtuelle par manette) : %d ; ports %d %d %d %d (0-3 XInput, 4-7 SDL)", n, pads[0], pads[1],
                    pads[2], pads[3]);
        memcpy(g_pads, pads, sizeof pads);
    }
}

static int pad_of(int chan) { return chan >= 0 && chan < 4 ? g_pads[chan] : -1; }
// clavier : joueur 1 sans manette ; test OPUC_KBD_P2 : Tab fait passer le clavier du joueur 1 au
// joueur 2 et inversement (le joueur 2 reste alors toujours branché)
static bool g_kbd_on_p2 = false;
static bool kbd_chan(int chan) {
    if (chan == 1 && g_kbd_p2) return g_kbd_on_p2;
    return chan == 0 && g_pads[0] < 0 && !g_kbd_on_p2;
}
static void kbd_toggle_poll() {
    static bool prev = false;
    const bool down = g_kbd_p2 && (GetAsyncKeyState(VK_TAB) & 0x8000) != 0;
    if (down && !prev) {
        g_kbd_on_p2 = !g_kbd_on_p2;
        fprintf(stderr, "[input] clavier -> joueur %d%c", g_kbd_on_p2 ? 2 : 1, 10);
    }
    prev = down;
}
static bool chan_connected(int chan) {
    refresh_pads();
    return chan == 0 || pad_of(chan) >= 0 || (chan == 1 && g_kbd_p2);
}

static uint32_t g_player_ctrl = 0;          // objet du joueur (crochet « player »)
uint32_t input_player_ctrl() { return g_player_ctrl; }
static uint64_t g_player_seen = 0, g_player_multi = 0;

// Animation d'esquive (A + B) du personnage du joueur : 0x28 (numéro d'animation en +0x84C,
// comme les boss). Seulement à un joueur : avec plusieurs, on ne sait pas lequel est lequel.
static constexpr uint32_t MOTION_DODGE = 0x28;
static bool player_dodging(int chan) {
    if (chan != 0) return false;
    const uint64_t now = GetTickCount64();
    if (now - g_player_seen > 500 || now - g_player_multi < 3000) return false;
    auto ok = [](uint32_t a) { return (a >= 0x80000000u && a < 0x81800000u) || (a >= 0x90000000u && a < 0x94000000u); };
    if (!ok(g_player_ctrl)) return false;
    const uint32_t c = mem_r32(g_player_ctrl + 136);
    return ok(c) && mem_r32(c + 0x84C) == MOTION_DODGE;
}
// diagnostic (OPUC_INPUT_TRACE=1 -> input_trace.txt) : appuis LT et animation (+0x84C) des
// personnages 0..3 de la table des personnages
static void input_trace(bool lt) {
    static const bool on = getenv("OPUC_INPUT_TRACE") != nullptr;
    if (!on) return;
    static FILE* f = fopen("input_trace.txt", "w");
    static uint64_t t0 = GetTickCount64();
    static bool prev_lt = false;
    static uint32_t prev_m[8] = {~0u, ~0u, ~0u, ~0u, ~0u, ~0u, ~0u, ~0u}, prev_o[8], prev_tbl;
    if (!f) return;
    const double t = (GetTickCount64() - t0) / 1000.0;
    if (lt != prev_lt) fprintf(f, "%8.3f LT %s\n", t, lt ? "appui" : "relâché");
    prev_lt = lt;
    // objet du joueur (lecteur de mouvements, r3) et son personnage (+136) : mots qui changent
    // rarement (moins de 200 fois), pour trouver l'état « esquive »
    {
        auto ok = [](uint32_t a) { return (a >= 0x80000000u && a < 0x81800000u) || (a >= 0x90000000u && a < 0x94000000u); };
        struct W { uint32_t addr = 0; uint32_t prev[0x800]; uint16_t cnt[0x800]; };
        static W w[2];
        const uint32_t objs[2] = {g_player_ctrl, ok(g_player_ctrl) ? mem_r32(g_player_ctrl + 136) : 0};
        const uint32_t sizes[2] = {0x400, 0x2000};
        for (int k = 0; k < 2; k++) {
            const uint32_t o = objs[k];
            if (!ok(o)) continue;
            const uint32_t n = sizes[k] / 4;
            if (w[k].addr != o) {
                fprintf(f, "%8.3f %s = %08X\n", t, k ? "personnage" : "joueur", o);
                w[k].addr = o;
                for (uint32_t i = 0; i < n; i++) w[k].prev[i] = mem_r32(o + i * 4), w[k].cnt[i] = 0;
                continue;
            }
            for (uint32_t i = 0; i < n; i++) {
                const uint32_t v = mem_r32(o + i * 4);
                if (v == w[k].prev[i]) continue;
                if (w[k].cnt[i] < 0xFFFF) w[k].cnt[i]++;
                if (w[k].cnt[i] <= 200)
                    fprintf(f, "%8.3f %s+%X : %08X -> %08X\n", t, k ? "perso" : "joueur", i * 4, w[k].prev[i], v);
                w[k].prev[i] = v;
            }
        }
    }
    static const uint32_t tblp = game_addr("CHARA_TABLE_PTR");
    const uint32_t tbl = mem_r32(tblp);
    if (tbl != prev_tbl) fprintf(f, "%8.3f table %08X\n", t, tbl);
    prev_tbl = tbl;
    if (tbl < 0x80000000u || tbl >= 0x81800000u) return;
    for (int i = 0; i < 8; i++) {
        const uint32_t o = mem_r32(tbl + i * 4);
        static uint32_t raw[8];
        if (o != raw[i]) fprintf(f, "%8.3f entrée %d = %08X\n", t, i, o);
        raw[i] = o;
        if (!((o >= 0x80000000u && o < 0x81800000u) || (o >= 0x90000000u && o < 0x94000000u))) {
            if (prev_o[i]) fprintf(f, "%8.3f perso %d absent (%08X)\n", t, i, o);
            prev_o[i] = 0;
            continue;
        }
        const uint32_t m = mem_r32(o + 0x84C);
        if (o != prev_o[i] || m != prev_m[i]) fprintf(f, "%8.3f perso %d (%08X) animation %X\n", t, i, o, m);
        prev_o[i] = o;
        prev_m[i] = m;
    }
    fflush(f);
}

// Esquive (A + B) : seulement si l'appui a commencé en jeu, jusqu'à son relâchement.
// Pendant une esquive, LT n'envoie rien : le jeu prendrait le A d'un nouvel A + B pour une
// attaque qui annule la fin de l'esquive. Un appui fait pendant l'esquive est gardé et envoyé
// (A + B pendant 80 ms) dès qu'elle se termine : esquives enchaînées. LT maintenu ne relance pas
// d'esquive.
struct DodgeState {
    bool latched = false, game_at_press = false, pending = false, held_blocked = false;
    uint64_t burst_end = 0;
};
static void dodge(bool down, DodgeState& d, bool game, VirtualRemote& r, int chan) {
    input_trace(down);
    const bool dodging = game && player_dodging(chan);
    if (down && !d.latched) {
        d.game_at_press = game;
        d.held_blocked = false;
        if (dodging) d.pending = true;
    }
    d.latched = down;
    if (!down) d.held_blocked = false;
    if (dodging) {
        if (down) d.held_blocked = true;
        return;
    }
    const uint64_t now = GetTickCount64();
    if (d.pending) {
        d.pending = false;
        if (game) d.burst_end = now + 80;
    }
    if (now < d.burst_end || (down && d.game_at_press && !d.held_blocked)) r.hold |= BTN_A | BTN_B;
}

// Actions identiques à la manette et au clavier.
template <class F> static void common(F on, VirtualRemote& r) {
    if (on(ACT_UP)) r.hold |= BTN_UP;
    if (on(ACT_DOWN)) r.hold |= BTN_DOWN;
    if (on(ACT_LEFT)) r.hold |= BTN_LEFT;
    if (on(ACT_RIGHT)) r.hold |= BTN_RIGHT;
    if (on(ACT_Z)) r.hold |= BTN_Z;
    if (on(ACT_C)) r.hold |= BTN_C;
    if (on(ACT_1)) r.hold |= BTN_1;
    if (on(ACT_2)) r.hold |= BTN_2;
    if (on(ACT_PLUS)) r.hold |= BTN_PLUS;  // pas de HOME
    if (on(ACT_MINUS)) r.hold |= BTN_MINUS;
    r.shake_nunchuk = on(ACT_NUNCHUK);
    r.cast = on(ACT_CAST);
}

// Diagnostic (OPUC_SCRIPT=fichier) : appuis de boutons programmés pour piloter le jeu sans
// joueur. Une ligne par appui : « <ms depuis le lancement> <bouton>[+<bouton>…] [durée ms] »,
// boutons A B 1 2 PLUS MINUS UP DOWN LEFT RIGHT Z C ; « # » = commentaire.
// Sticks à fond : SU SD SL SR (stick gauche), TU TD TL TR (stick droit) ; RT = gâchette droite.
enum : uint32_t { SCR_SU = 1u << 16, SCR_SD = 1u << 17, SCR_SL = 1u << 18, SCR_SR = 1u << 19,
                  SCR_TU = 1u << 20, SCR_TD = 1u << 21, SCR_TL = 1u << 22, SCR_TR = 1u << 23,
                  SCR_RT = 1u << 24, SCR_STICKS = 0x1FF0000u };  // RT : gâchette « cast » (pêche, course)
struct ScriptPress {
    uint64_t t, dur;
    uint32_t btn;
    bool snap = false, done = false;  // SNAP : copie de MEM1 et MEM2 dans snap_<ms>.bin
    uint32_t watch = 0;               // WATCH=adresse : surveille 4 octets (opuc_watch.txt)
    bool rel = false;  // "+ms" : relatif au premier affichage du livre des sauvegardes (g_script_sync) ;
                       // les lignes absolues ne servent plus une fois le livre affiché
    bool logged = false;  // départ écrit dans le journal
};
uint64_t g_script_sync = 0;  // GetTickCount64 du premier affichage du livre (kaizo_saves.cpp)
static uint32_t script_buttons() {
    static std::vector<ScriptPress> list = [] {
        std::vector<ScriptPress> v;
        const char* path = getenv("OPUC_SCRIPT");
        FILE* f = path ? fopen(path, "r") : nullptr;
        if (!f) return v;
        char line[256];
        while (fgets(line, sizeof line, f)) {
            unsigned long long t = 0, d = 120;
            char names[128] = {};
            const bool rel = line[0] == '+';
            if (line[0] == '#' || sscanf(line + rel, "%llu %127s %llu", &t, names, &d) < 2) continue;
            uint32_t btn = 0;
            for (char* n = strtok(names, "+"); n; n = strtok(nullptr, "+")) {
                static const struct { const char* n; uint32_t b; } k[] = {
                    {"A", BTN_A}, {"B", BTN_B}, {"1", BTN_1}, {"2", BTN_2}, {"PLUS", BTN_PLUS}, {"MINUS", BTN_MINUS},
                    {"UP", BTN_UP}, {"DOWN", BTN_DOWN}, {"LEFT", BTN_LEFT}, {"RIGHT", BTN_RIGHT}, {"Z", BTN_Z}, {"C", BTN_C},
                    {"SU", SCR_SU}, {"SD", SCR_SD}, {"SL", SCR_SL}, {"SR", SCR_SR},
                    {"TU", SCR_TU}, {"TD", SCR_TD}, {"TL", SCR_TL}, {"TR", SCR_TR}, {"RT", SCR_RT}};
                for (auto& e : k)
                    if (!strcmp(n, e.n)) btn |= e.b;
            }
            const char* w = strstr(line, "WATCH=");
            v.push_back({t, d, btn, strstr(line, "SNAP") != nullptr, false, w ? (uint32_t)strtoul(w + 6, nullptr, 16) : 0, rel});
        }
        fclose(f);
        fprintf(stderr, "[script] %zu appuis%c", v.size(), 10);
        return v;
    }();
    if (list.empty()) return 0;
    static const uint64_t t0 = GetTickCount64();
    const uint64_t abs_now = GetTickCount64(), now0 = abs_now - t0;
    uint32_t b = 0;
    for (auto& p : list) {
        if (p.rel != (g_script_sync != 0)) continue;
        const uint64_t now = p.rel ? abs_now - g_script_sync : now0;
        if (now >= p.t && now < p.t + p.dur) b |= p.btn;
        if (now >= p.t && !p.logged) { p.logged = true; fprintf(stderr, "[script] %s%llu : %08X%c", p.rel ? "+" : "", (unsigned long long)p.t, p.btn, 10); }
        if (p.watch && now >= p.t) {
            void watch_mem(uint32_t addr, int32_t len);
            watch_mem(p.watch, 4);
            p.watch = 0;
        }
        if (p.snap && !p.done && now >= p.t) {
            p.done = true;
            void capture_window(uint64_t frame);
            capture_window(100000000ull + p.t);  // image_1000XXXXX.bmp : capture au moment du SNAP
            char name[64];
            snprintf(name, sizeof name, "snap_%llu.bin", (unsigned long long)p.t);
            if (FILE* f = fopen(name, "wb")) {
                fwrite(g_base + 0x80000000u, 1, 0x01800000u, f);
                fwrite(g_base + 0x90000000u, 1, 0x04000000u, f);
                fclose(f);
            }
        }
    }
    return b;
}

static VirtualRemote poll_remote(int chan) {
    VirtualRemote r;
    if (menu_blocks_game_input()) return r;  // menu F10 ouvert (ou touches encore enfoncées)
    XINPUT_GAMEPAD g{};
    const int pad = pad_of(chan);
    if (pad >= 0 && pad_read(pad, g)) {
        void diag_pad_raw(int port, const XINPUT_GAMEPAD& g);
        diag_pad_raw(pad, g);  // diagnostic.txt
        const int* pb = g_settings.pad_bind;
        auto on = [&](int a) { return pad_input_down(g, pb[a]); };
        static bool latched_c[4][3], game_at_press_c[4][3];  // actions A, B, secouer (par joueur)
        static DodgeState dodge_c[4];                          // esquive (LT), par joueur
        bool* latched = latched_c[chan];
        bool* game_at_press = game_at_press_c[chan];
        const bool game = in_gameplay();
        const int face[3] = {ACT_A, ACT_B, ACT_SHAKE};
        bool g3[3];
        for (int i = 0; i < 3; i++) {
            const bool down = on(face[i]);
            if (down && !latched[i]) game_at_press[i] = game;
            latched[i] = down;
            g3[i] = game_at_press[i];
        }
        if (on(ACT_A)) r.hold |= BTN_A;
        if (on(ACT_B)) r.hold |= g3[1] ? BTN_B : BTN_A;
        if (on(ACT_SHAKE) && !g3[2]) r.hold |= BTN_B;
        r.shake_remote = on(ACT_SHAKE) && g3[2];
        dodge(on(ACT_DODGE), dodge_c[chan], game, r, chan);
        common(on, r);
        r.stick_x = deadzone(g.sThumbLX, XINPUT_GAMEPAD_LEFT_THUMB_DEADZONE);
        r.stick_y = deadzone(g.sThumbLY, XINPUT_GAMEPAD_LEFT_THUMB_DEADZONE);
        r.tilt_x = deadzone(g.sThumbRX, XINPUT_GAMEPAD_RIGHT_THUMB_DEADZONE);
        r.tilt_y = deadzone(g.sThumbRY, XINPUT_GAMEPAD_RIGHT_THUMB_DEADZONE);
        return r;
    }
    if (!kbd_chan(chan)) return r;  // clavier : un seul joueur
    const int* kb = g_settings.key_bind;
    auto on = [&](int a) { return key(kb[a]); };
    if (on(ACT_A)) r.hold |= BTN_A;
    if (on(ACT_B)) r.hold |= BTN_B;
    r.shake_remote = on(ACT_SHAKE);
    static DodgeState kdodge;
    dodge(on(ACT_DODGE), kdodge, in_gameplay(), r, chan);
    common(on, r);
    if (r.tilt_x == 0.f && r.tilt_y == 0.f) {  // pavé numérique : 8 4 2 6
        r.tilt_x = (key(VK_NUMPAD6) ? 1.f : 0.f) - (key(VK_NUMPAD4) ? 1.f : 0.f);
        r.tilt_y = (key(VK_NUMPAD8) ? 1.f : 0.f) - (key(VK_NUMPAD2) ? 1.f : 0.f);
    }
    // les flèches doublent le stick, sauf si elles sont assignées à une autre action
    auto arrow = [&](int vk) {
        for (int i = 0; i < ACT_COUNT; i++)
            if (kb[i] == vk) return false;
        return key(vk);
    };
    r.stick_x = (on(ACT_MOVE_RIGHT) || arrow(VK_RIGHT) ? 1.f : 0.f) - (on(ACT_MOVE_LEFT) || arrow(VK_LEFT) ? 1.f : 0.f);
    r.stick_y = (on(ACT_MOVE_UP) || arrow(VK_UP) ? 1.f : 0.f) - (on(ACT_MOVE_DOWN) || arrow(VK_DOWN) ? 1.f : 0.f);
    return r;
}

// ---- état par canal ----------------------------------------------------------------
// Détection de la secousse par le jeu, lue dans le code ; plusieurs lecteurs coexistent :
//  - classificateur de gestes (fn_80025CA4 / fn_8002572C), utilisé par ex. par le filet :
//    traite chaque mesure rendue par KPADRead ; geste sur une mesure avec |acc| > 2 g,
//    acc.y > 1,7 g et acc.x < 0,5 g, transmis au jeu seulement après 20 mesures sans
//    |acc| > 2 g (ou 28 mesures) ;
//  - compteur de mouvement continu (|acc| > 1,1 g), comparé à des valeurs exactes une fois
//    par image (134, 144, 210…) -> une mesure par image en régime ;
//  - attaque, aspirateur… (fn_80056xxx, fn_804CC7xx) : la mesure la plus récente, une
//    fois par image ; action à chaque passage de |acc| au-dessus de 3 g (front montant).
// Secousse simulée : des pics à +3,2 g (|acc| 3,2 g) et, entre eux, un mouvement entre
// 1,1 et 2 g. À l'appui : le pic seul (vu par tous les lecteurs), puis une rafale de 20
// mesures calmes (16 + 4) pour que le geste soit transmis dès la 3e image ; ensuite un pic
// toutes les SHAKE_PERIOD images tant que la touche est maintenue.
static constexpr int MAX_SAMPLES = 16;
static constexpr int64_t SHAKE_FIRST_GAP = 21;        // mesures entre le 1er et le 2e pic
static constexpr int64_t SHAKE_PERIOD = 10;           // puis un pic toutes les 10 images (6/s)
static constexpr int SHAKE_BURST[] = {1, 16, 4};      // mesures rendues aux 3 premières images

struct Shake {
    bool on = false;
    int64_t start = 0;  // numéro de la mesure du premier pic
    int burst = 0;      // image de la rafale en cours
};

// ---- lancer de ligne (pêche) ------------------------------------------------------------
// Le jeu (fn_80037A60) calcule la puissance au relâchement de A avec fn_80025494 : sur
// l'historique des 60 dernières normes |acc|, la dernière série de mesures > 1,5 g est
// sommée avec un amortissement (s = s*0,98 + |acc|), puis multipliée par 0,9 par mesure
// calme écoulée depuis la fin du geste. Puissance = s/4, lancer si elle vaut au moins 12,
// sans plafond (18 est un plancher dans certains cas). Simulation : RT maintenu = A maintenu + jauge qui oscille ; au
// relâchement, 15 mesures du geste (A encore enfoncé) puis, à l'image suivante, une
// dernière mesure du geste avec A relâché -> aucune mesure calme entre les deux.
static constexpr int CAST_SAMPLES = 15;
static constexpr float CAST_MIN = 12.3f, CAST_MAX = 45.f;  // puissance visée (jauge 0..1) ; 36 avant, 60 trop fort
static constexpr double CAST_HALF_PERIOD = 1.1;           // secondes du minimum au maximum
static constexpr double CAST_EASE_LIN = 0.35;                // part linéaire du mouvement de la jauge

struct Cast {
    int phase = 0;      // 0 repos, 1 RT maintenu, 2 geste envoyé (A relâché à l'image suivante)
    double t0 = 0;      // début de l'appui (s)
    int64_t from = 0, to = -1;  // mesures du geste
    float v = 0;        // |acc| de chaque mesure du geste
};

struct ChanState {
    uint32_t prev_hold = 0;
    int64_t clock = 0;  // numéro de la mesure la plus récente
    Shake remote, nunchuk;
    Cast cast;
    float prev_grav[3] = {0.f, -1.f, 0.f};
    bool prev_cast = false;
};

// Canne à pêche prête : le contrôleur de pêche du jeu (fn_80037A60) ne tourne que pendant
// la pêche ; sa phase (r25+28) vaut 0 tant que la ligne n'est pas lancée. Le crochet
// « fishing » (config/ROUPAF/hooks.txt) la relève à chaque image : RT n'agit que si le
// contrôleur a tourné récemment en phase 0.
static uint64_t g_fish_stamp = ~0ull >> 1;   // lecture KPAD lors du dernier passage du contrôleur
static uint32_t g_fish_phase = 0xFFFFFFFFu;
PPC_FUNC(ppc_hook_fishing) {
    g_fish_phase = mem_r32(ctx.r[25] + 28);
    g_fish_stamp = g_kpad_reads;
}
static bool fishing_ready() { return g_fish_phase == 0 && g_kpad_reads - g_fish_stamp <= 3; }

// Jeu ou menu : deux lecteurs de la manette du jeu (fn_80040178, mouvements du joueur, et
// fn_804CC5B8, secousses des attaques) tournent à chaque image en jeu et jamais dans les
// menus (traces de fréquence OPUC_TRACE_FN) ; crochet « gameplay » à leur entrée. La pêche
// (contrôleur de pêche) compte comme du jeu. À l'ouverture d'un menu, le jeu continue ~1 s
// pendant l'animation, la disposition « menu » arrive ensuite.
static uint64_t g_play_stamp = ~0ull >> 1;
// g_player_ctrl : objet du lecteur de mouvements (diagnostic), déclaré plus haut
PPC_FUNC(ppc_hook_gameplay) { g_play_stamp = g_kpad_reads; }
// Lecteur de mouvements du joueur (crochet « player ») : idem, et r3 = objet du joueur (son
// personnage en +136). Plusieurs objets différents vus en moins de 2 s = plusieurs joueurs.
PPC_FUNC(ppc_hook_player) {
    g_play_stamp = g_kpad_reads;
    const uint64_t now = GetTickCount64();
    if (ctx.r[3] != g_player_ctrl && now - g_player_seen < 2000) g_player_multi = now;
    g_player_ctrl = ctx.r[3];
    g_player_seen = now;
    void nuz_player_tick(PPCContext & ctx, uint8_t * base, uint32_t ctrl);
    nuz_player_tick(ctx, base, ctx.r[3]);
}
// Messages du gestionnaire de sauvegarde (« Sauvegarder ? » aux changements de groupe…) : ils
// s'affichent par-dessus le jeu, dont le lecteur de mouvements tourne encore -> on force la
// disposition menu tant que le gestionnaire attend une réponse.
static uint64_t g_menu_stamp = ~0ull >> 1;
PPC_FUNC(ppc_hook_savemenu) { g_menu_stamp = g_kpad_reads; }
static bool in_gameplay() {
    if (g_kpad_reads - g_menu_stamp <= 3) return false;
    return g_kpad_reads - g_play_stamp <= 3 || g_kpad_reads - g_fish_stamp <= 3;
}

// Jauge affichée par le menu (menu.cpp) : -1 si absente, sinon 0..1.
static std::atomic<float> g_cast_gauge{-1.f};
static std::atomic<double> g_cast_shown_until{0.0};
float input_cast_gauge() { return g_cast_gauge.load(std::memory_order_relaxed); }

static double now_s() {
    static LARGE_INTEGER f = [] { LARGE_INTEGER x; QueryPerformanceFrequency(&x); return x; }();
    LARGE_INTEGER c;
    QueryPerformanceCounter(&c);
    return (double)c.QuadPart / (double)f.QuadPart;
}
static ChanState g_chan[4];

static void wf(uint32_t a, float f) {
    uint32_t v;
    memcpy(&v, &f, 4);
    mem_w32(a, v);
}

static constexpr uint32_t KPAD_SIZE = 0xB0;  // taille d'un KPADStatus dans ce SDK

// Gravité vue par la Wiimote inclinée (stick droit) : à plat, acc = (0, -1, 0) ; rouler
// à gauche/droite la fait passer sur x, lever/baisser le bout sur z.
static constexpr float TILT_MAX = 1.45f;  // ~83°
static void tilt_gravity(float tx, float ty, float g[3]) {
    const float roll = -tx * TILT_MAX, pitch = ty * TILT_MAX;  // sens vérifié en jeu
    g[0] = std::sin(roll) * std::cos(pitch);
    g[1] = -std::cos(roll) * std::cos(pitch);
    g[2] = -std::sin(pitch);
}

static void shake_acc(const Shake& sh, int64_t t, float acc[3], const float* grav = nullptr) {
    acc[0] = 0.f; acc[1] = -1.f; acc[2] = 0.f;
    if (!sh.on || t < sh.start) {
        if (grav) { acc[0] = grav[0]; acc[1] = grav[1]; acc[2] = grav[2]; }
        return;
    }
    const int64_t p = t - sh.start;
    const bool peak = p == 0 || (p >= SHAKE_FIRST_GAP && (p - SHAKE_FIRST_GAP) % SHAKE_PERIOD == 0);
    if (peak) acc[1] = 3.2f;                       // pic : geste + front au-dessus de 3 g
    else acc[1] = (p & 1) ? -1.8f : 1.5f;          // mouvement entre 1,1 et 2 g
}

// Nombre de mesures nouvelles pour cette image, et mise à jour de l'état de secousse.
static int shake_update(Shake& sh, bool pressed, int64_t clock) {
    if (pressed && !sh.on) {
        sh.on = true;
        sh.burst = 0;
        sh.start = clock + 1;  // premier pic = seule mesure de la 1re image
    }
    if (!pressed) sh.on = false;
    if (sh.on && sh.burst < (int)(sizeof SHAKE_BURST / sizeof SHAKE_BURST[0])) return SHAKE_BURST[sh.burst++];
    return 1;
}

static float len3(const float a[3]) { return std::sqrt(a[0] * a[0] + a[1] * a[1] + a[2] * a[2]); }
static float dist3(const float a[3], const float b[3]) {
    float d[3] = {a[0] - b[0], a[1] - b[1], a[2] - b[2]};
    return len3(d);
}

// Remplit jusqu'à `len` mesures (la plus récente en tête) ; renvoie le nombre de
// nouvelles mesures (1 par image, sauf rafale au début d'une secousse).
static int fill_status(int chan, uint32_t buf, uint32_t len) {
    const int n = (int)std::min<uint32_t>(len, MAX_SAMPLES);
    if (!chan_connected(chan)) {
        memset(g_base + buf, 0, KPAD_SIZE);
        g_base[buf + 0x5C] = DEV_NOT_FOUND;
        g_base[buf + 0x5D] = (uint8_t)-1;  // WPAD_ERR_NO_CONTROLLER
        return 0;
    }
    ChanState& cs = g_chan[chan];
    if (chan == 0) {  // horloge des dispositions jeu/menu : une lecture du joueur 1 par image
        void fntrace_poll();
        fntrace_poll();  // diagnostic OPUC_TRACE_FN (F8)
        g_kpad_reads++;
        kbd_toggle_poll();
    }
    VirtualRemote r = poll_remote(chan);
    if (chan == 0) {  // diagnostic OPUC_SCRIPT
        const uint32_t sb = script_buttons();
        r.hold |= sb & ~SCR_STICKS;
        if (sb & (SCR_SU | SCR_SD | SCR_SL | SCR_SR)) {
            r.stick_x = (sb & SCR_SR ? 1.f : 0.f) - (sb & SCR_SL ? 1.f : 0.f);
            r.stick_y = (sb & SCR_SU ? 1.f : 0.f) - (sb & SCR_SD ? 1.f : 0.f);
        }
        if (sb & (SCR_TU | SCR_TD | SCR_TL | SCR_TR)) {
            r.tilt_x = (sb & SCR_TR ? 1.f : 0.f) - (sb & SCR_TL ? 1.f : 0.f);
            r.tilt_y = (sb & SCR_TU ? 1.f : 0.f) - (sb & SCR_TD ? 1.f : 0.f);
        }
        if (sb & SCR_RT) r.cast = true;
    }
    // Caméra au stick droit (camera.cpp) : en jeu, hors pêche, le stick droit (pavé numérique au
    // clavier) tourne la caméra au lieu d'incliner la Wiimote, qui ne sert qu'à la pêche.
    if (chan == 0) {
        const bool fishing = g_kpad_reads - g_fish_stamp <= 3;
        const bool cam = g_settings.cam_stick && in_gameplay() && !fishing;
        void camera_stick_set(float x, float y, uint64_t frame, bool z_pressed);
        static bool prev_z = false;
        const bool z = (r.hold & BTN_Z) != 0;
        camera_stick_set(cam ? r.tilt_x : 0.f, cam ? r.tilt_y : 0.f, g_kpad_reads, z && !prev_z && in_gameplay());
        if (cam) r.tilt_x = r.tilt_y = 0.f;
        prev_z = z;
    }
    {
        void diag_remote(int chan, uint32_t hold, bool shake_remote, bool shake_nunchuk, bool game, bool dodging);
        diag_remote(chan, r.hold, r.shake_remote, r.shake_nunchuk, in_gameplay(), player_dodging(chan));  // diagnostic.txt
    }
    if (static const bool trace = getenv("OPUC_TRACE_INPUT") != nullptr; trace) {
        static int prev_game = -1;
        const bool game = in_gameplay();
        if (game != prev_game) fprintf(stderr, "[input] disposition %s%c", game ? "jeu" : "menu", 10);
        prev_game = game;
    }
    // rafale à l'appui (voir plus haut), sinon une mesure par image
    int fresh = std::min(n, std::max(shake_update(cs.remote, r.shake_remote, cs.clock),
                                     shake_update(cs.nunchuk, r.shake_nunchuk, cs.clock)));

    // lancer de ligne
    uint32_t hold = r.hold;
    Cast& ca = cs.cast;
    const double now = now_s();
    if (ca.phase == 2) {  // dernière mesure du geste, A relâché
        ca.phase = 0;
        fresh = 1;
        ca.to = cs.clock + 1;
    } else if (ca.phase == 0 && r.cast && !cs.prev_cast && fishing_ready()) {
        ca.phase = 1;
        ca.t0 = now;
    }
    if (ca.phase == 1) {
        hold |= BTN_A;
        double x = std::fmod((now - ca.t0) / CAST_HALF_PERIOD, 2.0);
        // va-et-vient accéléré vers le haut : 0,35x + 0,65x^4 -> vitesse x0,35 en bas,
        // x2,95 dans le rouge (moyenne inchangée) : un lancer parfait demande du timing
        const double tri = x <= 1.0 ? x : 2.0 - x;
        const float gauge = (float)(CAST_EASE_LIN * tri + (1.0 - CAST_EASE_LIN) * tri * tri * tri * tri);
        g_cast_gauge.store(gauge, std::memory_order_relaxed);
        if (!r.cast) {  // relâché : le geste, A encore enfoncé
            ca.phase = 2;
            const float power = CAST_MIN + gauge * (CAST_MAX - CAST_MIN);
            const float decay = (1.f - std::pow(0.98f, (float)CAST_SAMPLES)) / 0.02f;
            ca.v = 4.f * power / decay;
            fresh = std::min(n, CAST_SAMPLES);
            ca.from = cs.clock + 1;
            ca.to = cs.clock + fresh;
            g_cast_shown_until.store(now + 0.6, std::memory_order_relaxed);
            fprintf(stderr, "[input] lancer : jauge %.2f, puissance %.1f, |acc| %.2f g%c", gauge, power, ca.v, 10);
        }
    } else if (g_cast_gauge.load(std::memory_order_relaxed) >= 0.f &&
               now > g_cast_shown_until.load(std::memory_order_relaxed)) {
        g_cast_gauge.store(-1.f, std::memory_order_relaxed);
    }
    cs.prev_cast = r.cast;
    cs.clock += fresh;

    // Course sur RT (option « Courir en maintenant RT », hors pêche) : le jeu fait courir tant que C
    // du Nunchuk reste enfoncé après un double appui rapide. RT simule : C relâché 60 ms, C 50 ms, relâché
    // 60 ms, puis C enfoncé tant que RT l'est ; geste relancé à chaque reprise du stick gauche après un
    // arrêt (le relâchement initial sépare le nouveau geste du C maintenu jusque-là).
    {
        struct RunState { bool prev_rt = false, prev_move = false; double t0 = -1; };
        static RunState run_c[4];
        RunState& rs = run_c[chan & 3];
        const bool fishing_now = g_kpad_reads - g_fish_stamp <= 3;
        const bool rt = g_settings.qol_run && r.cast && in_gameplay() && !fishing_now && ca.phase == 0;
        const bool move = std::hypot(r.stick_x, r.stick_y) > 0.25f;
        if (rt && (!rs.prev_rt || (move && !rs.prev_move))) {
            rs.t0 = now;
            fprintf(stderr, "[input] course (RT) : double appui sur C, joueur %d%c", chan + 1, 10);
        }
        if (rs.t0 >= 0) {
            const double d = now - rs.t0;
            if ((d >= 0.06 && d < 0.11) || (d >= 0.17 && rt)) hold |= BTN_C;
            else if (d >= 0.17) rs.t0 = -1;  // RT relâché
        }
        rs.prev_rt = rt;
        rs.prev_move = move;
    }

    const uint32_t trig = hold & ~cs.prev_hold, release = ~hold & cs.prev_hold;
    {
        double audio_trace_time();
        double t = audio_trace_time();
        if (t >= 0 && (trig & BTN_A)) fprintf(stderr, "[voix] t=%6.2f ---- bouton A ----%c", t, 10);
    }
    cs.prev_hold = hold;

    float grav[3];
    tilt_gravity(r.tilt_x, r.tilt_y, grav);
    for (int k = 0; k < n; k++) {
        const uint32_t s = buf + (uint32_t)k * KPAD_SIZE;
        const int64_t t = cs.clock - k;
        memset(g_base + s, 0, KPAD_SIZE);
        mem_w32(s + 0x00, hold);
        mem_w32(s + 0x04, k == 0 ? trig : 0);
        mem_w32(s + 0x08, k == 0 ? release : 0);

        // accéléromètre Wiimote (gravité + secousse simulée)
        float acc[3], pacc[3];
        shake_acc(cs.remote, t, acc, grav);
        shake_acc(cs.remote, t - 1, pacc, k + 1 < n ? grav : cs.prev_grav);
        // geste du lancer : vers l'avant (axe z), hors des gestes reconnus par le classificateur
        if (t >= cs.cast.from && t <= cs.cast.to) { acc[0] = 0.f; acc[1] = 0.f; acc[2] = cs.cast.v; }
        if (t - 1 >= cs.cast.from && t - 1 <= cs.cast.to) { pacc[0] = 0.f; pacc[1] = 0.f; pacc[2] = cs.cast.v; }
        wf(s + 0x0C, acc[0]); wf(s + 0x10, acc[1]); wf(s + 0x14, acc[2]);
        wf(s + 0x18, len3(acc));
        wf(s + 0x1C, dist3(acc, pacc));

        // pointeur infrarouge (stick droit)
        wf(s + 0x20, 0.f);  // pointeur infrarouge : inutilisé par le jeu
        wf(s + 0x24, 0.f);
        wf(s + 0x34, 1.f);  // horizon
        wf(s + 0x48, 1.f);  // distance
        wf(s + 0x54, 0.f);
        wf(s + 0x58, -1.f);  // acc_vertical
        g_base[s + 0x5C] = DEV_FREESTYLE;
        g_base[s + 0x5D] = 0;
        g_base[s + 0x5E] = 0;  // dpd_valid_fg
        g_base[s + 0x5F] = 5;                                          // WPAD_FMT_FREESTYLE_ACC_DPD

        // Nunchuk
        wf(s + 0x60, r.stick_x);
        wf(s + 0x64, r.stick_y);
        float nacc[3], pnacc[3];
        shake_acc(cs.nunchuk, t, nacc);
        shake_acc(cs.nunchuk, t - 1, pnacc);
        wf(s + 0x68, nacc[0]); wf(s + 0x6C, nacc[1]); wf(s + 0x70, nacc[2]);
        wf(s + 0x74, len3(nacc));
        wf(s + 0x78, dist3(nacc, pnacc));
    }
    memcpy(cs.prev_grav, grav, sizeof grav);
    return fresh;
}

// KPADInit : rien à initialiser (pas de Bluetooth)
HLE(KPADInitEx) { fprintf(stderr, "[input] KPADInit : une Wiimote virtuelle par manette\n"); }

// KPADReadEx(chan, samples, length, err*, ?) -> nombre d'échantillons
HLE(KPADReadEx) {
    int chan = (int)ctx.r[3];
    uint32_t buf = ctx.r[4], len = ctx.r[5], err = ctx.r[6];
    if (!buf || !len || chan < 0 || chan > 3) { ctx.r[3] = 0; return; }
    const int count = fill_status(chan, buf, len);
    if (err) mem_w32(err, chan_connected(chan) ? 0 : (uint32_t)-1);
    ctx.r[3] = (uint32_t)count;
}

// WPADProbe(chan, u32* type) -> 0 si connecté, -1 sinon
// Haut-parleur de la Wiimote (NW4R snd, RemoteSpeaker) : la commande réussit toujours (callback avec
// WPAD_ERR_NONE). Sans haut-parleur, NW4R ne jouait pas les sons de la Wiimote ; avec, ils sont
// entendus sur le PC (vérifié en jeu). Les données encodées envoyées à la manette sont acceptées puis jetées.
HLE(WPADSendStreamData);
// game.dll construit avant ce changement (envoi des données Wiimote non remplacé) : haut-parleur absent,
// comme avant (l'envoi d'origine plantait sur les blocs WPAD vides)
static bool speaker_supported() {
    static const bool ok = [] {
        const uint32_t send = g_game_id[1] == 'I' ? 0x802D33E0u : 0x802C56D0u;  // UC2 / UC1
        // game.dll (launcher) : la table pointe sur un relais d'import « jmp [rip+X] » vers opuc.exe
        auto target = [](const void* f) -> const void* {
            for (int k = 0; k < 3 && f; k++) {  // relais en chaîne (jmp rel32, jmp [rip+X])
                const uint8_t* b = (const uint8_t*)f;
                int32_t d;
                if (b[0] == 0xE9) {
                    memcpy(&d, b + 1, 4);
                    f = b + 5 + d;
                } else if (b[0] == 0xFF && b[1] == 0x25) {
                    memcpy(&d, b + 2, 4);
                    f = *(const void* const*)(b + 6 + d);
                } else {
                    break;
                }
            }
            return f;
        };
        const bool r = target((const void*)ppc_lookup(send)) == target((const void*)&ppc_WPADSendStreamData);
        fprintf(stderr, "[wpad] haut-parleur de la Wiimote : %s (%p / %p)%c", r ? "son joué sur le PC" : "jeu installé avant sa prise en charge (réinstaller)",
                target((const void*)ppc_lookup(send)), target((const void*)&ppc_WPADSendStreamData), 10);
        return r;
    }();
    return ok;
}
HLE(WPADControlSpeaker) {
    const int chan = (int)ctx.r[3];
    const uint32_t cb = ctx.r[5];
    if (getenv("OPUC_TRACE_RMT")) fprintf(stderr, "[wpad] haut-parleur : manette %d, commande %u%c", chan, ctx.r[4], 10);
    if (chan < 0 || chan > 3 || !chan_connected(chan) || !speaker_supported()) { ctx.r[3] = (uint32_t)-1; return; }
    if (cb) {
        events_post([cb, chan](PPCContext& c) {
            c.r[3] = (uint32_t)chan;
            c.r[4] = 0;
            guest_call(c, cb);
        });
    }
    ctx.r[3] = 0;
}
// WPADCanSendStreamData(chan) -> vrai ; WPADSendStreamData(chan, données, taille) -> 0 (envoyé)
HLE(WPADCanSendStreamData) { ctx.r[3] = 1; }
HLE(WPADSendStreamData) { ctx.r[3] = 0; }

HLE(WPADProbe) {
    int chan = (int)ctx.r[3];
    if (chan >= 0 && chan < 4 && chan_connected(chan)) {
        if (ctx.r[4]) mem_w32(ctx.r[4], DEV_FREESTYLE);
        ctx.r[3] = 0;
    } else {
        if (ctx.r[4]) mem_w32(ctx.r[4], DEV_NOT_FOUND);
        ctx.r[3] = (uint32_t)-1;
    }
}

// WPADGetInfoAsync(chan, WPADInfo*, cb)
HLE(WPADGetInfoAsync) {
    int chan = (int)ctx.r[3];
    uint32_t info = ctx.r[4], cb = ctx.r[5];
    if (chan < 0 || chan > 3 || !chan_connected(chan)) { ctx.r[3] = (uint32_t)-1; return; }
    if (info) {
        memset(g_base + info, 0, 0x18);
        mem_w32(info + 0x00, 1);   // dpd actif
        mem_w32(info + 0x08, 1);   // accessoire branché (Nunchuk)
        g_base[info + 0x14] = 4;   // batterie pleine
        g_base[info + 0x15] = (uint8_t)(1 << chan);  // LED du joueur
    }
    if (cb) {
        events_post([cb, chan](PPCContext& c) {
            c.r[3] = (uint32_t)chan;
            c.r[4] = 0;
            guest_call(c, cb);
        });
    }
    ctx.r[3] = 0;
}

// WPADControlMotor(chan, cmd) : vibration de la manette
HLE(WPADControlMotor) {
    int chan = (int)ctx.r[3];
    bool on = ctx.r[4] == 1 && g_settings.vibration && !menu_is_open();
    const int pad = pad_of(chan);
    if (pad >= 0) pad_rumble(pad, (WORD)(on ? 30000 : 0), (WORD)(on ? 30000 : 0));
}

HLE(WPADIsMotorEnabled) { ctx.r[3] = 1; }
HLE(WPADDisconnect) { ctx.r[3] = 0; }
