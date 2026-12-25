// Mods du portage (page Mods du menu F10).
//
// Mode Kaizo : les ennemis et les boss prennent les coefficients du mode Difficile (même en Normal),
// font deux fois plus de dégâts et sont simulés deux fois plus vite. Pas besoin d'avoir fini le jeu :
// il suffit d'activer le mod puis de jouer (nouvelle partie ou sauvegarde existante).
#include <windows.h>

#include <cmath>
#include <cstdio>
#include <algorithm>
#include <cstring>
#include <iterator>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "hle.h"
#include "settings.h"

// ---- état du jeu -------------------------------------------------------------------------------
// adresses propres à l'épisode (config/<ID>/game.txt, portées vers UC2 par tools/portcfg.py)
static const uint32_t GAME_INFO_PTR = game_addr("GAME_INFO_PTR");
static const uint32_t CHARA_TABLE_PTR = game_addr("CHARA_TABLE_PTR");
static const uint32_t BOSS_COUNT = game_addr("BOSS_COUNT");
static const uint32_t CHARA_FIGHT = game_addr("CHARA_FIGHT");
static const uint32_t FIGHT_GET_ATK = game_addr("FIGHT_GET_ATK");
static const uint32_t FIGHT_SET_ATK = game_addr("FIGHT_SET_ATK");
static const uint32_t ENEMY_MOVE_CB = game_addr("ENEMY_MOVE_CB");

static bool gptr(uint32_t a) { return (a >= 0x80000000 && a < 0x81800000) || (a >= 0x90000000 && a < 0x94000000); }
static uint32_t rd(uint32_t a) { return gptr(a) ? mem_r32(a) : 0; }

// mise au point : OPUC_KAIZO_DEBUG (journal), OPUC_KAIZO_FORCE (mod actif quels que soient les
// réglages), OPUC_KAIZO_ALT (vitesse x2 une période de 5 s sur deux, pour comparer)
static const bool g_debug = getenv("OPUC_KAIZO_DEBUG") != nullptr;
static const bool g_force = getenv("OPUC_KAIZO_FORCE") != nullptr;
static const bool g_alt = getenv("OPUC_KAIZO_ALT") != nullptr;
static bool g_alt_on = true;

// État du mod figé au démarrage (premier appel, après le chargement des réglages) : le cocher
// ou le décocher dans le menu F10 ne prend effet qu'au prochain démarrage du jeu, pour ne
// jamais basculer au milieu d'une partie (tâches, animations et boss déjà doublés ou non).
bool kaizo_active() {
    static const bool on = g_settings.mod_kaizo || g_force;
    return on;
}
static constexpr uint32_t BOSS_MOTION = 0x84C;  // numéro d'animation d'un boss (0x190 repos)

// g_whole : la scène entière est déjà mise à jour deux fois (coup spécial d'un boss), les
// doublements individuels sont alors suspendus
static bool g_whole = false;
static bool speed_on() { return kaizo_active() && (!g_alt || g_alt_on) && !g_whole; }

// ---- statistiques de la difficulté la plus haute ------------------------------------------------
// mob/EnemyParamScaleData.atb : coefficients des ennemis par chapitre et par difficulté. fn_80089518
// (UC2 fn_8008A614) choisit la ligne de la difficulté en cours (*(GAME_INFO)+12 : 0 Normal,
// 1 Difficile, 2 Très difficile / Unlimited dans UC2) au chargement de la zone ; c'est la seule lecture
// de la difficulté en jeu (vérifié avec OPUC_WATCH_LEVEL). En Kaizo, la partie y est vue en
// difficulté 2 quelle que soit sa difficulté (valeur remise juste après).
HLE(EnemyScaleSelect) {
    uint32_t info = rd(GAME_INFO_PTR);
    if (info && getenv("OPUC_WATCH_LEVEL")) {  // diagnostic : qui lit la difficulté (opuc_watch.txt)
        void watch_mem(uint32_t addr, int32_t len);
        watch_mem(info + 12, 4);
    }
    const uint32_t level = info ? mem_r32(info + 12) : 2;
    if (!kaizo_active() || level >= 2) {
        __orig_ppc_EnemyScaleSelect(ctx, base);
        return;
    }
    const uint32_t zone = ctx.r[3];
    mem_w32(info + 12, 2);
    __orig_ppc_EnemyScaleSelect(ctx, base);
    mem_w32(info + 12, level);
    if (g_debug)
        fprintf(stderr, "[kaizo] coefficients des ennemis : difficulté %u vue en 2 (ligne %d)%c", level,
                (int)mem_r32(zone + 24), 10);
}

// Les boss lisent aussi la difficulté (getter fn_800FEBA4 / UC2 fn_80100520), à leur apparition
// (copie dans l'objet du boss, +288 : points de vie et statistiques), dans un comportement réservé à
// la difficulté 2 et dans un message envoyé pendant le combat (trouvés avec OPUC_WATCH_LEVEL pendant
// un combat de boss d'UC2). En Kaizo, ces fonctions voient aussi la partie en difficulté 2.
static void kaizo_level_call(PPCContext& ctx, uint8_t* base, void (*orig)(PPCContext&, uint8_t*), const char* what) {
    uint32_t info = rd(GAME_INFO_PTR);
    const uint32_t level = info ? mem_r32(info + 12) : 2;
    if (!kaizo_active() || level >= 2) {
        orig(ctx, base);
        return;
    }
    mem_w32(info + 12, 2);
    orig(ctx, base);
    if (rd(GAME_INFO_PTR) == info) mem_w32(info + 12, level);
    static uint64_t last = 0;
    const uint64_t now = GetTickCount64();
    if (now - last > 2000) fprintf(stderr, "[kaizo] %s : difficulté %u vue en 2%c", what, level, 10);
    last = now;
}
HLE(KaizoLevelBoss) { kaizo_level_call(ctx, base, __orig_ppc_KaizoLevelBoss, "apparition d'un boss"); }
HLE(KaizoLevelBoss2) { kaizo_level_call(ctx, base, __orig_ppc_KaizoLevelBoss2, "comportement de difficulté 2"); }
HLE(KaizoLevelMsg) { kaizo_level_call(ctx, base, __orig_ppc_KaizoLevelMsg, "message de difficulté"); }

