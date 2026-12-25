// Mod Nuzlocke (avec ou sans le Kaizo) : un personnage tombé K.O. est perdu pour toute la partie.
//
// Le jeu interdit déjà de choisir un membre à 0 PV (fenêtre de choix, fn_8018FB44) et l'assombrit
// (masque « MASK » de sa vignette, fn_80190CA4) ; le retour au Sunny le soigne. Le mod garde donc les PV
// des morts à 0 à chaque image : ni soin ni sauvegarde ne les ramènent. Tout l'équipage à 0 PV -> le jeu
// lance lui-même le Game Over (_GameOverStart) puis revient au titre : la partie est alors marquée perdue
// (kaizo_saves.cpp refuse de la lancer). La vignette des morts est voilée de rouge par-dessus le jeu.
//
// UC1 : contrôleur des personnages ctrl (r3 du hook « player », aussi r13-23828) : +136 personnage
// contrôlé, +144 + 4*id membres, +460 + 4*id bit 0 = débloqué ; membre +184 = identifiant
// (0 Luffy, 1 Zoro, 2 Usopp, 3 Sanji, 4 Nami, 5 Chopper, 6 Robin, 7 Franky, 8 Brook) ;
// fn_80075EE8(membre + 0xA48) -> pointeur vers {PV, PV max}.
#include <windows.h>

#include <cstdio>
#include <cstdlib>
#include <algorithm>
#include <cstring>

#include "hle.h"
#include "memory.h"
#include "ppc_context.h"
#include "settings.h"

#include <imgui.h>

static const uint32_t CHARA_FIGHT = game_addr("CHARA_FIGHT");

static bool gp(uint32_t a) { return (a >= 0x80000000u && a < 0x81800000u) || (a >= 0x90000000u && a < 0x94000000u); }
static uint32_t rd(uint32_t a) { return gp(a) ? mem_r32(a) : 0; }

static uint32_t call1(PPCContext& ctx, uint32_t fn, uint32_t a) {
    PPCContext saved = ctx;
    ctx.r[3] = a;
    guest_call(ctx, fn);
    const uint32_t r = ctx.r[3];
    ctx = saved;
    return r;
}

static void dump(FILE* f, const char* name, uint32_t a, uint32_t len) {
    fprintf(f, "== %s %08X%c", name, a, 10);
    if (!gp(a)) return;
    for (uint32_t o = 0; o < len; o += 16) {
        fprintf(f, "+%03X", o);
        for (uint32_t k = 0; k < 16; k += 4) fprintf(f, " %08X", rd(a + o + k));
        fputc(10, f);
    }
}

// ---- trace (OPUC_NUZ_TRACE) : changements des PV / jauges et appels des écrans -------
static FILE* tracef() {
    static const bool on = getenv("OPUC_NUZ_TRACE") != nullptr;
    static FILE* f = on ? fopen("nuz_trace.txt", "w") : nullptr;
    return f;
}
static uint64_t t0() { static uint64_t t = GetTickCount64(); return t; }
#define TR(...) do { if (FILE* f_ = tracef()) { fprintf(f_, "%7llu ", (unsigned long long)(GetTickCount64() - t0())); fprintf(f_, __VA_ARGS__); fputc(10, f_); fflush(f_); } } while (0)

bool kaizo_active();
void nuz_session_tick();
uint32_t nuz_dead_mask();
void nuz_mark_dead(int id);
void nuz_mark_lost();

// figé au démarrage, comme le Kaizo ; indépendant du Kaizo
bool nuzlocke_active() {
    static const bool on = g_settings.mod_nuzlocke || getenv("OPUC_NUZ_FORCE");
    return on;
}

// PV d'un membre de l'équipage (fn_80075EE8 sur membre+0xA48 -> pointeur vers {PV, PV max})
static bool is_uc2() { return g_game_id[1] == 'I'; }  // RIUP (UC2) / ROUP (UC1)
static uint32_t fn_hp_ptr() { return is_uc2() ? 0x80076F90 : 0x80075EE8; }  // UC2 : correspondance de fn_80075EE8
static uint32_t member_hp_addr(PPCContext& ctx, uint32_t member) {
    if (!gp(member)) return 0;
    const uint32_t p = call1(ctx, fn_hp_ptr(), member + 0xA48);
    return gp(p) ? rd(p) : 0;
}

static constexpr int NUZ_CHARS = 9;
static bool unlocked(uint32_t ctrl, int id) { return rd(ctrl + 460 + id * 4) & 1; }

