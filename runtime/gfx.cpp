// Rendu : le flux GX du jeu (write-gather pipe) est envoyé au processeur de
// commandes d'Aurora (WebGPU/D3D12), qui lit textures, tableaux de sommets et
// display lists directement dans la mémoire invitée. Une image est présentée à
// chaque VIFlush.
#include "memory.h"
#include <windows.h>
#include <string>

#include <aurora/aurora.h>
#include <aurora/event.h>
#include <aurora/gfx.h>
#include <dolphin/gx/GXStruct.h>
#include <aurora/texture.hpp>
#include <imgui.h>
#include <SDL3/SDL.h>
#include <shellapi.h>

#include <algorithm>
#include <atomic>
#include <filesystem>
#include <cstdio>
#include <cstdlib>
#include <vector>

#include "hle.h"
#include "settings.h"

extern "C" void aurora_set_guest_memory(void* base);
extern "C" void aurora_fifo_write(const void* data, uint32_t length);
extern "C" const uint64_t* aurora_opuc_stats();
extern "C" uint64_t aurora_opuc_drain_ns();
extern "C" void aurora_set_forced_aspect(float aspect);
extern "C" void aurora_set_ultrawide(float k);
static float g_cam_aspect_k = 1.f;  // 21:9 : facteur appliqué au format de la caméra (CameraProjection)
extern "C" void aurora_set_draws_blocking(bool blocking);

// Icône de la fenêtre (barre des tâches) : celle de l'exécutable de lancement de l'épisode installé par
// le launcher (<racine>\One Piece Unlimited Cruise N.exe, image du disque), opuc.exe étant dans
// <racine>\runtime. Rien si absent (version de développement).
static void set_game_window_icon() {
    wchar_t self[MAX_PATH];
    if (!GetModuleFileNameW(nullptr, self, MAX_PATH)) return;
    const std::filesystem::path root = std::filesystem::path(self).parent_path().parent_path();
    const std::filesystem::path exe = root / (g_game_id[1] == 'I' ? L"One Piece Unlimited Cruise 2.exe" : L"One Piece Unlimited Cruise 1.exe");
    HICON big = nullptr, small = nullptr;
    if (ExtractIconExW(exe.c_str(), 0, &big, &small, 1) == 0) return;
    SDL_Window* w = aurora_get_window();
    HWND hwnd = w ? (HWND)SDL_GetPointerProperty(SDL_GetWindowProperties(w), SDL_PROP_WINDOW_WIN32_HWND_POINTER, nullptr) : nullptr;
    if (!hwnd) return;
    if (big) SendMessageW(hwnd, WM_SETICON, ICON_BIG, (LPARAM)big);
    if (small) SendMessageW(hwnd, WM_SETICON, ICON_SMALL, (LPARAM)small);
}
extern "C" float aurora_get_fps();
extern "C" void aurora_set_anisotropy(unsigned int level);
extern "C" void aurora_set_post_fx(bool fxaa, float sharpen, float vibrance, float contrast);
extern "C" void aurora_set_post_fx_vignette(float vignette);
extern "C" void aurora_set_post_fx_rays(float rays);
extern "C" void aurora_postfx_hold(bool hold);
extern "C" void VISetFrameBufferScale(float scale);  // Aurora (lib/dolphin/vi)

static bool g_gfx = false;     // Aurora initialisé
static bool g_frame = false;   // une image Aurora est ouverte
static int g_in_dl = 0;        // enregistrement de display list en cours
static uint64_t g_frames = 0;

static void log_cb(AuroraLogLevel level, const char* module, const char* msg, unsigned int) {
    static const char* names[] = {"debug", "info", "warn", "erreur", "fatal"};
    if (level == LOG_DEBUG) return;
    fprintf(stderr, "[aurora %s] %s: %s\n", names[level < 5 ? level : 4], module, msg);
    if (level == LOG_FATAL) {
        dump_callstack();
        fflush(stderr);
        abort();
    }
}

