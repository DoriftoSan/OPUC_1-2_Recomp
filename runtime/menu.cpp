// Menu des réglages en jeu (F10, ou clic des deux sticks à la manette).
// Dessiné avec Dear ImGui (fourni par Aurora) par-dessus l'image du jeu ; le
// jeu est mis en pause tant que le menu est ouvert (voir VIFlush, gfx.cpp).
#include <windows.h>
#include <xinput.h>

#include <SDL3/SDL.h>
#include <aurora/aurora.h>
#include <imgui.h>

#include <algorithm>
#include <cstdio>
#include <string>

#include "settings.h"

static bool g_open = false;
static bool g_block_after_close = false;  // touches encore enfoncées à la fermeture
static bool g_want_quit_popup = false;
static bool g_just_opened = false;
static Settings g_boot;                   // réglages au démarrage (langue, format)
static bool aspect_changed() { return game_aspect(g_settings) != game_aspect(g_boot); }
static ImFont* g_font = nullptr;

// pages du menu (LB / RB)
enum { TAB_DISPLAY, TAB_IMAGE, TAB_SOUND, TAB_GAME, TAB_PAD, TAB_KEYS, TAB_QOL, TAB_MODS, TAB_COUNT };
static int g_tab = 0, g_tab_req = -1;

// capture d'une nouvelle touche : appareil (0 manette, 1 clavier), action, état
static int g_cap_dev = -1, g_cap_act = 0;
static bool g_cap_armed = false;  // tout a été relâché depuis le début de la capture
static bool g_cap_done = false;   // touche prise (ou annulé) : attendre le relâchement
static uint64_t g_cap_t0 = 0;
static bool capturing() { return g_cap_dev >= 0; }

// ---- manette du joueur 1 (navigation) : pads.cpp (Xbox, PlayStation, Switch Pro) ------------
#include "pads.h"
static WORD g_prev_buttons = 0;

static int main_pad() {
    int all[8];
    return pads_connected(all) > 0 ? all[0] : -1;
}

static bool pad_state(XINPUT_GAMEPAD& g) {
    const int p = main_pad();
    return p >= 0 && pad_read(p, g);
}

static void set_open(bool open) {
    if (open == g_open) return;
    g_open = open;
    if (open) {
        g_just_opened = true;
        int all[8];  // couper une vibration en cours
        for (int i = 0, n = pads_connected(all); i < n; i++) pad_rumble(all[i], 0, 0);
    } else {
        settings_save();
        g_block_after_close = true;
        g_want_quit_popup = false;
        g_cap_dev = -1;
    }
}

bool kaizo_dialog_open();  // fenêtre de choix d'une partie Kaizo (kaizo_saves.cpp) : jeu en pause aussi
bool menu_is_open() { return g_open || kaizo_dialog_open(); }
void menu_block_input_until_release() { g_block_after_close = true; }

static bool any_input_held() {
    for (int vk = 0x08; vk <= 0xFE; vk++)
        if (GetAsyncKeyState(vk) & 0x8000) return true;
    XINPUT_GAMEPAD g;
    if (pad_state(g) && (g.wButtons || g.bLeftTrigger > 64 || g.bRightTrigger > 64)) return true;
    return false;
}

bool menu_blocks_game_input() {
    if (g_open || kaizo_dialog_open()) return true;
    if (g_block_after_close && !any_input_held()) g_block_after_close = false;
    return g_block_after_close;
}

static void apply_fullscreen() {
    if (SDL_Window* w = aurora_get_window()) SDL_SetWindowFullscreen(w, g_settings.fullscreen);
}

extern uint8_t* g_base;  // mémoire invitée (memory.h)
void menu_on_key(int key, bool down) {
    if (!down) return;
    if (key == SDLK_F10) set_open(!g_open);
    else if (key == SDLK_F11) {
        g_settings.fullscreen = !g_settings.fullscreen;
        apply_fullscreen();
        settings_save();
    } else if (key == SDLK_ESCAPE && g_open && !g_want_quit_popup && !capturing()) set_open(false);
    else if (key == SDLK_F7 && getenv("OPUC_NAND_ROOT")) {
        // environnement de test : copie de la mémoire du jeu (MEM1 + MEM2) dans memoire_N.bin, pour
        // retrouver un état du jeu (ex. épreuves) en comparant deux copies
        static int n = 0;
        char name[64];
        snprintf(name, sizeof name, "memoire_%d.bin", ++n);
        if (FILE* f = fopen(name, "wb")) {
            fwrite(g_base + 0x80000000u, 1, 0x01800000u, f);
            fwrite(g_base + 0x90000000u, 1, 0x04000000u, f);
            fclose(f);
            MessageBeep(MB_OK);
            fprintf(stderr, "[test] mémoire copiée : %s%c", name, 10);
        }
    }
}

// ---- initialisation ImGui (appelée par Aurora à la création du contexte) -----------
void menu_init() {
    g_boot = g_settings;
    ImGuiIO& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard | ImGuiConfigFlags_NavEnableGamepad;
    io.IniFilename = nullptr;  // pas de imgui.ini
    char path[MAX_PATH];
    GetWindowsDirectoryA(path, MAX_PATH);
    strcat_s(path, "\\Fonts\\segoeui.ttf");
    if (GetFileAttributesA(path) != INVALID_FILE_ATTRIBUTES)
        g_font = io.Fonts->AddFontFromFileTTF(path, 30.f);  // Latin-1 : accents fr/de/es/it
    if (!g_font) g_font = io.Fonts->AddFontDefault();

    ImGuiStyle& s = ImGui::GetStyle();
    ImGui::StyleColorsDark();
    s.WindowRounding = 10.f;
    s.FrameRounding = 6.f;
    s.GrabRounding = 6.f;
    s.PopupRounding = 8.f;
    s.WindowPadding = {22, 18};
    s.FramePadding = {10, 6};
    s.ItemSpacing = {10, 10};
    s.WindowBorderSize = 0.f;
    ImVec4* c = s.Colors;
    c[ImGuiCol_WindowBg] = {0.06f, 0.08f, 0.13f, 0.94f};
    c[ImGuiCol_PopupBg] = {0.08f, 0.10f, 0.16f, 0.98f};
    c[ImGuiCol_FrameBg] = {0.15f, 0.19f, 0.28f, 1.f};
    c[ImGuiCol_FrameBgHovered] = {0.22f, 0.28f, 0.40f, 1.f};
    c[ImGuiCol_FrameBgActive] = {0.26f, 0.33f, 0.48f, 1.f};
    c[ImGuiCol_Button] = {0.16f, 0.32f, 0.58f, 1.f};
    c[ImGuiCol_ButtonHovered] = {0.22f, 0.42f, 0.74f, 1.f};
    c[ImGuiCol_ButtonActive] = {0.12f, 0.26f, 0.50f, 1.f};
    c[ImGuiCol_CheckMark] = {1.f, 0.78f, 0.25f, 1.f};
    c[ImGuiCol_SliderGrab] = {1.f, 0.78f, 0.25f, 1.f};
    c[ImGuiCol_SliderGrabActive] = {1.f, 0.86f, 0.45f, 1.f};
    c[ImGuiCol_Header] = {0.16f, 0.32f, 0.58f, 0.8f};
    c[ImGuiCol_HeaderHovered] = {0.22f, 0.42f, 0.74f, 1.f};
    c[ImGuiCol_NavHighlight] = {1.f, 0.78f, 0.25f, 1.f};
    c[ImGuiCol_Separator] = {0.30f, 0.36f, 0.50f, 1.f};
    c[ImGuiCol_ModalWindowDimBg] = {0.f, 0.f, 0.f, 0.5f};
}