static void trace_tick(uint32_t ctrl, uint32_t chara, uint32_t fight) {
    if (!tracef()) return;
    static uint32_t pctrl = 0, pchara = 0, pfight = 0;
    static uint8_t prev[2][0x300];
    if (ctrl != pctrl || chara != pchara || fight != pfight) {
        TR("joueur ctrl=%08X chara=%08X fight=%08X", ctrl, chara, fight);
        pctrl = ctrl; pchara = chara; pfight = fight;
        memset(prev, 0, sizeof prev);
    }
    const uint32_t st = rd(rd(chara + 52));
    const uint32_t areas[2] = { rd(st + 60), fight };
    const uint32_t lens[2] = { 0x100, 0x270 };
    const char* names[2] = { "params", "fight" };
    for (int a = 0; a < 2; a++) {
        if (!gp(areas[a])) continue;
        for (uint32_t o = 0; o < lens[a]; o += 4) {
            const uint32_t v = rd(areas[a] + o);
            uint32_t p; memcpy(&p, prev[a] + o, 4);
            if (v != p) {
                if (p || v) TR("%s+%03X %08X -> %08X", names[a], o, p, v);
                memcpy(prev[a] + o, &v, 4);
            }
        }
    }
}

// Game Over : tout l'équipage débloqué mort -> partie perdue
HLE(NuzGameOverStart) {
    const uint32_t ctrl = ctx.r[3];
    TR("_GameOverStart ctrl=%08X lr=%08X morts=%x", ctrl, (uint32_t)ctx.lr, nuz_dead_mask());
    if (nuzlocke_active() && gp(ctrl)) {
        // le dernier K.O. peut précéder le Game Over sans image de jeu entre les deux
        const uint32_t chara = rd(ctrl + 136);
        const uint32_t hp = member_hp_addr(ctx, chara);
        const int cid = gp(chara) ? (int)rd(chara + 184) : -1;
        if (hp && cid >= 0 && cid < NUZ_CHARS && rd(hp) == 0) nuz_mark_dead(cid);
        const uint32_t dead = nuz_dead_mask();
        bool all = true;
        for (int id = 0; id < NUZ_CHARS; id++)
            if (unlocked(ctrl, id) && !(dead >> id & 1)) all = false;
        if (all && dead) nuz_mark_lost();
    }
    __orig_ppc_NuzGameOverStart(ctx, base);
}

// fenêtre de choix du personnage : entrées (une fois par image tant qu'elle attend un choix)
static uint64_t g_sel_first = 0, g_sel_last = 0;
HLE(NuzSelectInput) {
    const uint64_t now = GetTickCount64();
    if (now - g_sel_last > 250) g_sel_first = now;
    g_sel_last = now;
    __orig_ppc_NuzSelectInput(ctx, base);
}

// voile rouge sur la vignette des morts (positions relevées en 16:9, comme les têtes de mort du livre)
void nuz_select_draw(ImDrawList* dl, ImVec2 g0, float gw, float gh) {
    if (!nuzlocke_active()) return;
    const uint64_t now = GetTickCount64();
    if (!g_sel_last || now - g_sel_last > 120) return;
    const uint32_t dead = nuz_dead_mask();
    if (!dead) return;
    static const float xs[3] = {0.4879f, 0.6207f, 0.7535f}, ys[3] = {0.2486f, 0.4653f, 0.6826f};
    static const int col[NUZ_CHARS] = {1, 0, 2, 0, 1, 2, 0, 1, 2}, row[NUZ_CHARS] = {1, 0, 0, 1, 0, 1, 2, 2, 2};
    const float alpha = std::min(1.f, (now - g_sel_first) / 150.f);
    for (int id = 0; id < NUZ_CHARS; id++) {
        if (!(dead >> id & 1)) continue;
        const float x = hud_x(g_settings, xs[col[id]]);
        const ImVec2 c{g0.x + gw * x, g0.y + gh * ys[row[id]]};
        const float r = gh * 0.066f;
        dl->AddCircleFilled(c, r, IM_COL32(150, 0, 0, (int)(165 * alpha)), 48);
        dl->AddCircle(c, r, IM_COL32(90, 0, 0, (int)(200 * alpha)), 48, gh * 0.004f);
    }
}

