/* The DirectSound mixer's light path (FZ_DSOUND_FX=0, the old PCs' setting)
 * on synthetic sound only: a race-like scene of ADPCM, PCM and 8-bit voices,
 * mono and stereo, buffers and streams, 3D voices in a few directions, a
 * mixin chain, filters, one-shots and stops, driven through the same API
 * functions the title calls. The scene is mixed once with every switch of
 * the mixer off (the earlier code) and once with each on:
 *   FZ_DSOUND_CVT, FZ_DSOUND_FIR (1 and 2), FZ_DSOUND_SETGEN: the output must
 *   be bit-identical;
 *   FZ_DSOUND_BLOCKS: may differ by a float rounding, under -90 dBFS and in
 *   fewer than 0.1% of the 16-bit samples.
 * It also gives each one's time, split by stage.
 *
 * Then the effects are switched on and off again while the scene plays
 * (fz_dsound_fx_again, the settings menu): from a second after each switch the
 * sound must be as loud as in a run that never knew the other way. Last, the
 * mixer's own thread runs while the output becomes another one, none, and one
 * again: never more queued than the new output's mark, real time without one.
 *
 *   dsound_mix [--periods N] [--repeat N] [--cold KB] [--out DIR]
 *
 * --cold KB walks that much memory between bursts of four periods, as the
 * game's frame does between the mixer's bursts on one processor. --out
 * writes each run's float output (interleaved stereo, 48 kHz) to DIR. */
#include "recomp_log.h"
#include "dsound_hle.c"

#include <stdarg.h>

/* ---- what the mixer links against, outside the mixer ---- */
RECOMP_TLS uint32_t g_eax, g_ecx, g_edx, g_esp, g_ebx, g_esi, g_edi;
ptrdiff_t g_xbox_mem_offset;
uint32_t xbox_HeapAlloc(uint32_t size, uint32_t alignment)
{
    (void)size, (void)alignment;
    return 0;
}
recomp_func_t recomp_lookup_manual(uint32_t va)
{
    (void)va;
    return (recomp_func_t)0;
}
recomp_func_t recomp_lookup(uint32_t va)
{
    (void)va;
    return (recomp_func_t)0;
}
/* the output: large buffers, then small ones, then none that opens, then the
 * large ones again (output_changes); each plays a buffer when the mixer waited */
enum { OUT_LARGE, OUT_SMALL, OUT_NONE, OUT_AGAIN, OUTS };
static const struct { int size, count; } g_outs[OUTS] = {{1024, 8}, {512, 4}, {0, 0}, {1024, 8}};
static int g_out, g_queued, g_most[OUTS], g_periods[OUTS], g_strays, g_rounds, g_fed;
static DWORD g_none_since, g_none_ms;
int xa2_init(void) { return 1; }
int xa2_is_active(void) { return g_outs[g_out].size > 0; }
int xa2_submit_samples(const int16_t *samples, int num_samples)
{
    (void)samples;
    if (!xa2_is_active()) g_strays++;
    g_queued += num_samples, g_fed = 1;
    if (g_queued > g_most[g_out]) g_most[g_out] = g_queued;
    return 1;
}
int xa2_get_buffer_size(void) { return g_outs[g_out].size; }
int xa2_get_buffer_count(void) { return g_outs[g_out].count; }
int xa2_queued_samples(void)
{
    const int q = g_queued;
    if (!g_fed && q >= g_outs[g_out].size) g_queued -= g_outs[g_out].size;
    g_fed = 0;
    return q;
}
int xa2_follow_settings(void)
{
    if (g_out == OUT_NONE ? (g_none_ms = GetTickCount() - g_none_since) < 400 : g_rounds++ < 400) return 0;
    if (g_out == OUT_AGAIN) ExitThread(0);
    g_out++, g_rounds = g_queued = 0;
    g_none_since = GetTickCount();
    return 1;
}
int apu_wav_open(const char *path, double max_secs)
{
    (void)path, (void)max_secs;
    return 0;
}
int apu_wav_is_open(void) { return 1; }
void apu_wav_write(const int16_t *samples, int count)
{
    (void)samples, (void)count;
    g_periods[g_out]++;
}
int xbox_HostSpinAllowed(void) { return 0; }
RecompLogQueue *recomp_log_queue_open(FILE *f, size_t bytes)
{
    (void)f, (void)bytes;
    return NULL;
}
void recomp_log_queue_write(RecompLogQueue *q, const void *p, size_t n) { (void)q, (void)p, (void)n; }

