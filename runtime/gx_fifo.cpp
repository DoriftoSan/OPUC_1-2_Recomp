// Write-gather pipe GX : les écritures du CPU vers 0xCC008000 sont regroupées
// par blocs de 32 octets et recopiées à l'adresse pointée par le pointeur
// d'écriture de la FIFO CPU (registres PI 0xCC00300C/10/14), comme le matériel.
// Cela fait fonctionner les display lists (GXBeginDisplayList/GXEndDisplayList)
// et la FIFO principale ; un futur moteur de rendu lira les commandes ici.
#include <windows.h>

#include <cstdio>

#include "hle.h"

static constexpr uint32_t PI_FIFO_BASE = 0xCC00300Cu;
static constexpr uint32_t PI_FIFO_END = 0xCC003010u;
static constexpr uint32_t PI_FIFO_WP = 0xCC003014u;
static constexpr uint32_t WRAP_BIT = 0x20000000u;

static uint8_t g_buf[32];
static int g_n = 0;
uint64_t g_wgp_bytes = 0;

static void wgp_flush_block() {
    uint32_t base = mem_r32(PI_FIFO_BASE) & 0x1FFFFFE0u;
    uint32_t end = mem_r32(PI_FIFO_END) & 0x1FFFFFFFu;
    uint32_t wpr = mem_r32(PI_FIFO_WP);
    uint32_t wp = wpr & 0x1FFFFFE0u;
    uint32_t wrap = wpr & WRAP_BIT;
    if (base && wp) memcpy(g_base + (0x80000000u | wp), g_buf, 32);
    wp += 32;
    if (end && wp > end) {
        wp = base;
        wrap ^= WRAP_BIT;
    }
    mem_w32(PI_FIFO_WP, wp | wrap);
    g_n = 0;
}

void gfx_fifo_write(const uint8_t* data, uint32_t len);

void wgp_put(uint64_t v, int size) {
    uint8_t be[8];
    for (int i = 0; i < size; i++) be[i] = (uint8_t)(v >> ((size - 1 - i) * 8));
    if (g_n + size < 32) {  // cas courant : pas de bloc complet
        for (int i = 0; i < size; i++) g_buf[g_n + i] = be[i];  // pas d'appel à memcpy
        g_n += size;
    } else {
        for (int i = 0; i < size; i++) {
            g_buf[g_n++] = be[i];
            if (g_n == 32) wgp_flush_block();
        }
    }
    gfx_fifo_write(be, size);  // vers le moteur de rendu (hors display list)
    g_wgp_bytes += size;
}

// Les écritures non interceptées par le recompilateur (base dynamique,
// indexée…) touchent la page factice : on la protège pour les repérer.
void gx_fifo_init() {
    DWORD old;
    VirtualProtect(g_base + 0xCC008000u, 4096, PAGE_READONLY, &old);
}

// Appelé par le gestionnaire d'exceptions sur une écriture dans la page
bool gx_fifo_stray_write(uint8_t* p) {
    if (p < g_base + 0xCC008000u || p >= g_base + 0xCC009000u) return false;
    fprintf(stderr, "[gx] écriture non interceptée dans le write-gather pipe (perdue)\n");
    dump_callstack();
    DWORD old;
    VirtualProtect(g_base + 0xCC008000u, 4096, PAGE_READWRITE, &old);
    return true;
}