// ---- manette : ouverture par clic des deux sticks, B pour fermer --------------------
static void feed_gamepad() {
    XINPUT_GAMEPAD g{};
    bool ok = pad_state(g);
    WORD b = ok ? g.wButtons : 0;
    if (capturing()) {  // la touche pressée est pour la capture
        g_prev_buttons = b;
        return;
    }
    // LB / RB : page précédente / suivante
    const auto edge = [&](WORD m) { return (b & m) && !(g_prev_buttons & m); };
    if (g_open && !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId)) {
        if (edge(XINPUT_GAMEPAD_LEFT_SHOULDER)) g_tab_req = (g_tab + TAB_COUNT - 1) % TAB_COUNT;
        if (edge(XINPUT_GAMEPAD_RIGHT_SHOULDER)) g_tab_req = (g_tab + 1) % TAB_COUNT;
    }
    const WORD sticks = XINPUT_GAMEPAD_LEFT_THUMB | XINPUT_GAMEPAD_RIGHT_THUMB;
    if ((b & sticks) == sticks && (g_prev_buttons & sticks) != sticks) set_open(!g_open);
    // B ferme le menu (sauf dans la fenêtre de confirmation, où il annule)
    if (g_open && !g_want_quit_popup && (b & XINPUT_GAMEPAD_B) && !(g_prev_buttons & XINPUT_GAMEPAD_B) &&
        !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId))
        set_open(false);
    g_prev_buttons = b;
    // la navigation dans le menu (croix/stick, A, B) passe par le backend SDL d'ImGui
}

static const char* kLangCodes[] = {"fr", "en", "de", "es", "it"};
static const char* kLangNames[] = {"Français", "English", "Deutsch", "Español", "Italiano"};

