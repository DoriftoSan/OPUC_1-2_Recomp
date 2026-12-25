// Environnement de test (OPUC_NAND_ROOT) : donner des objets depuis le menu F10 (page Mods), pour
// débloquer les épreuves sans les chercher. UC1 et UC2 (même format de table et de sac).
//
// Objets : files/item/item_src.<langue>.atb (table ALTB : 250 objets dans UC1, 240 dans UC2, de 0x224 octets à partir de
// 0x72C ; nom UTF-16 BE en +0, maximum transportable en +0x11E). Les noms restés en japonais sont
// des objets inutilisés (non listés).
// Sac du joueur en mémoire : *(0x8068A280, UC2 0x80697760 ; GAME_INFO_PTR - 0x18 dans les deux) = gestionnaire (+0x10 : 4 conteneurs, +0x14 : pointeurs) ;
// conteneur 0 = sac : u32 capacité, u32 capacité, u32 adresse des cases ; une case de 16 octets par
// emplacement : u32 objet, u8 quantité. (*(*(*(0x8068A700)+0x164)+0x68)+0x20 n'est que la copie lue au
// chargement de la sauvegarde : y écrire en cours de partie ne change rien.)
#include <windows.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include <imgui.h>

#include "hle.h"
#include "memory.h"
#include "settings.h"

extern std::string g_disc_root;  // vdisc.cpp : dossier du jeu extrait (sys/, files/)
int menu_ui_lang();

namespace {

struct Item {
    int id;
    int max;
    std::string name;
};

bool gp(uint32_t a) { return (a >= 0x80000000 && a < 0x81800000) || (a >= 0x90000000 && a < 0x94000000); }
uint32_t rd(uint32_t a) { return gp(a) ? mem_r32(a) : 0; }

const std::vector<Item>& items() {
    static std::vector<Item> v;
    static int lang = -1;
    if (lang == menu_ui_lang()) return v;
    lang = menu_ui_lang();
    v.clear();
    static const char* codes[] = {"fr", "en", "de", "es", "it"};
    const std::string path = g_disc_root + "/files/item/item_src." + codes[lang] + ".atb";
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return v;
    std::vector<uint8_t> d;
    uint8_t buf[65536];
    for (size_t n; (n = fread(buf, 1, sizeof buf, f)) > 0;) d.insert(d.end(), buf, buf + n);
    fclose(f);
    if (d.size() < 16 || memcmp(d.data(), "ALTB", 4)) return v;
    const int count = d[6] << 8 | d[7];
    const size_t base = (size_t)(d[10] << 8 | d[11]), stride = (size_t)(d[12] << 8 | d[13]);
    for (int k = 1; k < count; k++) {
        const size_t e = base + k * stride;
        if (e + stride > d.size()) break;
        std::wstring w;
        for (size_t i = 0; i + 1 < 0x40; i += 2) {
            const wchar_t c = (wchar_t)(d[e + i] << 8 | d[e + i + 1]);
            if (!c) break;
            w += c;
        }
        // nom resté en japonais : objet inutilisé
        if (w.empty() || std::any_of(w.begin(), w.end(), [](wchar_t c) { return c >= 0x3000; })) continue;
        char u8[256];
        WideCharToMultiByte(CP_UTF8, 0, w.c_str(), -1, u8, sizeof u8, nullptr, nullptr);
        v.push_back({k, std::max<int>(1, d[e + 0x11E]), u8});
    }
    return v;
}

// sac du joueur (0 hors jeu) : renvoie l'adresse de la première case
uint32_t bag(uint32_t* cap) {
    // gestionnaire des 4 conteneurs (UC1 : sac 35, ? 35, palettes 9, ? 20 ; UC2 : 35, 45, 9, 20)
    const uint32_t m = rd(g_game_id[1] == 'I' ? 0x80697760 : 0x8068A280);
    if (!gp(m) || rd(m + 0x10) != 4) return 0;
    const uint32_t c = rd(m + 0x14);  // conteneur 0 = sac : capacité, capacité, cases
    const uint32_t n = rd(c), data = rd(c + 8);
    if (n == 0 || n > 200 || rd(c + 4) != n || !gp(data)) return 0;
    *cap = n;
    return data;
}

int bag_count(uint32_t b, uint32_t cap, int id) {
    int n = 0;
    for (uint32_t k = 0; k < cap; k++)
        if ((int)rd(b + k * 16) == id) n += g_base[b + k * 16 + 4];
    return n;
}

// ajoute q exemplaires : complète les cases de cet objet puis les cases vides ; renvoie le nombre ajouté
int bag_add(uint32_t b, uint32_t cap, const Item& it, int q) {
    int added = 0;
    for (int pass = 0; pass < 2 && added < q; pass++)
        for (uint32_t k = 0; k < cap && added < q; k++) {
            const uint32_t s = b + k * 16;
            const uint32_t id = rd(s);
            if (pass == 0 ? (int)id != it.id : id != 0) continue;
            if (pass == 1) {
                for (int i = 0; i < 16; i++) g_base[s + i] = 0;
                mem_w32(s, (uint32_t)it.id);
            }
            const int have = g_base[s + 4], room = it.max - have;
            if (room <= 0) continue;
            const int put = std::min(room, q - added);
            g_base[s + 4] = (uint8_t)(have + put);
            added += put;
        }
    return added;
}

const char* tr(int i) {
    static const char* t[][5] = {
        {"Donner des objets (test)", "Give items (test)", "Gegenstände geben (Test)", "Dar objetos (prueba)", "Dare oggetti (test)"},
        {"Rechercher", "Search", "Suchen", "Buscar", "Cerca"},
        {"Quantité", "Quantity", "Anzahl", "Cantidad", "Quantità"},
        {"Donner", "Give", "Geben", "Dar", "Dai"},
        {"Disponible en jeu seulement (pas à l'écran titre).", "Only available in game (not on the title screen).",
         "Nur im Spiel verfügbar (nicht im Titelbildschirm).", "Solo disponible en el juego (no en la pantalla de título).",
         "Disponibile solo in gioco (non nella schermata del titolo)."},
        {"Sac plein ou maximum atteint.", "Bag full or maximum reached.", "Tasche voll oder Maximum erreicht.",
         "Bolsa llena o máximo alcanzado.", "Borsa piena o massimo raggiunto."},
        {"Ajouté au sac : %d x %s", "Added to the bag: %d x %s", "Zur Tasche hinzugefügt: %d x %s", "Añadido a la bolsa: %d x %s",
         "Aggiunto alla borsa: %d x %s"},
        {"dans le sac", "in the bag", "in der Tasche", "en la bolsa", "nella borsa"},
        {"Objets ajoutés au sac (dans la limite de chaque objet). Sauvegardez en jeu pour les garder.",
         "Items are added to the bag (within each item's limit). Save in game to keep them.",
         "Gegenstände kommen in die Tasche (bis zum Limit). Im Spiel speichern, um sie zu behalten.",
         "Los objetos van a la bolsa (hasta el límite de cada uno). Guarda en el juego para conservarlos.",
         "Gli oggetti vanno nella borsa (fino al limite di ciascuno). Salva in gioco per tenerli."},
        {"Épisode 1 seulement.", "Episode 1 only.", "Nur Episode 1.", "Solo episodio 1.", "Solo episodio 1."},
    };
    return t[i][menu_ui_lang()];
}

}  // namespace