// Icônes des boutons (F10 > Manette) : textures/xbox, textures/playstation, textures/switch produits
// par le launcher (tools/icons/xbox_icons.py) ; « Wii » = aucun remplacement ; style choisi par
// le joueur (pas de détection de la manette). Ancienne disposition (icônes Xbox directement dans textures/) : chargée
// telle quelle quel que soit le choix, sauf Wii.
static aurora::texture::ReplacementGroup g_icons;
static int g_icons_style = -1;
static uint64_t g_icons_at = 0;

static void icons_update(bool force) {
    const uint64_t now = GetTickCount64();
    if (!force && now - g_icons_at < 500) return;
    g_icons_at = now;
    int style = g_settings.button_icons;
    // essai : OPUC_ICONS_CYCLE=<ms> fait tourner Xbox, PlayStation, Switch, Wii
    static const int cycle = getenv("OPUC_ICONS_CYCLE") ? atoi(getenv("OPUC_ICONS_CYCLE")) : 0;
    if (cycle > 0) style = 1 + (int)(now / cycle % 4);
    if (style == g_icons_style) return;
    g_icons_style = style;
    if (!g_icons.registrations.empty()) aurora::texture::unregister_replacements(g_icons);
    g_icons = {};
    static const char* const kDirs[] = {"", "textures/xbox", "textures/playstation", "textures/switch"};
    std::error_code ec;
    const char* dir = nullptr;
    if (style >= 1 && style <= 3) {
        if (std::filesystem::is_directory(kDirs[style], ec)) dir = kDirs[style];
        else if (std::filesystem::is_directory("textures", ec) && !std::filesystem::is_directory("textures/xbox", ec))
            dir = "textures";  // ancienne disposition : Xbox seulement
    }
    if (dir) g_icons = aurora::texture::load_replacement_directory(dir);
    fprintf(stderr, "[gfx] icônes des boutons : %s (%zu textures)\n", style == 4 ? "Wii" : dir ? dir : "aucune",
            g_icons.registrations.size());
}


static void begin_frame() {
    const AuroraEvent* ev = aurora_update();
    for (; ev && ev->type != AURORA_NONE; ++ev) {
        if (ev->type == AURORA_EXIT) {
            fprintf(stderr, "[gfx] fenêtre fermée (%llu images)\n", (unsigned long long)g_frames);
            fflush(stderr);
            ExitProcess(0);
        }
        if (ev->type == AURORA_SDL_EVENT && ev->sdl.type == SDL_EVENT_KEY_DOWN && !ev->sdl.key.repeat)
            menu_on_key((int)ev->sdl.key.key, true);
    }
    icons_update(false);
    g_frame = aurora_begin_frame();
    if (g_frame && ImGui::GetCurrentContext()) menu_frame();
}

static void imgui_init_cb(const AuroraWindowSize*) { menu_init(); }

