#include <cstdarg>
// Threads de l'OS Wii sur des fibres Win32.
//
// Le scheduler du SDK (SelectThread) reste du code recompilé : il fait
//   if (OSSaveContext(&cur->context)) return;  ...  OSLoadContext(&next->context);
// On remplace seulement les primitives de contexte :
//  - OSSaveContext(c) associe c à la fibre hôte courante (et renvoie 0) ;
//  - OSLoadContext(c) bascule vers la fibre associée à c, ou en crée une
//    nouvelle si c décrit un thread qui n'a jamais tourné (OSInitContext).
// Quand une fibre est reprise, son OSLoadContext retourne simplement :
// SelectThread remonte alors normalement, avec ses propres registres.
#include <windows.h>

#include <cstdio>
#include <unordered_map>

#include "hle.h"

struct GuestFiber {
    LPVOID fiber = nullptr;
    PPCContext ctx{};
    PPCContext* ctxp = &ctx;  // la fibre principale utilise le contexte de main()
    PPCCallStack cs{};
    uint32_t guest_ctx = 0;  // OSContext de départ
    uint32_t entry_pc = 0;
    bool is_main = false;
};

static std::unordered_map<uint32_t, GuestFiber*> g_bound;  // OSContext -> fibre
#include <vector>
static std::vector<GuestFiber*> g_all;  // toutes les fibres (diagnostic)
static GuestFiber g_main_fiber;
static GuestFiber* g_cur = nullptr;
extern PPCCallStack* g_cs;

// Offsets OSContext
enum : uint32_t {
    CTX_GPR = 0x000, CTX_CR = 0x080, CTX_LR = 0x084, CTX_CTR = 0x088, CTX_XER = 0x08C,
    CTX_FPR = 0x090, CTX_FPSCR = 0x194, CTX_SRR0 = 0x198, CTX_SRR1 = 0x19C,
    CTX_STATE = 0x1A2, CTX_GQR = 0x1A4, CTX_PSF = 0x1C8,
};

void threads_init(PPCContext* main_ctx) {
    g_main_fiber.fiber = ConvertThreadToFiber(nullptr);
    g_main_fiber.is_main = true;
    g_main_fiber.ctxp = main_ctx;
    g_cur = &g_main_fiber;
    g_cs = &g_main_fiber.cs;
    g_all.push_back(&g_main_fiber);
}

const char* sym_name(uint32_t addr);
// écriture directe (sans le verrou du CRT : utilisable quand le jeu est bloqué)
void raw_err(const char* fmt, ...) {
    char b[512];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(b, sizeof b, fmt, ap);
    va_end(ap);
    DWORD w;
    if (n > 0) WriteFile(GetStdHandle(STD_ERROR_HANDLE), b, (DWORD)(n < (int)sizeof b ? n : (int)sizeof b - 1), &w, nullptr);
}

void threads_dump() {
    // threads invités (file __OSActiveThreadQueue à 0x800000DC) : état, file d'attente, pile
    {
        const uint32_t tp = game_addr("INTERRUPT_TABLE_PTR"), tab = mem_r32(tp);
        uint64_t vi_count();
        raw_err("  table d'interruptions [%08X] = %08X, VI -> %08X, retraces délivrés %llu%c", tp, tab,
                tab ? mem_r32(tab + 24 * 4) : 0, (unsigned long long)vi_count(), 10);
        extern uint64_t g_probe[5];
        raw_err("  sondes : %llu %llu %llu %llu%c", (unsigned long long)g_probe[1], (unsigned long long)g_probe[2],
                (unsigned long long)g_probe[3], (unsigned long long)g_probe[4], 10);
        if (const char* w = getenv("OPUC_DUMP_WORD")) raw_err("  [%s] = %08X%c", w, mem_r32(strtoul(w, nullptr, 16)), 10);
    }
    raw_err("  threads invités :%c", 10);
    int guard = 0;
    for (uint32_t t = mem_r32(0x800000DC); t && guard < 32; t = mem_r32(t + 0x2FC), guard++) {
        raw_err("    thread %08X état %u prio %d file %08X srr0 %08X lr %08X :", t, mem_r32(t + 0x2C8) >> 16,
                (int)mem_r32(t + 0x2D0), mem_r32(t + 0x2DC), mem_r32(t + 0x198), mem_r32(t + 0x84));
        uint32_t sp = mem_r32(t + 4);
        for (int k = 0; k < 10; k++) {
            if (sp < 0x80000000u || sp >= 0x81800000u) break;
            sp = mem_r32(sp);
            if (sp < 0x80000000u || sp >= 0x81800000u) break;
            uint32_t lr = mem_r32(sp + 4);
            raw_err(" %08X", lr);
        }
        raw_err("%c", 10);
    }
    for (GuestFiber* f : g_all) {
        int d = f->cs.depth < 1024 ? f->cs.depth : 1024;
        raw_err("  fibre %p%s (entrée %08X, profondeur %d)\n", (void*)f, f == g_cur ? " [courante]" : "",
                f->entry_pc, f->cs.depth);
        for (int i = d - 1; i >= 0 && i >= d - 8; i--)
            fprintf(stderr, "      0x%08X %s\n", f->cs.addr[i], sym_name(f->cs.addr[i]));
    }
}

static void switch_to(GuestFiber* f) {
    if (f == g_cur) return;
    g_cur = f;
    g_cs = &f->cs;
    SwitchToFiber(f->fiber);
    // repris : g_cur/g_cs ont été remis à jour par celui qui nous a rappelés
}

