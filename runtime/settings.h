// Réglages du portage, partagés avec le launcher : fichier opuc.ini (clé=valeur)
// dans le dossier courant. Les variables d'environnement OPUC_* restent
// prioritaires (tests).
#pragma once
#include <string>

#include "bindings.h"

struct Settings;
// format de l'image du jeu (largeur / hauteur) et position horizontale d'un point de l'interface
// relevée en 16:9 (0..1) dans cette image
float game_aspect(const Settings& s);
float hud_x(const Settings& s, float x16);

struct Settings {
    bool fullscreen = false;
    bool mute = false;
    int volume = 100;            // 0..100
    std::string language = "fr"; // fr en de es it (au redémarrage)
    bool widescreen = true;      // 16:9 (au redémarrage)
    bool ultrawide = false;      // 21:9 : image du jeu (16:9) élargie, interface centrée (au redémarrage, avec widescreen)
    bool vibration = true;
    bool cam_stick = false;
    bool qol_run = false;    // RT maintenu = course (deux appuis sur C simulés), hors pêche, input.cpp  // stick droit = caméra (inclinaison de la Wiimote seulement pendant la pêche), camera.cpp
    int button_icons = 1;   // icônes des boutons, choisies par le joueur : 1 Xbox, 2 PlayStation, 3 Switch, 4 Wii
    bool show_fps = false;
    int anisotropy = 1;     // filtrage anisotrope : 1 (désactivé), 2, 4, 8, 16
    int render_height = 0;
    // shader d'amélioration de l'image (post-traitement)
    bool postfx = false;
    bool fxaa = true;
    int sharpen = 40;   // 0..100
    int vibrance = 25;  // 0..100
    int contrast = 15;  // 0..100
    int vignette = 25;  // 0..100
    int rays = 50;      // rayons de soleil (profondeur + position du soleil) 0..100  // résolution interne : 0 = celle de la fenêtre, sinon 720/1080/1440/2160
    // mods (page Mods du menu F10)
    bool mod_kaizo = false;  // Difficile -> Kaizo ; choix de la difficulté dès la nouvelle partie
    bool mod_nuzlocke = false;  // mod Nuzlocke (avec ou sans Kaizo) : un personnage K.O. est perdu pour toute la partie
    // environnement de test seulement (OPUC_NAND_ROOT défini), jamais enregistré dans opuc.ini :
    // PV de l'équipage remis au maximum à chaque image
    bool test_invincible = false;
    // environnement de test : parties du doublement Kaizo coupées (bits, voir mods.cpp kSans)
    unsigned test_kaizo_sans = 0;
    // touches (bindings.h) : entrée de la manette (PadInput) et touche du clavier (code VK) par action
    int pad_bind[ACT_COUNT];
    int key_bind[ACT_COUNT];
    void reset_pad() { for (int i = 0; i < ACT_COUNT; i++) pad_bind[i] = kActions[i].pad_default; }
    void reset_keys() { for (int i = 0; i < ACT_COUNT; i++) key_bind[i] = kActions[i].key_default; }
    Settings() { reset_pad(); reset_keys(); }
};

extern Settings g_settings;

void settings_load();   // lit opuc.ini puis applique les surcharges OPUC_*
void settings_save();   // réécrit opuc.ini en gardant les clés inconnues (launcher)

// Menu F10 (menu.cpp)
void menu_init();
void menu_on_key(int sdl_keycode, bool down);
void menu_frame();               // appelé à chaque image tant qu'ImGui est actif
bool menu_is_open();
bool menu_blocks_game_input();   // vrai pendant le menu et juste après sa fermeture

// Pause du temps invité (timebase figé pendant le menu) - main.cpp
void timebase_set_paused(bool paused);
void gfx_apply_video_settings();