void gfx_init(int argc, char** argv) {
    if (getenv("OPUC_NOGFX")) return;
    AuroraConfig cfg{};
    cfg.appName = game_title();
    // cache de shaders de départ fourni avec le jeu : <dossier de opuc.exe>\pipelines\<ID>\initial_pipeline_cache.db,
    // fusionné dans le cache du joueur au démarrage puis compilé en arrière-plan (moins de pauses la première fois)
    static std::string resources;
    if (const char* b = SDL_GetBasePath()) resources = std::string(b) + "pipelines\\" + g_game_id + "\\";
    if (!resources.empty()) cfg.resourcesPath = resources.c_str();
    // OPUC_CACHE_DIR=<dossier> (tests) : caches de shaders ailleurs que dans %APPDATA%\<jeu>
    static std::string cacheDir;
    if (const char* c = getenv("OPUC_CACHE_DIR")) { cacheDir = c; if (cacheDir.back() != '\\' && cacheDir.back() != '/') cacheDir += '\\'; cfg.cachePath = cacheDir.c_str(); }
    cfg.desiredBackend = BACKEND_AUTO;
    cfg.vsync = false;  // le rythme est donné par le VI émulé (60 Hz)
    cfg.emulateXfb = getenv("OPUC_NOXFB") == nullptr;
    cfg.logCallback = log_cb;
    cfg.logLevel = LOG_INFO;
    cfg.gxProcessingMode = GX_PROCESSING_DRAIN;
    cfg.mem1Size = 0;
    cfg.mem2Size = 0;
    cfg.windowWidth = 1280;
    cfg.windowHeight = 720;
    cfg.startFullscreen = g_settings.fullscreen;
    cfg.imGuiInitCallback = imgui_init_cb;
    // OPUC_DUMP_TEX=1 : textures du jeu sans remplacement -> <cache>/texture_dumps/*.dds
    cfg.allowTextureDumps = getenv("OPUC_DUMP_TEX") != nullptr;
    aurora_initialize(argc, argv, &cfg);
    aurora_set_guest_memory(g_base);
    // textures de remplacement (icônes des boutons) : textures/<style>/tex1_<l>x<h>_<hash>_<fmt>.png
    icons_update(true);
    // le jeu compose son image en 16:9 ou 4:3 selon le réglage console (IPL.AR)
    aurora_set_forced_aspect(game_aspect(g_settings));
    // 21:9 : la caméra du jeu calcule un champ 21:9 (CameraProjection) ; l'interface 2D (projections
    // orthographiques) reste en 16:9 au centre (Aurora, xf_load_projection)
    {
        const bool uw = g_settings.widescreen && g_settings.ultrawide;
        g_cam_aspect_k = uw ? (21.f / 9.f) / (16.f / 9.f) : 1.f;
        aurora_set_ultrawide(uw ? 16.f / 21.f : 1.f);
    }
    // Un pipeline (shader) pas encore compilé : Aurora sautait le dessin -> objet invisible à sa première
    // apparition. Ici on attend sa compilation (courte pause la toute première fois ; ensuite le cache
    // disque pipeline_cache.db / dawn_cache.db le rend immédiat). OPUC_ASYNC_PIPELINES=1 : ancien comportement.
    aurora_set_draws_blocking(getenv("OPUC_ASYNC_PIPELINES") == nullptr);
    set_game_window_icon();
    g_gfx = true;
    gfx_apply_video_settings();
    begin_frame();
}

// Appelé par le write-gather pipe pour chaque écriture hors display list
void gfx_fifo_write(const uint8_t* data, uint32_t len) {
    if (g_gfx && !g_in_dl) aurora_fifo_write(data, len);
}

bool gfx_in_display_list() { return g_in_dl != 0; }

HLE(GXBeginDisplayList) {
    __orig_ppc_GXBeginDisplayList(ctx, base);
    g_in_dl++;
}

HLE(GXEndDisplayList) {
    g_in_dl = 0;
    __orig_ppc_GXEndDisplayList(ctx, base);
}

// 21:9 natif : fonction de la caméra du jeu (UC1 0x8032FADC, UC2 0x8033D910) qui calcule ses deux
// projections ET ses plans de découpage (élimination des objets hors champ) à partir de l'angle de vue,
// du rapport largeur/hauteur de l'écran et d'un facteur de format (caméra +588). On élargit ce facteur
// le temps de l'appel : le jeu voit et dessine nativement un champ 21:9 (plus d'objets coupés aux bords).
HLE(CameraProjection) {
    const uint32_t cam = ctx.r[3];
    if (g_cam_aspect_k == 1.f || !cam) { __orig_ppc_CameraProjection(ctx, base); return; }
    const uint32_t raw = mem_r32(cam + 588);
    float f; memcpy(&f, &raw, 4);
    float w = f * g_cam_aspect_k; uint32_t wr; memcpy(&wr, &w, 4);
    mem_w32(cam + 588, wr);
    __orig_ppc_CameraProjection(ctx, base);
    if (mem_r32(cam + 588) == wr) mem_w32(cam + 588, raw);
}