// appelé par le hook « player » (input.cpp) à chaque image de jeu : r3 = objet du joueur
void nuz_player_tick(PPCContext& ctx, uint8_t* base, uint32_t ctrl) {
    (void)base;
    nuz_session_tick();
    // environnement de test : équipage invincible (PV remis au maximum à chaque image)
    if (g_settings.test_invincible) {
        for (int k = 0; k < NUZ_CHARS; k++)
            if (const uint32_t a = member_hp_addr(ctx, rd(ctrl + 144 + k * 4)))
                if (rd(a + 4) > 0 && rd(a) != rd(a + 4)) {
                    // les dégâts restent visibles dans le journal
                    fprintf(stderr, "[test] %6.1f s membre %d : %d PV de dégâts (remis à %u)%c", GetTickCount64() / 1000.0, k,
                            (int)(rd(a + 4) - rd(a)), rd(a + 4), 10);
                    mem_w32(a, rd(a + 4));
                }
        return;  // pas de K.O. Nuzlocke pendant le test
    }
    if (nuzlocke_active()) {
        // personnage contrôlé à 0 PV (deux images de suite) : mort pour toute la partie
        const uint32_t chara = rd(ctrl + 136);
        const uint32_t hp = member_hp_addr(ctx, chara);
        const int id = gp(chara) ? (int)rd(chara + 184) : -1;
        static uint32_t last_ko = 0;
        if (hp && id >= 0 && id < NUZ_CHARS && rd(hp + 4) > 0 && rd(hp) == 0) {
            if (last_ko == chara && !(nuz_dead_mask() >> id & 1)) {
                TR("K.O. : personnage %d", id);
                nuz_mark_dead(id);
            }
            last_ko = chara;
        } else {
            last_ko = 0;
        }
        // les morts restent à 0 PV (ni soin ni retour au Sunny)
        const uint32_t dead = nuz_dead_mask();
        for (int k = 0; k < NUZ_CHARS; k++)
            if (dead >> k & 1)
                if (const uint32_t a = member_hp_addr(ctx, rd(ctrl + 144 + k * 4))) mem_w32(a, 0);
    }
    static const char* kill = getenv("OPUC_NUZ_KILL");  // essai : PV forcés à 0 (masque d'identifiants)
    if (kill) {
        const uint32_t mask = strtoul(kill, nullptr, 16);
        static uint64_t last = 0;
        const bool log = GetTickCount64() - last > 5000;
        if (log) last = GetTickCount64();
        for (uint32_t id = 0; id < 12; id++) {
            const uint32_t m = rd(ctrl + 144 + id * 4);
            const uint32_t hp = member_hp_addr(ctx, m);
            if (log) TR("membre %u obj=%08X id=%d debloque=%u hp@%08X=%d/%d", id, m, gp(m) ? (int)rd(m + 184) : -1,
                        rd(ctrl + 460 + id * 4) & 1, hp, hp ? (int)rd(hp) : -1, hp ? (int)rd(hp + 4) : -1);
            if (hp && (mask >> id & 1)) mem_w32(hp, 0);
        }
    }
    if (tracef()) {
        const uint32_t chara = rd(ctrl + 136);
        trace_tick(ctrl, chara, call1(ctx, CHARA_FIGHT, chara));
    }
    static const char* probe = getenv("OPUC_NUZ_PROBE");  // diagnostic : copie des objets du joueur
    if (probe) {
        static uint64_t first = GetTickCount64();
        static int n = 0;
        const uint64_t at = (uint64_t)atoi(probe) * (n + 1);
        if (n < 3 && GetTickCount64() - first >= at) {
            n++;
            char name[64];
            snprintf(name, sizeof name, "nuz_probe_%d.txt", n);
            if (FILE* f = fopen(name, "w")) {
                const uint32_t chara = rd(ctrl + 136);
                const uint32_t fight = call1(ctx, CHARA_FIGHT, chara);
                dump(f, "ctrl", ctrl, 0x200);
                dump(f, "chara", chara, 0x900);
                dump(f, "fight", fight, 0x200);
                const uint32_t st = rd(rd(chara + 52));
                dump(f, "statut", st, 0x200);
                dump(f, "statut+60", rd(st + 60), 0x100);
                const uint32_t x = rd(fight + 8);
                dump(f, "fight+8", x, 0x100);
                for (uint32_t k = 0; k < 0x40; k += 4) {
                    const uint32_t p = rd(x + k);
                    if (!gp(p)) continue;
                    char nm[32];
                    snprintf(nm, sizeof nm, "(fight+8)+%X", k);
                    dump(f, nm, p, 0x100);
                    if (gp(rd(p + 60))) {
                        snprintf(nm, sizeof nm, "(fight+8)+%X ->+60", k);
                        dump(f, nm, rd(p + 60), 0x100);
                    }
                }
                fclose(f);
            }
        }
    }
}
