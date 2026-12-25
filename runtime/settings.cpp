#include "settings.h"

#include <cstdio>
#include <cstdlib>
#include <algorithm>
#include <cstring>
#include <fstream>
#include <vector>

Settings g_settings;

// OPUC_INI : chemin du fichier partagé entre les épisodes (posé par le lanceur)
static const char* kFile = getenv("OPUC_INI") && *getenv("OPUC_INI") ? getenv("OPUC_INI") : "opuc.ini";

static bool parse_bool(const std::string& v) { return v == "1" || v == "true" || v == "oui"; }

static std::string trim(std::string s) {
    while (!s.empty() && (s.back() == ' ' || s.back() == '\r' || s.back() == '\t')) s.pop_back();
    size_t i = 0;
    while (i < s.size() && (s[i] == ' ' || s[i] == '\t')) i++;
    return s.substr(i);
}

static bool valid_language(const std::string& l) {
    for (const char* c : {"fr", "en", "de", "es", "it"})
        if (l == c) return true;
    return false;
}

void settings_load() {
    Settings& s = g_settings;
    std::ifstream f(kFile);
    std::string line;
    bool icons_set = false;
    while (std::getline(f, line)) {
        size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string k = trim(line.substr(0, eq)), v = trim(line.substr(eq + 1));
        if (k == "fullscreen") s.fullscreen = parse_bool(v);
        else if (k == "mute") s.mute = parse_bool(v);
        else if (k == "volume") s.volume = std::max(0, std::min(100, atoi(v.c_str())));
        else if (k == "language" && valid_language(v)) s.language = v;
        else if (k == "widescreen") s.widescreen = parse_bool(v);
        else if (k == "ultrawide") s.ultrawide = parse_bool(v);
        else if (k == "vibration") s.vibration = parse_bool(v);
        else if (k == "camera_stick") s.cam_stick = parse_bool(v);
        else if (k == "run_trigger") s.qol_run = parse_bool(v);
        else if (k == "button_icons") { s.button_icons = std::max(1, std::min(4, atoi(v.c_str()))); icons_set = true; }  // 0 (ancien « automatique ») -> Xbox
        else if (k == "show_fps") s.show_fps = parse_bool(v);
        else if (k == "mod_kaizo") s.mod_kaizo = parse_bool(v);
        else if (k == "mod_nuzlocke") s.mod_nuzlocke = parse_bool(v);
        else if (k == "postfx") s.postfx = parse_bool(v);
        else if (k == "fxaa") s.fxaa = parse_bool(v);
        else if (k == "sharpen") s.sharpen = std::max(0, std::min(100, atoi(v.c_str())));
        else if (k == "vibrance") s.vibrance = std::max(0, std::min(100, atoi(v.c_str())));
        else if (k == "contrast") s.contrast = std::max(0, std::min(100, atoi(v.c_str())));
        else if (k == "rays") s.rays = std::max(0, std::min(100, atoi(v.c_str())));
        else if (k == "vignette") s.vignette = std::max(0, std::min(100, atoi(v.c_str())));
        else if (k == "anisotropy") {
            int a = atoi(v.c_str());
            if (a == 1 || a == 2 || a == 4 || a == 8 || a == 16) s.anisotropy = a;
        } else if (k.rfind("pad.", 0) == 0 || k.rfind("key.", 0) == 0) {
            for (int i = 0; i < ACT_COUNT; i++) {
                if (k.compare(4, std::string::npos, kActions[i].id) != 0) continue;
                if (k[0] == 'p') {
                    for (int p = 0; p < PAD_COUNT; p++)
                        if (v == kPadNames[p] && kActions[i].pad_label) s.pad_bind[i] = p;
                } else {
                    int vk = atoi(v.c_str());
                    if (!key_reserved(vk)) s.key_bind[i] = vk;
                }
            }
        } else if (k == "render_height") {
            int h = atoi(v.c_str());
            if (h == 0 || h == 720 || h == 1080 || h == 1440 || h == 2160) s.render_height = h;
        }
    }
    // lancé par RecompLauncher avec une manette PlayStation : icônes PlayStation tant que le joueur n'a rien choisi
    if (!icons_set) if (const char* pad = getenv("RECOMPLAUNCHER_PAD")) if (!strcmp(pad, "playstation")) s.button_icons = 2;
    // surcharges pour les tests en ligne de commande
    if (getenv("OPUC_FULLSCREEN")) s.fullscreen = true;
    if (getenv("OPUC_MUTE")) s.mute = true;
    if (const char* l = getenv("OPUC_LANG")) {
        std::string ls = l;
        for (auto& c : ls) c = (char)tolower((unsigned char)c);
        s.language = valid_language(ls) ? ls : "en";
    }
}

