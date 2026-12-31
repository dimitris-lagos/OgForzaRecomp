/* DirectSound in software (FZ_DSOUND=1, the launcher's "Sound: DirectSound").
 *
 * The XDK DSOUND API replaced by host functions over a software mixer, in
 * place of the emulated APU (whose voice processor, GP DSP and effects then do
 * not start). Xbox DirectSound is a flat C API (the C++ methods are inline
 * wrappers), so replacing the flat functions (recomp_manual.c, section
 * dsound-hle) covers every caller; only streams are also called through their
 * XMediaObject vtable, whose entries are host thunks (dsound_hle_lookup).
 *
 * Every buffer and stream is a voice: PCM or Xbox ADPCM read straight from
 * guest memory, resampled to 48 kHz with its volume, pitch, play and loop
 * regions, and the volumes of the mixin buffers it feeds (SetOutputBuffer).
 * Positions and stream packet completion come from what the mixer has
 * actually played, so music decoding runs at playback pace. The mixer runs on
 * its own thread under g_lock; the API takes the same lock and runs packet
 * callbacks in DirectSoundDoWork, on the game's thread.
 * 3D voices are attenuated by distance (rolloff curve or min/distance) and
 * cone, panned left/right by position, and pitched by Doppler; I3DL2 sets the
 * direct path's level and, through a high shelf, its high-frequency loss.
 * Mix bins (speaker outputs) fold down to stereo volumes.
 * Not modelled: the listener is fixed at the origin (right for head-relative
 * sources, all of Forza's); envelopes, LFOs and DSP effects. SetFilter runs
 * as the voice processor does (DLS2 low-pass, parametric band). The
 * title's own 3D calculator (Calculate3D, GetVoiceData) runs translated; the
 * levels it hands to Set3DVoiceData (distance, cone, front/rear, I3DL2 direct
 * and room, Doppler, the angle as a pan) are applied here.
 * Headroom is modelled as on the console: each voice's own (2D -6 dB by
 * default, 3D and submix destinations 0 dB, SetHeadroom) and each mix bin's
 * (SetMixBinHeadroom, default one 6 dB step); without it the mix was about
 * 12 dB too hot and half the samples ran into the limiter.
 *
 * Enhanced audio (FZ_DSOUND_FX, default on): 8-tap windowed-sinc resampling
 * and a stereo reverb fed only by the I3DL2 room sends, at the level and
 * decay the title's I3DL2 listener asks for (none without one). 0: linear
 * interpolation and no reverb. FZ_DSOUND_TONE=1 adds Redline's bass and
 * treble shelves and a quarter wider image (off: the console has neither).
 *
 * Ported from Redline Recompiled (runtime/hle_dsound.c and audiofx.c), MIT
 * License, Copyright (c) 2026 the Redline Recompiled contributors.
 * Changes: the guest ABI of this runtime (arguments on g_esp, result in g_eax),
 * guest memory through XBOX_PTR and xbox_HeapAlloc, output through the APU's
 * XAudio2 backend (stereo), logging through FZ_DSOUND_LOG.
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to
 * deal in the Software without restriction, including without limitation the
 * rights to use, copy, modify, merge, publish, distribute, sublicense, and/or
 * sell copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions: The above copyright
 * notice and this permission notice shall be included in all copies or
 * substantial portions of the Software. THE SOFTWARE IS PROVIDED "AS IS",
 * WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED
 * TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND
 * NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE
 * LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF
 * CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE
 * SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.
 */
#include <windows.h>
#include <math.h>
#include <xmmintrin.h>
#ifdef _MSC_VER
#include <intrin.h> /* __rdtsc */
#else
#include <x86intrin.h>
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "recomp_types.h"
#include "recomp_manual_memory.h"
#include "dsound_hle.h"
#include "apu_xaudio2.h"
#include "apu_wav.h"
#include "apu_fx.h"
#include "host_time.h"

uint32_t xbox_HeapAlloc(uint32_t size, uint32_t alignment); /* kernel/xbox_memory_layout.h */

#define AUDIO_RATE 48000
#define S_OK_ 0u
#define E_PENDING_ 0x8000000Au

/* ---------------- guest ABI ---------------- */

/* stdcall: argument i of the call, above the return address */
#define ARG(i) MEM32(g_esp + 4u + 4u * (uint32_t)(i))
static void ret(uint32_t value, int n)
{
    g_eax = value;
    g_esp += 4u + 4u * (uint32_t)n;
}
#define HOSTP(a) ((uint8_t *)XBOX_PTR(a))
static float memf(uint32_t a)
{
    float f;
    uint32_t bits = MEM32(a);
    memcpy(&f, &bits, 4);
    return f;
}
static float argf(int i)
{
    float f;
    uint32_t bits = ARG(i);
    memcpy(&f, &bits, 4);
    return f;
}

static uint32_t guest_alloc(uint32_t size, uint32_t align)
{
    uint32_t va = xbox_HeapAlloc(size ? size : 4, align < 16 ? 16 : align);
    if (va) memset(HOSTP(va), 0, size);
    else fprintf(stderr, "[DSOUND] out of guest heap (%u bytes)\n", size);
    return va;
}

/* a stdcall guest function with n arguments, from a host function the guest
 * called (g_esp is the guest's stack); the stack is restored either way */
static void guest_call(uint32_t target, int n, const uint32_t *args)
{
    uint32_t esp0 = g_esp, ra = MEM32(g_esp);
    recomp_func_t fn = recomp_lookup_manual(target);
    int i;
    if (!fn) fn = recomp_lookup(target);
    if (!fn) {
        fprintf(stderr, "[DSOUND] callback %08X has no translation\n", target);
        return;
    }
    for (i = n - 1; i >= 0; i--) {
        g_esp -= 4;
        MEM32(g_esp) = args[i];
    }
    g_esp -= 4;
    MEM32(g_esp) = ra; /* returns, as far as the guest can tell, to our caller's caller */
    fn();
    g_esp = esp0;
}

#define DSBSTATUS_PLAYING 1
#define DSBSTATUS_LOOPING 4
#define DSBPLAY_LOOPING 1
#define WAVE_FORMAT_XBOX_ADPCM 0x0069

/* guest object: 0 vtable (streams), 4 magic, 8 kind, 0xC refs, 0x10
 * data/callback, 0x14 size/context, 0x18 voice index + 1, 0x1C max packets */
enum { O_VTABLE = 0, O_MAGIC = 4, O_KIND = 8, O_REFS = 0xC, O_DATA = 0x10, O_SIZE = 0x14, O_VOICE = 0x18,
       O_MAXPKT = 0x1C, O_BYTES = 0x20 };
enum { K_DEVICE = 1, K_BUFFER, K_STREAM };
#define MAGIC 0x4C485344 /* "DSHL" */

static uint32_t now_ms(void) { return (uint32_t)GetTickCount64(); }

/* FZ_DSOUND_LOG=1: formats of new buffers and streams, and every 10 s how
 * often each setter ran, with the five loudest voices; 2: every Play and
 * mix-bin change too */
static int dslog(void)
{
    static int on = -1;
    if (on < 0) on = getenv("FZ_DSOUND_LOG") ? atoi(getenv("FZ_DSOUND_LOG")) : 0;
    return on;
}
static struct {
    const char *name;
    unsigned calls;
} g_calls[64];
static void count(const char *name)
{
    int i;
    for (i = 0; i < 64 && g_calls[i].name && g_calls[i].name != name; i++) {}
    if (i < 64) g_calls[i].name = name, g_calls[i].calls++;
}

int fz_dsound_on(void)
{
    static int on = -1;
    if (on < 0) {
        const char *e = getenv("FZ_DSOUND");
        on = e && (*e == '1' || !_stricmp(e, "dsound") || !_stricmp(e, "on"));
    }
    return on;
}

/* The light mixer's cheaper ways (on by default unless said; =0 gives the
 * earlier code):
 * FZ_DSOUND_CVT     the ADPCM resampler turns its place into a float with
 *                   SSE, not through the x87 and memory (bit-identical)
 * FZ_DSOUND_FIR     the shared direction filters without unaligned 16-byte
 *                   loads: 1 from four copies of their input shifted by 0..3
 *                   frames, 2 in halves of 8 bytes; both run two groups of
 *                   four frames at a time (bit-identical). Default 2 in a
 *                   build for SSE without SSE2 (processors that run SSE as
 *                   two 8-byte halves anyway), 0 elsewhere: on a current
 *                   processor the unaligned loads are the fastest
 * FZ_DSOUND_SETGEN  a voice's step, level and direction are worked out again
 *                   only after a call changed it or a voice it feeds, not
 *                   after any call at all (bit-identical)
 * FZ_DSOUND_BLOCKS  stereo, PCM and 8-bit sound resampled in blocks, at
 *                   fixed-point positions, as mono ADPCM already was (within
 *                   about one float rounding of the frame-at-a-time path)
 * FZ_DSOUND_WAKE    the mixer sleeps for as long as the queue cannot have
 *                   room for its next burst, not a few ms at a time
 * FZ_DSOUND_PROFILE=1: the 10 s cost line also splits the time by stage. */
#if defined(_M_IX86_FP) && _M_IX86_FP == 1
#define FIR_DEFAULT 2
#else
#define FIR_DEFAULT 0
#endif
static int g_sw_cvt = 1, g_sw_fir = FIR_DEFAULT, g_sw_setgen = 1, g_sw_blocks = 1, g_sw_wake = 1, g_prof;
static int env_int(const char *name, int dflt)
{
    const char *e = getenv(name);
    return e && *e ? atoi(e) : dflt;
}
static void mix_switches(void)
{
    g_sw_cvt = env_int("FZ_DSOUND_CVT", 1) != 0;
    g_sw_fir = env_int("FZ_DSOUND_FIR", FIR_DEFAULT);
    g_sw_setgen = env_int("FZ_DSOUND_SETGEN", 1) != 0;
    g_sw_blocks = env_int("FZ_DSOUND_BLOCKS", 1) != 0;
    g_sw_wake = env_int("FZ_DSOUND_WAKE", 1) != 0;
    g_prof = env_int("FZ_DSOUND_PROFILE", 0) != 0;
    if (g_sw_fir < 0 || g_sw_fir > 2) g_sw_fir = FIR_DEFAULT;
}

/* Time by stage (FZ_DSOUND_PROFILE=1): the processor's cycle counter at each
 * change of stage, on the mixer's thread only (tail() mixes on the title's). */
enum { ST_OTHER, ST_MASK, ST_SETUP, ST_RESAMPLE, ST_FILTER, ST_ADD, ST_DIR, ST_OWN, ST_LIMIT, ST_COUNT };
static const char *const g_st_name[ST_COUNT] = {"other", "masking", "set-up", "resampling", "filters",
                                                "adding", "directions", "own filters", "limiter"};
static uint64_t g_st_cycles[ST_COUNT], g_st_t;
static int g_st_at;
#ifdef _MSC_VER
static __declspec(thread) int t_prof;
#else
static _Thread_local int t_prof;
#endif
static int stage(int to)
{
    const int was = g_st_at;
    if (t_prof) {
        const uint64_t t = __rdtsc();
        g_st_cycles[was] += t - g_st_t;
        g_st_t = t, g_st_at = to;
    }
    return was;
}
static void stage_start(void)
{
    if (t_prof) g_st_t = __rdtsc(), g_st_at = ST_OTHER;
}
/* tails mixed on the title's thread since the last cost line */
static volatile uint32_t g_tail_calls, g_tail_frames;
static volatile uint64_t g_tail_cycles;

/* ---------------- enhanced audio (audiofx) ---------------- */

#define FX_TAPS 8
#define FX_CUTS 6
#define PHASES 256
static volatile int g_fx_on = 1;       /* changes on the mixer's thread only, between two periods */
static volatile int g_fx_want = -1;    /* the setting, when it changed after the start */
static int fx_enabled(void) { return g_fx_on; }
static const float g_cut[FX_CUTS] = {0.95f, 0.8f, 0.65f, 0.5f, 0.38f, 0.28f};
static float g_kern[FX_CUTS][PHASES + 1][FX_TAPS];

static double bessel_i0(double x)
{
    double sum = 1, term = 1;
    int k;
    for (k = 1; k < 30; k++) term *= (x / (2 * k)) * (x / (2 * k)), sum += term;
    return sum;
}

static void kernels(void)
{
    const double beta = 6, norm = bessel_i0(beta);
    int c, p, t;
    for (c = 0; c < FX_CUTS; c++)
        for (p = 0; p <= PHASES; p++) {
            double f = (double)p / PHASES, sum = 0, h[FX_TAPS];
            for (t = 0; t < FX_TAPS; t++) {
                double x = (t - (FX_TAPS / 2 - 1)) - f, y = g_cut[c] * x, r = x / (FX_TAPS / 2);
                double s = fabs(y) < 1e-9 ? 1 : sin(3.14159265358979 * y) / (3.14159265358979 * y);
                double w = fabs(r) >= 1 ? 0 : bessel_i0(beta * sqrt(1 - r * r)) / norm;
                h[t] = g_cut[c] * s * w, sum += h[t];
            }
            for (t = 0; t < FX_TAPS; t++) g_kern[c][p][t] = (float)(h[t] / sum); /* unity at DC */
        }
}

/* the widest cutoff not past the output's band for a sound read `step` frames a frame */
static int fx_cut(double step)
{
    double want = step > 1 ? 0.95 / step : 0.95;
    int c = 0;
    while (c < FX_CUTS - 1 && g_cut[c] > want + 1e-6) c++;
    return c;
}

static const float *fx_taps(int cut, double frac) { return g_kern[cut][(int)(frac * PHASES + 0.5)]; }

static const int g_comb_len[8] = {1215, 1293, 1390, 1476, 1548, 1623, 1695, 1760}; /* Freeverb's, at 48 kHz */
static const int g_ap_len[4] = {605, 480, 371, 245};
#define SPREAD 25
/* Two I3DL2 reverbs, as in the title's effects image: both read the I3DL2
 * send (through a splitter, gain 1 each), and four 2x1 mixers (effects 5..8,
 * one per speaker) add reverb A (input 0) and reverb B (input 1) before the
 * crosstalk effect folds them into the front pair. The title
 * crossfades the two with the mixers' gains (IDirectSound_SetEffectData,
 * offsets 0x20/0x24) and sets each reverb with XAudioSetEffectData (effects
 * 2 and 3, an I3DL2 listener); SetI3DL2Listener sets A. Read from the
 * image's state (apu_fx's parse of the downloaded image). */
typedef struct {
    float comb_buf[2][8][1760 + SPREAD], comb_store[2][8], ap_buf[2][4][605 + SPREAD];
    int comb_pos[2][8], ap_pos[2][4];
    /* the input level (lRoom + lReverb; 0: none, -10000 mB), each comb's
     * feedback for flDecayTime (RT60: g = 10^(-3 len / (T rate))) and the
     * damping for flDecayHFRatio */
    volatile float in;
    float comb_fb[8], damp;
} Reverb;
static Reverb g_rv[2];
#define FX_FIRST_MIXER 5
#define FX_REVERB_A 2
static volatile float g_mix[4][2] = {{1, 1}, {1, 1}, {1, 1}, {1, 1}}; /* FL FR BL BR x A B */
static volatile long g_mix_calls, g_rv_calls[2];
static int g_tone; /* FZ_DSOUND_TONE=1: Redline's bass/treble shelves and a quarter wider image */

static float reverb_side(Reverb *r, int s, float in)
{
    float out = 0;
    int i;
    for (i = 0; i < 8; i++) {
        int len = g_comb_len[i] + s * SPREAD, *p = &r->comb_pos[s][i];
        float y = r->comb_buf[s][i][*p];
        r->comb_store[s][i] = y * (1 - r->damp) + r->comb_store[s][i] * r->damp;
        r->comb_buf[s][i][*p] = in + r->comb_store[s][i] * r->comb_fb[i];
        if (++*p >= len) *p = 0;
        out += y;
    }
    for (i = 0; i < 4; i++) {
        int len = g_ap_len[i] + s * SPREAD, *p = &r->ap_pos[s][i];
        float b = r->ap_buf[s][i][*p];
        r->ap_buf[s][i][*p] = out + b * 0.5f;
        if (++*p >= len) *p = 0;
        out = b - out;
    }
    return out;
}

typedef struct {
    float b0, b1, b2, a1, a2;
} Biquad;
static Biquad g_low, g_high;
static float g_z[2][2][2]; /* per channel and filter: the transposed direct form II state */

static Biquad shelf(int high, double hz, double db)
{ /* RBJ cookbook shelves, slope 1 */
    double A = pow(10, db / 40), w = 2 * 3.14159265358979 * hz / AUDIO_RATE, c = cos(w), al = sin(w) / 2 * sqrt(2);
    double sa = 2 * sqrt(A) * al, b0, b1, b2, a0, a1, a2;
    Biquad q;
    if (high) {
        b0 = A * ((A + 1) + (A - 1) * c + sa), b1 = -2 * A * ((A - 1) + (A + 1) * c), b2 = A * ((A + 1) + (A - 1) * c - sa);
        a0 = (A + 1) - (A - 1) * c + sa, a1 = 2 * ((A - 1) - (A + 1) * c), a2 = (A + 1) - (A - 1) * c - sa;
    } else {
        b0 = A * ((A + 1) - (A - 1) * c + sa), b1 = 2 * A * ((A - 1) - (A + 1) * c), b2 = A * ((A + 1) - (A - 1) * c - sa);
        a0 = (A + 1) + (A - 1) * c + sa, a1 = -2 * ((A - 1) + (A + 1) * c), a2 = (A + 1) + (A - 1) * c - sa;
    }
    q.b0 = (float)(b0 / a0), q.b1 = (float)(b1 / a0), q.b2 = (float)(b2 / a0), q.a1 = (float)(a1 / a0), q.a2 = (float)(a2 / a0);
    return q;
}

static float run_bq(const Biquad *f, float *z, float x)
{
    float y = f->b0 * x + z[0];
    z[0] = f->b1 * x - f->a1 * y + z[1];
    z[1] = f->b2 * x - f->a2 * y;
    return y;
}

/* Set the reverb from I3DL2 listener values (shared by SetI3DL2Listener and
 * the effects image's own state, which a title may never change) */
static void reverb_set(Reverb *r, int32_t room, int32_t reverb, float t, float hf)
{
    int i;
    if (!(t == t) || t < 0.1f) t = 0.1f;
    if (t > 20) t = 20;
    if (!(hf == hf)) hf = 0.5f;
    for (i = 0; i < 8; i++) {
        float g = powf(10, -3.0f * (float)g_comb_len[i] / (t * AUDIO_RATE));
        r->comb_fb[i] = g > 0.98f ? 0.98f : g;
    }
    r->damp = hf >= 1 ? 0.05f : hf <= 0.1f ? 0.7f : 0.05f + 0.65f * (1 - hf) / 0.9f;
    r->in = room <= -10000 || reverb <= -10000 ? 0 : powf(10, (float)(room + reverb) / 2000.0f);
}

static void fx_init(void)
{
    const char *e = getenv("FZ_DSOUND_REVERB");
    kernels();
    g_low = shelf(0, 100, 3), g_high = shelf(1, 10000, 1.5);
    /* On the console the I3DL2 reverb is an effect of the title's DSP image,
     * and it runs with the state the image downloads until the title calls
     * SetI3DL2Listener. Forza never does in a race, yet its voices send to
     * the reverb: the image's state reads (apu_fx, the emulated path) room +
     * reverb -1004 mB, decay 1.49 s, HF ratio 0.86. Start from that;
     * FZ_DSOUND_REVERB=0 keeps the reverb silent until the title sets one. */
    reverb_set(&g_rv[0], -10000, 0, 1.49f, 0.86f);
    reverb_set(&g_rv[1], -10000, 0, 1.49f, 0.86f);
    if (!(e && e[0] == '0')) {
        reverb_set(&g_rv[0], 0, -1004, 1.49f, 0.86f);
        reverb_set(&g_rv[1], 0, -1004, 1.49f, 0.86f);
    }
}

/* One frame of sends: the reverb's left and right, then the 3D voices' own
 * left and right (mix bins 6 and 7), which reach the speakers through the
 * title's crosstalk effect. FZ_DSOUND_XTALK=0: without its filters. */
#define SENDS 4
static int g_xtalk = 1;

/* the stereo mix and its sends -> the enhanced mix */
static void fx_process(float *out, const float *send, uint32_t frames)
{
    uint32_t i;
    int k;
    float ra = g_rv[0].in * 0.015f, rb = g_rv[1].in * 0.015f;
    float al = g_mix[0][0] * 0.70710678f, ar = g_mix[1][0] * 0.70710678f; /* crosstalk's broadband gain */
    float bl = g_mix[0][1] * 0.70710678f, br = g_mix[1][1] * 0.70710678f;
    float front = g_xtalk ? 1.41421356f : 1; /* the fold of bins 6 and 7 (gain_bins) holds that gain too: the filters have their own */
    static ApuFxXtalk xtalk;
    if (!g_fx_on) return;
    if (g_xtalk) al *= 1.41421356f, ar *= 1.41421356f, bl *= 1.41421356f, br *= 1.41421356f;
    if (al == 0 && ar == 0) ra = 0;
    if (bl == 0 && br == 0) rb = 0;
    for (i = 0; i < frames; i++) {
        float *o = out + (size_t)i * 2;
        float in = send[SENDS * i] + send[SENDS * i + 1], x = front * send[SENDS * i + 2], y = front * send[SENDS * i + 3];
        if (ra > 0) {
            float l = reverb_side(&g_rv[0], 0, in * ra), r = reverb_side(&g_rv[0], 1, in * ra);
            x += al * l, y += ar * r;
        }
        if (rb > 0) {
            float l = reverb_side(&g_rv[1], 0, in * rb), r = reverb_side(&g_rv[1], 1, in * rb);
            x += bl * l, y += br * r;
        }
        if (g_xtalk) apu_fx_xtalk(&xtalk, &x, &y);
        o[0] += x, o[1] += y;
        if (g_tone) {
            float m = (o[0] + o[1]) * 0.5f, s = (o[0] - o[1]) * 0.5f * 1.25f; /* a quarter wider */
            o[0] = m + s, o[1] = m - s;
            for (k = 0; k < 2; k++) o[k] = run_bq(&g_high, g_z[k][1], run_bq(&g_low, g_z[k][0], o[k]));
        }
    }
}