// ---- dégâts x2 -----------------------------------------------------------------------------------
// Colonne 0 du tableau = attaque (param +16 en %, -> objet de combat +132), appliquée à chaque ennemi
// à son apparition (fn_8008A300 / fn_8008FAA8). En Kaizo, elle est doublée.
HLE(EnemyAtkScale) {
    __orig_ppc_EnemyAtkScale(ctx, base);
    if (kaizo_active()) ctx.f[1].f = ctx.ps1[1] = ctx.f[1].f * 2.0;
}

// ---- simulation x2 -------------------------------------------------------------------------------
// Ce qui fait vivre un ennemi, chaque image :
//   *(*(perso+12))  : tâche de décision (IA, minuteries de combat) ;
//   *(*(perso+160)) : tâche d'état (rappel ENEMY_MOVE_CB = fn_8008FCCC -> fn_8008F3D4) ;
//   son modèle      : déplacement (fn_804D55E0) et animation (fn_80362340), appelés par la boucle
//                     des modèles fn_80493B6C. La position du nœud de scène est recopiée en
//                     +0x1E8 et ne change pas lors d'une mise à jour de tâche.
// En Kaizo, les deux tâches, le déplacement et l'animation sont avancés deux fois par image.
static constexpr uint32_t OFS_TASK_AI = 12, OFS_TASK_MOVE = 160;

static uint32_t task_of(uint32_t obj, uint32_t ofs) { return rd(rd(obj + ofs)); }

struct TaskInfo {
    uint32_t cb, data;  // pour reconnaître une tâche dont la mémoire a été réutilisée
    uint32_t owner;     // personnage de la tâche
    bool member = false;  // tâche membre d'un boss (add_member_tasks)
};
static std::unordered_map<uint32_t, TaskInfo> g_tasks;     // tâches de personnages à doubler
static std::unordered_set<uint32_t> g_enemies;             // ennemis apparus
static std::unordered_map<uint32_t, uint32_t> g_boss_done;  // boss -> sa tâche de décision

static bool sans(const char* what);
static bool kaizo_chara(uint32_t o) { return o && ((g_enemies.count(o) && !sans("ennemis")) || g_boss_done.count(o)); }

static void add_task(uint32_t task, uint32_t owner) {
    if (gptr(task)) g_tasks[task] = {rd(task + 68), rd(task + 32), owner};
}

// objets d'animation de chaque personnage Kaizo (relevés par CharaAnimUpdate)
static std::unordered_map<uint32_t, std::vector<uint32_t>> g_anims;
// état de demande d'animation : animation courante (+116), drapeaux (+72, 0x10 = nouvelle
// animation à lier), temps (+0x50)
static uint64_t anim_sig(uint32_t owner) {
    auto it = g_anims.find(owner);
    if (it == g_anims.end()) return 0;
    uint64_t h = 1469598103934665603ull;
    for (uint32_t o : it->second)
        for (uint32_t v : {rd(o + 116), rd(o + 72) >> 24, rd(o + 0x50)}) h = (h ^ v) * 1099511628211ull;
    return h;
}

// diagnostic : OPUC_KAIZO_SANS=anim,depl,taches coupe un des doublements ; aussi cases du menu F10
// en environnement de test (g_settings.test_kaizo_sans, bit = rang dans kSans)
const char* const kSans[] = {"taches", "membres", "depl", "anim", "seq", "scene", "ennemis", "etat"};
static bool sans(const char* what) {
    static const char* v = getenv("OPUC_KAIZO_SANS");
    if (v && strstr(v, what)) return true;
    for (unsigned i = 0; i < std::size(kSans); i++)
        if ((g_settings.test_kaizo_sans >> i & 1) && !strcmp(kSans[i], what)) return true;
    return false;
}

// apparition d'un ennemi : la tâche de décision existe déjà, celle d'état est créée plus tard
HLE(EnemyInit) {
    uint32_t o = ctx.r[3];
    __orig_ppc_EnemyInit(ctx, base);
    g_enemies.insert(o);
    add_task(task_of(o, OFS_TASK_AI), o);
}

// tâche connue, toujours la même (rappel et données inchangés) et toujours à ce personnage
static bool task_alive(uint32_t task, uint32_t owner) {
    auto it = g_tasks.find(task);
    if (it == g_tasks.end()) return false;
    if (it->second.owner == owner && rd(task + 68) == it->second.cb && rd(task + 32) == it->second.data) return true;
    g_tasks.erase(it);
    return false;
}

// tâche d'état d'un ennemi : son rappel est ENEMY_MOVE_CB et son contexte désigne l'ennemi
static void scan_enemies() {
    for (auto it = g_enemies.begin(); it != g_enemies.end();) {
        uint32_t o = *it;
        uint32_t move = task_of(o, OFS_TASK_MOVE);
        if (rd(move + 68) == ENEMY_MOVE_CB && rd(rd(rd(move + 32)) + 16) == o) {
            if (!g_tasks.count(move)) add_task(move, o);
            ++it;
        } else if (!task_alive(task_of(o, OFS_TASK_AI), o)) {
            g_anims.erase(o);
            it = g_enemies.erase(it);  // ennemi disparu
        } else {
            ++it;
        }
    }
}

// Boss : table globale des personnages, emplacements 4 + i pour i < nombre de boss (BossGetPos).
// Attaque x2 une fois par boss (coefficient de l'objet de combat, comme fn_8008A300 pour les ennemis).
static constexpr uint32_t MAX_BOSS = 16;

static std::unordered_map<uint32_t, double> g_boss_atk;  // boss -> coefficient d'attaque posé par le Kaizo

static double boss_get_attack(PPCContext& ctx, uint32_t boss) {
    PPCContext saved = ctx;
    ctx.r[3] = boss;
    guest_call(ctx, CHARA_FIGHT);
    guest_call(ctx, FIGHT_GET_ATK);
    double scale = ctx.f[1].f;
    ctx = saved;
    return scale;
}