/* ---- guest memory and the title's calls ---- */
#define GUEST_BYTES (32u << 20)
#define STACK 0x000F0000u   /* the caller's stack, for the API's arguments */
#define SCRATCH 0x000E0000u /* structures the calls point to */
#define OBJECTS 0x00010000u
static uint32_t g_rnd;
static uint32_t rnd(void)
{
    g_rnd = g_rnd * 1664525u + 1013904223u;
    return g_rnd >> 8;
}
static uint32_t fbits(float f)
{
    uint32_t u;
    memcpy(&u, &f, 4);
    return u;
}
/* a stdcall API function with n 32-bit arguments */
static void api(void (*fn)(void), int n, ...)
{
    va_list ap;
    int i;
    g_esp = STACK;
    MEM32(g_esp) = 0;
    va_start(ap, n);
    for (i = 0; i < n; i++) MEM32(g_esp + 4u + 4u * (uint32_t)i) = va_arg(ap, uint32_t);
    va_end(ap);
    fn();
}

/* ---- the scene ---- */
#define CARS 10
#define PER_CAR 4
#define LOOSE 12
#define QUIET 30
#define MAX_OBJ 128
static uint32_t g_obj[MAX_OBJ];
static int g_nobj, g_car[CARS][PER_CAR], g_loose[LOOSE], g_quiet[QUIET], g_mixin;
static int g_pcm_mono, g_pcm_shot, g_pcm_stereo, g_pcm8, g_pcm8_shot;
enum { S_MONO_A, S_MONO_B, S_STEREO_A, S_STEREO_B, S_STEREO_3D, S_PCM, STREAMS };
static int g_stream[STREAMS];
static uint32_t g_stream_data[STREAMS], g_stream_pkt[STREAMS], g_stream_next[STREAMS];
#define STREAM_PACKETS 24
static uint32_t g_data = 0x00800000u; /* the next sound's guest address */

static uint32_t sound_bytes(uint32_t bytes)
{
    const uint32_t at = g_data;
    g_data += (bytes + 0xFFFu) & ~0xFFFu;
    return at;
}
static void fill_adpcm(uint32_t at, uint32_t blocks, int ch)
{
    uint32_t b, k;
    int c;
    for (k = 0; k < blocks * 36u * (uint32_t)ch; k++) MEM8(at + k) = (uint8_t)rnd();
    for (b = 0; b < blocks; b++)
        for (c = 0; c < ch; c++) {
            uint32_t h = at + b * 36u * (uint32_t)ch + 4u * (uint32_t)c;
            MEM16(h) = (uint16_t)(int16_t)((int)(rnd() % 16000) - 8000);
            MEM8(h + 2) = (uint8_t)(20 + rnd() % 30), MEM8(h + 3) = 0;
        }
}
static void fill_pcm(uint32_t at, uint32_t frames, int ch, int bits)
{
    const float w = 0.01f + 0.002f * (float)(rnd() % 40);
    uint32_t n;
    int c;
    for (n = 0; n < frames; n++)
        for (c = 0; c < ch; c++) {
            const float y = sinf(w * (float)n * (1 + 0.5f * (float)c)) * 0.6f + ((float)(rnd() % 2001) - 1000) * 1e-4f;
            if (bits == 8) MEM8(at + n * (uint32_t)ch + (uint32_t)c) = (uint8_t)(128 + (int)(y * 100));
            else MEM16(at + 2u * (n * (uint32_t)ch + (uint32_t)c)) = (uint16_t)(int16_t)(y * 20000);
        }
}
/* a voice made as CreateSoundBuffer/CreateSoundStream make one, without the
 * mixer's thread (new_object starts it) */
