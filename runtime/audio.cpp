// Audio : émulation (HLE) du DSP pour la bibliothèque AX de la Wii, et de
// l'interface audio (AI) vers une sortie SDL3.
//
// Fonctionnement réel : toutes les 3 ms (96 échantillons à 32 kHz) l'AI lève
// une interruption DMA (n° 5) -> __AXOutAiCallback -> __AXOutNewFrame, qui
// synchronise les « parameter blocks » (PB) des voix puis envoie au DSP, par la
// boîte aux lettres, l'adresse d'une liste de commandes (0xBABE0080, adresse).
// Le microcode mixe toutes les voix et écrit 96 échantillons stéréo 16 bits
// dans le tampon que l'AI jouera ensuite ; il signale la fin par une
// interruption DSP -> res_cb de la tâche AX (fn_8028AC80).
//
// Ici : la liste de commandes est exécutée en C++ dès sa réception
// (format relevé dans __AXNextFrame, fn_80289EFC), puis res_cb est appelé
// au prochain point de livraison des interruptions.
#include <SDL3/SDL.h>

#include <cstdlib>
#include <cstring>

#include "events.h"
#include "hle.h"
#include "settings.h"

// ---- accès mémoire invitée par adresse physique -------------------------------
static inline uint8_t* phys(uint32_t a) { return g_base + (0x80000000u | (a & 0x1FFFFFFFu)); }
static inline uint16_t p16(uint32_t a) { const uint8_t* p = phys(a); return (uint16_t)(p[0] << 8 | p[1]); }
static inline uint32_t p32(uint32_t a) { return (uint32_t)p16(a) << 16 | p16(a + 2); }
static inline void w16(uint32_t a, uint16_t v) { uint8_t* p = phys(a); p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)v; }
static inline void w32(uint32_t a, uint32_t v) { w16(a, (uint16_t)(v >> 16)); w16(a + 2, (uint16_t)v); }

static inline int32_t clamp16(int32_t v) { return v < -32768 ? -32768 : v > 32767 ? 32767 : v; }

// ---- état du mixeur --------------------------------------------------------------
static constexpr int N = 96;  // échantillons par trame AX (3 ms à 32 kHz)
enum { BUS_MAIN, BUS_AUXA, BUS_AUXB, BUS_AUXC, BUS_COUNT };
static int32_t g_bus[BUS_COUNT][3][N];  // [bus][L, R, S][échantillon]

static const bool g_trace = getenv("OPUC_TRACE_AX") != nullptr;
static uint64_t g_frames = 0, g_voices_last = 0;

// ---- parameter block (AXPB Wii, 0x140 octets ; décalages relevés dans __AXSyncPBs) ----
namespace pb {
constexpr uint32_t SRC_TYPE = 0x08, RUNNING = 0x10, IS_STREAM = 0x12, MIXER = 0x14;
constexpr uint32_t VE_VOL = 0x6A, VE_DELTA = 0x6C;
constexpr uint32_t LOOPING = 0x6E, FORMAT = 0x70, LOOP_ADDR = 0x72, END_ADDR = 0x76, CUR_ADDR = 0x7A;
constexpr uint32_t ADPCM_COEF = 0x7E, ADPCM_PS = 0xA0, ADPCM_YN1 = 0xA2, ADPCM_YN2 = 0xA4;
constexpr uint32_t SRC_RATIO = 0xA6, SRC_FRAC = 0xAA, SRC_LAST = 0xAC;
constexpr uint32_t LOOP_PS = 0xB4, LOOP_YN1 = 0xB6, LOOP_YN2 = 0xB8;
constexpr uint32_t SIZE = 0x140;
}  // namespace pb

// Lecteur d'échantillons (« accélérateur » du DSP) sur un PB
struct Voice {
    uint32_t a;  // adresse du PB
    uint16_t format, looping, is_stream;
    uint32_t cur, end, loop;
    int16_t coef[16];
    uint16_t ps;
    int32_t yn1, yn2;
    bool running = true;