static void boss_double_attack(PPCContext& ctx, uint8_t* base, uint32_t boss) {
    PPCContext saved = ctx;
    ctx.r[3] = boss;
    guest_call(ctx, CHARA_FIGHT);
    uint32_t fight = ctx.r[3];
    guest_call(ctx, FIGHT_GET_ATK);
    double scale = ctx.f[1].f;
    ctx.r[3] = fight;
    ctx.f[1].f = ctx.ps1[1] = scale * 2.0;
    guest_call(ctx, FIGHT_SET_ATK);
    ctx = saved;
    g_boss_atk[boss] = (float)(scale * 2.0);
    fprintf(stderr, "[kaizo] boss %08X : attaque %.2f -> %.2f%c", boss, scale, scale * 2.0, 10);
}

// Le jeu peut reposer le coefficient d'attaque d'un boss après son apparition (UC2 : valeur du boss
// chargée après son entrée dans la table) : s'il ne vaut plus celui posé par le Kaizo, on double la
// nouvelle valeur.
static void boss_keep_attack(PPCContext& ctx, uint8_t* base, uint32_t boss) {
    auto it = g_boss_atk.find(boss);
    if (it == g_boss_atk.end()) { boss_double_attack(ctx, base, boss); return; }
    double cur = boss_get_attack(ctx, boss);
    if (std::fabs(cur - it->second) <= 1e-4 * std::max(1.0, std::fabs(it->second))) return;
    fprintf(stderr, "[kaizo] boss %08X : attaque remise à %.2f par le jeu%c", boss, cur, 10);
    boss_double_attack(ctx, base, boss);
}

// tâches membres d'un personnage : pointeur vers la tâche dans l'objet, et contexte de la tâche
// renvoyant au personnage (*(*(données)) + 16), comme la tâche d'état des ennemis.
static constexpr uint32_t CHARA_SCAN = 0x200;

static void add_member_tasks(uint32_t o) {
    for (uint32_t k = 0; k < CHARA_SCAN; k += 4) {
        uint32_t t = rd(rd(o + k));
        if (!gptr(t) || g_tasks.count(t)) continue;
        uint32_t cb = rd(t + 68), data = rd(t + 32);
        if (cb < 0x80004000 || cb >= 0x80600000 || !gptr(data)) continue;
        if (rd(rd(data) + 16) != o) continue;
        add_task(t, o);
        g_tasks[t].member = true;
        fprintf(stderr, "[kaizo] boss %08X : tâche membre +%X (rappel %08X) doublée%c", o, k, cb, 10);
        if (g_debug) fprintf(stderr, "[kaizo] boss %08X : tâche +%X (%08X, rappel %08X) x2\n", o, k, t, cb);
    }
}

static std::unordered_map<uint32_t, uint64_t> g_boss_seq;   // boss -> dernière image de son coup spécial
static std::unordered_map<uint32_t, uint64_t> g_boss_gone;  // boss absent de la table depuis (ms)
static std::unordered_map<uint32_t, uint64_t> g_boss_flag;  // boss+0x10 non nul depuis (ms)

static bool boss_in_table(uint32_t o) {
    uint32_t n = mem_r32(BOSS_COUNT), tbl = mem_r32(CHARA_TABLE_PTR);
    if (!gptr(tbl) || !gptr(o)) return false;
    for (uint32_t i = 0; i < n && i < MAX_BOSS; i++)
        if (rd(tbl + (i + 4) * 4) == o) return true;
    return false;
}

// Boss vaincu ou parti : absent de la table des personnages depuis plus d'une seconde -> oublié, avec
// ses tâches et ses animations. Sinon sa mémoire, réutilisée par d'autres objets, ferait doubler
// n'importe quoi (joueur deux fois plus rapide, scène entière doublée en continu si l'ancien champ
// +0x10 n'est plus nul). Tant que le boss est là, rien ne change (le délai évite de l'oublier en plein
// coup spécial s'il quittait la table un instant).
static void prune_bosses() {
    const uint64_t now = GetTickCount64();
    for (auto it = g_boss_done.begin(); it != g_boss_done.end();) {
        const uint32_t o = it->first;
        if (boss_in_table(o)) {
            g_boss_gone.erase(o);
            ++it;
            continue;
        }
        auto g = g_boss_gone.try_emplace(o, now).first;
        if (now - g->second < 1000) {
            ++it;
            continue;
        }
        fprintf(stderr, "[kaizo] boss %08X oublié (plus dans la table)%c", o, 10);
        for (auto t = g_tasks.begin(); t != g_tasks.end();)
            t = t->second.owner == o ? g_tasks.erase(t) : std::next(t);
        g_anims.erase(o);
        g_boss_seq.erase(o);
        g_boss_gone.erase(o);
        g_boss_flag.erase(o);
        g_boss_atk.erase(o);
        it = g_boss_done.erase(it);
    }
}

static uint32_t g_scan_count = 0;
static void scan_bosses(PPCContext& ctx, uint8_t* base) {
    prune_bosses();
    uint32_t n = mem_r32(BOSS_COUNT), tbl = mem_r32(CHARA_TABLE_PTR);
    if (!gptr(tbl)) return;
    for (uint32_t i = 0; i < n && i < MAX_BOSS; i++) {
        uint32_t o = rd(tbl + (i + 4) * 4);
        if (!gptr(o)) continue;
        uint32_t ai = task_of(o, OFS_TASK_AI);
        if (!gptr(ai)) continue;
        if (!g_tasks.count(ai)) add_task(ai, o);
        add_member_tasks(o);  // état, attaques, maintien des boutons... (créées parfois plus tard)
        auto d = g_boss_done.find(o);
        if (d != g_boss_done.end() && d->second == ai) {
            if (kaizo_active() && (g_scan_count + i) % 15 == 0) boss_keep_attack(ctx, base, o);
            continue;
        }
        g_boss_done[o] = ai;
        fprintf(stderr, "[kaizo] boss %08X suivi (emplacement %u/%u, tâche IA %08X)%c", o, i, n, ai, 10);
        if (kaizo_active()) boss_keep_attack(ctx, base, o);  // sinon : journal seul (OPUC_KAIZO_TRACE)
    }
    g_scan_count++;
}