/* ---------------- voices ---------------- */

#define MAX_VOICES 4096 /* a race creates about 1,100 buffers */
#define DIR_TAPS 31
#define DIR_HIST 80 /* taps and the longest delay between the ears */
typedef struct {
    /* What the mixer reads every period comes first (464 bytes up to
     * dir_tar), the large arrays last: fewer cache lines per voice for the
     * first period of a burst, whose caches the game's frame has emptied. */
    uint32_t obj; /* guest object; 0: free */
    int kind;
    uint16_t tag, channels, align, bits; /* WAVEFORMATEX */
    uint32_t rate, freq;                 /* the format's rate; the playback rate SetFrequency/SetPitch chose (0: rate) */
    int playing, looping, paused;
    int fading;       /* going silent: the gains run down to nothing over this period */
    int heard;        /* mixed in the last period, at the gains in last_g */
    float last_g[3];  /* left, right, reverb send */
    int dir_on, dir_at, dir_step; /* a voice's own direction filter (dir_tar below) */
    float dir_itd_tar, dir_itd;   /* its delay, where it goes and where it is: > 0 the left ear's */
    uint32_t dir_key, dir_was; /* the light path's: the direction it shares a filter for, and the last period's; 0: none */
    float want, src;     /* the light path's masking: gains as power without it, the sound's own power */
    uint32_t age;              /* periods mixed since it started */
    int masked;
    uint32_t attack, release; /* SetEG's amplitude envelope, in output frames (0: at once) */
    float env;        /* how far the attack has come, 0..1 */
    double pos; /* in frames: from the play region's start, or into the stream's oldest unplayed packet */
    uint32_t region_start, region_len, loop_start, loop_len; /* bytes, as the API gives them; length 0: to the end;
                                                                the loop counts from the play region's start */
    /* What the calls set, worked out (setup()): the title makes them once a
     * frame, the mixer runs 187 times a second. */
    uint32_t set_gen;
    uint32_t stamp;   /* g_stamp at the last call that changed this voice (FZ_DSOUND_SETGEN) */
    uint32_t set_key; /* what set_gen takes once gains() has the direction */
    double set_step;
    float set_g[2], set_shelf;
    float energy; /* sum of squares mixed since the last voice report */
    uint32_t cache_addr[2]; /* ADPCM: the last two blocks decoded (resampling reads across a block's edge) */
    int cache_next;
    float volume;
    uint32_t out;     /* the mixin buffer this voice feeds (SetOutputBuffer); 0: the speakers */
    int is3d, mode3d; /* has a 3D position; DS3DMODE_NORMAL 0, HEADRELATIVE 1, DISABLE 2 */
    float pos3d[3], min_dist, max_dist;
    int ncurve; /* SetRolloffCurve: attenuation from min to max distance, replacing min/distance */
    float vel3d[3], doppler;                            /* SetVelocity (m/s), SetDopplerFactor */
    float cone_dir[3], cone_in, cone_out, cone_outside; /* SetConeOrientation, SetConeAngles (degrees), outside gain */
    float direct, direct_hf; /* SetI3DL2Source: direct-path gain, and its extra loss at 5 kHz in 1/100 dB */
    float room;              /* and its room (reverb) send, -1: none set */
    float lp[2], px[2];      /* that loss's shelf state, output and input */
    /* SetFilter (DSFILTERDESC), as the voice processor runs it after the
     * resampling: DLS2 resonant low-pass (modes 1, 3: FCA's low word the
     * cutoff as 4096 log2(2 sin(pi f / 48000)), high word the damping /
     * 0x8000; a stereo voice's right channel FCB) and one peaking band (modes
     * 2, 3, mono 2D voices: FCB's low word the centre in the same code, high
     * word the gain, dwQCoefficient the width). 3D voices take FCB as their
     * I3DL2 poles instead: left to the I3DL2 shelf above. */
    int ctrl3d;
    int lpf, peq;
    float lp_f[2], lp_q[2], lp_s[2][2]; /* per channel: coefficient, damping; band and low-pass state */
    float peq_gk, peq_a1, peq_a2, peq_a3, peq_s[2];
    int nbins;               /* mix bins (speaker outputs) and their volumes; none: front left and right at full */
    uint32_t bin[8];
    float bin_volume[8];
    float headroom; /* the voice's headroom as a gain: 2D voices -6 dB, 3D voices and submix destinations 0 dB */
    /* Set3DVoiceData: the levels the title's own 3D calculator gave (vd set) */
    int vd;
    float vd_az, vd_el;    /* the voice data's azimuth (right positive) and elevation, degrees */
    float vd_gain;         /* distance, cone, front/rear and I3DL2 direct, as a gain */
    float vd_room;         /* the I3DL2 room (reverb) send, as a gain */
    double vd_pitch;       /* Doppler, as a rate factor */
    /* A 3D voice's direction filter (dir_run): the title's responses for where
     * the voice is now, what is in use on the way there, and the voice's last
     * samples, each twice, so a run back from any of them is contiguous. */
    float dir_tar[2][32], dir_cur[2][32]; /* newest sample last */
    float dir_hist[2 * DIR_HIST];
    float curve[32];       /* SetRolloffCurve's points */
    int32_t vdraw[14];     /* the voice data as last given, field by field (see set_voice_data) */
    union {
        int16_t s[65 * 6];
        float line[65][2]; /* mono: see adpcm_mono */
    } cache[2];
} Voice;
static Voice g_voices[MAX_VOICES];
/* Voices that may be sounding: set where one starts, cleared by the mixer when
 * it finds it silent. A race has 1,100 voices of 3 KB, some 60 of them playing:
 * looking at each every period was a cache miss apiece. Lock held. */
static uint8_t g_hot[MAX_VOICES];
#define HOT(v) (g_hot[(v) - g_voices] = 1)
static CRITICAL_SECTION g_lock;
/* What a voice's set-up (setup(), direction()) reads may have changed. Without
 * FZ_DSOUND_SETGEN every call moves g_set_gen, and every voice is worked out
 * again; with it a call stamps the voice it changes, and only calls that
 * change what every voice reads (a mix bin's headroom, a voice released from
 * a chain) move g_set_gen. Both come from one counter, so a voice's newest
 * stamp down its chain says whether its set-up is current. Lock held. */
static uint32_t g_stamp = 1, g_set_gen = 1;
static void mark(Voice *v)
{
    if (g_sw_setgen && v) v->stamp = ++g_stamp;
    else if (!g_sw_setgen) g_set_gen = ++g_stamp;
}
#define LOCK_V(v) (EnterCriticalSection(&g_lock), mark(v))                      /* changes this voice */
#define LOCK_ALL() (EnterCriticalSection(&g_lock), (void)(g_set_gen = ++g_stamp)) /* changes what any voice may read */
#define LOCK_KEEP() (EnterCriticalSection(&g_lock), (void)(g_sw_setgen ? 0 : (g_set_gen = ++g_stamp))) /* changes none of it */
#define LOCK_MIXER() EnterCriticalSection(&g_lock) /* changes none of that */
#define UNLOCK() LeaveCriticalSection(&g_lock)

static Voice *voice(uint32_t o)
{
    uint32_t i = o ? MEM32(o + O_VOICE) : 0;
    return i && i <= MAX_VOICES && g_voices[i - 1].obj == o ? &g_voices[i - 1] : NULL;
}

/* A block holds 64 frames: the header's and 63 nibbles; the last nibble is
 * padding (the XDK encoder's block is 64, and on the title's wave banks the
 * 64th frame runs on into the next block as smoothly as inside one). Played
 * as a 65th it put a false sample into every block of every effect. */
#define ADPCM_FRAMES 64

static uint32_t to_frames(const Voice *v, uint32_t bytes)
{
    if (!v->align) return 0;
    return v->tag == WAVE_FORMAT_XBOX_ADPCM ? bytes / v->align * ADPCM_FRAMES : bytes / v->align;
}
static uint32_t to_bytes(const Voice *v, uint32_t frames)
{
    return v->tag == WAVE_FORMAT_XBOX_ADPCM ? frames / ADPCM_FRAMES * v->align : frames * v->align;
}

/* Xbox ADPCM: IMA ADPCM in 36-byte blocks per channel (a 4-byte header with
 * the first sample and the step index, then 64 nibbles, low first, of which
 * 63 are played), channels interleaved by 4-byte words. */
static const int16_t g_ima_step[89] = {
    7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45, 50, 55, 60, 66, 73, 80, 88, 97, 107,
    118, 130, 143, 157, 173, 190, 209, 230, 253, 279, 307, 337, 371, 408, 449, 494, 544, 598, 658, 724, 796, 876, 963,
    1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066, 2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871, 5358, 5894,
    6484, 7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794,
    32767};
static const int8_t g_ima_index[16] = {-1, -1, -1, -1, 2, 4, 6, 8, -1, -1, -1, -1, 2, 4, 6, 8};

static void adpcm_block(const uint8_t *in, int ch, int16_t *out)
{
    int c, i;
    for (c = 0; c < ch; c++) {
        int pred = (int16_t)(in[4 * c] | in[4 * c + 1] << 8), idx = in[4 * c + 2] > 88 ? 88 : in[4 * c + 2];
        out[c] = (int16_t)pred;
        for (i = 0; i < 64; i++) {
            const uint8_t *word = in + 4 * ch + ((i / 8) * ch + c) * 4;
            int nib = (word[(i % 8) / 2] >> ((i & 1) * 4)) & 15, step = g_ima_step[idx], diff = step >> 3;
            if (nib & 4) diff += step;
            if (nib & 2) diff += step >> 1;
            if (nib & 1) diff += step >> 2;
            pred += nib & 8 ? -diff : diff;
            pred = pred < -32768 ? -32768 : pred > 32767 ? 32767 : pred;
            idx += g_ima_index[nib];
            idx = idx < 0 ? 0 : idx > 88 ? 88 : idx;
            out[(i + 1) * ch + c] = (int16_t)pred;
        }
    }
}

/* frame n of the sound at guest address `data`, as left and right */
/* A mono block through one table (for each step and code, the change and the
 * next step) into the straight lines between its frames: at place p in the
 * block, with i = (int)p, the sound is line[i][0] + line[i][1] * p. So the
 * resampler needs no conversions, and four frames are one multiply and add.
 * The last line ends at the next block's first frame, which is its header. */
static void adpcm_mono(const uint8_t *in, uint32_t align, float line[65][2])
{
    static struct { float d; int next; } tab[89][16];
    const uint8_t *p = in + 4, *end = in + 36, *after = in + align;
    const __m128 scale = _mm_set_ss(1.0f / 32768.0f), lo = _mm_set_ss(-32768), hi = _mm_set_ss(32767);
    __m128 s = _mm_cvtsi32_ss(_mm_setzero_ps(), (int16_t)(in[0] | in[1] << 8));
    int k = in[2] > 88 ? 88 : in[2], i = 0;
    if (tab[88][0].d == 0) {
        int c;
        for (i = 0; i < 89; i++)
            for (c = 0; c < 16; c++) {
                int st = g_ima_step[i], d = st >> 3, n = i + g_ima_index[c];
                if (c & 1) d += st >> 2;
                if (c & 2) d += st >> 1;
                if (c & 4) d += st;
                tab[i][c].d = (float)(c & 8 ? -d : d), tab[i][c].next = n < 0 ? 0 : n > 88 ? 88 : n;
            }
        i = 0;
    }
    for (; p < end; p++) {
        int c = *p, h;
        for (h = 0; h < 2; h++, c >>= 4, i++) {
            __m128 a = s, d;
            if (i == ADPCM_FRAMES - 1) s = _mm_cvtsi32_ss(s, (int16_t)(after[0] | after[1] << 8));
            else {
                s = _mm_add_ss(s, _mm_load_ss(&tab[k][c & 15].d)), k = tab[k][c & 15].next;
                s = _mm_min_ss(_mm_max_ss(s, lo), hi);
            }
            d = _mm_mul_ss(_mm_sub_ss(s, a), scale);
            _mm_store_ss(&line[i][1], d);
            _mm_store_ss(&line[i][0], _mm_sub_ss(_mm_mul_ss(a, scale), _mm_mul_ss(d, _mm_cvtsi32_ss(_mm_setzero_ps(), i))));
        }
    }
}

static float (*adpcm_at(Voice *v, uint32_t block))[2]
{
    int k = v->cache_addr[0] == block ? 0 : v->cache_addr[1] == block ? 1 : -1;
    if (k < 0) {
        k = v->cache_next, v->cache_next ^= 1;
        adpcm_mono(HOSTP(block), v->align, v->cache[k].line);
        v->cache_addr[k] = block;
    }
    return v->cache[k].line;
}

/* a block of ADPCM with two or more channels, decoded: frame i, channel c at [i * ch + c] */
static const int16_t *adpcm_frames(Voice *v, uint32_t block, int ch)
{
    int k = v->cache_addr[0] == block ? 0 : v->cache_addr[1] == block ? 1 : -1;
    if (k < 0) {
        k = v->cache_next, v->cache_next ^= 1;
        adpcm_block(HOSTP(block), ch, v->cache[k].s);
        v->cache_addr[k] = block;
    }
    return v->cache[k].s;
}

static void fetch(Voice *v, uint32_t data, uint32_t n, float *l, float *r)
{
    int ch = v->channels < 1 ? 1 : v->channels > 6 ? 6 : v->channels, c;
    float s[6];
    if (v->tag == WAVE_FORMAT_XBOX_ADPCM) {
        uint32_t block = data + n / ADPCM_FRAMES * v->align;
        const int16_t *frames;
        if (ch == 1) {
            const float *line = adpcm_at(v, block)[n % ADPCM_FRAMES];
            *l = *r = line[0] + line[1] * (float)(n % ADPCM_FRAMES);
            return;
        }
        frames = adpcm_frames(v, block, ch);
        for (c = 0; c < ch; c++) s[c] = frames[(n % ADPCM_FRAMES) * ch + c] / 32768.0f;
    } else if (v->bits == 8) {
        const uint8_t *p = HOSTP(data + n * v->align);
        for (c = 0; c < ch; c++) s[c] = (p[c] - 128) / 128.0f;
    } else {
        const int16_t *p = (const int16_t *)HOSTP(data + n * v->align);
        for (c = 0; c < ch; c++) s[c] = p[c] / 32768.0f;
    }
    if (ch == 1) *l = *r = s[0];
    else if (ch < 6) *l = s[0], *r = s[1];
    else *l = s[0] + 0.7f * (s[2] + s[4]), *r = s[1] + 0.7f * (s[2] + s[5]); /* FL FR C LFE SL SR */
}

/* 3D: attenuation by distance (the rolloff curve, else min/distance) and
 * the direction filter, with the listener at the origin facing +z
 * (DirectSound is left-handed: +x right) */
static float dist3d(const Voice *v, float d)
{
    float g;
    float lo = v->min_dist, hi = v->max_dist > lo ? v->max_dist : lo;
    if (v->ncurve) { /* the points sit evenly up to the maximum distance, after an implied 1 at the minimum */
        float t = d <= lo ? 0 : d >= hi ? 1 : (d - lo) / (hi - lo), x = t * v->ncurve;
        int i = (int)x;
        if (i >= v->ncurve) g = v->curve[v->ncurve - 1];
        else g = (i ? v->curve[i - 1] : 1) + (v->curve[i] - (i ? v->curve[i - 1] : 1)) * (x - i);
    } else {
        g = lo / (d < lo ? lo : d > hi ? hi : d);
    }
    if ((v->cone_in < 360 || v->cone_outside != 1) && d > 1e-3f) { /* cone: by the angle off its axis to the listener */
        float dl = sqrtf(v->cone_dir[0] * v->cone_dir[0] + v->cone_dir[1] * v->cone_dir[1] + v->cone_dir[2] * v->cone_dir[2]);
        float cosang = dl > 0 ? -(v->cone_dir[0] * v->pos3d[0] + v->cone_dir[1] * v->pos3d[1] + v->cone_dir[2] * v->pos3d[2]) / (dl * d) : 1;
        float ang = acosf(cosang < -1 ? -1 : cosang > 1 ? 1 : cosang) * 57.29578f, in = v->cone_in / 2, out = v->cone_out / 2;
        float t = ang <= in ? 0 : ang >= out || out <= in ? 1 : (ang - in) / (out - in);
        g *= powf(v->cone_outside, t); /* linear in dB between the inside and outside angles */
    }
    return g;
}

/* Direction. The console filters a 3D voice with the head-related responses
 * the title carries: 31 taps per ear and a delay for the far one. The same
 * table is used here, read from the title's own data as its lookup
 * (0x3F5C71) reads it: elevation in steps of 6 degrees, azimuth of 3, 6 or
 * 12. A pair's first response is the far ear's (the left one's for a source to
 * the right): it holds the delay and has the highs the head takes away.
 * From ahead the lows are quieter than from behind, the highs about level. */
#define DIR_INDEX 0x40EF48u /* 16 bits: [azimuth / 3][(elevation + 90) / 6], the response's number */
#define DIR_TABLE 0x3FD988u /* 32 bytes each: the taps as sign and magnitude, then the delay */
#define DIR_LEVEL (1.0f / (128 * 6)) /* apu_state.h, HRTF_COEFF_SCALE */
static const uint8_t *dir_pair(float az, float el)
{
    int e = (int)(el + (el < 0 ? -3.0f : 3.0f)) / 6 * 6, ae = e < 0 ? -e : e, a;
    uint32_t at;
    az = fabsf(az);
    if (ae >= 90) a = 0;
    else if (ae > 60) a = (int)(az + 6) / 12 * 12;
    else if (ae > 30) a = (int)(az + 3) / 6 * 6;
    else a = (int)(az + 1.5f) / 3 * 3;
    a /= 3, e = (e + 90) / 6;
    if (a > 60) a = 0;
    if (e < 0 || e > 30) e = 0;
    at = DIR_INDEX + 2u * (uint32_t)(a * 31 + e);
    return (const uint8_t *)XBOX_PTR(DIR_TABLE + 32u * MEM16(at));
}
static void dir_taps(const uint8_t *p, int far_, float tar[2][32], float *itd)
{
    int k, c; /* 0 left, 1 right */
    for (c = 0; c < 2; c++) {
        const uint8_t *t = c == far_ ? p : p + 32;
        for (k = 0; k < DIR_TAPS; k++) tar[c][DIR_TAPS - k] = (t[k] & 0x80 ? -(float)(t[k] & 0x7F) : (float)t[k]) * DIR_LEVEL;
        tar[c][0] = 0;
    }
    *itd = far_ ? -(float)p[31] : p[31]; /* above 0 the left ear waits */
}
/* Whether a voice goes through a filter it shares (the light path, below). */
static int dir_shared(const Voice *v) { return !fx_enabled() && v->channels == 1 && v->fading != 2; }
static void dir_set(Voice *v, float az, float el)
{
    const uint8_t *p = dir_pair(az, el);
    if (dir_shared(v)) {
        v->dir_key = 1 + 2 * (uint32_t)((p - (const uint8_t *)XBOX_PTR(DIR_TABLE)) / 32) + (az < 0);
        v->dir_on = 0;
        return;
    }
    v->dir_key = 0;
    dir_taps(p, az < 0, v->dir_tar, &v->dir_itd_tar);
    if (!v->dir_on) { /* its first period: no way to go */
        memcpy(v->dir_cur, v->dir_tar, sizeof v->dir_cur);
        memset(v->dir_hist, 0, sizeof v->dir_hist);
        v->dir_itd = v->dir_itd_tar, v->dir_on = 1, v->dir_step = 0;
    }
}
static float dir_dot(const float *h, const float *x)
{
    __m128 a = _mm_mul_ps(_mm_loadu_ps(h), _mm_loadu_ps(x)), b = _mm_mul_ps(_mm_loadu_ps(h + 4), _mm_loadu_ps(x + 4));
    float o[4];
    int k;
    for (k = 8; k < 32; k += 8) {
        a = _mm_add_ps(a, _mm_mul_ps(_mm_loadu_ps(h + k), _mm_loadu_ps(x + k)));
        b = _mm_add_ps(b, _mm_mul_ps(_mm_loadu_ps(h + k + 4), _mm_loadu_ps(x + k + 4)));
    }
    _mm_storeu_ps(o, _mm_add_ps(a, b));
    return o[0] + o[1] + o[2] + o[3];
}
/* One sample in, one for each ear out. */
static void dir_run(Voice *v, float x, float *l, float *r)
{
    int far_, d;
    float t, f, *y[2], *now;
    if ((v->dir_step++ & 15) == 0) { /* toward the target over ~2 ms, so a moving voice does not click */
        __m128 k = _mm_set1_ps(0.149f);
        int c, i;
        for (c = 0; c < 2; c++)
            for (i = 0; i < 32; i += 4) {
                __m128 cur = _mm_loadu_ps(v->dir_cur[c] + i);
                _mm_storeu_ps(v->dir_cur[c] + i, _mm_add_ps(cur, _mm_mul_ps(k, _mm_sub_ps(_mm_loadu_ps(v->dir_tar[c] + i), cur))));
            }
        v->dir_itd += 0.149f * (v->dir_itd_tar - v->dir_itd);
    }
    v->dir_at = v->dir_at + 1 < DIR_HIST ? v->dir_at + 1 : 0;
    v->dir_hist[v->dir_at] = v->dir_hist[v->dir_at + DIR_HIST] = x;
    now = v->dir_hist + v->dir_at + DIR_HIST - 31;
    y[0] = l, y[1] = r;
    far_ = v->dir_itd < 0, t = fabsf(v->dir_itd), d = (int)t, f = t - d;
    *y[!far_] = dir_dot(v->dir_cur[!far_], now);
    *y[far_] = dir_dot(v->dir_cur[far_], now - d) * (1 - f);
    if (f > 0) *y[far_] += dir_dot(v->dir_cur[far_], now - d - 1) * f;
}
/* Where a voice is: its own direction, or that of the first 3D voice it feeds. */
static void direction(Voice *v)
{
    const Voice *c = v;
    int depth;
    for (depth = 0; c && depth < 5; depth++, c = c->out ? voice(c->out) : NULL) {
        const float *q = c->pos3d;
        if (c->vd) {
            dir_set(v, c->vd_az, c->vd_el);
            return;
        }
        if (c->is3d && c->mode3d != 2) {
            float flat = sqrtf(q[0] * q[0] + q[2] * q[2]);
            dir_set(v, flat > 1e-3f ? atan2f(q[0], q[2]) * 57.29578f : 0, flat > 1e-3f || q[1] != 0 ? atan2f(q[1], flat) * 57.29578f : 0);
            return;
        }
    }
    v->dir_on = 0, v->dir_key = 0;
}