    void load() {
        format = p16(a + pb::FORMAT);
        looping = p16(a + pb::LOOPING);
        is_stream = p16(a + pb::IS_STREAM);
        cur = p32(a + pb::CUR_ADDR);
        end = p32(a + pb::END_ADDR);
        loop = p32(a + pb::LOOP_ADDR);
        for (int i = 0; i < 16; i++) coef[i] = (int16_t)p16(a + pb::ADPCM_COEF + i * 2);
        ps = p16(a + pb::ADPCM_PS);
        yn1 = (int16_t)p16(a + pb::ADPCM_YN1);
        yn2 = (int16_t)p16(a + pb::ADPCM_YN2);
    }
    void store() {
        w32(a + pb::CUR_ADDR, cur);
        w16(a + pb::ADPCM_PS, ps);
        w16(a + pb::ADPCM_YN1, (uint16_t)yn1);
        w16(a + pb::ADPCM_YN2, (uint16_t)yn2);
        if (!running) w16(a + pb::RUNNING, 0);
    }

    int16_t next() {
        if (!running) return 0;
        int32_t s = 0;
        switch (format) {
        case 0x00: {  // ADPCM DSP : adresses en quartets, en-tête tous les 16 quartets
            if ((cur & 15) == 0) {
                ps = *phys(cur >> 1);
                cur += 2;
            }
            uint8_t b = *phys(cur >> 1);
            int nib = (cur & 1) ? (b & 15) : (b >> 4);
            if (nib >= 8) nib -= 16;
            int scale = 1 << (ps & 15);
            int ci = (ps >> 4) & 7;
            int32_t c1 = coef[ci * 2], c2 = coef[ci * 2 + 1];
            s = clamp16(nib * scale + ((0x400 + c1 * yn1 + c2 * yn2) >> 11));
            yn2 = yn1;
            yn1 = s;
            break;
        }
        case 0x0A: s = (int16_t)p16(cur * 2); break;               // PCM 16 bits (adresses en échantillons)
        case 0x19: s = (int32_t)(int8_t)*phys(cur) << 8; break;   // PCM 8 bits
        default: running = false; return 0;
        }
        if (cur == end) {
            if (looping) {
                cur = loop;
                if (format == 0x00) {
                    ps = p16(a + pb::LOOP_PS);
                    if (!is_stream) {
                        yn1 = (int16_t)p16(a + pb::LOOP_YN1);
                        yn2 = (int16_t)p16(a + pb::LOOP_YN2);
                    }
                }
            } else {
                // Comme le DSP : l'adresse courante passe à l'adresse de boucle, que NW4R règle sur le
                // tampon de silence d'AX ; c'est ainsi qu'il détecte la fin d'un son (sinon la voix
                // reste « occupée » et le même son - ex. le cri d'un personnage - n'est plus rejoué)
                cur = loop;
                running = false;
            }
        } else {
            cur++;
        }
        return (int16_t)s;
    }
};

// OPUC_TRACE_VOICES=1 : départs et arrêts des voix (diagnostic)
static const bool g_trace_voices = getenv("OPUC_TRACE_VOICES") != nullptr;
double audio_trace_time() { return g_trace_voices ? g_frames * 0.003 : -1.0; }
static struct { bool running; uint32_t cur; } g_vstate[256];