// journal de mise au point : mises à jour en plus et distance parcourue par les ennemis
static uint32_t g_extra = 0, g_motion_extra = 0, g_anim_extra = 0, g_anim_skip = 0, g_task_skip = 0, g_motion_skip = 0;
static double g_dist = 0;
static std::unordered_map<uint32_t, std::pair<float, float>> g_last_pos;
static void debug_tick(uint64_t now) {
    for (uint32_t o : g_enemies) {
        uint32_t xi = rd(o + 0x1E8), zi = rd(o + 0x1F0);
        float x, z;
        memcpy(&x, &xi, 4);
        memcpy(&z, &zi, 4);
        auto it = g_last_pos.find(o);
        if (it != g_last_pos.end()) {
            double dx = x - it->second.first, dz = z - it->second.second, d = sqrt(dx * dx + dz * dz);
            if (d < 50) g_dist += d;
        }
        g_last_pos[o] = {x, z};
    }
    // ennemis immobiles : position et animation inchangées depuis plus de 3 s
    {
        struct Still { float x, z; uint64_t sig; uint64_t since; bool told; };
        static std::unordered_map<uint32_t, Still> still;
        for (auto it = still.begin(); it != still.end();)
            it = g_enemies.count(it->first) ? std::next(it) : still.erase(it);
        for (uint32_t o : g_enemies) {
            uint32_t xi = rd(o + 0x1E8), zi = rd(o + 0x1F0);
            float x, z;
            memcpy(&x, &xi, 4);
            memcpy(&z, &zi, 4);
            uint64_t sig = 0;
            if (auto a = g_anims.find(o); a != g_anims.end())
                for (uint32_t ao : a->second) sig = sig * 31 + rd(ao + 116);
            auto [s, fresh] = still.try_emplace(o, Still{x, z, sig, now, false});
            if (fresh) continue;
            const bool moved = fabsf(x - s->second.x) > 0.5f || fabsf(z - s->second.z) > 0.5f || sig != s->second.sig;
            if (moved) {
                if (s->second.told)
                    fprintf(stderr, "[kaizo] ennemi %08X repart après %.1f s%c", o, (now - s->second.since) / 1000.0, 10);
                s->second = {x, z, sig, now, false};
            } else if (!s->second.told && now - s->second.since > 3000) {
                s->second.told = true;
                fprintf(stderr, "[kaizo] ennemi %08X immobile depuis 3 s : pos %.1f %.1f, état %08X, anims", o, x, z, rd(o + 0x84C));
                if (auto a = g_anims.find(o); a != g_anims.end())
                    for (uint32_t ao : a->second) fprintf(stderr, " %08X(+116=%X +72=%08X +50=%X)", ao, rd(ao + 116), rd(ao + 72), rd(ao + 0x50));
                fprintf(stderr, ", tâche IA %08X rappel %08X%c", task_of(o, OFS_TASK_AI), rd(task_of(o, OFS_TASK_AI) + 68), 10);
            }
        }
    }
    static uint64_t last_log = 0;
    if (now - last_log < 5000) return;
    last_log = now;
    fprintf(stderr, "[kaizo] %zu ennemis, %zu boss, %u tâches (%u sautées), %u déplacements (%u sautés) et %u animations en plus (%u sautées : événement), distance %.1f (x2 %s)\n",
            g_enemies.size(), g_boss_done.size(), g_extra, g_task_skip, g_motion_extra, g_motion_skip, g_anim_extra, g_anim_skip, g_dist, speed_on() ? "oui" : "non");
    g_extra = g_motion_extra = g_anim_extra = g_anim_skip = g_task_skip = g_motion_skip = 0;
    g_dist = 0;
    if (g_alt) g_alt_on = !g_alt_on;
}


// ---- journal de diagnostic des boss (OPUC_KAIZO_TRACE=1 -> kaizo_trace.txt ; F9 = repère) ----
static FILE* g_tr = nullptr;
static uint64_t g_tr_t0 = 0;
static uint32_t g_tr_frame = 0;
static bool trace_wanted() {
    static const bool on = getenv("OPUC_KAIZO_TRACE") != nullptr;
    return on;
}
// fichier ouvert à l'apparition du premier boss, nommé d'après l'heure et l'état du mod
static bool trace_on() {
    if (!trace_wanted() || g_boss_done.empty()) return false;
    if (!g_tr) {
        SYSTEMTIME t;
        GetLocalTime(&t);
        char name[96];
        snprintf(name, sizeof(name), "kaizo_trace_%02d%02d_%02dh%02dm%02ds_%s.txt", t.wMonth, t.wDay, t.wHour, t.wMinute,
                 t.wSecond, kaizo_active() ? "kaizo" : "normal");
        g_tr = fopen(name, "w");
        g_tr_t0 = GetTickCount64();
    }
    return g_tr != nullptr;
}
#define TR(...)                                                                                  \
    do {                                                                                         \
        fprintf(g_tr, "%7.2f s  i%-6u ", (GetTickCount64() - g_tr_t0) / 1000.0, g_tr_frame); \
        fprintf(g_tr, __VA_ARGS__);                                                              \
        fputc(10, g_tr);                                                                         \
        fflush(g_tr);                                                                            \
    } while (0)

struct Watch {
    const char* name;
    uint32_t addr = 0, size = 0;
    std::vector<uint32_t> prev;
    std::vector<uint16_t> count;
};
static void watch_step(Watch& w, uint32_t addr, uint32_t size) {
    if (!gptr(addr)) return;
    if (w.addr != addr) {
        TR("%s : objet %08X", w.name, addr);
        w.addr = addr;
        w.size = size;
        w.prev.assign(size / 4, 0);
        w.count.assign(size / 4, 0);
        for (uint32_t k = 0; k < size / 4; k++) w.prev[k] = rd(addr + k * 4);
        return;
    }
    for (uint32_t k = 0; k < w.size / 4; k++) {
        uint32_t v = rd(addr + k * 4);
        if (v == w.prev[k]) continue;
        if (w.count[k] < 0xFFFF) w.count[k]++;
        if (w.count[k] < 3000) {
            float a, b;
            memcpy(&a, &w.prev[k], 4);
            memcpy(&b, &v, 4);
            TR("%s+%X : %08X -> %08X  (%d -> %d | %g -> %g)%s", w.name, k * 4, w.prev[k], v, (int)w.prev[k], (int)v, a,
               b, w.count[k] == 2999 ? "  [trop fréquent, ignoré ensuite]" : "");
        }
        w.prev[k] = v;
    }
}

