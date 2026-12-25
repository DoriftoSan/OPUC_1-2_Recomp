// Sauvegardes Kaizo : une partie commencée avec le mod Kaizo est marquée (fichier kaizo.txt dans le
// dossier data/ du jeu, à côté de share/ qui contient les sauvegardes) ; elle porte une tête de mort
// dans le livre des sauvegardes et ne se lance qu'avec le mod. Une partie normale ne se lance pas
// avec le mod (une nouvelle partie, si). Partie Kaizo lancée sans le mod : fenêtre de choix (continuer
// sans Kaizo -> marque retirée pour toujours, ou annuler).
//
// Gestionnaire de sauvegarde (objet r3) :
//   SaveLoad  (UC1 fn_80248E70, UC2 fn_80253B28) : +36 != 0 -> system.bin ; fichiers userNN :
//             +48 != 0 -> tous (liste), sinon l'emplacement +44 ; tampon +40, taille +28.
//   SaveWrite (UC1 fn_802484AC, UC2 fn_80253164) : écrit l'emplacement +44.
// Requêtes au gestionnaire (fil à part ; +108 = requête, +104 = 2 au repos, +156 = réussite de la
// dernière) : SaveReq2 (UC1 fn_8024AB84) charge l'emplacement r4 (« Démarrer »), SaveReq7
// (fn_8024ABBC) copie r5 vers r4, SaveReq8 (fn_8024ABE0) efface r4 (seul system.bin est réécrit).
// Refus : la requête part normalement, puis la tâche de chargement (fn_80245780) se termine en échec
// sans lire le fichier ; le livre revient alors à la liste. Livre ouvert : hook « savebook » sur sa
// boucle principale (UC1 0x80205FA0 dans fn_80205C74, UC2 0x8020CDA8).
//
// Marque d'une partie = mods actifs à son début (bits) : 0 normale, 1 Kaizo (tête de mort), 2 Nuzlocke
// (tête de mort rouge), 3 les deux. Ancien format (sans « version=2 ») : 2 voulait dire Kaizo + Nuzlocke
// -> lu comme 3. Mod Nuzlocke (nuzlocke.cpp) : kaizo.txt
// garde aussi par partie les personnages morts (mortsN, masque des identifiants) et la partie perdue
// (perduN : tout l'équipage débloqué est mort -> lancement refusé jusqu'à l'effacement).
// Partie en cours : liée à son emplacement au chargement (SaveReq2) ou à la première sauvegarde
// (nouvelle partie) ; le livre n'existe qu'à l'écran titre (la sauvegarde en jeu passe par
// fn_800A0B68 / fn_8025E698), le revoir délie la partie.
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#include <imgui.h>

#include "hle.h"
#include "memory.h"
#include "ppc_context.h"
#include "settings.h"

bool kaizo_active();
bool nuzlocke_active();
std::string nand_host_path(const std::string& p);
int menu_ui_lang();

static bool save_debug() {
    static const bool on = getenv("OPUC_SAVE_DEBUG") != nullptr;
    return on;
}

// diagnostic (OPUC_SAVE_DEBUG=1) : ajouté à la fin de save_debug_log.txt, jamais écrasé
static void slog(const char* what, uint32_t o, int result) {
    if (!save_debug()) return;
    static FILE* f = [] {
        FILE* x = fopen("save_debug_log.txt", "a");
        if (x) {
            SYSTEMTIME t;
            GetLocalTime(&t);
            fprintf(x, "=== lancement %02d/%02d %02dh%02d%c", t.wDay, t.wMonth, t.wHour, t.wMinute, 10);
        }
        return x;
    }();
    if (!f) return;
    SYSTEMTIME t;
    GetLocalTime(&t);
    fprintf(f, "%02dh%02dm%02ds %s : objet %08X", t.wHour, t.wMinute, t.wSecond, what, o);
    if (o)
        fprintf(f, ", +36 %08X, +40 %08X, emplacement +44 = %d, +48 = %u", mem_r32(o + 36), mem_r32(o + 40),
                (int)mem_r32(o + 44), (unsigned)g_base[o + 48]);
    fprintf(f, " -> %d [pile", result);
    if (g_cs)
        for (int i = g_cs->depth - 1, k = 0; i >= 0 && k < 8; i--, k++) fprintf(f, " %08X", g_cs->addr[i]);
    fprintf(f, "]%c", 10);
    fflush(f);
}

