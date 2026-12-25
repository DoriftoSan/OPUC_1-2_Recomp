// Runtime du code recompilé : état du CPU Gekko/Broadway et accès mémoire.
#pragma once

// Deux modes de construction en plus du binaire monolithique :
//  - OPUC_GAME_DLL : code recompilé seul (game.dll), compilé chez l'utilisateur
//    sans bibliothèque C/C++ (clang livré, /X) : en-têtes minimaux ci-dessous,
//    mémoire/maths importés de vcruntime140/ucrtbase, runtime importé d'opuc.exe.
//  - OPUC_HOST_EXE : runtime seul (opuc.exe), qui importe le code de game.dll.
#ifdef OPUC_GAME_DLL
#include <stddef.h>
#include <stdint.h>
extern "C" {
void* memcpy(void*, const void*, size_t);
void* memmove(void*, const void*, size_t);
void* memset(void*, int, size_t);
int memcmp(const void*, const void*, size_t);
double sqrt(double);
double trunc(double);
float truncf(float);
double nearbyint(double);
double ldexp(double, int);
double floor(double);
double ceil(double);
double fabs(double);
double fmod(double, double);
}
namespace std {
inline double trunc(double v) { return ::trunc(v); }
inline float trunc(float v) { return ::truncf(v); }
inline double nearbyint(double v) { return ::nearbyint(v); }
inline double ldexp(double v, int e) { return ::ldexp(v, e); }
inline double sqrt(double v) { return ::sqrt(v); }
inline double fabs(double v) { return ::fabs(v); }
inline double floor(double v) { return ::floor(v); }
}  // namespace std
#define OPUC_RT_DATA __declspec(dllimport)
#define OPUC_GAME_DATA
#else
#include <cmath>
#include <cstdint>
#include <cstring>
#define OPUC_RT_DATA
#ifdef OPUC_HOST_EXE
#define OPUC_GAME_DATA __declspec(dllimport)
#else
#define OPUC_GAME_DATA
#endif
#endif

union PPCFPR {
    double f;
    uint64_t u;
};

struct PPCContext {
    uint32_t r[32];
    PPCFPR f[32];      // ps0 / FPR
    double ps1[32];    // second élément des paired singles
    uint8_t crb[32];   // un octet par bit de CR (bit 0 = cr0.lt)
    uint32_t lr, ctr;
    uint8_t xer_so, xer_ov, xer_ca, xer_bc;
    uint32_t fpscr;
    uint32_t gqr[8];
    uint32_t msr;
    uint32_t sr[16];
    uint32_t reserve;
    uint32_t spr[1024];
};

#define PPC_FUNC(x) void x(PPCContext& __restrict ctx, uint8_t* __restrict base)
using PPCFunc = void(PPCContext& __restrict, uint8_t* __restrict);

struct PPCFuncMapping {
    uint32_t addr;
    PPCFunc* fn;
    const char* name;
};
extern OPUC_GAME_DATA const PPCFuncMapping g_ppc_funcs[];

// Adresses propres à l'épisode (config/<ID>/game.txt), utilisées par le runtime
struct PPCGameAddr {
    const char* name;
    uint32_t addr;
};
extern OPUC_GAME_DATA const PPCGameAddr g_game_addrs[];
extern OPUC_GAME_DATA const char g_game_id[];
uint32_t game_addr(const char* name);  // runtime/main.cpp ; arrêt si absente
const char* game_title();              // « One Piece Unlimited Cruise 1 » ou « 2 »

// ---- mémoire (big-endian invité sur hôte little-endian) ------------------
#define PPC_MEM(ea) (base + (uint32_t)(ea))