// 21:9 : projection de texture « écran » (reflets de l'eau, chaleur du désert : copie de l'image
// projetée sur le décor). C_MTXLightPerspective(m, fovY, aspect, sS, sT, tS, tT) est appelée avec le
// format de l'écran (~1,717) : on l'élargit comme la caméra, sinon le reflet est étiré en largeur.
// Les autres appels (ombres, lumières : autre format) ne sont pas touchés.
HLE(MTXLightPerspective) {
    if (g_cam_aspect_k != 1.f && ctx.f[2].f > 1.6 && ctx.f[2].f < 1.85)
        ctx.f[2].f = ctx.ps1[2] = (double)(float)(ctx.f[2].f * g_cam_aspect_k);
    __orig_ppc_MTXLightPerspective(ctx, base);
}

// Capture de la fenêtre du processus en BMP (diagnostic : OPUC_SHOT=N -> une
// capture toutes les N images dans shots/)
static BOOL CALLBACK find_own_window(HWND h, LPARAM p) {
    DWORD pid;
    GetWindowThreadProcessId(h, &pid);
    if (pid == GetCurrentProcessId() && IsWindowVisible(h)) {
        *(HWND*)p = h;
        return FALSE;
    }
    return TRUE;
}

void capture_window(uint64_t frame) {
    HWND hwnd = nullptr;
    EnumWindows(find_own_window, (LPARAM)&hwnd);
    if (!hwnd) return;
    RECT rc;
    GetClientRect(hwnd, &rc);
    int w = rc.right, h = rc.bottom;
    if (w <= 0 || h <= 0) return;
    HDC wdc = GetDC(hwnd), mdc = CreateCompatibleDC(wdc);
    HBITMAP bmp = CreateCompatibleBitmap(wdc, w, h);
    HGDIOBJ old = SelectObject(mdc, bmp);
    PrintWindow(hwnd, mdc, PW_CLIENTONLY | 2 /* PW_RENDERFULLCONTENT */);
    BITMAPINFOHEADER bi{sizeof(bi), w, h, 1, 24, BI_RGB};
    int stride = (w * 3 + 3) & ~3;
    std::vector<uint8_t> px((size_t)stride * h);
    GetDIBits(mdc, bmp, 0, h, px.data(), (BITMAPINFO*)&bi, DIB_RGB_COLORS);
    SelectObject(mdc, old);
    DeleteObject(bmp);
    DeleteDC(mdc);
    ReleaseDC(hwnd, wdc);
    CreateDirectoryA("shots", nullptr);
    char name[64];
    snprintf(name, sizeof(name), "shots/image_%06llu.bmp", (unsigned long long)frame);
    if (FILE* f = fopen(name, "wb")) {
        BITMAPFILEHEADER fh{0x4D42, (DWORD)(sizeof(fh) + sizeof(bi) + px.size()), 0, 0, sizeof(fh) + sizeof(bi)};
        fwrite(&fh, sizeof(fh), 1, f);
        fwrite(&bi, sizeof(bi), 1, f);
        fwrite(px.data(), 1, px.size(), f);
        fclose(f);
    }
}

static const int g_shot_every = getenv("OPUC_SHOT") ? atoi(getenv("OPUC_SHOT")) : 0;

// Fin d'image côté jeu : on présente et on ouvre la suivante
// Résolution interne : le jeu compose en 640x480 logiques ; Aurora rend à
// 480*échelle lignes (0 = taille de la fenêtre). Appliqué entre deux images.
static int g_applied_height = -1;
void gfx_apply_video_settings() {
    if (!g_gfx) return;
    aurora_set_anisotropy((unsigned)g_settings.anisotropy);
    {
        const Settings& s = g_settings;
        if (s.postfx) {
            aurora_set_post_fx(s.fxaa, s.sharpen / 100.f, s.vibrance / 100.f * 0.6f, s.contrast / 100.f * 0.5f);
            aurora_set_post_fx_vignette(s.vignette / 100.f * 0.6f);
            aurora_set_post_fx_rays(s.rays / 100.f * 6.f);
        } else {
            aurora_set_post_fx(false, 0.f, 0.f, 0.f);
            aurora_set_post_fx_vignette(0.f);
            aurora_set_post_fx_rays(0.f);
        }
    }
    if (g_settings.render_height == g_applied_height) return;
    g_applied_height = g_settings.render_height;
    VISetFrameBufferScale(g_applied_height > 0 ? g_applied_height / 480.f : 0.f);
}