static bool is_uc2() { return g_game_id[1] == 'I'; }  // RIUP (UC2) / ROUP (UC1)

// ---- marques Kaizo des trois emplacements (kaizo.txt) ----------------------------------
static std::string data_dir() {
    char t[64];
    snprintf(t, sizeof t, "/title/00010000/%02x%02x%02x%02x/data", (uint8_t)g_game_id[0], (uint8_t)g_game_id[1],
             (uint8_t)g_game_id[2], (uint8_t)g_game_id[3]);
    return nand_host_path(t);
}

static std::atomic<int> g_flag[3];  // bits : 1 Kaizo, 2 Nuzlocke (0 partie normale)
static std::atomic<uint32_t> g_dead[3];  // Nuzlocke : personnages morts (bit = identifiant)
static std::atomic<int> g_lost[3];       // Nuzlocke : partie perdue
static std::atomic<bool> g_flags_loaded{false};

static int wanted_mode() { return (kaizo_active() ? 1 : 0) | (nuzlocke_active() ? 2 : 0); }

static void load_flags() {
    if (g_flags_loaded) return;
    int v3[3] = {0, 0, 0}, l3[3] = {0, 0, 0};
    uint32_t d3[3] = {0, 0, 0};
    bool v2 = false;  // format à bits (sinon ancien : 2 = Kaizo + Nuzlocke)
    if (FILE* f = fopen((data_dir() + "/kaizo.txt").c_str(), "r")) {
        char line[128];
        int slot, v;
        unsigned m;
        while (fgets(line, sizeof line, f)) {
            if (sscanf(line, "version=%d", &v) == 1 && v >= 2) v2 = true;
            if (sscanf(line, "partie%d=%d", &slot, &v) == 2 && slot >= 1 && slot <= 3) v3[slot - 1] = std::clamp(v, 0, 3);
            if (sscanf(line, "morts%d=%x", &slot, &m) == 2 && slot >= 1 && slot <= 3) d3[slot - 1] = m;
            if (sscanf(line, "perdu%d=%d", &slot, &v) == 2 && slot >= 1 && slot <= 3) l3[slot - 1] = v != 0;
        }
        fclose(f);
    }
    if (!v2)
        for (int& v : v3) v = v == 2 ? 3 : v;
    for (int i = 0; i < 3; i++) g_flag[i] = v3[i], g_dead[i] = d3[i], g_lost[i] = l3[i];
    g_flags_loaded = true;
}

static void save_flags() {
    const std::string path = data_dir() + "/kaizo.txt", tmp = path + ".tmp";
    FILE* f = fopen(tmp.c_str(), "w");
    if (!f) return;
    fprintf(f, "# Mods actifs au début de chaque partie : 0 aucun, 1 Kaizo, 2 Nuzlocke, 3 Kaizo + Nuzlocke.%c", 10);
    fprintf(f, "# Une partie ne se lance qu'avec ces mods.%c", 10);
    fprintf(f, "version=2%c", 10);
    fprintf(f, "# Nuzlocke : mortsN = personnages morts (bits), perduN = tout l'équipage est mort.%c", 10);
    for (int i = 0; i < 3; i++)
        fprintf(f, "partie%d=%d%cmorts%d=%x%cperdu%d=%d%c", i + 1, (int)g_flag[i], 10, i + 1, (unsigned)g_dead[i], 10, i + 1,
                (int)g_lost[i], 10);
    fclose(f);
    MoveFileExA(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING);
}

static void set_slot(int slot, int mode, uint32_t dead, bool lost, const char* why) {
    if (slot < 0 || slot > 2) return;
    load_flags();
    char w[128];
    snprintf(w, sizeof w, "marque partie %d : %d -> %d, morts %x -> %x, perdu %d -> %d (%s)", slot + 1, (int)g_flag[slot], mode,
             (unsigned)g_dead[slot], (unsigned)dead, (int)g_lost[slot], (int)lost, why);
    slog(w, 0, 0);
    if (g_flag[slot] == mode && g_dead[slot] == dead && g_lost[slot] == (int)lost) return;
    g_flag[slot] = mode, g_dead[slot] = dead, g_lost[slot] = lost;
    save_flags();
}

// ---- partie en cours (Nuzlocke) ----------------------------------------------------------
static std::atomic<int> g_cur{-1};         // emplacement de la partie en cours (-1 : pas encore sauvegardée)
static std::atomic<uint32_t> g_session{0};  // morts de la partie en cours
static std::atomic<int> g_pending{-1};     // chargement accepté depuis le livre, pas encore en jeu
static std::atomic<bool> g_title{false};   // livre vu depuis la dernière image de jeu