static int make_voice(int kind, uint16_t tag, int ch, uint32_t rate, int bits, uint32_t flags)
{
    const int at = g_nobj++;
    const uint32_t obj = OBJECTS + 0x40u * (uint32_t)at;
    Voice *v = &g_voices[at];
    voice_init(v, obj, kind);
    MEM32(obj + O_MAGIC) = MAGIC, MEM32(obj + O_KIND) = (uint32_t)kind, MEM32(obj + O_REFS) = 1;
    MEM32(obj + O_VOICE) = (uint32_t)at + 1;
    v->tag = tag, v->channels = (uint16_t)ch, v->rate = rate, v->bits = (uint16_t)bits;
    v->align = (uint16_t)(tag == WAVE_FORMAT_XBOX_ADPCM ? 36 * ch : ch * bits / 8);
    default_headroom(obj, flags);
    g_obj[at] = obj;
    return at;
}
static int make_buffer(uint16_t tag, int ch, uint32_t rate, int bits, uint32_t frames, uint32_t flags)
{
    const int at = make_voice(K_BUFFER, tag, ch, rate, bits, flags);
    const uint32_t blocks = frames / ADPCM_FRAMES, bytes = tag == WAVE_FORMAT_XBOX_ADPCM ? blocks * 36u * (uint32_t)ch
                                                                                        : frames * (uint32_t)(ch * bits / 8);
    const uint32_t data = sound_bytes(bytes);
    if (tag == WAVE_FORMAT_XBOX_ADPCM) fill_adpcm(data, blocks, ch);
    else fill_pcm(data, frames, ch, bits);
    MEM32(g_obj[at] + O_DATA) = data, MEM32(g_obj[at] + O_SIZE) = bytes;
    return at;
}
static void filter(int at, uint32_t mode, uint32_t qc, uint32_t fca, uint32_t fcb)
{
    const uint32_t d = SCRATCH;
    MEM32(d) = mode, MEM32(d + 4) = qc;
    MEM32(d + 8) = fca & 0xFFFF, MEM32(d + 12) = fca >> 16, MEM32(d + 16) = fcb & 0xFFFF, MEM32(d + 20) = fcb >> 16;
    api(g_voices[at].kind == K_STREAM ? dsh_IDirectSoundStream_SetFilter : dsh_IDirectSoundBuffer_SetFilter, 2, g_obj[at], d);
}
static void voice_data(int at, float az, float el, int32_t dist, int32_t pitch)
{
    const uint32_t p = SCRATCH + 0x100;
    int k;
    for (k = 0; k < 14; k++) MEM32(p + 4u * (uint32_t)k) = 0;
    MEM32(p) = 0x7F, MEM32(p + 4) = (uint32_t)dist, MEM32(p + 0x10) = (uint32_t)-10000; /* rear */
    MEM32(p + 0x24) = (uint32_t)pitch, MEM32(p + 0x28) = fbits(az), MEM32(p + 0x2C) = fbits(el);
    api(g_voices[at].kind == K_STREAM ? dsh_IDirectSoundStream_Set3DVoiceData : dsh_IDirectSoundBuffer_Set3DVoiceData, 2,
        g_obj[at], p);
}
static void start(int at, int loop) { api(dsh_IDirectSoundBuffer_Play, 4, g_obj[at], 0u, 0u, loop ? DSBPLAY_LOOPING : 0u); }
static void volume(int at, int32_t mb)
{
    api(g_voices[at].kind == K_STREAM ? dsh_IDirectSoundStream_SetVolume : dsh_IDirectSoundBuffer_SetVolume, 2, g_obj[at],
        (uint32_t)mb);
}
/* keep four packets queued on each stream, from its ring of data */
static void feed(void)
{
    int s, queued;
    complete_stream(0, 0, 1);
    for (s = 0; s < STREAMS; s++) {
        int i;
        for (queued = 0, i = 0; i < g_npending; i++) queued += g_pending[i].stream == g_obj[g_stream[s]];
        for (; queued < 4; queued++) {
            const uint32_t pkt = SCRATCH + 0x200;
            MEM32(pkt) = g_stream_data[s] + g_stream_pkt[s] * (g_stream_next[s]++ % STREAM_PACKETS);
            MEM32(pkt + 4) = g_stream_pkt[s];
            for (i = 2; i < 7; i++) MEM32(pkt + 4u * (uint32_t)i) = 0;
            api(xmo_Process, 3, g_obj[g_stream[s]], pkt, 0u);
        }
    }
}
static int make_stream(int s, uint16_t tag, int ch, uint32_t rate, uint32_t flags)
{
    const int at = make_voice(K_STREAM, tag, ch, rate, 16, flags);
    const uint32_t pkt = tag == WAVE_FORMAT_XBOX_ADPCM ? 10u * 36u * (uint32_t)ch : 2048u;
    g_stream[s] = at, g_stream_pkt[s] = pkt, g_stream_next[s] = 0;
    g_stream_data[s] = sound_bytes(pkt * STREAM_PACKETS);
    if (tag == WAVE_FORMAT_XBOX_ADPCM) fill_adpcm(g_stream_data[s], 10u * STREAM_PACKETS, ch);
    else fill_pcm(g_stream_data[s], pkt * STREAM_PACKETS / (2u * (uint32_t)ch), ch, 16);
    MEM32(g_obj[at] + O_MAXPKT) = 8;
    g_hot[at] = 1;
    return at;
}