void settings_save() {
    const Settings& s = g_settings;
    std::vector<std::pair<std::string, std::string>> kv = {
        {"fullscreen", s.fullscreen ? "1" : "0"},
        {"mute", s.mute ? "1" : "0"},
        {"volume", std::to_string(s.volume)},
        {"language", s.language},
        {"widescreen", s.widescreen ? "1" : "0"},
        {"ultrawide", s.ultrawide ? "1" : "0"},
        {"vibration", s.vibration ? "1" : "0"},
        {"camera_stick", s.cam_stick ? "1" : "0"},
        {"run_trigger", s.qol_run ? "1" : "0"},
        {"button_icons", std::to_string(s.button_icons)},
        {"show_fps", s.show_fps ? "1" : "0"},
        {"mod_kaizo", s.mod_kaizo ? "1" : "0"},
        {"mod_nuzlocke", s.mod_nuzlocke ? "1" : "0"},
        {"render_height", std::to_string(s.render_height)},
        {"anisotropy", std::to_string(s.anisotropy)},
        {"postfx", s.postfx ? "1" : "0"},
        {"fxaa", s.fxaa ? "1" : "0"},
        {"sharpen", std::to_string(s.sharpen)},
        {"vibrance", std::to_string(s.vibrance)},
        {"contrast", std::to_string(s.contrast)},
        {"vignette", std::to_string(s.vignette)},
        {"rays", std::to_string(s.rays)},
    };
    for (int i = 0; i < ACT_COUNT; i++) {
        if (kActions[i].pad_label) kv.push_back({std::string("pad.") + kActions[i].id, kPadNames[s.pad_bind[i]]});
        kv.push_back({std::string("key.") + kActions[i].id, std::to_string(s.key_bind[i])});
    }
    // on conserve les lignes que l'on ne gère pas (ex. console=, propre au launcher)
    std::vector<std::string> out;
    {
        std::ifstream f(kFile);
        std::string line;
        while (std::getline(f, line)) {
            size_t eq = line.find('=');
            std::string k = eq == std::string::npos ? "" : trim(line.substr(0, eq));
            bool ours = false;
            for (auto& p : kv) ours |= p.first == k;
            if (!ours && !trim(line).empty()) out.push_back(trim(line));
        }
    }
    for (auto& p : kv) out.push_back(p.first + "=" + p.second);
    if (FILE* f = fopen(kFile, "w")) {
        for (auto& l : out) fprintf(f, "%s\n", l.c_str());
        fclose(f);
    } else {
        fprintf(stderr, "[réglages] impossible d'écrire %s\n", kFile);
    }
}

// 21:9 : le jeu compose en 16:9 ; la scène 3D est élargie et l'interface reste en 16:9 au centre.
float game_aspect(const Settings& s) {
    if (!s.widescreen) return 4.f / 3.f;
    return s.ultrawide ? 21.f / 9.f : 16.f / 9.f;
}
float hud_x(const Settings& s, float x16) {
    if (!s.widescreen) return 0.5f + (x16 - 0.5f) / 0.75f;  // 4:3 : même mise en page, sans compression horizontale
    if (s.ultrawide) return 0.5f + (x16 - 0.5f) * (16.f / 21.f);
    return x16;
}