// appelé à chaque image de jeu (hook « player ») : lie la partie après l'écran titre
void nuz_session_tick() {
    if (!g_title.exchange(false)) return;
    load_flags();
    const int p = g_pending.exchange(-1);
    g_cur = p;
    g_session = p >= 0 ? (uint32_t)g_dead[p] : 0;
    char w[96];
    snprintf(w, sizeof w, "partie en cours : emplacement %d, morts %x", p, (unsigned)g_session);
    slog(w, 0, 0);
}
uint32_t nuz_dead_mask() { return g_session; }
void nuz_mark_dead(int id) {
    const uint32_t m = g_session | 1u << id;
    if (m == g_session) return;
    g_session = m;
    const int c = g_cur;
    if (c >= 0) set_slot(c, g_flag[c], m, g_lost[c], "K.O.");
}
void nuz_mark_lost() {
    const int c = g_cur;
    if (c >= 0) set_slot(c, g_flag[c], g_session, true, "tout l'équipage est mort");
}

static bool slot_used(int slot) {
    char name[32];
    snprintf(name, sizeof name, "/share/user%02d.bin", slot);
    return GetFileAttributesA((data_dir() + name).c_str()) != INVALID_FILE_ATTRIBUTES;
}

// copie en cours (SaveReq7) : l'écriture de la destination reprend la marque de la source
static int g_copy_dst = -1;
static int g_copy_flag = 0;
static uint32_t g_copy_dead = 0;
static bool g_copy_lost = false;

HLE(SaveWrite) {
    const uint32_t o = ctx.r[3];
    const int slot = (int)mem_r32(o + 44);
    slog("écriture (avant)", o, 0);
    __orig_ppc_SaveWrite(ctx, base);
    slog("écriture (après)", o, (int)ctx.r[3]);
    if (ctx.r[3] == 0 || slot < 0 || slot > 2) return;  // échec, ou system.bin seul
    if (slot == g_copy_dst) {
        set_slot(slot, g_copy_flag, g_copy_dead, g_copy_lost, "copie");
        g_copy_dst = -1;
    } else {
        // partie en cours (nouvelle partie : première sauvegarde) ; ses morts suivent
        set_slot(slot, wanted_mode(), nuzlocke_active() ? (uint32_t)g_session : 0, false, "sauvegarde");
        g_cur = slot;
    }
}

// lancement refusé (SaveReq2) : le chargement de cet emplacement échoue sans message du jeu
static int g_refuse_slot = -1;
static std::atomic<uint64_t> g_refused_at{0};
static std::atomic<int> g_refused_mode{0};  // marque de la partie refusée (bits, 4 : partie Nuzlocke perdue)
// Partie Kaizo lancée sans le mod (le reste des mods correspond) : au lieu du simple refus, fenêtre de
// choix (jeu en pause, menu_is_open) : continuer sans Kaizo (marque retirée pour toujours, puis
// « Démarrer » à nouveau) ou annuler.
static std::atomic<int> g_ask_slot{-1};    // partie concernée (SaveReq2 -> SaveLoad)
static std::atomic<int> g_dialog_slot{-1}; // fenêtre ouverte pour cette partie
static std::atomic<int> g_after{0};        // message après la fenêtre : 1 continuer, 2 annuler
static std::atomic<uint64_t> g_after_at{0};
bool kaizo_dialog_open() { return g_dialog_slot >= 0; }

HLE(SaveLoad) {
    const uint32_t o = ctx.r[3];
    const uint32_t f36 = mem_r32(o + 36), f40 = mem_r32(o + 40), f44 = mem_r32(o + 44);
    const unsigned f48 = g_base[o + 48];
    if (g_refuse_slot >= 0 && f36 == 0 && f48 == 0 && (int)f44 == g_refuse_slot) {
        // tâche finie en échec (résultat 3), sans message : le livre se referme puis se rouvre sur la
        // liste. (4 = « pas de données » : le jeu proposerait ensuite de sauvegarder -> à éviter)
        const int res = 3;
        g_refuse_slot = -1;
        mem_w32(o + 8, (uint32_t)res);
        mem_w32(o + 12, 0);
        ctx.r[3] = 0;
        if (g_ask_slot == (int)f44) {
            g_dialog_slot = (int)f44;  // fenêtre de choix au lieu du message de refus
            g_ask_slot = -1;
        } else {
            g_refused_at = GetTickCount64();
        }
        slog("chargement refusé", o, res);
        return;
    }
    __orig_ppc_SaveLoad(ctx, base);
    if (save_debug()) {
        // champs relevés à l'entrée (la fonction les modifie)
        const uint32_t a36 = mem_r32(o + 36), a40 = mem_r32(o + 40), a44 = mem_r32(o + 44);
        const uint8_t a48 = g_base[o + 48];
        mem_w32(o + 36, f36), mem_w32(o + 40, f40), mem_w32(o + 44, f44), g_base[o + 48] = (uint8_t)f48;
        slog("chargement", o, (int)ctx.r[3]);
        mem_w32(o + 36, a36), mem_w32(o + 40, a40), mem_w32(o + 44, a44), g_base[o + 48] = a48;
    }
}