// une fois par image (tâche de décision du boss)
static void trace_boss_frame(uint32_t boss, uint32_t ai) {
    static bool f9 = false;
    static int mark = 0;
    g_tr_frame++;
    bool down = (GetAsyncKeyState(VK_F9) & 0x8000) != 0;
    if (down && !f9) {
        TR("=================== REPÈRE %d (F9) ===================", ++mark);
        MessageBeep(MB_OK);
    }
    f9 = down;
    static uint32_t motion = 0xFFFFFFFF;
    uint32_t m = rd(boss + 0x84C);
    if (m != motion) {
        TR("ANIMATION du boss : %X -> %X", motion, m);
        motion = m;
    }
    static Watch wb{"boss"}, wd{"ia.data"}, wo{"ia.obj"};
    watch_step(wb, boss, 0x1400);
    watch_step(wd, rd(ai + 32), 0x100);
    watch_step(wo, rd(rd(ai + 32)), 0x800);
}

// nouvelles tâches (rappel jamais vu) pendant qu'un boss est présent
static void trace_task(uint32_t task) {
    static std::unordered_set<uint32_t> seen;
    uint32_t cb = rd(task + 68);
    if (seen.insert(cb).second && g_tr_frame > 0)
        TR("nouvelle tâche : rappel %08X (tâche %08X, données %08X, *données %08X, lien %08X)", cb, task,
           rd(task + 32), rd(rd(task + 32)), rd(rd(rd(task + 32)) + 16));
}


// profil de fonctions (g_fn_trace) : images de coup spécial du boss (boss+0x10 != 0) contre images
// normales, et fonctions appelées par l'IA du boss -> kaizo_fonctions_<kaizo|normal>.txt
static constexpr uint32_t FN_BITS = 0x200000;
static uint8_t g_fb_frame[FN_BITS / 8], g_fb_ai[FN_BITS / 8];
static uint16_t g_cnt_sp[FN_BITS], g_cnt_no[FN_BITS], g_cnt_ai[FN_BITS];
static uint32_t g_fr_sp = 0, g_fr_no = 0, g_fr_ai = 0, g_nb_special = 0;
static bool g_special = false;
static uint32_t g_trace_boss = 0;

static void fold_bits(uint8_t* bm, uint16_t* cnt, uint8_t* also = nullptr) {
    for (uint32_t b = 0; b < FN_BITS / 8; b++) {
        uint8_t v = bm[b];
        if (!v) continue;
        if (also) also[b] |= v;
        for (int k = 0; k < 8; k++)
            if ((v & (1u << k)) && cnt[b * 8 + k] < 0xFFFF) cnt[b * 8 + k]++;
        bm[b] = 0;
    }
}

static void write_fn_report() {
    FILE* f = fopen(kaizo_active() ? "kaizo_fonctions_kaizo.txt" : "kaizo_fonctions_normal.txt", "w");
    if (!f) return;
    fprintf(f, "# coups spéciaux : %u, images spéciales %u, images normales %u, appels IA %u\n", g_nb_special, g_fr_sp,
            g_fr_no, g_fr_ai);
    fprintf(f, "\n## fonctions surtout pendant les coups spéciaux (adresse, images spéciales, images normales)\n");
    for (uint32_t i = 0; i < FN_BITS; i++)
        if (g_cnt_sp[i] && g_cnt_sp[i] * 4 >= g_fr_sp && (uint64_t)g_cnt_no[i] * 20 <= g_fr_no)
            fprintf(f, "%08X %u %u\n", 0x80000000u | (i << 2), g_cnt_sp[i], g_cnt_no[i]);
    fprintf(f, "\n## fonctions appelées par l'IA du boss (adresse, appels)\n");
    for (uint32_t i = 0; i < FN_BITS; i++)
        if (g_cnt_ai[i]) fprintf(f, "%08X %u\n", 0x80000000u | (i << 2), g_cnt_ai[i]);
    fclose(f);
}

static void profile_frame(uint32_t boss) {
    if (g_fn_trace && g_fn_trace != g_fb_frame) return;  // trace F8 en cours
    if (g_fn_trace) {
        fold_bits(g_fb_frame, g_special ? g_cnt_sp : g_cnt_no);
        (g_special ? g_fr_sp : g_fr_no)++;
    }
    bool sp = rd(boss + 0x10) != 0;
    if (sp && !g_special) {
        g_nb_special++;
        TR("début de coup spécial (boss+10 = %X)", rd(boss + 0x10));
    }
    if (!sp && g_special) {
        TR("fin de coup spécial");
        write_fn_report();
    }
    g_special = sp;
    g_fn_trace = g_fb_frame;
    static uint32_t n = 0;
    if (++n % 1800 == 0) write_fn_report();
}

// une tâche doublée met aussi à jour ses enfants : un enfant d'une tâche doublée n'est pas
// doublé une seconde fois (sinon x4)
static int g_in_doubled = 0;
static void boss_watch(uint64_t now);  // plus bas (journal des boss)

// Recherche automatique (OPUC_KAIZO_BISECT=1, environnement de test) : à chaque début d'attaque du
// boss (animation 11 : prise, 18 : saut), une autre partie du doublement est coupée ; le journal
// note animations, configuration et dégâts reçus (équipage invincible) pour comparer.
static void bisect_frame(uint32_t boss) {
    static const bool on = getenv("OPUC_KAIZO_BISECT") != nullptr;
    if (!on) return;
    static const unsigned cfg[] = {0, 1u << 1, 1u << 3, 1u << 0, 1u << 2, (1u << 4) | (1u << 5), 0x7F};
    static const char* const nom[] = {"Kaizo complet", "sans tâches annexes", "sans animations", "sans tâches IA/état",
                                      "sans déplacements", "sans séquences/scène", "rien de doublé"};
    static uint32_t last = ~0u;
    static unsigned idx[2] = {0, 0};
    static uint64_t since = 0;
    const uint32_t m = rd(boss + BOSS_MOTION);
    if (m == last) return;
    const uint64_t now = GetTickCount64();
    fprintf(stderr, "[bisect] %6.1f s animation du boss %X -> %X%c", now / 1000.0, last, m, 10);
    last = m;
    if ((m == 0x11 || m == 0x18) && now - since > 6000) {
        const int k = m == 0x18;
        const unsigned c = idx[k]++ % std::size(cfg);
        g_settings.test_kaizo_sans = cfg[c];
        since = now;
        fprintf(stderr, "[bisect] === %s : %s ===%c", k ? "SAUT (boules)" : "PRISE", nom[c], 10);
    }
}

