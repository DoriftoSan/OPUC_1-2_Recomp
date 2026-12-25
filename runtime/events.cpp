// « Interruptions » simulées, délivrées quand le code invité autorise les
// interruptions (OSEnableInterrupts / OSRestoreInterrupts) ou dans la boucle
// d'inactivité du scheduler :
//   - callbacks asynchrones postés par l'hôte (IOS, DVD, WPAD…)
//   - décrémenteur (alarmes OSSetAlarm) programmé par PPCMtdec
//   - retrace VI (60 Hz)
#include "events.h"

#include <windows.h>

#include <intrin.h>
#include <setjmp.h>

#include <deque>
#include <mutex>

#include "hle.h"

static std::deque<std::function<void(PPCContext&)>> g_queue;
static std::mutex g_mutex;
static volatile bool g_pending = false;
static int g_in_pump = 0;

static constexpr uint32_t MSR_EE = 0x8000;
static constexpr uint64_t TB_HZ = 243000000ull / 4;
static constexpr int64_t NEVER = INT64_MAX;
static constexpr uint32_t SCRATCH_CTX = 0x80002000u;  // OSContext « interrompu » (zone des vecteurs, libre ici)
static const uint32_t INTERRUPT_TABLE_PTR = game_addr("INTERRUPT_TABLE_PTR");
static constexpr uint32_t INTR_PI_VI = 24;
static constexpr uint32_t CUR_CONTEXT = 0x800000D4u;

uint64_t timebase();
void threads_bind_current(uint32_t guest_ctx);

static int64_t g_dec_deadline = NEVER;
static int64_t g_next_vi = 0;
static int64_t g_next_ai = 0;  // DMA audio : 96 échantillons à 32 kHz = 3 ms
static constexpr int64_t AI_PERIOD = (int64_t)TB_HZ * 96 / 32000;
void audio_ai_tick(PPCContext& ctx);
static uint64_t g_vi_count = 0;
static uint32_t g_vi_hz = getenv("OPUC_VI_HZ") ? (uint32_t)atoi(getenv("OPUC_VI_HZ")) : 60;  // test
uint64_t vi_count();
static bool g_trace = getenv("OPUC_TRACE_EV") != nullptr;

uint64_t vi_count() { return g_vi_count; }

bool events_delivering() { return g_in_pump > 0; }

// Retour d'exception invitée (OSLoadContext vers le contexte interrompu) : au lieu d'une
// exception C++ (déroulement de pile coûteux, ~400 par seconde), saut direct au point
// d'appel. Le code recompilé ne contient aucun objet à détruire entre les deux ;
// Frame = 0 désactive le déroulement de longjmp (restauration simple des registres).
extern PPCCallStack* g_cs;
static jmp_buf* g_return_point = nullptr;
static void* g_return_fiber = nullptr;  // le saut n'est valable que sur la même pile

static void guest_call_until_context_return(PPCContext& ctx, uint32_t fn) {
    jmp_buf jb;
    jmp_buf* volatile prev = g_return_point;
    void* volatile prevFiber = g_return_fiber;
    // la pile d'appels de diagnostic (PPC_ENTER) n'est pas dépilée par le saut : on la restaure
    PPCCallStack* volatile cs = g_cs;
    const int volatile depth = cs->depth;
    if (setjmp(jb) == 0) {
        reinterpret_cast<_JUMP_BUFFER*>(&jb)->Frame = 0;
        g_return_point = &jb;
        g_return_fiber = GetCurrentFiber();
        try {
            guest_call(ctx, fn);
        } catch (const PPCContextReturn&) {
        }
    }
    cs->depth = depth;
    g_return_point = prev;
    g_return_fiber = prevFiber;
}

[[noreturn]] void events_context_return() {
    if (jmp_buf* jb = g_return_point; jb && g_return_fiber == GetCurrentFiber()) longjmp(*jb, 1);
    throw PPCContextReturn{};
}

static void call_interrupt_handler(PPCContext& ctx, uint32_t n) {
    uint32_t table = mem_r32(INTERRUPT_TABLE_PTR);
    uint32_t handler = table ? mem_r32(table + n * 4) : 0;
    if (!handler) return;
    ctx.r[3] = n;
    ctx.r[4] = SCRATCH_CTX;
    threads_bind_current(SCRATCH_CTX);
    guest_call_until_context_return(ctx, handler);
}

void call_interrupt_handler_pub(PPCContext& ctx, uint32_t n) { call_interrupt_handler(ctx, n); }

void events_raise_interrupt(uint32_t n) {
    events_post([n](PPCContext& ctx) { call_interrupt_handler(ctx, n); });
}

void events_post(std::function<void(PPCContext&)> fn) {
    std::lock_guard<std::mutex> lk(g_mutex);
    g_queue.push_back(std::move(fn));
    g_pending = true;
}

// PPCMtdec(value) : le décrémenteur expire dans `value` ticks du timebase
HLE(PPCMtdec) {
    int32_t v = (int32_t)ctx.r[3];
    g_dec_deadline = (int64_t)timebase() + (v < 0 ? 0 : v);
    if (g_trace) fprintf(stderr, "[ev] mtdec %d\n", v);
}