static inline uint8_t ppc_ld8(const uint8_t* p) { return *p; }
static inline uint16_t ppc_ld16(const uint8_t* p) { uint16_t v; memcpy(&v, p, 2); return __builtin_bswap16(v); }
static inline uint32_t ppc_ld32(const uint8_t* p) { uint32_t v; memcpy(&v, p, 4); return __builtin_bswap32(v); }
static inline uint64_t ppc_ld64(const uint8_t* p) { uint64_t v; memcpy(&v, p, 8); return __builtin_bswap64(v); }
static inline void ppc_st8(uint8_t* p, uint32_t v) { *p = (uint8_t)v; }
static inline void ppc_st16(uint8_t* p, uint32_t v) { uint16_t x = __builtin_bswap16((uint16_t)v); memcpy(p, &x, 2); }
static inline void ppc_st32(uint8_t* p, uint32_t v) { uint32_t x = __builtin_bswap32(v); memcpy(p, &x, 4); }
static inline void ppc_st64(uint8_t* p, uint64_t v) { uint64_t x = __builtin_bswap64(v); memcpy(p, &x, 8); }
static inline float ppc_ldf32(const uint8_t* p) { uint32_t v = ppc_ld32(p); float f; memcpy(&f, &v, 4); return f; }
static inline void ppc_stf32(uint8_t* p, float f) { uint32_t v; memcpy(&v, &f, 4); ppc_st32(p, v); }

static inline uint32_t ppc_f32_bits(float f) { uint32_t v; memcpy(&v, &f, 4); return v; }
// Write-gather pipe GX (0xCC008000) : implémenté dans gx_fifo.cpp
void wgp_put(uint64_t v, int size);

#define PPC_LOAD_U8(ea) ppc_ld8(PPC_MEM(ea))
#define PPC_LOAD_U16(ea) ppc_ld16(PPC_MEM(ea))
#define PPC_LOAD_U32(ea) ppc_ld32(PPC_MEM(ea))
#define PPC_LOAD_U64(ea) ppc_ld64(PPC_MEM(ea))
#define PPC_LOAD_F32(ea) ppc_ldf32(PPC_MEM(ea))
#define PPC_STORE_U8(ea, v) ppc_st8(PPC_MEM(ea), (v))
#define PPC_STORE_U16(ea, v) ppc_st16(PPC_MEM(ea), (v))
#define PPC_STORE_U32(ea, v) ppc_st32(PPC_MEM(ea), (v))
#define PPC_STORE_U64(ea, v) ppc_st64(PPC_MEM(ea), (v))
#define PPC_STORE_F32(ea, v) ppc_stf32(PPC_MEM(ea), (v))

// ---- helpers -------------------------------------------------------------
#define PPC_ROTL(v, n) ((uint32_t)(((uint32_t)(v) << ((n) & 31)) | ((uint32_t)(v) >> ((32 - ((n) & 31)) & 31))))
#define PPC_ROUND_SINGLE(x) ((double)(float)(x))

#define PPC_CMP_S(f, a, b) do { int32_t _a = (a), _b = (b); \
    ctx.crb[(f)*4+0] = _a < _b; ctx.crb[(f)*4+1] = _a > _b; ctx.crb[(f)*4+2] = _a == _b; ctx.crb[(f)*4+3] = ctx.xer_so; } while (0)
#define PPC_CMP_U(f, a, b) do { uint32_t _a = (a), _b = (b); \
    ctx.crb[(f)*4+0] = _a < _b; ctx.crb[(f)*4+1] = _a > _b; ctx.crb[(f)*4+2] = _a == _b; ctx.crb[(f)*4+3] = ctx.xer_so; } while (0)
#define PPC_FCMP(f, a, b) do { double _a = (a), _b = (b); \
    ctx.crb[(f)*4+0] = _a < _b; ctx.crb[(f)*4+1] = _a > _b; ctx.crb[(f)*4+2] = _a == _b; \
    ctx.crb[(f)*4+3] = (_a != _a) || (_b != _b); } while (0)

static inline uint32_t ppc_divw(uint32_t a, uint32_t b) {
    int32_t sa = (int32_t)a, sb = (int32_t)b;
    if (sb == 0 || (sa == INT32_MIN && sb == -1)) return sa < 0 ? 0xFFFFFFFFu : 0u;
    return (uint32_t)(sa / sb);
}

static inline int32_t ppc_fctiw(double v, int truncate) {
    if (v != v) return INT32_MIN;
    double r = truncate ? std::trunc(v) : std::nearbyint(v);
    if (r >= 2147483647.0) return INT32_MAX;
    if (r <= -2147483648.0) return INT32_MIN;
    return (int32_t)r;
}