/* everything the mixer keeps between periods, as at its start */
static void mixer_reset(void)
{
    int i;
    memset(g_voices, 0, sizeof g_voices), memset(g_hot, 0, sizeof g_hot);
    g_stamp = g_set_gen = 1;
    memset(g_dir, 0, sizeof g_dir), memset(g_dry, 0, sizeof g_dry), g_dry_fed = 0, g_dirs_run = 0;
    memset(g_job, 0, sizeof g_job), memset(g_njob, 0, sizeof g_njob), memset(g_job_x, 0, sizeof g_job_x);
    memset(g_pending, 0, sizeof g_pending), g_npending = 0;
    memset(g_tail, 0, sizeof g_tail), memset(g_tail_sends, 0, sizeof g_tail_sends), g_tail_at = g_tail_left = 0;
    g_mixed = g_mixed_silent = 0;
    for (i = 0; i < 32; i++) g_bin_headroom[i] = 0.5f;
    memset(g_st_cycles, 0, sizeof g_st_cycles), g_tail_calls = g_tail_frames = 0, g_tail_cycles = 0;
}

static void scene(void)
{
    int c, k, i;
    g_rnd = 12345, g_nobj = 0, g_data = 0x00800000u;
    memset(HOSTP(0), 0, GUEST_BYTES);
    /* the direction table and its index, as the title's data lays them out */
    for (i = 0; i < 0x2000; i++) MEM16(DIR_INDEX + 2u * (uint32_t)i) = (uint16_t)(2 * (rnd() % 40));
    for (i = 0; i < 100; i++) {
        uint32_t t = DIR_TABLE + 32u * (uint32_t)i;
        for (k = 0; k < 31; k++) MEM8(t + (uint32_t)k) = (uint8_t)((rnd() % (60 - k)) | (rnd() & 0x80));
        MEM8(t + 31) = (uint8_t)(rnd() % 40);
    }
    /* a mixin buffer some cars feed: its volume reaches them through the chain */
    g_mixin = make_voice(K_BUFFER, 1, 1, AUDIO_RATE, 16, 0x2000u /* DSBCAPS_MIXIN */);
    for (c = 0; c < CARS; c++)
        for (k = 0; k < PER_CAR; k++) { /* engine, exhaust, tyres, wind */
            const int at = g_car[c][k] = make_buffer(WAVE_FORMAT_XBOX_ADPCM, 1, 11025 + rnd() % 11025, 4, 64 * (150 + rnd() % 150), 0x10u);
            volume(at, -2600 - (int32_t)(rnd() % 800));
            if (k == 1) filter(at, 1, 0, 0x6000u << 16 | (uint16_t)(int16_t)-6000, 0);
            if (k == 2) {
                const uint32_t p = SCRATCH + 0x300;
                for (i = 0; i < 9; i++) MEM32(p + 4u * (uint32_t)i) = 0;
                MEM32(p + 4) = (uint32_t)-1500; /* lDirectHF: the high shelf */
                api(dsh_IDirectSoundBuffer_SetI3DL2Source, 3, g_obj[at], p, 0u);
            }
            if (c < 3) api(dsh_IDirectSoundBuffer_SetOutputBuffer, 2, g_obj[at], g_obj[g_mixin]);
            start(at, 1);
        }
    for (i = 0; i < LOOSE; i++) { /* 2D: crowd, ambience, one-shots */
        const int at = g_loose[i] = make_buffer(WAVE_FORMAT_XBOX_ADPCM, 1, 8000 + rnd() % 14050, 4, 64 * (40 + rnd() % 200), 0);
        volume(at, -2200 - (int32_t)(rnd() % 1000));
        if (i % 4 == 1) filter(at, 2, 2, 0, 0x1000u << 16 | (uint16_t)(int16_t)-12288);
        if (i % 4 == 2) filter(at, 1, 0, 0x5000u << 16 | (uint16_t)(int16_t)-4096, 0);
        start(at, i % 3 != 0);
    }
    for (i = 0; i < QUIET; i++) { /* far away: silent */
        const int at = g_quiet[i] = make_buffer(WAVE_FORMAT_XBOX_ADPCM, 1, 22050, 4, 64 * 100, 0x10u);
        volume(at, -9600);
        voice_data(at, (float)(rnd() % 360) - 180, 0, -2000, 0);
        start(at, 1);
    }
    g_pcm_mono = make_buffer(1, 1, 22050, 16, 30011, 0);
    g_pcm_shot = make_buffer(1, 1, 44100, 16, 9001, 0);
    g_pcm_stereo = make_buffer(1, 2, 32000, 16, 40009, 0);
    g_pcm8 = make_buffer(1, 1, 11025, 8, 20011, 0x10u);
    g_pcm8_shot = make_buffer(1, 2, 22050, 8, 7001, 0);
    volume(g_pcm_mono, -2400), volume(g_pcm_shot, -2000), volume(g_pcm_stereo, -2600), volume(g_pcm8, -2200);
    volume(g_pcm8_shot, -2400);
    filter(g_pcm_stereo, 1, 0, 0x4000u << 16 | (uint16_t)(int16_t)-3000, 0x4000u << 16 | (uint16_t)(int16_t)-5000);
    voice_data(g_pcm8, 40, 10, -300, 0);
    start(g_pcm_mono, 1), start(g_pcm_shot, 0), start(g_pcm_stereo, 1), start(g_pcm8, 1), start(g_pcm8_shot, 0);
    make_stream(S_MONO_A, WAVE_FORMAT_XBOX_ADPCM, 1, 22050, 0x10u);
    make_stream(S_MONO_B, WAVE_FORMAT_XBOX_ADPCM, 1, 16000, 0);
    make_stream(S_STEREO_A, WAVE_FORMAT_XBOX_ADPCM, 2, 16000, 0);
    make_stream(S_STEREO_B, WAVE_FORMAT_XBOX_ADPCM, 2, 16000, 0);
    make_stream(S_STEREO_3D, WAVE_FORMAT_XBOX_ADPCM, 2, 22050, 0x10u);
    make_stream(S_PCM, 1, 1, 24000, 0);
    for (i = 0; i < STREAMS; i++) volume(g_stream[i], -2300 - 150 * i);
    filter(g_stream[S_STEREO_B], 1, 0, 0x7000u << 16 | (uint16_t)(int16_t)-2000, 0x7000u << 16 | (uint16_t)(int16_t)-2500);
    voice_data(g_stream[S_MONO_A], -60, 0, -200, 0);
    voice_data(g_stream[S_STEREO_3D], 100, -5, -400, 0);
    feed();
}