// Diagnostic des images lentes (OPUC_TRACE_SLOW) : durée de l'image découpée en temps
// d'attente, temps du jeu, fin/début d'image Aurora, et ce qui a changé (pipelines, textures, disque).
static void trace_slow(double endMs, double beginMs) {
    static const bool on = getenv("OPUC_TRACE_SLOW") != nullptr;
    static const bool prof = getenv("OPUC_PROFILE") != nullptr;
    if (!on && !prof) return;
    extern uint64_t g_dvd_reads;
    uint64_t events_idle_qpc();
    static LARGE_INTEGER freq{}, last{};
    static uint64_t lastIdle = 0, lastDvd = 0, lastCreated = 0, lastQueued = 0, lastDrain = 0;
    const uint64_t drain = aurora_opuc_drain_ns();
    if (!freq.QuadPart) QueryPerformanceFrequency(&freq);
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    const uint64_t idle = events_idle_qpc();
    const AuroraStats* st = aurora_get_stats();
    if (last.QuadPart) {
        const double ms = (now.QuadPart - last.QuadPart) * 1000.0 / freq.QuadPart;
        const double idleMs = (idle - lastIdle) * 1000.0 / freq.QuadPart;
        const double gxMs = (drain - lastDrain) / 1e6;
        extern std::atomic<bool> g_profile_slow_frame;
        g_profile_slow_frame.store(ms > 20.0, std::memory_order_relaxed);
        if (on && ms > 20.0)
            fprintf(stderr, "[lent] image %llu : %.1f ms (attente %.1f, jeu %.1f, traduction GX %.1f, fin image %.1f, début image %.1f) "
                            "pipelines +%u créés / %u en file, upload textures %u o, lectures disque +%llu\n",
                    (unsigned long long)g_frames, ms, idleMs, ms - idleMs - endMs - beginMs - gxMs, gxMs, endMs, beginMs,
                    st->createdPipelines - lastCreated, st->queuedPipelines, st->lastTextureUploadSize,
                    (unsigned long long)(g_dvd_reads - lastDvd));
    }
    last = now;
    lastIdle = idle;
    lastDvd = g_dvd_reads;
    lastCreated = st->createdPipelines;
    lastDrain = drain;
    lastQueued = st->queuedPipelines;
}

// Bilan de performance toutes les 300 images (~5 s) dans le journal : où passe le temps d'une image.
//   jeu     : code du jeu recompilé (logique, animations, préparation des dessins) -> processeur
//   GX      : traduction des commandes graphiques Wii vers Aurora                   -> processeur
//   rendu   : fin + début d'image Aurora (envoi à la carte graphique, présentation ; attend la carte
//             graphique quand elle est en retard)                                    -> carte graphique
//   libre   : attente du prochain balayage VI à 60 Hz (marge restante)
// Lit seulement des compteurs déjà tenus (horloge, temps d'attente, temps GX) : coût négligeable.
namespace perf {
static double lastT = 0, sumTotal = 0, sumIdle = 0, sumGx = 0, sumRender = 0, worst = 0;
static uint64_t lastIdle = 0, lastDrain = 0;
static int n = 0, slow = 0;
}
uint64_t events_idle_qpc();