// ---- traductions de l'interface (langue choisie pour le jeu, appliquée tout de suite) ----
struct Translation { const char* t[5]; };  // fr en de es it
static const Translation kTr[] = {
    {{"%.0f i/s", "%.0f FPS", "%.0f FPS", "%.0f FPS", "%.0f FPS"}},
    {{"Appliqué au prochain démarrage du jeu", "Applied the next time the game starts", "Wird beim nächsten Spielstart übernommen", "Se aplicará la próxima vez que se inicie el juego", "Verrà applicato al prossimo avvio del gioco"}},
    {{"RÉGLAGES", "SETTINGS", "EINSTELLUNGEN", "AJUSTES", "IMPOSTAZIONI"}},
    {{"(jeu en pause)", "(game paused)", "(Spiel pausiert)", "(juego en pausa)", "(gioco in pausa)"}},
    {{"Affichage", "Display", "Anzeige", "Pantalla", "Schermo"}},
    {{"Plein écran  (F11)", "Fullscreen  (F11)", "Vollbild  (F11)", "Pantalla completa  (F11)", "Schermo intero  (F11)"}},
    {{"16:9 (écran large)", "16:9 (widescreen)", "16:9 (Breitbild)", "16:9 (panorámico)", "16:9 (panoramico)"}},
    {{"21:9 (ultra-large)", "21:9 (ultrawide)", "21:9 (Ultrawide)", "21:9 (ultrapanorámico)", "21:9 (ultrawide)"}},
    {{"Format d'image", "Aspect ratio", "Seitenverhältnis", "Relación de aspecto", "Formato immagine"}},
    {{"Fenêtre (natif)", "Window (native)", "Fenster (nativ)", "Ventana (nativa)", "Finestra (nativa)"}},
    {{"Résolution de rendu", "Render resolution", "Renderauflösung", "Resolución de renderizado", "Risoluzione di rendering"}},
    {{"Désactivé", "Off", "Aus", "Desactivado", "Disattivato"}},
    {{"Filtrage anisotrope", "Anisotropic filtering", "Anisotrope Filterung", "Filtrado anisotrópico", "Filtro anisotropico"}},
    {{"Afficher les images par seconde", "Show frames per second", "Bilder pro Sekunde anzeigen", "Mostrar fotogramas por segundo", "Mostra fotogrammi al secondo"}},
    {{"Amélioration de l'image", "Image enhancement", "Bildverbesserung", "Mejora de imagen", "Miglioramento immagine"}},
    {{"Activer le shader d'amélioration", "Enable enhancement shader", "Verbesserungs-Shader aktivieren", "Activar el shader de mejora", "Attiva lo shader di miglioramento"}},
    {{"Anticrénelage (FXAA)", "Anti-aliasing (FXAA)", "Kantenglättung (FXAA)", "Antialiasing (FXAA)", "Antialiasing (FXAA)"}},
    {{"Netteté", "Sharpness", "Schärfe", "Nitidez", "Nitidezza"}},
    {{"Couleurs vives", "Vibrance", "Farbintensität", "Intensidad del color", "Vivacità colori"}},
    {{"Contraste", "Contrast", "Kontrast", "Contraste", "Contrasto"}},
    {{"Rayons de soleil", "Sun rays", "Sonnenstrahlen", "Rayos de sol", "Raggi di sole"}},
    {{"Vignettage", "Vignette", "Vignettierung", "Viñeteado", "Vignettatura"}},
    {{"Son", "Sound", "Ton", "Sonido", "Audio"}},
    {{"Volume", "Volume", "Lautstärke", "Volumen", "Volume"}},
    {{"Couper le son", "Mute", "Stummschalten", "Silenciar", "Disattiva audio"}},
    {{"Jeu", "Game", "Spiel", "Juego", "Gioco"}},
    {{"Langue du jeu", "Game language", "Spielsprache", "Idioma del juego", "Lingua del gioco"}},
    {{"Manette", "Controller", "Controller", "Mando", "Controller"}},
    {{"Vibrations", "Rumble", "Vibration", "Vibración", "Vibrazione"}},
    {{"Caméra au stick droit", "Right stick camera", "Kamera mit rechtem Stick", "Cámara con el stick derecho", "Telecamera con levetta destra"}},
    {{"Le stick droit tourne la caméra (bloquée quand un ennemi est verrouillé avec Z). Il garde l'inclinaison de la Wiimote pendant la pêche.", "The right stick turns the camera (locked while an enemy is targeted with Z). It keeps the Wiimote tilt while fishing.", "Der rechte Stick dreht die Kamera (gesperrt, solange ein Gegner mit Z anvisiert ist). Beim Angeln bleibt er die Wiimote-Neigung.", "El stick derecho gira la cámara (bloqueada mientras un enemigo está fijado con Z). Mantiene la inclinación del Wiimote al pescar.", "La levetta destra ruota la telecamera (bloccata quando un nemico è agganciato con Z). Durante la pesca resta l'inclinazione del Wiimote."}},
    {{"Icônes des boutons", "Button icons", "Tastensymbole", "Iconos de botones", "Icone dei pulsanti"}},
    {{"Wii (d'origine)", "Wii (original)", "Wii (Original)", "Wii (original)", "Wii (originali)"}},
    {{"* Appliqué au prochain démarrage du jeu.", "* Applied the next time the game starts.", "* Wird beim nächsten Spielstart übernommen.", "* Se aplicará la próxima vez que se inicie el juego.", "* Verrà applicato al prossimo avvio del gioco."}},
    {{"Reprendre  (F10)", "Resume  (F10)", "Fortsetzen  (F10)", "Continuar  (F10)", "Riprendi  (F10)"}},
    {{"Quitter le jeu", "Quit game", "Spiel beenden", "Salir del juego", "Esci dal gioco"}},
    {{"Manette : clic des deux sticks pour ouvrir ou fermer, %s pour valider, %s pour fermer.", "Controller: click both sticks to open or close, %s to confirm, %s to close.", "Controller: beide Sticks drücken zum Öffnen oder Schließen, %s zum Bestätigen, %s zum Schließen.", "Mando: pulsa ambos sticks para abrir o cerrar, %s para confirmar, %s para cerrar.", "Controller: premi entrambe le levette per aprire o chiudere, %s per confermare, %s per chiudere."}},
    {{"Croix", "Cross", "Kreuz", "Equis", "Croce"}},
    {{"Rond", "Circle", "Kreis", "Círculo", "Cerchio"}},
    {{"Carré", "Square", "Quadrat", "Cuadrado", "Quadrato"}},
    {{"Triangle", "Triangle", "Dreieck", "Triángulo", "Triangolo"}},
    {{"Quitter le jeu ?", "Quit the game?", "Spiel beenden?", "¿Salir del juego?", "Uscire dal gioco?"}},
    {{"La progression non sauvegardée dans le jeu sera perdue.", "Any progress not saved in the game will be lost.", "Nicht gespeicherter Spielfortschritt geht verloren.", "Se perderá el progreso no guardado en el juego.", "I progressi non salvati nel gioco andranno persi."}},
    {{"Quitter", "Quit", "Beenden", "Salir", "Esci"}},
    {{"Annuler", "Cancel", "Abbrechen", "Cancelar", "Annulla"}},
    {{"Image", "Image", "Bild", "Imagen", "Immagine"}},
    {{"Mods", "Mods", "Mods", "Mods", "Mod"}},
    {{"Qualité de vie", "Quality of life", "Komfort", "Calidad de vida", "Qualità della vita"}},
    {{"Ces options rendent le jeu plus accessible. Elles n'existent pas dans le jeu original.", "These options make the game more accessible. They are not part of the original game.", "Diese Optionen machen das Spiel zugänglicher. Im Originalspiel gibt es sie nicht.", "Estas opciones hacen el juego más accesible. No existen en el juego original.", "Queste opzioni rendono il gioco più accessibile. Non esistono nel gioco originale."}},
    {{"Courir en maintenant RT", "Hold RT to run", "RT gedrückt halten zum Rennen", "Mantener RT para correr", "Tieni premuto RT per correre"}},
    {{"Maintenir RT fait courir, sans le double appui sur C (qui reste utilisable). Pendant la pêche, RT garde le lancer de ligne.", "Holding RT makes you run, without double-tapping C (which still works). While fishing, RT still casts the line.", "RT gedrückt halten lässt dich rennen, ohne C doppelt zu drücken (das weiterhin funktioniert). Beim Angeln wirft RT weiterhin die Angel aus.", "Mantener RT te hace correr, sin pulsar dos veces C (que sigue funcionando). Al pescar, RT sigue lanzando el sedal.", "Tenendo premuto RT corri, senza premere due volte C (che funziona ancora). Durante la pesca, RT lancia ancora la lenza."}},
    {{"Mode Kaizo", "Kaizo mode", "Kaizo-Modus", "Modo Kaizo", "Modalità Kaizo"}},
    {{"Les ennemis et les boss prennent les statistiques de la difficulté la plus élevée (quelle que soit celle choisie), font deux fois plus de dégâts et sont deux fois plus rapides (déplacements et attaques).",
      "Enemies and bosses get the stats of the highest difficulty (whichever one is chosen), deal twice the damage and are twice as fast (movement and attacks).",
      "Gegner und Bosse erhalten die Werte des höchsten Schwierigkeitsgrads (egal welcher gewählt ist), verursachen doppelten Schaden und sind doppelt so schnell (Bewegung und Angriffe).",
      "Los enemigos y los jefes tienen las estadísticas de la dificultad más alta (sea cual sea la elegida), hacen el doble de daño y son el doble de rápidos (movimientos y ataques).",
      "Nemici e boss hanno le statistiche della difficoltà più alta (qualunque sia quella scelta), infliggono il doppio dei danni e sono due volte più veloci (movimenti e attacchi)."}},
    {{"Mode Nuzlocke", "Nuzlocke mode", "Nuzlocke-Modus", "Modo Nuzlocke", "Modalità Nuzlocke"}},
    {{"Une partie se lance uniquement avec les mods activés à son début : aucun (partie normale), Kaizo (tête de mort), Nuzlocke (tête de mort rouge) ou les deux.",
      "A game can only be started with the mods that were enabled when it began: none (normal game), Kaizo (skull), Nuzlocke (red skull) or both.",
      "Ein Spielstand startet nur mit den Mods, die zu seinem Beginn aktiv waren: keine (normales Spiel), Kaizo (Totenkopf), Nuzlocke (roter Totenkopf) oder beide.",
      "Una partida solo se inicia con los mods activados al empezarla: ninguno (partida normal), Kaizo (calavera), Nuzlocke (calavera roja) o ambos.",
      "Una partita si avvia solo con le mod attive al suo inizio: nessuna (partita normale), Kaizo (teschio), Nuzlocke (teschio rosso) o entrambe."}},
    {{"Un personnage tombé K.O. est perdu pour toute la partie : sa vignette devient rouge et il ne peut plus être choisi ni soigné, même après une sauvegarde. Si tout l'équipage est K.O., la partie est perdue : il faut l'effacer pour en recommencer une.",
      "A character who is knocked out is lost for the whole game: their portrait turns red and they can no longer be chosen or healed, even after saving. If the whole crew is knocked out, the game is lost: it must be deleted to start a new one.",
      "Eine K.O. gegangene Figur ist für das ganze Spiel verloren: ihr Porträt wird rot und sie kann nicht mehr gewählt oder geheilt werden, auch nicht nach dem Speichern. Ist die ganze Crew K.O., ist das Spiel verloren: es muss gelöscht werden, um ein neues zu beginnen.",
      "Un personaje que cae K.O. se pierde para toda la partida: su retrato se vuelve rojo y ya no se puede elegir ni curar, ni siquiera tras guardar. Si toda la tripulación cae K.O., la partida está perdida: hay que borrarla para empezar otra.",
      "Un personaggio messo K.O. è perso per tutta la partita: il suo ritratto diventa rosso e non può più essere scelto né curato, nemmeno dopo un salvataggio. Se tutta la ciurma è K.O., la partita è persa: bisogna cancellarla per iniziarne una nuova."}},
    {{"Jouable dès une nouvelle partie, sans avoir fini le jeu.",
      "Playable from a new game, without having finished the game.",
      "Schon ab einem neuen Spiel spielbar, ohne das Spiel beendet zu haben.",
      "Jugable desde una partida nueva, sin haber terminado el juego.",
      "Giocabile da una nuova partita, senza aver finito il gioco."}},
    {{"Activé ou désactivé au prochain démarrage du jeu.",
      "Turned on or off the next time the game starts.",
      "Wird beim nächsten Spielstart ein- oder ausgeschaltet.",
      "Se activa o desactiva la próxima vez que se inicie el juego.",
      "Si attiva o disattiva al prossimo avvio del gioco."}},
    {{"Clavier", "Keyboard", "Tastatur", "Teclado", "Tastiera"}},
    {{"%s / %s : changer de page", "%s / %s: switch page", "%s / %s: Seite wechseln", "%s / %s: cambiar de página", "%s / %s: cambia pagina"}},
    {{"A de la Wiimote", "Wiimote A", "Wiimote A", "A del Wiimote", "A del Wiimote"}},
    {{"B de la Wiimote (A dans les menus)", "Wiimote B (A in menus)", "Wiimote B (A in Menüs)", "B del Wiimote (A en los menús)", "B del Wiimote (A nei menu)"}},
    {{"B de la Wiimote", "Wiimote B", "Wiimote B", "B del Wiimote", "B del Wiimote"}},
    {{"Secouer la Wiimote (B dans les menus)", "Shake the Wiimote (B in menus)", "Wiimote schütteln (B in Menüs)", "Agitar el Wiimote (B en los menús)", "Scuoti il Wiimote (B nei menu)"}},
    {{"Secouer la Wiimote", "Shake the Wiimote", "Wiimote schütteln", "Agitar el Wiimote", "Scuoti il Wiimote"}},
    {{"Secouer le Nunchuk", "Shake the Nunchuk", "Nunchuk schütteln", "Agitar el Nunchuk", "Scuoti il Nunchuk"}},
    {{"Esquive (A + B, en jeu)", "Dodge (A + B, in game)", "Ausweichen (A + B, im Spiel)", "Esquivar (A + B, en el juego)", "Schivata (A + B, in gioco)"}},
    {{"Z du Nunchuk", "Nunchuk Z", "Nunchuk Z", "Z del Nunchuk", "Z del Nunchuk"}},
    {{"C du Nunchuk", "Nunchuk C", "Nunchuk C", "C del Nunchuk", "C del Nunchuk"}},
    {{"Bouton 1", "Button 1", "Taste 1", "Botón 1", "Pulsante 1"}},
    {{"Bouton 2", "Button 2", "Taste 2", "Botón 2", "Pulsante 2"}},
    {{"Bouton +", "Button +", "Taste +", "Botón +", "Pulsante +"}},
    {{"Bouton -", "Button -", "Taste -", "Botón -", "Pulsante -"}},
    {{"Lancer de ligne (pêche)", "Cast line (fishing)", "Angel auswerfen (Angeln)", "Lanzar el sedal (pesca)", "Lancia la lenza (pesca)"}},
    {{"Croix : haut", "D-Pad: up", "Steuerkreuz: oben", "Cruceta: arriba", "Croce: su"}},
    {{"Croix : bas", "D-Pad: down", "Steuerkreuz: unten", "Cruceta: abajo", "Croce: giù"}},
    {{"Croix : gauche", "D-Pad: left", "Steuerkreuz: links", "Cruceta: izquierda", "Croce: sinistra"}},
    {{"Croix : droite", "D-Pad: right", "Steuerkreuz: rechts", "Cruceta: derecha", "Croce: destra"}},
    {{"Stick du Nunchuk : haut", "Nunchuk stick: up", "Nunchuk-Stick: oben", "Stick del Nunchuk: arriba", "Levetta del Nunchuk: su"}},
    {{"Stick du Nunchuk : bas", "Nunchuk stick: down", "Nunchuk-Stick: unten", "Stick del Nunchuk: abajo", "Levetta del Nunchuk: giù"}},
    {{"Stick du Nunchuk : gauche", "Nunchuk stick: left", "Nunchuk-Stick: links", "Stick del Nunchuk: izquierda", "Levetta del Nunchuk: sinistra"}},
    {{"Stick du Nunchuk : droite", "Nunchuk stick: right", "Nunchuk-Stick: rechts", "Stick del Nunchuk: derecha", "Levetta del Nunchuk: destra"}},
    {{"Clic stick gauche", "Left stick click", "Linker Stick (drücken)", "Clic stick izquierdo", "Clic levetta sinistra"}},
    {{"Clic stick droit", "Right stick click", "Rechter Stick (drücken)", "Clic stick derecho", "Clic levetta destra"}},
    {{"Croix haut", "D-Pad up", "Steuerkreuz oben", "Cruceta arriba", "Croce su"}},
    {{"Croix bas", "D-Pad down", "Steuerkreuz unten", "Cruceta abajo", "Croce giù"}},
    {{"Croix gauche", "D-Pad left", "Steuerkreuz links", "Cruceta izquierda", "Croce sinistra"}},
    {{"Croix droite", "D-Pad right", "Steuerkreuz rechts", "Cruceta derecha", "Croce destra"}},
    {{"Aucune", "None", "Keine", "Ninguna", "Nessuno"}},
    {{"Appuyez sur un bouton de la manette pour :", "Press a controller button for:", "Drücke eine Controller-Taste für:", "Pulsa un botón del mando para:", "Premi un pulsante del controller per:"}},
    {{"Appuyez sur une touche du clavier pour :", "Press a keyboard key for:", "Drücke eine Taste auf der Tastatur für:", "Pulsa una tecla del teclado para:", "Premi un tasto della tastiera per:"}},
    {{"Échap : annuler", "Esc: cancel", "Esc: abbrechen", "Esc: cancelar", "Esc: annulla"}},
    {{"Annulé dans %d s", "Cancels in %d s", "Abbruch in %d s", "Se cancela en %d s", "Annullato tra %d s"}},
    {{"Rétablir les réglages du shader par défaut", "Reset shader settings to defaults", "Shader-Einstellungen zurücksetzen", "Restablecer los ajustes del shader", "Ripristina le impostazioni dello shader"}},
    {{"Rétablir les touches par défaut", "Reset to defaults", "Standard wiederherstellen", "Restablecer valores predeterminados", "Ripristina predefiniti"}},
    {{"Choisissez une action puis appuyez sur la nouvelle touche. Une touche déjà utilisée est échangée.", "Select an action, then press the new button. A button already in use is swapped.", "Wähle eine Aktion und drücke dann die neue Taste. Eine bereits belegte Taste wird getauscht.", "Selecciona una acción y pulsa el nuevo botón. Un botón ya usado se intercambia.", "Seleziona un'azione e premi il nuovo tasto. Un tasto già usato viene scambiato."}},
    {{"Sticks : gauche = stick du Nunchuk, droit = inclinaison de la Wiimote.", "Sticks: left = Nunchuk stick, right = Wiimote tilt.", "Sticks: links = Nunchuk-Stick, rechts = Wiimote-Neigung.", "Sticks: izquierdo = stick del Nunchuk, derecho = inclinación del Wiimote.", "Levette: sinistra = levetta del Nunchuk, destra = inclinazione del Wiimote."}},
    {{"Les flèches doublent le stick ; pavé numérique 8 4 2 6 : inclinaison de la Wiimote.", "Arrow keys also move the stick; numpad 8 4 2 6: Wiimote tilt.", "Pfeiltasten bewegen ebenfalls den Stick; Ziffernblock 8 4 2 6: Wiimote-Neigung.", "Las flechas también mueven el stick; teclado numérico 8 4 2 6: inclinación del Wiimote.", "Le frecce muovono anche la levetta; tastierino 8 4 2 6: inclinazione del Wiimote."}},
};
static int ui_lang() {
    for (int i = 0; i < 5; i++)
        if (g_settings.language == kLangCodes[i]) return i;
    return 1;  // anglais par défaut
}
int menu_ui_lang() { return ui_lang(); }
static const char* T(const char* fr) {
    const int l = ui_lang();
    for (const Translation& r : kTr)
        if (strcmp(r.t[0], fr) == 0) return r.t[l];
    return fr;
}

