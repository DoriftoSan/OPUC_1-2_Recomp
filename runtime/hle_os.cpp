// Remplacements HLE de l'OS (journalisation, audio, boucle d'inactivité…).
#include <windows.h>

#include <algorithm>
#include <cstdarg>
#include <cstdlib>

#include "hle.h"

// ---- printf invité ------------------------------------------------------------
struct ArgSource {
    PPCContext& ctx;
    // mode registres
    int gpr, fpr;
    uint32_t overflow;
    // mode va_list
    uint32_t va = 0;

    uint32_t next_int() {
        if (va) {
            uint8_t g = g_base[va];
            if (g < 8) {
                g_base[va] = g + 1;
                return mem_r32(mem_r32(va + 8) + g * 4);
            }
            uint32_t a = mem_r32(va + 4);
            mem_w32(va + 4, a + 4);
            return mem_r32(a);
        }
        if (gpr <= 10) return ctx.r[gpr++];
        uint32_t v = mem_r32(overflow);
        overflow += 4;
        return v;
    }
    uint64_t next_ll() {
        if (va) {
            uint8_t g = g_base[va];
            if (g & 1) g++;
            if (g < 7) {
                g_base[va] = g + 2;
                uint32_t rs = mem_r32(va + 8);
                return ((uint64_t)mem_r32(rs + g * 4) << 32) | mem_r32(rs + g * 4 + 4);
            }
            g_base[va] = 8;
            uint32_t a = (mem_r32(va + 4) + 7) & ~7u;
            mem_w32(va + 4, a + 8);
            return ((uint64_t)mem_r32(a) << 32) | mem_r32(a + 4);
        }
        if (!(gpr & 1)) gpr++;
        if (gpr < 10) {
            uint64_t v = ((uint64_t)ctx.r[gpr] << 32) | ctx.r[gpr + 1];
            gpr += 2;
            return v;
        }
        overflow = (overflow + 7) & ~7u;
        uint64_t v = ((uint64_t)mem_r32(overflow) << 32) | mem_r32(overflow + 4);
        overflow += 8;
        return v;
    }
    double next_double() {
        if (va) {
            uint8_t f = g_base[va + 1];
            uint64_t u;
            if (f < 8) {
                g_base[va + 1] = f + 1;
                uint32_t a = mem_r32(va + 8) + 32 + f * 8;
                u = ((uint64_t)mem_r32(a) << 32) | mem_r32(a + 4);
            } else {
                uint32_t a = (mem_r32(va + 4) + 7) & ~7u;
                mem_w32(va + 4, a + 8);
                u = ((uint64_t)mem_r32(a) << 32) | mem_r32(a + 4);
            }
            double d;
            memcpy(&d, &u, 8);
            return d;
        }
        if (fpr <= 8) return ctx.f[fpr++].f;
        overflow = (overflow + 7) & ~7u;
        uint64_t u = ((uint64_t)mem_r32(overflow) << 32) | mem_r32(overflow + 4);
        overflow += 8;
        double d;
        memcpy(&d, &u, 8);
        return d;
    }
};