// restart : nouvelle référence sans compter l'intervalle écoulé (sortie du menu F10)
static void perf_sample(double renderMs, bool restart) {
    using namespace perf;
    static LARGE_INTEGER f{};
    if (!f.QuadPart) QueryPerformanceFrequency(&f);
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    const double now = t.QuadPart * 1000.0 / f.QuadPart;
    const uint64_t idle = events_idle_qpc(), drain = aurora_opuc_drain_ns();
    if (lastT > 0 && !restart) {
        const double ms = now - lastT;
        sumTotal += ms;
        sumIdle += (idle - lastIdle) * 1000.0 / f.QuadPart;
        sumGx += (drain - lastDrain) / 1e6;
        sumRender += renderMs;
        worst = std::max(worst, ms);
        slow += ms > 25.0;
        n++;
    }
    lastT = now; lastIdle = idle; lastDrain = drain;
}

static void perf_print() {
    using namespace perf;
    if (n == 0) return;
    const double k = 1.0 / n, game = std::max(0.0, sumTotal - sumIdle - sumGx - sumRender);
    fprintf(stderr, "[perf] image %.1f ms en moyenne (pire %.0f ms, %d > 25 ms) : jeu %.1f, GX %.1f, rendu %.1f, libre %.1f ms\n",
            sumTotal * k, worst, slow, game * k, sumGx * k, sumRender * k, sumIdle * k);
    sumTotal = sumIdle = sumGx = sumRender = worst = 0;
    n = slow = 0;
}

static double qpc_ms() {
    static LARGE_INTEGER f{};
    if (!f.QuadPart) QueryPerformanceFrequency(&f);
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return t.QuadPart * 1000.0 / f.QuadPart;
}
static double g_last_begin_ms = 0;

void profiler_start_on_this_thread();

HLE(VIFlush) {
    if (static const bool tr = getenv("OPUC_TRACE_VIFLUSH") != nullptr; tr) {
        static int n = 0;
        if (n++ < 8) fprintf(stderr, "[gfx] VIFlush appelé depuis %08X%c", ctx.lr, 10);
    }
    __orig_ppc_VIFlush(ctx, base);
    if (!g_gfx) return;
    profiler_start_on_this_thread();
    const double t0 = qpc_ms();
    const uint64_t drain0 = aurora_opuc_drain_ns();
    if (g_frame) aurora_end_frame();
    const double endMs = qpc_ms() - t0;
    const double endGxMs = (aurora_opuc_drain_ns() - drain0) / 1e6;  // traduction GX faite dans la fin d'image
    trace_slow(endMs, g_last_begin_ms);
    perf_sample(std::max(0.0, endMs - endGxMs) + g_last_begin_ms, false);
    gfx_apply_video_settings();
    g_frames++;
    if (g_shot_every > 0 && g_frames % g_shot_every == 0) capture_window(g_frames);
    if (g_frames % 300 == 1) {
        extern uint64_t g_wgp_bytes;
        const uint64_t* st = aurora_opuc_stats();
        fprintf(stderr, "[gfx] image %llu (%llu octets GX, copies écran %llu, copies texture %llu, dessins %llu, DL %llu)\n",
                (unsigned long long)g_frames, (unsigned long long)g_wgp_bytes, (unsigned long long)st[0],
                (unsigned long long)st[1], (unsigned long long)st[2], (unsigned long long)st[3]);
        const AuroraWindowSize ws = aurora_get_window_size();
        fprintf(stderr, "[gfx] rendu %ux%u, fenêtre %ux%u, %.0f i/s\n", ws.fb_width, ws.fb_height,
                ws.native_fb_width, ws.native_fb_height, aurora_get_fps());
        perf_print();
    }
    {
        const double tb = qpc_ms();
        begin_frame();
        g_last_begin_ms = qpc_ms() - tb;
    }

    // Menu F10 ouvert : le jeu est suspendu ici (temps invité figé) ; on continue
    // de présenter la dernière image avec le menu par-dessus.
    if (menu_is_open()) {
        timebase_set_paused(true);
        aurora_postfx_hold(true);  // garde l'image et la profondeur de la scène pendant le menu
        while (menu_is_open()) {
            if (g_frame) aurora_end_frame();
            gfx_apply_video_settings();
            Sleep(15);
            begin_frame();
        }
        aurora_postfx_hold(false);
        timebase_set_paused(false);
        perf_sample(0, true);
    }
}