// ---- refus de « Démarrer » -------------------------------------------------------------
HLE(SaveReq2) {
    const int slot = (int)ctx.r[4];
    // « Démarrer » dans le livre (UC2 : deux appels dans fn_8020BCCC)
    const bool from_book = is_uc2() ? ctx.lr == 0x8020BF14u || ctx.lr == 0x8020C020u : ctx.lr == 0x80205214u;
    load_flags();
    char w[128];
    snprintf(w, sizeof w, "requête de chargement (lr %08X)", ctx.lr);
    slog(w, 0, slot);
    g_refuse_slot = -1;
    g_ask_slot = -1;
    g_copy_dst = -1;
    g_pending = -1;
    if (from_book && slot >= 0 && slot <= 2) {
        // diagnostic : OPUC_ANY_SAVE=1 avec une copie des sauvegardes (OPUC_NAND_ROOT) -> toute partie
        // se lance, pour comparer un combat avec et sans mod
        if ((g_flag[slot] != wanted_mode() || g_lost[slot]) && !(getenv("OPUC_NAND_ROOT") && getenv("OPUC_ANY_SAVE"))) {
            g_refuse_slot = slot;
            if ((g_flag[slot] & 1) && !kaizo_active() && (g_flag[slot] & ~1) == wanted_mode() && !g_lost[slot])
                g_ask_slot = slot;  // seul le mod Kaizo manque : le joueur choisit
            g_refused_mode = (int)g_flag[slot] | (g_lost[slot] ? 4 : 0);
            snprintf(w, sizeof w, "lancement refusé : partie %d (marque %d, perdue %d) avec le mode %d", slot + 1,
                     (int)g_flag[slot], (int)g_lost[slot], wanted_mode());
            slog(w, 0, slot);
        } else {
            g_pending = slot;
        }
    }
    __orig_ppc_SaveReq2(ctx, base);
}

HLE(SaveReq7) {
    load_flags();
    const int dst = (int)ctx.r[4], src = (int)ctx.r[5];
    slog("requête de copie", 0, src * 10 + dst);
    if (dst >= 0 && dst <= 2 && src >= 0 && src <= 2) {
        g_copy_dst = dst;
        g_copy_flag = g_flag[src];
        g_copy_dead = g_dead[src];
        g_copy_lost = g_lost[src] != 0;
    }
    __orig_ppc_SaveReq7(ctx, base);
}

HLE(SaveReq8) {
    set_slot((int)ctx.r[4], 0, 0, false, "effacement");
    __orig_ppc_SaveReq8(ctx, base);
}

// ---- livre des sauvegardes à l'écran ---------------------------------------------------
// hook « savebook » : boucle principale du livre (une fois par image tant qu'il attend une action ;
// pas pendant les dialogues Copier / Effacer ni l'ouverture et la fermeture)
static std::atomic<uint64_t> g_book_first{0}, g_book_last{0};
PPC_FUNC(ppc_hook_savebook) {
    const uint64_t now = GetTickCount64();
    if (now - g_book_last > 250) g_book_first = now;
    g_book_last = now;
    g_title = true;  // écran titre : la prochaine partie sera liée à son emplacement
    extern uint64_t g_script_sync;  // diagnostic OPUC_SCRIPT : temps relatifs au livre
    if (!g_script_sync) g_script_sync = now;
}

