// Caméra au stick droit (option « Caméra au stick droit », menu F10 > Manette).
//
// Le jeu n'a pas de commande de caméra : elle suit le personnage, Z la replace derrière lui
// ou verrouille l'ennemi ciblé. Sa mise à jour (fn_804BB90C, une fois par image, r3 = objet du
// mode de caméra courant) lit son orientation dans l'objet de la caméra de vue, par deux
// pointeurs de l'objet du mode :
//   this+0x34 -> caméra+0x4B0 : inclinaison, angle 16 bits (65536 = un tour) dans un mot de 32 bits
//   this+0x38 -> caméra+0x4B4 : angle horizontal autour du personnage, idem
// L'angle horizontal ne bouge que si le jeu le change (pas de côté, Z) : on y ajoute le stick
// droit avant chaque mise à jour, et le jeu garde la nouvelle orientation.
//
// Pas de rotation quand le jeu pilote lui-même la caméra :
//   caméra+0x370 : compteur du recentrage après un appui sur Z sans cible (0 = aucun en cours)
//   ennemi verrouillé : aucun champ trouvé n'en garde l'état (caméra, mode, joueur, personnage ;
//     caméra+0x330/0x334 = modes courant/précédent, sans rapport). Le verrouillage, le
//     déverrouillage et la mort de l'ennemi verrouillé passent tous par la même transition de
//     la caméra (caméra+0x3D0 passe à 1 pendant 32 images). Suivi ici : une transition qui suit
//     de près un appui sur Z inverse l'état, une transition sans Z (ennemi battu) déverrouille,
//     comme la perte de la cible du personnage (personnage+0x4C = 0) ou un changement de caméra.
// Le stick droit reste l'inclinaison de la Wiimote pendant la pêche (input.cpp).
#include "hle.h"
#include "settings.h"

#include <atomic>
#include <cmath>
#include <cstdint>

static std::atomic<float> g_cam_x{0.f}, g_cam_y{0.f};
static std::atomic<uint64_t> g_z_frame{0};  // image (lectures KPAD) du dernier appui sur Z en jeu
static std::atomic<uint64_t> g_frame{0};

// stick droit du joueur 1 (-1..1), déjà filtré par input.cpp (0 si la caméra ne doit pas bouger) ;
// frame : compteur de lectures de la manette, z_pressed : Z vient d'être enfoncé en jeu
void camera_stick_set(float x, float y, uint64_t frame, bool z_pressed) {
    g_cam_x.store(x, std::memory_order_relaxed);
    g_cam_y.store(y, std::memory_order_relaxed);
    g_frame.store(frame, std::memory_order_relaxed);
    if (z_pressed) g_z_frame.store(frame, std::memory_order_relaxed);
}

uint32_t input_player_ctrl();

static bool guest_ptr(uint32_t p) { return (p >= 0x80000000u && p < 0x81800000u) || (p >= 0x90000000u && p < 0x94000000u); }

static constexpr float kYawSpeed = 2.5f * 65536.f / 360.f;    // unités d'angle par image, stick à fond (150°/s)
static constexpr float kPitchSpeed = 1.2f * 65536.f / 360.f;  // 72°/s
static constexpr int kPitchMin = -45 * 65536 / 360;           // caméra au-dessus du personnage (vue plongeante)
static constexpr int kPitchMax = 15 * 65536 / 360;            // caméra plus basse (vue vers le haut)
static constexpr uint64_t kZWindow = 45;                      // images entre l'appui sur Z et la transition (~0,3 s vu)

// courbe : plus fin au centre, pleine vitesse au bord
static float curve(float v) { return v * (0.35f + 0.65f * std::fabs(v)); }

// État du verrouillage, suivi à chaque mise à jour de la caméra
static bool lock_track(uint32_t cam) {
    static uint32_t last_cam = 0, prev_trans = 0;
    static bool locked = false;
    if (cam != last_cam) { last_cam = cam; locked = false; prev_trans = mem_r32(cam + 0x3D0); }
    const uint32_t trans = mem_r32(cam + 0x3D0);
    if (trans && !prev_trans) {
        const uint64_t f = g_frame.load(std::memory_order_relaxed), z = g_z_frame.load(std::memory_order_relaxed);
        const bool after_z = z && f >= z && f - z <= kZWindow;
        locked = after_z ? !locked : false;
        if (g_settings.cam_stick)
            fprintf(stderr, "[caméra] %s\n", locked ? "ennemi verrouillé" : after_z ? "déverrouillé (Z)" : "déverrouillé (transition sans Z)");
    }
    prev_trans = trans;
    if (locked) {  // cible du personnage perdue (ennemi battu) : plus de verrouillage possible
        const uint32_t pc = input_player_ctrl();
        const uint32_t ch = guest_ptr(pc) ? mem_r32(pc + 136) : 0;
        if (guest_ptr(ch) && mem_r32(ch + 0x4C) == 0) {
            locked = false;
            if (g_settings.cam_stick) fprintf(stderr, "[caméra] déverrouillé (plus de cible)\n");
        }
    }
    return locked;
}

HLE(CameraUpdate) {
    const float sx = g_cam_x.load(std::memory_order_relaxed), sy = g_cam_y.load(std::memory_order_relaxed);
    const uint32_t th = ctx.r[3];
    const uint32_t pitchp = guest_ptr(th) ? mem_r32(th + 0x34) : 0, yawp = guest_ptr(th) ? mem_r32(th + 0x38) : 0;
    if (guest_ptr(yawp) && pitchp + 4 == yawp) {
        const uint32_t cam = yawp - 0x4B4;
        const bool locked = lock_track(cam);
        if ((sx != 0.f || sy != 0.f) && g_settings.cam_stick && !locked && mem_r32(cam + 0x370) == 0) {
            if (sx != 0.f) {
                const int d = -(int)std::lround(curve(sx) * kYawSpeed);  // angle croissant = caméra vers sa droite
                mem_w32(yawp, (uint32_t)((mem_r32(yawp) + (uint32_t)d) & 0xFFFFu));
            }
            if (sy != 0.f) {
                int p = (int16_t)(uint16_t)mem_r32(pitchp);
                p += (int)std::lround(curve(sy) * kPitchSpeed);
                p = std::clamp(p, kPitchMin, kPitchMax);
                mem_w32(pitchp, (uint32_t)(int32_t)p);
            }
        }
    }
    __orig_ppc_CameraUpdate(ctx, base);
}