// ---- compteur d'images ---------------------------------------------------------------
static void draw_fps() {
    static uint64_t last = SDL_GetTicksNS();
    static int frames = 0;
    static float fps = 0.f;
    frames++;
    uint64_t now = SDL_GetTicksNS();
    if (now - last >= 500000000ull) {
        fps = frames * 1e9f / (float)(now - last);
        frames = 0;
        last = now;
    }
    ImGui::SetNextWindowPos({10, 10});
    ImGui::SetNextWindowBgAlpha(0.55f);
    ImGui::Begin("##fps", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoInputs |
                     ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoFocusOnAppearing);
    ImGui::Text(T("%.0f i/s"), fps);
    ImGui::End();
}

// ---- jauge du lancer de ligne (pêche, RT) ------------------------------------------------
float input_cast_gauge();
static void draw_cast_gauge() {
    const float g = input_cast_gauge();
    if (g < 0.f) return;
    ImGuiIO& io = ImGui::GetIO();
    ImDrawList* dl = ImGui::GetForegroundDrawList();
    const float scale = io.DisplaySize.y / 720.f;
    const float w = 360.f * scale, h = 26.f * scale;
    const ImVec2 p0{(io.DisplaySize.x - w) * 0.5f, io.DisplaySize.y * 0.80f};
    const ImVec2 p1{p0.x + w, p0.y + h};
    const float pad = 4.f * scale;
    dl->AddRectFilled({p0.x - pad, p0.y - pad}, {p1.x + pad, p1.y + pad}, IM_COL32(0, 0, 0, 170), 6.f * scale);
    // dégradé vert -> jaune -> rouge
    const ImU32 cg = IM_COL32(60, 200, 80, 255), cy = IM_COL32(240, 210, 50, 255), cr = IM_COL32(230, 60, 40, 255);
    const float mx = p0.x + w * 0.5f;
    dl->AddRectFilledMultiColor(p0, {mx, p1.y}, cg, cy, cy, cg);
    dl->AddRectFilledMultiColor({mx, p0.y}, p1, cy, cr, cr, cy);
    // partie non atteinte assombrie
    const float x = p0.x + w * g;
    dl->AddRectFilled({x, p0.y}, p1, IM_COL32(0, 0, 0, 140));
    // curseur
    dl->AddRectFilled({x - 2.f * scale, p0.y - 6.f * scale}, {x + 2.f * scale, p1.y + 6.f * scale},
                      IM_COL32(255, 255, 255, 255), 1.f * scale);
    dl->AddRect(p0, p1, IM_COL32(255, 255, 255, 200), 0.f, 0, 1.5f * scale);
}