static void process_voice(uint32_t a, uint32_t idx) {
    if (p16(a + pb::RUNNING) != 1) {
        if (g_trace_voices && idx < 256 && g_vstate[idx].running) {
            fprintf(stderr, "[voix] t=%6.2f %3u arrêtée par le jeu (cur=%08X)\n", g_frames * 0.003, idx, p32(a + pb::CUR_ADDR));
            g_vstate[idx].running = false;
        }
        return;
    }
    Voice v{a};
    v.load();
    if (static const bool trm = getenv("OPUC_TRACE_RMT") != nullptr; trm) {  // essai : champs Wiimote du PB
        static uint16_t prev[256][53];
        uint16_t cur[53];
        bool any = false, diff = false;
        for (int i = 0; i < 53; i++) {
            cur[i] = p16(a + 0xD6 + i * 2);
            any |= cur[i] != 0;
            diff |= idx < 256 && cur[i] != prev[idx][i];
        }
        if (any && diff && (cur[0] != 1 || memcmp(cur + 1, (const uint16_t[52]){}, 104))) {
            fprintf(stderr, "[rmt] t=%6.2f voix %u :", g_frames * 0.003, idx);
            for (int i = 0; i < 53; i++) fprintf(stderr, " %04X", cur[i]);
            fprintf(stderr, "\n");
        }
        if (idx < 256) memcpy(prev[idx], cur, sizeof cur);
    }
    if (g_trace_voices && idx < 256 && (!g_vstate[idx].running || g_vstate[idx].cur != v.cur)) {
        fprintf(stderr, "[voix] t=%6.2f %3u départ fmt=%02X cur=%08X fin=%08X boucle=%08X/%u flux=%u ratio=%08X vol=%04X mixL=%04X%s\n",
                g_frames * 0.003, idx, v.format, v.cur, v.end, v.loop, v.looping, v.is_stream, p32(a + pb::SRC_RATIO), p16(a + pb::VE_VOL),
                p16(a + pb::MIXER), g_vstate[idx].running ? " (saut)" : "");
    }

    // conversion de fréquence (linéaire) : ratio 16.16 en échantillons source par échantillon de sortie
    uint32_t ratio = p32(a + pb::SRC_RATIO);
    uint32_t frac = p16(a + pb::SRC_FRAC);
    int16_t last[4];
    for (int i = 0; i < 4; i++) last[i] = (int16_t)p16(a + pb::SRC_LAST + i * 2);
    int32_t smp[N];
    for (int i = 0; i < N; i++) {
        smp[i] = last[2] + (((int32_t)last[3] - last[2]) * (int32_t)frac >> 16);
        uint32_t pos = frac + ratio;
        for (uint32_t k = pos >> 16; k > 0; k--) {
            last[0] = last[1];
            last[1] = last[2];
            last[2] = last[3];
            last[3] = v.next();
        }
        frac = pos & 0xFFFF;
    }
    w16(a + pb::SRC_FRAC, (uint16_t)frac);
    for (int i = 0; i < 4; i++) w16(a + pb::SRC_LAST + i * 2, (uint16_t)last[i]);

    // enveloppe de volume (1.15), delta par échantillon
    int32_t vol = p16(a + pb::VE_VOL);
    int32_t dvol = (int16_t)p16(a + pb::VE_DELTA);
    for (int i = 0; i < N; i++) {
        smp[i] = (int32_t)((int64_t)smp[i] * vol >> 15);
        vol = std::clamp(vol + dvol, 0, 0x7FFF);
    }
    w16(a + pb::VE_VOL, (uint16_t)vol);

    // mixage : 12 volumes (1.15) dans l'ordre L, R de main/auxA/auxB/auxC puis S de chaque bus
    for (int bus = 0; bus < BUS_COUNT; bus++) {
        for (int ch = 0; ch < 3; ch++) {
            uint32_t idx = ch < 2 ? bus * 2 + ch : 8 + bus;
            int32_t mv = p16(a + pb::MIXER + idx * 4);
            if (!mv) continue;
            int32_t* out = g_bus[bus][ch];
            for (int i = 0; i < N; i++) out[i] += (int32_t)((int64_t)smp[i] * mv >> 15);
        }
    }
    v.store();
    g_voices_last++;
    if (g_trace_voices && idx < 256) {
        if (!v.running) fprintf(stderr, "[voix] t=%6.2f %3u fin d'échantillon (cur=%08X)\n", g_frames * 0.003, idx, v.cur);
        g_vstate[idx].running = v.running;
        g_vstate[idx].cur = v.cur;
    }
}

// ---- exécution d'une liste de commandes --------------------------------------
static uint32_t g_pb_array_var = game_addr("AX_PB_ARRAY");  // __AXPBArray (PB côté DSP)
static uint32_t g_pb_count_var = game_addr("AX_PB_COUNT");  // nombre de PB