/* distance and cone; the direction is a filter (above) */
static void gain3d(const Voice *v, float *l, float *r)
{
    *l = *r = 1;
    if (v->vd) *l = *r = v->vd_gain;
    else if (v->is3d && v->mode3d != 2)
        *l = *r = dist3d(v, sqrtf(v->pos3d[0] * v->pos3d[0] + v->pos3d[1] * v->pos3d[1] + v->pos3d[2] * v->pos3d[2]));
}

/* Doppler (head-relative, so the velocity is the source's relative to the
 * listener): the pitch falls with the speed away from the listener,
 * f' = f c / (c + v_r * factor) */
static double doppler(const Voice *v)
{
    double ratio = 1;
    int depth;
    for (depth = 0; v && depth < 5; depth++, v = v->out ? voice(v->out) : NULL) {
        float d = sqrtf(v->pos3d[0] * v->pos3d[0] + v->pos3d[1] * v->pos3d[1] + v->pos3d[2] * v->pos3d[2]), vr;
        if (v->vd) {
            ratio *= v->vd_pitch;
            continue;
        }
        if (!v->is3d || v->mode3d == 2 || !v->doppler || d < 1e-3f) continue;
        vr = (v->vel3d[0] * v->pos3d[0] + v->vel3d[1] * v->pos3d[1] + v->vel3d[2] * v->pos3d[2]) / d * v->doppler;
        vr = vr < -170 ? -170 : vr > 170 ? 170 : vr; /* kept well short of the speed of sound */
        ratio *= 343.3 / (343.3 + vr);
    }
    return ratio;
}

/* I3DL2's high-frequency loss is a level for the highs (reference 5 kHz), so
 * it is a first-order high shelf: y = lp + g (x - lp), lp the bilinear
 * one-pole low-pass at 2.5 kHz. Returns g; 1: off */
#define SHELF_B 0.141705f /* K / (1 + K), K = tan(pi 2500 / 48000) */
#define SHELF_C 0.716590f /* (1 - K) / (1 + K) */
static float hf_gain(float mb) { return mb > -1 ? 1 : powf(10, mb / 2000); }

/* the direct path's high-frequency loss down the voice's chain, in 1/100 dB */
static float hf_loss(const Voice *v)
{
    float mb = 0;
    int depth;
    for (depth = 0; v && depth < 5; depth++, v = v->out ? voice(v->out) : NULL) mb += v->direct_hf;
    return mb;
}

/* SetMixBinHeadroom: each mix bin's headroom, n steps of 6 dB (DSHEADROOM,
 * 0..7, default 1) taken off what reaches the speakers */
static float g_bin_headroom[32] = {
    0.5f, 0.5f, 0.5f, 0.5f, 0.5f, 0.5f, 0.5f, 0.5f, 0.5f, 0.5f, 0.5f, 0.5f, 0.5f, 0.5f, 0.5f, 0.5f,
    0.5f, 0.5f, 0.5f, 0.5f, 0.5f, 0.5f, 0.5f, 0.5f, 0.5f, 0.5f, 0.5f, 0.5f, 0.5f, 0.5f, 0.5f, 0.5f};

/* Mix bins folded to stereo: each side takes its loudest bin (front, back and
 * the 3D front/back bins), the centre counts 0.707 and LFE 0.5 on both; I3DL2
 * and effect sends (10 and up) are dropped. Taking the loudest bin, not the
 * sum, keeps a submix that feeds several bins of one side at unity. */
static void gain_bins(const Voice *v, float *l, float *r)
{
    static const float side[10][2] = {{1, 0}, {0, 1}, {0.707f, 0.707f}, {0.5f, 0.5f}, {1, 0}, {0, 1},
                                      {0.707f, 0}, {0, 0.707f}, {0.707f, 0}, {0, 0.707f}};
    int i;
    if (!v->nbins) { /* a 3D voice's own are the 3D front pair */
        int b = v->vd || (v->is3d && v->mode3d != 2) ? 6 : 0;
        *l = v->out ? 1 : side[b][0] * g_bin_headroom[b];
        *r = v->out ? 1 : side[b + 1][1] * g_bin_headroom[b + 1];
        return;
    }
    *l = *r = 0;
    for (i = 0; i < v->nbins; i++)
        if (v->bin[i] < 10) {
            float h = v->out ? 1 : g_bin_headroom[v->bin[i]];
            float gl = side[v->bin[i]][0] * v->bin_volume[i] * h, gr = side[v->bin[i]][1] * v->bin_volume[i] * h;
            *l = gl > *l ? gl : *l;
            *r = gr > *r ? gr : *r;
        }
}

/* left and right gain: the voice's volume, mix bins and 3D placement, times
 * those of the mixin buffers it feeds */
static void gain(const Voice *v, float *l, float *r)
{
    float gl, gr, bl, br, m;
    int depth;
    *l = *r = 1;
    for (depth = 0; v && depth < 5; depth++, v = v->out ? voice(v->out) : NULL) {
        gain3d(v, &gl, &gr);
        gain_bins(v, &bl, &br);
        /* with voice data the I3DL2 direct level is in vd_gain */
        m = v->volume * v->headroom * (v->vd ? 1 : v->direct);
        *l *= m * gl * bl, *r *= m * gr * br;
    }
}

/* DSMIXBINS: dwMixBinCount, lpMixBinVolumePairs -> {dwMixBin, lVolume (1/100
 * dB)}. replace: SetMixBins (the list itself), else SetMixBinVolumes (only the
 * volumes of bins already listed) */
static void set_mixbins(Voice *v, uint32_t mb, int replace)
{
    uint32_t n = mb ? MEM32(mb) : 0, pairs = mb ? MEM32(mb + 4) : 0, i;
    if (!v || !mb) return;
    if (replace) v->nbins = 0;
    for (i = 0; i < n && i < 8; i++) {
        uint32_t bin = MEM32(pairs + 8 * i);
        float vol = powf(10, (int32_t)MEM32(pairs + 8 * i + 4) / 2000.0f);
        int k;
        for (k = 0; k < v->nbins && v->bin[k] != bin; k++) {}
        if (k == v->nbins && (!replace || k == 8)) continue;
        if (k == v->nbins) v->bin[v->nbins++] = bin;
        v->bin_volume[k] = vol;
    }
    if (dslog() > 1) {
        fprintf(stderr, "[DSOUND] %s %08X:", replace ? "SetMixBins" : "SetMixBinVolumes", v->obj);
        for (i = 0; i < n && i < 8; i++)
            fprintf(stderr, " bin %u vol %d", MEM32(pairs + 8 * i), (int32_t)MEM32(pairs + 8 * i + 4));
        fprintf(stderr, "\n");
    }
}

static double step(const Voice *v) { return (double)(v->freq ? v->freq : v->rate) / AUDIO_RATE * doppler(v); }

typedef struct {
    float g[2], send;
    float dg[2], dsend; /* change per frame */
} Gains;

/* the reverb send: volumes and distance down the chain, times the room level
 * where one is set (else none) */
static float send_gain(const Voice *v)
{
    float g = 1;
    int any = 0, depth;
    for (depth = 0; v && depth < 5; depth++, v = v->out ? voice(v->out) : NULL) {
        g *= v->volume * v->headroom;
        if (v->vd) {
            g *= v->vd_room, any = 1;
            continue;
        }
        if (v->is3d && v->mode3d != 2)
            g *= dist3d(v, sqrtf(v->pos3d[0] * v->pos3d[0] + v->pos3d[1] * v->pos3d[1] + v->pos3d[2] * v->pos3d[2]));
        if (v->room >= 0) g *= v->room, any = 1;
    }
    return any ? g : 0;
}

/* The gains of the coming frames: a straight line from where the last period
 * ended to what the title has set since. A step at the period's edge is a
 * click, and a 3D voice's gain changes with every frame the title draws. A
 * voice that was silent starts through its attack. */
/* The voice's step, level, shelf and direction, if a call was made since. */
/* The newest change to what a voice's set-up reads: its own and those of the
 * mixin buffers down its chain, and the changes every voice reads. */
static uint32_t set_key(const Voice *v)
{
    uint32_t key = g_set_gen;
    int depth;
    if (!g_sw_setgen) return key;
    for (depth = 0; v && depth < 5; depth++, v = v->out ? voice(v->out) : NULL)
        if (v->stamp > key) key = v->stamp;
    return key;
}
static void setup(Voice *v)
{
    const uint32_t key = set_key(v);
    if (v->set_gen == key && v->heard) return;
    v->set_step = step(v);
    v->set_shelf = hf_gain(hf_loss(v));
    gain(v, &v->set_g[0], &v->set_g[1]);
    v->set_gen = 0, v->set_key = key; /* gains() takes the direction, and marks it done */
}
static void gains(Voice *v, Gains *G, uint32_t frames)
{
    float to[3] = {0, 0, 0}, from;
    int i;
    if (v->fading == 2) memcpy(to, v->last_g, sizeof to); /* tail() shapes it */
    else if (!v->fading) {
        to[0] = v->set_g[0], to[1] = v->set_g[1];
        to[2] = fx_enabled() ? send_gain(v) : 0;
        if (!v->heard) {
            from = v->env = v->attack ? 0.0f : 1.0f;
            for (i = 0; i < 3; i++) v->last_g[i] = to[i] * from;
            /* nothing of the sound the voice played before */
            memset(v->px, 0, sizeof v->px), memset(v->lp, 0, sizeof v->lp);
            memset(v->lp_s, 0, sizeof v->lp_s), memset(v->peq_s, 0, sizeof v->peq_s);
            v->dir_on = 0, v->dir_key = v->dir_was = 0;
            v->age = 0, v->src = 0, v->masked = 0;
        }
        v->dir_was = v->dir_key;
        if (!v->set_gen) direction(v), v->set_gen = v->set_key;
        if (v->env < 1) {
            v->env += (float)frames / v->attack;
            if (v->env > 1) v->env = 1;
            for (i = 0; i < 3; i++) to[i] *= v->env;
        }
        v->want = to[0] * to[0] + to[1] * to[1];
        if (v->masked) memset(to, 0, sizeof to);
    }
    G->g[0] = v->last_g[0], G->g[1] = v->last_g[1], G->send = v->last_g[2];
    G->dg[0] = (to[0] - G->g[0]) / frames, G->dg[1] = (to[1] - G->g[1]) / frames;
    G->dsend = (to[2] - G->send) / frames;
    memcpy(v->last_g, to, sizeof to);
    v->heard = 1;
}

/* one interpolated frame into the output: through the direct path's high
 * shelf (gain g, 1: none), then the gains, and into the reverb sends */
static float svf_lp(float *st, float f, float q, float in)
{ /* st: band, low */
    float h = in - st[1] - q * st[0];
    st[0] += f * h;
    st[1] += f * st[0];
    if (st[0] < 1e-20f && st[0] > -1e-20f) st[0] = 0;
    if (st[1] < 1e-20f && st[1] > -1e-20f) st[1] = 0;
    return st[1];
}

static float peq_run(Voice *v, float x)
{ /* a trapezoidal state-variable band, normalised to unity at its centre */
    float v3 = x - v->peq_s[1];
    float v1 = v->peq_a1 * v->peq_s[0] + v->peq_a2 * v3;
    float v2 = v->peq_s[1] + v->peq_a2 * v->peq_s[0] + v->peq_a3 * v3;
    v->peq_s[0] = 2 * v1 - v->peq_s[0];
    v->peq_s[1] = 2 * v2 - v->peq_s[1];
    if (v->peq_s[0] < 1e-20f && v->peq_s[0] > -1e-20f) v->peq_s[0] = 0;
    if (v->peq_s[1] < 1e-20f && v->peq_s[1] > -1e-20f) v->peq_s[1] = 0;
    return x + v->peq_gk * v1;
}

static void emit(Voice *v, float *out, float l, float r, Gains *G, float g, float *send)
{
    if (v->lpf) {
        l = svf_lp(v->lp_s[0], v->lp_f[0], v->lp_q[0], l);
        r = v->channels == 1 ? l : svf_lp(v->lp_s[1], v->lp_f[1], v->lp_q[1], r);
    }
    if (v->peq) l = r = peq_run(v, l);
    if (g < 1) {
        float yl = SHELF_B * (l + v->px[0]) + SHELF_C * v->lp[0], yr = SHELF_B * (r + v->px[1]) + SHELF_C * v->lp[1];
        v->px[0] = l, v->px[1] = r, v->lp[0] = yl, v->lp[1] = yr;
        l = yl + g * (l - yl);
        r = yr + g * (r - yr);
    }
    if (send) send[0] += G->send * l, send[1] += G->send * r;
    if (v->dir_on) {
        dir_run(v, v->channels == 1 ? l : 0.5f * (l + r), &l, &r);
        if (send) out = send + 2;
    }
    out[0] += G->g[0] * l;
    out[1] += G->g[1] * r;
    v->energy += (G->g[0] * l) * (G->g[0] * l) + (G->g[1] * r) * (G->g[1] * r);
    G->g[0] += G->dg[0], G->g[1] += G->dg[1], G->send += G->dsend;
}

/* Enhanced resampling: the source frames this stretch reads, gathered once in
 * play order (past a loop's end its start again, past the sound's end
 * silence), then each output frame from FX_TAPS of them */
static void mix_buffer_hq(Voice *v, float *out, uint32_t frames, Gains *G, float a, float *send,
                          uint32_t data, uint32_t end, uint32_t lstart, uint32_t lend)
{
    static float src[2 * 4200];
    double dt = step(v);
    int cut = fx_cut(dt);
    uint32_t done;
    for (done = 0; done < frames;) {
        uint32_t stop = v->looping ? lend : end, chunk = frames - done < 256 ? frames - done : 256, i;
        long base, count_, k;
        if (v->pos >= stop) {
            if (!v->looping) {
                v->playing = 0;
                v->pos = 0;
                return;
            }
            v->pos = lstart + fmod(v->pos - lstart, lend - lstart);
        }
        base = (long)v->pos - (FX_TAPS / 2 - 1), count_ = (long)(v->pos + chunk * dt) - base + FX_TAPS + 1;
        if (count_ > 4200) count_ = 4200; /* dt < 16: 256 * 16 + 10 fits */
        for (k = 0; k < count_; k++) {
            long idx = base + k;
            if (v->looping && idx >= (long)lend) idx = lstart + (idx - lstart) % (lend - lstart);
            if (idx < 0 || (!v->looping && idx >= (long)end)) src[2 * k] = src[2 * k + 1] = 0;
            else fetch(v, data, (uint32_t)idx, &src[2 * k], &src[2 * k + 1]);
        }
        for (i = 0; i < chunk; i++, done++) {
            long n;
            const float *h, *s;
            float l = 0, r = 0;
            int t;
            if (!v->looping && v->pos >= end) {
                v->playing = 0;
                v->pos = 0;
                return;
            }
            n = (long)v->pos;
            h = fx_taps(cut, v->pos - n), s = src + 2 * (n - (FX_TAPS / 2 - 1) - base);
            for (t = 0; t < FX_TAPS; t++) l += h[t] * s[2 * t], r += h[t] * s[2 * t + 1];
            emit(v, out + (size_t)2 * done, l, r, G, a, send ? send + SENDS * done : NULL);
            v->pos += dt;
        }
    }
}

/* ---- the light path: a buffer mixed in blocks ------------------------------
 * The same sound as fetch + emit a frame at a time, each step over the whole
 * block: positions in fixed point (a double turned into an integer is a C
 * library call on a processor without SSE2, and there were four a frame), a
 * block of ADPCM looked up once and not twice a frame, and the direction
 * filter's fractional delay applied to its input, so the far ear takes one
 * run of taps instead of two. */
#define BLOCK 256
#ifdef _MSC_VER
#define ALIGNED16 __declspec(align(16))
#else
#define ALIGNED16 __attribute__((aligned(16)))
#endif

/* frames of a mono ADPCM sound from v->pos, each with its next one inside the
 * sound. cvt: the place in the block becomes a float with SSE (cvtsi2ss);
 * else the compiler's x87 load, store and reload, the same value. */
static FORCEINLINE void resample_adpcm_(Voice *v, uint32_t data, double dt, float *x, uint32_t frames, const int cvt)
{
    const float to_place = 1.0f / 131072.0f;
    uint32_t at = (uint32_t)v->pos / ADPCM_FRAMES, i = 0;
    uint32_t pos = (uint32_t)((v->pos - at * (double)ADPCM_FRAMES) * 16777216.0); /* in the block, 8.24 */
    const uint32_t step_ = dt < 64 ? (uint32_t)(dt * 16777216.0 + 0.5) : 64u << 24;
    const float d = (float)step_ * (1.0f / 16777216.0f);
    const __m128 ahead = _mm_setr_ps(0, d, 2 * d, 3 * d);
    while (i < frames) {
        float (*line)[2] = adpcm_at(v, data + at * v->align);
        uint32_t n = ((ADPCM_FRAMES << 24) - 1 - pos) / step_ + 1; /* to the block's end */
        if (n > frames - i) n = frames - i;
        for (; n >= 4; n -= 4, i += 4) {
            /* the upper half first: the other way round the compiler makes it one SSE2 movsd */
            const uint32_t p1 = pos + step_, p2 = p1 + step_, p3 = p2 + step_;
            __m128 p = cvt ? _mm_mul_ss(_mm_cvtsi32_ss(_mm_setzero_ps(), (int32_t)(pos >> 7)), _mm_set_ss(to_place))
                           : _mm_set_ss((float)(int32_t)(pos >> 7) * to_place);
            __m128 a = _mm_loadh_pi(ahead, (const __m64 *)line[p1 >> 24]), b;
            a = _mm_loadl_pi(a, (const __m64 *)line[pos >> 24]);
            b = _mm_loadh_pi(ahead, (const __m64 *)line[p3 >> 24]);
            b = _mm_loadl_pi(b, (const __m64 *)line[p2 >> 24]);
            p = _mm_add_ps(_mm_shuffle_ps(p, p, 0), ahead);
            _mm_storeu_ps(x + i, _mm_add_ps(_mm_shuffle_ps(a, b, _MM_SHUFFLE(2, 0, 2, 0)),
                                            _mm_mul_ps(_mm_shuffle_ps(a, b, _MM_SHUFFLE(3, 1, 3, 1)), p)));
            pos = p3 + step_;
        }
        for (; n; n--, i++, pos += step_)
            x[i] = line[pos >> 24][0] + line[pos >> 24][1] * ((float)(int32_t)(pos >> 7) * to_place);
        while (pos >> 24 >= ADPCM_FRAMES) pos -= ADPCM_FRAMES << 24, at++;
    }
}
static void resample_adpcm(Voice *v, uint32_t data, double dt, float *x, uint32_t frames)
{
    if (g_sw_cvt) resample_adpcm_(v, data, dt, x, frames, 1);
    else resample_adpcm_(v, data, dt, x, frames, 0);
}

/* Linear interpolation over a run of samples: frame n at src + n * stride
 * bytes, the right channel (two) the next sample, 16-bit or (bits8) unsigned
 * 8-bit. The place is n and a 32-bit fraction; each frame steps by si and sf.
 * As fetch() and the frame path of voice_line(), with SSE instead of the x87:
 * the samples are the same floats, the result may round once differently.
 * Stops after `frames` or where n reaches `limit`; returns the frames made. */