HLE(TaskUpdate) {
    uint32_t task = ctx.r[3];
    if (!kaizo_active() && !trace_wanted()) {
        __orig_ppc_TaskUpdate(ctx, base);
        return;
    }

    static uint64_t last_scan = 0;
    uint64_t now = GetTickCount64();
    if (now - last_scan >= 200) {
        last_scan = now;
        scan_enemies();
        scan_bosses(ctx, base);
        boss_watch(now);
        if (g_debug) debug_tick(now);
    }

    auto it = g_tasks.find(task);
    if (it != g_tasks.end() && (rd(task + 68) != it->second.cb || rd(task + 32) != it->second.data)) {
        g_tasks.erase(it);  // tâche détruite puis réutilisée
        it = g_tasks.end();
    }
    if (g_in_doubled == 0)
        for (auto& [b, ai] : g_boss_done)
            if (task == ai) bisect_frame(b);
    if (trace_on() && !g_boss_done.empty()) {
        trace_task(task);
        for (auto& [b, ai] : g_boss_done)
            if (task == ai && g_in_doubled == 0) {
                trace_boss_frame(b, ai);
                profile_frame(b);
                g_trace_boss = b;
            }
    }
    bool ai_prof = false;
    if (trace_on() && g_fn_trace == g_fb_frame && g_in_doubled == 0)
        for (auto& [b, ai] : g_boss_done)
            if (task == ai) ai_prof = true;
    if (ai_prof) g_fn_trace = g_fb_ai;
    const bool twice = it != g_tasks.end() && speed_on() && g_in_doubled == 0 && !sans("taches") &&
                       !(it->second.member && sans("membres")) && !(g_enemies.count(it->second.owner) && sans("ennemis"));
    const uint32_t owner = twice ? it->second.owner : 0;
    const uint64_t sig = twice ? anim_sig(owner) : 0;
    if (twice) g_in_doubled++;
    // Ennemis : une seule décision par image. Si la 1re passe a changé l'état de l'ennemi (drapeaux
    // de demande +0xBC traités puis effacés par la tâche d'état, +0x88, +0xD8/+0xDC, +0x108…) et pas
    // seulement ses valeurs continues (minuteries, vitesse, position), la 2e passe écrasait la
    // décision avant que le jeu la voie : l'ennemi restait sur place sans attaquer jusqu'à ce qu'un
    // coup le réinitialise (mesure OPUC_KAIZO_FIELDS sur la démo du titre, champs changés par passe).
    static constexpr uint32_t SW = 0xC00 / 4;
    static uint32_t spre[SW];
    const bool state_watch = twice && g_enemies.count(owner) && !sans("etat");
    if (state_watch)
        for (uint32_t i = 0; i < SW; i++) spre[i] = rd(owner + i * 4);
    // diagnostic OPUC_KAIZO_FIELDS : mots de l'ennemi changés par la 1re passe de ses tâches
    static const bool fields = getenv("OPUC_KAIZO_FIELDS") != nullptr;
    static constexpr uint32_t FW = 0xC00 / 4;
    static uint32_t fpre[FW];
    static uint32_t fcount[FW], fpasses = 0;
    const bool fwatch = fields && twice && g_enemies.count(owner);
    if (fwatch)
        for (uint32_t i = 0; i < FW; i++) fpre[i] = rd(owner + i * 4);
    __orig_ppc_TaskUpdate(ctx, base);
    if (fwatch) {
        fpasses++;
        for (uint32_t i = 0; i < FW; i++)
            if (rd(owner + i * 4) != fpre[i]) fcount[i]++;
        static uint64_t flast = 0;
        if (now - flast > 20000) {
            flast = now;
            FILE* f = fopen("kaizo_fields.txt", "w");
            if (f) {
                fprintf(f, "%u passes\n", fpasses);
                for (uint32_t i = 0; i < FW; i++)
                    if (fcount[i]) fprintf(f, "+%03X %u (%.4f)\n", i * 4, fcount[i], (double)fcount[i] / fpasses);
                fclose(f);
            }
        }
    }
    // Une seule demande d'animation par image, comme dans le jeu d'origine (tâches, puis
    // animations) : si la 1re passe a changé l'animation du personnage, la 2e passe verrait
    // une animation pas encore liée ni avancée (ex. atterrissage : l'état suivant croit
    // l'animation finie et l'ennemi reste figé en T-pose).
    bool state_changed = false;
    if (state_watch) {
        // valeurs continues : minuteries, vitesse, position, angle (+194), coefficient décroissant (+88),
        // compteur (+228)
        static constexpr uint32_t kContinuous[] = {0x088, 0x120, 0x124, 0x128, 0x144, 0x148, 0x14C, 0x154, 0x194,
                                                   0x1BC, 0x1E8, 0x1EC, 0x1F0, 0x214, 0x218, 0x228};
        for (uint32_t i = 0; i < SW && !state_changed; i++) {
            if (rd(owner + i * 4) == spre[i]) continue;
            if (std::find(std::begin(kContinuous), std::end(kContinuous), i * 4) == std::end(kContinuous)) {
                state_changed = true;
                if (g_debug) {
                    static uint32_t hits[SW];
                    static uint64_t last = 0;
                    hits[i]++;
                    if (now - last >= 5000) {
                        last = now;
                        fprintf(stderr, "[kaizo] décisions (2e passe sautée) par champ :");
                        for (uint32_t k = 0; k < SW; k++)
                            if (hits[k]) fprintf(stderr, " +%X=%u", k * 4, hits[k]), hits[k] = 0;
                        fputc(10, stderr);
                    }
                }
            }
        }
    }
    if (twice && (state_changed || anim_sig(owner) != sig)) {
        g_task_skip++;
        g_in_doubled--;
    } else if (twice) {
        ctx.r[3] = task;
        __orig_ppc_TaskUpdate(ctx, base);
        g_extra++;
        g_in_doubled--;
    }
    if (ai_prof) {
        fold_bits(g_fb_ai, g_cnt_ai, g_fb_frame);
        g_fr_ai++;
        g_fn_trace = g_fb_frame;
    }
}