static void WINAPI fiber_main(void* param) {
    GuestFiber* f = (GuestFiber*)param;
    PPCContext& ctx = f->ctx;
    uint32_t pc = f->entry_pc;
    for (;;) {
        PPCFunc* fn = ppc_lookup(pc);
        if (!fn) {
            fprintf(stderr, "[thread] fibre %08X : pas de code à 0x%08X\n", f->guest_ctx, pc);
            dump_callstack();
            exit(5);
        }
        fn(ctx, g_base);
        // retour du point d'entrée : on « retourne » vers LR (OSExitThread)
        pc = ctx.lr;
    }
}

static GuestFiber* create_fiber(uint32_t c) {
    GuestFiber* f = new GuestFiber;
    f->guest_ctx = c;
    PPCContext& x = f->ctx;
    for (int i = 0; i < 32; i++) {
        x.r[i] = mem_r32(c + CTX_GPR + i * 4);
        uint64_t hi = mem_r32(c + CTX_FPR + i * 8), lo = mem_r32(c + CTX_FPR + i * 8 + 4);
        x.f[i].u = (hi << 32) | lo;
        uint64_t phi = mem_r32(c + CTX_PSF + i * 8), plo = mem_r32(c + CTX_PSF + i * 8 + 4);
        uint64_t pu = (phi << 32) | plo;
        memcpy(&x.ps1[i], &pu, 8);
    }
    ppc_set_cr(x, mem_r32(c + CTX_CR), 0xFF);
    x.lr = mem_r32(c + CTX_LR);
    x.ctr = mem_r32(c + CTX_CTR);
    ppc_set_xer(x, mem_r32(c + CTX_XER));
    f->entry_pc = mem_r32(c + CTX_SRR0);
    x.fpscr = mem_r32(c + CTX_FPSCR);
    x.msr = mem_r32(c + CTX_SRR1);
    for (int i = 0; i < 8; i++) x.gqr[i] = mem_r32(c + CTX_GQR + i * 4);
    // les autres SPR (HID…) sont hérités du thread courant
    memcpy(x.spr, g_cur->ctxp->spr, sizeof(x.spr));
    f->fiber = CreateFiber(256 * 1024 * 1024 / 64 /* 4 Mio de pile hôte */, fiber_main, f);
    g_all.push_back(f);
    if (!f->fiber) {
        fprintf(stderr, "[thread] CreateFiber a échoué\n");
        exit(5);
    }
    fprintf(stderr, "[thread] nouveau thread : contexte %08X, entrée %08X, pile %08X\n", c,
            mem_r32(c + CTX_SRR0), x.r[1]);
    return f;
}

// ---- API pour les autres mécanismes de coroutines (ALFiber) ---------------------
GuestFiber* threads_current() { return g_cur; }
void threads_switch(GuestFiber* f) { switch_to(f); }
GuestFiber* threads_spawn(const PPCContext& init, uint32_t pc) {
    GuestFiber* f = new GuestFiber;
    f->ctx = init;
    memcpy(f->ctx.spr, g_cur->ctxp->spr, sizeof(f->ctx.spr));
    f->ctx.msr = g_cur->ctxp->msr;
    f->entry_pc = pc;
    f->fiber = CreateFiber(4 * 1024 * 1024, fiber_main, f);
    g_all.push_back(f);
    if (!f->fiber) { fprintf(stderr, "[thread] CreateFiber a échoué\n"); exit(5); }
    return f;
}
void threads_destroy(GuestFiber* f) {
    if (f == g_cur || f->is_main) return;
    for (auto it = g_bound.begin(); it != g_bound.end();)
        it = it->second == f ? g_bound.erase(it) : std::next(it);
    DeleteFiber(f->fiber);
    g_all.erase(std::remove(g_all.begin(), g_all.end(), f), g_all.end());
    delete f;
}

// OSSaveContext : sauvegarde mémoire (code d'origine) + association à la fibre courante
HLE(OSSaveContext) {
    uint32_t c = ctx.r[3];
    __orig_ppc_OSSaveContext(ctx, base);
    g_bound[c] = g_cur;
    ctx.r[3] = 0;
}

void threads_bind_current(uint32_t c) { g_bound[c] = g_cur; }

[[noreturn]] void events_context_return();
HLE(OSLoadContext) {
    uint32_t c = ctx.r[3];
    auto it = g_bound.find(c);
    GuestFiber* f;
    if (it != g_bound.end()) {
        f = it->second;
        if (f == g_cur) {
            // retour d'exception vers le contexte interrompu
            if (events_delivering()) events_context_return();
            return;
        }
    } else {
        f = create_fiber(c);
        g_bound[c] = f;
    }
    switch_to(f);
}

// OSInitContext : le contexte décrit désormais un nouveau thread
HLE(OSInitContext) {
    uint32_t c = ctx.r[3];
    __orig_ppc_OSInitContext(ctx, base);
    auto it = g_bound.find(c);
    if (it != g_bound.end()) {
        GuestFiber* old = it->second;
        g_bound.erase(it);
        bool still_used = old == g_cur;
        for (auto& kv : g_bound) still_used |= kv.second == old;
        if (!still_used && !old->is_main) {
            DeleteFiber(old->fiber);
            g_all.erase(std::remove(g_all.begin(), g_all.end(), old), g_all.end());
            delete old;
        }
    }
}