// ---- touches : noms et capture --------------------------------------------------------------
static std::string key_name(int vk) {
    if (vk <= 0) return T("Aucune");
    if ((vk >= '0' && vk <= '9') || (vk >= 'A' && vk <= 'Z')) return std::string(1, (char)vk);  // AZERTY : « 1 » plutôt que « & »
    UINT sc = MapVirtualKeyW((UINT)vk, MAPVK_VK_TO_VSC_EX);
    LONG lp = (LONG)((sc & 0xFF) << 16);
    switch (vk) {  // touches « étendues » (sinon le nom de la touche du pavé numérique)
    case VK_LEFT: case VK_RIGHT: case VK_UP: case VK_DOWN: case VK_PRIOR: case VK_NEXT: case VK_HOME:
    case VK_END: case VK_INSERT: case VK_DELETE: case VK_DIVIDE: case VK_NUMLOCK:
        lp |= 1 << 24;
        break;
    default:
        if (sc & 0xFF00) lp |= 1 << 24;
    }
    wchar_t w[64];
    char u[192];
    if (GetKeyNameTextW(lp, w, 64) > 0 && WideCharToMultiByte(CP_UTF8, 0, w, -1, u, sizeof u, nullptr, nullptr) > 0) return u;
    snprintf(u, sizeof u, "0x%02X", vk);
    return u;
}

static const char* pad_name(int p) {
    const int k = g_settings.button_icons;  // noms d'après les icônes choisies (pas la manette branchée)
    if (k == 2) {
        switch (p) {
        case PAD_A: return T("Croix");
        case PAD_B: return T("Rond");
        case PAD_X: return T("Carré");
        case PAD_Y: return T("Triangle");
        case PAD_LB: return "L1";
        case PAD_RB: return "R1";
        case PAD_LT: return "L2";
        case PAD_RT: return "R2";
        case PAD_START: return "Options";
        case PAD_BACK: return "Share";
        default: break;
        }
    } else if (k == 3) {
        switch (p) {
        case PAD_LB: return "L";
        case PAD_RB: return "R";
        case PAD_LT: return "ZL";
        case PAD_RT: return "ZR";
        case PAD_START: return "+";
        case PAD_BACK: return "-";
        default: break;
        }
    }
    switch (p) {
    case PAD_L3: return T("Clic stick gauche");
    case PAD_R3: return T("Clic stick droit");
    case PAD_UP: return T("Croix haut");
    case PAD_DOWN: return T("Croix bas");
    case PAD_LEFT: return T("Croix gauche");
    case PAD_RIGHT: return T("Croix droite");
    case PAD_START: return "Start";
    case PAD_BACK: return "Back";
    case PAD_NONE: return T("Aucune");
    default: return kPadNames[p];
    }
}

// entrées enfoncées : première entrée de la manette (toutes manettes confondues), première touche
static int pad_pressed() {
    int all[8];
    for (int i = 0, n = pads_connected(all); i < n; i++) {
        XINPUT_GAMEPAD g{};
        if (!pad_read(all[i], g)) continue;
        for (int p = 1; p < PAD_COUNT; p++)
            if (pad_input_down(g, p)) return p;
    }
    return PAD_NONE;
}
static int key_pressed(bool assignable) {
    for (int vk = 0x08; vk <= 0xFE; vk++)
        if ((GetAsyncKeyState(vk) & 0x8000) && (!assignable || !key_reserved(vk))) return vk;
    return 0;
}

// nouvelle touche pour une action ; si une autre action l'utilisait, elle reçoit l'ancienne
static void assign(int dev, int act, int v) {
    int* b = dev == 0 ? g_settings.pad_bind : g_settings.key_bind;
    const int old = b[act];
    for (int j = 0; j < ACT_COUNT; j++)
        if (j != act && b[j] == v && (dev == 1 || kActions[j].pad_label)) b[j] = old;
    b[act] = v;
    settings_save();
    fprintf(stderr, "[menu] %s.%s = %d%c", dev == 0 ? "pad" : "key", kActions[act].id, v, 10);
}

static void capture_poll() {
    const uint64_t now = SDL_GetTicks();
    const bool esc = (GetAsyncKeyState(VK_ESCAPE) & 0x8000) != 0;
    const int p = pad_pressed(), k = key_pressed(false);
    if (g_cap_done) {  // attendre que tout soit relâché (sinon la touche agirait sur le menu)
        if (p == PAD_NONE && k == 0) g_cap_dev = -1;
        return;
    }
    if (!g_cap_armed) {  // la touche qui a ouvert la capture (A, Entrée, Espace) doit être relâchée
        if (p == PAD_NONE && k == 0) g_cap_armed = true;
        return;
    }
    if (esc || (g_cap_dev == 0 && now - g_cap_t0 > 8000)) {
        g_cap_done = true;
        return;
    }
    if (g_cap_dev == 0 && p != PAD_NONE) {
        assign(0, g_cap_act, p);
        g_cap_done = true;
    } else if (g_cap_dev == 1) {
        const int vk = key_pressed(true);
        if (vk) {
            assign(1, g_cap_act, vk);
            g_cap_done = true;
        }
    }
}