static FORCEINLINE uint32_t lerp_run(const uint8_t *src, uint32_t stride, const int bits8, const int two, uint32_t *pn,
                                     uint32_t *pfrac, uint32_t si, uint32_t sf, uint32_t limit, float *l, float *r,
                                     uint32_t frames)
{
    const __m128 zero = _mm_setzero_ps(), k31 = _mm_set_ss(1.0f / 2147483648.0f);
    const __m128 scale = _mm_set_ss(bits8 ? 1.0f / 128 : 1.0f / 32768);
    uint32_t n = *pn, frac = *pfrac, i;
    for (i = 0; i < frames && n < limit; i++) {
        const uint8_t *p = src + n * stride;
        const __m128 f = _mm_mul_ss(_mm_cvtsi32_ss(zero, (int32_t)(frac >> 1)), k31);
        int c;
        for (c = 0; c < 1 + two; c++) {
            const int a0 = bits8 ? p[c] - 128 : *(const int16_t *)(p + 2 * c);
            const int a1 = bits8 ? p[stride + c] - 128 : *(const int16_t *)(p + stride + 2 * c);
            const __m128 x0 = _mm_mul_ss(_mm_cvtsi32_ss(zero, a0), scale), x1 = _mm_mul_ss(_mm_cvtsi32_ss(zero, a1), scale);
            _mm_store_ss((c ? r : l) + i, _mm_add_ss(x0, _mm_mul_ss(_mm_sub_ss(x1, x0), f)));
        }
        {
            const uint32_t f2 = frac + sf;
            n += si + (f2 < frac), frac = f2;
        }
    }
    *pn = n, *pfrac = frac;
    return i;
}

/* Whether resample_any() takes a voice's format: anything but mono ADPCM
 * (resample_adpcm) and six channels (folded to stereo frame by frame). */
static int any_format(const Voice *v)
{
    return g_sw_blocks && v->channels >= 1 && v->channels <= 5 && v->align &&
           (v->tag == WAVE_FORMAT_XBOX_ADPCM ? v->channels >= 2 : v->bits == 16 || v->bits == 8);
}

/* Frames of any format any_format() takes from v->pos, each with its next
 * one before `end` (the sound's or the packet's frames): l the first channel,
 * r (NULL for one channel) the second. v->pos is the caller's to move on. */
static void resample_any(Voice *v, uint32_t data, double dt, uint32_t end, float *l, float *r, uint32_t frames)
{
    const int two = r != NULL;
    const uint32_t si = (uint32_t)dt;
    uint32_t n = (uint32_t)v->pos, frac, sf, i = 0;
    const double fr = (v->pos - n) * 4294967296.0, fs = (dt - si) * 4294967296.0;
    frac = fr < 4294967295.0 ? (uint32_t)fr : 0xFFFFFFFFu;
    sf = fs < 4294967295.0 ? (uint32_t)fs : 0xFFFFFFFFu;
    if (v->tag != WAVE_FORMAT_XBOX_ADPCM) {
        const uint8_t *src = HOSTP(data);
        if (v->bits == 8) i = two ? lerp_run(src, v->align, 1, 1, &n, &frac, si, sf, ~0u, l, r, frames)
                                  : lerp_run(src, v->align, 1, 0, &n, &frac, si, sf, ~0u, l, r, frames);
        else i = two ? lerp_run(src, v->align, 0, 1, &n, &frac, si, sf, ~0u, l, r, frames)
                     : lerp_run(src, v->align, 0, 0, &n, &frac, si, sf, ~0u, l, r, frames);
        (void)i;
        return;
    }
    while (i < frames) { /* ADPCM, a block at a time: its two first channels and the next block's first frame */
        int16_t s[(ADPCM_FRAMES + 1) * 2];
        const uint32_t at = n / ADPCM_FRAMES, block = data + at * v->align;
        const int ch = v->channels;
        const int16_t *dec = adpcm_frames(v, block, ch);
        uint32_t k, in = n - at * ADPCM_FRAMES;
        for (k = 0; k < ADPCM_FRAMES; k++) s[2 * k] = dec[k * ch], s[2 * k + 1] = dec[k * ch + 1];
        if ((at + 1) * ADPCM_FRAMES < end) { /* the header's sample of each channel */
            const uint8_t *next = HOSTP(block + v->align);
            s[2 * ADPCM_FRAMES] = (int16_t)(next[0] | next[1] << 8), s[2 * ADPCM_FRAMES + 1] = (int16_t)(next[4] | next[5] << 8);
        } else s[2 * ADPCM_FRAMES] = s[2 * ADPCM_FRAMES + 1] = 0; /* never read: the caller keeps n + 1 before the end */
        k = two ? lerp_run((const uint8_t *)s, 4, 0, 1, &in, &frac, si, sf, ADPCM_FRAMES, l + i, r + i, frames - i)
                : lerp_run((const uint8_t *)s, 4, 0, 0, &in, &frac, si, sf, ADPCM_FRAMES, l + i, NULL, frames - i);
        i += k;
        n = at * ADPCM_FRAMES + in;
    }
}

/* y[i] = the taps h over x[i - 31 .. i], newest last, four frames at a time */
static void dir_fir(const float *h, const float *x, float *y, uint32_t frames)
{
    uint32_t i, k;
    for (i = 0; i < frames; i += 4) {
        __m128 a = _mm_setzero_ps(), b = a;
        for (k = 1; k < 31; k += 2) {
            a = _mm_add_ps(a, _mm_mul_ps(_mm_load1_ps(h + k), _mm_loadu_ps(x + i + k - 31)));
            b = _mm_add_ps(b, _mm_mul_ps(_mm_load1_ps(h + k + 1), _mm_loadu_ps(x + i + k - 30)));
        }
        a = _mm_add_ps(a, _mm_mul_ps(_mm_load1_ps(h + 31), _mm_loadu_ps(x + i)));
        _mm_storeu_ps(y + i, _mm_add_ps(a, b));
    }
}

/* dir_run for a block: x is the voice, l and r the ears. dir_hist holds its
 * last DIR_HIST frames, oldest first. */
static void dir_block(Voice *v, const float *x, float *l, float *r, uint32_t frames)
{
    float line[DIR_HIST + BLOCK + 4], far_in[31 + 16 + 4], tmp[2][20];
    const __m128 k = _mm_set1_ps(0.149f);
    uint32_t at, n, i;
    int c;
    memcpy(line, v->dir_hist, DIR_HIST * sizeof *line);
    memcpy(line + DIR_HIST, x, frames * sizeof *line);
    memset(line + DIR_HIST + frames, 0, 4 * sizeof *line);
    for (at = 0; at < frames; at += n) {
        const float *in = line + DIR_HIST + at, *from;
        float t, f;
        int far_, d;
        n = 16 - (v->dir_step & 15);
        if (n > frames - at) n = frames - at;
        if ((v->dir_step & 15) == 0) { /* toward the target over ~2 ms, so a moving voice does not click */
            for (c = 0; c < 2; c++)
                for (i = 0; i < 32; i += 4) {
                    __m128 cur = _mm_loadu_ps(v->dir_cur[c] + i);
                    _mm_storeu_ps(v->dir_cur[c] + i, _mm_add_ps(cur, _mm_mul_ps(k, _mm_sub_ps(_mm_loadu_ps(v->dir_tar[c] + i), cur))));
                }
            v->dir_itd += 0.149f * (v->dir_itd_tar - v->dir_itd);
        }
        v->dir_step += n;
        far_ = v->dir_itd < 0, t = fabsf(v->dir_itd), d = (int)t, f = t - d;
        dir_fir(v->dir_cur[!far_], in, tmp[!far_], n);
        from = in - 31 - d;
        if (f > 0) {
            const __m128 f1 = _mm_set1_ps(f), f0 = _mm_set1_ps(1 - f);
            for (i = 0; i < 31 + n; i += 4)
                _mm_storeu_ps(far_in + i, _mm_add_ps(_mm_mul_ps(_mm_loadu_ps(from + i), f0), _mm_mul_ps(_mm_loadu_ps(from + i - 1), f1)));
            from = far_in;
        }
        dir_fir(v->dir_cur[far_], from + 31, tmp[far_], n);
        memcpy(l + at, tmp[0], n * sizeof *l);
        memcpy(r + at, tmp[1], n * sizeof *r);
    }
    memcpy(v->dir_hist, line + frames, DIR_HIST * sizeof *line);
}

/* Gains under this at both ends of a period (-96 dB, half a step of 16 bits)
 * are silence: the voice only moves on. */
#define SILENT_GAIN 1.6e-5f

/* The next frames of a buffer's sound at the output rate (r NULL: mono);
 * returns how many there were before it ended. skip: only moves on. */
static uint32_t voice_line(Voice *v, uint32_t data, double dt, uint32_t stop, uint32_t lstart, uint32_t lend, int skip, float *l,
                           float *r, uint32_t chunk)
{
    const int mono = !r, adpcm = v->tag == WAVE_FORMAT_XBOX_ADPCM;
    uint32_t done = 0;
    while (done < chunk) { /* the resampled voice */
        uint32_t n, run = 0;
        if (v->pos >= stop) {
            if (!v->looping) {
                v->playing = 0, v->pos = 0;
                break;
            }
            v->pos = lstart + fmod(v->pos - lstart, lend - lstart);
        }
        if (skip) { /* no sound: to the end of the chunk or of the sound */
            double left = (stop - v->pos) / dt;
            run = left < chunk - done ? (uint32_t)left + 1 : chunk - done;
            v->pos += run * dt, done += run;
            continue;
        }
        if (mono && adpcm && stop - v->pos > 2) { /* as far as both neighbours lie before the end */
            double left = (stop - 2 - v->pos) / dt;
            run = left < chunk - done ? (uint32_t)left : chunk - done;
            if (run) {
                resample_adpcm(v, data, dt, l + done, run);
                v->pos += run * dt, done += run;
                continue;
            }
        }
        if (!(mono && adpcm) && stop - v->pos > 2 && any_format(v)) { /* the same for the other formats */
            double left = (stop - 2 - v->pos) / dt;
            run = left < chunk - done ? (uint32_t)left : chunk - done;
            if (run) {
                resample_any(v, data, dt, stop, l + done, mono ? NULL : r + done, run);
                v->pos += run * dt, done += run;
                continue;
            }
        }
        { /* any format, and the frames around a sound's end */
            float f, l0, r0, l1, r1;
            uint32_t n1;
            n = (uint32_t)v->pos, n1 = n + 1 < stop ? n + 1 : v->looping ? lstart : n;
            f = (float)(v->pos - n);
            fetch(v, data, n, &l0, &r0);
            fetch(v, data, n1, &l1, &r1);
            l[done] = l0 + (l1 - l0) * f;
            if (!mono) r[done] = r0 + (r1 - r0) * f;
            v->pos += dt, done++;
        }
    }
    return done;
}

/* ---- the light path's shared work -----------------------------------------
 * A race's 60 voices are some ten cars' engines, tyres and exhausts: all of a
 * car's come from one direction. Voices of one direction are summed, then go
 * through its filter once (the filter is linear: the same sound). The filters
 * before that run one voice to a lane, four voices at a time. */

/* The sum of the voices in one direction, per ear, after its last frames. */
typedef struct {
    uint32_t key; /* Voice.dir_key; 0: free */
    int fed;      /* something was added in this period */
    float itd;
    int pad;
    __m128 tap[2][DIR_TAPS];         /* each tap four times, the oldest frame's first */
    float in[2][DIR_HIST + BLOCK + 4]; /* at 16 bytes */
} DirBus;
#define MAX_DIRS 64
static ALIGNED16 DirBus g_dir[MAX_DIRS];
static ALIGNED16 float g_dry[2][BLOCK + 4]; /* voices with no direction */
static int g_dry_fed;
static uint32_t g_dirs_run; /* since the last cost line */

static DirBus *dir_bus(uint32_t key)
{
    DirBus *empty = NULL;
    float tap[2][32];
    int i, c;
    for (i = 0; i < MAX_DIRS; i++) {
        if (g_dir[i].key == key) return &g_dir[i];
        if (!g_dir[i].key && !empty) empty = &g_dir[i];
    }
    if (!empty) return NULL;
    memset(empty, 0, sizeof *empty);
    empty->key = key;
    dir_taps((const uint8_t *)XBOX_PTR(DIR_TABLE + 32u * ((key - 1) / 2)), (key - 1) & 1, tap, &empty->itd);
    for (c = 0; c < 2; c++)
        for (i = 0; i < DIR_TAPS; i++) empty->tap[c][i] = _mm_set1_ps(tap[c][i + 1]);
    return empty;
}

/* The same sums without unaligned 16-byte loads (FZ_DSOUND_FIR): copy[r] + q
 * holds x[q - 30 + r], so the four frames from x[i - 30 + 4 j + r] are the 16
 * bytes at copy[r] + i + 4 j, a fixed offset from one index. Two groups of
 * four frames go side by side, each summed in the order of the loop below
 * (bit-identical). half: each group of four read as two 8-byte halves
 * straight from x instead, no copies. */
#define FIR_COPY (32 + BLOCK + 4)
#define FIR_AT(r, q) (half ? _mm_loadl_pi(_mm_loadh_pi(zero, (const __m64 *)(x + (q) - 28 + (r))), (const __m64 *)(x + (q) - 30 + (r))) \
                           : _mm_load_ps(copy[r] + (q)))
static FORCEINLINE void dir_fir4_(const __m128 *h, const float *x, float *y, uint32_t frames, const int half)
{
    static ALIGNED16 float copy[4][FIR_COPY];
    const __m128 zero = _mm_setzero_ps();
    uint32_t i = 0, q;
    int r, j, k;
    for (r = 0; r < 4 && !half; r++) /* q < frames + 28: what the sums below read */
        for (q = 0; q < frames + 28; q += 4) _mm_store_ps(copy[r] + q, _mm_loadu_ps(x - 30 + r + q));
    for (; i + 8 <= frames; i += 8) {
        __m128 a = _mm_mul_ps(h[30], FIR_AT(2, i + 28)), b = zero;
        __m128 c = _mm_mul_ps(h[30], FIR_AT(2, i + 32)), d = zero;
        for (j = 0; j < 28; j += 4) { /* taps j .. j + 3 */
            a = _mm_add_ps(a, _mm_mul_ps(h[j], FIR_AT(0, i + j)));
            c = _mm_add_ps(c, _mm_mul_ps(h[j], FIR_AT(0, i + j + 4)));
            b = _mm_add_ps(b, _mm_mul_ps(h[j + 1], FIR_AT(1, i + j)));
            d = _mm_add_ps(d, _mm_mul_ps(h[j + 1], FIR_AT(1, i + j + 4)));
            a = _mm_add_ps(a, _mm_mul_ps(h[j + 2], FIR_AT(2, i + j)));
            c = _mm_add_ps(c, _mm_mul_ps(h[j + 2], FIR_AT(2, i + j + 4)));
            b = _mm_add_ps(b, _mm_mul_ps(h[j + 3], FIR_AT(3, i + j)));
            d = _mm_add_ps(d, _mm_mul_ps(h[j + 3], FIR_AT(3, i + j + 4)));
        }
        a = _mm_add_ps(a, _mm_mul_ps(h[28], FIR_AT(0, i + 28)));
        c = _mm_add_ps(c, _mm_mul_ps(h[28], FIR_AT(0, i + 32)));
        b = _mm_add_ps(b, _mm_mul_ps(h[29], FIR_AT(1, i + 28)));
        d = _mm_add_ps(d, _mm_mul_ps(h[29], FIR_AT(1, i + 32)));
        _mm_store_ps(y + i, _mm_add_ps(a, b));
        _mm_store_ps(y + i + 4, _mm_add_ps(c, d));
    }
    for (; i < frames; i += 4) { /* a last group of four */
        __m128 a = _mm_mul_ps(h[30], FIR_AT(2, i + 28)), b = zero;
        for (k = 0; k < 30; k += 2) {
            a = _mm_add_ps(a, _mm_mul_ps(h[k], half ? FIR_AT(0, i + k) : _mm_load_ps(copy[k & 3] + i + (k & ~3))));
            b = _mm_add_ps(b, _mm_mul_ps(h[k + 1], half ? FIR_AT(1, i + k) : _mm_load_ps(copy[(k + 1) & 3] + i + (k & ~3))));
        }
        _mm_store_ps(y + i, _mm_add_ps(a, b));
    }
}
#undef FIR_AT

/* y[i] = the taps over x[i - 30 .. i] */
static void dir_fir4(const __m128 *h, const float *x, float *y, uint32_t frames)
{
    uint32_t i;
    int k;
    if (g_sw_fir == 1) {
        dir_fir4_(h, x, y, frames, 0);
        return;
    }
    if (g_sw_fir == 2) {
        dir_fir4_(h, x, y, frames, 1);
        return;
    }
    for (i = 0; i < frames; i += 4) {
        const float *from = x + i - (DIR_TAPS - 1);
        __m128 a = _mm_mul_ps(h[DIR_TAPS - 1], _mm_loadu_ps(x + i)), b = _mm_setzero_ps();
        for (k = 0; k < DIR_TAPS - 1; k += 2) {
            a = _mm_add_ps(a, _mm_mul_ps(h[k], _mm_loadu_ps(from + k)));
            b = _mm_add_ps(b, _mm_mul_ps(h[k + 1], _mm_loadu_ps(from + k + 1)));
        }
        _mm_store_ps(y + i, _mm_add_ps(a, b));
    }
}

/* A voice into both ears, the gains straight lines; returns its sum of
 * squares. Everything at 16 bytes. */
static float add_voice(float *l, float *r, const float *x, const Gains *G, uint32_t frames)
{
    const __m128 dl = _mm_set1_ps(4 * G->dg[0]), dr = _mm_set1_ps(4 * G->dg[1]);
    __m128 gl = _mm_add_ps(_mm_set1_ps(G->g[0]), _mm_mul_ps(_mm_set1_ps(G->dg[0]), _mm_setr_ps(0, 1, 2, 3)));
    __m128 gr = _mm_add_ps(_mm_set1_ps(G->g[1]), _mm_mul_ps(_mm_set1_ps(G->dg[1]), _mm_setr_ps(0, 1, 2, 3)));
    __m128 s = _mm_setzero_ps();
    float p[4];
    uint32_t i;
    for (i = 0; i < frames; i += 4) {
        const __m128 y = _mm_load_ps(x + i);
        s = _mm_add_ps(s, _mm_mul_ps(y, y));
        _mm_store_ps(l + i, _mm_add_ps(_mm_load_ps(l + i), _mm_mul_ps(y, gl)));
        _mm_store_ps(r + i, _mm_add_ps(_mm_load_ps(r + i), _mm_mul_ps(y, gr)));
        gl = _mm_add_ps(gl, dl), gr = _mm_add_ps(gr, dr);
    }
    _mm_storeu_ps(p, s);
    return p[0] + p[1] + p[2] + p[3];
}

/* to[i] += x[i] * gain, the gain a straight line times another (w) */
static void add_ramp(float *to, const float *x, float g, float dg, float w, float dw, uint32_t frames)
{
    const __m128 dg4 = _mm_set1_ps(4 * dg), dw4 = _mm_set1_ps(4 * dw);
    __m128 vg = _mm_setr_ps(g, g + dg, g + 2 * dg, g + 3 * dg), vw = _mm_setr_ps(w, w + dw, w + 2 * dw, w + 3 * dw);
    uint32_t i;
    if (w == 1 && dw == 0)
        for (i = 0; i < frames; i += 4) {
            _mm_storeu_ps(to + i, _mm_add_ps(_mm_loadu_ps(to + i), _mm_mul_ps(_mm_loadu_ps(x + i), vg)));
            vg = _mm_add_ps(vg, dg4);
        }
    else
        for (i = 0; i < frames; i += 4) {
            _mm_storeu_ps(to + i, _mm_add_ps(_mm_loadu_ps(to + i), _mm_mul_ps(_mm_loadu_ps(x + i), _mm_mul_ps(vg, vw))));
            vg = _mm_add_ps(vg, dg4), vw = _mm_add_ps(vw, dw4);
        }
}

static void light_to(uint32_t key, float **l, float **r)
{
    DirBus *b = key ? dir_bus(key) : NULL;
    if (b) *l = b->in[0] + DIR_HIST, *r = b->in[1] + DIR_HIST, b->fed = 1;
    else *l = g_dry[0], *r = g_dry[1], g_dry_fed = 1;
}

static void light_add(uint32_t key, const float *x, const Gains *G, float w, float dw, uint32_t frames)
{
    float *l, *r;
    light_to(key, &l, &r);
    add_ramp(l, x, G->g[0], G->dg[0], w, dw, frames);
    add_ramp(r, x, G->g[1], G->dg[1], w, dw, frames);
}

/* A voice's filtered period into its direction; from its last one to the new
 * where that changed. */
static void light_out(Voice *v, const float *x, const Gains *G, uint32_t frames)
{
    float *l, *r, ms;
    const int was = stage(ST_ADD);
    if (v->dir_was && v->dir_was != v->dir_key) {
        __m128 s = _mm_setzero_ps();
        float p[4];
        uint32_t i;
        for (i = 0; i < frames; i += 4) s = _mm_add_ps(s, _mm_mul_ps(_mm_load_ps(x + i), _mm_load_ps(x + i)));
        _mm_storeu_ps(p, s);
        ms = p[0] + p[1] + p[2] + p[3];
        light_add(v->dir_was, x, G, 1, -1.0f / frames, frames);
        light_add(v->dir_key, x, G, 0, 1.0f / frames, frames);
    } else {
        light_to(v->dir_key, &l, &r);
        ms = add_voice(l, r, x, G, frames);
    }
    ms /= frames;
    v->src = ms > v->src ? ms : v->src + 0.03f * (ms - v->src);
    v->energy += ms * frames * (G->g[0] * G->g[0] + G->g[1] * G->g[1]);
    stage(was);
}

/* Voices waiting for the filters they need: 1 the low-pass, 2 the band, 4 the
 * high shelf. */
typedef struct {
    Voice *v;
    Gains G;
    float shelf;
} LightJob;
static LightJob g_job[8][4];
static ALIGNED16 float g_job_x[8][4][BLOCK + 4];
static int g_njob[8];