/* the title's frame: cars move, levels and pitches change, it asks for
 * status and positions, streams complete, sounds stop and start */
static void frame(int f)
{
    int c, k, i;
    for (c = 0; c < CARS; c++) {
        float az = fmodf((float)c * 36 + (float)f * 0.7f * (float)(c + 1), 360) - 180;
        for (k = 0; k < PER_CAR; k++) voice_data(g_car[c][k], az, (float)(c % 3) * 6 - 6, -(int32_t)(c * 120 + f % 20 * 10),
                                                 (int32_t)((f * 13 + c * 400) % 2000) - 1000);
        api(dsh_IDirectSoundBuffer_SetFrequency, 2, g_obj[g_car[c][0]], (uint32_t)(11025 + (f * 97 + c * 1500) % 11000));
    }
    volume(g_mixin, -300 - (f % 10) * 50);
    for (i = 0; i < 8; i++) {
        const uint32_t out = SCRATCH + 0x400;
        api(dsh_IDirectSoundBuffer_GetStatus, 2, g_obj[g_loose[i]], out);
        api(dsh_IDirectSoundBuffer_GetCurrentPosition, 3, g_obj[g_car[i][0]], out, out + 4);
    }
    feed();
    if (f % 7 == 3) { /* a tail: the stopped voice rings out from the title's thread */
        const int was = t_prof;
        t_prof = 0;
        api(dsh_IDirectSoundBuffer_Stop, 1, g_obj[g_car[f % CARS][2]]);
        api(dsh_IDirectSoundBuffer_Stop, 1, g_obj[g_pcm_stereo]);
        t_prof = was;
        start(g_car[f % CARS][2], 1), start(g_pcm_stereo, 1);
    }
    if (f % 11 == 5) {
        for (i = 0; i < LOOSE; i += 3) start(g_loose[i], 0);
        start(g_pcm_shot, 0), start(g_pcm8_shot, 0);
        api(dsh_IDirectSoundBuffer_SetCurrentPosition, 2, g_obj[g_loose[4]], (uint32_t)(36 * (f % 30)));
    }
    if (f == 30) api(dsh_IDirectSound_SetMixBinHeadroom, 3, 0u, 6u, 2u);
    if (f % 40 == 20) api(dsh_IDirectSoundStream_Pause, 2, g_obj[g_stream[S_STEREO_B]], 1u);
    if (f % 40 == 24) api(dsh_IDirectSoundStream_Pause, 2, g_obj[g_stream[S_STEREO_B]], 0u);
}