static void capture_start(int dev, int act) {
    g_cap_dev = dev;
    g_cap_act = act;
    g_cap_armed = g_cap_done = false;
    g_cap_t0 = SDL_GetTicks();
}

// ---- le menu ----------------------------------------------------------------------------

static void restart_note(bool changed) {
    if (!changed) return;
    ImGui::SameLine();
    ImGui::TextColored({1.f, 0.78f, 0.25f, 1.f}, "*");
    if (ImGui::IsItemHovered()) ImGui::SetTooltip(T("Appliqué au prochain démarrage du jeu"));
}

static void draw_bindings(int dev, float scale, bool& changed) {
    ImGui::PushTextWrapPos(0.f);
    ImGui::TextDisabled(T("Choisissez une action puis appuyez sur la nouvelle touche. Une touche déjà utilisée est échangée."));
    ImGui::PopTextWrapPos();
    if (ImGui::BeginTable("##touches", 2, ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_RowBg)) {
        ImGui::TableSetupColumn("action", ImGuiTableColumnFlags_WidthStretch, 1.3f);
        ImGui::TableSetupColumn("touche", ImGuiTableColumnFlags_WidthStretch, 1.f);
        for (int a = 0; a < ACT_COUNT; a++) {
            const char* label = dev == 0 ? kActions[a].pad_label : kActions[a].kbd_label;
            if (!label) continue;
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(T(label));
            ImGui::TableNextColumn();
            std::string name = dev == 0 ? pad_name(g_settings.pad_bind[a]) : key_name(g_settings.key_bind[a]);
            name += "##b" + std::to_string(a);
            if (ImGui::Button(name.c_str(), {-FLT_MIN, 0})) capture_start(dev, a);
        }
        ImGui::EndTable();
    }
    ImGui::Spacing();
    if (ImGui::Button(T("Rétablir les touches par défaut"))) {
        if (dev == 0) g_settings.reset_pad();
        else g_settings.reset_keys();
        changed = true;
    }
    ImGui::PushTextWrapPos(0.f);
    ImGui::TextDisabled(dev == 0 ? T("Sticks : gauche = stick du Nunchuk, droit = inclinaison de la Wiimote.")
                                 : T("Les flèches doublent le stick ; pavé numérique 8 4 2 6 : inclinaison de la Wiimote."));
    ImGui::PopTextWrapPos();
    (void)scale;
}