static void process_pbs() {
    uint32_t arr = mem_r32(g_pb_array_var);
    uint32_t n = mem_r32(g_pb_count_var);
    if (!arr || n > 256) return;
    for (uint32_t i = 0; i < n; i++) process_voice(arr + i * pb::SIZE, i);
}

// bus auxiliaire : envoi au CPU (effets) puis retour du tampon traité vers main
static void mix_aux(int bus, uint16_t vol, uint32_t up, uint32_t down) {
    if (up) {
        for (int ch = 0; ch < 3; ch++)
            for (int i = 0; i < N; i++) w32(up + (ch * N + i) * 4, (uint32_t)g_bus[bus][ch][i]);
    }
    if (down) {
        for (int ch = 0; ch < 3; ch++)
            for (int i = 0; i < N; i++) {
                int32_t s = (int32_t)p32(down + (ch * N + i) * 4);
                g_bus[BUS_MAIN][ch][i] += (int32_t)((int64_t)s * vol >> 15);
            }
    }
}

static void output(uint16_t vol, uint32_t lr) {
    for (int i = 0; i < N; i++) {
        int32_t l = (int32_t)((int64_t)g_bus[BUS_MAIN][0][i] * vol >> 15);
        int32_t r = (int32_t)((int64_t)g_bus[BUS_MAIN][1][i] * vol >> 15);
        w16(lr + i * 4, (uint16_t)clamp16(l));
        w16(lr + i * 4 + 2, (uint16_t)clamp16(r));
    }
}

static void run_command_list(uint32_t addr) {
    uint32_t p = addr;
    auto rd16 = [&]() { uint16_t v = p16(p); p += 2; return v; };
    auto rd32 = [&]() { uint32_t v = p32(p); p += 4; return v; };
    g_voices_last = 0;
    for (int guard = 0; guard < 64; guard++) {
        uint16_t cmd = rd16();
        switch (cmd) {
        case 0x0:  // SETUP(adresse)
            rd32();
            memset(g_bus, 0, sizeof(g_bus));
            break;
        case 0x1: case 0x2: case 0x3: rd32(); break;  // ajout du surround à L/R : ignoré
        case 0x4: rd32(); process_pbs(); break;       // PROCESS(liste des PB)
        case 0x5: case 0x6: case 0x7: {               // MIX_AUXA/B/C(volume, envoi, retour)
            uint16_t vol = rd16();
            uint32_t up = rd32(), down = rd32();
            mix_aux(cmd - 0x5 + BUS_AUXA, vol, up, down);
            break;
        }
        case 0x8: case 0x9: rd16(); for (int i = 0; i < 6; i++) rd32(); break;  // Dolby Pro Logic II : ignoré
        case 0xA: rd16(); rd16(); rd32(); break;   // compresseur : ignoré
        case 0xB: case 0xC: {                      // OUTPUT(volume, surround, tampon L/R)
            uint16_t vol = rd16();
            rd32();
            uint32_t lr = rd32();
            output(vol, lr);
            break;
        }
        case 0xD: for (int i = 0; i < 4; i++) rd32(); break;  // haut-parleurs des Wiimote : ignoré
        case 0xE: return;                                      // END
        default:
            fprintf(stderr, "[ax] commande inconnue 0x%X dans la liste %08X\n", cmd, addr);
            return;
        }
    }
}

// ---- boîte aux lettres CPU -> DSP -----------------------------------------------
static bool g_expect_list = false;
static const uint32_t AX_TASK = game_addr("AX_TASK");  // DSPTaskInfo de la tâche AX (res_cb à +0x2C)

HLE(DSPCheckMailToDSP) { ctx.r[3] = 0; }  // la boîte est toujours vide : le « DSP » lit instantanément