static void light_flush(int kind, uint32_t frames)
{
    LightJob *j = g_job[kind];
    float (*x)[BLOCK + 4] = g_job_x[kind];
    int n = g_njob[kind], k;
    uint32_t i;
    __m128 cut, q, band, low, gk, a1, a2, a3, s0, s1, g, px, lp;
    float m[13][4];
    const __m128 two = _mm_set1_ps(2), sb = _mm_set1_ps(SHELF_B), sc = _mm_set1_ps(SHELF_C);
    int was;
    if (!n) return;
    was = stage(ST_FILTER);
    memset(m, 0, sizeof m);
    for (k = 0; k < n; k++) {
        const Voice *v = j[k].v;
        m[0][k] = v->lp_f[0], m[1][k] = v->lp_q[0], m[2][k] = v->lp_s[0][0], m[3][k] = v->lp_s[0][1];
        m[4][k] = v->peq_gk, m[5][k] = v->peq_a1, m[6][k] = v->peq_a2, m[7][k] = v->peq_a3, m[8][k] = v->peq_s[0], m[9][k] = v->peq_s[1];
        m[10][k] = j[k].shelf, m[11][k] = v->px[0], m[12][k] = v->lp[0];
    }
    for (; k < 4; k++) memset(x[k], 0, frames * sizeof **x);
    cut = _mm_loadu_ps(m[0]), q = _mm_loadu_ps(m[1]), band = _mm_loadu_ps(m[2]), low = _mm_loadu_ps(m[3]);
    gk = _mm_loadu_ps(m[4]), a1 = _mm_loadu_ps(m[5]), a2 = _mm_loadu_ps(m[6]), a3 = _mm_loadu_ps(m[7]);
    s0 = _mm_loadu_ps(m[8]), s1 = _mm_loadu_ps(m[9]), g = _mm_loadu_ps(m[10]), px = _mm_loadu_ps(m[11]), lp = _mm_loadu_ps(m[12]);
    for (i = 0; i < frames; i += 4) {
        __m128 f[4];
        for (k = 0; k < 4; k++) f[k] = _mm_load_ps(x[k] + i);
        _MM_TRANSPOSE4_PS(f[0], f[1], f[2], f[3]);
        for (k = 0; k < 4; k++) {
            __m128 y = f[k];
            if (kind & 1) {
                band = _mm_add_ps(band, _mm_mul_ps(cut, _mm_sub_ps(_mm_sub_ps(y, low), _mm_mul_ps(q, band))));
                low = _mm_add_ps(low, _mm_mul_ps(cut, band));
                y = low;
            }
            if (kind & 2) {
                __m128 v3 = _mm_sub_ps(y, s1);
                __m128 v1 = _mm_add_ps(_mm_mul_ps(a1, s0), _mm_mul_ps(a2, v3));
                __m128 v2 = _mm_add_ps(s1, _mm_add_ps(_mm_mul_ps(a2, s0), _mm_mul_ps(a3, v3)));
                s0 = _mm_sub_ps(_mm_mul_ps(two, v1), s0), s1 = _mm_sub_ps(_mm_mul_ps(two, v2), s1);
                y = _mm_add_ps(y, _mm_mul_ps(gk, v1));
            }
            if (kind & 4) {
                lp = _mm_add_ps(_mm_mul_ps(sb, _mm_add_ps(y, px)), _mm_mul_ps(sc, lp));
                px = y;
                y = _mm_add_ps(lp, _mm_mul_ps(g, _mm_sub_ps(y, lp)));
            }
            f[k] = y;
        }
        _MM_TRANSPOSE4_PS(f[0], f[1], f[2], f[3]);
        for (k = 0; k < 4; k++) _mm_store_ps(x[k] + i, f[k]);
    }
    _mm_storeu_ps(m[2], band), _mm_storeu_ps(m[3], low), _mm_storeu_ps(m[8], s0), _mm_storeu_ps(m[9], s1);
    _mm_storeu_ps(m[11], px), _mm_storeu_ps(m[12], lp);
#define SMALL(x) (fabsf(x) < 1e-20f ? 0 : (x))
    for (k = 0; k < n; k++) {
        Voice *v = j[k].v;
        if (kind & 1) v->lp_s[0][0] = SMALL(m[2][k]), v->lp_s[0][1] = SMALL(m[3][k]);
        if (kind & 2) v->peq_s[0] = SMALL(m[8][k]), v->peq_s[1] = SMALL(m[9][k]);
        if (kind & 4) v->px[0] = m[11][k], v->lp[0] = SMALL(m[12][k]);
        light_out(v, x[k], &j[k].G, frames);
    }
#undef SMALL
    g_njob[kind] = 0;
    stage(was);
}

static int light_kind(const Voice *v, float shelf) { return (v->lpf ? 1 : 0) | (v->peq ? 2 : 0) | (shelf < 1 ? 4 : 0); }

/* A voice's period, resampled into its kind's next line, on to its filters. */
static void light_queue(Voice *v, int kind, uint32_t frames, uint32_t done, const Gains *G, float shelf)
{
    float *x = g_job_x[kind][g_njob[kind]];
    if (!done) return;
    memset(x + done, 0, (frames - done) * sizeof *x);
    if (!kind) {
        light_out(v, x, G, frames);
        return;
    }
    g_job[kind][g_njob[kind]].v = v, g_job[kind][g_njob[kind]].G = *G, g_job[kind][g_njob[kind]].shelf = shelf;
    if (++g_njob[kind] == 4) light_flush(kind, frames);
}

/* One mono buffer's period (at most BLOCK frames, a multiple of 4). */
static void light_job(Voice *v, uint32_t frames, const Gains *G, float shelf, uint32_t data, double dt, uint32_t stop,
                      uint32_t lstart, uint32_t lend, int silent)
{
    const int kind = light_kind(v, shelf), was = stage(ST_RESAMPLE);
    uint32_t done = voice_line(v, data, dt, stop, lstart, lend, silent, g_job_x[kind][g_njob[kind]], NULL, frames);
    stage(was);
    v->age++;
    if (!silent) light_queue(v, kind, frames, done, G, shelf);
}

/* Masking: looping voices (distant engines and tyres) that together stay this
 * far under the mix are not mixed. FZ_DSOUND_MASK=<dB> (default 40; 0: off).
 * The level counts the sound's own power and the gains the title set. */
static void light_begin(const uint16_t *hot, int nhot)
{
    static float share = -1;
    float sum[64], total = 0, gone = 0, p;
    int i, j, b, cut;
    if (share < 0) {
        const char *e = getenv("FZ_DSOUND_MASK");
        float db = e && *e ? (float)atof(e) : 40.0f;
        share = db > 0 ? powf(10, -db / 10) : 0;
    }
    memset(sum, 0, sizeof sum);
#define POWER_BIN(p) ((int)(((union { float f; uint32_t u; }){p}.u >> 23) & 255) - 84) /* a bin per 3 dB, from 2^-43 */
    for (j = 0; j < nhot; j++) {
        const Voice *v = &g_voices[hot[j]];
        if (!v->playing || !v->heard) continue;
        p = v->src * v->want, total += p, b = POWER_BIN(p);
        sum[b < 0 ? 0 : b > 63 ? 63 : b] += p;
    }
    for (cut = 0; cut < 64 && gone + sum[cut] <= total * share; cut++) gone += sum[cut];
    for (j = 0; j < nhot; j++) {
        Voice *v = &g_voices[hot[j]];
        b = POWER_BIN(v->src * v->want);
        v->masked = share > 0 && total > 0 && v->kind != K_STREAM && v->looping && v->heard && v->age > 16 && b < cut;
    }
#undef POWER_BIN
}

/* The period's directions into the output. */
static void light_end(float *out, uint32_t frames)
{
    static ALIGNED16 float ear[2][BLOCK + 4], far_in[32 + BLOCK + 8];
    uint32_t i;
    int k, c, was;
    for (k = 1; k < 8; k++) light_flush(k, frames);
    was = stage(ST_DIR);
    for (k = 0; k < MAX_DIRS; k++) {
        DirBus *b = &g_dir[k];
        if (!b->key) continue;
        {
            const int far_ = b->itd < 0, d = (int)fabsf(b->itd);
            const float f = fabsf(b->itd) - d, *from = b->in[far_] + DIR_HIST - 31 - d;
            dir_fir4(b->tap[!far_], b->in[!far_] + DIR_HIST, ear[!far_], frames);
            if (f > 0) {
                const __m128 f1 = _mm_set1_ps(f), f0 = _mm_set1_ps(1 - f);
                for (i = 0; i < 31 + frames; i += 4)
                    _mm_storeu_ps(far_in + i, _mm_add_ps(_mm_mul_ps(_mm_loadu_ps(from + i), f0), _mm_mul_ps(_mm_loadu_ps(from + i - 1), f1)));
                from = far_in;
            }
            dir_fir4(b->tap[far_], from + 31, ear[far_], frames);
        }
        for (c = 0; c < 2; c++)
            for (i = 0; i < frames; i += 4)
                _mm_store_ps(g_dry[c] + i, _mm_add_ps(_mm_load_ps(g_dry[c] + i), _mm_load_ps(ear[c] + i)));
        g_dry_fed = 1, g_dirs_run++;
        if (!b->fed) { /* it has rung out */
            b->key = 0;
            continue;
        }
        b->fed = 0;
        for (c = 0; c < 2; c++) {
            memmove(b->in[c], b->in[c] + frames, DIR_HIST * sizeof(float));
            memset(b->in[c] + DIR_HIST, 0, (BLOCK + 4) * sizeof(float));
        }
    }
    if (g_dry_fed) {
        for (i = 0; i < frames; i++) out[2 * i] += g_dry[0][i], out[2 * i + 1] += g_dry[1][i];
        memset(g_dry, 0, sizeof g_dry);
        g_dry_fed = 0;
    }
    stage(was);
}

static uint32_t g_mixed, g_mixed_silent; /* voice periods mixed, and of them silent, since the last cost line */

/* A voice's resampled frames (a, and b unless mono) through filters of its
 * own (low-pass, band, high shelf g, direction) into out at its gains; a and
 * b hold BLOCK + 4 frames. */
static void own_out(Voice *v, float *out, float *a, float *b, int mono, uint32_t chunk, Gains *G, float g)
{
    float *l = a, *r = mono ? a : b;
    uint32_t i;
    {
        if (v->lpf) {
            int c;
            for (c = 0; c < (mono ? 1 : 2); c++) {
                float *x = c ? r : l, band = v->lp_s[c][0], low = v->lp_s[c][1];
                const float cut = v->lp_f[c], q = v->lp_q[c];
                for (i = 0; i < chunk; i++) {
                    band += cut * (x[i] - low - q * band);
                    low += cut * band;
                    x[i] = low;
                }
                v->lp_s[c][0] = fabsf(band) < 1e-20f ? 0 : band, v->lp_s[c][1] = fabsf(low) < 1e-20f ? 0 : low;
            }
        }
        if (v->peq) {
            for (i = 0; i < chunk; i++) l[i] = peq_run(v, l[i]);
            r = l;
        }
        if (g < 1) {
            int c;
            for (c = 0; c < (r == l ? 1 : 2); c++) {
                float *x = c ? r : l, px = v->px[c], lp = v->lp[c];
                for (i = 0; i < chunk; i++) {
                    lp = SHELF_B * (x[i] + px) + SHELF_C * lp;
                    px = x[i];
                    x[i] = lp + g * (x[i] - lp);
                }
                v->px[c] = px, v->lp[c] = fabsf(lp) < 1e-20f ? 0 : lp;
            }
        }
        if (v->dir_on) {
            float in[BLOCK + 4];
            for (i = 0; i < chunk; i++) in[i] = r == l ? l[i] : 0.5f * (l[i] + r[i]);
            l = a, r = b;
            dir_block(v, in, l, r, chunk);
        }
        {
            float gl = G->g[0], gr = G->g[1], e = 0;
            const float dl = G->dg[0], dr = G->dg[1];
            for (i = 0; i < chunk; i++) {
                float yl = gl * l[i], yr = gr * r[i];
                out[2 * i] += yl, out[2 * i + 1] += yr;
                e += yl * yl + yr * yr;
                gl += dl, gr += dr;
            }
            G->g[0] = gl, G->g[1] = gr, v->energy += e;
        }
    }
}

static void mix_buffer_light(Voice *v, float *out, uint32_t frames, Gains *G, float g, uint32_t data, uint32_t end,
                             uint32_t lstart, uint32_t lend)
{
    const double dt = v->set_step;
    const int mono = v->channels == 1;
    const int silent = G->g[0] < SILENT_GAIN && G->g[1] < SILENT_GAIN && v->last_g[0] < SILENT_GAIN && v->last_g[1] < SILENT_GAIN;
    uint32_t stop = v->looping ? lend : end;
    g_mixed_silent += silent;
    if (dir_shared(v) && frames <= BLOCK) {
        light_job(v, frames, G, g, data, dt, stop, lstart, lend, silent);
        return;
    }
    while (frames) {
        float a[BLOCK + 4], b[BLOCK + 4];
        uint32_t chunk = frames < BLOCK ? frames : BLOCK, done = 0;
        int was = stage(ST_RESAMPLE);
        done = voice_line(v, data, dt, stop, lstart, lend, silent, a, mono ? NULL : b, chunk);
        stage(was);
        chunk = done;
        if (!chunk) return;
        if (silent) {
            G->g[0] += G->dg[0] * chunk, G->g[1] += G->dg[1] * chunk;
            if (!v->playing) return;
            out += 2 * chunk, frames -= chunk;
            continue;
        }
        was = stage(ST_OWN);
        own_out(v, out, a, b, mono, chunk, G, g);
        stage(was);
        if (!v->playing) return;
        out += 2 * chunk, frames -= chunk;
    }
}

/* The play region is the sound: positions and loop offsets count from its
 * start, which is also where its ADPCM blocks begin (XACT plays wave-bank
 * entries as regions of the whole bank). */
static void mix_buffer(Voice *v, float *out, uint32_t frames, float *send)
{
    uint32_t data = MEM32(v->obj + O_DATA), size = MEM32(v->obj + O_SIZE), skip = v->region_start < size ? v->region_start : 0;
    uint32_t avail = size - skip, end = to_frames(v, v->region_len && v->region_len < avail ? v->region_len : avail);
    uint32_t start = 0, lstart, lend;
    double dt;
    float a;
    Gains G;
    int was;
    if (!data || !end) { /* mixin buffers carry no data of their own */
        v->playing = 0;
        return;
    }
    data += skip;
    lstart = v->loop_len ? to_frames(v, v->loop_start) : start;
    lend = v->loop_len ? lstart + to_frames(v, v->loop_len) : end;
    if (lend > end || lstart >= lend) lstart = start, lend = end;
    was = stage(ST_SETUP);
    setup(v);
    dt = v->set_step, a = v->set_shelf;
    gains(v, &G, frames);
    stage(was);
    if (fx_enabled() && dt < 16) {
        was = stage(ST_OWN);
        mix_buffer_hq(v, out, frames, &G, a, send, data, end, lstart, lend);
        stage(was);
        return;
    }
    mix_buffer_light(v, out, frames, &G, a, data, end, lstart, lend);
}

/* The end of a buffer's sound: its release, from its last gains down to
 * -60 dB along the voice processor's curve (at least 256 frames). Made at the
 * call that ends it, not by the mixer, because the title hands a stopped
 * voice to another sound at once (new data, region and format), and the old
 * sound can no longer be read by then. Lock held. */
#define TAIL_FRAMES 4096 /* a ring; a power of two */
static float g_tail[2 * TAIL_FRAMES], g_tail_sends[SENDS * TAIL_FRAMES];
static uint32_t g_tail_at, g_tail_left; /* the mixer's place in it, frames still to play */
static void tail(Voice *v)
{
    static float out[2 * TAIL_FRAMES], sends[SENDS * TAIL_FRAMES];
    if (v && v->kind != K_STREAM && v->playing && !v->paused && v->heard) {
        double pos = v->pos; /* a Play that resumes it goes on from here */
        uint32_t n = v->release < 256 ? 256 : v->release > TAIL_FRAMES ? TAIL_FRAMES : v->release, k;
        float c = 1, dc = expf(-6.91f / n);
        int fx = fx_enabled();
        const uint64_t t0 = g_prof ? __rdtsc() : 0;
        memset(out, 0, 2 * n * sizeof *out);
        memset(sends, 0, SENDS * n * sizeof *sends);
        v->fading = 2;
        if (v->dir_key) direction(v); /* it leaves the filter it shared: its own, from nothing (the shared one rings out) */
        mix_buffer(v, out, n, fx ? sends : NULL);
        v->fading = 0, v->playing = 1, v->pos = pos;
        for (k = 0; k < n; k++, c *= dc) {
            uint32_t at = 2 * ((g_tail_at + k) & (TAIL_FRAMES - 1)), j;
            g_tail[at] += c * out[2 * k], g_tail[at + 1] += c * out[2 * k + 1];
            for (j = 0; j < SENDS; j++) g_tail_sends[SENDS / 2 * at + j] += c * sends[SENDS * k + j];
        }
        if (g_tail_left < n) g_tail_left = n;
        if (g_prof) g_tail_calls++, g_tail_frames += n, g_tail_cycles += __rdtsc() - t0;
    }
    if (v) v->heard = 0;
}

/* ---------------- stream packets ---------------- */

/* XMEDIAPACKET: pvBuffer, dwMaxSize, pdwCompletedSize, pdwStatus,
 * hCompletionEvent, prtTimestamp, pContext. Process copies it: callers may
 * pass one on their stack, only the buffer and the pointed-to fields persist. */
enum { P_DATA = 0, P_SIZE, P_COMPLETED, P_STATUS, P_EVENT, P_CONTEXT = 6 };
#define MAX_PENDING 1024
static struct {
    uint32_t stream, pkt[7];
    int played; /* the mixer is done with it; DirectSoundDoWork completes it */
} g_pending[MAX_PENDING]; /* in submission order: a stream's packets play and complete in order */
static int g_npending;

static int next_packet(uint32_t stream, int from)
{
    int i;
    for (i = from; i < g_npending; i++)
        if (g_pending[i].stream == stream && !g_pending[i].played) return i;
    return -1;
}

/* A stream's next frames at the output rate (r NULL: mono); returns how many
 * there were. */
static uint32_t stream_line(Voice *v, double dt, int *head, float *x, float *r, uint32_t frames)
{
    uint32_t i = 0;
    while (i < frames && *head >= 0) {
        uint32_t data = g_pending[*head].pkt[P_DATA], len = to_frames(v, g_pending[*head].pkt[P_SIZE]), n, n1;
        float f, l0, l1, r0, r1;
        if (v->pos >= len) {
            g_pending[*head].played = 1;
            v->pos -= len;
            *head = next_packet(v->obj, *head + 1);
            continue;
        }
        if (len - v->pos > 2 && ((!r && v->tag == WAVE_FORMAT_XBOX_ADPCM) || any_format(v))) {
            /* as far as both neighbours lie in the packet */
            double left = (len - 2 - v->pos) / dt;
            n = left < frames - i ? (uint32_t)left : frames - i;
            if (n) {
                if (!r && v->tag == WAVE_FORMAT_XBOX_ADPCM) resample_adpcm(v, data, dt, x + i, n);
                else resample_any(v, data, dt, len, x + i, r ? r + i : NULL, n);
                v->pos += n * dt, i += n;
                continue;
            }
        }
        n = (uint32_t)v->pos, n1 = n + 1 < len ? n + 1 : n;
        f = (float)(v->pos - n);
        fetch(v, data, n, &l0, &r0);
        if (n1 == n) { /* the next packet's first frame: as in mix_stream */
            int next = next_packet(v->obj, *head + 1);
            if (next >= 0 && to_frames(v, g_pending[next].pkt[P_SIZE])) data = g_pending[next].pkt[P_DATA], n1 = 0;
        }
        fetch(v, data, n1, &l1, &r1);
        x[i] = l0 + (l1 - l0) * f;
        if (r) r[i] = r0 + (r1 - r0) * f;
        i++;
        v->pos += dt;
    }
    return i;
}

static void mix_stream(Voice *v, float *out, uint32_t frames, float *send)
{
    double dt;
    float a;
    Gains G;
    int head;
    uint32_t i;
    int was;
    head = next_packet(v->obj, 0);
    if (head < 0) v->heard = 0;
    was = stage(ST_SETUP);
    setup(v);
    dt = v->set_step, a = v->set_shelf;
    gains(v, &G, frames);
    stage(was);
    if (dir_shared(v) && frames <= BLOCK) {
        const int kind = light_kind(v, a);
        uint32_t done;
        was = stage(ST_RESAMPLE);
        done = stream_line(v, dt, &head, g_job_x[kind][g_njob[kind]], NULL, frames);
        stage(was);
        if (head < 0) v->pos = 0;
        light_queue(v, kind, frames, done, &G, a);
        return;
    }
    if (!fx_enabled() && any_format(v) && v->channels >= 2) { /* the light path's own filters, a block at a time */
        for (i = 0; i < frames && head >= 0;) {
            float l[BLOCK + 4], r[BLOCK + 4];
            uint32_t done;
            was = stage(ST_RESAMPLE);
            done = stream_line(v, dt, &head, l, r, frames - i < BLOCK ? frames - i : BLOCK);
            stage(ST_OWN);
            own_out(v, out + 2 * i, l, r, 0, done, &G, a);
            stage(was);
            i += done;
        }
        if (head < 0) v->pos = 0;
        return;
    }
    was = stage(ST_OWN);
    for (i = 0; i < frames && head >= 0;) {
        uint32_t data = g_pending[head].pkt[P_DATA], len = to_frames(v, g_pending[head].pkt[P_SIZE]), n, n1;
        float f, l0, r0, l1, r1;
        if (v->pos >= len) {
            g_pending[head].played = 1;
            v->pos -= len;
            head = next_packet(v->obj, head + 1);
            continue;
        }
        n = (uint32_t)v->pos, n1 = n + 1 < len ? n + 1 : n;
        f = (float)(v->pos - n);
        fetch(v, data, n, &l0, &r0);
        if (n1 == n) { /* the packet's last frame leads into the next packet's first: holding it clicked at every joint */
            int next = next_packet(v->obj, head + 1);
            if (next >= 0 && to_frames(v, g_pending[next].pkt[P_SIZE])) data = g_pending[next].pkt[P_DATA], n1 = 0;
        }
        fetch(v, data, n1, &l1, &r1);
        emit(v, out + 2 * i, l0 + (l1 - l0) * f, r0 + (r1 - r0) * f, &G, a, send ? send + SENDS * i : NULL);
        v->pos += dt;
        i++;
    }
    stage(was);
    if (head < 0) v->pos = 0; /* starved: the next packet starts from its beginning */
}