// Tête de mort centrée en c, hauteur h : encre du livre (Kaizo) ou rouge (Nuzlocke)
static void draw_skull(ImDrawList* dl, ImVec2 c, float h, float alpha, bool red = false) {
    const ImU32 ink = red ? IM_COL32(178, 22, 18, (int)(255 * alpha)) : IM_COL32(72, 38, 16, (int)(255 * alpha)),
                paper = IM_COL32(246, 226, 160, (int)(255 * alpha)),
                halo = IM_COL32(255, 244, 200, (int)(200 * alpha));
    const float r = h * 0.36f;
    const ImVec2 head{c.x, c.y - h * 0.12f};
    const ImVec2 j0{c.x - r * 0.62f, head.y + r * 0.55f}, j1{c.x + r * 0.62f, c.y + h * 0.42f};
    // halo clair (comme le contour des titres du livre)
    dl->AddCircleFilled(head, r + h * 0.06f, halo, 32);
    dl->AddRectFilled({j0.x - h * 0.06f, j0.y}, {j1.x + h * 0.06f, j1.y + h * 0.06f}, halo, h * 0.12f);
    // crâne et mâchoire
    dl->AddCircleFilled(head, r, ink, 32);
    dl->AddRectFilled(j0, j1, ink, h * 0.08f);
    // orbites, nez, dents
    const float er = r * 0.30f;
    dl->AddCircleFilled({head.x - r * 0.40f, head.y + r * 0.12f}, er, paper, 16);
    dl->AddCircleFilled({head.x + r * 0.40f, head.y + r * 0.12f}, er, paper, 16);
    const float ny = head.y + r * 0.55f;
    dl->AddTriangleFilled({c.x, ny - r * 0.16f}, {c.x - r * 0.13f, ny + r * 0.10f}, {c.x + r * 0.13f, ny + r * 0.10f},
                          paper);
    const float ty0 = j1.y - (j1.y - j0.y) * 0.55f, ty1 = j1.y - h * 0.03f;
    for (int i = 1; i <= 3; i++) {
        const float x = j0.x + (j1.x - j0.x) * i / 4.f;
        dl->AddLine({x, ty0}, {x, ty1}, paper, std::max(1.f, h * 0.045f));
    }
}

// mode : marque de la partie refusée (bits : 1 Kaizo, 2 Nuzlocke ; 4 = partie Nuzlocke perdue)
static const char* refusal_text(int mode) {
    static const char* txt[5][5] = {
        {"Cette partie a été commencée sans mod :\ndésactivez Kaizo et Nuzlocke (F10 > Mods) puis redémarrez le jeu pour la lancer.",
         "This game was started without mods:\ndisable Kaizo and Nuzlocke (F10 > Mods) and restart the game to play it.",
         "Dieses Spiel wurde ohne Mods begonnen:\ndeaktiviere Kaizo und Nuzlocke (F10 > Mods) und starte das Spiel neu.",
         "Esta partida se empezó sin mods:\ndesactiva Kaizo y Nuzlocke (F10 > Mods) y reinicia el juego para jugarla.",
         "Questa partita è stata iniziata senza mod:\ndisattiva Kaizo e Nuzlocke (F10 > Mods) e riavvia il gioco per giocarla."},
        {"Cette partie a été commencée avec le mod Kaizo, sans Nuzlocke :\nréglez les mods ainsi (F10 > Mods) puis redémarrez le jeu pour la lancer.",
         "This game was started with the Kaizo mod, without Nuzlocke:\nset the mods this way (F10 > Mods) and restart the game to play it.",
         "Dieses Spiel wurde mit der Kaizo-Mod begonnen, ohne Nuzlocke:\nstelle die Mods so ein (F10 > Mods) und starte das Spiel neu.",
         "Esta partida se empezó con el mod Kaizo, sin Nuzlocke:\nconfigura así los mods (F10 > Mods) y reinicia el juego para jugarla.",
         "Questa partita è stata iniziata con la mod Kaizo, senza Nuzlocke:\nimposta così le mod (F10 > Mods) e riavvia il gioco per giocarla."},
        {"Cette partie a été commencée avec le mod Nuzlocke, sans Kaizo :\nréglez les mods ainsi (F10 > Mods) puis redémarrez le jeu pour la lancer.",
         "This game was started with the Nuzlocke mod, without Kaizo:\nset the mods this way (F10 > Mods) and restart the game to play it.",
         "Dieses Spiel wurde mit der Nuzlocke-Mod begonnen, ohne Kaizo:\nstelle die Mods so ein (F10 > Mods) und starte das Spiel neu.",
         "Esta partida se empezó con el mod Nuzlocke, sin Kaizo:\nconfigura así los mods (F10 > Mods) y reinicia el juego para jugarla.",
         "Questa partita è stata iniziata con la mod Nuzlocke, senza Kaizo:\nimposta così le mod (F10 > Mods) e riavvia il gioco per giocarla."},
        {"Cette partie a été commencée avec les mods Kaizo et Nuzlocke :\nactivez-les (F10 > Mods) puis redémarrez le jeu pour la lancer.",
         "This game was started with the Kaizo and Nuzlocke mods:\nenable them (F10 > Mods) and restart the game to play it.",
         "Dieses Spiel wurde mit den Mods Kaizo und Nuzlocke begonnen:\naktiviere sie (F10 > Mods) und starte das Spiel neu.",
         "Esta partida se empezó con los mods Kaizo y Nuzlocke:\nactívalos (F10 > Mods) y reinicia el juego para jugarla.",
         "Questa partita è stata iniziata con le mod Kaizo e Nuzlocke:\nattivale (F10 > Mods) e riavvia il gioco per giocarla."},
        {"Cette partie Nuzlocke est perdue : tout l'équipage est tombé K.O.\nEffacez-la pour commencer une nouvelle aventure.",
         "This Nuzlocke game is lost: the whole crew has been knocked out.\nDelete it to start a new adventure.",
         "Dieses Nuzlocke-Spiel ist verloren: die ganze Crew ist K.O. gegangen.\nLösche es, um ein neues Abenteuer zu beginnen.",
         "Esta partida Nuzlocke está perdida: toda la tripulación ha caído K.O.\nBórrala para empezar una nueva aventura.",
         "Questa partita Nuzlocke è persa: tutta la ciurma è stata messa K.O.\nCancellala per iniziare una nuova avventura."},
    };
    return txt[(mode & 4) ? 4 : (mode & 3)][menu_ui_lang()];
}