HLE(DSPSendMailToDSP) {
    uint32_t mail = ctx.r[3];
    if (g_expect_list) {
        g_expect_list = false;
        run_command_list(mail);
        g_frames++;
        if (g_trace && g_frames % 333 == 0)
            fprintf(stderr, "[ax] trame %llu, %llu voix actives\n", (unsigned long long)g_frames,
                    (unsigned long long)g_voices_last);
        // fin de traitement : interruption DSP -> callback de reprise de la tâche
        uint32_t res_cb = mem_r32(AX_TASK + 0x2C);
        if (res_cb) events_post([res_cb](PPCContext& c) { guest_call(c, res_cb); });
    } else if ((mail >> 16) == 0xBABE) {
        g_expect_list = true;
    } else if (g_trace) {
        fprintf(stderr, "[ax] courrier DSP %08X ignoré\n", mail);
    }
}

// ---- interface audio (AI) -> SDL3 ---------------------------------------------------
static SDL_AudioStream* g_stream = nullptr;
static FILE* g_wav = nullptr;  // OPUC_WAV=fichier : copie de la sortie (diagnostic)
static uint32_t g_wav_bytes = 0;

static void wav_header() {
    uint32_t hdr[11] = {0x46464952, 36 + g_wav_bytes, 0x45564157, 0x20746D66, 16, 0x00020001, 32000,
                        32000 * 4, 0x00100004, 0x61746164, g_wav_bytes};
    fseek(g_wav, 0, SEEK_SET);
    fwrite(hdr, 4, 11, g_wav);
    fseek(g_wav, 0, SEEK_END);
}

void audio_init() {
    if (const char* w = getenv("OPUC_WAV")) {
        g_wav = fopen(w, "wb");
        if (g_wav) wav_header();
    }
    if (getenv("OPUC_NOAUDIO")) return;
    if (!SDL_InitSubSystem(SDL_INIT_AUDIO)) {
        fprintf(stderr, "[audio] SDL audio indisponible : %s\n", SDL_GetError());
        return;
    }
    SDL_AudioSpec spec{SDL_AUDIO_S16LE, 2, 32000};
    g_stream = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, nullptr, nullptr);
    if (!g_stream) {
        fprintf(stderr, "[audio] ouverture du périphérique impossible : %s\n", SDL_GetError());
        return;
    }
    SDL_ResumeAudioStreamDevice(g_stream);
}

// Appelée toutes les 3 ms (temps invité) par la pompe d'événements : l'AI
// « joue » le tampon DMA programmé puis lève son interruption.
static constexpr uint32_t INTR_DSP_AI = 5;
void call_interrupt_handler_pub(PPCContext& ctx, uint32_t n);

void audio_ai_tick(PPCContext& ctx) {
    uint16_t ctrl = mem_r16(0xCC005036u);
    if (!(ctrl & 0x8000)) return;  // DMA AI arrêté
    uint32_t addr = (uint32_t)(mem_r16(0xCC005030u) & 0x1FFF) << 16 | mem_r16(0xCC005032u);
    uint32_t len = (uint32_t)(ctrl & 0x7FFF) * 32;
    if ((g_stream || g_wav) && len && len <= 0x2000) {
        int16_t buf[0x1000];
        const uint8_t* src = phys(addr);
        // volume général (menu F10) appliqué à la sortie
        const int vol = g_settings.mute ? 0 : g_settings.volume;
        for (uint32_t i = 0; i < len / 2; i++)
            buf[i] = (int16_t)((int16_t)(src[i * 2] << 8 | src[i * 2 + 1]) * vol / 100);
        // pas plus de ~150 ms d'avance dans la file (sinon latence croissante)
        if (g_stream && SDL_GetAudioStreamQueued(g_stream) < 32000 * 4 * 15 / 100)
            SDL_PutAudioStreamData(g_stream, buf, (int)len);
        if (g_wav) {
            fwrite(buf, 1, len, g_wav);
            g_wav_bytes += len;
            if ((g_wav_bytes & 0xFFFF) < len) wav_header();
        }
    }
    call_interrupt_handler_pub(ctx, INTR_DSP_AI);
}