static inline uint32_t ppc_get_cr(PPCContext& ctx) {
    uint32_t v = 0;
    for (int i = 0; i < 32; i++) v |= (uint32_t)(ctx.crb[i] & 1) << (31 - i);
    return v;
}
static inline void ppc_set_cr(PPCContext& ctx, uint32_t v, uint32_t crm) {
    for (int f = 0; f < 8; f++)
        if (crm & (0x80u >> f))
            for (int i = 0; i < 4; i++) ctx.crb[f * 4 + i] = (v >> (31 - (f * 4 + i))) & 1;
}
static inline uint32_t ppc_get_xer(PPCContext& ctx) {
    return ((uint32_t)ctx.xer_so << 31) | ((uint32_t)ctx.xer_ov << 30) | ((uint32_t)ctx.xer_ca << 29) | ctx.xer_bc;
}
static inline void ppc_set_xer(PPCContext& ctx, uint32_t v) {
    ctx.xer_so = (v >> 31) & 1; ctx.xer_ov = (v >> 30) & 1; ctx.xer_ca = (v >> 29) & 1; ctx.xer_bc = v & 0x7F;
}

// ---- paired singles quantifiés (GQR) ---------------------------------------
// 2^e exact construit directement dans l'exposant IEEE (|e| <= 64) : bien plus rapide
// que ldexp, appelé à chaque psq_l/psq_st (profilage : ~5 % du temps du jeu).
static inline double ppc_pow2(int e) {
    uint64_t bits = (uint64_t)(1023 + e) << 52;
    double d; memcpy(&d, &bits, sizeof d);
    return d;
}
static inline double ppc_gqr_scale(uint32_t s6) {  // 6 bits signés
    int s = (int)(s6 & 0x3F); if (s & 0x20) s -= 64;
    return ppc_pow2(s);
}
static inline double ppc_gqr_inv_scale(uint32_t s6) {
    int s = (int)(s6 & 0x3F); if (s & 0x20) s -= 64;
    return ppc_pow2(-s);
}
static inline double ppc_dequant(uint8_t* base, uint32_t ea, uint32_t type, double inv) {
    switch (type) {
    case 4: return PPC_LOAD_U8(ea) * inv;
    case 5: return PPC_LOAD_U16(ea) * inv;
    case 6: return (int8_t)PPC_LOAD_U8(ea) * inv;
    case 7: return (int16_t)PPC_LOAD_U16(ea) * inv;
    default: return PPC_LOAD_F32(ea);
    }
}
static inline void ppc_psq_load(PPCContext& ctx, uint8_t* base, uint32_t ea, int d, int w, uint32_t gqr) {
    uint32_t type = (gqr >> 16) & 7;
    if (type < 4) {  // flottants non quantifiés
        ctx.f[d].f = PPC_LOAD_F32(ea);
        ctx.ps1[d] = w ? 1.0 : PPC_LOAD_F32(ea + 4);
        return;
    }
    double inv = ppc_gqr_inv_scale(gqr >> 24);
    uint32_t sz = (type == 4 || type == 6) ? 1 : (type == 5 || type == 7) ? 2 : 4;
    ctx.f[d].f = ppc_dequant(base, ea, type, inv);
    ctx.ps1[d] = w ? 1.0 : ppc_dequant(base, ea + sz, type, inv);
}
template <typename T>
static inline T ppc_clampq(double v, double lo, double hi) {
    if (v != v) return 0;
    v = std::trunc(v);
    if (v < lo) v = lo; if (v > hi) v = hi;
    return (T)v;
}
static inline void ppc_quant(uint8_t* base, uint32_t ea, uint32_t type, double sc, double v) {
    switch (type) {
    case 4: PPC_STORE_U8(ea, ppc_clampq<uint8_t>(v * sc, 0, 255)); break;
    case 5: PPC_STORE_U16(ea, ppc_clampq<uint16_t>(v * sc, 0, 65535)); break;
    case 6: PPC_STORE_U8(ea, (uint8_t)ppc_clampq<int8_t>(v * sc, -128, 127)); break;
    case 7: PPC_STORE_U16(ea, (uint16_t)ppc_clampq<int16_t>(v * sc, -32768, 32767)); break;
    default: PPC_STORE_F32(ea, (float)v); break;
    }
}
static inline void ppc_psq_store(PPCContext& ctx, uint8_t* base, uint32_t ea, int s, int w, uint32_t gqr) {
    uint32_t type = gqr & 7;
    if (type < 4) {  // flottants non quantifiés : cas le plus fréquent
        if ((ea & 0xFFFFF000u) == 0xCC008000u) {
            wgp_put(ppc_f32_bits((float)ctx.f[s].f), 4);
            if (!w) wgp_put(ppc_f32_bits((float)ctx.ps1[s]), 4);
            return;
        }
        PPC_STORE_F32(ea, (float)ctx.f[s].f);
        if (!w) PPC_STORE_F32(ea + 4, (float)ctx.ps1[s]);
        return;
    }
    double sc = ppc_gqr_scale(gqr >> 8);
    uint32_t sz = (type == 4 || type == 6) ? 1 : (type == 5 || type == 7) ? 2 : 4;
    if ((ea & 0xFFFFF000u) == 0xCC008000u) {  // write-gather pipe GX
        uint8_t tmp[8];
        ppc_quant(tmp, 0, type, sc, ctx.f[s].f);
        if (!w) ppc_quant(tmp, sz, type, sc, ctx.ps1[s]);
        // un appel par élément (et non par octet) : ce chemin envoie les sommets au GPU
        for (uint32_t i = 0, n = w ? 1 : 2; i < n; i++) {
            uint64_t v = 0;
            for (uint32_t k = 0; k < sz; k++) v = (v << 8) | tmp[i * sz + k];
            wgp_put(v, (int)sz);
        }
        return;
    }
    ppc_quant(base, ea, type, sc, ctx.f[s].f);
    if (!w) ppc_quant(base, ea + sz, type, sc, ctx.ps1[s]);
}