/* ---- runs ---- */
typedef struct {
    const char *name;
    int cvt, fir, setgen, blocks;
} Config;
static const Config g_cfg[] = {
    {"base (all off)", 0, 0, 0, 0}, {"FZ_DSOUND_CVT", 1, 0, 0, 0},    {"FZ_DSOUND_FIR=1", 0, 1, 0, 0},
    {"FZ_DSOUND_FIR=2", 0, 2, 0, 0}, {"FZ_DSOUND_SETGEN", 0, 0, 1, 0}, {"FZ_DSOUND_BLOCKS", 0, 0, 0, 1},
    {"all on (FIR=2)", 1, 2, 1, 1},
};
#define CONFIGS ((int)(sizeof g_cfg / sizeof g_cfg[0]))
#define BLOCKS_ALONE (CONFIGS - 2)
#define PERIODS_PER_FRAME 19 /* a frame at 10 fps */

typedef struct {
    double ms, stage_ms[ST_COUNT], tail_ms;
    float peak;
} Result;

static void run(const Config *c, float *out, int periods, int prof, int cold_kb, Result *r)
{
    static volatile uint8_t *trash;
    LARGE_INTEGER q, a, b;
    uint64_t total = 0;
    int p, s;
    double ms = 0;
    if (cold_kb && !trash) trash = (volatile uint8_t *)VirtualAlloc(NULL, (size_t)cold_kb << 10, MEM_COMMIT, PAGE_READWRITE);
    g_sw_cvt = c->cvt, g_sw_fir = c->fir, g_sw_setgen = c->setgen, g_sw_blocks = c->blocks;
    g_prof = t_prof = prof;
    mixer_reset();
    scene();
    QueryPerformanceFrequency(&q);
    for (p = 0; p < periods; p++) {
        if (p % PERIODS_PER_FRAME == 0) frame(p / PERIODS_PER_FRAME);
        if (cold_kb && p % 4 == 0) {
            int k;
            for (k = 0; k < cold_kb * 1024; k += 64) trash[k]++;
        }
        QueryPerformanceCounter(&a);
        mix_part(out + (size_t)p * 2 * PERIOD, PERIOD);
        QueryPerformanceCounter(&b);
        ms += (double)(b.QuadPart - a.QuadPart) * 1e3 / (double)q.QuadPart;
    }
    r->ms = ms, r->peak = 0;
    for (s = 0; s < ST_COUNT; s++) total += g_st_cycles[s];
    for (s = 0; s < ST_COUNT; s++) r->stage_ms[s] = total ? ms * (double)g_st_cycles[s] / (double)total : 0;
    r->tail_ms = total ? ms * (double)g_tail_cycles / (double)total : 0;
    for (p = 0; p < periods * 2 * PERIOD; p++) r->peak = fmaxf(r->peak, fabsf(out[p]));
    g_prof = t_prof = 0;
}

/* how far b is from a: the largest difference and the 16-bit samples that differ */
static void compare(const float *a, const float *b, size_t n, double *max_db, size_t *pcm_diff, int *identical)
{
    float most = 0;
    size_t i;
    *pcm_diff = 0;
    *identical = !memcmp(a, b, n * sizeof *a);
    for (i = 0; i < n; i++) {
        const float d = fabsf(a[i] - b[i]), x = a[i] * 32767.0f, y = b[i] * 32767.0f;
        if (d > most) most = d;
        *pcm_diff += (int16_t)(x > 32767.0f ? 32767 : x < -32768.0f ? -32768 : x) !=
                     (int16_t)(y > 32767.0f ? 32767 : y < -32768.0f ? -32768 : y);
    }
    *max_db = most > 0 ? 20 * log10(most) : -INFINITY;
}

