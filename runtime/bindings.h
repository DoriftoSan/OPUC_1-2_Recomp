// Touches réassignables (menu F10, pages Manette et Clavier ; opuc.ini : pad.<id>= / key.<id>=).
// Une « action » est une commande de la Wiimote + Nunchuk virtuels ; chacune a une touche de la
// manette Xbox et une touche du clavier. Les sticks (Nunchuk, inclinaison) ne sont pas réassignables
// à la manette ; au clavier, le stick du Nunchuk l'est (les flèches restent un second jeu de touches).
#pragma once
#include <windows.h>
#include <xinput.h>

enum Action {
    ACT_A,        // A de la Wiimote
    ACT_B,        // en jeu : B ; dans les menus : A (manette)
    ACT_SHAKE,    // en jeu : secouer la Wiimote ; dans les menus : B (manette)
    ACT_NUNCHUK,  // secouer le Nunchuk
    ACT_DODGE,    // esquive = A + B, en jeu seulement
    ACT_Z, ACT_C, ACT_1, ACT_2,
    ACT_CAST,     // lancer de ligne (pêche) avec jauge
    ACT_PLUS, ACT_MINUS,
    ACT_UP, ACT_DOWN, ACT_LEFT, ACT_RIGHT,                  // croix de la Wiimote
    ACT_MOVE_UP, ACT_MOVE_DOWN, ACT_MOVE_LEFT, ACT_MOVE_RIGHT,  // stick du Nunchuk (clavier)
    ACT_COUNT
};

// entrées de la manette Xbox
enum PadInput {
    PAD_NONE, PAD_A, PAD_B, PAD_X, PAD_Y, PAD_LB, PAD_RB, PAD_LT, PAD_RT, PAD_L3, PAD_R3,
    PAD_START, PAD_BACK, PAD_UP, PAD_DOWN, PAD_LEFT, PAD_RIGHT, PAD_COUNT
};

struct ActionInfo {
    const char* id;         // clé dans opuc.ini
    const char* pad_label;  // libellé (français, traduit par le menu) ; nullptr = pas à la manette
    const char* kbd_label;
    int pad_default;
    int key_default;        // code de touche virtuelle Windows
};

inline const ActionInfo kActions[ACT_COUNT] = {
    {"a", "A de la Wiimote", "A de la Wiimote", PAD_X, VK_SPACE},
    {"b", "B de la Wiimote (A dans les menus)", "B de la Wiimote", PAD_A, VK_SHIFT},
    {"shake", "Secouer la Wiimote (B dans les menus)", "Secouer la Wiimote", PAD_B, 'E'},
    {"nunchuk", "Secouer le Nunchuk", "Secouer le Nunchuk", PAD_Y, 'R'},
    {"dodge", "Esquive (A + B, en jeu)", "Esquive (A + B, en jeu)", PAD_LT, 'A'},
    {"z", "Z du Nunchuk", "Z du Nunchuk", PAD_L3, VK_CONTROL},
    {"c", "C du Nunchuk", "C du Nunchuk", PAD_LB, 'C'},
    {"1", "Bouton 1", "Bouton 1", PAD_RB, '1'},
    {"2", "Bouton 2", "Bouton 2", PAD_NONE, '2'},
    {"cast", "Lancer de ligne (pêche)", "Lancer de ligne (pêche)", PAD_RT, 'F'},
    {"plus", "Bouton +", "Bouton +", PAD_START, VK_RETURN},
    {"minus", "Bouton -", "Bouton -", PAD_BACK, VK_BACK},
    {"up", "Croix : haut", "Croix : haut", PAD_UP, 'I'},
    {"down", "Croix : bas", "Croix : bas", PAD_DOWN, 'K'},
    {"left", "Croix : gauche", "Croix : gauche", PAD_LEFT, 'J'},
    {"right", "Croix : droite", "Croix : droite", PAD_RIGHT, 'L'},
    {"move_up", nullptr, "Stick du Nunchuk : haut", PAD_NONE, 'Z'},
    {"move_down", nullptr, "Stick du Nunchuk : bas", PAD_NONE, 'S'},
    {"move_left", nullptr, "Stick du Nunchuk : gauche", PAD_NONE, 'Q'},
    {"move_right", nullptr, "Stick du Nunchuk : droite", PAD_NONE, 'D'},
};

// nom dans opuc.ini ; « Croix haut »… sont traduits par le menu
inline const char* const kPadNames[PAD_COUNT] = {
    "none", "A", "B", "X", "Y", "LB", "RB", "LT", "RT", "L3", "R3", "START", "BACK", "UP", "DOWN", "LEFT", "RIGHT"};

inline bool pad_input_down(const XINPUT_GAMEPAD& g, int p) {
    switch (p) {
    case PAD_A: return g.wButtons & XINPUT_GAMEPAD_A;
    case PAD_B: return g.wButtons & XINPUT_GAMEPAD_B;
    case PAD_X: return g.wButtons & XINPUT_GAMEPAD_X;
    case PAD_Y: return g.wButtons & XINPUT_GAMEPAD_Y;
    case PAD_LB: return g.wButtons & XINPUT_GAMEPAD_LEFT_SHOULDER;
    case PAD_RB: return g.wButtons & XINPUT_GAMEPAD_RIGHT_SHOULDER;
    case PAD_LT: return g.bLeftTrigger > 64;
    case PAD_RT: return g.bRightTrigger > 64;
    case PAD_L3: return g.wButtons & XINPUT_GAMEPAD_LEFT_THUMB;
    case PAD_R3: return g.wButtons & XINPUT_GAMEPAD_RIGHT_THUMB;
    case PAD_START: return g.wButtons & XINPUT_GAMEPAD_START;
    case PAD_BACK: return g.wButtons & XINPUT_GAMEPAD_BACK;
    case PAD_UP: return g.wButtons & XINPUT_GAMEPAD_DPAD_UP;
    case PAD_DOWN: return g.wButtons & XINPUT_GAMEPAD_DPAD_DOWN;
    case PAD_LEFT: return g.wButtons & XINPUT_GAMEPAD_DPAD_LEFT;
    case PAD_RIGHT: return g.wButtons & XINPUT_GAMEPAD_DPAD_RIGHT;
    default: return false;
    }
}

// touches que l'on ne peut pas assigner (menu, plein écran, diagnostic, Windows)
inline bool key_reserved(int vk) {
    return vk < 0x08 || vk == VK_ESCAPE || vk == VK_F10 || vk == VK_F11 || vk == VK_F8 || vk == VK_TAB ||
           vk == VK_LWIN || vk == VK_RWIN || vk == VK_APPS || vk == VK_SNAPSHOT || vk == VK_MENU || vk == VK_LMENU ||
           vk == VK_RMENU || vk == VK_LSHIFT || vk == VK_RSHIFT || vk == VK_LCONTROL || vk == VK_RCONTROL || vk > 0xFE ||
           (vk >= 0xA6 && vk <= 0xB7);  // touches multimédia et navigateur
}