static void draw_menu() {
    ImGuiIO& io = ImGui::GetIO();
    const float scale = std::clamp(io.DisplaySize.y / 1080.f, 0.55f, 1.6f);
    io.FontGlobalScale = scale;
    if (capturing()) capture_poll();

    // voile sombre sur le jeu (fenêtre plein écran derrière le menu)
    ImGui::SetNextWindowPos({0, 0});
    ImGui::SetNextWindowSize(io.DisplaySize);
    ImGui::SetNextWindowBgAlpha(0.45f);
    ImGui::PushStyleColor(ImGuiCol_WindowBg, IM_COL32(0, 0, 0, 255));
    ImGui::Begin("##voile", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoNav |
                     ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoBringToFrontOnFocus |
                     ImGuiWindowFlags_NoSavedSettings);
    ImGui::End();
    ImGui::PopStyleColor();

    const float win_w = std::min(860.f * scale, io.DisplaySize.x * 0.96f);
    ImGui::SetNextWindowPos({io.DisplaySize.x * 0.5f, io.DisplaySize.y * 0.5f}, ImGuiCond_Always, {0.5f, 0.5f});
    ImGui::SetNextWindowSize({win_w, 0.f}, ImGuiCond_Always);
    ImGui::SetNextWindowSizeConstraints({win_w, 0.f}, {win_w, io.DisplaySize.y * 0.96f});
    if (g_just_opened) ImGui::SetNextWindowFocus();
    ImGui::Begin("##reglages", nullptr,
                 ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
                     ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings);

    ImGui::TextColored({1.f, 0.78f, 0.25f, 1.f}, T("RÉGLAGES"));
    ImGui::SameLine();
    ImGui::TextDisabled(T("(jeu en pause)"));
    {
        char hint[96];
        snprintf(hint, sizeof hint, T("%s / %s : changer de page"), pad_name(PAD_LB), pad_name(PAD_RB));
        ImGui::SameLine();
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + std::max(0.f, ImGui::GetContentRegionAvail().x - ImGui::CalcTextSize(hint).x));
        ImGui::TextDisabled("%s", hint);
    }
    if (ImGui::IsKeyPressed(ImGuiKey_PageUp, false)) g_tab_req = (g_tab + TAB_COUNT - 1) % TAB_COUNT;
    if (ImGui::IsKeyPressed(ImGuiKey_PageDown, false)) g_tab_req = (g_tab + 1) % TAB_COUNT;

    bool changed = false;
    // colonne des libellés : assez large pour le plus long dans la langue choisie
    float label_w = 260.f * scale;
    for (const char* t : {"Format d'image", "Résolution de rendu", "Filtrage anisotrope", "Netteté", "Couleurs vives",
                          "Contraste", "Rayons de soleil", "Vignettage", "Volume", "Langue du jeu"})
        label_w = std::max(label_w, ImGui::CalcTextSize(T(t)).x + 24.f * scale);
    auto label = [&](const char* t) {
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(t);
        ImGui::SameLine(label_w);
        ImGui::SetNextItemWidth(-FLT_MIN);
    };

    // hauteur fixe des pages (le menu ne change pas de taille en changeant de page) ; elles défilent
    const float page_h = std::min(600.f * scale, io.DisplaySize.y * 0.94f - 250.f * scale);
    static const char* kTabs[TAB_COUNT] = {"Affichage", "Image", "Son", "Jeu", "Manette", "Clavier", "Qualité de vie", "Mods"};
    if (ImGui::BeginTabBar("##pages", ImGuiTabBarFlags_FittingPolicyResizeDown)) {
        for (int t = 0; t < TAB_COUNT; t++) {
            std::string name = std::string(T(kTabs[t])) + "##tab" + std::to_string(t);
            const ImGuiTabItemFlags f = g_tab_req == t ? ImGuiTabItemFlags_SetSelected : 0;
            if (!ImGui::BeginTabItem(name.c_str(), nullptr, f)) continue;
            g_tab = t;
            ImGui::BeginChild("##page", {0, page_h}, ImGuiChildFlags_NavFlattened);
            ImGui::Spacing();
            switch (t) {
            case TAB_DISPLAY:
                if (ImGui::Checkbox(T("Plein écran  (F11)"), &g_settings.fullscreen)) {
                    apply_fullscreen();
                    changed = true;
                }
                {
                    int ar = !g_settings.widescreen ? 2 : g_settings.ultrawide ? 1 : 0;
                    const char* items[] = {T("16:9 (écran large)"), T("21:9 (ultra-large)"), "4:3"};
                    label(T("Format d'image"));
                    ImGui::PushItemWidth(-40.f * scale);
                    if (ImGui::Combo("##ar", &ar, items, 3)) {
                        g_settings.widescreen = ar != 2;
                        g_settings.ultrawide = ar == 1;
                        changed = true;
                    }
                    ImGui::PopItemWidth();
                    restart_note(aspect_changed());
                }
                {
                    static const int heights[] = {0, 720, 1080, 1440, 2160};
                    const char* items[] = {T("Fenêtre (natif)"), "720p", "1080p", "1440p", "2160p (4K)"};
                    int ri = 0;
                    for (int i = 0; i < 5; i++)
                        if (g_settings.render_height == heights[i]) ri = i;
                    label(T("Résolution de rendu"));
                    ImGui::PushItemWidth(-40.f * scale);
                    if (ImGui::Combo("##res", &ri, items, 5)) {
                        g_settings.render_height = heights[ri];
                        changed = true;
                    }
                    ImGui::PopItemWidth();
                }
                {
                    static const int levels[] = {1, 2, 4, 8, 16};
                    const char* items[] = {T("Désactivé"), "2x", "4x", "8x", "16x"};
                    int ai = 0;
                    for (int i = 0; i < 5; i++)
                        if (g_settings.anisotropy == levels[i]) ai = i;
                    label(T("Filtrage anisotrope"));
                    ImGui::PushItemWidth(-40.f * scale);
                    if (ImGui::Combo("##aniso", &ai, items, 5)) {
                        g_settings.anisotropy = levels[ai];
                        changed = true;
                    }
                    ImGui::PopItemWidth();
                }
                changed |= ImGui::Checkbox(T("Afficher les images par seconde"), &g_settings.show_fps);
                if (aspect_changed()) {
                    ImGui::Spacing();
                    ImGui::TextColored({1.f, 0.78f, 0.25f, 1.f}, T("* Appliqué au prochain démarrage du jeu."));
                }
                break;
            case TAB_IMAGE:
                changed |= ImGui::Checkbox(T("Activer le shader d'amélioration"), &g_settings.postfx);
                ImGui::BeginDisabled(!g_settings.postfx);
                changed |= ImGui::Checkbox(T("Anticrénelage (FXAA)"), &g_settings.fxaa);
                label(T("Netteté"));
                changed |= ImGui::SliderInt("##sharp", &g_settings.sharpen, 0, 100, "%d %%", ImGuiSliderFlags_AlwaysClamp);
                label(T("Couleurs vives"));
                changed |= ImGui::SliderInt("##vib", &g_settings.vibrance, 0, 100, "%d %%", ImGuiSliderFlags_AlwaysClamp);
                label(T("Contraste"));
                changed |= ImGui::SliderInt("##contr", &g_settings.contrast, 0, 100, "%d %%", ImGuiSliderFlags_AlwaysClamp);
                label(T("Rayons de soleil"));
                changed |= ImGui::SliderInt("##rays", &g_settings.rays, 0, 100, "%d %%", ImGuiSliderFlags_AlwaysClamp);
                label(T("Vignettage"));
                changed |= ImGui::SliderInt("##vign", &g_settings.vignette, 0, 100, "%d %%", ImGuiSliderFlags_AlwaysClamp);
                ImGui::Spacing();
                if (ImGui::Button(T("Rétablir les réglages du shader par défaut"))) {
                    // valeurs initiales de Settings (settings.h) ; l'activation du shader reste inchangée
                    const Settings d;
                    g_settings.fxaa = d.fxaa;
                    g_settings.sharpen = d.sharpen;
                    g_settings.vibrance = d.vibrance;
                    g_settings.contrast = d.contrast;
                    g_settings.rays = d.rays;
                    g_settings.vignette = d.vignette;
                    changed = true;
                }
                ImGui::EndDisabled();
                break;
            case TAB_SOUND:
                label(T("Volume"));
                changed |= ImGui::SliderInt("##vol", &g_settings.volume, 0, 100, "%d %%", ImGuiSliderFlags_AlwaysClamp);
                changed |= ImGui::Checkbox(T("Couper le son"), &g_settings.mute);
                break;
            case TAB_GAME: {
                int li = 0;
                for (int i = 0; i < 5; i++)
                    if (g_settings.language == kLangCodes[i]) li = i;
                label(T("Langue du jeu"));
                ImGui::PushItemWidth(-40.f * scale);
                if (ImGui::Combo("##lang", &li, kLangNames, 5)) {
                    g_settings.language = kLangCodes[li];
                    changed = true;
                }
                ImGui::PopItemWidth();
                restart_note(g_settings.language != g_boot.language);
                if (g_settings.language != g_boot.language) {
                    ImGui::Spacing();
                    ImGui::TextColored({1.f, 0.78f, 0.25f, 1.f}, T("* Appliqué au prochain démarrage du jeu."));
                }
                break;
            }
            case TAB_PAD:
                changed |= ImGui::Checkbox(T("Vibrations"), &g_settings.vibration);
                {
                    const char* items[] = {"Xbox", "PlayStation", "Nintendo Switch", T("Wii (d'origine)")};
                    label(T("Icônes des boutons"));
                    ImGui::PushItemWidth(-40.f * scale);
                    int idx = g_settings.button_icons - 1;
                    if (ImGui::Combo("##icons", &idx, items, 4)) {  // gfx.cpp suit le réglage
                        g_settings.button_icons = idx + 1;
                        changed = true;
                    }
                    ImGui::PopItemWidth();
                }
                ImGui::Spacing();
                draw_bindings(0, scale, changed);
                break;
            case TAB_KEYS:
                draw_bindings(1, scale, changed);
                break;
            case TAB_QOL:
                ImGui::PushTextWrapPos(0.f);
                ImGui::TextColored({1.f, 0.78f, 0.25f, 1.f}, "%s", T("Ces options rendent le jeu plus accessible. Elles n'existent pas dans le jeu original."));
                ImGui::Spacing();
                ImGui::Separator();
                ImGui::Spacing();
                changed |= ImGui::Checkbox(T("Caméra au stick droit"), &g_settings.cam_stick);
                ImGui::TextDisabled(T("Le stick droit tourne la caméra (bloquée quand un ennemi est verrouillé avec Z). Il garde l'inclinaison de la Wiimote pendant la pêche."));
                ImGui::Spacing();
                changed |= ImGui::Checkbox(T("Courir en maintenant RT"), &g_settings.qol_run);
                ImGui::TextDisabled(T("Maintenir RT fait courir, sans le double appui sur C (qui reste utilisable). Pendant la pêche, RT garde le lancer de ligne."));
                ImGui::PopTextWrapPos();
                break;
            case TAB_MODS:
                changed |= ImGui::Checkbox(T("Mode Kaizo"), &g_settings.mod_kaizo);
                restart_note(g_settings.mod_kaizo != g_boot.mod_kaizo);
                ImGui::PushTextWrapPos(0.f);
                ImGui::TextDisabled(T("Les ennemis et les boss prennent les statistiques de la difficulté la plus élevée (quelle que soit celle choisie), font deux fois plus de dégâts et sont deux fois plus rapides (déplacements et attaques)."));
                ImGui::TextDisabled(T("Jouable dès une nouvelle partie, sans avoir fini le jeu."));
                ImGui::TextDisabled(T("Activé ou désactivé au prochain démarrage du jeu."));
                ImGui::PopTextWrapPos();
                // mod Nuzlocke : indépendant du Kaizo (les deux peuvent être combinés)
                ImGui::Spacing();
                ImGui::Separator();
                ImGui::Spacing();
                changed |= ImGui::Checkbox(T("Mode Nuzlocke"), &g_settings.mod_nuzlocke);
                restart_note(g_settings.mod_nuzlocke != g_boot.mod_nuzlocke);
                ImGui::PushTextWrapPos(0.f);
                ImGui::TextDisabled(T("Un personnage tombé K.O. est perdu pour toute la partie : sa vignette devient rouge et il ne peut plus être choisi ni soigné, même après une sauvegarde. Si tout l'équipage est K.O., la partie est perdue : il faut l'effacer pour en recommencer une."));
                ImGui::Spacing();
                ImGui::TextDisabled(T("Une partie se lance uniquement avec les mods activés à son début : aucun (partie normale), Kaizo (tête de mort), Nuzlocke (tête de mort rouge) ou les deux."));
                ImGui::PopTextWrapPos();
                if (g_settings.mod_kaizo != g_boot.mod_kaizo || g_settings.mod_nuzlocke != g_boot.mod_nuzlocke) {
                    ImGui::Spacing();
                    ImGui::TextColored({1.f, 0.78f, 0.25f, 1.f}, T("* Appliqué au prochain démarrage du jeu."));
                }
                // environnement de test (sauvegardes copiées, OPUC_NAND_ROOT) : jamais enregistré
                if (getenv("OPUC_NAND_ROOT")) {
                    ImGui::Spacing();
                    ImGui::Separator();
                    ImGui::TextColored({0.4f, 0.8f, 1.f, 1.f}, "Environnement de test");
                    ImGui::Checkbox("Équipage invincible (test)", &g_settings.test_invincible);
                    ImGui::PushTextWrapPos(0.f);
                    ImGui::TextDisabled("PV de tous les membres de l'équipage remis au maximum à chaque image. Immédiat, non enregistré.");
                    ImGui::PopTextWrapPos();
                    void test_items_ui();
                    ImGui::Spacing();
                    test_items_ui();
                    if (g_boot.mod_kaizo) {
                        // recherche de bug : couper une partie du doublement Kaizo (immédiat)
                        static const char* const lab[] = {
                            "Kaizo : ne pas doubler les tâches (IA, état)",
                            "Kaizo : ne pas doubler les tâches annexes des boss",
                            "Kaizo : ne pas doubler les déplacements",
                            "Kaizo : ne pas doubler les animations",
                            "Kaizo : ne pas doubler les séquences de coup spécial",
                            "Kaizo : ne pas doubler la scène pendant un coup spécial",
                            "Kaizo : ne pas doubler les ennemis (hors boss)",
                        };
                        ImGui::Spacing();
                        for (int i = 0; i < 7; i++) {
                            bool b = g_settings.test_kaizo_sans >> i & 1;
                            if (ImGui::Checkbox(lab[i], &b)) {
                                g_settings.test_kaizo_sans ^= 1u << i;
                                fprintf(stderr, "[test] %s : %s%c", lab[i], b ? "OUI" : "non", 10);
                            }
                        }
                    }
                }
                break;
            }
            ImGui::EndChild();
            ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
    }
    g_tab_req = -1;

    ImGui::Separator();
    ImGui::Spacing();
    const float bw = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x) * 0.5f;
    if (ImGui::Button(T("Reprendre  (F10)"), {bw, 0})) set_open(false);
    ImGui::SameLine();
    if (ImGui::Button(T("Quitter le jeu"), {bw, 0})) g_want_quit_popup = true;
    ImGui::PushTextWrapPos(0.f);
    ImGui::TextDisabled(T("Manette : clic des deux sticks pour ouvrir ou fermer, %s pour valider, %s pour fermer."), pad_name(PAD_A),
                        pad_name(PAD_B));
    ImGui::PopTextWrapPos();

    // capture d'une touche : fenêtre sans bouton (la touche pressée ne doit rien activer)
    if (capturing() && !ImGui::IsPopupOpen("##capture")) ImGui::OpenPopup("##capture");
    ImGui::SetNextWindowPos({io.DisplaySize.x * 0.5f, io.DisplaySize.y * 0.5f}, ImGuiCond_Always, {0.5f, 0.5f});
    if (ImGui::BeginPopupModal("##capture", nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoTitleBar)) {
        if (!capturing()) ImGui::CloseCurrentPopup();
        else {
            const ActionInfo& a = kActions[g_cap_act];
            ImGui::TextUnformatted(g_cap_dev == 0 ? T("Appuyez sur un bouton de la manette pour :")
                                                  : T("Appuyez sur une touche du clavier pour :"));
            ImGui::TextColored({1.f, 0.78f, 0.25f, 1.f}, "%s", T(g_cap_dev == 0 ? a.pad_label : a.kbd_label));
            ImGui::Spacing();
            ImGui::TextDisabled("%s", T("Échap : annuler"));
            if (g_cap_dev == 0 && g_cap_armed && !g_cap_done) {
                const int left = (int)((8000 - std::min<uint64_t>(8000, SDL_GetTicks() - g_cap_t0) + 999) / 1000);
                ImGui::SameLine();
                ImGui::TextDisabled(T("Annulé dans %d s"), left);
            }
        }
        ImGui::EndPopup();
    }

    if (g_want_quit_popup && !ImGui::IsPopupOpen("##quitter")) ImGui::OpenPopup("##quitter");
    ImGui::SetNextWindowPos({io.DisplaySize.x * 0.5f, io.DisplaySize.y * 0.5f}, ImGuiCond_Always, {0.5f, 0.5f});
    if (ImGui::BeginPopupModal("##quitter", nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoTitleBar)) {
        ImGui::TextUnformatted(T("Quitter le jeu ?"));
        ImGui::TextDisabled(T("La progression non sauvegardée dans le jeu sera perdue."));
        ImGui::Spacing();
        if (ImGui::Button(T("Quitter"), {200.f * scale, 0})) {
            settings_save();
            fprintf(stderr, "[menu] fermeture demandée\n");
            fflush(stderr);
            ExitProcess(0);
        }
        ImGui::SameLine();
        if (ImGui::Button(T("Annuler"), {200.f * scale, 0}) || ImGui::IsKeyPressed(ImGuiKey_Escape) ||
            ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight)) {
            g_want_quit_popup = false;
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }

    ImGui::End();
    if (changed) settings_save();
}