// essai automatique : OPUC_GIVE_ITEM=id:quantité,id:quantité… donné une fois, dès que le sac existe
void test_items_auto() {
    static const char* spec = getenv("OPUC_NAND_ROOT") ? getenv("OPUC_GIVE_ITEM") : nullptr;
    static bool done = false;
    if (!spec || done) return;
    uint32_t cap = 0;
    const uint32_t b = bag(&cap);
    if (!b) return;
    // OPUC_GIVE_DELAY : attendre N ms après l'apparition du sac (essai en cours de partie)
    static uint64_t seen = GetTickCount64();
    if (const char* w = getenv("OPUC_GIVE_DELAY"); w && GetTickCount64() - seen < (uint64_t)atoi(w)) return;
    done = true;
    fprintf(stderr, "[test] sac %08X (%u cases), %zu objets lus dans %s%c", b, cap, items().size(), g_disc_root.c_str(), 10);
    for (const char* p = spec; *p;) {
        int id = 0, q = 0, n = 0;
        if (sscanf(p, "%d:%d%n", &id, &q, &n) != 2) break;
        for (const Item& it : items())
            if (it.id == id) fprintf(stderr, "[test] objet %d (%s) : +%d (auto)%c", id, it.name.c_str(), bag_add(b, cap, it, q), 10);
        p += n;
        if (*p == ',') p++;
    }
}

// appelé par le menu F10 (page Mods, environnement de test)
void test_items_ui() {
    if (!ImGui::CollapsingHeader(tr(0))) return;
    ImGui::PushTextWrapPos(0.f);
    ImGui::TextDisabled("%s", tr(8));
    ImGui::PopTextWrapPos();
    uint32_t cap = 0;
    const uint32_t b = bag(&cap);
    if (!b) {
        ImGui::TextColored({1.f, 0.78f, 0.25f, 1.f}, "%s", tr(4));
        return;
    }
    static char filter[64] = "";
    static int qty = 1;
    static std::string msg;
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 14);
    ImGui::InputTextWithHint("##filtre", tr(1), filter, sizeof filter);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 7);
    ImGui::InputInt(tr(2), &qty);
    qty = std::clamp(qty, 1, 99);
    if (!msg.empty()) ImGui::TextColored({0.5f, 0.9f, 0.5f, 1.f}, "%s", msg.c_str());
    // recherche sans tenir compte de la casse (ASCII)
    auto lower = [](std::string s) {
        for (char& c : s) c = (char)tolower((unsigned char)c);
        return s;
    };
    const std::string f = lower(filter);
    ImGui::BeginChild("##objets", {0, ImGui::GetFontSize() * 18}, ImGuiChildFlags_Borders);
    for (const Item& it : items()) {
        if (!f.empty() && lower(it.name).find(f) == std::string::npos) continue;
        ImGui::PushID(it.id);
        if (ImGui::SmallButton(tr(3))) {
            const int n = bag_add(b, cap, it, qty);
            char w[256];
            if (n > 0)
                snprintf(w, sizeof w, tr(6), n, it.name.c_str());
            else
                snprintf(w, sizeof w, "%s", tr(5));
            msg = w;
            fprintf(stderr, "[test] objet %d (%s) : +%d%c", it.id, it.name.c_str(), n, 10);
        }
        ImGui::SameLine();
        const int have = bag_count(b, cap, it.id);
        if (have)
            ImGui::Text("%s  (%d %s, max %d)", it.name.c_str(), have, tr(7), it.max);
        else
            ImGui::TextDisabled("%s  (max %d)", it.name.c_str(), it.max);
        ImGui::PopID();
    }
    ImGui::EndChild();
}