// marques d'une partie, la première centrée en c : tête de mort (Kaizo), tête de mort rouge (Nuzlocke)
static int marks_count(int mode) { return (mode & 1) + (mode >> 1 & 1); }
static void draw_marks(ImDrawList* dl, ImVec2 c, float h, float alpha, int mode) {
    if (mode & 1) draw_skull(dl, c, h, alpha);
    if (mode & 2) draw_skull(dl, {c.x + ((mode & 1) ? h * 0.85f : 0.f), c.y}, h, alpha, true);
}

void nuz_select_draw(ImDrawList* dl, ImVec2 g0, float gw, float gh);
void menu_block_input_until_release();

static const char* dlg_text(int i) {
    static const char* t[7][5] = {
        {"Partie Kaizo", "Kaizo game", "Kaizo-Spiel", "Partida Kaizo", "Partita Kaizo"},
        {"Cette partie a été commencée avec le mod Kaizo, qui n'est pas activé.\n\n"
         "La lancer sans le mod désactivera le mod Kaizo définitivement sur cette sauvegarde :\n"
         "pour rejouer en Kaizo, il faudra commencer une nouvelle partie.",
         "This game was started with the Kaizo mod, which is not enabled.\n\n"
         "Playing it without the mod will permanently disable the Kaizo mod on this save:\n"
         "to play Kaizo again, you will have to start a new game.",
         "Dieses Spiel wurde mit der Kaizo-Mod begonnen, die nicht aktiviert ist.\n\n"
         "Wenn du es ohne die Mod spielst, wird die Kaizo-Mod für diesen Spielstand endgültig deaktiviert:\n"
         "um wieder Kaizo zu spielen, musst du ein neues Spiel beginnen.",
         "Esta partida se empezó con el mod Kaizo, que no está activado.\n\n"
         "Jugarla sin el mod desactivará el mod Kaizo para siempre en esta partida:\n"
         "para volver a jugar en Kaizo, habrá que empezar una partida nueva.",
         "Questa partita è stata iniziata con la mod Kaizo, che non è attiva.\n\n"
         "Giocarla senza la mod disattiverà la mod Kaizo per sempre su questo salvataggio:\n"
         "per giocare di nuovo in Kaizo, bisognerà iniziare una nuova partita."},
        {"Continuer sans Kaizo", "Continue without Kaizo", "Ohne Kaizo fortfahren", "Continuar sin Kaizo", "Continua senza Kaizo"},
        {"Annuler", "Cancel", "Abbrechen", "Cancelar", "Annulla"},
        {"Pour la jouer en Kaizo : annulez, activez le mod Kaizo (F10 > Mods) puis redémarrez le jeu.",
         "To play it in Kaizo: cancel, enable the Kaizo mod (F10 > Mods) and restart the game.",
         "Um es in Kaizo zu spielen: abbrechen, die Kaizo-Mod aktivieren (F10 > Mods) und das Spiel neu starten.",
         "Para jugarla en Kaizo: cancela, activa el mod Kaizo (F10 > Mods) y reinicia el juego.",
         "Per giocarla in Kaizo: annulla, attiva la mod Kaizo (F10 > Mods) e riavvia il gioco."},
        {"Mod Kaizo retiré de cette partie : choisissez-la de nouveau et appuyez sur Démarrer.",
         "Kaizo mod removed from this game: choose it again and press Start.",
         "Kaizo-Mod von diesem Spiel entfernt: wähle es erneut und drücke auf Starten.",
         "Mod Kaizo retirado de esta partida: elígela de nuevo y pulsa Empezar.",
         "Mod Kaizo rimossa da questa partita: sceglila di nuovo e premi Inizia."},
        {"Activez le mod Kaizo (F10 > Mods) puis redémarrez le jeu pour lancer cette partie.",
         "Enable the Kaizo mod (F10 > Mods) and restart the game to play this game.",
         "Aktiviere die Kaizo-Mod (F10 > Mods) und starte das Spiel neu, um dieses Spiel zu spielen.",
         "Activa el mod Kaizo (F10 > Mods) y reinicia el juego para jugar esta partida.",
         "Attiva la mod Kaizo (F10 > Mods) e riavvia il gioco per giocare questa partita."},
    };
    return t[i][menu_ui_lang()];
}

