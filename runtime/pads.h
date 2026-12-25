// Manettes : Xbox (XInput) et, par SDL, PlayStation (PS3/PS4/PS5) et Switch Pro (ou paire de Joy-Con).
// Toutes sont vues comme une manette Xbox (XINPUT_GAMEPAD) : ports 0..3 = XInput, 4..7 = SDL.
// Boutons de face par leur nom imprimé : Croix/Rond/Carré/Triangle = A/B/X/Y (même position que la
// Xbox) ; sur Switch, A/B/X/Y gardent leur nom (A à droite), comme la disposition Nintendo de Steam.
#pragma once
#include <windows.h>
#include <xinput.h>

enum PadKind { PADKIND_XBOX, PADKIND_PS3, PADKIND_PS4, PADKIND_PS5, PADKIND_SWITCH };

int pads_connected(int out[8]);                // ports branchés, XInput d'abord ; revu au plus toutes les secondes
bool pad_read(int port, XINPUT_GAMEPAD& g);    // false si débranchée
void pad_rumble(int port, WORD low, WORD high);
int pad_kind(int port);
int pads_main_kind();                          // type de la manette du joueur 1 (noms des boutons dans F10)
bool pads_ui_nintendo();                       // la manette du menu (ImGui) est une Switch : A/B inversés