void menu_frame() {
    // Switch : valider avec A (à droite) et annuler avec B, comme le jeu (pads.cpp)
    ImGui::GetIO().ConfigNavSwapGamepadButtons = pads_ui_nintendo();
    feed_gamepad();
    if (g_open && getenv("OPUC_TRACE_MENU")) {
        ImGuiIO& io = ImGui::GetIO();
        for (ImGuiKey k : {ImGuiKey_DownArrow, ImGuiKey_UpArrow, ImGuiKey_Space, ImGuiKey_Enter})
            if (ImGui::IsKeyPressed(k, false)) fprintf(stderr, "[menu] touche %s\n",ImGui::GetKeyName(k));
        static int n = 0;
        if (n++ % 60 == 0)
            fprintf(stderr, "[menu] focus=%d navvis=%d wantkb=%d cfg=%x bk=%x\n",ImGui::IsWindowFocused(ImGuiFocusedFlags_AnyWindow),
                    io.NavVisible, io.WantCaptureKeyboard, io.ConfigFlags, io.BackendFlags);
    }
    if (g_settings.show_fps) draw_fps();
    draw_cast_gauge();
    void kaizo_saves_draw();
    kaizo_saves_draw();
    void test_items_auto();
    test_items_auto();
    void diag_frame();
    diag_frame();  // diagnostic.txt : images par seconde
    if (g_open) {
        draw_menu();
        g_just_opened = false;
    }
    ImGui::GetIO().MouseDrawCursor = false;
}
