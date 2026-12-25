// Coroutines du moteur Ganbarion (ALFiber / ALFiberGC) sur fibres hôtes.
//
// Le moteur fait tourner toutes ses coroutines sur une même zone de pile
// invitée, dont il recopie le contenu à chaque reprise / suspension
// (ALFiber::Resume, 0x80342124). La bascule elle-même (0x803DFC98) est
// symétrique : elle empile les registres (cadre de 0x1A0 octets), échange r1
// avec la variable globale SWAP_SP, dépile ceux de l'autre côté et saute à
// son LR. Ici :
//   - chaque coroutine (objet ALFiber, courant dans CUR_FIBER) a une fibre hôte ;
//   - reprise : on bascule vers cette fibre (créée depuis le cadre initial
//     écrit par le moteur si elle n'existe pas encore) ;
//   - suspension : on revient vers la fibre qui l'a reprise.
// La recopie de pile du moteur est conservée : la mémoire invitée reste exacte.
#include <unordered_map>

#include "hle.h"
#include "events.h"

struct GuestFiber;
GuestFiber* threads_current();
void threads_switch(GuestFiber* f);
GuestFiber* threads_spawn(const PPCContext& init, uint32_t pc);
void threads_destroy(GuestFiber* f);

static const uint32_t SWAP_SP = game_addr("SWAP_SP");      // pile de l'autre côté
static const uint32_t CUR_FIBER = game_addr("CUR_FIBER");  // objet ALFiber courant
static constexpr uint32_t FRAME = 0x1A0;

struct ALF {
    GuestFiber* host = nullptr;
    GuestFiber* resumer = nullptr;
    uint32_t parked_sp = 0;  // valeur de SWAP_SP laissée à la suspension
};
static std::unordered_map<uint32_t, ALF> g_alf;                  // objet -> état
static std::unordered_map<GuestFiber*, uint32_t> g_host_to_obj;  // fibre hôte -> objet

static uint64_t ld64(uint32_t a) { return ((uint64_t)mem_r32(a) << 32) | mem_r32(a + 4); }

// Contexte initial d'une coroutine à partir du cadre de bascule à `sp`
static PPCContext frame_to_ctx(uint32_t sp, uint32_t& pc) {
    PPCContext x{};
    x.r[3] = mem_r32(sp + 0x0);
    x.r[4] = mem_r32(sp + 0x4);
    pc = mem_r32(sp + 0x8);
    x.ctr = pc;
    x.lr = mem_r32(sp + 0xC);
    ppc_set_cr(x, mem_r32(sp + 0x10), 0xFF);
    ppc_set_xer(x, mem_r32(sp + 0x14));
    for (int r = 11; r <= 31; r++) x.r[r] = mem_r32(sp + 0x18 + (r - 11) * 4);
    x.r[0] = mem_r32(sp + 0x6C);
    for (int i = 14; i <= 31; i++) {
        uint32_t o = sp + 0x70 + (i - 14) * 0x10;
        x.f[i].u = ld64(o);
        // ps1 sauvegardé par psq_st (qr0 = flottants non quantifiés)
        float f1;
        uint32_t v = mem_r32(o + 0xC);
        memcpy(&f1, &v, 4);
        x.ps1[i] = f1;
    }
    x.r[2] = mem_r32(sp + 0x190);
    x.fpscr = mem_r32(sp + 0x19C);
    x.r[1] = sp + FRAME;
    for (int i = 0; i < 8; i++) x.gqr[i] = 0;
    return x;
}

HLE(ALFiberSwitch) {
    // point de livraison des interruptions : les boucles d'attente du moteur
    // (chargements…) basculent entre coroutines sans réactiver les interruptions
    events_pump(ctx, false);
    GuestFiber* me = threads_current();
    uint32_t my_sp = ctx.r[1] - FRAME;
    uint32_t other_sp = mem_r32(SWAP_SP);
    uint32_t cur_obj = mem_r32(CUR_FIBER);
    mem_w32(SWAP_SP, my_sp);

    auto mine = g_host_to_obj.find(me);
    if (mine != g_host_to_obj.end() && mine->second == cur_obj) {
        // suspension : retour vers celui qui nous a repris
        ALF& a = g_alf[cur_obj];
        a.parked_sp = my_sp;
        threads_switch(a.resumer);
        return;  // repris plus tard par une nouvelle bascule
    }

    // reprise de la coroutine cur_obj, dont l'image est à other_sp
    ALF& a = g_alf[cur_obj];
    if (a.host && a.parked_sp != other_sp) {
        // l'objet a été réinitialisé (nouvelle coroutine à la même adresse)
        g_host_to_obj.erase(a.host);
        threads_destroy(a.host);
        a.host = nullptr;
    }
    if (!a.host) {
        uint32_t pc;
        PPCContext init = frame_to_ctx(other_sp, pc);
        for (int i = 0; i < 8; i++) init.gqr[i] = ctx.gqr[i];
        a.host = threads_spawn(init, pc);
        g_host_to_obj[a.host] = cur_obj;
    }
    a.resumer = me;
    threads_switch(a.host);
    // la coroutine s'est suspendue : SWAP_SP contient sa pile, le moteur
    // reprend après l'appel de bascule (0x80342180) et recopie l'image.
}