static std::string format_impl(uint32_t fmt, ArgSource& a) {
    std::string out;
    const char* p = mem_str(fmt);
    char spec[32], buf[512];
    while (*p) {
        if (*p != '%') { out += *p++; continue; }
        const char* s = p++;
        if (*p == '%') { out += '%'; p++; continue; }
        while (*p && strchr("-+ #0", *p)) p++;
        if (*p == '*') { p++; } else while (*p >= '0' && *p <= '9') p++;
        if (*p == '.') { p++; if (*p == '*') p++; else while (*p >= '0' && *p <= '9') p++; }
        int longs = 0;
        while (*p && strchr("hlLqjzt", *p)) { if (*p == 'l' || *p == 'q' || *p == 'L') longs++; p++; }
        char conv = *p ? *p++ : 0;
        size_t n = (size_t)(p - s);
        if (n >= sizeof(spec)) n = sizeof(spec) - 1;
        // spec sans modificateur de longueur
        std::string sp;
        for (size_t i = 0; i < n - 1; i++)
            if (!strchr("hlLqjzt", s[i])) sp += s[i];
        sp += conv;
        if (sp.find('*') != std::string::npos) {  // largeur dynamique : on l'ignore
            a.next_int();
            sp.erase(std::remove(sp.begin(), sp.end(), '*'), sp.end());
        }
        switch (conv) {
        case 'd': case 'i': case 'u': case 'x': case 'X': case 'o': case 'c':
            if (longs >= 2) {
                sp.insert(sp.size() - 1, "ll");
                snprintf(buf, sizeof buf, sp.c_str(), (long long)a.next_ll());
            } else if (conv == 'd' || conv == 'i') {
                snprintf(buf, sizeof buf, sp.c_str(), (int)a.next_int());
            } else {
                snprintf(buf, sizeof buf, sp.c_str(), (unsigned)a.next_int());
            }
            break;
        case 'p': snprintf(buf, sizeof buf, "0x%08X", a.next_int()); break;
        case 's': {
            uint32_t sa = a.next_int();
            snprintf(buf, sizeof buf, sp.c_str(), sa ? mem_str(sa) : "(null)");
            break;
        }
        case 'f': case 'F': case 'g': case 'G': case 'e': case 'E':
            snprintf(buf, sizeof buf, sp.c_str(), a.next_double());
            break;
        default: snprintf(buf, sizeof buf, "%%%c", conv); break;
        }
        out += buf;
    }
    return out;
}

std::string guest_format(PPCContext& ctx, uint32_t fmt, int gpr, int fpr) {
    ArgSource a{ctx, gpr, fpr, ctx.r[1] + 8};
    return format_impl(fmt, a);
}

std::string guest_vformat(PPCContext& ctx, uint32_t fmt, uint32_t va) {
    ArgSource a{ctx, 0, 0, 0, va};
    return format_impl(fmt, a);
}

static void out_guest(const std::string& s) {
    fputs("[jeu] ", stdout);
    fputs(s.c_str(), stdout);
    if (s.empty() || s.back() != '\n') fputc('\n', stdout);
}

// ---- journal -------------------------------------------------------------------
HLE(OSReport) { out_guest(guest_format(ctx, ctx.r[3], 4)); }

HLE(OSPanic) {
    std::string msg = guest_format(ctx, ctx.r[5], 6);
    fprintf(stderr, "[OSPanic] %s:%d : %s\n", mem_str(ctx.r[3]), (int)ctx.r[4], msg.c_str());
    dump_callstack();
    exit(6);
}

HLE(OSFatal) {
    fprintf(stderr, "[OSFatal] %s\n", mem_str(ctx.r[5]));
    dump_callstack();
    exit(6);
}

// ---- audio : pas de DSP réel ---------------------------------------------------
HLE(__OSInitAudioSystem) {}
HLE(__OSStopAudioSystem) {}

// ---- boucle d'inactivité du scheduler (SelectThread) ----------------------------
PPC_FUNC(ppc_hook_idle) { events_pump(ctx, true); }


// ---- EXI / SRAM ------------------------------------------------------------------
HLE(EXIInit) {}
HLE(__OSInitSram) {}

// ---- MMU (BAT, mode réel) et débogueur TRK : sans objet sur PC -------------------
HLE(__OSInitMemoryProtection) {}
HLE(EnableMetroTRKInterrupts) {}

// ---- AI : calibrage du convertisseur d'échantillonnage (attente sur registres) ----
HLE(__AI_SRC_INIT) {}
// Dialogue de démarrage avec le DSP (boîtes aux lettres) : pas de DSP réel
HLE(__DSP_boot_handshake) {}
// DSPAddTask(task) : pas de DSP ; on signale tout de suite l'initialisation de la
// tâche (callback init_cb à +0x28) comme le ferait le microcode.
HLE(DSPAddTask) {
    uint32_t task = ctx.r[3];
    uint32_t init_cb = mem_r32(task + 0x28);
    fprintf(stderr, "[dsp] tâche %08X ajoutée (init_cb %08X)\n", task, init_cb);
    if (init_cb) {
        ctx.r[3] = task;
        guest_call(ctx, init_cb);
    }
    ctx.r[3] = task;
}