// ---- services du runtime ---------------------------------------------------
PPCFunc* ppc_lookup(uint32_t addr);
void ppc_bad_call(PPCContext& ctx, uint32_t addr);
#define PPC_CALL_INDIRECT(a) do { uint32_t _t = (a); PPCFunc* _f = ppc_lookup(_t); \
    if (_f) _f(ctx, base); else ppc_bad_call(ctx, _t); } while (0)

uint32_t ppc_mfspr(PPCContext& ctx, uint32_t spr);
void ppc_mtspr(PPCContext& ctx, uint8_t* base, uint32_t spr, uint32_t v);
uint32_t ppc_mftb(PPCContext& ctx, uint32_t spr);
void ppc_update_fpscr(PPCContext& ctx);
void ppc_trap(PPCContext& ctx, uint32_t pc);
void ppc_syscall(PPCContext& ctx, uint8_t* base, uint32_t pc);
[[noreturn]] void ppc_unimplemented(PPCContext& ctx, uint32_t pc, const char* what);

// Pile d'appels invitée (diagnostic)
struct PPCCallStack {
    uint32_t addr[1024];
    int depth;
};
extern OPUC_RT_DATA PPCCallStack* g_cs;  // pile de la fibre invitée courante
// Trace différentielle des fonctions (diagnostic, OPUC_TRACE_FN) : bitmap des fonctions
// appelées, une entrée par adresse de code ; nul quand la trace est inactive.
extern OPUC_RT_DATA uint8_t* g_fn_trace;
struct PPCEnterGuard {
    explicit PPCEnterGuard(uint32_t a) {
        if (uint8_t* t = g_fn_trace) {
            const uint32_t i = (a >> 2) & 0x1FFFFFu;
            t[i >> 3] |= (uint8_t)(1u << (i & 7));
        }
        PPCCallStack* cs = g_cs;
        if (cs->depth < 1024) cs->addr[cs->depth] = a;
        cs->depth++;
    }
    ~PPCEnterGuard() { g_cs->depth--; }
};
#ifdef PPC_NO_TRACE
#define PPC_ENTER(a) ((void)0)
#else
#define PPC_ENTER(a) PPCEnterGuard _ppc_guard(a)
#endif