static volatile long g_filter_hist[4];
static volatile long g_hf_hist[5]; /* SetI3DL2Source high-frequency loss: >-100, ..-1000, ..-3000, ..-6000, below (1/100 dB) */
static void voices_report(uint32_t frames)
{
    static uint32_t next, mixed;
    int top[8] = {-1, -1, -1, -1, -1, -1, -1, -1}, i, k;
    mixed += frames;
    if (dslog() < 1 || now_ms() < next) return;
    next = now_ms() + 10000;
    for (i = 0; i < MAX_VOICES; i++)
        for (k = 0; k < 8; k++)
            if (g_voices[i].obj && g_voices[i].energy > 0 && (top[k] < 0 || g_voices[i].energy > g_voices[top[k]].energy)) {
                memmove(top + k + 1, top + k, (7 - k) * sizeof top[0]);
                top[k] = i;
                break;
            }
    for (k = 0; k < 8 && top[k] >= 0; k++) {
        Voice *v = &g_voices[top[k]];
        float gl, gr;
        gain(v, &gl, &gr);
        fprintf(stderr, "[DSOUND] voice %08X rms %.3f %s tag %X ch %u rate %u freq %u loop %d vol %.3f gain %.3f/%.3f"
                        " bins %d 3d %d out %08X\n",
                v->obj, sqrtf(v->energy / (mixed ? mixed : 1)), v->kind == K_STREAM ? "stream" : "buffer", v->tag,
                v->channels, v->rate, v->freq, v->looping, v->volume, gl, gr, v->nbins, v->is3d, v->out);
        if (dslog() > 0) { /* the chain: each level's own factors */
            const Voice *c = v;
            int depth;
            for (depth = 0; c && depth < 5; depth++, c = c->out ? voice(c->out) : NULL) {
                float a3l, a3r, bl, br;
                gain3d(c, &a3l, &a3r);
                gain_bins(c, &bl, &br);
                fprintf(stderr, "[DSOUND]   %d %08X vol %.3f head %.3f direct %.3f hf %.0f room %.3f 3d %.3f/%.3f bins %.3f/%.3f n%d step %.3f"
                                " lpf %d f %.3f q %.3f peq %d gk %.2f",
                        depth, c->obj, c->volume, c->headroom, c->direct, (double)c->direct_hf, c->room, a3l, a3r, bl, br,
                        c->nbins, step(c), c->lpf, (double)c->lp_f[0], (double)c->lp_q[0], c->peq, (double)c->peq_gk);
                if (c->vd)
                    fprintf(stderr, " | vd dist %d cone %d front %d rear %d direct %d room %d pitch %d ang %.1f %.1f",
                            c->vdraw[1], c->vdraw[2], c->vdraw[3], c->vdraw[4], c->vdraw[7], c->vdraw[8], c->vdraw[9],
                            (double)*(const float *)&c->vdraw[10], (double)*(const float *)&c->vdraw[11]);
                if (c->is3d)
                    fprintf(stderr, " | pos %.1f %.1f %.1f min %.1f max %.1f", (double)c->pos3d[0], (double)c->pos3d[1],
                            (double)c->pos3d[2], (double)c->min_dist, (double)c->max_dist);
                fprintf(stderr, "\n");
            }
        }
    }
    {
        int nvd = 0, n3d = 0;
        for (i = 0; i < MAX_VOICES; i++) nvd += g_voices[i].obj && g_voices[i].vd, n3d += g_voices[i].obj && g_voices[i].is3d;
        fprintf(stderr, "[DSOUND] voices with voice data %d, with a 3D position %d; I3DL2 HF loss set >-1 dB %ld, -1..-10 %ld,"
                        " -10..-30 %ld, -30..-60 %ld, below %ld\n", nvd, n3d, g_hf_hist[0], g_hf_hist[1], g_hf_hist[2],
                g_hf_hist[3], g_hf_hist[4]);
        memset((void *)g_hf_hist, 0, sizeof g_hf_hist);
        fprintf(stderr, "[DSOUND] SetFilter by mode: bypass %ld DLS2 %ld PEQ %ld multi %ld\n", g_filter_hist[0], g_filter_hist[1],
                g_filter_hist[2], g_filter_hist[3]);
        memset((void *)g_filter_hist, 0, sizeof g_filter_hist);
    }
    for (i = 0; i < MAX_VOICES; i++) g_voices[i].energy = 0;
    mixed = 0;
}

/* FZ_DSOUND_TRACE=<file.csv>: what every audible voice plays in every period
 * (frame, buffer, data, format, frequency, Doppler, step, gains, position) */
static void trace(const Voice *v, uint32_t frame)
{
    /* through a queue: the title's threads wait for this lock, and a disk
     * write under it stopped them, and the picture, for tens of ms */
    static RecompLogQueue *q;
    static int on = -1;
    char s[256];
    if (on < 0) {
        const char *e = getenv("FZ_DSOUND_TRACE");
        FILE *f = e && *e ? fopen(e, "w") : NULL;
        on = f && (q = recomp_log_queue_open(f, 1u << 20)) != NULL;
        if (on) fprintf(f, "frame,obj,kind,data,tag,rate,freq,doppler,step,left,right,pos,loop,fade,volume,voicedata,azimuth,elevation\n");
    }
    if (on && v->last_g[0] + v->last_g[1] > 0.003f)
        recomp_log_queue_write(q, s, (size_t)snprintf(s, sizeof s, "%u,%08X,%d,%08X,%X,%u,%u,%.5f,%.5f,%.4f,%.4f,%.1f,%d,%d,%.4f,%.4f,%.1f,%.1f\n", frame, v->obj, v->kind,
                v->kind == K_STREAM ? 0 : MEM32(v->obj + O_DATA) + v->region_start, v->tag, v->rate, v->freq,
                doppler(v), step(v), v->last_g[0], v->last_g[1], v->pos, v->looping, v->fading,
                v->volume, v->vd ? v->vd_gain : 1, v->vd_az, v->vd_el));
}

/* The effects on or off while the title runs. The full way and the light one
 * keep a voice's direction and level apart, and the light one mutes voices by
 * a rule the full one does not have: every voice is set up again. What rang in
 * the filters neither of them runs meanwhile is let go. Lock held. */
static void fx_follow(void)
{
    const int want = g_fx_want;
    int i;
    if (want < 0 || want == g_fx_on) return;
    g_fx_on = want;
    g_set_gen = ++g_stamp;
    for (i = 0; i < MAX_VOICES; i++) g_voices[i].masked = 0;
    memset(g_dir, 0, sizeof g_dir);
    for (i = 0; i < 2; i++) {
        memset(g_rv[i].comb_buf, 0, sizeof g_rv[i].comb_buf), memset(g_rv[i].comb_store, 0, sizeof g_rv[i].comb_store);
        memset(g_rv[i].ap_buf, 0, sizeof g_rv[i].ap_buf);
    }
    fprintf(stderr, "[DSOUND] enhanced audio %s\n", want ? "on" : "off");
}

/* frames of interleaved stereo floats */
static void mix_part(float *out, uint32_t frames)
{
    static float sends[SENDS * 4096];
    static uint32_t now;
    uint16_t hot[MAX_VOICES]; /* the voices to look at: some 75 of the 4096 */
    int fx, i, j, nhot = 0;
    uint32_t k;
    stage_start();
    memset(out, 0, (size_t)frames * 2 * sizeof *out);
    LOCK_MIXER();
    fx_follow();
    fx = fx_enabled();
    if (fx) memset(sends, 0, frames * SENDS * sizeof *sends);
    for (i = 0; i < MAX_VOICES; i += 8) {
        if (!*(const uint64_t *)(g_hot + i)) continue;
        for (j = i; j < i + 8; j++)
            if (g_hot[j]) hot[nhot++] = (uint16_t)j;
    }
    if (!fx) {
        stage(ST_MASK);
        light_begin(hot, nhot);
        stage(ST_OTHER);
    }
    for (j = 0; j < nhot; j++) {
        Voice *v = &g_voices[i = hot[j]];
        if (v->obj && v->kind == K_STREAM && (!v->paused || (v->fading && v->heard))) {
            v->fading = v->paused;
            mix_stream(v, out, frames, fx ? sends : NULL);
        } else if (v->obj && v->kind != K_STREAM && v->playing && !v->paused) {
            mix_buffer(v, out, frames, fx ? sends : NULL);
            if (!v->playing) v->heard = 0;
        } else {
            v->heard = v->fading = 0;
            g_hot[i] = 0;
            continue;
        }
        g_mixed++;
        trace(v, now);
        if (v->fading) v->fading = v->heard = 0;
    }
    if (!fx) light_end(out, frames);
    for (k = 0; k < frames && g_tail_left; k++, g_tail_left--, g_tail_at = (g_tail_at + 1) & (TAIL_FRAMES - 1)) {
        float *t = g_tail + 2 * g_tail_at, *ts = g_tail_sends + SENDS * g_tail_at;
        int j;
        out[2 * k] += t[0], out[2 * k + 1] += t[1];
        for (j = 0; j < SENDS; j++) {
            if (fx) sends[SENDS * k + j] += ts[j];
            ts[j] = 0;
        }
        t[0] = t[1] = 0;
    }
    now += frames;
    voices_report(frames);
    UNLOCK();
    if (fx) fx_process(out, sends, frames);
    /* limiter: a stereo-linked gain that drops at once to keep a peak at
     * -1 dB and recovers over ~150 ms, so loud passages are turned down
     * rather than bent (a fixed curve from 0.6 up distorted every loud
     * sample: grit and crackle); a soft knee from 0.95 only catches what
     * remains */
    stage(ST_LIMIT);
    {
        static float lim = 1;
        static float rel;
        __m128 low = _mm_setzero_ps(), high = low;
        float p[4], peak;
        if (rel == 0) rel = 1.0f - expf(-1.0f / (0.150f * AUDIO_RATE));
        for (k = 0; k + 4 <= frames * 2; k += 4) {
            const __m128 y = _mm_loadu_ps(out + k);
            low = _mm_min_ps(low, y), high = _mm_max_ps(high, y);
        }
        low = _mm_max_ps(high, _mm_sub_ps(_mm_setzero_ps(), low));
        _mm_storeu_ps(p, low), peak = fmaxf(fmaxf(p[0], p[1]), fmaxf(p[2], p[3]));
        if (lim > 0.999f && peak <= 0.891f && !(frames & 1)) lim = 1; /* nothing to do: nearly every period */
        else for (k = 0; k < frames * 2; k += 2) {
            float a = fmaxf(fabsf(out[k]), fabsf(out[k + 1]));
            float want = a * lim > 0.891f ? 0.891f / a : 1.0f;
            int c;
            if (want < lim) lim = want;
            else lim += (fminf(want, 1.0f) - lim) * rel;
            for (c = 0; c < 2; c++) {
                float y = out[k + c] * lim, b = fabsf(y);
                if (b > 0.95f) y = copysignf(0.95f + 0.05f * tanhf((b - 0.95f) / 0.05f), y);
                out[k + c] = y;
            }
        }
    }
    stage(ST_OTHER);
}

/* ---------------- output ---------------- */

#define PERIOD 256 /* frames mixed at a time (5.3 ms) */

/* FZ_DSOUND_PROFILE=1: the cost line's time split by stage (the cycles of
 * each, scaled to the line's ms), and the tails the title's thread mixed. */
static void stage_report(double ms)
{
    uint64_t total = 0;
    int s;
    for (s = 0; s < ST_COUNT; s++) total += g_st_cycles[s];
    if (!total) return;
    fprintf(stderr, "[DSOUND] stages (ms):");
    for (s = 0; s < ST_COUNT; s++) fprintf(stderr, " %s %.1f", g_st_name[s], ms * (double)g_st_cycles[s] / (double)total);
    fprintf(stderr, "; tails on the title's thread %u, %u frames, %.1f ms\n", g_tail_calls, g_tail_frames,
            ms * (double)g_tail_cycles / (double)total);
    memset(g_st_cycles, 0, sizeof g_st_cycles);
    g_tail_calls = g_tail_frames = 0, g_tail_cycles = 0;
}

/* the periods mixed in a row: at most half of what is queued */
static int burst_for(int most, int high)
{
    if (most > high / (2 * PERIOD)) most = high / (2 * PERIOD);
    return most < 1 ? 1 : most;
}

static DWORD WINAPI out_thread(void *arg)
{
    static float mixbuf[2 * PERIOD];
    static int16_t pcm[2 * PERIOD];
    int have_dev, low = 0, high = 0, i, burst = 1, burst_max = 1, left = 0, buf = 0;
    LARGE_INTEGER f, t0, t;
    uint64_t done = 0;
    (void)arg;
#ifdef _WIN32
    SetThreadDescription(GetCurrentThread(), L"dsound-mixer");
#endif
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
    _MM_SET_FLUSH_ZERO_MODE(_MM_FLUSH_ZERO_ON); /* filters fading into denormals cost more than sound */
    t_prof = g_prof;
    have_dev = xa2_init();
    if (have_dev) buf = xa2_get_buffer_size(), xa2_pacing_marks(buf, xa2_get_buffer_count(), PERIOD, &low, &high);
    fprintf(stderr, "[DSOUND] mixer up: %s, %d..%d frames queued, enhanced audio %s\n",
            have_dev ? XA2_BACKEND_NAME : "no device (timer)", low, high, g_fx_on ? "on" : "off");
    {
        const char *wav = getenv("RECOMP_AUDIO_WAV"), *secs = getenv("RECOMP_AUDIO_WAV_SECS");
        if (wav && *wav) apu_wav_open(wav, secs ? atof(secs) : 0.0);
    }
    /* On one processor every period mixed alone starts with the caches full of
     * the game's graphics, and leaves them full of sound. There four periods
     * (21 ms) are mixed in a row, at most half of what is queued, so a change
     * of the title's is heard up to 16 ms later. FZ_DSOUND_BURST=<periods>. */
    {
        const char *e = getenv("FZ_DSOUND_BURST");
        burst_max = e && *e ? atoi(e) : xbox_HostSpinAllowed() ? 1 : 4;
        burst = burst_for(burst_max, high);
        if (burst > 1) fprintf(stderr, "[DSOUND] %d periods mixed at a time\n", burst);
    }
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&t0);
    for (;;) {
        if (xa2_follow_settings()) { /* another output, or none that opens */
            have_dev = xa2_is_active(), left = 0;
            if (have_dev) {
                buf = xa2_get_buffer_size(), xa2_pacing_marks(buf, xa2_get_buffer_count(), PERIOD, &low, &high);
                burst = burst_for(burst_max, high);
            } else
                QueryPerformanceCounter(&t0), done = 0; /* the timer below counts from here */
            fprintf(stderr, "[DSOUND] output changed: %s, %d..%d frames queued\n", have_dev ? "device" : "no device (timer)",
                    have_dev ? low : 0, have_dev ? high : 0);
        }
        if (have_dev) {
            const int mark = high - (burst - 1) * PERIOD;
            int queued;
            if (left > 0) left--;
            else if ((queued = xa2_queued_samples()) >= mark) {
                /* FZ_DSOUND_WAKE: the queue drains a device buffer at a time
                 * (or smoothly), so it cannot fall under the mark before
                 * (queued - mark - buf) frames have played; sleep that long,
                 * then poll as before */
                const int ms = g_sw_wake ? (queued - mark - buf) * 1000 / AUDIO_RATE : 0;
                Sleep(ms > burst ? (DWORD)ms : (DWORD)burst);
                continue;
            } else left = burst - 1;
        } else { /* without a device keep real time, so streams still complete at playback pace */
            QueryPerformanceCounter(&t);
            if ((uint64_t)((t.QuadPart - t0.QuadPart) * AUDIO_RATE / f.QuadPart) < done + PERIOD) {
                Sleep(1);
                continue;
            }
        }
        QueryPerformanceCounter(&t);
        mix_part(mixbuf, PERIOD);
        { /* what the mixer costs, every 10 s of sound */
            static int64_t spent;
            static uint32_t periods;
            LARGE_INTEGER e;
            QueryPerformanceCounter(&e);
            spent += e.QuadPart - t.QuadPart;
            if (++periods == 10 * AUDIO_RATE / PERIOD) {
                fprintf(stderr, "[DSOUND] 10 s of sound mixed in %.0f ms (wall); %.1f voices at a time, %.1f of them silent or masked, %.1f directions\n",
                        spent * 1e3 / f.QuadPart, (double)g_mixed / periods, (double)g_mixed_silent / periods, (double)g_dirs_run / periods);
                if (t_prof) stage_report(spent * 1e3 / f.QuadPart);
                spent = 0, periods = g_mixed = g_mixed_silent = g_dirs_run = 0;
            }
        }
        for (i = 0; i < 2 * PERIOD; i++) {
            float x = mixbuf[i] * 32767.0f;
            pcm[i] = (int16_t)(x > 32767.0f ? 32767 : x < -32768.0f ? -32768 : x);
        }
        if (apu_wav_is_open()) apu_wav_write(pcm, PERIOD);
        if (have_dev) xa2_submit_samples(pcm, PERIOD);
        done += PERIOD;
    }
}

/* ---------------- objects ---------------- */

static void voice_init(Voice *v, uint32_t obj, int kind)
{
    memset(v, 0, sizeof *v);
    v->obj = obj;
    v->kind = kind;
    v->volume = v->direct = v->doppler = v->cone_outside = v->headroom = 1;
    v->room = -1;
    v->min_dist = 1, v->max_dist = 1e9f;
    v->cone_in = v->cone_out = 360;
    v->tag = 1, v->channels = 2, v->align = 4, v->bits = 16, v->rate = AUDIO_RATE;
}

/* an ear's response at 0 Hz, in thousandths */
static int dir_sum(const Voice *v, int ear)
{
    float t = 0;
    int k;
    for (k = 0; k < 32; k++) t += v->dir_tar[ear][k];
    return (int)(1000 * t);
}
static void mixer_selftest(void)
{
    /* header sample 1000 at step index 0, then nibbles 0 add 7 >> 3 = 0;
     * nibble 7 (the third) adds 0 + 7 + 3 + 1 and moves to index 8 (step 16),
     * where nibble 0 adds 2 */
    static const uint8_t block[36] = {0xE8, 0x03, 0, 0, 0x00, 0x07};
    int16_t pcm[ADPCM_FRAMES + 1];
    static Voice v, w;
    float l, r, l3, r3;
    int behind, ahead, right;
    adpcm_block(block, 1, pcm);
    /* 3D: twice the minimum distance is half as loud, a one-point curve
     * halfway is half; the direction table's lookup: the lows quieter
     * from ahead than from behind; from the right the left ear waits and
     * keeps more of the lows (the table's far response) */
    voice_init(&v, 0, K_BUFFER);
    v.is3d = 1, v.max_dist = 100, v.pos3d[2] = 2;
    gain(&v, &l, &r);
    direction(&v), ahead = dir_sum(&v, 1), v.dir_on = 0;
    v.pos3d[2] = -2, direction(&v), behind = dir_sum(&v, 1), v.dir_on = 0;
    v.pos3d[0] = 2, v.pos3d[2] = 0, direction(&v), right = dir_sum(&v, 0) > dir_sum(&v, 1) && v.dir_itd > 0;
    voice_init(&w, 0, K_BUFFER);
    w.is3d = 1, w.max_dist = 3, w.pos3d[2] = 2, w.ncurve = 1, w.curve[0] = 0;
    gain(&w, &l3, &r3);
    /* the gains include the speakers' mix-bin headroom (default 6 dB) */
    l /= g_bin_headroom[6], r /= g_bin_headroom[7], l3 /= g_bin_headroom[6];
    if (pcm[0] != 1000 || pcm[1] != 1000 || pcm[2] != 1000 || pcm[3] != 1011 || pcm[4] != 1013 ||
        fabsf(l - 0.3535f) > 1e-3f || fabsf(r - 0.3535f) > 1e-3f || fabsf(l3 - 0.3535f) > 1e-3f || ahead >= behind || !right)
        fprintf(stderr, "[DSOUND] mixer self-test FAILED (adpcm %d %d %d %d %d, 3d %g %g %g, direction %d %d %d)\n", pcm[0],
                pcm[1], pcm[2], pcm[3], pcm[4], l, r, l3, ahead, behind, right);
}

/* The settings changed: the mixer takes FZ_DSOUND_FX up with its next period. */
void fz_dsound_fx_again(void)
{
    const char *e = getenv("FZ_DSOUND_FX");
    g_fx_want = !(e && *e == '0');
}