// fenêtre de choix (jeu en pause tant qu'elle est ouverte)
static void draw_kaizo_dialog(ImVec2 g0, float gw, float gh) {
    const int slot = g_dialog_slot;
    if (slot < 0) return;
    ImGuiIO& io = ImGui::GetIO();
    static int shown = -1;
    const bool appearing = shown != slot;
    shown = slot;
    ImGui::SetNextWindowPos({g0.x + gw * 0.5f, g0.y + gh * 0.5f}, ImGuiCond_Always, {0.5f, 0.5f});
    ImGui::SetNextWindowBgAlpha(0.94f);
    if (appearing) ImGui::SetNextWindowFocus();
    ImGui::Begin("##kaizo_choix", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings |
                     ImGuiWindowFlags_NoMove);
    ImGui::SetWindowFontScale(std::clamp(gh / 1080.f * 1.25f, 0.6f, 2.f) / io.FontGlobalScale);
    const float h = ImGui::GetTextLineHeight() * 2.f;
    const ImVec2 p = ImGui::GetCursorScreenPos();
    draw_marks(ImGui::GetWindowDrawList(), {p.x + h * 0.5f, p.y + h * 0.5f}, h, 1.f, g_flag[slot]);
    ImGui::Dummy({h * (marks_count(g_flag[slot]) == 2 ? 1.85f : 1.f), h});
    ImGui::SameLine(0, h * 0.4f);
    ImGui::SetCursorPosY(ImGui::GetCursorPosY() + h * 0.25f);
    ImGui::TextColored({1.f, 0.78f, 0.25f, 1.f}, "%s", dlg_text(0));
    ImGui::Spacing();
    ImGui::TextUnformatted(dlg_text(1));
    ImGui::Spacing();
    ImGui::TextDisabled("%s", dlg_text(4));
    ImGui::Spacing();
    ImGui::Spacing();
    const float bw = ImGui::CalcTextSize(dlg_text(2)).x + ImGui::GetStyle().FramePadding.x * 4;
    int choice = 0;
    if (ImGui::Button(dlg_text(2), {bw, 0})) choice = 1;
    ImGui::SameLine();
    if (appearing) ImGui::SetKeyboardFocusHere();  // « Annuler » par défaut
    if (ImGui::Button(dlg_text(3), {bw, 0})) choice = 2;
    if (ImGui::IsKeyPressed(ImGuiKey_Escape, false) || ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, false)) choice = 2;
    {  // essai automatique : OPUC_DIALOG_AUTO=1 (continuer) ou 2 (annuler), au bout de 3 s
        static uint64_t t0 = 0;
        if (appearing) t0 = GetTickCount64();
        if (const char* a = getenv("OPUC_DIALOG_AUTO"); a && GetTickCount64() - t0 > 3000) choice = atoi(a) == 1 ? 1 : 2;
    }
    ImGui::End();
    if (!choice) return;
    if (choice == 1) set_slot(slot, g_flag[slot] & ~1, g_dead[slot], g_lost[slot] != 0, "Kaizo retiré (choix du joueur)");
    slog(choice == 1 ? "fenêtre Kaizo : continuer sans Kaizo" : "fenêtre Kaizo : annuler", 0, slot);
    g_after = choice;
    g_after_at = GetTickCount64();
    g_dialog_slot = -1;
    shown = -1;
    menu_block_input_until_release();  // la touche de validation ne passe pas au livre
}

