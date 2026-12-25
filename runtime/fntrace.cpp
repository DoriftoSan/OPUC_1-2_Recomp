// Trace différentielle des fonctions invitées (diagnostic, OPUC_TRACE_FN=1).
// F8 : 1er appui = enregistre les fonctions appelées « au repos » (référence),
//      2e appui  = enregistre pendant l'action à étudier,
//      3e appui  = arrête et écrit dans opuc_fntrace.txt les fonctions appelées pendant
//                  l'action mais jamais pendant la référence.
#include <windows.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "ppc_context.h"

static constexpr size_t kBits = 0x200000;  // une entrée par mot de code (8 Mo)
static uint8_t g_ref[kBits / 8], g_act[kBits / 8];
uint8_t* g_fn_trace = nullptr;
// fréquence : bitmap de l'image en cours, replié à chaque lecture de manette dans le
// nombre d'images où chaque fonction a tourné (référence / action)
static uint8_t g_frame[kBits / 8];
static uint16_t g_cnt[2][kBits];
static uint32_t g_frames[2];

static void fold(int ph) {
    uint8_t* dst = ph == 1 ? g_ref : g_act;
    g_frames[ph - 1]++;
    for (size_t b = 0; b < kBits / 8; b++) {
        const uint8_t v = g_frame[b];
        if (!v) continue;
        dst[b] |= v;
        for (int k = 0; k < 8; k++)
            if (v & (1u << k)) g_cnt[ph - 1][b * 8 + k]++;
        g_frame[b] = 0;
    }
}

static const char* fn_name(uint32_t addr) {
    for (const PPCFuncMapping* m = g_ppc_funcs; m->fn; m++)
        if (m->addr == addr) return m->name;
    return "?";
}

void fntrace_poll() {
    static const bool enabled = getenv("OPUC_TRACE_FN") != nullptr;
    if (!enabled) return;
    static bool prev = false;
    static int phase = 0;
    if (phase) fold(phase);
    const bool down = (GetAsyncKeyState(VK_F8) & 0x8000) != 0;
    const bool pressed = down && !prev;
    prev = down;
    if (!pressed) return;
    phase = (phase + 1) % 3;
    MessageBeep(MB_OK);
    if (phase == 1) {
        memset(g_ref, 0, sizeof g_ref);
        memset(g_frame, 0, sizeof g_frame);
        memset(g_cnt, 0, sizeof g_cnt);
        g_frames[0] = g_frames[1] = 0;
        g_fn_trace = g_frame;
        fprintf(stderr, "[fntrace] référence : reste immobile puis F8\n");
    } else if (phase == 2) {
        memset(g_act, 0, sizeof g_act);
        g_fn_trace = g_frame;
        fprintf(stderr, "[fntrace] action : fais l'action puis F8\n");
    } else {
        g_fn_trace = nullptr;
        FILE* f = fopen("opuc_fntrace.txt", "w");
        int n = 0;
        for (uint32_t i = 0; i < kBits; i++) {
            const uint8_t m = (uint8_t)(1u << (i & 7));
            if ((g_act[i >> 3] & m) && !(g_ref[i >> 3] & m)) {
                const uint32_t addr = 0x80000000u | (i << 2);
                if (f) fprintf(f, "%08X %s\n", addr, fn_name(addr));
                n++;
            }
        }
        if (f) fclose(f);
        // ensembles complets (référence et action) pour recoupements
        if (FILE* g = fopen("opuc_fntrace_all.txt", "w")) {
            for (uint32_t i = 0; i < kBits; i++) {
                const uint8_t m = (uint8_t)(1u << (i & 7));
                const bool r = g_ref[i >> 3] & m, a = g_act[i >> 3] & m;
                if (r || a) fprintf(g, "%08X %c%c\n", 0x80000000u | (i << 2), r ? 'R' : '-', a ? 'A' : '-');
            }
            fclose(g);
        }
        // fonctions qui tournent presque à chaque image d'une phase et jamais dans l'autre
        if (FILE* g = fopen("opuc_fntrace_freq.txt", "w")) {
            fprintf(g, "# images : reference %u, action %u\n", g_frames[0], g_frames[1]);
            for (uint32_t i = 0; i < kBits; i++) {
                const uint32_t r = g_cnt[0][i], a = g_cnt[1][i];
                if (a * 10 >= g_frames[1] * 7 || r * 10 >= g_frames[0] * 7)
                    fprintf(g, "%08X ref %u act %u\n", 0x80000000u | (i << 2), r, a);
            }
            fclose(g);
        }
        fprintf(stderr, "[fntrace] %d fonctions nouvelles -> opuc_fntrace.txt\n", n);
    }
}

// Compteurs de passage (crochets probe1..4 de config/<ID>/hooks.txt, diagnostic)
uint64_t g_probe[5];
PPC_FUNC(ppc_hook_probe1) { g_probe[1]++; }
PPC_FUNC(ppc_hook_probe2) { g_probe[2]++; }
PPC_FUNC(ppc_hook_probe3) { g_probe[3]++; }
PPC_FUNC(ppc_hook_probe4) { g_probe[4]++; }