// Appelle une routine d'exception invitée ; elle se termine par
// OSLoadContext(contexte interrompu) -> PPCContextReturn
static void run_exception(PPCContext& ctx, uint32_t fn, uint32_t r3) {
    threads_bind_current(SCRATCH_CTX);
    ctx.r[3] = r3;
    ctx.r[4] = SCRATCH_CTX;
    guest_call_until_context_return(ctx, fn);
}

static uint64_t g_idle_qpc = 0;  // temps passé à attendre (rien à exécuter), en ticks QPC
uint64_t events_idle_qpc() { return g_idle_qpc; }

void events_pump(PPCContext& ctx, bool idle) {
    if (g_in_pump) return;
    if (!idle && !(ctx.msr & MSR_EE)) return;
    if (!idle && !g_pending) {
        // appelé des milliers de fois par image (OSRestoreInterrupts) : lecture de
        // l'horloge (QPC) limitée à une toutes les ~20 µs, rdtsc coûtant bien moins cher
        static uint64_t last_tsc = 0;
        const uint64_t tsc = __rdtsc();
        if (tsc - last_tsc < 60000) return;
        last_tsc = tsc;
    }
    int64_t now = (int64_t)timebase();
    if (!g_next_vi) g_next_vi = now + TB_HZ / g_vi_hz;
    if (!g_next_ai) g_next_ai = now + AI_PERIOD;
    bool dec_due = now >= g_dec_deadline, vi_due = now >= g_next_vi, ai_due = now >= g_next_ai;
    if (!g_pending && !dec_due && !vi_due && !ai_due) {
        if (idle) {
            int64_t next = std::min({g_dec_deadline, g_next_vi, g_next_ai});
            int64_t ms = (next - now) * 1000 / (int64_t)TB_HZ;
            LARGE_INTEGER a, b;
            QueryPerformanceCounter(&a);
            Sleep((DWORD)std::max<int64_t>(0, std::min<int64_t>(ms, 2)));
            QueryPerformanceCounter(&b);
            g_idle_qpc += (uint64_t)(b.QuadPart - a.QuadPart);
        }
        return;
    }

    g_in_pump++;
    PPCContext saved = ctx;
    uint8_t* base = g_base;
    uint32_t cur_ctx = mem_r32(CUR_CONTEXT);
    ctx.msr &= ~MSR_EE;
    ppc_OSDisableScheduler(ctx, base);

    if (dec_due) {
        g_dec_deadline = NEVER;
        if (g_trace) fprintf(stderr, "[ev] décrémenteur\n");
        run_exception(ctx, game_addr("DECREMENTER_CB"), 8);
    }
    if (vi_due) {
        g_next_vi += TB_HZ / g_vi_hz;
        if (g_next_vi < now) g_next_vi = now + TB_HZ / g_vi_hz;  // rattrapage après une pause
        g_vi_count++;
        // statut « interruption d'affichage 0 » dans le registre VI factice
        uint16_t di0 = (uint16_t)((g_base[0xCC002030u] << 8) | g_base[0xCC002031u]);
        mem_w16(0xCC002030u, di0 | 0x8000);
        call_interrupt_handler(ctx, INTR_PI_VI);
    }
    if (ai_due) {
        g_next_ai += AI_PERIOD;
        if (g_next_ai < now - 20 * AI_PERIOD) g_next_ai = now + AI_PERIOD;  // rattrapage limité après une pause
        audio_ai_tick(ctx);
    }
    for (;;) {
        std::function<void(PPCContext&)> fn;
        {
            std::lock_guard<std::mutex> lk(g_mutex);
            if (g_queue.empty()) { g_pending = false; break; }
            fn = std::move(g_queue.front());
            g_queue.pop_front();
        }
        try {
            fn(ctx);
        } catch (const PPCContextReturn&) {
        }
    }

    ctx.r[3] = cur_ctx;
    ppc_OSSetCurrentContext(ctx, base);
    ppc_OSEnableScheduler(ctx, base);
    g_in_pump--;
    ppc___OSReschedule(ctx, base);
    ctx = saved;
}

// Interruptions réactivées : on délivre ce qui est en attente
HLE(OSEnableInterrupts) {
    __orig_ppc_OSEnableInterrupts(ctx, base);
    uint32_t prev = ctx.r[3];
    events_pump(ctx, false);
    ctx.r[3] = prev;
}

HLE(OSRestoreInterrupts) {
    __orig_ppc_OSRestoreInterrupts(ctx, base);
    if (ctx.msr & MSR_EE) {
        uint32_t prev = ctx.r[3];
        events_pump(ctx, false);
        ctx.r[3] = prev;
    }
}

// GXSetDrawDone : pas de vrai GPU, le dessin est « terminé » immédiatement ->
// interruption PE_FINISH (19), qui positionne le drapeau et appelle le
// callback draw-done du jeu.
static constexpr uint32_t INTR_PI_PE_FINISH = 19;
HLE(GXSetDrawDone) {
    __orig_ppc_GXSetDrawDone(ctx, base);
    events_raise_interrupt(INTR_PI_PE_FINISH);
}