/* ---- the effects switched while the title runs ---- */
#define PART 560 /* periods, 3 s */
static void effects(int on)
{
    _putenv_s("FZ_DSOUND_FX", on ? "1" : "0");
    fz_dsound_fx_again();
}
/* three parts of the scene, each with the effects on or off */
static float *three_parts(const int *on)
{
    float *out = (float *)calloc((size_t)3 * PART * 2 * PERIOD, sizeof(float));
    int p;
    if (!out) exit(2);
    mixer_reset();
    for (p = 0; p < 2; p++) {
        memset(g_rv[p].comb_buf, 0, sizeof g_rv[p].comb_buf), memset(g_rv[p].comb_store, 0, sizeof g_rv[p].comb_store);
        memset(g_rv[p].ap_buf, 0, sizeof g_rv[p].ap_buf);
    }
    g_fx_on = on[0], g_fx_want = -1;
    scene();
    for (p = 0; p < 3 * PART; p++) {
        if (p % PART == 0 && p) {
            int i;
            if (on[p / PART] && !on[p / PART - 1]) /* the light way may leave any voice muted */
                for (i = 0; i < MAX_VOICES; i++) g_voices[i].masked = 1;
            effects(on[p / PART]);
        }
        if (p % PERIODS_PER_FRAME == 0) frame(p / PERIODS_PER_FRAME);
        mix_part(out + (size_t)p * 2 * PERIOD, PERIOD);
    }
    g_fx_on = 0, g_fx_want = -1;
    return out;
}
static double loud(const float *x, int part) /* dBFS, the last two seconds of a part */
{
    const size_t a = (size_t)(part * PART + PART / 3) * 2 * PERIOD, b = (size_t)(part + 1) * PART * 2 * PERIOD;
    double s = 0;
    size_t i;
    for (i = a; i < b; i++) s += (double)x[i] * x[i];
    return 10 * log10(s / (double)(b - a) + 1e-20);
}
static int switching(void)
{
    static const int light[3] = {0, 0, 0}, full[3] = {1, 1, 1}, there[3] = {0, 1, 0}, back[3] = {1, 0, 1};
    float *l = three_parts(light), *f = three_parts(full), *t = three_parts(there), *b = three_parts(back);
    int part, failed = 0;
    for (part = 0; part < 3; part++) {
        const double L = loud(l, part), D = loud(f, part), T = loud(t, part), B = loud(b, part);
        const int ok = fabs(T - (part == 1 ? D : L)) < 0.1 && fabs(B - (part == 1 ? L : D)) < 0.1;
        printf("effects switched, part %d: always light %.2f dBFS, always full %.2f; light-full-light %.2f, full-light-full %.2f%s\n",
               part + 1, L, D, T, B, ok ? "" : " FAIL");
        if (!ok) failed = 1;
    }
    free(l), free(f), free(t), free(b);
    return failed;
}

/* ---- the output changed while the title runs ---- */
static int output_changes(void)
{
    int k, failed = 0;
    HANDLE h;
    mixer_reset();
    _putenv_s("FZ_DSOUND_BURST", "4");
    h = CreateThread(NULL, 0, out_thread, NULL, 0, NULL);
    if (!h || WaitForSingleObject(h, 60000) != WAIT_OBJECT_0) {
        printf("FAIL the mixer's thread does not come to its end\n");
        return 1;
    }
    CloseHandle(h);
    for (k = 0; k < OUTS; k++) {
        int low, high, ok;
        if (k == OUT_NONE) { /* real time, whatever was mixed before */
            const double real = g_none_ms * (double)AUDIO_RATE / 1000 / PERIOD;
            ok = !g_strays && fabs(g_periods[k] - real) < 0.15 * real;
            printf("no output: %d periods in %u ms, real time %.0f%s\n", g_periods[k], (unsigned)g_none_ms, real, ok ? "" : " FAIL");
        } else {
            xa2_pacing_marks(g_outs[k].size, g_outs[k].count, PERIOD, &low, &high);
            ok = g_periods[k] > 20 && g_most[k] <= high && g_most[k] > high - 4 * PERIOD;
            printf("output of %d x %d frames: %d periods, %d frames queued at most, the mark %d%s\n", g_outs[k].count,
                   g_outs[k].size, g_periods[k], g_most[k], high, ok ? "" : " FAIL");
        }
        if (!ok) failed = 1;
    }
    return failed;
}