static BOOL CALLBACK init_once(PINIT_ONCE once, PVOID p, PVOID *ctx)
{
    const char *e = getenv("FZ_DSOUND_FX");
    (void)once, (void)p, (void)ctx;
    fx_init();
    mixer_selftest();
    g_fx_on = !(e && *e == '0');
    e = getenv("FZ_DSOUND_XTALK");
    g_xtalk = !(e && *e == '0');
    e = getenv("FZ_DSOUND_TONE");
    g_tone = e && *e == '1';
    mix_switches();
    if (!g_sw_cvt || g_sw_fir != FIR_DEFAULT || !g_sw_setgen || !g_sw_blocks || !g_sw_wake || g_prof)
        fprintf(stderr, "[DSOUND] mixer switches: cvt %d fir %d setgen %d blocks %d wake %d profile %d\n", g_sw_cvt, g_sw_fir,
                g_sw_setgen, g_sw_blocks, g_sw_wake, g_prof);
    InitializeCriticalSection(&g_lock);
    CloseHandle(CreateThread(NULL, 0, out_thread, NULL, 0, NULL));
    return TRUE;
}
static void init(void)
{
    static INIT_ONCE once = INIT_ONCE_STATIC_INIT;
    InitOnceExecuteOnce(&once, init_once, NULL, NULL);
}

static uint32_t new_object(int kind)
{
    uint32_t o = guest_alloc(O_BYTES, 16);
    int i;
    init();
    if (!o) return 0;
    MEM32(o + O_MAGIC) = MAGIC;
    MEM32(o + O_KIND) = (uint32_t)kind;
    MEM32(o + O_REFS) = 1;
    if (kind == K_DEVICE) return o;
    LOCK_ALL();
    for (i = 0; i < MAX_VOICES; i++)
        if (!g_voices[i].obj) {
            voice_init(&g_voices[i], o, kind);
            g_hot[i] = 1;
            MEM32(o + O_VOICE) = (uint32_t)i + 1;
            break;
        }
    UNLOCK();
    if (!MEM32(o + O_VOICE)) fprintf(stderr, "[DSOUND] out of voices: %08X stays silent\n", o);
    return o;
}

static void set_format(uint32_t o, uint32_t wfx)
{
    /* WAVEFORMATEX: wFormatTag, nChannels, nSamplesPerSec, nAvgBytesPerSec, nBlockAlign, wBitsPerSample */
    Voice *v = voice(o);
    if (!wfx || !v) return;
    LOCK_V(v);
    tail(v);
    v->tag = MEM16(wfx), v->channels = MEM16(wfx + 2), v->rate = MEM32(wfx + 4), v->align = MEM16(wfx + 12),
    v->bits = MEM16(wfx + 14);
    v->cache_addr[0] = v->cache_addr[1] = 0;
    if (v->tag != 1 && v->tag != WAVE_FORMAT_XBOX_ADPCM) v->align = 0; /* unknown: silent */
    UNLOCK();
    if (dslog())
        fprintf(stderr, "[DSOUND] %08X format tag %04X ch %u rate %u bps %u align %u bits %u\n", o, MEM16(wfx),
                MEM16(wfx + 2), MEM32(wfx + 4), MEM32(wfx + 8), MEM16(wfx + 12), MEM16(wfx + 14));
}

static void log_args(const char *name, int n, int ptr_words);

/* ---------------- device ---------------- */

static uint32_t g_device;

void dsh_DirectSoundCreate(void)
{ /* (pGuid, ppDirectSound, pUnkOuter) */
    if (!g_device) g_device = new_object(K_DEVICE);
    MEM32(ARG(1)) = g_device;
    ret(S_OK_, 3);
}
void dsh_IDirectSound_Release(void) { ret(1, 1); } /* the device lives for the whole run */
void dsh_IDirectSound_SynchPlayback(void) { ret(S_OK_, 1); }
void dsh_IDirectSound_CommitDeferredSettings(void) { ret(S_OK_, 1); }
void dsh_IDirectSound_SetDopplerFactor(void)
{
    log_args("IDirectSound_SetDopplerFactor", 3, 0);
    ret(S_OK_, 3);
}
void dsh_IDirectSound_SetI3DL2Listener(void)
{ /* (pDS, LPCDSI3DL2LISTENER, dwApply): lRoom, lRoomHF, flRoomRolloffFactor,
   * flDecayTime, flDecayHFRatio, lReflections, flReflectionsDelay, lReverb, ... */
    uint32_t q = ARG(1);
    log_args("IDirectSound_SetI3DL2Listener", 3, 12);
    if (q) {
        int32_t room = (int32_t)MEM32(q), reverb = (int32_t)MEM32(q + 28);
        float t = memf(q + 12), hf = memf(q + 16);
        reverb_set(&g_rv[0], room, reverb, t, hf);
        if (dslog())
            fprintf(stderr, "[DSOUND] I3DL2 listener: room %d reverb %d decay %.2f s hf ratio %.2f -> reverb in %.3f, feedback %.3f..%.3f\n",
                    room, reverb, (double)t, (double)hf, (double)g_rv[0].in, (double)g_rv[0].comb_fb[0], (double)g_rv[0].comb_fb[7]);
    }
    ret(S_OK_, 3);
}
void dsh_IDirectSound_SetMixBinHeadroom(void)
{ /* (pDS, dwMixBin, dwHeadroom) */
    uint32_t bin = ARG(1), h = ARG(2);
    LOCK_ALL();
    if (bin < 32) g_bin_headroom[bin] = 1.0f / (float)(1u << (h > 7 ? 7 : h));
    UNLOCK();
    if (dslog()) fprintf(stderr, "[DSOUND] SetMixBinHeadroom bin %u headroom %u\n", bin, h);
    ret(S_OK_, 3);
}
void dsh_IDirectSound_SetEffectData(void)
{ /* (pDS, dwEffectIndex, dwOffset, pvData, dwDataSize, dwFlags): the 2x1
   * mixers' gains (DSFX_MIXER_2x1_PARAMS.dwGains at 0x20/0x24, 24-bit
   * fractions) */
    uint32_t fx = ARG(1), off = ARG(2), p = ARG(3), n = ARG(4);
    if (fx >= FX_FIRST_MIXER && fx < FX_FIRST_MIXER + 4 && p && n >= 4 && off >= 0x20 && off + n <= 0x28) {
        uint32_t k;
        for (k = 0; k < n / 4; k++) {
            int32_t v = (int32_t)(MEM32(p + k * 4) << 8) >> 8;
            g_mix[fx - FX_FIRST_MIXER][(off - 0x20) / 4 + k] = (float)v / 8388608.0f;
        }
        if (dslog() && InterlockedIncrement(&g_mix_calls) <= 64)
            fprintf(stderr, "[DSOUND] mixer %u gains A %.3f B %.3f\n", fx, (double)g_mix[fx - FX_FIRST_MIXER][0],
                    (double)g_mix[fx - FX_FIRST_MIXER][1]);
    }
    ret(S_OK_, 6);
}
void dsh_IDirectSound_GetEffectData(void)
{ /* (pDS, dwEffectIndex, dwOffset, lpvData, dwDataSize) */
    if (ARG(3)) memset(HOSTP(ARG(3)), 0, ARG(4));
    ret(S_OK_, 5);
}
void dsh_IDirectSound_GetOutputLevels(void)
{ /* (pDS, LPDSOUTPUTLEVELS, bResetPeak) */
    if (ARG(1)) memset(HOSTP(ARG(1)), 0, 0x90);
    ret(S_OK_, 3);
}
void dsh_IDirectSound_DownloadEffectsImage(void)
{
    /* (pDS, lpvImageBuffer, dwImageSize, pImageLoc, ppImageDesc): an image with no effects */
    static uint32_t desc;
    if (!desc) desc = guest_alloc(0x1000, 16); /* DSEFFECTIMAGEDESC: dwEffectCount 0, dwTotalScratchSize 0 */
    if (ARG(4)) MEM32(ARG(4)) = desc;
    ret(S_OK_, 5);
}
void dsh_XAudioSetEffectData(void)
{ /* (dwEffectIndex, pDesc, pRawDesc): a high-level description; type 12
   * (DSFX_EFFECT_TYPE_I3DL2REVERB) carries a DSI3DL2LISTENER after the type */
    uint32_t fx = ARG(0), d = ARG(1);
    if (d && MEM32(d) == 12 && (fx == FX_REVERB_A || fx == FX_REVERB_A + 1)) {
        uint32_t q = d + 4;
        int32_t room = (int32_t)MEM32(q), reverb = (int32_t)MEM32(q + 28);
        float t = memf(q + 12), hf = memf(q + 16);
        Reverb *r = &g_rv[fx - FX_REVERB_A];
        reverb_set(r, room, reverb, t, hf);
        if (dslog() && InterlockedIncrement(&g_rv_calls[fx - FX_REVERB_A]) <= 16)
            fprintf(stderr, "[DSOUND] reverb %c: room %d reverb %d decay %.2f s hf ratio %.2f -> in %.3f, feedback %.3f..%.3f\n",
                    'A' + (int)(fx - FX_REVERB_A), room, reverb, (double)t, (double)hf, (double)r->in,
                    (double)r->comb_fb[0], (double)r->comb_fb[7]);
    }
    ret(S_OK_, 3);
}
/* the title's own table fill (0x3F5D8D): the 3D calculator's CHRTFSource
 * functions (distance, cone, front/rear, centre, Doppler ...) go through it;
 * left empty they are null calls and the voice data is stale stack */
void dsh_DirectSoundUseFullHRTF(void)
{
    guest_call(0x003F5D8Du, 0, NULL);
    ret(0, 0);
}

/* ---------------- buffers ---------------- */

/* the default headroom by the creation flags: DSBHEADROOM_DEFAULT_2D (600)
 * unless the voice is 3D (DSBCAPS_CTRL3D) or a submix destination
 * (DSBCAPS_MIXIN, FXIN, FXIN2), which default to 0 */
static void default_headroom(uint32_t o, uint32_t flags)
{
    Voice *v = voice(o);
    if (v) v->headroom = flags & (0x10u | 0x2000u | 0x80000u | 0x100000u) ? 1.0f : powf(10, -600 / 2000.0f);
    if (v) v->ctrl3d = (flags & 0x10u) != 0; /* DSBCAPS_CTRL3D */
}

static uint32_t create_buffer(uint32_t desc)
{
    /* DSBUFFERDESC: dwSize, dwFlags, dwBufferBytes, lpwfxFormat, lpMixBins, dwInputMixBin */
    uint32_t o = new_object(K_BUFFER), bytes = desc ? MEM32(desc + 8) : 0;
    if (!o) return 0;
    default_headroom(o, desc ? MEM32(desc + 4) : 0);
    if (bytes) {
        MEM32(o + O_DATA) = guest_alloc(bytes, 16);
        MEM32(o + O_SIZE) = bytes;
    }
    if (dslog() && desc)
        fprintf(stderr, "[DSOUND] buffer %08X flags %08X bytes %u mixbins %08X\n", o, MEM32(desc + 4), bytes,
                MEM32(desc + 0x10));
    if (desc) set_format(o, MEM32(desc + 0xC));
    LOCK_V(voice(o));
    if (desc) set_mixbins(voice(o), MEM32(desc + 0x10), 1);
    UNLOCK();
    return o;
}
void dsh_IDirectSound_CreateSoundBuffer(void)
{ /* (pDS, pdsbd, ppBuffer, pUnkOuter) */
    MEM32(ARG(2)) = create_buffer(ARG(1));
    ret(S_OK_, 4);
}
void dsh_DirectSoundCreateBuffer(void)
{ /* (pdsbd, ppBuffer) */
    MEM32(ARG(1)) = create_buffer(ARG(0));
    ret(S_OK_, 2);
}

static void play(uint32_t o, uint32_t flags)
{
    Voice *v = voice(o);
    count("Play");
    if (dslog() > 1)
        fprintf(stderr, "[DSOUND] play %08X flags %X data %08X size %u\n", o, flags, o ? MEM32(o + O_DATA) : 0,
                o ? MEM32(o + O_SIZE) : 0);
    if (!v) return;
    LOCK_V(v);
    HOT(v);
    v->playing = 1; /* from where it stopped: a finished one-shot is back at its start */
    v->looping = flags & DSBPLAY_LOOPING;
    UNLOCK();
}
static void stop(uint32_t o, uint32_t flags)
{
    Voice *v = voice(o);
    if (!v) return;
    LOCK_V(v);
    if (flags & 2) v->looping = 0; /* DSBSTOPEX_RELEASEWAVEFORM: play on to the end */
    else {
        tail(v);
        v->playing = 0;
    }
    UNLOCK();
}

void dsh_IDirectSoundBuffer_Play(void) { play(ARG(0), ARG(3)); ret(S_OK_, 4); }   /* (buf, r1, r2, dwFlags) */
void dsh_IDirectSoundBuffer_PlayEx(void) { play(ARG(0), ARG(3)); ret(S_OK_, 4); } /* (buf, REFERENCE_TIME, dwFlags) */
void dsh_IDirectSoundBuffer_Stop(void) { stop(ARG(0), 0); ret(S_OK_, 1); }
void dsh_IDirectSoundBuffer_StopEx(void) { stop(ARG(0), ARG(3)); ret(S_OK_, 4); } /* (buf, REFERENCE_TIME, dwFlags) */
void dsh_IDirectSoundBuffer_GetStatus(void)
{ /* (buf, pdwStatus) */
    Voice *v = voice(ARG(0));
    uint32_t st;
    LOCK_KEEP();
    st = v && v->playing ? DSBSTATUS_PLAYING | (v->looping ? DSBSTATUS_LOOPING : 0) : 0;
    UNLOCK();
    MEM32(ARG(1)) = st;
    ret(S_OK_, 2);
}
void dsh_IDirectSoundBuffer_GetCurrentPosition(void)
{ /* (buf, pdwPlay, pdwWrite) */
    Voice *v = voice(ARG(0));
    uint32_t pos;
    LOCK_KEEP();
    pos = v ? to_bytes(v, (uint32_t)v->pos) : 0;
    UNLOCK();
    if (ARG(1)) MEM32(ARG(1)) = pos;
    if (ARG(2)) MEM32(ARG(2)) = pos;
    ret(S_OK_, 3);
}
void dsh_IDirectSoundBuffer_SetCurrentPosition(void)
{ /* (buf, dwPlayCursor) */
    Voice *v = voice(ARG(0));
    LOCK_V(v);
    tail(v);
    if (v) v->pos = to_frames(v, ARG(1));
    UNLOCK();
    ret(S_OK_, 2);
}
void dsh_IDirectSoundBuffer_SetBufferData(void)
{ /* (buf, pvBufferData, dwBufferBytes) */
    Voice *v = voice(ARG(0));
    count("SetBufferData");
    LOCK_V(v);
    tail(v);
    MEM32(ARG(0) + O_DATA) = ARG(1);
    MEM32(ARG(0) + O_SIZE) = ARG(2);
    if (v) v->pos = 0, v->cache_addr[0] = v->cache_addr[1] = 0;
    UNLOCK();
    ret(S_OK_, 3);
}
void dsh_IDirectSoundBuffer_SetFormat(void) { set_format(ARG(0), ARG(1)); ret(S_OK_, 2); }
void dsh_IDirectSoundBuffer_Lock(void)
{
    /* (buf, dwOffset, dwBytes, ppvAudioPtr1, pdwAudioBytes1, ppvAudioPtr2, pdwAudioBytes2, dwFlags) */
    uint32_t o = ARG(0), size = MEM32(o + O_SIZE), off = size ? ARG(1) % size : 0, want = ARG(2), first;
    if (ARG(7) & 2 /* DSBLOCK_ENTIREBUFFER */) off = 0, want = size;
    first = want <= size - off ? want : size - off;
    MEM32(ARG(3)) = MEM32(o + O_DATA) + off;
    MEM32(ARG(4)) = first;
    if (ARG(5)) MEM32(ARG(5)) = first < want ? MEM32(o + O_DATA) : 0;
    if (ARG(6)) MEM32(ARG(6)) = want - first;
    ret(S_OK_, 8);
}
void dsh_IDirectSoundBuffer_Unlock(void) { ret(S_OK_, 5); }
void dsh_IDirectSoundBuffer_Release(void)
{
    uint32_t o = ARG(0), refs = MEM32(o + O_REFS) ? --MEM32(o + O_REFS) : 0; /* guest memory is not reclaimed */
    Voice *v = voice(o);
    if (!refs && v) {
        LOCK_ALL();
        tail(v);
        v->obj = 0;
        UNLOCK();
    }
    ret(refs, 1);
}
void dsh_IDirectSoundBuffer_GetVoiceProperties(void)
{
    if (ARG(1)) memset(HOSTP(ARG(1)), 0, 0x40);
    ret(S_OK_, 2);
}