// personnage d'un modèle : comme fn_804D55E0, *(méthode +100 du modèle) + 16
static uint32_t model_chara(PPCContext& ctx, uint8_t* base, uint32_t m) {
    uint32_t fn = rd(rd(m + 4) + 100);
    if (!gptr(fn)) return 0;
    PPCContext saved = ctx;
    ctx.r[3] = m;
    guest_call(ctx, fn);
    uint32_t x = ctx.r[3];
    ctx = saved;
    return rd(x + 16);
}

static uint32_t g_motion_pre[8];
HLE(CharaMotionUpdate) {
    uint32_t m = ctx.r[3];
    {
        static const uint32_t ofs[] = {188, 192, 228, 232, 236, 248, 252, 300};
        for (int i = 0; i < 8; i++) g_motion_pre[i] = rd(m + ofs[i]);
    }
    __orig_ppc_CharaMotionUpdate(ctx, base);
    if (!speed_on() || (g_enemies.empty() && g_boss_done.empty())) return;
    if (sans("depl") || !kaizo_chara(model_chara(ctx, base, m))) return;
    // état de contact et de liaison de l'objet de déplacement : la 1re passe ne doit pas avoir
    // traité un contact (sol, mur : octets +250..+252) ni changé de support (+188, +192, +300)
    static const uint32_t ofs[] = {188, 192, 228, 232, 236, 248, 252, 300};
    static uint32_t field_hits[8];
    uint32_t pre[8];
    for (int i = 0; i < 8; i++) pre[i] = g_motion_pre[i];
    bool changed = false;
    for (int i = 0; i < 8; i++)
        if (rd(m + ofs[i]) != pre[i]) { changed = true; field_hits[i]++; }
    if (g_debug) {
        static uint64_t last = 0;
        uint64_t now = GetTickCount64();
        if (now - last >= 5000) {
            last = now;
            fprintf(stderr, "[kaizo] déplacement, champs changés :");
            for (int i = 0; i < 8; i++) fprintf(stderr, " +%u=%u", ofs[i], field_hits[i]), field_hits[i] = 0;
            fputc(10, stderr);
        }
    }
    if (changed) {
        g_motion_skip++;
        return;
    }
    ctx.r[3] = m;
    __orig_ppc_CharaMotionUpdate(ctx, base);
    g_motion_extra++;
}

// Animation (squelette) : fn_80362340, méthode +120 des objets d'animation, appelée par la
// même boucle (fn_80493B6C). Elle avance le temps de l'animation (+0x50, 4096 par image) :
// une 2e mise à jour fait jouer les animations (attaques comprises) deux fois plus vite.
HLE(CharaAnimUpdate) {
    uint32_t o = ctx.r[3];
    // repères avant la 1re passe : événement courant (u16 +68), drapeaux (+72), temps (+0x50)
    const uint32_t ev0 = rd(o + 68) >> 16, fl0 = rd(o + 72) >> 24, tm0 = rd(o + 0x50);
    __orig_ppc_CharaAnimUpdate(ctx, base);
    if (!speed_on() || (g_enemies.empty() && g_boss_done.empty())) return;
    uint32_t owner = model_chara(ctx, base, o);
    if (trace_on() && !g_boss_done.empty()) {
        static std::unordered_set<uint32_t> seen;
        if (seen.insert(o).second && g_tr_frame > 0)
            TR("nouvel objet d'animation %08X (vt %08X) : propriétaire %08X%s", o, rd(o + 4), owner,
               g_boss_done.count(owner) ? " = BOSS (doublé)" : kaizo_chara(owner) ? " = ennemi (doublé)" : " (non doublé)");
    }
    if (!kaizo_chara(owner)) return;
    {
        auto& v = g_anims[owner];
        if (std::find(v.begin(), v.end(), o) == v.end()) v.push_back(o);
    }
    if (sans("anim")) return;
    // posture de charge d'un boss (Kuma : 0x80) : l'IA la termine (attaque, variante chargée 0x92)
    // au bout d'un temps ; jouée en x2, l'animation finissait avant et le boss retombait au repos
    // Kuma : 0x80 est aussi son attaque simple (2,0 s). L'IA choisit la variante 0x92 vers 0,25 s :
    // seules les 24 premières images (0,4 s) restent à vitesse normale, la suite est accélérée.
    {
        static std::unordered_map<uint32_t, int> stance;   // objet d'animation -> images en 0x80
        if (g_boss_done.count(owner) && rd(owner + BOSS_MOTION) == 0x80) {
            if (++stance[o] <= 24) return;
        } else if (!stance.empty()) {
            stance.erase(o);
        }
    }
    // Attaques dont l'effet dépend d'un repère de l'animation du boss (boss final d'UC1, recherche
    // OPUC_KAIZO_BISECT) : prise 8A -> A0 (le lancer ne faisait aucun dégât) et saut 18 -> 1C -> 88 ->
    // 1C -> 20 (les boules ne retombaient pas). Jouées en x2, l'effet se perdait : vitesse normale.
    if (g_boss_done.count(owner)) {
        const uint32_t mo = rd(owner + BOSS_MOTION);
        if (mo == 0x8A || mo == 0xA0 || mo == 0x18 || mo == 0x1C || mo == 0x88 || mo == 0x20) return;
    }
    // L'évaluation (méthode +232, fn_80365EDC) parcourt la table de repères de l'animation et
    // envoie l'événement du repère franchi au personnage (méthode +264 : fin, boucle, changement
    // d'état...). Le jeu n'en traite qu'un par image : si la 1re passe a envoyé un événement,
    // changé d'animation ou bouclé, pas de 2e passe (sinon l'événement est écrasé avant d'être
    // lu ; ex. fin d'atterrissage perdue = ennemi figé en T-pose après un saut).
    if ((rd(o + 68) >> 16) != ev0 || (rd(o + 72) >> 24) != fl0 || rd(o + 0x50) < tm0) {
        g_anim_skip++;
        return;
    }
    const bool tr = trace_on() && g_special && owner == g_trace_boss;
    uint32_t t0 = rd(o + 0x50);
    ctx.r[3] = o;
    __orig_ppc_CharaAnimUpdate(ctx, base);
    if (tr) TR("spécial : animation du boss %08X, temps %u -> %u (x/4096)", o, t0, rd(o + 0x50));
    g_anim_extra++;
}