int main(int argc, char **argv)
{
    int periods = 3750, repeat = 3, cold_kb = 0, i, k, s, failed = 0;
    const char *dir = NULL;
    float *out[CONFIGS];
    Result best[CONFIGS], prof[CONFIGS];
    size_t n;
    for (i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--periods") && i + 1 < argc) periods = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--repeat") && i + 1 < argc) repeat = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--cold") && i + 1 < argc) cold_kb = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--out") && i + 1 < argc) dir = argv[++i];
        else {
            fprintf(stderr, "usage: dsound_mix [--periods N] [--repeat N] [--cold KB] [--out DIR]\n");
            return 2;
        }
    }
    if (periods < PERIODS_PER_FRAME || repeat < 1) return 2;
    n = (size_t)periods * 2 * PERIOD;
    g_xbox_mem_offset = (ptrdiff_t)VirtualAlloc(NULL, GUEST_BYTES, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!g_xbox_mem_offset) return 2;
    InitializeCriticalSection(&g_lock);
    g_fx_on = 0;
    _MM_SET_FLUSH_ZERO_MODE(_MM_FLUSH_ZERO_ON); /* as the mixer's thread */
    for (i = 0; i < CONFIGS; i++) {
        float *scratch = (float *)malloc(n * sizeof(float));
        out[i] = (float *)malloc(n * sizeof(float));
        if (!out[i] || !scratch) return 2;
        for (k = 0; k < repeat; k++) {
            Result r;
            run(&g_cfg[i], out[i], periods, 0, cold_kb, &r);
            if (!k || r.ms < best[i].ms) best[i] = r;
        }
        run(&g_cfg[i], scratch, periods, 1, cold_kb, &prof[i]); /* the split by stage; the same sound */
        if (memcmp(scratch, out[i], n * sizeof(float))) {
            printf("FAIL %s: the profiled run's output differs\n", g_cfg[i].name);
            failed = 1;
        }
        free(scratch);
        if (dir) {
            char path[512];
            FILE *f;
            snprintf(path, sizeof path, "%s/mix_%d.f32", dir, i);
            if ((f = fopen(path, "wb")) != NULL) fwrite(out[i], sizeof(float), n, f), fclose(f);
        }
    }
    printf("%d periods (%.1f s of sound)%s, best of %d; ms per 10 s of sound\n", periods, periods * (double)PERIOD / AUDIO_RATE,
           cold_kb ? " with cold caches" : "", repeat);
    printf("%-18s %8s %7s", "run", "total", "vs base");
    for (s = 0; s < ST_COUNT; s++) printf(" %10.10s", g_st_name[s]);
    printf(" %8s  output against the base\n", "tails");
    for (i = 0; i < CONFIGS; i++) {
        const double per10 = 10.0 * AUDIO_RATE / PERIOD / periods;
        double db;
        size_t diff;
        int same, ok;
        compare(out[0], out[i], n, &db, &diff, &same);
        printf("%-18s %8.1f %+6.1f%%", g_cfg[i].name, best[i].ms * per10, 100 * (best[i].ms / best[0].ms - 1));
        for (s = 0; s < ST_COUNT; s++) printf(" %10.1f", prof[i].stage_ms[s] * per10);
        printf(" %8.1f  ", prof[i].tail_ms * per10);
        if (g_cfg[i].blocks) {
            ok = db <= -90 && diff * 1000 < n;
            printf("max difference %.1f dBFS, %zu of %zu 16-bit samples differ%s\n", db, diff, n, ok ? "" : " FAIL");
        } else {
            ok = same;
            printf("%s\n", same ? "bit-identical" : "DIFFERS: FAIL");
        }
        if (!ok) failed = 1;
        if (best[i].peak > 0.85f) {
            printf("FAIL %s: peak %.3f, the limiter would act and the runs would not compare\n", g_cfg[i].name, best[i].peak);
            failed = 1;
        }
    }
    { /* the switches that keep the sound must keep it with BLOCKS on too */
        int same;
        size_t diff;
        double db;
        compare(out[BLOCKS_ALONE], out[CONFIGS - 1], n, &db, &diff, &same);
        printf("all on against FZ_DSOUND_BLOCKS alone: %s\n", same ? "bit-identical" : "DIFFERS: FAIL");
        if (!same) failed = 1;
    }
    fx_init();
    mix_switches();
    failed |= switching();
    failed |= output_changes();
    printf("a voice is %u bytes, the fields read every period %u; peak level %.3f; %s\n", (unsigned)sizeof(Voice),
           (unsigned)offsetof(Voice, dir_tar), best[0].peak, failed ? "FAILED" : "passed");
    return failed;
}