// appelé à chaque image par menu_frame()
void kaizo_saves_draw() {
    const uint64_t now = GetTickCount64();
    ImGuiIO& io = ImGui::GetIO();
    // image du jeu dans la fenêtre (format forcé 16:9 ou 4:3, centrée)
    const float ar = game_aspect(g_settings);
    float gw = io.DisplaySize.x, gh = io.DisplaySize.y;
    if (gw / gh > ar)
        gw = gh * ar;
    else
        gh = gw / ar;
    const ImVec2 g0{(io.DisplaySize.x - gw) * 0.5f, (io.DisplaySize.y - gh) * 0.5f};

    // livre ouvert (après l'animation d'ouverture) : tête de mort à droite du titre « Partie N »
    const uint64_t first = g_book_first, last = g_book_last;
    if (save_debug()) {
        static uint64_t t = 0;
        if (now - t > 1000) {
            t = now;
            load_flags();
            fprintf(stderr, "[kaizo] livre %llu/%llu ms, marques %d%d%d, %s, emplacements %d%d%d%c",
                    (unsigned long long)(last ? now - last : 0), (unsigned long long)(first ? now - first : 0),
                    (int)g_flag[0], (int)g_flag[1], (int)g_flag[2], data_dir().c_str(), slot_used(0), slot_used(1),
                    slot_used(2), 10);
        }
    }
    if (last && now - last < 120) {
        load_flags();
        const float alpha = std::min(1.f, (now - first) / 200.f);
        // positions relevées en 16:9 ; en 4:3 le jeu garde la même mise en page sans la compression horizontale
        const float x = hud_x(g_settings, 0.405f);
        static const float ys[3] = {0.170f, 0.382f, 0.594f};
        ImDrawList* dl = ImGui::GetBackgroundDrawList();
        for (int i = 0; i < 3; i++)
            if (g_flag[i] && slot_used(i)) draw_marks(dl, {g0.x + gw * x, g0.y + gh * ys[i]}, gh * 0.056f, alpha, g_flag[i]);
    }

    nuz_select_draw(ImGui::GetBackgroundDrawList(), g0, gw, gh);
    draw_kaizo_dialog(g0, gw, gh);

    // message de refus, ou suite de la fenêtre de choix
    const bool after = g_after_at > g_refused_at;
    const uint64_t at = after ? g_after_at : g_refused_at;
    if (at && now - at < 6000 && g_dialog_slot < 0) {
        const float alpha = std::min(1.f, (6000 - (now - at)) / 400.f);
        ImGui::SetNextWindowPos({g0.x + gw * 0.5f, g0.y + gh * 0.88f}, ImGuiCond_Always, {0.5f, 0.5f});
        ImGui::SetNextWindowBgAlpha(0.85f);
        ImGui::PushStyleVar(ImGuiStyleVar_Alpha, alpha);
        ImGui::Begin("##kaizo_refus", nullptr,
                     ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoInputs |
                         ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoFocusOnAppearing);
        ImGui::SetWindowFontScale(std::clamp(gh / 1080.f * 1.25f, 0.6f, 2.f) / io.FontGlobalScale);
        const ImVec2 p = ImGui::GetCursorScreenPos();
        const float h = ImGui::GetTextLineHeight() * 2.f;
        const int mode = g_refused_mode, marks = after ? (g_after == 1 ? mode & 2 : mode & 3) : mode & 3,
                  n = marks_count(marks);
        if (n) {
            draw_marks(ImGui::GetWindowDrawList(), {p.x + h * 0.5f, p.y + h * 0.5f}, h, alpha, marks);
            ImGui::Dummy({h * (n == 2 ? 1.85f : 1.f), h});
            ImGui::SameLine(0, h * 0.4f);
        }
        ImGui::TextUnformatted(after ? dlg_text(g_after == 1 ? 5 : 6) : refusal_text(mode));
        ImGui::End();
        ImGui::PopStyleVar();
    }
}