// Coup spécial : fn_800290EC met en file (fn_80007B30) une séquence dont le rappel fn_8002C078
// est appelé à chaque image par le gestionnaire fn_80007764 avec le personnage en r3 ; il renvoie
// 0 quand la séquence est finie. Elle n'est pas une tâche du personnage : pour un personnage
// Kaizo, elle est avancée deux fois par image (pose, caméra et durée de la cinématique).
HLE(SpecialSeqUpdate) {
    uint32_t o = ctx.r[3];
    static uint32_t last = 0;
    if (trace_on() && o != last) TR("spécial : séquence de %08X (Kaizo : %d)", o, (int)kaizo_chara(o));
    last = o;
    __orig_ppc_SpecialSeqUpdate(ctx, base);
    if (ctx.r[3] != 0 && g_boss_done.count(o)) g_boss_seq[o] = GetTickCount64();
    if (ctx.r[3] == 0 || !speed_on() || !kaizo_chara(o) || sans("seq")) return;
    if (trace_on()) TR("spécial : séquence du personnage %08X doublée", o);
    ctx.r[3] = o;
    __orig_ppc_SpecialSeqUpdate(ctx, base);
}

// Mise à jour de la scène (fn_803833A8, appelée par la boucle de jeu fn_803C0E68 avant le rendu).
// Pendant le coup spécial d'un boss Kaizo (boss+0x10 != 0), la cinématique dépend de systèmes
// communs (caméra, file de mise en scène fn_80007764) : toute la scène est avancée deux fois.
// Garde-fou : un boss dont +0x10 reste non nul plus de 20 s sans aucune séquence de coup spécial
// depuis 3 s (boss vaincu resté dans la table, ou mémoire réutilisée) ne compte plus.
static bool boss_special() {
    const uint64_t now = GetTickCount64();
    for (auto& [b, ai] : g_boss_done) {
        // +0x10 = 0x150 pendant un coup spécial ; 4 = boss K.O. (combat à deux boss : le vaincu reste
        // dans la table tant que l'autre se bat, +0x10 alterne entre 4 et 0) -> pas un coup spécial
        const uint32_t f = gptr(b) ? rd(b + 0x10) : 0;
        if (f == 0 || (f & 4)) {
            g_boss_flag.erase(b);
            continue;
        }
        const uint64_t since = g_boss_flag.try_emplace(b, now).first->second;
        auto sq = g_boss_seq.find(b);
        const uint64_t seq = sq == g_boss_seq.end() ? since : std::max(sq->second, since);
        if (now - since > 20000 && now - seq > 3000) continue;
        return true;
    }
    return false;
}

// Journal léger, toujours actif (logs\<ID>.log) : état des boss suivis et doublement de toute la
// scène, à chaque changement. Sert à diagnostiquer les combats à plusieurs boss.
static void boss_watch(uint64_t now) {
    static std::unordered_map<uint32_t, std::string> last;
    static bool last_sp = false;
    static uint32_t last_n = ~0u;
    const uint32_t n = mem_r32(BOSS_COUNT);
    if (n != last_n && !g_boss_done.empty()) fprintf(stderr, "[kaizo] nombre de boss : %u%c", n, 10);
    last_n = n;
    for (auto it = last.begin(); it != last.end();) it = g_boss_done.count(it->first) ? std::next(it) : last.erase(it);
    for (auto& [b, ai] : g_boss_done) {
        char st[160];
        auto sq = g_boss_seq.find(b);
        snprintf(st, sizeof st, "table %d, +10 = %X, tâche IA %s", (int)boss_in_table(b), gptr(b) ? rd(b + 0x10) : 0,
                 task_alive(ai, b) ? "vivante" : "détruite");  // (animation : trop bavard, journal de 5 s)
        if (last[b] == st) continue;
        last[b] = st;
        fprintf(stderr, "[kaizo] boss %08X : %s, dernière séquence de spécial il y a %lld ms%c", b, st,
                sq == g_boss_seq.end() ? -1LL : (long long)(now - sq->second), 10);
    }
    const bool sp = speed_on() && boss_special();
    if (sp != last_sp) fprintf(stderr, "[kaizo] scène entière doublée (coup spécial) : %s%c", sp ? "DÉBUT" : "fin", 10);
    last_sp = sp;
}

// fn_803833A8 = traitement d'UNE tâche racine (messages en file à +60, puis TaskUpdate) ;
// l'ordonnanceur fn_803C0E68 l'appelle pour chaque tâche de la liste (suivante à +12,
// +48 non nul = arrêt de la boucle).
// Pendant un coup spécial de boss Kaizo, chaque tâche racine est traitée deux fois, mais
// seulement si la 1re passe l'a laissée intacte : une tâche supprimée, déliée ou dont l'état
// a changé (drapeaux +44/+45, file +60) n'est jamais relancée.
HLE(SceneUpdate) {
    const uint32_t t = ctx.r[3];
    const bool special = speed_on() && !sans("scene") && boss_special() && gptr(t);
    uint32_t args[8];
    for (int i = 0; i < 8; i++) args[i] = ctx.r[3 + i];
    uint32_t next = 0, flags = 0, queue = 0;
    if (special) { next = rd(t + 12); flags = rd(t + 44) & 0xFFFF0000u; queue = rd(t + 60); }
    __orig_ppc_SceneUpdate(ctx, base);
    if (!special || !boss_special()) return;
    const bool intact = rd(t + 12) == next && rd(t + 48) == 0 &&
                        (rd(t + 44) & 0xFFFF0000u) == flags && rd(t + 60) == queue;
    if (!intact) {
        if (trace_on()) TR("tâche %08X non doublée (modifiée par la 1re passe)", t);
        return;
    }
    g_whole = true;
    for (int i = 0; i < 8; i++) ctx.r[3 + i] = args[i];
    __orig_ppc_SceneUpdate(ctx, base);
    g_whole = false;
}