/* (obj, value) setters of mixer state, for buffers and streams alike */
#define SETTER(name, field_update)                                                              \
    void dsh_##name(void)                                                                       \
    {                                                                                           \
        Voice *v = voice(ARG(0));                                                               \
        uint32_t a = ARG(1);                                                                    \
        count(#name);                                                                           \
        if (dslog() > 2) fprintf(stderr, "[DSOUND] %s %08X %d\n", #name, ARG(0), (int32_t)a); \
        if (v) {                                                                                \
            LOCK_V(v);                                                                          \
            field_update;                                                                       \
            UNLOCK();                                                                           \
        }                                                                                       \
        ret(S_OK_, 2);                                                                          \
    }
/* volume in 1/100 dB; pitch in 1/4096 octave from 48 kHz; frequency in Hz (0: the format's) */
SETTER(IDirectSoundBuffer_SetVolume, v->volume = powf(10, (int32_t)a / 2000.0f))
SETTER(IDirectSoundStream_SetVolume, v->volume = powf(10, (int32_t)a / 2000.0f))
SETTER(IDirectSoundBuffer_SetPitch, v->freq = (uint32_t)(AUDIO_RATE * pow(2, (int32_t)a / 4096.0)))
SETTER(IDirectSoundStream_SetPitch, v->freq = (uint32_t)(AUDIO_RATE * pow(2, (int32_t)a / 4096.0)))
SETTER(IDirectSoundBuffer_SetFrequency, v->freq = a)
SETTER(IDirectSoundBuffer_SetOutputBuffer, v->out = a)
SETTER(IDirectSoundStream_SetOutputBuffer, v->out = a)
SETTER(IDirectSoundStream_Pause, v->paused = a & 1; v->fading = v->paused; HOT(v)) /* DSSTREAMPAUSE_PAUSE */
/* headroom in 1/100 dB (DSBHEADROOM, 0..10000) */
SETTER(IDirectSoundBuffer_SetHeadroom, v->headroom = powf(10, -(float)(a > 10000 ? 10000 : a) / 2000.0f))
SETTER(IDirectSoundStream_SetHeadroom, v->headroom = powf(10, -(float)(a > 10000 ? 10000 : a) / 2000.0f))

void dsh_IDirectSoundBuffer_SetLoopRegion(void)
{ /* (buf, dwLoopStart, dwLoopLength) */
    Voice *v = voice(ARG(0));
    count("SetLoopRegion");
    LOCK_V(v);
    if (v) v->loop_start = ARG(1), v->loop_len = ARG(2);
    UNLOCK();
    ret(S_OK_, 3);
}
void dsh_IDirectSoundBuffer_SetPlayRegion(void)
{ /* (buf, dwPlayStart, dwPlayLength) */
    Voice *v = voice(ARG(0));
    count("SetPlayRegion");
    LOCK_V(v);
    tail(v);
    if (v) v->region_start = ARG(1), v->region_len = ARG(2), v->pos = 0; /* positions are within the region */
    UNLOCK();
    ret(S_OK_, 3);
}
void dsh_IDirectSoundStream_SetFormat(void) { set_format(ARG(0), ARG(1)); ret(S_OK_, 2); }

/* 3D source state, applied at once (DS3D_DEFERRED is treated as immediate) */
static int log3d(const char *name)
{
    static struct {
        const char *name;
        int n;
    } seen[32];
    int i;
    for (i = 0; i < 32 && seen[i].name && seen[i].name != name; i++) {}
    if (i == 32) return 0;
    seen[i].name = name;
    count(name);
    return dslog() && seen[i].n++ < 200;
}
/* setters not modelled: FZ_DSOUND_LOG shows their first calls' arguments, or
 * the struct ARG(1) points to (ptr_words) */
static void log_args(const char *name, int n, int ptr_words)
{
    int i;
    if (!log3d(name)) return;
    fprintf(stderr, "[DSOUND] %s %08X:", name, ARG(0));
    for (i = 0; ptr_words && i < ptr_words; i++) fprintf(stderr, " %08X", ARG(1) ? MEM32(ARG(1) + 4u * (uint32_t)i) : 0);
    for (i = 1; !ptr_words && i < n; i++) fprintf(stderr, " %08X", ARG(i));
    fprintf(stderr, "\n");
}
#define LOGGED(name, n, ptr_words)       \
    void dsh_##name(void)                \
    {                                    \
        log_args(#name, n, ptr_words);   \
        ret(S_OK_, n);                   \
    }
void dsh_IDirectSoundBuffer_SetPosition(void)
{ /* (buf, x, y, z, dwApply) */
    Voice *v = voice(ARG(0));
    count("SetPosition");
    LOCK_V(v);
    if (v) v->is3d = 1, v->pos3d[0] = argf(1), v->pos3d[1] = argf(2), v->pos3d[2] = argf(3);
    UNLOCK();
    ret(S_OK_, 5);
}
void dsh_IDirectSoundBuffer_SetMode(void)
{ /* (buf, dwMode, dwApply) */
    Voice *v = voice(ARG(0));
    LOCK_V(v);
    if (v) v->mode3d = (int)ARG(1);
    UNLOCK();
    ret(S_OK_, 3);
}
void dsh_IDirectSoundBuffer_SetMinDistance(void)
{ /* (buf, flMinDistance, dwApply) */
    Voice *v = voice(ARG(0));
    LOCK_V(v);
    if (v) v->min_dist = argf(1);
    UNLOCK();
    ret(S_OK_, 3);
}
void dsh_IDirectSoundBuffer_SetMaxDistance(void)
{ /* (buf, flMaxDistance, dwApply) */
    Voice *v = voice(ARG(0));
    LOCK_V(v);
    if (v) v->max_dist = argf(1);
    UNLOCK();
    ret(S_OK_, 3);
}
void dsh_IDirectSoundBuffer_SetRolloffCurve(void)
{ /* (buf, pflPoints, dwPointCount, dwApply) */
    Voice *v = voice(ARG(0));
    uint32_t n = ARG(2) < 32 ? ARG(2) : 32, i;
    LOCK_V(v);
    if (v) {
        v->ncurve = ARG(1) ? (int)n : 0;
        for (i = 0; i < (uint32_t)v->ncurve; i++) v->curve[i] = memf(ARG(1) + 4 * i);
    }
    UNLOCK();
    ret(S_OK_, 4);
}

/* setters that only shape sound the mixer does not model */
#define SILENT(name, n)      \
    void dsh_##name(void)    \
    {                        \
        count(#name);        \
        ret(S_OK_, n);       \
    }
/* (obj, LPCDSMIXBINS), buffers and streams alike */
#define MIXBINS(name, replace)                       \
    void dsh_##name(void)                            \
    {                                                \
        count(#name);                                \
        LOCK_V(voice(ARG(0)));                       \
        set_mixbins(voice(ARG(0)), ARG(1), replace); \
        UNLOCK();                                    \
        ret(S_OK_, 2);                               \
    }
MIXBINS(IDirectSoundBuffer_SetMixBins, 1)
MIXBINS(IDirectSoundBuffer_SetMixBinVolumes_8, 0)
MIXBINS(IDirectSoundStream_SetMixBins, 1)
MIXBINS(IDirectSoundStream_SetMixBinVolumes_8, 0)
/* DSFILTERDESC: dwMode, dwQCoefficient, adwCoefficients[4] (FCA, FCB, ...) */
static void set_filter(Voice *v, uint32_t d)
{
    /* DSFILTERDESC: dwMode, dwQCoefficient, dwCoefficients[4], one 16-bit
     * value in each: FCA's low and high word, then FCB's */
    uint32_t mode = MEM32(d), qc = MEM32(d + 4);
    uint32_t fca = (MEM32(d + 8) & 0xFFFF) | MEM32(d + 12) << 16, fcb = (MEM32(d + 16) & 0xFFFF) | MEM32(d + 20) << 16;
    int ch;
    v->lpf = !v->ctrl3d ? (mode & 1) != 0 : mode == 1;
    if (v->channels == 2) v->lpf = mode == 1;
    for (ch = 0; ch < 2 && v->lpf; ch++) {
        uint32_t w = ch && v->channels == 2 ? fcb : fca;
        float f = powf(2, (float)(int16_t)(w & 0xFFFF) / 4096.0f), q = (float)(w >> 16) / 32768.0f;
        v->lp_f[ch] = f < 0.003906f ? 0.003906f : f > 1 ? 1 : f;
        v->lp_q[ch] = q < 0.079407f ? 0.079407f : q > 1 ? 1 : q;
    }
    if (!v->lpf) memset(v->lp_s, 0, sizeof v->lp_s);
    v->peq = 0;
    if (!v->ctrl3d && v->channels == 1 && (mode & 2)) {
        uint16_t gw = (uint16_t)(fcb >> 16);
        float gain = gw < 0x8000 ? gw / 8192.0f : (gw >= 0xC000 && gw < 0xE000) ? -(float)(gw - 0xC000) / 8192.0f : 0.0f;
        if (gain != 0) {
            float half = 0.5f * powf(2, (float)(int16_t)(fcb & 0xFFFF) / 4096.0f);
            float w = asinf(half < 0.0001f ? 0.0001f : half > 0.999f ? 0.999f : half), gg = tanf(w < 1.5f ? w : 1.5f);
            float k = ldexpf(1.0f, (int)(qc & 7));
            v->peq_a1 = 1 / (1 + gg * (gg + k)), v->peq_a2 = gg * v->peq_a1, v->peq_a3 = gg * v->peq_a2;
            v->peq_gk = gain * k, v->peq = 1;
        }
    }
    if (!v->peq) v->peq_s[0] = v->peq_s[1] = 0;
}

void dsh_IDirectSoundBuffer_SetFilter(void)
{ /* (buf, LPCDSFILTERDESC) */
    Voice *v = voice(ARG(0));
    count("IDirectSoundBuffer_SetFilter");
    log_args("IDirectSoundBuffer_SetFilter", 2, 6);
    if (v && ARG(1)) {
        LOCK_V(v);
        set_filter(v, ARG(1));
        UNLOCK();
        g_filter_hist[MEM32(ARG(1)) & 3]++;
    }
    ret(S_OK_, 2);
}
/* DSENVELOPEDESC: dwEG (1: amplitude, 2: pitch and filter), dwMode (0: off),
 * dwDelay, dwAttack, dwHold, dwDecay, dwRelease, dwSustain (0..255), ...; times
 * in units of 512 output frames. Attack and release are played; a delay, hold,
 * decay or sustain below 255 is not (Forza sets none). */
static void set_eg(uint32_t obj, uint32_t d)
{
    Voice *v = voice(obj);
    if (!v || !d || MEM32(d) != 1) return;
    LOCK_V(v);
    v->attack = MEM32(d + 4) ? (MEM32(d + 12) & 0xFFF) * 512 : 0;
    v->release = MEM32(d + 4) ? (MEM32(d + 24) & 0xFFF) * 512 : 0;
    UNLOCK();
}
void dsh_IDirectSoundBuffer_SetEG(void)
{
    count("IDirectSoundBuffer_SetEG");
    log_args("IDirectSoundBuffer_SetEG", 2, 10);
    set_eg(ARG(0), ARG(1));
    ret(S_OK_, 2);
}
LOGGED(IDirectSoundBuffer_SetLFO, 2, 6)    /* DSLFODESC */
/* 3D effect setters: (buf, values..., dwApply), applied at once */
#define EFFECT(name, n, ptr_words, update)  \
    void dsh_##name(void)                   \
    {                                       \
        Voice *v = voice(ARG(0));           \
        int i_;                             \
        log_args(#name, n, ptr_words);      \
        LOCK_V(v);                          \
        if (v) { update; }                  \
        UNLOCK();                           \
        (void)i_;                           \
        ret(S_OK_, n);                      \
    }
EFFECT(IDirectSoundBuffer_SetVelocity, 5, 0, for (i_ = 0; i_ < 3; i_++) v->vel3d[i_] = argf(1 + i_))
EFFECT(IDirectSoundBuffer_SetDopplerFactor, 3, 0, v->doppler = argf(1))
EFFECT(IDirectSoundBuffer_SetConeOrientation, 5, 0, for (i_ = 0; i_ < 3; i_++) v->cone_dir[i_] = argf(1 + i_))
EFFECT(IDirectSoundBuffer_SetConeAngles, 4, 0, v->cone_in = (float)ARG(1); v->cone_out = (float)ARG(2))
EFFECT(IDirectSoundBuffer_SetConeOutsideVolume, 3, 0, v->cone_outside = powf(10, (int32_t)ARG(1) / 2000.0f))
/* DSI3DL2BUFFER: lDirect, lDirectHF, lRoom, lRoomHF, flRoomRolloffFactor,
 * Obstruction {lHFLevel, flLFRatio}, Occlusion {lHFLevel, flLFRatio} (1/100
 * dB). Obstruction and occlusion take lHFLevel at high frequencies and
 * lHFLevel * flLFRatio at low ones */
void dsh_IDirectSoundBuffer_SetI3DL2Source(void)
{ /* (buf, pds3db, dwApply) */
    Voice *v = voice(ARG(0));
    uint32_t p = ARG(1);
    float obs, obs_lf, occ, occ_lf, lf, room;
    log_args("IDirectSoundBuffer_SetI3DL2Source", 3, 9);
    if (!v || !p) {
        ret(S_OK_, 3);
        return;
    }
    obs = (float)(int32_t)MEM32(p + 20), obs_lf = memf(p + 24), occ = (float)(int32_t)MEM32(p + 28);
    occ_lf = memf(p + 32), lf = (float)(int32_t)MEM32(p) + obs * obs_lf + occ * occ_lf;
    LOCK_V(v);
    v->direct = powf(10, lf / 2000);
    room = (float)(int32_t)MEM32(p + 8) + occ * occ_lf; /* the room path is occluded too, not obstructed */
    v->room = room <= -10000 ? 0 : powf(10, room / 2000);
    v->direct_hf = (float)(int32_t)MEM32(p + 4) + obs * (1 - obs_lf) + occ * (1 - occ_lf);
    UNLOCK();
    g_hf_hist[v->direct_hf > -100 ? 0 : v->direct_hf > -1000 ? 1 : v->direct_hf > -3000 ? 2 : v->direct_hf > -6000 ? 3 : 4]++;
    ret(S_OK_, 3);
}
SILENT(IDirectSoundBuffer_Use3DVoiceData, 2)
void dsh_IDirectSoundStream_SetFilter(void)
{
    Voice *v = voice(ARG(0));
    log_args("IDirectSoundStream_SetFilter", 2, 6);
    if (v && ARG(1)) {
        LOCK_V(v);
        set_filter(v, ARG(1));
        UNLOCK();
    }
    ret(S_OK_, 2);
}
void dsh_IDirectSoundStream_SetEG(void)
{
    count("IDirectSoundStream_SetEG");
    log_args("IDirectSoundStream_SetEG", 2, 10);
    set_eg(ARG(0), ARG(1));
    ret(S_OK_, 2);
}
LOGGED(IDirectSoundStream_SetLFO, 2, 6)
SILENT(IDirectSoundStream_Use3DVoiceData, 2)

void dsh_IDirectSoundStream_GetVoiceProperties(void)
{
    if (ARG(1)) memset(HOSTP(ARG(1)), 0, 0x40);
    ret(S_OK_, 2);
}

/* DS3DCALCVOICEDATA as CDirectSound3DCalculator_GetVoiceData fills it (the
 * title's own code, decompiled/DSOUND): +0 flags of the fields that changed,
 * +4 distance volume (flag 1), +8 cone volume (2), +0xC/+0x10 front and rear
 * volume (4), +0x14/+0x18 centre volumes (8), +0x1C/+0x20 I3DL2 direct and
 * room levels (0x10; all LONG, 1/100 dB), +0x24 Doppler pitch (0x20; LONG,
 * 1/4096 octave), +0x28/+0x2C the source's angles (0x40; float),
 * +0x30/+0x34 the direct and reflected low-pass coefficients (0x80).
 * CDirectSoundVoice_Set3DVoiceData copies only the flagged fields (and
 * nothing when the low byte of the flags is 0): the others keep their last
 * value. The hardware feeds the HRTF filter from the angles; here they pan. */
static float mb_gain(float mb)
{
    float g = powf(10, mb / 2000.0f);
    return g > 4 ? 4 : g; /* levels are attenuations; a bad one must not blow up the mix */
}

static void set_voice_data(uint32_t obj, uint32_t p)
{
    static int logged;
    static const struct {
        int bit, from, n;
    } field[8] = {{1, 1, 1}, {2, 2, 1}, {4, 3, 2}, {8, 5, 2}, {0x10, 7, 2}, {0x20, 9, 1}, {0x40, 10, 2}, {0x80, 12, 2}};
    Voice *v = voice(obj);
    uint32_t flags;
    int k, i;
    int32_t *r;
    float az, el, gf, gr;
    if (!v || !p) return;
    flags = MEM32(p);
    if (!(flags & 0xFF)) return;
    LOCK_V(v);
    r = v->vdraw;
    if (!v->vd) memset(r, 0, sizeof v->vdraw); /* nothing given yet: no attenuation, straight ahead */
    for (k = 0; k < 8; k++)
        if (flags & (uint32_t)field[k].bit)
            for (i = 0; i < field[k].n; i++) r[field[k].from + i] = (int32_t)MEM32(p + 4u * (uint32_t)(field[k].from + i));
    memcpy(&az, &r[10], 4), memcpy(&el, &r[11], 4); /* degrees, as the title's calculator (0x3F56A2) gives them */
    if (!(az >= -360 && az <= 360)) az = 0;
    if (!(el >= -90 && el <= 90)) el = 0;
    gf = mb_gain((float)r[3]), gr = mb_gain((float)r[4]);
    v->vd = 1;
    /* front and rear both reach the two speakers: their power sum, at most unity */
    v->vd_gain = mb_gain((float)r[1] + (float)r[2] + (float)r[7]) * fminf(1.0f, sqrtf(gf * gf + gr * gr));
    v->vd_az = az, v->vd_el = el;
    v->vd_room = r[8] <= -10000 ? 0 : mb_gain((float)r[8]);
    v->vd_pitch = pow(2, (r[9] < -16384 ? -16384 : r[9] > 16384 ? 16384 : r[9]) / 4096.0);
    UNLOCK();
    if (dslog() && logged < 400 && (logged++ % 4) == 0) {
        fprintf(stderr,
                "[DSOUND] voice data %08X flags %02X: dist %d cone %d front %d rear %d centre %d/%d direct %d"
                " room %d pitch %d angles %.3f %.3f -> gain %.3f room %.3f pitch x%.3f\n",
                obj, flags & 0xFF, r[1], r[2], r[3], r[4], r[5], r[6], r[7], r[8], r[9], (double)az, (double)el,
                (double)v->vd_gain, (double)v->vd_room, v->vd_pitch);
    }
}

void dsh_IDirectSoundBuffer_Set3DVoiceData(void)
{ /* (pBuffer, pVoiceData) */
    count("Set3DVoiceData");
    set_voice_data(ARG(0), ARG(1));
    ret(S_OK_, 2);
}
void dsh_IDirectSoundStream_Set3DVoiceData(void)
{
    count("Set3DVoiceData");
    set_voice_data(ARG(0), ARG(1));
    ret(S_OK_, 2);
}


/* ---------------- streams ---------------- */

/* the title's XAPI SetEvent(HANDLE): handles are the kernel's to resolve */
#define XAPI_SET_EVENT 0x00264C58u

static void complete(uint32_t stream, const uint32_t *pkt, uint32_t status)
{
    if (pkt[P_COMPLETED]) MEM32(pkt[P_COMPLETED]) = status ? 0 : pkt[P_SIZE];
    if (pkt[P_STATUS]) MEM32(pkt[P_STATUS]) = status;
    if (pkt[P_EVENT]) guest_call(XAPI_SET_EVENT, 1, &pkt[P_EVENT]); /* the completion event, a handle */
    if (MEM32(stream + O_DATA)) {                   /* LPFNXMOCALLBACK(pStreamContext, pPacketContext, dwStatus) */
        uint32_t args[3];
        args[0] = MEM32(stream + O_SIZE), args[1] = pkt[P_CONTEXT], args[2] = status;
        guest_call(MEM32(stream + O_DATA), 3, args);
    }
}

/* completes a stream's packets (stream 0: every stream's), all of them or
 * (played) those the mixer has finished; one at a time, with the lock
 * released, since a callback may queue the next packet */
static void complete_stream(uint32_t stream, uint32_t status, int played)
{
    for (;;) {
        uint32_t s = 0, p[7];
        int i;
        LOCK_KEEP();
        for (i = 0; i < g_npending; i++)
            if ((!stream || g_pending[i].stream == stream) && (!played || g_pending[i].played)) {
                Voice *v;
                s = g_pending[i].stream;
                memcpy(p, g_pending[i].pkt, sizeof p);
                memmove(&g_pending[i], &g_pending[i + 1], (size_t)(--g_npending - i) * sizeof g_pending[0]);
                v = voice(s);
                if (!played && v) v->pos = 0; /* flushed: the next packet plays from its start */
                break;
            }
        UNLOCK();
        if (!s) return;
        complete(s, p, status);
    }
}

void dsh_DirectSoundDoWork(void)
{
    static uint32_t last;
    init();
    complete_stream(0, 0, 1); /* XMEDIAPACKET_STATUS_SUCCESS */
    if (dslog() && now_ms() - last > 10000) {
        int i;
        last = now_ms();
        fprintf(stderr, "[DSOUND] calls:");
        for (i = 0; i < 64 && g_calls[i].name; i++) fprintf(stderr, " %s %u", g_calls[i].name, g_calls[i].calls);
        fprintf(stderr, "\n");
    }
    ret(0, 0);
}

/* XMediaObject vtable entries (stdcall, `this` first) */
static void xmo_AddRef(void) { ret(++MEM32(ARG(0) + O_REFS), 1); }
static void xmo_Release(void)
{ /* the last release flushes: the caller frees its packets next */
    uint32_t s = ARG(0), refs = MEM32(s + O_REFS) ? --MEM32(s + O_REFS) : 0;
    if (!refs) {
        Voice *v;
        complete_stream(s, 0x8000000Bu, 0); /* XMEDIAPACKET_STATUS_FLUSHED */
        v = voice(s);
        LOCK_ALL();
        if (v) v->obj = 0;
        UNLOCK();
    }
    ret(refs, 1);
}
static void xmo_GetInfo(void)
{ /* XMEDIAINFO: dwFlags, dwInputSize, dwOutputSize, dwMaxLookahead */
    memset(HOSTP(ARG(1)), 0, 16);
    MEM32(ARG(1) + 4) = 0x800;
    ret(S_OK_, 2);
}
static void xmo_GetStatus(void)
{
    int n = 0, i;
    LOCK_KEEP();
    for (i = 0; i < g_npending; i++) n += g_pending[i].stream == ARG(0);
    UNLOCK();
    MEM32(ARG(1)) = n < (int)MEM32(ARG(0) + O_MAXPKT) ? 1 /* XMO_STATUSF_ACCEPT_INPUT_DATA */ : 0;
    ret(S_OK_, 2);
}
static void xmo_Process(void)
{ /* (this, pInputPacket, pOutputPacket) */
    uint32_t pkt = ARG(1), i;
    if (pkt) {
        if (MEM32(pkt + 0xC)) MEM32(MEM32(pkt + 0xC)) = E_PENDING_;
        if (MEM32(pkt + 8)) MEM32(MEM32(pkt + 8)) = 0;
        if (g_npending == MAX_PENDING) complete_stream(0, 0, 0);
        LOCK_KEEP();
        g_pending[g_npending].stream = ARG(0);
        g_pending[g_npending].played = 0;
        for (i = 0; i < 7; i++) g_pending[g_npending].pkt[i] = MEM32(pkt + 4 * i);
        g_npending++;
        UNLOCK();
    }
    ret(S_OK_, 3);
}
static void xmo_Discontinuity(void) { ret(S_OK_, 1); }
static void xmo_Flush(void)
{
    complete_stream(ARG(0), 0x8000000Bu, 0); /* XMEDIAPACKET_STATUS_FLUSHED */
    ret(S_OK_, 1);
}

/* the vtable's entries: guest code addresses no translated function uses,
 * above the kernel's thunks (0xFE000000 + 4 * ordinal) */
#define DSH_THUNK_BASE 0xFFFE0000u
static const recomp_func_t g_xmo[7] = {xmo_AddRef, xmo_Release, xmo_GetInfo, xmo_GetStatus,
                                       xmo_Process, xmo_Discontinuity, xmo_Flush};

recomp_func_t dsound_hle_lookup(uint32_t va)
{
    uint32_t i = (va - DSH_THUNK_BASE) / 4;
    if (va < DSH_THUNK_BASE || (va & 3) || i >= 7) return (recomp_func_t)0;
    return g_xmo[i];
}

static uint32_t create_stream(uint32_t desc)
{
    /* DSSTREAMDESC: dwFlags, dwMaxAttachedPackets, lpwfxFormat, lpfnCallback, lpvContext, lpMixBins */
    static uint32_t vtable;
    uint32_t o;
    int i;
    if (!vtable) {
        vtable = guest_alloc(7 * 4, 16);
        for (i = 0; i < 7; i++) MEM32(vtable + 4u * (uint32_t)i) = DSH_THUNK_BASE + 4u * (uint32_t)i;
    }
    o = new_object(K_STREAM);
    if (!o) return 0;
    if (dslog()) fprintf(stderr, "[DSOUND] stream %08X flags %08X packets %u\n", o, MEM32(desc), MEM32(desc + 4));
    MEM32(o + O_VTABLE) = vtable;
    default_headroom(o, MEM32(desc));
    MEM32(o + O_MAXPKT) = MEM32(desc + 4) ? MEM32(desc + 4) : 1;
    set_format(o, MEM32(desc + 8));
    LOCK_V(voice(o));
    set_mixbins(voice(o), MEM32(desc + 0x14), 1);
    UNLOCK();
    MEM32(o + O_DATA) = MEM32(desc + 0xC);
    MEM32(o + O_SIZE) = MEM32(desc + 0x10);
    return o;
}
void dsh_IDirectSound_CreateSoundStream(void)
{ /* (pDS, pdssd, ppStream, pUnkOuter) */
    MEM32(ARG(2)) = create_stream(ARG(1));
    ret(S_OK_, 4);
}
void dsh_DirectSoundCreateStream(void)
{ /* (pdssd, ppStream) */
    MEM32(ARG(1)) = create_stream(ARG(0));
    ret(S_OK_, 2);
}
void dsh_IDirectSoundStream_FlushEx(void)
{ /* (stream, REFERENCE_TIME, dwFlags) */
    complete_stream(ARG(0), 0x8000000Bu, 0);
    ret(S_OK_, 4);
}
