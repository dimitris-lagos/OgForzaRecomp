/**
 * Manual function overrides and ICALL diagnostics
 *
 * This file provides:
 *   - recomp_lookup_manual()  : intercept specific Xbox VAs with hand-written code
 *   - recomp_icall_fail_log() : log when an indirect call target can't be resolved
 *   - ICALL trace ring buffer  : globals used by the RECOMP_ICALL macro
 *
 * The recomp pipeline generates an auto-dispatch table (recomp_lookup) that
 * resolves most function addresses. recomp_lookup_manual() is called FIRST,
 * giving you a chance to override any function with a custom implementation.
 *
 * Common reasons to add manual overrides:
 *   - Trace a function to understand call flow (wrap the generated version)
 *   - Fix a function the lifter translated incorrectly
 *   - Stub out a function that crashes (return early, set eax to a safe value)
 *   - Redirect a function to a native implementation (e.g., skip CRT init)
 *   - Intercept D3D/audio calls for custom rendering or sound
 */

#include <intrin.h>
#include <xmmintrin.h>
#include <stdio.h>
#include <stdint.h>
#include <stddef.h>   /* ptrdiff_t */
#include <string.h>
#include <math.h>   /* log10: FZ_AUDIO_DISTANCE */
#include <time.h>

/* ── ICALL trace ring buffer ───────────────────────────────── */

/*
 * These globals are written by the RECOMP_ICALL macro (defined in
 * recomp_types.h) every time an indirect call is dispatched. When a
 * crash occurs, the VEH handler or recomp_icall_fail_log() can dump
 * the last 16 call targets to help you trace what happened.
 *
 * The runtime owns them: xbox_kernel defines all three in
 * src/kernel/xbox_memory_layout.c, and recomp_types.h declares them extern.
 * Declare, do not define -- a definition here as well is a duplicate symbol,
 * and a project copied from this template failed to link on all three:
 *
 *   xbox_memory_layout.obj : error LNK2005: g_icall_count already defined
 *                            in recomp_manual.obj
 */
extern volatile uint32_t g_icall_trace[16];
extern volatile uint32_t g_icall_trace_idx;
extern volatile uint64_t g_icall_count;

/* ── Register state, guest memory, dispatch (recomp_types.h) ──
 *
 * The registers are RECOMP_TLS there, as the runtime defines them; the plain
 * "extern uint32_t g_eax" this file had declared a different variable kind
 * and is gone. */
#include "recomp_types.h"
#include "recomp_manual_memory.h"
#include "guest_range.h"
#include "dsound_hle.h"   /* FZ_DSOUND: DirectSound in software */
#include "car_list.h"
#include "course_tyres.h"
#include "best_laps.h"
#include "gt4_cars.h"
#include "track_cull.h"
#include "title_value.h"
#include "recomp_settings.h"
#include "quit_menu.h"
#include "pc_settings_menu.h"
#include "replay_capture.h"   /* FZ_REPLAY_CAPTURE */
#include "nv2a_index_lists.h"

extern void xbox_async_io_dump_recent(const char *why);   /* kernel.h */

/* Same hash as the runtime's dump of recent reads (FNV-1a over 32-bit
 * little-endian words, then the bytes left over), so the two compare. */
static uint32_t fz_guest_hash(uint32_t va, uint32_t n)
{
    uint32_t h = 2166136261u, i = 0;
    for (; i + 4 <= n; i += 4)
        h = (h ^ MEM32(va + i)) * 16777619u;
    for (; i < n; i++)
        h = (h ^ MEM8(va + i)) * 16777619u;
    return h;
}

/* CompressedFileInput, the reader the cache installer inflates DVD files
 * through: +0x00 file handle, +0x04 start of the stream in the file, +0x08
 * its length, +0x0C position of the next read, +0x14 read size, +0x18 the
 * buffer being inflated, +0x1C the buffer being read into, +0x20 bytes valid
 * in the first (the length the read asked for: the count it returned is
 * never looked at), +0x24 length of the read in flight, +0x28 a read is in
 * flight, +0x29 compressed, +0x2C z_stream (next_in, avail_in, total_in,
 * next_out, avail_out, total_out, msg, state), +0x64 OVERLAPPED. Printed with
 * a hash of each 0x800 bytes of the buffer being inflated, to compare with
 * the file on the disc. */
static void fz_dump_compressed_input(uint32_t self)
{
    uint32_t i, cur, valid, msg, state;
    char text[96];

    if (!fz_guest_range_ok(self, 0x78)) {
        fprintf(stderr, "[FORZA]   CompressedFileInput this=0x%08X: not in guest memory\n", self);
        return;
    }
    fprintf(stderr, "[FORZA]   CompressedFileInput this=0x%08X:", self);
    for (i = 0; i < 0x78; i += 4)
        fprintf(stderr, "%s%08X", (i % 0x20) ? " " : "\n[FORZA]     ", MEM32(self + i));
    fputc('\n', stderr);

    msg = MEM32(self + 0x2C + 0x18);
    text[0] = '\0';
    if (fz_guest_range_ok(msg, sizeof(text))) {
        for (i = 0; i < sizeof(text) - 1 && (text[i] = (char)MEM8(msg + i)) != 0; i++)
            ;
        text[i] = '\0';
    }
    fprintf(stderr, "[FORZA]   z_stream: avail_in=%u total_in=%u avail_out=%u total_out=%u msg=\"%s\"\n",
            MEM32(self + 0x30), MEM32(self + 0x34), MEM32(self + 0x3C), MEM32(self + 0x40), text);
    state = MEM32(self + 0x2C + 0x1C);
    if (fz_guest_range_ok(state, 0x40)) {
        fprintf(stderr, "[FORZA]   inflate state 0x%08X:", state);
        for (i = 0; i < 0x40; i += 4)
            fprintf(stderr, " %08X", MEM32(state + i));
        fputc('\n', stderr);
    }

    cur = MEM32(self + 0x18);
    valid = MEM32(self + 0x20);
    if (valid > 0x100000u || !fz_guest_range_ok(cur, valid))
        return;
    fprintf(stderr, "[FORZA]   buffer 0x%08X: %u bytes valid, next_in at +0x%X, hash=%08X; per 0x800:",
            cur, valid, MEM32(self + 0x2C) - cur, fz_guest_hash(cur, valid));
    for (i = 0; i < valid; i += 0x800)
        fprintf(stderr, "%s%08X", (i % 0x8000) ? " " : "\n[FORZA]     ",
                fz_guest_hash(cur + i, valid - i < 0x800 ? valid - i : 0x800));
    fputc('\n', stderr);
}

/* DirtyDisc_Fatal copies this name into g_DirtyDiscFile before displaying
 * the error screen. Record the original guest caller and asset immediately,
 * including when the user closes the window from that screen. The calls come
 * through sub_0025DD40, which keeps the caller's ebp and esi. From
 * CompressedFileInput the object is in ebp after a failed inflate
 * (0x0028352C) and in esi after a failed read or wait (0x00283255,
 * 0x0028330C); the asynchronous reads before it come from the runtime. */
extern void xbox_cache_doubt(void);     /* src/kernel/cache_keep.c */
void sub_0025D620_enter(void)
{
    uint32_t path = MEM32(g_esp + 4);
    uint32_t caller = MEM32(g_esp);
    char name[261];
    unsigned i = 0;

    if (path) {
        for (; i < sizeof(name) - 1; i++) {
            name[i] = (char)MEM8(path + i);
            if (!name[i])
                break;
        }
    }
    name[i] = '\0';
    fprintf(stderr, "[FORZA] DirtyDisc_Fatal caller=0x%08X file=\"%s\"\n", caller, name);
    if (caller == 0x0028352Cu)
        fz_dump_compressed_input(g_seh_ebp);
    else if (caller == 0x00283255u || caller == 0x0028330Cu)
        fz_dump_compressed_input(g_esi);
    fflush(stderr);
    xbox_async_io_dump_recent("DirtyDisc_Fatal");
    xbox_cache_doubt();                 /* the bad data may be the cache drive's copy */
}

/* ── Manual function overrides ─────────────────────────────── */

/*
 * Return a function pointer to override the given Xbox VA, or NULL
 * to fall through to the auto-generated dispatch table.
 *
 * This is called on every indirect call (RECOMP_ICALL) and every
 * direct call through the dispatch table, so keep it fast. A chain
 * of if-statements on uint32_t compiles to a simple comparison
 * sequence; for large override tables, consider a sorted array
 * with binary search.
 *
 * Examples of common override patterns:
 *
 *   // Trace wrapper: log entry/exit around the generated function
 *   extern void sub_00012345(void);
 *   static void traced_sub_00012345(void) {
 *       fprintf(stderr, "[TRACE] sub_00012345 entered, eax=0x%08X\n", g_eax);
 *       sub_00012345();
 *       fprintf(stderr, "[TRACE] sub_00012345 returned, eax=0x%08X\n", g_eax);
 *   }
 *
 *   // Stub: skip a function entirely (return 0 in eax)
 *   static void stub_00067890(void) {
 *       g_eax = 0;
 *   }
 *
 *   // Fix: replace a broken lifted function with correct C
 *   static void fixed_sub_000ABCDE(void) {
 *       // Read arguments from stack/registers per calling convention
 *       uint32_t arg1 = g_ecx;
 *       uint32_t arg2 = MEM32(g_esp + 4);
 *       // ... correct implementation ...
 *       g_eax = result;
 *   }
 */
recomp_func_t recomp_lookup_manual(uint32_t xbox_va)
{
    /*
     * TODO: Add your overrides here. Examples:
     *
     * if (xbox_va == 0x00012345) return traced_sub_00012345;
     * if (xbox_va == 0x00067890) return stub_00067890;
     * if (xbox_va == 0x000ABCDE) return fixed_sub_000ABCDE;
     */
    if (xbox_va >= 0xFFFE0000u)   /* FZ_DSOUND: a stream's XMediaObject methods */
        return dsound_hle_lookup(xbox_va);
    FZ_REPLAY_CAPTURE_HOOK();

    (void)xbox_va;
    return (recomp_func_t)0;
}

/* ── ICALL failure logging ─────────────────────────────────── */

/*
 * Called when RECOMP_ICALL cannot resolve a target address.
 * This usually means one of:
 *   - A vtable dispatch to an address not in the dispatch table
 *   - A function pointer loaded from uninitialized or corrupt memory
 *   - A kernel thunk address that the bridge doesn't handle
 *
 * During early bring-up you will see many of these. Most are harmless
 * (the ICALL macro pops the dummy return address and continues).
 * Focus on the ones that cause crashes or incorrect behavior.
 */
void recomp_icall_fail_log(uint32_t va)
{
    /* Rate-limited per address, like recomp_icall_not_code_log below. A
     * target the lifter missed is usually hit from a loop or once per frame
     * (a math library dispatching on its operands reaches the same handler
     * thousands of times a second), and seventeen synchronous lines each
     * time turned one missing function into multi-frame hitches. The first
     * occurrence keeps the full dump; later ones report at 10, 100, 1000 ... */
    enum { SLOTS = 32 };
    static uint32_t seen[SLOTS];
    static uint64_t hits[SLOTS];
    static int count;
    int i;

    for (i = 0; i < count; i++)
        if (seen[i] == va)
            break;
    if (i == count) {
        if (count == SLOTS)
            return;
        seen[count] = va;
        hits[count] = 0;
        count++;
    }
    hits[i]++;
    if (hits[i] > 1) {
        uint64_t n = hits[i];
        while (n >= 10 && n % 10 == 0)
            n /= 10;
        if (n == 1)
            fprintf(stderr, "[ICALL] Failed to resolve VA 0x%08X: %llu times "
                            "(total calls: %llu)\n", va,
                    (unsigned long long)hits[i],
                    (unsigned long long)g_icall_count);
        return;
    }

    fprintf(stderr, "[ICALL] Failed to resolve VA 0x%08X (total calls: %llu)\n",
            va, (unsigned long long)g_icall_count);

    /* Dump last 16 call targets from the ring buffer */
    fprintf(stderr, "  Recent ICALL targets:\n");
    for (int k = 0; k < 16; k++) {
        int idx = (g_icall_trace_idx - 16 + k) & 15;
        if (g_icall_trace[idx])
            fprintf(stderr, "    [%2d] 0x%08X\n", k, g_icall_trace[idx]);
    }
    fflush(stderr);
}

/* An indirect call whose target is not code: a null or wild function pointer.
 *
 * Skipping these is right -- calling a data address is worse -- but skipping
 * them *silently* is not. They almost always arrive inside a loop, so the
 * symptom is a hang with no output rather than a diagnosable null vtable call.
 *
 * Rate-limited per address: a spin can produce millions of these, and the
 * useful information is which addresses occur, not how often.
 */
void recomp_icall_not_code_log(uint32_t va)
{
    enum { SLOTS = 16 };
    static uint32_t seen[SLOTS];
    static uint64_t hits[SLOTS];
    static int count;
    int i;

    for (i = 0; i < count; i++)
        if (seen[i] == va)
            break;
    if (i == count) {
        if (count == SLOTS)
            return;
        seen[count] = va;
        hits[count] = 0;
        count++;
    }
    hits[i]++;
    /* Report at 1, 10, 100, 1000 ... rather than once. A single line says a
     * wild pointer was skipped; the progression says it is being skipped in a
     * loop, which is the difference between a curiosity and the reason the
     * title is hung. */
    {
        uint64_t n = hits[i];
        while (n >= 10 && n % 10 == 0)
            n /= 10;
        if (n != 1)
            return;
    }
    fprintf(stderr, "[ICALL] target 0x%08X is not code -- skipped %llu time(s) "
                    "(null or wild function pointer, at call #%llu)\n",
            va, (unsigned long long)hits[i],
            (unsigned long long)g_icall_count);
    fflush(stderr);
}

/* ── Untranslated instructions ───────────────────────────────────────────
 *
 * The lifter emits RECOMP_UNIMPL(text, va) at every instruction it has no
 * translation for, in place of the bare comment it used to leave. The
 * instruction is still a no-op; this only stops the omission being silent.
 * RECOMP_UNIMPL_TRAP=1 aborts at the first hit, at the guest address of the
 * cause rather than wherever the damage surfaces. */
#include <stdlib.h>

void recomp_unimpl(const char *text, uint32_t va)
{
    enum { SLOTS = 64 };
    static uint32_t seen[SLOTS];
    static uint64_t hits[SLOTS];
    static int count;
    static int full_said;
    static int trap = -1;
    int i;

    if (trap < 0) {
        const char *v = getenv("RECOMP_UNIMPL_TRAP");
        trap = v && *v && *v != '0';
    }
    if (trap) {
        fprintf(stderr,
                "[UNIMPL] untranslated instruction REACHED: `%s` at 0x%08X"
                " (a no-op; set RECOMP_UNIMPL_TRAP=1 to stop here)\n",
                text, va);
        fflush(stderr);
        abort();
    }

    for (i = 0; i < count; i++)
        if (seen[i] == va)
            break;
    if (i == count) {
        if (count == SLOTS) {
            if (!full_said) {
                full_said = 1;
                fprintf(stderr, "[UNIMPL] more than %d distinct sites reached;"
                                " later ones are not listed\n", (int)SLOTS);
                fflush(stderr);
            }
            return;
        }
        seen[count] = va;
        hits[count] = 0;
        count++;
    }
    hits[i]++;
    /* Report at 1, 10, 100, 1000 ... as recomp_icall_not_code_log does. */
    {
        uint64_t n = hits[i];
        while (n >= 10 && n % 10 == 0)
            n /= 10;
        if (n != 1)
            return;
    }
    fprintf(stderr, "[UNIMPL] untranslated instruction REACHED: `%s` at 0x%08X",
            text, va);
    if (hits[i] > 1)
        fprintf(stderr, ", %llu times", (unsigned long long)hits[i]);
    fprintf(stderr, " (a no-op; set RECOMP_UNIMPL_TRAP=1 to stop here)\n");
    fflush(stderr);
}

/* ── XAPI fibers ───────────────────────────────────────────────────────────
 *
 * The front end runs its profile and save work on XAPI fibers, statically
 * linked: CreateFiber 0x268A91, SwitchToFiber 0x268B30, ConvertThreadToFiber
 * 0x268B6F, DeleteFiber 0x268B1D, the fiber startup routine 0x268A4C.
 *
 * SwitchToFiber pushes ebp, esi, edi, ebx and the SEH head (fs:[0]), stores
 * esp in the current fiber (+0xC), records the new one as current in XAPI's
 * per-thread data ([[fs:4] + _tls_index * 4] + 0xC), loads esp from the new
 * fiber, pops the same five and returns with ret 4. The esp load is a stack
 * switch the lifted code cannot follow (the runtime's recomp_fiber.c), so the
 * body below is the title's own with recomp_fiber_switch() in place of it.
 * CreateFiber lays out a new stack so that this pop-and-return enters the
 * startup routine, which calls start(GetFiberData()) and then ends the thread;
 * fz_fiber_first_run does that pop-and-return on a stack's first run.
 * CreateFiber and ConvertThreadToFiber stay generated: they only fill in
 * guest data. DeleteFiber wraps the generated body to drop the host fiber of
 * the stack it frees.
 */
#define FZ_TLS_INDEX_VA 0x005E4C28u     /* the image's _tls_index */

static void fz_fiber_first_run(void)
{
    uint32_t v, ret;
    recomp_func_t fn;

    POP32(g_esp, v);
    MEM32(XBOX_FS_BASE) = v;            /* SEH head: end of chain */
    POP32(g_esp, g_ebx);
    POP32(g_esp, g_edi);
    POP32(g_esp, g_esi);
    POP32(g_esp, v);                    /* ebp: zero in a new frame */
    g_ebp = v;
    g_seh_ebp = v;
    POP32(g_esp, ret);
    g_esp += 4;                         /* ret 4 */
    fn = recomp_lookup_manual(ret);
    if (!fn)
        fn = recomp_lookup(ret);
    if (!fn) {
        fprintf(stderr, "[FIBER] a new fiber's stack returns to 0x%08X, which is not code\n", ret);
        fflush(stderr);
        return;
    }
    fn();
}

/* FZ_FIBER_TRACE=1: one line per switch (the first 64, then every 1000th). */
static void fz_fiber_trace(const char *what, uint32_t cur, uint32_t to, uint32_t ret)
{
    static int on = -1;
    static volatile long n;
    long k;

    if (on < 0) {
        const char *e = getenv("FZ_FIBER_TRACE");
        on = e && *e && *e != '0';
    }
    if (!on)
        return;
    k = ++n;
    if (k <= 64 || k % 1000 == 0)
        fprintf(stderr, "[FZFIBER] #%ld %s %08X -> %08X esp=%08X resume=%08X ret=%08X fs=%08X\n",
                k, what, cur, to, g_esp, MEM32(to + 0xC), ret, XBOX_FS_BASE);
}

/* SwitchToFiber(lpFiber), stdcall. */
void sub_00268B30(void)
{
    uint32_t to = MEM32(g_esp + 4);
    uint32_t td = MEM32(MEM32(XBOX_FS_BASE + 4) + MEM32(FZ_TLS_INDEX_VA) * 4);
    uint32_t cur = MEM32(td + 0xC);
    uint32_t v;

    fz_fiber_trace("switch", cur, to, MEM32(g_esp));

    PUSH32(g_esp, g_seh_ebp);           /* ebp, as the lifted body pushes it */
    PUSH32(g_esp, g_esi);
    PUSH32(g_esp, g_edi);
    PUSH32(g_esp, g_ebx);
    PUSH32(g_esp, MEM32(XBOX_FS_BASE));
    MEM32(cur + 0xC) = g_esp;
    MEM32(td + 0xC) = to;
    if (!recomp_fiber_switch(MEM32(to + 0xC), fz_fiber_first_run))
        MEM32(td + 0xC) = cur;          /* not made: the caller stays current */
    fz_fiber_trace("back  ", to, cur, 0);
    POP32(g_esp, v);
    MEM32(XBOX_FS_BASE) = v;
    POP32(g_esp, g_ebx);
    POP32(g_esp, g_edi);
    POP32(g_esp, g_esi);
    g_esp += 4;                         /* ebp: a lifted caller keeps its own */
    g_esp += 8;                         /* ret 4 */
}

/* Race setup (0x0022BFC0) ends by forcing the title's frame step mode
 * g_TimeStepMode (0x51835C) to 1, a fixed 1/30 s step per frame, which is why
 * a race runs fast at more than 30 fps. The title has other modes
 * (knowledge/annotations/game.timing.json): 0 a step from vblanks elapsed,
 * 2 a fixed 1/60 s step, 3 the measured time since the last frame (the TSC at
 * the console's 733 MHz, which the runtime models). FZ_TIME_STEP picks one
 * after setup: measured (3), vblank (0), 60 (2). Unset, the frame rate setting
 * decides, also while the game runs (fz_settings_again): measured for an
 * unlocked one, the title's own 1 otherwise.
 * The startup settings (0x0030B7C0) set the mode too, from a frame-rate
 * setting (30 -> 1), so both are wrapped.
 * For a frame rate above 30 run with RECOMP_FLIP_PACING=0. */
#define FZ_TIME_STEP_MODE_VA 0x0051835Cu

#define FZ_AUDIO_SUBSTEPS_VA 0x005755F8u     /* sub_0001A9F0 */
extern int recomp_launcher_unlocked(void);   /* src/video/launcher.h */
static uint32_t fz_time_step_own;            /* the title's choice, once it made one */
static int fz_time_step_known;

static void fz_time_step_apply(const char *who)
{
    static int forced = -2;                  /* FZ_TIME_STEP; -1: not set */
    uint32_t now = MEM32(FZ_TIME_STEP_MODE_VA), want;

    if (forced == -2) {
        const char *e = getenv("FZ_TIME_STEP");
        forced = -1;
        if (e && !strcmp(e, "measured")) forced = 3;
        else if (e && !strcmp(e, "vblank")) forced = 0;
        else if (e && !strcmp(e, "60")) forced = 2;
        else if (e && *e) forced = -3;       /* any other: the title's */
    }
    want = forced >= 0 ? (uint32_t)forced
         : forced == -1 && recomp_launcher_unlocked() ? 3u : fz_time_step_own;
    if (want == now)
        return;
    fprintf(stderr, "[FZ] frame step mode %u -> %u after %s\n", now, want, who);
    MEM32(FZ_TIME_STEP_MODE_VA) = want;
    if (now == 3)
        MEM32(FZ_AUDIO_SUBSTEPS_VA) = 10;    /* the title's; sub_0001A9F0 changed it */
}

/* The title has just chosen a mode. */
static void fz_time_step_chosen(const char *who)
{
    fz_time_step_own = MEM32(FZ_TIME_STEP_MODE_VA);
    fz_time_step_known = 1;
    fz_time_step_apply(who);
}

extern void sub_0022BFC0_gen(void);
void sub_0022BFC0(void)
{
    sub_0022BFC0_gen();
    fz_time_step_chosen("race setup");
}

/* Track objects' draw distance. The visibility test of a track object
 * (sub_001D3AA0: frustum, pass mask, distance bands at 0x5545E4 that the
 * measured track's objects do not use) ends in its type's visibility method
 * ([0x5E0128 + type * 4] vtable +0x44, given the squared distance). One type
 * is always visible (sub_001E15E0); the other (sub_001E1F30, about a tenth of
 * the objects drawn) only within a far distance, and fades out from a near
 * one (sub_001E30F5). sub_001E16E0(near, far) sets both (0x5E01A8 near,
 * 0x5E01AC near squared, 0x5E01A4 far squared), from sub_001C4150 and
 * sub_001D81C0. FZ_WORLD_LOD=high (launcher "Track objects: High detail
 * only") passes distances no object reaches, so those objects neither fade
 * nor pop in, and puts every banded object in the nearest band (below). The
 * race_bench track's objects carry no bands; whether another track's do is
 * in every run log ("[FZ-LOD] track objects 10 s"). */
static int fz_lod_log;                 /* defined below (car level of detail) */
static int fz_world_high = -1;
/* The view the next track-object tests belong to: 0 the main view (draw
 * distance 500/600), 1 a short-range view (54/60). FZ_SHORT_VIEW_LIMIT=1
 * keeps the title's draw distance for the short view under "Track objects:
 * high" (default 0: no draw distance in any view, as before). */
static uint32_t fz_vis_view;
static int fz_short_view_limit;

/* What a race frame draws, for machines that cannot draw all of it: the
 * title's own render settings (it registers them with its debug menu under
 * GeneralRender, which the retail game does not show). Each FZ_ name is off
 * (the title's value) unless set:
 *   FZ_CUBE_FACES=1|2|3   faces of the reflection cube map drawn a frame, by
 *                         the title's CubemapUpdateMethod (3: Alternate, its
 *                         choice; 2: Every_Two; 1: each face in turn)
 *   FZ_CUBE_CULL=<f>      CubemapBias (0.03125): objects whose radius over
 *                         their distance is below it are not in reflections
 *   FZ_WORLD_CULL=<f>     the same test for the other views (the title: none)
 *   FZ_WORLD_NEAR=<m>     no FZ_WORLD_CULL up to this many metres, so that small
 *                         objects do not appear right in front of the car
 *   FZ_WORLD_SIZE=<f>     instead of FZ_WORLD_CULL for all but the ground, by
 *                         what a mesh shows and not by its sphere: drawn from
 *                         where its size (track_cull.h) is this part of the
 *                         distance to its nearest point, and always up to
 *                         FZ_WORLD_NEAR from that point; what is outside the
 *                         view by its box is left out, the ground too
 *   FZ_WORLD_SIZE_SIGN=<f> the same limit for the signs of the track
 *   FZ_PROJ_SHADOWS=0     no RenderProjectedShadows (the soft shadow under a
 *                         car stays)
 *   FZ_TRACK_LAYERS=0     track meshes the title draws in several passes take
 *                         the one-pass shader of their type instead (0x553855,
 *                         read by CMeshShader_*Lightmap_GetPassShaderId)
 * Measured with eight cars on track: all of them with FZ_LOD_SCALE=0.4, about
 * 40% fewer draws a frame. Not here: LightBuffer off (the road turns white)
 * and a nearer CubemapFarPlane (no gain); Enable_Drivers off (small gain, and
 * the first restart of a replay stayed black far longer).
 * Read again when the settings change; one that is no longer set puts back what
 * the title had. */
enum { FZ_D_FACES, FZ_D_CUBECULL, FZ_D_CULL, FZ_D_PROJ, FZ_D_LAYERS, FZ_D_NEAR,
       FZ_D_SIZE, FZ_D_SIZE_SIGN, FZ_D_COUNT };
static const struct { const char *name; uint32_t va; char kind; } fz_detail[FZ_D_COUNT] = {
    { "FZ_CUBE_FACES", 0, 'n' }, { "FZ_CUBE_CULL", 0x00554908u, 'f' }, { "FZ_WORLD_CULL", 0, 'f' },
    { "FZ_PROJ_SHADOWS", 0x00534C38u, 'b' }, { "FZ_TRACK_LAYERS", 0x00553855u, 'b' },
    { "FZ_WORLD_NEAR", 0, 'f' }, { "FZ_WORLD_SIZE", 0, 'f' }, { "FZ_WORLD_SIZE_SIGN", 0, 'f' } };
static float fz_detail_value[FZ_D_COUNT];          /* below 0: the title's own */
static float fz_world_near2;                       /* FZ_WORLD_NEAR squared, 0 without it */
static title_value fz_detail_own[FZ_D_COUNT];      /* the title's, while ours is there */
static title_value fz_band_own;                    /* the first distance band (0x5545E4) */
static int fz_detail_read;                         /* 0: at the next race frame */
static void fz_detail_set(int k, float v)
{
    uint32_t bits = v > 0;
    fz_detail_value[k] = v;
    if (!fz_detail[k].va)
        return;
    if (fz_detail[k].kind == 'f') {
        memcpy(&bits, &v, sizeof bits);
        MEM32(fz_detail[k].va) = title_value_over(&fz_detail_own[k], v >= 0, bits, MEM32(fz_detail[k].va));
    } else
        MEM8(fz_detail[k].va) = (uint8_t)title_value_over(&fz_detail_own[k], v >= 0, bits, MEM8(fz_detail[k].va));
}
static void fz_detail_config(void)
{
    static int before;
    int k;
    for (k = 0; k < FZ_D_COUNT; k++) {
        const char *e = getenv(fz_detail[k].name);
        const float v = e && *e ? (float)atof(e) : -1.0f, was = fz_detail_value[k];
        fz_detail_set(k, v);
        if (before ? v != was : v >= 0) {
            if (v >= 0)
                fprintf(stderr, "[FZ-DETAIL] %s=%g\n", fz_detail[k].name, (double)v);
            else
                fprintf(stderr, "[FZ-DETAIL] %s: the title's own\n", fz_detail[k].name);
        }
    }
    before = 1;
    fz_world_near2 = fz_detail_value[FZ_D_NEAR] > 0
                   ? fz_detail_value[FZ_D_NEAR] * fz_detail_value[FZ_D_NEAR] : 0.0f;
}

extern void sub_001E16E0_gen(void);
void sub_001E16E0(void)
{
    /* From CCubeMap's update (sub_001C4150, the map in esi), which chose this
     * frame's faces by the method at +4 before this call: the next frame's. */
    if (MEM32(g_esp) == 0x001C4232u) {
        static uint32_t map;           /* the one whose method is ours */
        static title_value own;
        int n = (int)fz_detail_value[FZ_D_FACES];
        if (map != g_esi) {
            map = g_esi;
            own.ours = 0;
        }
        MEM32(g_esi + 4) = title_value_over(&own, n >= 1, n == 1 ? 4u : n == 2 ? 3u : 1u, MEM32(g_esi + 4));
        if (n == 1) {
            /* Method 4 draws the face with the greatest age (+0x10), but no
             * code resets an age, so it would draw one face for ever. */
            static uint32_t next;
            uint32_t f;
            next = (next + 1) % 6;
            for (f = 0; f < 6; f++)
                MEMF(g_esi + 0x10 + 4 * f) = f == next ? 1000.0f : 0.0f;
        }
    }
    float near_f;
    uint32_t nb0 = MEM32(g_esp + 4);

    if (fz_world_high < 0) {
        const char *h = getenv("FZ_WORLD_LOD"), *s = getenv("FZ_SHORT_VIEW_LIMIT");
        fz_world_high = h && !_stricmp(h, "high");
        fz_short_view_limit = s && atoi(s) > 0;
        fprintf(stderr, "[FZ-LOD] track objects: %s%s\n",
                fz_world_high ? "no draw distance, nearest distance band everywhere"
                              : "the title's draw distance and bands",
                fz_world_high && fz_short_view_limit ? " (main view; the short view keeps its own)" : "");
        {
            /* The distance bands (limits 0x5545E4: 10, 20, 30, read only by
             * sub_001D3AA0): a first limit no distance reaches puts every
             * banded object in the nearest band, so an object with a detailed
             * near version and simpler far ones (mask bits 0x80 / 0x100,
             * 0x200, 0x40) is drawn detailed at any distance. */
            float big = 1e30f;
            uint32_t bits;
            memcpy(&bits, &big, sizeof bits);
            MEM32(0x005545E4u) = title_value_over(&fz_band_own, fz_world_high, bits, MEM32(0x005545E4u));
        }
    }
    if (fz_lod_log > 0) {
        /* Called every frame per view (500/600 for the main view, 54/60 for
         * another); print each distinct pair once. */
        static uint32_t seen[8][2];
        uint32_t nb = MEM32(g_esp + 4), fb = MEM32(g_esp + 8);
        int k;
        for (k = 0; k < 8; k++) {
            if (seen[k][0] == nb && seen[k][1] == fb)
                break;
            if (!seen[k][0] && !seen[k][1]) {
                float n, f;
                seen[k][0] = nb;
                seen[k][1] = fb;
                memcpy(&n, &nb, sizeof n);
                memcpy(&f, &fb, sizeof f);
                fprintf(stderr, "[FZ-LOD] track draw distance: fade from %.1f, gone at %.1f\n",
                        (double)n, (double)f);
                break;
            }
        }
    }
    memcpy(&near_f, &nb0, sizeof near_f);
    fz_vis_view = near_f < 100.0f;     /* 500 the main view, 54 the other */
    if (fz_world_high && (!fz_vis_view || !fz_short_view_limit)) {
        float big = 1e15f;             /* squared below: still finite */
        uint32_t bits;
        memcpy(&bits, &big, sizeof bits);
        MEM32(g_esp + 4) = bits;
        MEM32(g_esp + 8) = bits;
    }
    sub_001E16E0_gen();
}

/* The track-object test (sub_001D3AA0, thiscall on the object, one argument;
 * returns al nonzero to draw): tests, drawn, banded, with the size cull and
 * per view, reported every 10 s by fz_frame_tick (sub_001D54C0), not by a
 * clock read per test. */
static uint32_t fz_wl_tests, fz_wl_banded, fz_wl_banded_drawn, fz_wl_drawn;
static uint32_t fz_wl_cullset, fz_wl_view_tests[2], fz_wl_view_drawn[2];
static uint32_t fz_geo_vis, fz_geo_miss[5], fz_geo_miss_unref, fz_geo_pop[5], fz_geo_pops_logged;
static uint32_t fz_geo_seen[4096];
static int fz_guest_ptr_ok(uint32_t p);
static uint32_t fz_refs_tab;
static uint32_t fz_ref_get(uint32_t id, uint32_t entry);
static long fz_wl_next;
static long fz_now;                    /* clock() once a frame (fz_frame_tick) */
/* FZ_VIS_NATIVE: 1 (default) the test in C, 0 the lifted code, alt a second
 * each (fz_frame_tick reports the fps of each side), check both and count
 * the answers that differ. FZ_GEO_STATS=1: the mesh residency of visible
 * objects (diagnosis; was always on). */
static int fz_vis_mode = -1, fz_geo_stats;
/* Switches in "alt" mode (FZ_VIS_NATIVE, FZ_KICKOFF_NATIVE) take the new
 * code while fz_alt_side is 1; fz_frame_tick flips it every second and
 * reports the fps of each side, an A/B within one replay. */
static int fz_alt_any, fz_alt_side;
static uint32_t fz_vis_checked, fz_vis_mismatch;

/* The test also has a size cull: with 0x5DA3A1 set, an object whose radius
 * over its distance is below the factor at 0x5DA3A4 is not drawn (set by
 * sub_001C3A70 with CubemapBias 0x554908). Measured 2026-11-14 on the
 * Nordschleife: no test in a race runs with it set, so it is not why trees
 * appear late; counted in the 10 s line in case another track uses it. */
/* A near-list entry (0x20 bytes: +0 the object record, +4 position, +0x10
 * radius, +0x14 pass mask, +0x18 band mask) names its mesh through the
 * record: the XRM id is the word at record +0x10 (sub_001E53A0). */
static uint32_t fz_entry_mesh(uint32_t entry)
{
    uint32_t rec = MEM32(entry);
    return fz_guest_ptr_ok(rec) ? MEM16(rec + 0x10) : 0xFFFFFFFFu;
}

static void fz_vis_config(void)
{
    const char *v = getenv("FZ_VIS_NATIVE"), *g = getenv("FZ_GEO_STATS");
    fz_vis_mode = !v ? 1 : !_stricmp(v, "alt") ? 2 : !_stricmp(v, "check") ? 3 : atoi(v) > 0;
    if (fz_vis_mode == 2)
        fz_alt_any = 1;
    fz_geo_stats = g && atoi(g) > 0;
    fprintf(stderr, "[FZ-LOD] track object test: %s\n",
            fz_vis_mode == 3 ? "both, answers compared" : fz_vis_mode == 2
            ? "in C and lifted, a second each" : fz_vis_mode ? "in C" : "lifted");
}

/* sub_00087650 on the frustum at fr, with its sixth plane (sub_000874B0):
 * outside a plane (x, y, z, d at fr + 0xEC + 16 i) when d > py*y + pz*z +
 * px*x + r, summed in that order (the sixth adds z*pz + y*py first: the same
 * value, since a sum of two floats does not depend on their order). Unordered
 * compares are "inside", as the jbe/ja there. 1 = outside. */
static int fz_frustum_culls(uint32_t c, float r)
{
    float x = MEMF(c), y = MEMF(c + 4), z = MEMF(c + 8);
    /* The only caller uses the game's frustum at 0x005DA250. Its six
     * planes form one contiguous 96-byte region in the guest mapping. */
    const volatile float *plane = (const volatile float *)XBOX_PTR(0x005DA250u + 0xECu);
    int i;
    for (i = 0; i < 6; i++, plane += 4) {
        float s = plane[1] * y;
        float t = plane[2] * z;
        s = s + t;
        t = plane[0] * x;
        s = s + t;
        s = s + r;
        if (plane[3] > s)
            return 1;
    }
    return 0;
}

/* The boxes of the track's meshes (FZ_WORLD_SIZE), by the object record: read
 * once from the vertices, when the mesh is loaded. A record is the mesh of the
 * track file: +0 flags, +0xC where the indices begin behind the vertices, +0x10
 * the resource of both, +0x12 the primitive, +0x14 the type. The resource's
 * object ([entry+0x10]) has the D3D buffer at +8, its address at +0xC. */
#define FZ_BOXES 32768u
static track_box fz_box[FZ_BOXES];
static uint32_t fz_box_key[2 * FZ_BOXES], fz_box_n, fz_box_gen = 0xFFFFFFFFu;
static uint16_t fz_box_at[2 * FZ_BOXES];           /* 1 + its number; 0xFFFF: this object has none */
static uint32_t fz_box_budget, fz_box_frame = 0xFFFFFFFFu, fz_box_none, fz_box_signs, fz_box_outside;
static uint32_t fz_box_refused;                    /* times: an address not in guest memory */
static uint32_t fz_track_gen;
static uint32_t fz_frame_n;
extern uint32_t g_xbox_contig_size;                /* the runtime's: bytes mapped at 0x80000000 */

/* can n bytes at va be read: without a question to the system for each. That
 * question for every mesh made slow frames on Windows XP (1.2 ms a mesh). */
static int fz_track_mem_ok(uint32_t va, uint32_t n)
{
    return va >= 0x80000000u ? fz_guest_window_ok(va, n, g_xbox_contig_size) : fz_guest_small_ok(va, n);
}

/* The signs of the track: few, bright, beside the road, so that one appearing
 * is seen at a size at which a bush is not. The names of the meshes tell them,
 * and those are in memory only while the track loads: World_LoadSplines
 * (0x8DAA0, thiscall on the world) is the last thing before they are released.
 * [world+0x80] is the model {count, offset[], records}, [world+0xE8] the names
 * {count, offset[], strings}. */
#define FZ_SIGNS 2048u
static uint32_t fz_sign[FZ_SIGNS], fz_sign_n;
extern void sub_0008DAA0_gen(void);

void sub_0008DAA0(void)
{
    uint32_t model = MEM32(g_ecx + 0x80), names = MEM32(g_ecx + 0xE8), i, n;

    fz_sign_n = 0;
    n = fz_track_mem_ok(model, 4) && fz_track_mem_ok(names, 4) && MEM32(model) == MEM32(names)
        ? MEM32(model) : 0;
    if (n > 65536u || !fz_track_mem_ok(model, 4 + 4 * n) || !fz_track_mem_ok(names, 4 + 4 * n))
        n = 0;
    for (i = 0; i < n && fz_sign_n < FZ_SIGNS; i++) {
        uint32_t at = names + MEM32(names + 4 + 4 * i);
        if (fz_track_mem_ok(at, 256) && track_name_is_sign((const char *)XBOX_PTR(at), 256))
            fz_sign[fz_sign_n++] = model + MEM32(model + 4 + 4 * i);
    }
    fprintf(stderr, "[FZ-LOD] track names: %u meshes, %u signs (model %08X, names %08X)\n",
            n, fz_sign_n, model, names);
    sub_0008DAA0_gen();
}

static int fz_is_sign(uint32_t def)
{
    uint32_t i;
    for (i = 0; i < fz_sign_n && fz_sign[i] != def; i++)
        ;
    return i < fz_sign_n;
}

/* bytes of a vertex by type; 0: no box (the cards turn to the camera, the
 * animated and unknown types are left as they are) */
static uint32_t fz_box_stride(uint32_t type)
{
    static const uint8_t stride[] = { 16, 20, 24, 28, 0, 0, 24, 20, 28, 32, 28, 24, 0, 24, 24, 20,
                                      20, 0, 20, 0, 0, 0, 0, 0, 0, 20 };
    return type < sizeof stride ? stride[type] : 0;
}

/* the box of an object of the near list, NULL without one: by the sphere then */
static const track_box *fz_box_of(uint32_t obj)
{
    uint32_t def = MEM32(obj), h = (def * 2654435761u) >> 16, rm, e, res, v, id, stride, n;
    float c[3];

    if (fz_box_gen != fz_track_gen) {              /* another track: other records */
        fz_box_gen = fz_track_gen;
        memset(fz_box_key, 0, sizeof fz_box_key);
        fz_box_n = fz_box_none = fz_box_signs = fz_box_refused = 0;
    }
    for (; fz_box_key[h]; h = (h + 1) & (2 * FZ_BOXES - 1))
        if (fz_box_key[h] == def)
            return fz_box_at[h] == 0xFFFFu ? NULL : &fz_box[fz_box_at[h] - 1];
    if (fz_box_n + fz_box_none >= FZ_BOXES - 1)
        return NULL;
    if (fz_box_frame != fz_frame_n) {
        fz_box_frame = fz_frame_n;
        fz_box_budget = 4096;                      /* vertices a frame: a new track is no hitch */
    }
    stride = fz_box_stride(MEM8(def + 0x14));
    n = stride ? MEM32(def + 0xC) / stride : 0;
    /* no box: a loose object of the track (flag 23) moves, one without indices
     * does not say how many vertices it has */
    if (!n || n > 65536u || (MEM32(def) & 0x00800000u) || (MEM16(def + 0x12) & 0x10u))
        goto none;
    rm = MEM32(0x0059BB10u);
    id = MEM16(def + 0x10);
    if (!fz_box_budget || !fz_track_mem_ok(rm, 0x20) || id >= MEM16(rm + 0x1C))
        return NULL;
    if (n > fz_box_budget && fz_box_budget < 4096) /* a large one waits for a frame of its own */
        return NULL;
    e = MEM32(rm + 4) + id * 20u;
    if (!fz_track_mem_ok(e, 20) || !(MEM8(e + 5) & 2u))   /* not loaded: asked again */
        return NULL;
    res = MEM32(e + 0x10);
    /* not fz_guest_ptr_ok: on Windows XP the title's small blocks lie in the
     * mirrors of the RAM, which it refuses */
    v = fz_track_mem_ok(res, 0x10) ? MEM32(res + 0xC) : 0;
    if (!v || !fz_track_mem_ok(v |= 0x80000000u, n * stride)) {
        fz_box_refused++;                          /* asked again: it may be on its way */
        return NULL;
    }
    fz_box_budget -= n < fz_box_budget ? n : fz_box_budget;
    c[0] = MEMF(obj + 4);
    c[1] = MEMF(obj + 8);
    c[2] = MEMF(obj + 0xC);
    if (!track_box_read(&fz_box[fz_box_n], (const unsigned char *)XBOX_PTR(v), n, stride, c, MEMF(obj + 0x10)))
        goto none;
    fz_box[fz_box_n].sign = fz_is_sign(def);
    fz_box_signs += (uint32_t)fz_box[fz_box_n].sign;
    fz_box_key[h] = def;
    fz_box_at[h] = (uint16_t)++fz_box_n;
    return &fz_box[fz_box_n - 1];
none:
    fz_box_key[h] = def;
    fz_box_at[h] = 0xFFFFu;
    fz_box_none++;
    return NULL;
}

/* FZ_WORLD_SIZE: is an object left out, one whose sphere is in the view. The
 * distance is that to its nearest point: walls and fences are up to 400 m long,
 * and up to FZ_WORLD_NEAR all is drawn: a wall of tyres is hundreds of small
 * pieces, each too small to be seen and all of them together not. */
static int fz_size_culls(uint32_t obj, float d2, float r, int framed)
{
    uint32_t type = MEM8(MEM32(obj) + 0x14);
    int card = type == 17 || type == 21 || type == 26;
    int ground = type == 9 || type == 10 || type == 11 || type == 16;
    const track_box *b = card ? NULL : fz_box_of(obj);

    if (!MEM8(0x005DA3A1u)) {                      /* the reflections have the title's limit */
        int out;
        if (card) {
            out = track_card_too_small(fz_detail_value[FZ_D_SIZE], fz_detail_value[FZ_D_NEAR], d2, r);
        } else if (b && !ground) {
            float at[3];
            at[0] = MEMF(0x005DA2C0u);
            at[1] = MEMF(0x005DA2C4u);
            at[2] = MEMF(0x005DA2C8u);
            out = track_too_small(fz_detail_value[b->sign ? FZ_D_SIZE_SIGN : FZ_D_SIZE], fz_world_near2,
                                  track_box_near2(b, at), b->size);
        } else {
            out = track_too_small(fz_detail_value[FZ_D_CULL], fz_world_near2, d2, r);
            if (out && !ground && fz_is_sign(MEM32(obj)))      /* a sign whose box is still to come */
                out = track_too_small(fz_detail_value[FZ_D_SIZE_SIGN], fz_world_near2, d2, r);
        }
        if (out)
            return 1;
    }
    if (b && framed && track_box_outside(b, (const volatile float *)XBOX_PTR(0x005DA250u + 0xECu), 6)) {
        fz_box_outside++;
        return 1;
    }
    return 0;
}

/* TrackObject_IsVisible (0x1D3AA0) in C: 1 draw, 0 not, -1 the lifted code
 * decides (a banded object, which takes the x87 square root; a visibility
 * method not known here). The same tests and float operations in the same
 * order as the title's code, so the answer is the same bit for bit. */
static int fz_vis_native(uint32_t obj)
{
    float dx, dy, dz, d2, r;
    uint32_t def, rend, fn;
    int framed;

    if (!(MEM8(obj + 0x14) & MEM8(0x005DA3B0u)))
        return 0;
    dy = MEMF(obj + 8) - MEMF(0x005DA2C4u);
    dx = MEMF(obj + 4) - MEMF(0x005DA2C0u);
    dz = MEMF(obj + 0xC) - MEMF(0x005DA2C8u);
    d2 = dz * dz;
    d2 = d2 + dy * dy;
    d2 = d2 + dx * dx;
    r = MEMF(obj + 0x10);
    if (MEM8(0x005DA3A1u)) {               /* size cull */
        float f = MEMF(0x005DA3A4u), t = f * f;
        t = t * d2;
        if (t > r * r)
            return 0;
    } else if (fz_detail_value[FZ_D_SIZE] <= 0
               && track_too_small(fz_detail_value[FZ_D_CULL], fz_world_near2, d2, r)) {
        return 0;
    }
    framed = MEM8(0x00534C3Au) && MEM8(0x005DA3A0u);
    if (framed && fz_frustum_culls(obj + 4, r))
        return 0;
    if (fz_detail_value[FZ_D_SIZE] > 0 && fz_size_culls(obj, d2, r, framed))
        return 0;
    if (MEM32(obj + 0x18) & 0x3C0u)        /* distance bands */
        return -1;
    def = MEM32(obj);
    rend = MEM32(0x005E0128u + 4u * MEM8(def + 0x14));
    fn = MEM32(MEM32(rend) + 0x44);
    if (fn == 0x001E15E0u)                 /* the type's method: always visible */
        return 1;
    if (fn == 0x001E1F30u)                 /* visible within the far distance */
        return MEMF(0x005E01A4u) > d2;
    return -1;
}

/* The mesh residency of a visible object (FZ_GEO_STATS=1). The callers draw a
 * visible object only when its mesh resource (XRM id, word at record +0x10)
 * is resident (sub_001E53A0: entry flags +5 bit 1); otherwise it is skipped
 * without a placeholder and appears once the mesh loads. Counted per 10 s:
 * visible but not resident, split by the resource's reference count (0: no
 * wanted zone lists it) and by the distance to the camera (0x5DA2C0). */
static void fz_geo_note(uint32_t obj)
{
    uint32_t rm = MEM32(0x0059BB10u), id = fz_entry_mesh(obj);
    uint32_t e, h;
    float dx, dy, dz, d2;
    int b;

    if (!fz_guest_ptr_ok(rm) || id >= MEM16(rm + 0x1C))
        return;
    e = MEM32(rm + 4) + id * 20u;
    dx = MEMF(obj + 4) - MEMF(0x005DA2C0u);
    dy = MEMF(obj + 8) - MEMF(0x005DA2C4u);
    dz = MEMF(obj + 0xC) - MEMF(0x005DA2C8u);
    d2 = dx * dx + dy * dy + dz * dz;
    b = d2 < 50.f * 50.f ? 0 : d2 < 100.f * 100.f ? 1 : d2 < 200.f * 200.f ? 2
      : d2 < 500.f * 500.f ? 3 : 4;
    h = (obj >> 2) * 2654435761u >> 20;
    fz_geo_vis++;
    if (!(MEM8(e + 5) & 2u)) {
        uint32_t c = MEM32(rm + 4) == fz_refs_tab ? fz_ref_get(id, e) : MEM8(e + 4);
        fz_geo_miss[b]++;
        if (!c)
            fz_geo_miss_unref++;
        if (b < 3)                         /* remember it: does it appear later, and where? */
            fz_geo_seen[h] = obj;
    } else if (fz_geo_seen[h] == obj) {
        fz_geo_seen[h] = 0;
        fz_geo_pop[b]++;
        if (fz_geo_pops_logged < 40) {
            fz_geo_pops_logged++;
            fprintf(stderr, "[FZ-LOD] mesh appeared: object %08X id %u at %.0f m, refs %u\n",
                    obj, id, (double)sqrtf(d2),
                    MEM32(rm + 4) == fz_refs_tab ? fz_ref_get(id, e) : MEM8(e + 4));
        }
    }
}

/* FZ_LOD_LOG: the drawn objects' type renderers ([0x5E0128 + type * 4], type
 * the byte at +0x14 of the object's definition [obj]; its draw method +0x44
 * receives the squared distance). */
static void fz_kind_note(uint32_t obj)
{
    static struct { uint32_t fn, n; } kinds[16];
    static long kinds_next;
    uint32_t def = MEM32(obj);
    uint32_t rend = MEM32(0x5E0128u + 4u * MEM8(def + 0x14));
    uint32_t fn = rend ? MEM32(MEM32(rend) + 0x44) : 0;
    int k;
    for (k = 0; k < 16; k++) {
        if (!kinds[k].fn)
            kinds[k].fn = fn;
        if (kinds[k].fn == fn) {
            kinds[k].n++;
            break;
        }
    }
    if (fz_now >= kinds_next) {
        kinds_next = fz_now + 10 * CLOCKS_PER_SEC;
        for (k = 0; k < 16 && kinds[k].fn; k++) {
            fprintf(stderr, "[FZ-LOD] track draw method %08X: %u objects\n", kinds[k].fn, kinds[k].n);
            kinds[k].n = 0;
        }
    }
}

/* The 10 s lines, from fz_frame_tick (once a frame). The first line is
 * always printed: which tracks use the distance bands, from any run log. */
static void fz_wl_report(long now)
{
    if (fz_wl_next) {
        fprintf(stderr, "[FZ-LOD] track objects 10 s: %u tests, %u drawn; %u with distance"
                        " bands, %u of them drawn; %u tested with the size cull on;"
                        " main view %u/%u, short view %u/%u (tests/drawn)\n",
                fz_wl_tests, fz_wl_drawn, fz_wl_banded, fz_wl_banded_drawn, fz_wl_cullset,
                fz_wl_view_tests[0], fz_wl_view_drawn[0], fz_wl_view_tests[1], fz_wl_view_drawn[1]);
        if (fz_detail_value[FZ_D_SIZE] > 0)
            fprintf(stderr, "[FZ-LOD] track boxes 10 s: %u meshes with one, %u of them signs (%u on"
                            " the track), %u without (%u refused); %u times outside the view by it"
                            " alone; system asked %u times\n",
                    fz_box_n, fz_box_signs, fz_sign_n, fz_box_none, fz_box_refused, fz_box_outside,
                    fz_guest_range_asked);
        if (fz_vis_mode == 3)
            fprintf(stderr, "[FZ-VIS] check 10 s: %u answers compared, %u differ\n",
                    fz_vis_checked, fz_vis_mismatch);
        if (fz_geo_stats) {
            fprintf(stderr, "[FZ-LOD] track meshes 10 s: %u visible, not resident %u / %u / %u / %u"
                            " / %u (< 50 / 100 / 200 / 500 m / more), %u of them unreferenced\n",
                    fz_geo_vis, fz_geo_miss[0], fz_geo_miss[1], fz_geo_miss[2], fz_geo_miss[3],
                    fz_geo_miss[4], fz_geo_miss_unref);
            fprintf(stderr, "[FZ-LOD] track meshes 10 s: appeared after missing within 200 m:"
                            " %u / %u / %u / %u / %u (< 50 / 100 / 200 / 500 m / more)\n",
                    fz_geo_pop[0], fz_geo_pop[1], fz_geo_pop[2], fz_geo_pop[3], fz_geo_pop[4]);
        }
    }
    fz_geo_vis = fz_geo_miss_unref = 0;
    memset(fz_geo_miss, 0, sizeof fz_geo_miss);
    memset(fz_geo_pop, 0, sizeof fz_geo_pop);
    memset(fz_wl_view_tests, 0, sizeof fz_wl_view_tests);
    memset(fz_wl_view_drawn, 0, sizeof fz_wl_view_drawn);
    fz_vis_checked = fz_vis_mismatch = fz_box_outside = 0;
    fz_wl_next = now + 10 * CLOCKS_PER_SEC;
    fz_wl_tests = fz_wl_drawn = fz_wl_banded = fz_wl_banded_drawn = fz_wl_cullset = 0;
}

extern void sub_001D3AA0_gen(void);
void sub_001D3AA0(void)
{
    uint32_t obj = g_ecx, mask = MEM32(obj + 0x18), v = fz_vis_view & 1u;
    int vis = -1;

    if (fz_vis_mode < 0)
        fz_vis_config();
    if (MEM8(0x005DA3A1u))
        fz_wl_cullset++;
    if (fz_vis_mode == 1 || fz_vis_mode == 3 || (fz_vis_mode == 2 && fz_alt_side))
        vis = fz_vis_native(obj);
    if (vis >= 0 && fz_vis_mode != 3) {
        /* as the lifted code leaves what its callers read: al the answer,
         * esi kept, the caller's frame in ebp (fpo leaf), ret 4 (ecx, edx
         * and its own stack frame are scratch) */
        g_eax = (g_eax & 0xFFFFFF00u) | (uint32_t)vis;
        g_ebp = g_seh_ebp;
        g_esp += 8;
    } else {
        int mine = vis;
        sub_001D3AA0_gen();
        vis = (g_eax & 0xFFu) != 0;
        if (mine >= 0) {
            fz_vis_checked++;
            if (mine != vis && fz_vis_mismatch++ < 20)
                fprintf(stderr, "[FZ-VIS] object %08X: in C %d, lifted %d\n", obj, mine, vis);
        }
    }
    fz_wl_tests++;
    fz_wl_view_tests[v]++;
    if (vis) {
        fz_wl_drawn++;
        fz_wl_view_drawn[v]++;
    }
    if (mask & 0x3C0u) {
        fz_wl_banded++;
        if (vis)
            fz_wl_banded_drawn++;
    }
    if (vis && fz_geo_stats)
        fz_geo_note(obj);
    if (vis && fz_lod_log > 0)
        fz_kind_note(obj);
}

/* FZ_TEX_LOG=1 (diagnosis): the title's resource manager (XRM) loading
 * (sub_001CBF90) and releasing (sub_001CBBB0, whose debug message says
 * "loading" too) a texture object; per 2 s the counts and the textures
 * loaded again after a release, by name ([obj+0xC] string). */
static int fz_tex_log = -1;
static struct { uint32_t obj, loads, unloads; } fz_tex[512];
static uint32_t fz_tex_loads, fz_tex_unloads, fz_tex_reloads;
static long fz_tex_next;

static void fz_tex_name(uint32_t obj, char *out, int n)
{
    uint32_t p = MEM32(obj + 0xC);
    int i;
    out[0] = 0;
    if (p < 0x1000 || p >= 0x04000000u)
        return;
    for (i = 0; i < n - 1; i++) {
        char c = (char)MEM8(p + i);
        if (c < 32 || c > 126)
            break;
        out[i] = c;
    }
    out[i] = 0;
}

static void fz_tex_note(uint32_t obj, int load)
{
    int i;
    if (fz_tex_log < 0) {
        const char *e = getenv("FZ_TEX_LOG");
        fz_tex_log = e && *e && *e != '0';
    }
    if (!fz_tex_log)
        return;
    for (i = 0; i < 512; i++) {
        if (!fz_tex[i].obj)
            fz_tex[i].obj = obj;
        if (fz_tex[i].obj == obj)
            break;
    }
    if (load) {
        fz_tex_loads++;
        if (i < 512) {
            if (fz_tex[i].unloads) {
                char name[48];
                fz_tex_reloads++;
                fz_tex_name(obj, name, sizeof name);
                fprintf(stderr, "[FZ-TEX] reload %08X '%s' (load %u, after %u releases)\n",
                        obj, name, fz_tex[i].loads + 1, fz_tex[i].unloads);
            }
            fz_tex[i].loads++;
        }
    } else {
        fz_tex_unloads++;
        if (i < 512)
            fz_tex[i].unloads++;
    }
    if ((long)clock() >= fz_tex_next) {
        fz_tex_next = (long)clock() + 2 * CLOCKS_PER_SEC;
        fprintf(stderr, "[FZ-TEX] 2 s: %u loads, %u releases, %u reloads\n",
                fz_tex_loads, fz_tex_unloads, fz_tex_reloads);
        fz_tex_loads = fz_tex_unloads = fz_tex_reloads = 0;
    }
}

extern void sub_001CBF90_gen(void);
void sub_001CBF90(void)
{
    uint32_t obj = g_ecx;
    sub_001CBF90_gen();
    fz_tex_note(obj, 1);
}

extern void sub_001CBBB0_gen(void);
void sub_001CBBB0(void)
{
    fz_tex_note(g_ecx, 0);
    sub_001CBBB0_gen();
}

/* XRM heap size. The startup settings (sub_0030B620 / sub_0030B7C0 on the
 * settings object 0x587F08) add up the resource manager's budget -- 19 MB at
 * +0x36C (22 MB with +0x62B), 9.6 MB at +0x374, 128*128*28 at +0x378, 1 MB,
 * 512 KB -- about 30.5 MB, unless +0x368 overrides it, and pass it to
 * sub_000644E0, which stores it at 0x519320. sub_000644F0 then allocates the
 * heap object 0x58DC18 with that size (XPhysicalAlloc, contiguous memory).
 * Full-size track textures stream into it per zone; when one is not resident
 * the 32x32 small texture is drawn instead (sub_001BA710).
 * FZ_XRM_MB=<n> (experiment): use n MB instead. */
extern void sub_000644E0_gen(void);
void sub_000644E0(void)
{
    const char *e = getenv("FZ_XRM_MB");
    uint32_t want = MEM32(g_esp + 4);
    if (e && atoi(e) > 0) {
        MEM32(g_esp + 4) = (uint32_t)atoi(e) << 20;
    }
    fprintf(stderr, "[FZ-XRM] resource heap: title asks %u KB, using %u KB\n",
            want >> 10, MEM32(g_esp + 4) >> 10);
    sub_000644E0_gen();
}

/* Texture lookup by resource id (sub_001BA710, thiscall on the zone texture
 * table; returns the texture). When the full texture is not resident it counts
 * a miss at +0x2C and, with DefaultToLowResOnStreamFailure (0x534EEC), returns
 * the small 32x32 texture. Always on: one line per 10 s with lookups, misses
 * and the resource heap's use (heap object 0x58DC18: size +0x38, in use
 * +0x3C). With every zone loaded about a quarter of lookups still miss: those
 * ids never become resident (measured 2026-11-12: of 1036 ids none both hit
 * and missed), textures the title only has small. */
static uint32_t fz_xrm_lookups, fz_xrm_misses;
static long fz_xrm_next;

/* Why a lookup missed. The resource table is [[0x59BB10]+4], 20 bytes per id
 * ([0x59BB10]+0x1C: id count); byte +6 of an entry is its chunk status (the
 * accessor sub_0010B600; PreloadAllChunks 0x1BA8E0 loads entries in status
 * 1, 2, 4 or 5), and [entry+0x10] is the texture resource, whose state object
 * [res+4] has bit 1 of byte +5 set when the full texture is resident
 * (sub_0010B620, tested by the fetch 0x1B9FA0). Per 10 s: the misses by chunk
 * status, and the ids seen this run that missed and never hit, by status. */
static uint8_t fz_id_seen[65536];          /* bit 0 hit, bit 1 missed, bits 2/3 shown */
static uint32_t fz_miss_by_status[8], fz_hit_by_status[8];

/* A pointer the diagnostics may follow: RAM (up to 128 MB), the extended
 * VirtualAlloc area (RECOMP_EXT_VMA, 0x70000000..0x7FFE0000) or the
 * contiguous window (0x80000000 + up to 128 MB). */
static int fz_guest_ptr_ok(uint32_t p)
{
    return (p >= 0x00010000u && p < 0x08000000u) || (p >= 0x70000000u && p < 0x7FFE0000u)
        || (p >= 0x80000000u && p < 0x88000000u);
}

static uint32_t fz_res_entry(uint32_t id)
{
    uint32_t rm = MEM32(0x0059BB10u), tab;
    if (!fz_guest_ptr_ok(rm) || id >= MEM16(rm + 0x1C))
        return 0;
    tab = MEM32(rm + 4);
    return fz_guest_ptr_ok(tab) ? tab + id * 20u : 0;
}

/* Resource reference counts, 16 bits wide. The title keeps one byte (+4 of
 * the entry): AddRef sub_0010B750 and Release sub_0010B770 (resource vtable
 * 0x49D3A4 slot 1 and its counterpart) add and take one, Set sub_0010B630
 * stores one. Every wanted zone that lists a resource holds one reference,
 * so the port's zone window (FZ_ZONES=auto, hundreds of zones) passes 255 on
 * textures used along the whole track, where the byte wraps to 0: the lookup
 * (0x1BA759) then draws the small texture and the commit (sub_0010CE20)
 * unloads the full one. Here the true count lives in fz_refs and the byte
 * holds min(count, 255): zero exactly when the count is zero, which is all
 * the title's readers ask. A byte that disagrees with fz_refs was written
 * directly (a table reset, sub_0010BE20) and is taken as the count. Entries
 * outside the track's resource table keep the title's byte arithmetic. */
static uint16_t fz_refs[65536];
static uint32_t fz_refs_tab, fz_refs_cnt;

static uint32_t fz_ref_id(uint32_t entry)
{
    uint32_t rm = MEM32(0x0059BB10u), tab, cnt;
    if (!fz_guest_ptr_ok(rm))
        return ~0u;
    tab = MEM32(rm + 4);
    cnt = MEM16(rm + 0x1C);
    if (!fz_guest_ptr_ok(tab) || entry < tab || entry >= tab + cnt * 20u || (entry - tab) % 20u)
        return ~0u;
    if (tab != fz_refs_tab || cnt != fz_refs_cnt) {
        uint32_t i;
        fz_refs_tab = tab;
        fz_refs_cnt = cnt;
        for (i = 0; i < cnt; i++)
            fz_refs[i] = MEM8(tab + i * 20u + 4);
    }
    return (entry - tab) / 20u;
}

static uint32_t fz_ref_get(uint32_t id, uint32_t entry)
{
    uint32_t b = MEM8(entry + 4), c = fz_refs[id];
    if (b != (c > 255u ? 255u : c))
        fz_refs[id] = (uint16_t)(c = b);
    return c;
}

static void fz_ref_put(uint32_t id, uint32_t entry, uint32_t c)
{
    fz_refs[id] = (uint16_t)c;
    MEM8(entry + 4) = (uint8_t)(c > 255u ? 255u : c);
}

/* AddRef (thiscall on the resource; returns the old count, which callers
 * test against 0). */
void sub_0010B750(void)
{
    uint32_t e = MEM32(g_ecx + 4), id = fz_ref_id(e), old;
    if (id == ~0u) {
        old = MEM8(e + 4);
        MEM8(e + 4) = (uint8_t)(old + 1);
    } else {
        old = fz_ref_get(id, e);
        fz_ref_put(id, e, old < 0xFFFFu ? old + 1 : old);
    }
    g_eax = old > 255u ? 255u : old;
    g_esp += 4;                                     /* ret */
}

/* Release (thiscall on the resource; returns the old count: 1 tells
 * sub_0010D140 to unload). */
void sub_0010B770(void)
{
    uint32_t e = MEM32(g_ecx + 4), id = fz_ref_id(e), old;
    if (id == ~0u) {
        old = MEM8(e + 4);
        MEM8(e + 4) = (uint8_t)(old - 1);
    } else {
        old = fz_ref_get(id, e);
        fz_ref_put(id, e, (old - 1) & 0xFFFFu);     /* 0 wraps, as the byte did */
    }
    g_eax = old > 255u ? 255u : old;
    g_esp += 4;                                     /* ret */
}

/* Set (thiscall on the entry, one byte argument). */
void sub_0010B630(void)
{
    uint32_t e = g_ecx, v = MEM8(g_esp + 4), id = fz_ref_id(e);
    MEM8(e + 4) = (uint8_t)v;
    if (id != ~0u)
        fz_refs[id] = (uint16_t)v;
    g_eax = (g_eax & ~0xFFu) | v;
    g_esp += 8;                                     /* ret 4 */
}

/* Reload (thiscall on the XRM, id and a flag): saves the byte, sets it to
 * 1, unloads, stores the saved value less one and acquires again, which
 * leaves min(count, 255). Put the full count back. */
extern void sub_0010CD90_gen(void);
void sub_0010CD90(void)
{
    uint32_t id = MEM32(g_esp + 4) & 0xFFFFu, rm = MEM32(0x0059BB10u), e = 0, saved = 0;
    if (fz_guest_ptr_ok(rm) && id < MEM16(rm + 0x1C) && fz_guest_ptr_ok(MEM32(rm + 4))) {
        e = MEM32(rm + 4) + id * 20u;
        if (fz_ref_id(e) == id)
            saved = fz_ref_get(id, e);
        else
            e = 0;
    }
    sub_0010CD90_gen();
    if (e && saved > 255u && MEM8(e + 4) == 255u)
        fz_refs[id] = (uint16_t)saved;
}

/* The largest resource reference count (the full 16-bit count). With
 * pending, also the resources referenced but not yet resident (flags +5:
 * bit 1 resident, bit 2 allocation failed) and their bytes (+0xC). */
static uint32_t fz_refcount_scan(uint32_t *pending, uint32_t *pending_b)
{
    uint32_t rm = MEM32(0x0059BB10u), tab, cnt, i, m = 0, np = 0, nb = 0;
    if (pending)
        *pending = *pending_b = 0;
    if (!fz_guest_ptr_ok(rm))
        return 0;
    tab = MEM32(rm + 4);
    cnt = MEM16(rm + 0x1C);
    if (!fz_guest_ptr_ok(tab) || !fz_guest_ptr_ok(tab + cnt * 20u))
        return 0;
    for (i = 0; i < cnt; i++) {
        uint32_t e = tab + i * 20u;
        uint32_t c = tab == fz_refs_tab ? fz_ref_get(i, e) : MEM8(e + 4);
        if (c > m)
            m = c;
        if (pending && c && !(MEM8(e + 5) & 6u)) {
            np++;
            nb += MEM32(e + 0xC);
        }
    }
    if (pending) {
        *pending = np;
        *pending_b = nb;
    }
    return m;
}

/* FZ_RES_LOG=1: the resource study every 10 s (which texture ids were found,
 * some entries in hex, the track meshes counted). It runs on the title's main
 * thread and walks tables of 65536 entries: 100-170 ms each time on an
 * Athlon XP, a hitch every 10 s. */
static int fz_res_log(void)
{
    static int on = -1;
    if (on < 0) {
        const char *e = getenv("FZ_RES_LOG");
        on = e && *e && *e != '0';
    }
    return on;
}

static uint32_t fz_max_refcount(void)
{
    return fz_refcount_scan(NULL, NULL);
}

static void fz_xrm_report(void)
{
    uint32_t never[8] = {0}, nnever = 0, nhit = 0, id, i;
    static uint32_t last_rm;
    uint32_t rm = MEM32(0x0059BB10u);
    if (rm != last_rm) {
        last_rm = rm;
        fprintf(stderr, "[FZ-XRM]   resource table: manager %08X, %u ids, entries at %08X\n", rm,
                fz_guest_ptr_ok(rm) ? MEM16(rm + 0x1C) : 0, fz_guest_ptr_ok(rm) ? MEM32(rm + 4) : 0);
    }
    for (id = 0; id < 65536; id++) {
        if (fz_id_seen[id] & 1)
            nhit++;
        else if (fz_id_seen[id] & 2) {
            uint32_t e = fz_res_entry(id);
            nnever++;
            never[e ? MEM8(e + 6) & 7 : 0]++;
        }
    }
    fprintf(stderr, "[FZ-XRM]   misses by chunk status 0-7: %u %u %u %u %u %u %u %u; ids hit %u, "
                    "missed and never hit %u, by status now: %u %u %u %u %u %u %u %u\n",
            fz_miss_by_status[0], fz_miss_by_status[1], fz_miss_by_status[2], fz_miss_by_status[3],
            fz_miss_by_status[4], fz_miss_by_status[5], fz_miss_by_status[6], fz_miss_by_status[7],
            nhit, nnever, never[0], never[1], never[2], never[3], never[4], never[5], never[6], never[7]);
    fprintf(stderr, "[FZ-XRM]   hits by chunk status 0-7: %u %u %u %u %u %u %u %u\n",
            fz_hit_by_status[0], fz_hit_by_status[1], fz_hit_by_status[2], fz_hit_by_status[3],
            fz_hit_by_status[4], fz_hit_by_status[5], fz_hit_by_status[6], fz_hit_by_status[7]);
    for (i = 0; i < 8; i++)
        fz_miss_by_status[i] = fz_hit_by_status[i] = 0;
    {
        /* Each 10 s, up to three never-hit ids and two hit ids as raw entries,
         * resource and state object (layout study: which field tells a chunk
         * nobody references from one whose load failed). */
        int shown = 0, shown_hit = 0;
        for (id = 0; id < 65536 && (shown < 3 || shown_hit < 2); id++) {
            uint32_t e, res, st, k;
            char hex[64], rhex[52], shex[52];
            int never_hit = (fz_id_seen[id] & 7) == 2, hit = (fz_id_seen[id] & 9) == 1;
            if ((never_hit && shown >= 3) || (hit && shown_hit >= 2) || !(never_hit || hit)
                    || !(e = fz_res_entry(id)))
                continue;
            for (k = 0; k < 20; k++)
                snprintf(hex + k * 3, sizeof hex - k * 3, "%02X ", MEM8(e + k));
            res = MEM32(e + 0x10);
            if (!fz_guest_ptr_ok(res))
                res = 0;
            st = res ? MEM32(res + 4) : 0;
            if (!fz_guest_ptr_ok(st))
                st = 0;
            rhex[0] = shex[0] = 0;
            for (k = 0; k < 16; k++) {
                snprintf(rhex + k * 3, sizeof rhex - k * 3, "%02X ", res ? MEM8(res + k) : 0);
                snprintf(shex + k * 3, sizeof shex - k * 3, "%02X ", st ? MEM8(st + k) : 0);
            }
            fprintf(stderr, "[FZ-XRM]   %s: id %u entry %s| res %08X: %s| state %08X: %s\n",
                    never_hit ? "never hit" : "hit", id, hex, res, rhex, st, shex);
            if (never_hit) {
                shown++;
                fz_id_seen[id] |= 4;   /* not shown again */
            } else {
                shown_hit++;
                fz_id_seen[id] |= 8;
            }
        }
    }
}

/* Textures drawn but held by no zone. Measured 2026-11-16 on the
 * Nordschleife with every zone wanted: a fifth of the texture lookups (about
 * 250 000 per 10 s, 70-120 ids) found the texture not resident with a
 * reference count of 0 for the whole drive, so the title drew its 32x32
 * stand-in (ZoneTex_Lookup, DefaultToLowResOnStreamFailure). No zone lists
 * them: track object meshes use them. A cut-out (alpha-tested) foliage
 * texture drawn from that stand-in leaves trees missing. With Track objects:
 * high (or FZ_HOLD_TEXTURES=1) the port takes one reference
 * (Xrm_AcquireResource, as a zone does) on such a texture the first time it
 * is drawn, while the heap has 8 MB free, and keeps it for the track. */
static void fz_xrm_ref(uint32_t id, int take);
static uint8_t fz_tex_held[65536];
static uint32_t fz_tex_held_n, fz_tex_held_rm, fz_tex_held_gen;
/* Raised each time a track loads (the near list is allocated, sub_001D57F0):
 * a reload of the same track reuses the same tables at the same addresses,
 * so per-track state keyed on addresses alone survived it (2026-11-16: the
 * zone radius went on from 160 to 272 and the resource heap ran out). */
static uint32_t fz_track_gen;
static uint32_t fz_near_gen;      /* the near list refilled (a zone change) or reallocated */

static int fz_hold_textures = -1;
static void fz_hold_drawn_texture(uint32_t id, uint32_t e)
{
    uint32_t rm = MEM32(0x0059BB10u);
    uint32_t size = MEM32(0x0058DC18u + 0x38), used = MEM32(0x0058DC18u + 0x3C);
    if (fz_hold_textures < 0) {
        const char *t = getenv("FZ_HOLD_TEXTURES"), *h = getenv("FZ_WORLD_LOD");
        fz_hold_textures = t ? atoi(t) > 0 : (h && !_stricmp(h, "high"));
        fprintf(stderr, "[FZ-XRM] textures drawn without a zone reference held: %s\n",
                fz_hold_textures ? "on" : "off");
    }
    if (!fz_hold_textures || !e)
        return;
    if (rm != fz_tex_held_rm || fz_tex_held_gen != fz_track_gen) {
        /* another track or resource table: our references went with it */
        fz_tex_held_rm = rm;
        fz_tex_held_gen = fz_track_gen;
        memset(fz_tex_held, 0, sizeof fz_tex_held);
        fz_tex_held_n = 0;
    }
    if (fz_tex_held[id] || (MEM8(e + 5) & 6u) || size <= used || size - used <= (8u << 20))
        return;
    if ((MEM32(rm + 4) == fz_refs_tab ? fz_ref_get(id, e) : MEM8(e + 4)) != 0)
        return;                        /* a zone wants it; it is on its way */
    fz_tex_held[id] = 1;
    fz_tex_held_n++;
    fz_xrm_ref(id, 1);
    if (fz_tex_held_n <= 3 || !(fz_tex_held_n & 63))
        fprintf(stderr, "[FZ-XRM] held %u drawn textures no zone references (id %u, %u bytes)\n",
                fz_tex_held_n, id, MEM32(e + 0xC));
}

/* Switched off while the game runs (once a frame): the references go back. */
static void fz_drop_drawn_textures(void)
{
    uint32_t rm = MEM32(0x0059BB10u), id, ids;
    if (fz_hold_textures || !fz_tex_held_n)
        return;
    if (rm == fz_tex_held_rm && fz_tex_held_gen == fz_track_gen && fz_guest_ptr_ok(rm)) {
        ids = MEM16(rm + 0x1C);
        for (id = 0; id < ids; id++) {
            uint32_t e = MEM32(rm + 4) + id * 20u;
            /* never below zero: an unload-all (count 0) may have taken ours */
            if (fz_tex_held[id] && (MEM32(rm + 4) == fz_refs_tab ? fz_ref_get(id, e) : MEM8(e + 4)))
                fz_xrm_ref(id, 0);
        }
        fprintf(stderr, "[FZ-XRM] %u held textures let go\n", fz_tex_held_n);
    }
    memset(fz_tex_held, 0, sizeof fz_tex_held);
    fz_tex_held_n = 0;
}

extern void sub_001BA710_gen(void);
void sub_001BA710(void)
{
    uint32_t obj = g_ecx;
    uint32_t id = MEM32(g_esp + 4) & 0xFFFFu;
    uint32_t before = MEM32(obj + 0x2C);
    sub_001BA710_gen();
    fz_xrm_lookups++;
    if (MEM32(obj + 0x2C) != before) {
        uint32_t e = fz_res_entry(id);
        fz_xrm_misses += MEM32(obj + 0x2C) - before;
        fz_miss_by_status[e ? MEM8(e + 6) & 7 : 0]++;
        fz_id_seen[id] |= 2;
        fz_hold_drawn_texture(id, e);
    } else {
        uint32_t e = fz_res_entry(id);
        fz_hit_by_status[e ? MEM8(e + 6) & 7 : 0]++;
        fz_id_seen[id] |= 1;
    }
}

/* FZ_AGC_LOG=1: the title's car-audio level control, once a second.
 * sub_0001A570 (on g_Audio) sums the linear gains of the playing sounds
 * above a floor into g_Audio+0x1F4 (0x57560C) and counts them at +0x1F0
 * (0x575608); sub_0001E360 (on 0x575420, each audio frame from
 * Audio::RecalculateWorldAudio) moves gain 1 (+0x50, 0.5..1) down while
 * that sum is over the high mark (+0x60) and up while it is under the low
 * mark (+0x64), by the distance over the count, per frame; gain 2 (+0x54)
 * follows from the car count (0x57CD78). Their logs (+0x58, +0x5C) go to
 * each car's audio object (+0x88): gain 1 to the cars that pass the checks
 * at 0x15EBE (the player's, presumably), gain 2 to the rest. Printed: the
 * sum and count now, the gains and their logs, the marks, and the lowest
 * gain 1 / highest sum seen over the second. */
static long fz_agc_next;
static float fz_agc_g1_min = 2.0f, fz_agc_sum_max;

static float fz_memf(uint32_t va)
{
    uint32_t v = MEM32(va);
    float f;
    memcpy(&f, &v, 4);
    return f;
}

static int fz_agc_log = -1;
static void fz_agc_tick(long now)
{
    float g1, sum;
    if (fz_agc_log < 0)
    {
        const char *e = getenv("FZ_AGC_LOG");
        fz_agc_log = e && *e && *e != '0';
    }
    if (!fz_agc_log)
        return;
    g1 = fz_memf(0x575470u);
    sum = fz_memf(0x57560Cu);
    if (g1 < fz_agc_g1_min) fz_agc_g1_min = g1;
    if (sum > fz_agc_sum_max) fz_agc_sum_max = sum;
    if (now < fz_agc_next)
        return;
    fprintf(stderr, "[FZ-AGC] sum %.3f (max %.3f) of %u sounds; gain1 %.3f (min %.3f) log %d;"
                    " gain2 %.3f log %d; marks high %.3f low %.3f; +0x70 %.4f +0x74 %d;"
                    " cars %u fixed %u\n",
            sum, fz_agc_sum_max, MEM32(0x575608u), g1, fz_agc_g1_min, (int32_t)MEM32(0x575478u),
            fz_memf(0x575474u), (int32_t)MEM32(0x57547Cu), fz_memf(0x575480u),
            fz_memf(0x575484u), fz_memf(0x575490u), (int32_t)MEM32(0x575494u),
            MEM32(0x57CD78u), (unsigned)MEM8(0x57B4DDu));
    fz_agc_g1_min = 2.0f;
    fz_agc_sum_max = 0.0f;
    fz_agc_next = now + CLOCKS_PER_SEC;
}

/* The title's reads of track data start in sub_00110D20 (thiscall on a read
 * queue, called once or more a frame from sub_00110FC0): it sleeps for 0 ms,
 * then starts queued reads (sub_00110580) while fewer than +0x1C are on their
 * way and the time since it was called is under the budget at 0x59C414, in
 * cycles (335000, 0.46 ms on the console). An Athlon XP got through 0.6 reads
 * a call, 0.5 MB in 10 s where the track needs 7. One read a call is enough
 * to leave near ground and signs away, black (checked with 1 here). So the
 * number of reads is the limit: FZ_READS_PER_FRAME (16) a call, 0: the
 * title's time budget. */
static int fz_reads_max = -1;
static uint32_t fz_reads_left, fz_reads_started, fz_reads_stopped, fz_read_pumps;
static int fz_reads_in;

extern void sub_00110580_gen(void);
void sub_00110580(void)
{
    fz_reads_started++;
    if (fz_reads_in) {
        if (fz_reads_left)
            fz_reads_left--;
        if (!fz_reads_left) {
            MEM32(0x0059C414u) = 0;     /* the caller's loop ends at its next look */
            fz_reads_stopped++;
        }
    }
    sub_00110580_gen();
}

extern void sub_00110D20_gen(void);
void sub_00110D20(void)
{
    const uint32_t budget = MEM32(0x0059C414u), queue = g_ecx;

    if (fz_reads_max < 0) {
        const char *e = getenv("FZ_READS_PER_FRAME");
        fz_reads_max = e && *e ? atoi(e) : 16;
        fprintf(stderr, "[FZ-IO] reads a call: %d (0: the title's %u cycles); on their way at most %u, "
                        "a sleep every %u\n", fz_reads_max, budget, MEM32(queue + 0x1C), MEM32(0x0059C418u));
    }
    fz_read_pumps++;
    if (fz_reads_max <= 0 || fz_reads_in) {
        sub_00110D20_gen();
        return;
    }
    fz_reads_in = 1;
    fz_reads_left = (uint32_t)fz_reads_max;
    MEM32(0x0059C414u) = 0x7FFFFFFFu;
    sub_00110D20_gen();
    MEM32(0x0059C414u) = budget;
    fz_reads_in = 0;
}

/* The [FZ-XRM] 10 s line, from fz_frame_tick (it read the clock on every
 * texture lookup before, ~1100 a frame). */
static void fz_xrm_tick(long now)
{
    if (now < fz_xrm_next)
        return;
    if (fz_xrm_next) {
        fprintf(stderr, "[FZ-XRM] 10 s: %u texture lookups, %u not resident (small texture drawn); "
                        "resource heap %u of %u KB in use; largest reference count %u, "
                        "allocation failures %u; reads started %u in %u calls, %u stopped by their number\n",
                fz_xrm_lookups, fz_xrm_misses, MEM32(0x0058DC18u + 0x3C) >> 10,
                MEM32(0x0058DC18u + 0x38) >> 10, fz_max_refcount(), MEM32(0x0059BAA8u + 0x20),
                fz_reads_started, fz_read_pumps, fz_reads_stopped);
        if (fz_res_log())
            fz_xrm_report();
    }
    fz_xrm_next = now + 10 * CLOCKS_PER_SEC;
    fz_xrm_lookups = fz_xrm_misses = 0;
    fz_reads_started = fz_reads_stopped = fz_read_pumps = 0;
}

/* Zone streaming (Content::UpdateAllZoneChunkRefCounts, sub_001D54C0,
 * thiscall on the world; called from sub_001BA0F0 before the commit). The zone
 * table is at [[world+0x20]+0x20]: count at +0x10 (word), zones per row at
 * +0x12 (word), rows at [+4], 0x70 bytes each: words at +0x30 (zone wanted)
 * and +0x50 (zone's chunks referenced), indexed by column. A zone wanted and
 * not referenced gets its chunks' refcounts raised (sub_001D5170 /
 * sub_001D50D0); the reverse lowers them. The commit then loads full textures
 * for referenced chunks into the XRM heap.
 * Zones are numbered along the track (the title wants 3 consecutive ones,
 * 139-141 on the start line of a 143-zone track).
 * FZ_ZONES=auto (set by the launcher's "Track textures: full"): see below.
 * FZ_ZONES=<r>: r more zones each way. FZ_ZONES=all (experiment): every zone;
 * at 40 MB of heap the title then reports a damaged disc. FZ_ZONES=log:
 * wanted / referenced zones every 2 s (every 30 s in the other modes). */
static int fz_zones = -1, fz_zone_r;
/* FZ_ZONES=auto: the largest reference count when the window last grew. */
static uint32_t fz_zone_step_ref;
static long fz_zones_next;
#define FZ_ZONE_MINE 0x7F00u

/* Track object meshes. The world keeps a list of the objects around the car
 * ([world+0x20]+0x21C, 0x20 bytes each, count +0x220, mesh resource id word at
 * the record (entry +0) +0x10), and draws one only when its mesh is resident (sub_001E53A0). The
 * meshes are referenced by the zones that list them, and a zone can list an
 * object far from its own place along the track: measured 2026-11-14 on the
 * Nordschleife (Track textures: full, radius 176), half the visible objects
 * had no resident mesh, objects 25-200 m away appeared when a zone at the
 * window's edge took their mesh (count 1), trees and barriers "appearing out
 * of nothing". All meshes of the list are ~6 MB. With Track objects: high the
 * port holds one reference (Xrm_AcquireResource, as Zone_AddRefResource does)
 * on the mesh of every object in the list, released when it leaves the list,
 * while the heap has room. FZ_HOLD_MESHES=0 turns it off. */
static uint8_t fz_mesh_held[65536];
static uint16_t fz_mesh_mark[65536];
static uint16_t fz_mesh_list[65536];
static uint32_t fz_mesh_nlist, fz_mesh_acq, fz_mesh_rel;
static uint16_t fz_mesh_gen;
extern void sub_0010CC40(void);   /* Xrm_AcquireResource, thiscall (id, flags) */
extern void sub_0010D140(void);   /* XRM release, thiscall (id, flags) */

static void fz_xrm_ref(uint32_t id, int take)
{
    uint32_t a = g_eax, c = g_ecx, d = g_edx, b = g_ebx, s = g_esi, di = g_edi;
    uint32_t bp = g_ebp, sbp = g_seh_ebp, sp = g_esp;
    PUSH32(g_esp, take ? 3u : 2u);   /* the zones' flags when not streaming synchronously */
    PUSH32(g_esp, id);
    PUSH32(g_esp, 0u);                /* return address slot, popped by ret 8 */
    g_ecx = 0x0059BAA8u;
    if (take)
        sub_0010CC40();
    else
        sub_0010D140();
    g_esp = sp;
    g_eax = a; g_ecx = c; g_edx = d; g_ebx = b; g_esi = s; g_edi = di;
    g_ebp = bp; g_seh_ebp = sbp;
}

static int fz_hold_meshes = -1;
static void fz_hold_object_meshes(uint32_t world)
{
    static uint32_t last_rm, last_gen;
    uint32_t w = MEM32(world + 0x20), rm = MEM32(0x0059BB10u), objs, cnt, ids, k, j;
    uint32_t size = MEM32(0x0058DC18u + 0x38), used = MEM32(0x0058DC18u + 0x3C);
    if (fz_hold_meshes < 0) {
        const char *e = getenv("FZ_HOLD_MESHES"), *h = getenv("FZ_WORLD_LOD");
        fz_hold_meshes = e ? atoi(e) > 0 : (h && !_stricmp(h, "high"));
        fprintf(stderr, "[FZ-LOD] track object meshes held while near: %s\n", fz_hold_meshes ? "on" : "off");
    }
    /* switched off while the game runs: once more, as with an empty list */
    if ((!fz_hold_meshes && !fz_mesh_nlist) || !fz_guest_ptr_ok(w) || !fz_guest_ptr_ok(rm))
        return;
    if (rm != last_rm || last_gen != fz_track_gen) {
        /* another resource table, or a new one at the same address: our
         * references went with the old one */
        last_rm = rm;
        last_gen = fz_track_gen;
        memset(fz_mesh_held, 0, sizeof fz_mesh_held);
        fz_mesh_nlist = 0;
    }
    objs = MEM32(w + 0x21C);
    cnt = fz_hold_meshes ? MEM32(w + 0x220) : 0;
    ids = MEM16(rm + 0x1C);
    if (!fz_guest_ptr_ok(objs) || cnt > 65536u)
        return;
    if (++fz_mesh_gen == 0) {
        memset(fz_mesh_mark, 0, sizeof fz_mesh_mark);
        fz_mesh_gen = 1;
    }
    for (k = 0; k < cnt; k++) {
        uint32_t id = fz_entry_mesh(objs + k * 0x20u);
        if (id >= ids)
            continue;
        fz_mesh_mark[id] = fz_mesh_gen;
        if (!fz_mesh_held[id] && size > used && size - used > (8u << 20)) {
            fz_xrm_ref(id, 1);
            fz_mesh_held[id] = 1;
            fz_mesh_list[fz_mesh_nlist++] = (uint16_t)id;
            fz_mesh_acq++;
            used = MEM32(0x0058DC18u + 0x3C);
        }
    }
    for (j = 0; j < fz_mesh_nlist; ) {
        uint32_t id = fz_mesh_list[j];
        if (fz_mesh_mark[id] != fz_mesh_gen) {
            uint32_t e = MEM32(rm + 4) + id * 20u;
            /* never below zero: an unload-all (count 0) may have taken ours */
            if (id < ids && (MEM32(rm + 4) == fz_refs_tab ? fz_ref_get(id, e) : MEM8(e + 4)))
                fz_xrm_ref(id, 0);
            fz_mesh_held[id] = 0;
            fz_mesh_list[j] = fz_mesh_list[--fz_mesh_nlist];
            fz_mesh_rel++;
        } else
            j++;
    }
}
/* Where objects join the near list: an object (keyed by its position) that
 * was not in the list the call before is counted by its distance to the
 * camera (0x5DA2C0); the first 80 within 300 m are printed with their mesh
 * id and whether the mesh is resident. If the list itself grows late, trees
 * and barriers join it close to the car, which is a pop-in no mesh hold can
 * fix. Every 10 s: "[FZ-LOD] near list 10 s: joined ...". */
static uint32_t fz_nl_key[65536];
static uint16_t fz_nl_gen[65536];
static uint16_t fz_nl_now;
static uint32_t fz_nl_join[6], fz_nl_logged, fz_nl_calls;
static long fz_nl_next;

static void fz_near_list_joins(uint32_t world)
{
    uint32_t w = MEM32(world + 0x20), rm = MEM32(0x0059BB10u), objs, cnt, k;
    uint16_t prev;
    if (!fz_guest_ptr_ok(w) || !fz_guest_ptr_ok(rm))
        return;
    objs = MEM32(w + 0x21C);
    cnt = MEM32(w + 0x220);
    if (!fz_guest_ptr_ok(objs) || cnt > 65536u)
        return;
    prev = fz_nl_now;
    if (++fz_nl_now == 0) {
        memset(fz_nl_gen, 0, sizeof fz_nl_gen);
        fz_nl_now = 1;
        prev = 0;
    }
    fz_nl_calls++;
    for (k = 0; k < cnt; k++) {
        uint32_t o = objs + k * 0x20u;
        uint32_t key = MEM32(o + 4) * 2654435761u ^ MEM32(o + 8) * 2246822519u ^ MEM32(o + 0xC) * 3266489917u;
        uint32_t h = key >> 16, probe;
        int was = 0;
        if (!key)
            key = 1;
        for (probe = 0; probe < 64; probe++, h = (h + 1) & 0xFFFFu) {
            if (fz_nl_key[h] == key) {
                was = prev && fz_nl_gen[h] == prev;
                break;
            }
            if (!fz_nl_key[h] || (uint16_t)(fz_nl_now - fz_nl_gen[h]) > 2) {
                fz_nl_key[h] = key;
                break;
            }
        }
        fz_nl_gen[h] = fz_nl_now;
        if (!was && fz_nl_calls > 2) {
            float dx = MEMF(o + 4) - MEMF(0x005DA2C0u), dy = MEMF(o + 8) - MEMF(0x005DA2C4u);
            float dz = MEMF(o + 0xC) - MEMF(0x005DA2C8u), d = sqrtf(dx * dx + dy * dy + dz * dz);
            int b = d < 50.f ? 0 : d < 100.f ? 1 : d < 200.f ? 2 : d < 300.f ? 3 : d < 500.f ? 4 : 5;
            fz_nl_join[b]++;
            if (d < 300.f && fz_nl_logged < 80) {
                uint32_t id = fz_entry_mesh(o), res = 0;
                if (id < MEM16(rm + 0x1C))
                    res = (MEM8(MEM32(rm + 4) + id * 20u + 5) & 2u) != 0;
                fz_nl_logged++;
                fprintf(stderr, "[FZ-LOD] joined the near list at %.0f m: mesh %u (%s), list %u, frame %u\n",
                        (double)d, id, res ? "resident" : "not resident", cnt, fz_nl_calls);
            }
        }
    }
    if ((long)clock() >= fz_nl_next) {
        if (fz_nl_next)
            fprintf(stderr, "[FZ-LOD] near list 10 s: %u objects, joined %u / %u / %u / %u / %u / %u"
                            " (< 50 / 100 / 200 / 300 / 500 m / more)\n",
                    cnt, fz_nl_join[0], fz_nl_join[1], fz_nl_join[2], fz_nl_join[3], fz_nl_join[4],
                    fz_nl_join[5]);
        memset(fz_nl_join, 0, sizeof fz_nl_join);
        fz_nl_next = (long)clock() + 10 * CLOCKS_PER_SEC;
    }
}

/* The near list is a per-zone visible set. TrackObjects_RebuildNearList
 * (sub_001D63B0, per frame) maps the camera's place along the track to a zone
 * and, when the zone changes, refills the list with sub_001D4FD0(zone, array):
 * the zone table's row (zone / zones per row, 0x70 bytes) lists objects with a
 * mask of the zones they are visible from, and only those with the zone's bit
 * are taken. The array's capacity ([w+0x218]) is the largest single zone's
 * set (sub_001D57F0). Measured 2026-11-16 on the Nordschleife (about 145 m
 * per zone): every zone change added hundreds of objects 50-200 m away, which
 * is the trees, barriers and buildings popping in ahead of the car. With
 * Track objects: high the list holds the sets of the zones FZ_NEAR_ZONES
 * (default 50; zones are about 15 m, 1409 on the Nordschleife) either side as well, so an object is in the list a few zones
 * before the car's zone sees it. The capacity grows to match, through the
 * title's own allocator pair (0x5545D8 picks the aligned one). */
static int fz_near_zones = -1;
static uint32_t fz_near_cap;      /* the capacity this port gave the list */
static uint32_t fz_near_zone_max; /* the largest single zone set (the title's capacity) */
extern void sub_001D57F0_gen(void);
extern void sub_001D4FD0_gen(void);
extern void sub_00064510(void);   /* aligned allocate (size, alignment), cdecl */
extern void sub_000594D0(void);   /* allocate (size), cdecl */
extern void sub_00064530(void);   /* aligned free (ptr, alignment), cdecl */
extern void sub_00059560(void);   /* free (ptr), cdecl */

static int fz_near_zones_get(void)
{
    if (fz_near_zones < 0) {
        const char *e = getenv("FZ_NEAR_ZONES"), *h = getenv("FZ_WORLD_LOD");
        fz_near_zones = e ? atoi(e) : (h && !_stricmp(h, "high")) ? 50 : 0;
        if (fz_near_zones < 0)
            fz_near_zones = 0;
        if (fz_near_zones > 200)
            fz_near_zones = 200;
        fprintf(stderr, "[FZ-LOD] near list: the visible sets of %d zone(s) either side as well\n",
                fz_near_zones);
    }
    return fz_near_zones;
}

/* A cdecl guest call with up to two arguments; every register but eax kept. */
static uint32_t fz_guest_cdecl(void (*fn)(void), int nargs, uint32_t a0, uint32_t a1)
{
    uint32_t c = g_ecx, d = g_edx, b = g_ebx, s = g_esi, di = g_edi;
    uint32_t bp = g_ebp, sbp = g_seh_ebp, sp = g_esp, r;
    if (nargs > 1)
        PUSH32(g_esp, a1);
    PUSH32(g_esp, a0);
    PUSH32(g_esp, 0u);                /* return address slot */
    fn();
    r = g_eax;
    g_esp = sp;
    g_ecx = c; g_edx = d; g_ebx = b; g_esi = s; g_edi = di;
    g_ebp = bp; g_seh_ebp = sbp;
    return r;
}

/* TrackObjects_AllocNearList (thiscall on [world+0x20]). */
void sub_001D57F0(void)
{
    uint32_t w = g_ecx, cap, old, nw, aligned, k, ncap;
    sub_001D57F0_gen();
    fz_track_gen++;
    fz_near_gen++;
    k = (uint32_t)fz_near_zones_get();
    fz_near_cap = 0;                   /* this list has the title's capacity so far */
    if (!k || !fz_guest_ptr_ok(w))
        return;
    {
        uint32_t a = g_eax, c = g_ecx, d = g_edx;
        cap = MEM32(w + 0x218);
        old = MEM32(w + 0x21C);
        aligned = MEM8(0x005545D8u) != 0;
        if (!cap || cap > 65536u)
            return;
        /* the union of 2k+1 sets, at most 64 K objects (2 MB) */
        ncap = cap * (2 * k + 1) < 65536u ? cap * (2 * k + 1) : 65536u;
        if (ncap < cap * 2)
            return;
        nw = aligned ? fz_guest_cdecl(sub_00064510, 2, ncap * 0x20u, 4)
                     : fz_guest_cdecl(sub_000594D0, 1, ncap * 0x20u, 0);
        if (nw) {
            if (old) {
                if (aligned)
                    fz_guest_cdecl(sub_00064530, 2, old, 4);
                else
                    fz_guest_cdecl(sub_00059560, 1, old, 0);
            }
            MEM32(w + 0x21C) = nw;
            MEM32(w + 0x218) = ncap;
            fz_near_cap = ncap;
            fz_near_zone_max = cap;
            fprintf(stderr, "[FZ-LOD] near list capacity %u -> %u objects\n", cap, ncap);
        }
        g_eax = a; g_ecx = c; g_edx = d;
    }
}

/* TrackObjects_ZoneVisibleSet (thiscall on the zone table, args zone and
 * array, ret 8): the zone's set, then the sets of the zones either side,
 * each object once (an object is listed in every row it is visible from). */
void sub_001D4FD0(void)
{
    uint32_t tab = g_ecx, zone = MEM32(g_esp + 4), out = MEM32(g_esp + 8);
    uint32_t nz = MEM16(tab + 0x10), k = (uint32_t)fz_near_zones_get(), n, i, j, cap;
    uint32_t b = g_ebx, s = g_esi, di = g_edi, bp = g_ebp, sbp = g_seh_ebp;
    static uint32_t seen_key[65536];
    static uint16_t seen_gen[65536];
    static uint16_t gen;

    sub_001D4FD0_gen();
    fz_near_gen++;
    n = g_eax;
    cap = MEM32(tab - 0x20 + 0x218);  /* the table is at [world+0x20]+0x20 */
    /* only into a list this port enlarged (its capacity is ours) */
    if (!k || nz < 3 || zone >= nz || !fz_guest_ptr_ok(out) || !fz_near_cap || cap != fz_near_cap)
        return;
    if (++gen == 0) {
        memset(seen_gen, 0, sizeof seen_gen);
        gen = 1;
    }
    for (i = 0; i < n; i++) {
        uint32_t key = MEM32(out + i * 0x20u), h = (key * 2654435761u) >> 16;
        while (seen_gen[h] == gen && seen_key[h] != key)
            h = (h + 1) & 65535u;
        seen_gen[h] = gen;
        seen_key[h] = key;
    }
    for (i = 1; i <= 2 * k; i++) {   /* nearest zones first: +1, -1, +2, -2, ... */
        int z = (i & 1) ? (int)(i + 1) / 2 : -(int)(i / 2);
        uint32_t zz, sp = g_esp, got, m0 = n;
        zz = (uint32_t)((((int)zone + z) % (int)nz + (int)nz) % (int)nz);
        /* the set of zone zz, written after what the list holds; its size is
         * at most one zone's (the original capacity) */
        if (n + fz_near_zone_max > cap)
            break;
        PUSH32(g_esp, out + n * 0x20u);
        PUSH32(g_esp, zz);
        PUSH32(g_esp, 0u);
        g_ecx = tab;
        sub_001D4FD0_gen();
        got = g_eax;
        g_esp = sp;
        for (j = 0; j < got; j++) {
            uint32_t src = out + (m0 + j) * 0x20u, key = MEM32(src), h = (key * 2654435761u) >> 16;
            int dup = 0;
            while (seen_gen[h] == gen) {
                if (seen_key[h] == key) {
                    dup = 1;
                    break;
                }
                h = (h + 1) & 65535u;
            }
            if (dup)
                continue;
            seen_gen[h] = gen;
            seen_key[h] = key;
            if (src != out + n * 0x20u)
                memmove((void *)XBOX_PTR(out + n * 0x20u), (const void *)XBOX_PTR(src), 0x20);
            n++;
        }
    }
    g_eax = n;
    g_ebx = b; g_esi = s; g_edi = di; g_ebp = bp; g_seh_ebp = sbp;
}

/* Once a frame (first in sub_001D54C0): the clock the 10 s reports read, and
 * FZ_VIS_NATIVE=alt's switch of side every second with each side's fps. */
static uint32_t fz_frame_n;

static void fz_frame_tick(void)
{
    static long alt_next, alt_report;
    static uint32_t alt_frames, side_frames[2], side_secs[2];
    long now = (long)clock();

    fz_now = now;
    if (!fz_detail_read) {
        fz_detail_read = 1;
        fz_detail_config();
    }
    fz_frame_n++;
    if (fz_alt_any) {
        alt_frames++;
        if (now >= alt_next) {
            if (alt_next) {
                side_frames[fz_alt_side] += alt_frames;
                side_secs[fz_alt_side]++;
            }
            alt_frames = 0;
            fz_alt_side ^= 1;
            alt_next = now + CLOCKS_PER_SEC;
            if (now >= alt_report && side_secs[0] && side_secs[1]) {
                if (alt_report)
                    fprintf(stderr, "[FZ-ALT] 10 s: new code %.1f fps, old code %.1f fps\n",
                            (double)side_frames[1] / side_secs[1],
                            (double)side_frames[0] / side_secs[0]);
                memset(side_frames, 0, sizeof side_frames);
                memset(side_secs, 0, sizeof side_secs);
                alt_report = now + 10 * CLOCKS_PER_SEC;
            }
        }
    }
    if (now >= fz_wl_next)
        fz_wl_report(now);
    fz_xrm_tick(now);
    fz_agc_tick(now);
}

extern void sub_001D54C0_gen(void);
void sub_001D54C0(void)
{
    uint32_t world = g_ecx;
    uint32_t tab = MEM32(world + 0x20) + 0x20;
    uint32_t n = MEM16(tab + 0x10), cols = MEM16(tab + 0x12), rows = MEM32(tab + 4);
    uint32_t i, wanted = 0, refd = 0;
    static uint32_t mesh_gen = 0xFFFFFFFFu;

    fz_frame_tick();
    /* The list changes only on a refill; every 32nd frame as well, for a hold
     * the heap had no room for before. It ran every frame (3900 entries). */
    if (mesh_gen != fz_near_gen || !(fz_frame_n & 31u)) {
        mesh_gen = fz_near_gen;
        fz_hold_object_meshes(world);
        fz_drop_drawn_textures();
    }
    if (fz_lod_log > 0)               /* diagnosis: where objects join the list */
        fz_near_list_joins(world);
    {
        /* Track object meshes (objects at [world+0x20]+0x21C, 0x20 bytes,
         * count +0x220; mesh id: word at record +0x10): every 10 s, the distinct
         * meshes, their bytes, and how many are resident. */
        static long geo_next;
        static uint8_t geo_seen[65536];
        uint32_t w = MEM32(world + 0x20), rm = MEM32(0x0059BB10u);
        if (fz_res_log() && fz_now >= geo_next && fz_guest_ptr_ok(w) && fz_guest_ptr_ok(rm)) {
            uint32_t objs = MEM32(w + 0x21C), cnt = MEM32(w + 0x220), ids = MEM16(rm + 0x1C);
            uint32_t tabe = MEM32(rm + 4), k, nd = 0, nres = 0, bytes = 0, rbytes = 0;
            geo_next = (long)clock() + 10 * CLOCKS_PER_SEC;
            if (fz_guest_ptr_ok(objs) && cnt < 200000u) {
                memset(geo_seen, 0, sizeof geo_seen);
                for (k = 0; k < cnt; k++) {
                    uint32_t id = fz_entry_mesh(objs + k * 0x20u);
                    if (id >= ids || geo_seen[id])
                        continue;
                    geo_seen[id] = 1;
                    nd++;
                    bytes += MEM32(tabe + id * 20u + 0xC);
                    if (MEM8(tabe + id * 20u + 5) & 2u) {
                        nres++;
                        rbytes += MEM32(tabe + id * 20u + 0xC);
                    }
                }
                fprintf(stderr, "[FZ-LOD] track meshes: %u objects, %u distinct meshes (%u KB),"
                                " %u resident (%u KB); port holds %u (%u taken, %u released in 10 s)\n",
                        cnt, nd, bytes >> 10, nres, rbytes >> 10, fz_mesh_nlist, fz_mesh_acq,
                        fz_mesh_rel);
                fz_mesh_acq = fz_mesh_rel = 0;
            }
        }
    }
    if (fz_zones < 0) {
        const char *e = getenv("FZ_ZONES");
        fz_zones = !e ? 0 : !_stricmp(e, "all") ? 2 : !_stricmp(e, "log") ? 1 : 0;
        if (e && atoi(e) > 0) {
            fz_zones = 3;
            fz_zone_r = atoi(e);
        }
        if (e && !_stricmp(e, "auto"))
            fz_zones = 4;
    }
    if (fz_zones == 4 && n) {
        /* A new track (another zone table or count) starts again from radius
         * 0: the last track's radius can be far more than the new heap holds. */
        static uint32_t last_tab, last_n, last_gen;
        if (tab != last_tab || n != last_n || last_gen != fz_track_gen) {
            last_tab = tab;
            last_n = n;
            last_gen = fz_track_gen;
            fz_zone_r = 0;
            fz_zone_step_ref = 0;
        }
    }
    if (fz_zones == 4 && n) {
        /* FZ_ZONES=auto: the widest radius the resource heap holds. Grow by
         * four zones each way, the next frame once the last step's resources
         * are resident (pending: referenced, not loaded; the commit loads
         * them over a few frames), while more than 16 MB of the heap
         * (size at +0x38, in use at +0x3C of the heap object 0x58DC18) is
         * free, shrink by two when less than 6 MB is. A zone costs 0.2-0.3 MB,
         * so a step (2.5 MB at most) is well inside the margins, and the heap never runs out
         * (which the title reports as a damaged disc).
         * The second limit is the resources' reference count, raised once by
         * every wanted zone that lists the resource: the title keeps it in a
         * byte that wraps past 255 (textures turn small and unload), the port
         * in 16 bits (fz_refs, AddRef/Release/Set above). Grow only while the
         * largest count leaves room for a step, shrink when it nears the top
         * of the 16 bits; with the byte alone this held the window at about
         * 120 zones each way.
         * The pace: at one step per 0.5 s a new track reached its full window
         * (176 on the Nordschleife) only ~10 s into the race, and until then
         * cut-out trees in zones still outside it drew their 32x32 small
         * texture, mostly transparent under the alpha test: trees appearing
         * out of nothing near the car in the first seconds (user,
         * 2026-11-14). Step per frame, the window is full before the
         * countdown. Checked twice a second once it stops growing.
         * FZ_ZONES_SLOW=1 restores the old pace (diagnosis). */
        static long next;
        uint32_t size = MEM32(0x0058DC18u + 0x38), used = MEM32(0x0058DC18u + 0x3C);
        uint32_t free_b = size > used ? size - used : 0;
        if ((long)clock() >= next) {
            int r0 = fz_zone_r;
            uint32_t pend, pend_b;
            uint32_t maxref = fz_refcount_scan(&pend, &pend_b);
            static int slow = -1;      /* FZ_ZONES_SLOW=1: the old pace (a step per 0.5 s) */
            static long trace_end;
            if (slow < 0) {
                const char *w = getenv("FZ_ZONES_SLOW");
                slow = w && atoi(w) > 0;
            }
            if (!fz_zone_r)
                trace_end = (long)clock() + 60 * CLOCKS_PER_SEC;
            next = (long)clock() + CLOCKS_PER_SEC / 2;
            if ((long)clock() < trace_end && (fz_zone_r % 16 == 0 || pend))
                fprintf(stderr, "[FZ-ZONES] t radius %d: %u resources pending (%u KB), %u KB free\n",
                        fz_zone_r, pend, pend_b >> 10, free_b >> 10);
            /* Applied: the title has counted the last step's zones. While a
             * track or a replay loads it does not update the counts at all
             * (pending 0, the largest count stays at 2, the heap unchanged),
             * and without this test the window grew blind to radius 154 on
             * Pacific Shipyards; when the counts caught up the heap ran out
             * (1027 allocation failures) and the meshes that failed stayed
             * unloaded for the whole race: buildings and trees missing
             * (user, 2026-11-30). The largest count rises with every step
             * the title has counted (common resources are listed by nearly
             * every zone). */
            int applied = !fz_zone_r || maxref > fz_zone_step_ref;
            if (pend)
                next = (long)clock();   /* the last step still loading: grow once it is resident */
            else if (applied && free_b > (16u << 20) && maxref <= 65000u
                     && (uint32_t)fz_zone_r * 2u + 1u < n) {
                fz_zone_step_ref = maxref;
                fz_zone_r += 4;
                if (!slow)
                    next = (long)clock();   /* again next frame, until the window is full */
            }
            else if ((free_b < (6u << 20) || maxref >= 65400u) && fz_zone_r > 0) {
                fz_zone_r = fz_zone_r > 2 ? fz_zone_r - 2 : 0;
                fz_zone_step_ref = 0;   /* counted (it is what filled the heap): may grow again */
            }
            if (fz_zone_r != r0 && (fz_zone_r % 16 == 0 || fz_zone_r < r0))
                fprintf(stderr, "[FZ-ZONES] auto: radius %d of %u zones, %u KB of the resource heap free,"
                        " largest reference count %u\n", fz_zone_r, n, free_b >> 10, maxref);
        }
    }
    if (fz_zones == 2 && cols) {
        for (i = 0; i < n; i++) {
            uint32_t slot = (i / cols) * 0x38 + i % cols;
            if (!MEM16(rows + slot * 2 + 0x30))
                MEM16(rows + slot * 2 + 0x30) = 1;
        }
    }
    if (fz_zones >= 3 && cols) {
        /* FZ_ZONES=<r>: also want the r zones on either side (by index) of each
         * zone the title wants. Our marks carry the value FZ_ZONE_MINE, so a
         * zone the title sets (1) or clears (0) is told apart, and our marks
         * are withdrawn when the title's zones move on.
         * FZ_ZONES_HOLD=<n> (diagnosis): a zone joins within r and leaves only
         * beyond r + n, against edges that follow the title's zones back and
         * forth. Measured 2026-11-14 (Nordschleife, driving): the zones added
         * and dropped per 10 s match the zones the car passes with or without
         * it, so the title's zones do not step back; default 0. */
        static uint16_t dist[65536]; /* the count is a word; long tracks have over 1400 zones */
        static uint32_t fz_zone_adds, fz_zone_drops;
        static long fz_flap_next;
        static int hold = -1;        /* FZ_ZONES_HOLD=<n> (diagnosis, default 0) */
        uint32_t j, reach;
        if (hold < 0) {
            const char *h = getenv("FZ_ZONES_HOLD");
            hold = h ? atoi(h) : 0;
            if (hold < 0)
                hold = 0;
        }
        reach = (uint32_t)fz_zone_r + (uint32_t)hold;
        for (i = 0; i < n; i++)
            dist[i] = 0xFFFF;
        for (i = 0; i < n; i++) {
            uint32_t slot = (i / cols) * 0x38 + i % cols;
            uint16_t v = MEM16(rows + slot * 2 + 0x30);
            if (v && v != FZ_ZONE_MINE)
                for (j = 0; j <= 2u * reach && j < n; j++) {
                    uint32_t z = (i + n + j - reach % n) % n;
                    uint16_t d = (uint16_t)(j > reach ? j - reach : reach - j);
                    if (d < dist[z])
                        dist[z] = d;
                }
        }
        for (i = 0; i < n; i++) {
            uint32_t slot = (i / cols) * 0x38 + i % cols;
            uint16_t v = MEM16(rows + slot * 2 + 0x30);
            if (!v && dist[i] <= (uint32_t)fz_zone_r) {
                MEM16(rows + slot * 2 + 0x30) = FZ_ZONE_MINE;
                fz_zone_adds++;
            } else if (v == FZ_ZONE_MINE && dist[i] > reach) {
                MEM16(rows + slot * 2 + 0x30) = 0;
                fz_zone_drops++;
            }
        }
        if ((long)clock() >= fz_flap_next) {
            /* Zones the window added and dropped per 10 s: about the zones the
             * car passes when the edges only move forward. */
            if (fz_flap_next)
                fprintf(stderr, "[FZ-ZONES] 10 s: %u zones added, %u dropped (radius %d, kept to %u)\n",
                        fz_zone_adds, fz_zone_drops, fz_zone_r, reach);
            fz_flap_next = (long)clock() + 10 * CLOCKS_PER_SEC;
            fz_zone_adds = fz_zone_drops = 0;
        }
    }
    sub_001D54C0_gen();
    if (fz_zones && cols && (long)clock() >= fz_zones_next) {
        fz_zones_next = (long)clock() + (fz_zones == 1 ? 2 : 30) * CLOCKS_PER_SEC;
        char list[256];
        int len = 0;
        list[0] = 0;
        for (i = 0; i < n; i++) {
            uint32_t slot = (i / cols) * 0x38 + i % cols;
            int w = MEM16(rows + slot * 2 + 0x30) != 0;
            wanted += w;
            refd += MEM16(rows + slot * 2 + 0x50) != 0;
            if (w && len < (int)sizeof list - 8)
                len += snprintf(list + len, sizeof list - len, " %u", i);
        }
        fprintf(stderr, "[FZ-ZONES] %u zones (%u per row): %u wanted, %u referenced; wanted:%s\n",
                n, cols, wanted, refd, list);
    }
}

extern void sub_0030B7C0_gen(void);
void sub_0030B7C0(void)
{
    sub_0030B7C0_gen();
    fz_time_step_chosen("startup settings");
}

/* The audio thread's parameter interpolation (Time_SubstepStep, 0x0001A9F0,
 * on the audio object 0x575418). Each frame the main thread stores the last
 * frame's length at +0x1D8 (0x5755F0), restarts the frame timer at +0x1C8 and
 * sets new volume/pitch targets. The audio thread then moves every voice from
 * start to target, at most once per substep: the frame step divided by the
 * substep count at +0x1E0 (0x5755F8, 10). That step is the vblank step in
 * mode 0, 1/60 in mode 2 and 1/30 otherwise, so in the measured mode a
 * substep is 3.3 ms whatever the frame length.
 * With frames of 5 ms the thread may apply only in the last 2 ms of a frame;
 * it settles into a phase with the main thread where it rarely lands there,
 * and voices jump to their targets a few times a second (engine pitch heard
 * in steps, voices far off their volumes). Here, in mode 3 only, the substep
 * count is scaled so a substep is a tenth of the last frame, as it is at
 * 30 fps; never fewer than the title's 10. */
/* Car model level of detail. For each visible car the car setup
 * (sub_0003DE50) measures the car's size on screen (a fraction of the view,
 * scaled by viewport height / 480, so as on the console here) and passes it
 * to sub_001FA120 (thiscall on the car's model, one float argument), which
 * stores it at +0x878 and picks the level at +0x858 (sub_001F9FA0) by the
 * policy at +0x874: the player's car is fixed at level 1 (policies 1, 2, 6);
 * other cars (policy 3) take level 2 when large on screen and 3, then 4, as
 * they shrink, against per-level limits at +0x85C... Each mesh piece is drawn
 * only when its level equals +0x858 (sub_0021ABF0). At 480 lines the coarse
 * levels pass unnoticed; at PC resolutions a car visibly changes model as it
 * draws away or closes in. FZ_CAR_LOD=high (launcher "Car models: High
 * detail only") keeps every car at its finest level; FZ_LOD_SCALE=<f>
 * multiplies the size before the choice instead (8 keeps level 2 until a car
 * is a few pixels tall); neither is the console's choice. FZ_LOD_LOG=1
 * prints, every 2 s, each car's level, size and switches. */
static float fz_lod_scale = 1.0f;
static int fz_lod_read = -1;
static int fz_lod_log = -1;
static struct { uint32_t car, lod, switches, calls; float dmin, dmax; } fz_lod_cars[16];
static long fz_lod_next;

/* FZ_LOD_LOG also follows the per-car draw (sub_00223E40, thiscall, pass id
 * as the first argument): each car object's +0x858 level, how often it
 * changes, and the passes it is drawn in. */
static struct { uint32_t car, lod, switches, calls; } fz_draw_cars[32];
static long fz_draw_next;

/* FZ_LOD_LOG: per car, how often the visible-car setup (sub_0003DE50, which
 * measures the car's screen size and picks its level) runs, keyed by the
 * car's model object [ecx + 8]. */
static struct { uint32_t model, calls; } fz_setup_cars[32];

extern void sub_0003DE50_gen(void);
void sub_0003DE50(void)
{
    if (fz_lod_log > 0) {
        uint32_t model = MEM32(g_ecx + 8);
        int i;
        for (i = 0; i < 32; i++) {
            if (fz_setup_cars[i].model == 0)
                fz_setup_cars[i].model = model;
            if (fz_setup_cars[i].model == model) {
                fz_setup_cars[i].calls++;
                break;
            }
        }
    }
    sub_0003DE50_gen();
}

static uint32_t fz_setup_calls(uint32_t model)
{
    int i;
    for (i = 0; i < 32 && fz_setup_cars[i].model; i++)
        if (fz_setup_cars[i].model == model) {
            uint32_t n = fz_setup_cars[i].calls;
            fz_setup_cars[i].calls = 0;
            return n;
        }
    return 0;
}

extern void sub_00223E40_gen(void);
void sub_00223E40(void)
{
    uint32_t car = g_ecx;
    int i;

    if (fz_lod_log < 0) {
        const char *l = getenv("FZ_LOD_LOG");
        fz_lod_log = l && *l && *l != '0';
    }
    if (fz_lod_log > 0) {
        uint32_t lod = MEM32(car + 0x858);
        for (i = 0; i < 32; i++) {
            if (fz_draw_cars[i].car == 0) {
                fz_draw_cars[i].car = car;
                fz_draw_cars[i].lod = lod;
            }
            if (fz_draw_cars[i].car == car) {
                if (lod != fz_draw_cars[i].lod)
                    fz_draw_cars[i].switches++;
                fz_draw_cars[i].lod = lod;
                fz_draw_cars[i].calls++;
                break;
            }
        }
        if ((long)clock() >= fz_draw_next) {
            fz_draw_next = (long)clock() + 2 * CLOCKS_PER_SEC;
            for (i = 0; i < 32 && fz_draw_cars[i].car; i++) {
                uint32_t c = fz_draw_cars[i].car;
                if (!fz_draw_cars[i].calls)
                    continue;
                fprintf(stderr, "[FZ-LOD] draw %08X lod %u policy %u dist %.2f: %u switches"
                                " in %u draws, %u visible setups\n", c, MEM32(c + 0x858),
                        MEM32(c + 0x874), (double)*(volatile float *)XBOX_PTR(c + 0x878),
                        fz_draw_cars[i].switches, fz_draw_cars[i].calls, fz_setup_calls(c));
                fz_draw_cars[i].switches = fz_draw_cars[i].calls = 0;
            }
        }
    }
    sub_00223E40_gen();
}

extern void sub_001FA120_gen(void);
void sub_001FA120(void)
{
    uint32_t car = g_ecx;
    uint32_t bits = MEM32(g_esp + 4);
    float dist;
    int i;

    if (fz_lod_read < 0) {
        const char *e = getenv("FZ_LOD_SCALE");
        const char *h = getenv("FZ_CAR_LOD");
        const char *l = getenv("FZ_LOD_LOG");
        fz_lod_read = 1;
        /* "high": a size no limit exceeds keeps every car at its finest
         * level (2 for the other cars, the title's own best for them). */
        fz_lod_scale = h && !_stricmp(h, "high") ? 1e30f : 1.0f;
        if (e && *e && atof(e) > 0.0)
            fz_lod_scale = (float)atof(e);
        fz_lod_log = l && *l && *l != '0';
        fprintf(stderr, "[FZ-LOD] car models: size scale %g\n", (double)fz_lod_scale);
    }
    memcpy(&dist, &bits, sizeof dist);
    if (fz_lod_scale != 1.0f) {
        dist *= fz_lod_scale;
        memcpy(&bits, &dist, sizeof bits);
        MEM32(g_esp + 4) = bits;
    }
    sub_001FA120_gen();
    if (!fz_lod_log)
        return;
    for (i = 0; i < 16; i++) {
        if (fz_lod_cars[i].car == 0) {
            fz_lod_cars[i].car = car;
            fz_lod_cars[i].lod = MEM32(car + 0x858);
            fz_lod_cars[i].dmin = 1e30f;
        }
        if (fz_lod_cars[i].car == car) {
            uint32_t lod = MEM32(car + 0x858);
            if (lod != fz_lod_cars[i].lod)
                fz_lod_cars[i].switches++;
            fz_lod_cars[i].lod = lod;
            fz_lod_cars[i].calls++;
            if (dist < fz_lod_cars[i].dmin) fz_lod_cars[i].dmin = dist;
            if (dist > fz_lod_cars[i].dmax) fz_lod_cars[i].dmax = dist;
            break;
        }
    }
    if ((long)clock() >= fz_lod_next) {
        fz_lod_next = (long)clock() + 2 * CLOCKS_PER_SEC;
        for (i = 0; i < 16 && fz_lod_cars[i].car; i++) {
            uint32_t c = fz_lod_cars[i].car;
            float t[4];
            int k;
            for (k = 0; k < 4; k++) {
                uint32_t tb = MEM32(c + 0x85C + 4 * k);
                memcpy(&t[k], &tb, sizeof t[k]);
            }
            fprintf(stderr, "[FZ-LOD] car %08X policy %u lod %u (min %u max %u) limits"
                            " %.1f %.1f %.1f %.1f; dist %.1f..%.1f; %u switches in %u calls\n",
                    c, MEM32(c + 0x874), MEM32(c + 0x858), MEM32(c + 0x854),
                    MEM32(c + 0x850), t[0], t[1], t[2], t[3], fz_lod_cars[i].dmin,
                    fz_lod_cars[i].dmax, fz_lod_cars[i].switches, fz_lod_cars[i].calls);
            fz_lod_cars[i].switches = fz_lod_cars[i].calls = 0;
            fz_lod_cars[i].dmin = 1e30f;
            fz_lod_cars[i].dmax = 0.0f;
        }
    }
}

#define FZ_AUDIO_FRAME_LEN_VA 0x005755F0u

extern void sub_0001A9F0_gen(void);
void sub_0001A9F0(void)
{
    if (MEM32(FZ_TIME_STEP_MODE_VA) == 3) {
        uint32_t bits = MEM32(FZ_AUDIO_FRAME_LEN_VA);
        float frame;
        uint32_t n = 10;

        memcpy(&frame, &bits, sizeof frame);
        if (frame > 0.0f && frame < 1.0f / 30.0f) {
            /* substep = (1/30) / n = frame / 10 */
            float want = 1.0f / (3.0f * frame);
            n = want > 1000.0f ? 1000u : (uint32_t)(want + 0.5f);
            if (n < 10)
                n = 10;
        }
        MEM32(FZ_AUDIO_SUBSTEPS_VA) = n;
    }
    sub_0001A9F0_gen();
}

/* DeleteFiber(lpFiber), stdcall: the stack it frees runs no host fiber any
 * more. The fiber keeps StackBase at +4 and StackLimit at +8. */
extern void sub_00268B1D_gen(void);
void sub_00268B1D(void)
{
    uint32_t f = MEM32(g_esp + 4);

    recomp_fiber_release(MEM32(f + 8), MEM32(f + 4));
    sub_00268B1D_gen();
}

/* FZ_AUDIO_TRACE=1: count the calls along the streamed-audio path, from the
 * XDK WMA decoder through XACT's cue streaming to DirectSound's stream packets
 * and their completion, and print the counts once a second with the first
 * calls of each in full. Diagnosis only: off, each wrapper costs one test. */
#include <time.h>

enum { FZA_DEC_DECODE, FZA_DEC_DOWORK, FZA_DEC_READ, FZA_CUE_STREAMDATA,
       FZA_CUE_READY, FZA_CUE_SOURCE, FZA_STM_SUBMIT, FZA_STM_COMPLETE_PKT,
       FZA_STM_COMPLETE_SSL, FZA_STM_SERVICE, FZA_STM_EOS, FZA_STM_DISCONT,
       FZA_STM_FLUSH, FZA_XMO_COMPLETE, FZA_STM_COMPLETE_PKTS,
       FZA_DS_DOWORK, FZA_DEF_SVC_LOW, FZA_DEF_SVC_HIGH, FZA_DEF_SCHED_LOW,
       FZA_DEF_SCHED_HIGH, FZA_STM_COMPLETE_DEFERRED, FZA_EP_HANG, FZA_COUNT };
static const char *const fza_names[FZA_COUNT] = {
    "dec.Decode", "dec.DoWork", "dec.SubmitFileRead", "cue.StreamData",
    "cue.IsStreamReady", "cue.ProcessSource", "stm.SubmitPacket",
    "stm.CompletePacket", "stm.CompleteSsl", "stm.ServiceVoiceIrq",
    "stm.OnEndOfStream", "stm.Discontinuity", "stm.Flush",
    "xmo.CompletePacket", "stm.CompletePackets",
    "ds.DoWork", "def.ServiceLow", "def.ServiceHigh", "def.ScheduleLow",
    "def.ScheduleHigh", "stm.CompleteDeferredPackets", "ds.HandleEPHang" };
static unsigned fza_count[FZA_COUNT], fza_shown[FZA_COUNT];

static int fza_on(void)
{
    static int on = -1;
    if (on < 0) {
        const char *e = getenv("FZ_AUDIO_TRACE");
        on = e && *e && *e != '0';
    }
    return on;
}

static void fza_note(int id, uint32_t ecx_in, uint32_t ret, uint32_t a1, uint32_t a2)
{
    static clock_t next;
    clock_t now = clock();
    fza_count[id]++;
    if (fza_shown[id] < 40) {
        fza_shown[id]++;
        fprintf(stderr, "[FZA] t=%ld %s this=%08X args=%08X,%08X -> %08X\n",
                (long)(now * 1000 / CLOCKS_PER_SEC), fza_names[id], ecx_in, a1, a2, ret);
    }
    if (now >= next) {
        char line[512];
        int n = 0, i;
        for (i = 0; i < FZA_COUNT; i++)
            if (fza_count[i])
                n += snprintf(line + n, sizeof line - n, " %s=%u", fza_names[i], fza_count[i]);
        line[n] = 0;
        fprintf(stderr, "[FZA] per second:%s\n", line);
        memset(fza_count, 0, sizeof fza_count);
        next = now + CLOCKS_PER_SEC;
    }
}

extern void sub_00410E2D_gen(void);
void sub_00410E2D(void)
{
    uint32_t c, a1, a2;
    if (!fza_on()) { sub_00410E2D_gen(); return; }
    c = g_ecx; a1 = MEM32(g_esp + 4); a2 = MEM32(g_esp + 8);
    sub_00410E2D_gen();
    fza_note(FZA_DEC_DECODE, c, g_eax, a1, a2);
}

extern void sub_0041100B_gen(void);
void sub_0041100B(void)
{
    uint32_t c, a1, a2;
    if (!fza_on()) { sub_0041100B_gen(); return; }
    c = g_ecx; a1 = MEM32(g_esp + 4); a2 = MEM32(g_esp + 8);
    sub_0041100B_gen();
    fza_note(FZA_DEC_DOWORK, c, g_eax, a1, a2);
}

extern void sub_00410F57_gen(void);
void sub_00410F57(void)
{
    uint32_t c, a1, a2;
    if (!fza_on()) { sub_00410F57_gen(); return; }
    c = g_ecx; a1 = MEM32(g_esp + 4); a2 = MEM32(g_esp + 8);
    sub_00410F57_gen();
    fza_note(FZA_DEC_READ, c, g_eax, a1, a2);
}

extern void sub_00434337_gen(void);
void sub_00434337(void)
{
    uint32_t c, a1, a2;
    if (!fza_on()) { sub_00434337_gen(); return; }
    c = g_ecx; a1 = MEM32(g_esp + 4); a2 = MEM32(g_esp + 8);
    sub_00434337_gen();
    fza_note(FZA_CUE_STREAMDATA, c, g_eax, a1, a2);
}

extern void sub_004338E8_gen(void);
void sub_004338E8(void)
{
    uint32_t c, a1, a2;
    if (!fza_on()) { sub_004338E8_gen(); return; }
    c = g_ecx; a1 = MEM32(g_esp + 4); a2 = MEM32(g_esp + 8);
    sub_004338E8_gen();
    fza_note(FZA_CUE_READY, c, g_eax, a1, a2);
}

extern void sub_00432A2D_gen(void);
void sub_00432A2D(void)
{
    uint32_t c, a1, a2;
    if (!fza_on()) { sub_00432A2D_gen(); return; }
    c = g_ecx; a1 = MEM32(g_esp + 4); a2 = MEM32(g_esp + 8);
    sub_00432A2D_gen();
    fza_note(FZA_CUE_SOURCE, c, g_eax, a1, a2);
}

extern void sub_003F7C15_gen(void);
void sub_003F7C15(void)
{
    uint32_t c, a1, a2;
    if (!fza_on()) { sub_003F7C15_gen(); return; }
    c = g_ecx; a1 = MEM32(g_esp + 4); a2 = MEM32(g_esp + 8);
    sub_003F7C15_gen();
    fza_note(FZA_STM_SUBMIT, c, g_eax, a1, a2);
}

extern void sub_003F74BF_gen(void);
void sub_003F74BF(void)
{
    uint32_t c, a1, a2;
    if (!fza_on()) { sub_003F74BF_gen(); return; }
    c = g_ecx; a1 = MEM32(g_esp + 4); a2 = MEM32(g_esp + 8);
    sub_003F74BF_gen();
    fza_note(FZA_STM_COMPLETE_PKT, c, g_eax, a1, a2);
}

extern void sub_003F77AA_gen(void);
void sub_003F77AA(void)
{
    uint32_t c, a1, a2;
    if (!fza_on()) { sub_003F77AA_gen(); return; }
    c = g_ecx; a1 = MEM32(g_esp + 4); a2 = MEM32(g_esp + 8);
    sub_003F77AA_gen();
    fza_note(FZA_STM_COMPLETE_SSL, c, g_eax, a1, a2);
}

extern void sub_003F7A41_gen(void);
void sub_003F7A41(void)
{
    uint32_t c, a1, a2;
    if (!fza_on()) { sub_003F7A41_gen(); return; }
    c = g_ecx; a1 = MEM32(g_esp + 4); a2 = MEM32(g_esp + 8);
    sub_003F7A41_gen();
    fza_note(FZA_STM_SERVICE, c, g_eax, a1, a2);
}

extern void sub_003F725A_gen(void);
void sub_003F725A(void)
{
    uint32_t c, a1, a2;
    if (!fza_on()) { sub_003F725A_gen(); return; }
    c = g_ecx; a1 = MEM32(g_esp + 4); a2 = MEM32(g_esp + 8);
    sub_003F725A_gen();
    fza_note(FZA_STM_EOS, c, g_eax, a1, a2);
}

extern void sub_003F777D_gen(void);
void sub_003F777D(void)
{
    uint32_t c, a1, a2;
    if (!fza_on()) { sub_003F777D_gen(); return; }
    c = g_ecx; a1 = MEM32(g_esp + 4); a2 = MEM32(g_esp + 8);
    sub_003F777D_gen();
    fza_note(FZA_STM_DISCONT, c, g_eax, a1, a2);
}

extern void sub_003F786D_gen(void);
void sub_003F786D(void)
{
    uint32_t c, a1, a2;
    if (!fza_on()) { sub_003F786D_gen(); return; }
    c = g_ecx; a1 = MEM32(g_esp + 4); a2 = MEM32(g_esp + 8);
    sub_003F786D_gen();
    fza_note(FZA_STM_FLUSH, c, g_eax, a1, a2);
}

extern void sub_003F700F_gen(void);
void sub_003F700F(void)
{
    uint32_t c, a1, a2;
    if (!fza_on()) { sub_003F700F_gen(); return; }
    c = g_ecx; a1 = MEM32(g_esp + 4); a2 = MEM32(g_esp + 8);
    sub_003F700F_gen();
    fza_note(FZA_XMO_COMPLETE, c, g_eax, a1, a2);
}

extern void sub_003F76DF_gen(void);
void sub_003F76DF(void)
{
    uint32_t c, a1, a2;
    if (!fza_on()) { sub_003F76DF_gen(); return; }
    c = g_ecx; a1 = MEM32(g_esp + 4); a2 = MEM32(g_esp + 8);
    sub_003F76DF_gen();
    fza_note(FZA_STM_COMPLETE_PKTS, c, g_eax, a1, a2);
}

extern void sub_003F3065_gen(void);
void sub_003F3065(void)
{
    uint32_t c, a1, a2;
    if (fz_dsound_on()) { dsh_DirectSoundDoWork(); return; }
    if (!fza_on()) { sub_003F3065_gen(); return; }
    c = g_ecx; a1 = MEM32(g_esp + 4); a2 = MEM32(g_esp + 8);
    sub_003F3065_gen();
    fza_note(FZA_DS_DOWORK, c, g_eax, a1, a2);
}

extern void sub_003F6852_gen(void);
void sub_003F6852(void)
{
    uint32_t c, a1, a2;
    if (!fza_on()) { sub_003F6852_gen(); return; }
    c = g_ecx; a1 = MEM32(g_esp + 4); a2 = MEM32(g_esp + 8);
    sub_003F6852_gen();
    fza_note(FZA_DEF_SVC_LOW, c, g_eax, a1, a2);
}

extern void sub_003F67D0_gen(void);
void sub_003F67D0(void)
{
    uint32_t c, a1, a2;
    if (!fza_on()) { sub_003F67D0_gen(); return; }
    c = g_ecx; a1 = MEM32(g_esp + 4); a2 = MEM32(g_esp + 8);
    sub_003F67D0_gen();
    fza_note(FZA_DEF_SVC_HIGH, c, g_eax, a1, a2);
}

extern void sub_003F6749_gen(void);
void sub_003F6749(void)
{
    uint32_t c, a1, a2;
    if (!fza_on()) { sub_003F6749_gen(); return; }
    c = g_ecx; a1 = MEM32(g_esp + 4); a2 = MEM32(g_esp + 8);
    sub_003F6749_gen();
    fza_note(FZA_DEF_SCHED_LOW, c, g_eax, a1, a2);
}

extern void sub_003F6D81_gen(void);
void sub_003F6D81(void)
{
    uint32_t c, a1, a2;
    if (!fza_on()) { sub_003F6D81_gen(); return; }
    c = g_ecx; a1 = MEM32(g_esp + 4); a2 = MEM32(g_esp + 8);
    sub_003F6D81_gen();
    fza_note(FZA_DEF_SCHED_HIGH, c, g_eax, a1, a2);
}

extern void sub_003F7755_gen(void);
void sub_003F7755(void)
{
    uint32_t c, a1, a2;
    if (!fza_on()) { sub_003F7755_gen(); return; }
    c = g_ecx; a1 = MEM32(g_esp + 4); a2 = MEM32(g_esp + 8);
    sub_003F7755_gen();
    fza_note(FZA_STM_COMPLETE_DEFERRED, c, g_eax, a1, a2);
}

extern void sub_003F6612_gen(void);
void sub_003F6612(void)
{
    uint32_t c, a1, a2;
    if (!fza_on()) { sub_003F6612_gen(); return; }
    c = g_ecx; a1 = MEM32(g_esp + 4); a2 = MEM32(g_esp + 8);
    {
        static int shown;
        if (shown++ < 3)
            fprintf(stderr, "[FZA] EP P:0..7 = %08X %08X %08X %08X %08X %08X %08X %08X\n",
                    MEM32(0xFE85A000u), MEM32(0xFE85A004u), MEM32(0xFE85A008u),
                    MEM32(0xFE85A00Cu), MEM32(0xFE85A010u), MEM32(0xFE85A014u),
                    MEM32(0xFE85A018u), MEM32(0xFE85A01Cu));
    }
    sub_003F6612_gen();
    fza_note(FZA_EP_HANG, c, g_eax, a1, a2);
}

/* ── The title's SHA-1 block transform, native ───────────────
 *
 * sub_00287E40 (game code, cdecl) is a plain SHA-1 compression: its one
 * argument is a context with the five state words at +0, the 64-byte block
 * at +0x20 (big-endian words), and the count of bytes buffered at +0x1C,
 * which it clears. The track loader hashes what it loads with it, and lifted
 * it was the loader's hottest function (about 3.6 s of a menu-to-race run).
 * The same arithmetic in host code; the context ends up byte-identical, and
 * eax/ecx hold what the lifted epilogue leaves there (state words 4 and 1).
 *   FZ_SHA1_LIFTED=1  run the lifted body instead
 *   FZ_SHA1_CHECK=1   run both on the first 2000 blocks, report any difference */
extern void sub_00287E40_gen(void);

#define FZ_ROL(x, n) (((x) << (n)) | ((x) >> (32 - (n))))

static void fz_sha1_block(uint32_t st[5], const uint8_t *b)
{
    uint32_t w[80], a, bb, c, d, e, t;
    int i;

    for (i = 0; i < 16; i++)
        w[i] = (uint32_t)b[4 * i] << 24 | (uint32_t)b[4 * i + 1] << 16
             | (uint32_t)b[4 * i + 2] << 8 | b[4 * i + 3];
    for (i = 16; i < 80; i++)
        w[i] = FZ_ROL(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
    a = st[0]; bb = st[1]; c = st[2]; d = st[3]; e = st[4];
    for (i = 0; i < 80; i++) {
        uint32_t f, k;
        if (i < 20)      { f = (bb & c) | (~bb & d);           k = 0x5A827999u; }
        else if (i < 40) { f = bb ^ c ^ d;                     k = 0x6ED9EBA1u; }
        else if (i < 60) { f = (bb & c) | (bb & d) | (c & d);  k = 0x8F1BBCDCu; }
        else             { f = bb ^ c ^ d;                     k = 0xCA62C1D6u; }
        t = FZ_ROL(a, 5) + f + e + k + w[i];
        e = d; d = c; c = FZ_ROL(bb, 30); bb = a; a = t;
    }
    st[0] += a; st[1] += bb; st[2] += c; st[3] += d; st[4] += e;
}

static int fz_sha1_mode(void)      /* 0 native, 1 lifted, 2 check */
{
    static int mode = -1;
    if (mode < 0) {
        const char *l = getenv("FZ_SHA1_LIFTED"), *c = getenv("FZ_SHA1_CHECK");
        mode = (l && *l && *l != '0') ? 1 : (c && *c && *c != '0') ? 2 : 0;
    }
    return mode;
}

static void fz_sha1_native(uint32_t ctx)
{
    uint32_t st[5];
    uint8_t blk[64];
    int i;

    for (i = 0; i < 5; i++)
        st[i] = MEM32(ctx + 4 * i);
    for (i = 0; i < 64; i++)
        blk[i] = MEM8(ctx + 0x20 + i);
    fz_sha1_block(st, blk);
    for (i = 0; i < 5; i++)
        MEM32(ctx + 4 * i) = st[i];
    MEM32(ctx + 0x1C) = 0;
    g_eax = st[4];
    g_ecx = st[1];
}

void sub_00287E40(void)
{
    uint32_t ctx = MEM32(g_esp + 4);
    int mode = fz_sha1_mode();

    if (mode == 1) {
        sub_00287E40_gen();
        return;
    }
    if (mode == 2) {
        static int checked, differed;               /* a diagnostic: racy counts are fine */
        if (++checked <= 2000) {
            uint32_t before[24], lifted[24];
            int i, same = 1;
            for (i = 0; i < 24; i++)
                before[i] = MEM32(ctx + 4 * i);
            fz_sha1_native(ctx);
            for (i = 0; i < 24; i++) {
                lifted[i] = MEM32(ctx + 4 * i);     /* native result for now */
                MEM32(ctx + 4 * i) = before[i];
            }
            sub_00287E40_gen();                     /* pops the return address */
            for (i = 0; i < 24; i++)
                same &= MEM32(ctx + 4 * i) == lifted[i];
            if (!same && ++differed <= 5)
                fprintf(stderr, "[FZ] SHA-1: native and lifted differ at context 0x%08X\n", ctx);
            if (checked == 2000)
                fprintf(stderr, "[FZ] SHA-1: 2000 blocks checked, %d differed\n", differed);
            return;
        }
    }
    fz_sha1_native(ctx);
    g_esp += 4;                                     /* ret */
}

/* ── zlib's inflate_fast, native ─────────────────────────────
 *
 * sub_0025B3B0 is the inner decode loop of the zlib 1.2.1 the title links
 * (cdecl: strm, start). The title inflates car and track assets with it,
 * on the main thread in the menus (100+ ms frames when a car loads) and on
 * the loader thread in a track load (a quarter of its running time). This
 * is the same decoder over the same guest structures:
 *   z_stream:      next_in +0, avail_in +4, next_out +0xC, avail_out +0x10,
 *                  msg +0x18, state +0x1C
 *   inflate_state: mode +0 (TYPE 0xB, BAD 0x1B), wsize +0x20, whave +0x24,
 *                  write +0x28, window +0x2C, hold +0x30, bits +0x34,
 *                  lencode +0x44, distcode +0x48, lenbits +0x4C, distbits +0x50
 *   code entries:  op (byte 0), bits (byte 1), val (bytes 2-3)
 * and the three messages at the title's own strings.
 *
 * An altered version of zlib's inflate_fast (inffast.c), not the original:
 * Copyright (C) 1995-2003 Jean-loup Gailly and Mark Adler, zlib licence, full
 * text in NOTICE.
 *   FZ_INFLATE_LIFTED=1  run the lifted body instead
 *   FZ_INFLATE_CHECK=1   run both on the first 400 calls, report any difference */
extern void sub_0025B3B0_gen(void);

#define FZ_MSG_TOO_FAR   0x004CC230u    /* "invalid distance too far back" */
#define FZ_MSG_DIST      0x004CC250u    /* "invalid distance code" */
#define FZ_MSG_LITLEN    0x004CC268u    /* "invalid literal/length code" */

static void fz_inflate_fast(uint32_t strm, uint32_t start)
{
    uint8_t *m = (uint8_t *)(uintptr_t)g_xbox_mem_offset;     /* guest address 0 */
    uint32_t st = MEM32(strm + 0x1C);
    /* Guest addresses, one before the next byte (zlib's pre-increment form). */
    uint32_t in = MEM32(strm) - 1;
    uint32_t last = in + (MEM32(strm + 4) - 5);
    uint32_t out = MEM32(strm + 0xC) - 1;
    uint32_t avail_out = MEM32(strm + 0x10);
    uint32_t beg = out - (start - avail_out);
    uint32_t end = out + (avail_out - 257);
    uint32_t wsize = MEM32(st + 0x20), whave = MEM32(st + 0x24);
    uint32_t wr = MEM32(st + 0x28), window = MEM32(st + 0x2C);
    uint32_t hold = MEM32(st + 0x30), bits = MEM32(st + 0x34);
    uint32_t lcode = MEM32(st + 0x44), dcode = MEM32(st + 0x48);
    uint32_t lmask = (1u << MEM32(st + 0x4C)) - 1u;
    uint32_t dmask = (1u << MEM32(st + 0x50)) - 1u;
    uint32_t here, op, len, dist, from;

#define FZ_CODE(table, i) (*(const uint32_t *)(m + (uint32_t)((table) + 4u * (i))))
#define FZ_IN()           ((uint32_t)m[++in])
#define FZ_PUT(b)         (m[++out] = (uint8_t)(b))

    do {
        if (bits < 15) {
            hold += FZ_IN() << bits; bits += 8;
            hold += FZ_IN() << bits; bits += 8;
        }
        here = FZ_CODE(lcode, hold & lmask);
        for (;;) {                                  /* length/literal code */
            op = (here >> 8) & 0xFF;
            hold >>= op; bits -= op;
            op = here & 0xFF;
            if (op == 0) {                          /* literal */
                FZ_PUT(here >> 16);
                goto next;
            }
            if (op & 16)
                break;                              /* length base */
            if ((op & 64) == 0) {                   /* second-level table */
                here = FZ_CODE(lcode, (here >> 16) + (hold & ((1u << op) - 1u)));
                continue;
            }
            if (op & 32)                            /* end of block */
                MEM32(st) = 0xB;
            else {
                MEM32(strm + 0x18) = FZ_MSG_LITLEN;
                MEM32(st) = 0x1B;
            }
            goto done;
        }
        len = here >> 16;
        op &= 15;
        if (op) {
            if (bits < op) { hold += FZ_IN() << bits; bits += 8; }
            len += hold & ((1u << op) - 1u);
            hold >>= op; bits -= op;
        }
        if (bits < 15) {
            hold += FZ_IN() << bits; bits += 8;
            hold += FZ_IN() << bits; bits += 8;
        }
        here = FZ_CODE(dcode, hold & dmask);
        for (;;) {                                  /* distance code */
            op = (here >> 8) & 0xFF;
            hold >>= op; bits -= op;
            op = here & 0xFF;
            if (op & 16)
                break;
            if ((op & 64) == 0) {
                here = FZ_CODE(dcode, (here >> 16) + (hold & ((1u << op) - 1u)));
                continue;
            }
            MEM32(strm + 0x18) = FZ_MSG_DIST;
            MEM32(st) = 0x1B;
            goto done;
        }
        dist = here >> 16;
        op &= 15;
        if (bits < op) {
            hold += FZ_IN() << bits; bits += 8;
            if (bits < op) { hold += FZ_IN() << bits; bits += 8; }
        }
        dist += hold & ((1u << op) - 1u);
        hold >>= op; bits -= op;
        op = out - beg;                             /* bytes output so far */
        if (dist > op) {                            /* reaches into the window */
            op = dist - op;
            if (op > whave) {
                MEM32(strm + 0x18) = FZ_MSG_TOO_FAR;
                MEM32(st) = 0x1B;
                goto done;
            }
            from = window - 1;
            if (wr == 0) {
                from += wsize - op;
                if (op < len) {
                    len -= op;
                    do { FZ_PUT(m[++from]); } while (--op);
                    from = out - dist;
                }
            } else if (wr < op) {                   /* wraps around the window */
                from += wsize + wr - op;
                op -= wr;
                if (op < len) {
                    len -= op;
                    do { FZ_PUT(m[++from]); } while (--op);
                    from = window - 1;
                    if (wr < len) {
                        op = wr;
                        len -= op;
                        do { FZ_PUT(m[++from]); } while (--op);
                        from = out - dist;
                    }
                }
            } else {
                from += wr - op;
                if (op < len) {
                    len -= op;
                    do { FZ_PUT(m[++from]); } while (--op);
                    from = out - dist;
                }
            }
            while (len > 2) {
                FZ_PUT(m[++from]); FZ_PUT(m[++from]); FZ_PUT(m[++from]);
                len -= 3;
            }
            if (len) {
                FZ_PUT(m[++from]);
                if (len > 1)
                    FZ_PUT(m[++from]);
            }
        } else {                                    /* within this output */
            from = out - dist;
            do {
                FZ_PUT(m[++from]); FZ_PUT(m[++from]); FZ_PUT(m[++from]);
                len -= 3;
            } while (len > 2);
            if (len) {
                FZ_PUT(m[++from]);
                if (len > 1)
                    FZ_PUT(m[++from]);
            }
        }
    next: ;
    } while (in < last && out < end);

done:
    /* Hand back the whole bytes not used, as zlib does. */
    len = bits >> 3;
    in -= len;
    bits -= len << 3;
    hold &= (1u << bits) - 1u;
    MEM32(strm) = in + 1;
    MEM32(strm + 0xC) = out + 1;
    MEM32(strm + 4) = last - in + 5;
    MEM32(strm + 0x10) = end - out + 257;
    MEM32(st + 0x30) = hold;
    MEM32(st + 0x34) = bits;
#undef FZ_CODE
#undef FZ_IN
#undef FZ_PUT
}

static int fz_inflate_mode(void)    /* 0 native, 1 lifted, 2 check */
{
    static int mode = -1;
    if (mode < 0) {
        const char *l = getenv("FZ_INFLATE_LIFTED"), *c = getenv("FZ_INFLATE_CHECK");
        mode = (l && *l && *l != '0') ? 1 : (c && *c && *c != '0') ? 2 : 0;
    }
    return mode;
}

void sub_0025B3B0(void)
{
    uint32_t strm = MEM32(g_esp + 4), start = MEM32(g_esp + 8);
    int mode = fz_inflate_mode();

    if (mode == 1) {
        sub_0025B3B0_gen();
        return;
    }
    if (mode == 2) {
        static int checked, differed;               /* a diagnostic: racy counts are fine */
        if (++checked <= 400) {
            uint32_t st = MEM32(strm + 0x1C), s0[14], t0[22], s1[14], t1[22];
            uint32_t out0 = MEM32(strm + 0xC), n, i;
            uint8_t *nat;
            int same = 1;

            for (i = 0; i < 14; i++) s0[i] = MEM32(strm + 4 * i);
            for (i = 0; i < 22; i++) t0[i] = MEM32(st + 4 * i);
            fz_inflate_fast(strm, start);
            for (i = 0; i < 14; i++) s1[i] = MEM32(strm + 4 * i);
            for (i = 0; i < 22; i++) t1[i] = MEM32(st + 4 * i);
            n = s1[3] - out0;                       /* bytes written */
            nat = (uint8_t *)malloc(n ? n : 1);
            for (i = 0; nat && i < n; i++) nat[i] = MEM8(out0 + i);
            for (i = 0; i < 14; i++) MEM32(strm + 4 * i) = s0[i];
            for (i = 0; i < 22; i++) MEM32(st + 4 * i) = t0[i];
            sub_0025B3B0_gen();                     /* pops the return address */
            for (i = 0; i < 14; i++) same &= MEM32(strm + 4 * i) == s1[i];
            for (i = 0; i < 22; i++) same &= MEM32(st + 4 * i) == t1[i];
            for (i = 0; nat && same && i < n; i++) same &= MEM8(out0 + i) == nat[i];
            free(nat);
            if (!same && ++differed <= 5)
                fprintf(stderr, "[FZ] inflate_fast: native and lifted differ (stream 0x%08X, %u bytes)\n",
                        strm, n);
            if (checked == 400)
                fprintf(stderr, "[FZ] inflate_fast: 400 calls checked, %d differed\n", differed);
            return;
        }
    }
    fz_inflate_fast(strm, start);
    g_esp += 4;                                     /* ret */
}

/* ── zlib's adler32, native ──────────────────────────────────
 *
 * sub_0025AF80 is adler32(adler, buf, len) of the same zlib (cdecl, result
 * in eax): inflate runs every byte it writes through it, a third as long
 * as inflate_fast itself. Chunked and reduced exactly as zlib 1.2.1 does
 * (5552 bytes between reductions, a null buffer gives 1), so even an
 * out-of-range starting value comes out the same.
 *   FZ_ADLER_LIFTED=1  run the lifted body instead
 *   FZ_ADLER_CHECK=1   run both on the first 2000 calls, report any difference */
extern void sub_0025AF80_gen(void);

static uint32_t fz_adler32(uint32_t adler, uint32_t buf, uint32_t len)
{
    const uint8_t *p = (const uint8_t *)(uintptr_t)g_xbox_mem_offset + buf;
    uint32_t s1 = adler & 0xFFFF, s2 = adler >> 16;

    if (buf == 0)
        return 1;
    while (len) {
        uint32_t k = len < 5552 ? len : 5552;
        len -= k;
        while (k--) {
            s1 += *p++;
            s2 += s1;
        }
        s1 %= 65521;
        s2 %= 65521;
    }
    return s2 << 16 | s1;
}

static int fz_adler_mode(void)      /* 0 native, 1 lifted, 2 check */
{
    static int mode = -1;
    if (mode < 0) {
        const char *l = getenv("FZ_ADLER_LIFTED"), *c = getenv("FZ_ADLER_CHECK");
        mode = (l && *l && *l != '0') ? 1 : (c && *c && *c != '0') ? 2 : 0;
    }
    return mode;
}

void sub_0025AF80(void)
{
    uint32_t adler = MEM32(g_esp + 4), buf = MEM32(g_esp + 8), len = MEM32(g_esp + 12);
    int mode = fz_adler_mode();

    if (mode == 1) {
        sub_0025AF80_gen();
        return;
    }
    if (mode == 2) {
        static int checked, differed;               /* a diagnostic: racy counts are fine */
        if (++checked <= 2000) {
            uint32_t native = fz_adler32(adler, buf, len);
            sub_0025AF80_gen();                     /* pops the return address */
            if (g_eax != native && ++differed <= 5)
                fprintf(stderr, "[FZ] adler32: native %08X, lifted %08X (%u bytes)\n",
                        native, g_eax, len);
            if (checked == 2000)
                fprintf(stderr, "[FZ] adler32: 2000 calls checked, %d differed\n", differed);
            return;
        }
    }
    g_eax = fz_adler32(adler, buf, len);
    g_esp += 4;                                     /* ret */
}

/* ── The title's SHA-1 input, native ─────────────────────────
 *
 * sub_002885B0 (cdecl: ctx, message, length; result in eax) feeds bytes to
 * Sha1_Transform the RFC 3174 way, one at a time: the context counts bits
 * at +0x14 (low) and +0x18 (high), the bytes buffered at +0x1C, keeps the
 * block at +0x20, a "computed" byte at +0x60 and a "corrupted" status at
 * +0x64. Lifted, that byte loop cost the track loader twice what the
 * native transform did. The same in host code, a block's worth at a time:
 * the context ends up byte-identical. FZ_SHA1_LIFTED and FZ_SHA1_CHECK
 * cover it with the transform. */
extern void sub_002885B0_gen(void);

static uint32_t fz_sha1_input(uint32_t ctx, uint32_t msg, uint32_t len)
{
    uint8_t *m = (uint8_t *)(uintptr_t)g_xbox_mem_offset;

    if (len == 0)
        return 0;                                   /* success */
    if (msg == 0)
        return 1;                                   /* null */
    if (MEM8(ctx + 0x60)) {
        MEM32(ctx + 0x64) = 3;                      /* state error */
        return 3;
    }
    if (MEM32(ctx + 0x64))
        return MEM32(ctx + 0x64);
    while (len) {
        uint32_t idx = MEM32(ctx + 0x1C), lo = MEM32(ctx + 0x14), hi = MEM32(ctx + 0x18);
        uint32_t n = 64 - idx < len ? 64 - idx : len;

        if (hi == 0xFFFFFFFFu) {
            /* The length is about to overflow: byte by byte, as the
             * lifted loop, which stops once it is marked corrupted. */
            do {
                if (MEM32(ctx + 0x64))
                    break;
                m[(uint32_t)(ctx + 0x20 + MEM32(ctx + 0x1C))] = m[msg++];
                MEM32(ctx + 0x1C) += 1;
                MEM32(ctx + 0x14) += 8;
                if (MEM32(ctx + 0x14) == 0) {
                    MEM32(ctx + 0x18) += 1;
                    if (MEM32(ctx + 0x18) == 0)
                        MEM32(ctx + 0x64) = 2;      /* input too long */
                }
                if (MEM32(ctx + 0x1C) == 64)
                    fz_sha1_native(ctx);
            } while (--len);
            return 0;
        }
        memcpy(m + (uint32_t)(ctx + 0x20 + idx), m + msg, n);
        MEM32(ctx + 0x14) = lo + 8 * n;
        if (lo + 8 * n < lo)
            MEM32(ctx + 0x18) = hi + 1;
        MEM32(ctx + 0x1C) = idx + n;
        msg += n;
        len -= n;
        if (idx + n == 64)
            fz_sha1_native(ctx);                    /* clears +0x1C */
    }
    return 0;
}

void sub_002885B0(void)
{
    uint32_t ctx = MEM32(g_esp + 4), msg = MEM32(g_esp + 8), len = MEM32(g_esp + 12);
    int mode = fz_sha1_mode();

    if (mode == 1) {
        sub_002885B0_gen();
        return;
    }
    if (mode == 2) {
        static int checked, differed;               /* a diagnostic: racy counts are fine */
        if (++checked <= 2000) {
            uint32_t before[26], native[26], ret, i;
            int same = 1;
            for (i = 0; i < 26; i++) before[i] = MEM32(ctx + 4 * i);
            ret = fz_sha1_input(ctx, msg, len);
            for (i = 0; i < 26; i++) {
                native[i] = MEM32(ctx + 4 * i);
                MEM32(ctx + 4 * i) = before[i];
            }
            sub_002885B0_gen();                     /* pops the return address */
            for (i = 0; i < 26; i++) same &= MEM32(ctx + 4 * i) == native[i];
            same &= g_eax == ret;
            if (!same && ++differed <= 5)
                fprintf(stderr, "[FZ] SHA-1 input: native and lifted differ (%u bytes)\n", len);
            if (checked == 2000)
                fprintf(stderr, "[FZ] SHA-1 input: 2000 calls checked, %d differed\n", differed);
            return;
        }
    }
    g_eax = fz_sha1_input(ctx, msg, len);
    g_esp += 4;                                     /* ret */
}

/* Input tape: record what the title reads from the controller, and play it
 * back, so a drive can be repeated exactly (diagnosis of what the player
 * saw, e.g. pop-in, without asking for another drive).
 *
 * XInputGetState (0x0047E7E0, XDK, stdcall: device handle, XINPUT_STATE *)
 * fills +0 packet number, +4 wButtons, +6 eight analog buttons, +14 LX, LY,
 * RX, RY (signed 16-bit). The title reads the pad once per frame, so the
 * number of reads of the first pad (counted from boot) is the tape's clock:
 * a replay paced by it waits with the title through a slow load or a shader
 * compile, where a replay paced by milliseconds pressed on the wrong screen.
 *  - F1 (game window focused) starts a recording, F1 again stops it. The
 *    tape goes to FZ_INPUT_TAPE_DIR, else <RECOMP_INCIDENT_DIR>\..\tapes,
 *    else .\tapes, as tape-<date>-<time>.txt. Header "# start_read <n>" (the
 *    read count at F1), then one line per change of the state:
 *    "<ms> <read> <buttons> <8 analog> <LX LY RX RY>", read relative to
 *    start_read. A sound marks start and stop.
 *  - FZ_INPUT_REPLAY=<tape> plays a tape over that pad's state, from the same
 *    read count as the recording began (start_read), so a tape recorded from
 *    boot replays from boot on its own. FZ_INPUT_REPLAY_GO=1 starts at once
 *    instead; a v1 tape (no read counts) waits for <tape>.go and is paced in
 *    milliseconds. After the last line the pad is live again. */
extern int fz_host_f1_pressed(void);
extern double fz_host_ms(void);
extern void fz_host_chime(int start);
extern void fz_host_stamp(char *out, int n);
extern void fz_host_mkdir(const char *path);
extern int fz_host_copy_tree(const char *src, const char *dst);

typedef struct { double t; uint32_t read; uint16_t buttons; uint8_t ana[8]; int16_t ax[4]; } FzTapeStep;

static FILE *fz_tape_out, *fz_steps_out;
static float *fz_steps;                 /* replay: the recorded frame steps */
static uint32_t fz_steps_n, fz_steps_i;
static uint32_t *fz_steps_rd;            /* replay: the pad read of each step */
static int fz_steps_on;                 /* replay: steps from the tape are in use */
static double fz_tape_t0;
static uint32_t fz_tape_read0;
static uint8_t fz_tape_last[18];
static uint32_t fz_pad_handle, fz_pad_reads;     /* the first pad that answered; its reads */
static FzTapeStep *fz_replay;
static uint32_t fz_replay_n, fz_replay_i, fz_replay_pkt, fz_replay_start = 0xFFFFFFFFu;
static uint32_t fz_replay_read0;
static int fz_replay_v2;
static int fz_replay_state = -1;        /* -1 not loaded, 0 off, 1 armed, 2 playing, 3 done */
static double fz_replay_t0, fz_replay_go_check;

static void fz_tape_start(void)
{
    char dir[600], path[700], stamp[32];
    const char *d = getenv("FZ_INPUT_TAPE_DIR"), *inc = getenv("RECOMP_INCIDENT_DIR");
    if (d && *d)
        snprintf(dir, sizeof dir, "%s", d);
    else if (inc && *inc)
        snprintf(dir, sizeof dir, "%s\\..\\tapes", inc);
    else
        snprintf(dir, sizeof dir, "tapes");
    fz_host_mkdir(dir);
    fz_host_stamp(stamp, sizeof stamp);
    snprintf(path, sizeof path, "%s\\tape-%s.txt", dir, stamp);
    fz_tape_out = fopen(path, "w");
    if (!fz_tape_out) {
        fprintf(stderr, "[FZ-TAPE] cannot write %s\n", path);
        return;
    }
    fz_tape_t0 = fz_host_ms();
    fz_tape_read0 = fz_pad_reads;
    fprintf(fz_tape_out, "# input tape v2: ms read buttons a0..a7 lx ly rx ry (one line per change)\n");
    fprintf(fz_tape_out, "# start_read %u\n", fz_tape_read0);
    {
        /* The save as it is now: the menus remember the last car and track,
         * so a replay must start from this save to press its way to the same
         * choices. */
        const char *sv = getenv("RECOMP_SAVE_DIR");
        if (sv && *sv) {
            char saves[720];
            int files;
            snprintf(saves, sizeof saves, "%s\\tape-%s-saves", dir, stamp);
            files = fz_host_copy_tree(sv, saves);
            fprintf(fz_tape_out, "# saves tape-%s-saves (%d files)\n", stamp, files);
            fprintf(stderr, "[FZ-TAPE] save copied to %s (%d files)\n", saves, files);
        }
    }
    {
        /* The frame step the title used each frame (Time_MeasuredStep as read
         * by Time_SelectFrameStep), one per line: physics replays exactly
         * only with the same steps. */
        char steps[720];
        snprintf(steps, sizeof steps, "%s\\tape-%s-steps.txt", dir, stamp);
        fz_steps_out = fopen(steps, "w");
        fprintf(fz_tape_out, "# steps tape-%s-steps.txt\n", stamp);
    }
    fflush(fz_tape_out);
    memset(fz_tape_last, 0xFF, sizeof fz_tape_last);
    fz_host_chime(1);
    fprintf(stderr, "[FZ-TAPE] recording to %s (pad read %u since boot)\n", path, fz_tape_read0);
}

static void fz_tape_stop(void)
{
    fprintf(fz_tape_out, "%.1f %u end\n", fz_host_ms() - fz_tape_t0, fz_pad_reads - fz_tape_read0);
    fclose(fz_tape_out);
    fz_tape_out = NULL;
    if (fz_steps_out) {
        fclose(fz_steps_out);
        fz_steps_out = NULL;
    }
    fz_host_chime(0);
    fprintf(stderr, "[FZ-TAPE] recording stopped after %.1f s, %u reads\n",
            (fz_host_ms() - fz_tape_t0) / 1000.0, fz_pad_reads - fz_tape_read0);
}

static void fz_replay_load(void)
{
    const char *p = getenv("FZ_INPUT_REPLAY"), *go = getenv("FZ_INPUT_REPLAY_GO");
    FILE *f;
    char line[256];
    uint32_t cap = 0;
    fz_replay_state = 0;
    if (!p || !*p || !(f = fopen(p, "r")))
        return;
    while (fgets(line, sizeof line, f)) {
        FzTapeStep s;
        unsigned b, a[8], rd = 0;
        int x[4], got;
        if (line[0] == '#') {
            if (!strncmp(line, "# input tape v2", 15))
                fz_replay_v2 = 1;
            sscanf(line, "# start_read %u", &fz_replay_start);
            if (!strncmp(line, "# steps ", 8)) {
                char name[256], full[800];
                const char *slash = strrchr(p, '\\'), *fwd = strrchr(p, '/');
                size_t dl;
                FILE *sf;
                if (!slash || (fwd && fwd > slash))
                    slash = fwd;
                dl = slash ? (size_t)(slash - p + 1) : 0;
                if (sscanf(line + 8, "%255s", name) == 1) {
                    snprintf(full, sizeof full, "%.*s%s", (int)dl, p, name);
                    if ((sf = fopen(full, "r")) != NULL) {
                        uint32_t scap = 0, sr;
                        float v;
                        char sl[96];
                        /* "<pad read> <step>" (a step only at the pad read it
                         * was recorded at); a lone "<step>" is an older tape,
                         * played one per frame. */
                        while (fgets(sl, sizeof sl, sf)) {
                            int nf = sscanf(sl, "%u %f", &sr, &v);
                            if (nf == 1) {
                                v = (float)atof(sl);
                                sr = 0xFFFFFFFFu;
                            } else if (nf != 2)
                                continue;
                            if (fz_steps_n == scap) {
                                scap = scap ? scap * 2 : 16384;
                                fz_steps = (float *)realloc(fz_steps, scap * sizeof *fz_steps);
                                fz_steps_rd = (uint32_t *)realloc(fz_steps_rd, scap * sizeof *fz_steps_rd);
                                if (!fz_steps || !fz_steps_rd) {
                                    fz_steps_n = 0;
                                    break;
                                }
                            }
                            fz_steps_rd[fz_steps_n] = sr;
                            fz_steps[fz_steps_n++] = v;
                        }
                        fclose(sf);
                        fprintf(stderr, "[FZ-TAPE] %u frame steps from %s\n", fz_steps_n, full);
                    }
                }
            }
            continue;
        }
        if (fz_replay_v2)
            got = sscanf(line, "%lf %u %x %x %x %x %x %x %x %x %x %d %d %d %d", &s.t, &rd, &b, &a[0],
                         &a[1], &a[2], &a[3], &a[4], &a[5], &a[6], &a[7], &x[0], &x[1], &x[2], &x[3]) - 1;
        else
            got = sscanf(line, "%lf %x %x %x %x %x %x %x %x %x %d %d %d %d", &s.t, &b, &a[0], &a[1],
                         &a[2], &a[3], &a[4], &a[5], &a[6], &a[7], &x[0], &x[1], &x[2], &x[3]);
        if (got != 14)
            continue;
        s.read = rd;
        s.buttons = (uint16_t)b;
        for (b = 0; b < 8; b++)
            s.ana[b] = (uint8_t)a[b];
        for (b = 0; b < 4; b++)
            s.ax[b] = (int16_t)x[b];
        if (fz_replay_n == cap) {
            cap = cap ? cap * 2 : 4096;
            fz_replay = (FzTapeStep *)realloc(fz_replay, cap * sizeof *fz_replay);
            if (!fz_replay)
                break;
        }
        fz_replay[fz_replay_n++] = s;
    }
    fclose(f);
    if (fz_replay_n) {
        fz_replay_state = go && atoi(go) > 0 ? 2 : 1;
        fz_replay_t0 = fz_host_ms();
        fz_replay_read0 = fz_pad_reads;
        fprintf(stderr, "[FZ-TAPE] replay of %s: %u steps, %.1f s, %s\n", p, fz_replay_n,
                fz_replay[fz_replay_n - 1].t / 1000.0,
                fz_replay_state == 2 ? "playing" : fz_replay_v2 && fz_replay_start != 0xFFFFFFFFu
                ? "from the recorded pad read" : "waiting for .go");
    }
}

extern void sub_0047E7E0_gen(void);
extern int xbox_InputLatchRead(void *gamepad);     /* src/input/input_latch.h */

int fz_tape_playing(void) { return fz_replay_state == 2; }

/* A held button counts again when the time since the last press (the timer at
 * 0x591D10) has passed the menu's repeat time. The timer is real time, so a
 * frame that hung for 300 ms with a button down gave a second press nobody
 * made. The repeat sees no more than FZ_REPEAT_GAP_MS of such a gap: the rest
 * is put onto the timer's start. FZ_REPEAT_REALTIME=1: as the title has it. */
#define FZ_PRESS_TIMER   0x00591D10u
#define FZ_REPEAT_GAP_MS 70.0
#define FZ_TICKS_PER_MS  733000.0       /* Time_MeasuredStep's 1.364256e-9 s a tick */
static void fz_repeat_gap(void)
{
    static double last;
    static int realtime = -1;
    double now = fz_host_ms(), gap = now - last;
    if (realtime < 0) {
        const char *v = getenv("FZ_REPEAT_REALTIME");
        realtime = v && *v == '1';
    }
    if (last != 0.0 && gap > FZ_REPEAT_GAP_MS && !realtime) {
        uint64_t start = MEM32(FZ_PRESS_TIMER) | (uint64_t)MEM32(FZ_PRESS_TIMER + 4) << 32;
        uint64_t tsc = xbox_ReadTimeStampCounter();
        start += (uint64_t)((gap - FZ_REPEAT_GAP_MS) * FZ_TICKS_PER_MS);
        if (start > tsc)                /* restarted inside the gap */
            start = tsc;
        MEM32(FZ_PRESS_TIMER) = (uint32_t)start;
        MEM32(FZ_PRESS_TIMER + 4) = (uint32_t)(start >> 32);
    }
    last = now;
}
/* A tape that plays (FZ_INPUT_REPLAY) in place of the pad. */
static void fz_replay_pad(uint32_t st)
{
    const double now = fz_host_ms();

    if (fz_replay_state == 1) {
        int start = 0;
        if (fz_replay_v2 && fz_replay_start != 0xFFFFFFFFu) {
            start = fz_pad_reads >= fz_replay_start;
        } else if (now >= fz_replay_go_check) {
            char go[700];
            FILE *f;
            fz_replay_go_check = now + 100.0;
            snprintf(go, sizeof go, "%s.go", getenv("FZ_INPUT_REPLAY"));
            if ((f = fopen(go, "r")) != NULL) {
                fclose(f);
                start = 1;
            }
        }
        if (start) {
            fz_replay_state = 2;
            fz_replay_t0 = now;
            fz_replay_read0 = fz_pad_reads;
            fz_replay_i = 0;
            fz_steps_i = 0;
            fz_steps_on = fz_steps_n > 0;
            fprintf(stderr, "[FZ-TAPE] replay started at pad read %u\n", fz_pad_reads);
        }
    }
    if (fz_replay_state == 2) {
        double t = now - fz_replay_t0;
        uint32_t r = fz_pad_reads - fz_replay_read0;
        const FzTapeStep *s;
        uint32_t k, i0 = fz_replay_i;
        if (fz_replay_v2)
            while (fz_replay_i + 1 < fz_replay_n && fz_replay[fz_replay_i + 1].read <= r)
                fz_replay_i++;
        else
            while (fz_replay_i + 1 < fz_replay_n && fz_replay[fz_replay_i + 1].t <= t)
                fz_replay_i++;
        if (fz_replay_v2 ? r > fz_replay[fz_replay_n - 1].read : t > fz_replay[fz_replay_n - 1].t) {
            fz_replay_state = 3;
            fprintf(stderr, "[FZ-TAPE] replay done after %.1f s, %u reads\n", t / 1000.0, r);
            return;
        }
        s = &fz_replay[fz_replay_i];
        if (fz_replay_i != i0 || !fz_replay_pkt)
            fz_replay_pkt++;
        MEM32(st) = MEM32(st) + fz_replay_pkt;
        MEM16(st + 4) = s->buttons;
        for (k = 0; k < 8; k++)
            MEM8(st + 6 + k) = s->ana[k];
        for (k = 0; k < 4; k++)
            MEM16(st + 14 + 2 * k) = (uint16_t)s->ax[k];
    }
}

/* The pad as the title gets it, onto the tape that is being recorded (F1): a
 * pad at rest while the settings menu has it. */
static void fz_tape_pad(uint32_t st)
{
    if (fz_tape_out) {
        uint8_t cur[18];
        uint32_t k;
        for (k = 0; k < 18; k++)
            cur[k] = MEM8(st + 4 + k);
        if (memcmp(cur, fz_tape_last, sizeof cur)) {
            memcpy(fz_tape_last, cur, sizeof cur);
            fprintf(fz_tape_out, "%.1f %u %04X", fz_host_ms() - fz_tape_t0, fz_pad_reads - fz_tape_read0,
                    (unsigned)MEM16(st + 4));
            for (k = 0; k < 8; k++)
                fprintf(fz_tape_out, " %02X", (unsigned)MEM8(st + 6 + k));
            for (k = 0; k < 4; k++)
                fprintf(fz_tape_out, " %d", (int)(int16_t)MEM16(st + 14 + 2 * k));
            fputc('\n', fz_tape_out);
            fflush(fz_tape_out);        /* a recording open when the game closes keeps its lines */
        }
    }
}

void sub_0047E7E0(void)
{
    uint32_t h = MEM32(g_esp + 4), st = MEM32(g_esp + 8);

    sub_0047E7E0_gen();                 /* pops the return address and both arguments */
    if (fz_replay_state < 0)
        fz_replay_load();
    if (fz_host_f1_pressed()) {
        if (fz_tape_out)
            fz_tape_stop();
        else
            fz_tape_start();
    }
    if (g_eax != 0 || !st) {
        if (st)
            pc_settings_pad_gone(h);
        return;
    }
    if (!fz_pad_handle)
        fz_pad_handle = h;
    if (h != fz_pad_handle) {
        pc_settings_pad(h, st);
        return;
    }
    fz_pad_reads++;
    fz_repeat_gap();
    {
        /* At 12 frames a second a short press fell between two of these reads
         * and one the USB reports brought late lasted into the menus' repeat:
         * the buttons as the host counted them. RECOMP_INPUT_LATCH=0: the
         * reports as they are. */
        uint8_t live[18];                       /* XBOX_GAMEPAD, the guest's layout */
        if (xbox_InputLatchRead(live)) {
            uint32_t k;
            for (k = 0; k < 18; k++)
                MEM8(st + 4 + k) = live[k];
        }
    }
    fz_replay_pad(st);
    pc_settings_pad(h, st);
    fz_tape_pad(st);
}

/* Time_MeasuredStep (0x0001A650): the elapsed time on the x87 stack. Only the
 * call from Time_SelectFrameStep (returning to 0x00092D4F) is the frame step;
 * it is written to the tape's step file while recording and replaced by the
 * recorded step while a tape with steps plays. */
/* How even the steps are that the title moves its world by. Even flips do not
 * show it: a race at a 30 fps limit stuttered with steps of 96, 8, 3 and 25 ms
 * behind pictures 33 ms apart. One line every 10 s of steps. */
static void fz_step_note(float step)
{
    static float prev, sum, longest, shortest;
    static unsigned n, uneven;

    if (!n || step < shortest)
        shortest = step;
    if (step > longest)
        longest = step;
    if (prev > 0.0f && (step > 1.5f * prev || prev > 1.5f * step))
        uneven++;
    prev = step;
    sum += step;
    n++;
    if (sum >= 10.0f) {
        fprintf(stderr, "[FZ-STEP] %u steps in %.1f s: mean %.2f ms, shortest %.2f, longest %.2f,"
                " %u differ by half or more from the one before\n",
                n, sum, 1000.0f * sum / n, 1000.0f * shortest, 1000.0f * longest, uneven);
        n = uneven = 0;
        sum = longest = 0.0f;
    }
}

extern void sub_0001A650_gen(void);
extern int xbox_GuestCpuRelease(int kind, uint32_t where);                 /* kernel.h */
extern void xbox_GuestCpuAcquire(void);
extern int frame_cap_on(void);                                             /* frame_times.h */
extern void frame_cap_title(void);
void sub_0001A650(void)
{
    int frame = MEM32(g_esp) == 0x00092D4Fu;
    if (frame && frame_cap_on()) {
        /* A frame limit is kept here, before the title reads the time its
         * world moves by, so that every step is one period long. */
        int held = xbox_GuestCpuRelease(0 /* XBOX_GUEST_CPU_KERNEL */, 159);
        frame_cap_title();
        if (held)
            xbox_GuestCpuAcquire();
    }
    if (g_ecx == FZ_PRESS_TIMER)        /* a frame that hung after its pad read */
        fz_repeat_gap();
    sub_0001A650_gen();
    if (!frame)
        return;
    fz_step_note((float)g_fp_stack[g_fp_top]);
    if (fz_steps_out)
        fprintf(fz_steps_out, "%u %.9g\n", fz_pad_reads - fz_tape_read0, g_fp_stack[g_fp_top]);
    if (fz_steps_on) {
        uint32_t r = fz_pad_reads - fz_replay_read0;
        if (fz_steps_rd[0] != 0xFFFFFFFFu) {
            /* the step recorded at this pad read, if any; otherwise the live one */
            while (fz_steps_i < fz_steps_n && fz_steps_rd[fz_steps_i] < r)
                fz_steps_i++;
            if (fz_steps_i < fz_steps_n && fz_steps_rd[fz_steps_i] == r)
                g_fp_stack[g_fp_top] = fz_steps[fz_steps_i++];
            else if (fz_steps_i >= fz_steps_n) {
                fz_steps_on = 0;
                fprintf(stderr, "[FZ-TAPE] recorded frame steps used up (%u)\n", fz_steps_n);
            }
        } else if (fz_steps_i < fz_steps_n)
            g_fp_stack[g_fp_top] = fz_steps[fz_steps_i++];
        else {
            fz_steps_on = 0;
            fprintf(stderr, "[FZ-TAPE] recorded frame steps used up (%u)\n", fz_steps_n);
        }
    }
}

/* D3D_BlockOnTime (0x003BD550; target time at [esp+4]): what the title waits
 * for. The device (D3D_g_pDevice, 0x3C8A48) holds the time it has submitted
 * at +0x2C and points at the GPU semaphore at +0x30. Every 10 s, how many
 * calls waited (the semaphore had not reached the target), the time spent,
 * how far the target lay behind the submitted time (0: everything submitted,
 * i.e. the title waits for the GPU to finish all its work) and how far ahead
 * of the semaphore, and the callers that waited longest. For the executor
 * pipeline design (2026-11-17). FZ_SYNC_LOG=1 turns it on (two clock reads a call). */
extern void sub_003BD550_gen(void);
extern int nv2a_pb_semaphore_wait(uint32_t target, unsigned timeout_ms);   /* nv2a_backend.h */
extern int nv2a_pb_semaphore_wait_sent(uint32_t target, unsigned timeout_ms);
extern int nv2a_pb_semaphore_walked(uint32_t target);
extern void sub_003BD490(void);
extern int xbox_GuestCpuRelease(int kind, uint32_t where);                 /* kernel.h */
extern void xbox_GuestCpuAcquire(void);
static double fz_bot_now_ms(void)
{
    struct timespec ts;
    timespec_get(&ts, TIME_UTC);
    return (double)ts.tv_sec * 1000.0 + ts.tv_nsec / 1e6;
}

/* The wait in progress, for the fence watchdog (main.c, fz_fence_watch):
 * the target time and a sequence number that moves at every call, so the
 * watchdog tells one long wait from many short ones. */
volatile uint32_t g_fz_bot_target, g_fz_bot_seq;
volatile int g_fz_bot_active;

static void fz_bot_gen(uint32_t target)
{
    g_fz_bot_target = target;
    g_fz_bot_seq++;
    g_fz_bot_active = 1;
    sub_003BD550_gen();
    g_fz_bot_active = 0;
}

static int fz_sync_log = -1;           /* FZ_SYNC_LOG=1: this report (diagnosis) */
void sub_003BD550(void)
{
    static double next, wait_ms, behind_sum, ahead_sum;
    static uint32_t calls, waited, ret_n;
    static struct { uint32_t ret; double ms; uint32_t n; } rets[16];
    uint32_t dev = MEM32(0x003C8A48u), target = MEM32(g_esp + 4), ret = MEM32(g_esp);
    uint32_t cur = 0, sem = 0;
    double t0 = 0.0, now;
    int blocked = 0;

    /* FZ_FENCE_SLEEP, for A/B: 0 spins as the title does, 1 sleeps only once
     * the executor has walked the release, 2 is 1 keeping the guest CPU, 3
     * spins after 20 ms of sleep. */
    static int sleep_on = -1;

    if (fz_sync_log < 0) {
        const char *e = getenv("FZ_SYNC_LOG");
        fz_sync_log = e && atoi(e) > 0;
        next = 0.0;
        e = getenv("FZ_FENCE_SLEEP");
        sleep_on = e ? atoi(e) : 4;
    }
    /* The title spins on the semaphore word at the end of this function
     * (0x3BD687), about a quarter of its main thread's time in a race. When
     * the executor has already walked the release it waits for, the GPU
     * needs nothing more from the title: sleep until the word reaches it,
     * then run the title's code, which returns at its first test.
     *
     * A release not walked yet is slept on too, after the kickoff the title
     * does first (D3D_SetFence(0) when the target is the latest time). The
     * title's spin there held the only processor of a one-core PC for a whole
     * time slice, ~31 ms on Windows 10 and ~90 ms on XP, while the executor
     * it waited for could not run: frames 100 ms late, two a second.
     *
     * One sleep ends after 20 ms, in case a wake was missed, and is taken up
     * again until the fence has passed: a frame whose drawing takes longer
     * than that must not bring the spin back, which keeps the drawing thread
     * off the processor it needs to finish. After a second the title's own
     * code runs, as without this. */
    if (sleep_on && fz_guest_ptr_ok(dev) && fz_guest_ptr_ok(MEM32(dev + 0x30))) {
        uint32_t c = MEM32(dev + 0x2C), s = MEM32(MEM32(dev + 0x30));
        const int behind = (uint32_t)(c - target) < (uint32_t)(c - s);
        int walked = behind && nv2a_pb_semaphore_walked(target);
        if (behind && !walked && sleep_on >= 3) {
            if (target == c) {
                const uint32_t sp = g_esp;
                PUSH32(g_esp, 0);
                PUSH32(g_esp, 0x003BD57Fu);
                sub_003BD490();
                g_esp = sp;
            }
        }
        if (walked || (behind && sleep_on >= 3)) {
            /* Let the guest CPU go for the sleep, as a kernel wait does
             * (KeWaitForSingleObject): the spin handed it over at its back
             * edge (xbox_GuestCpuSpinEdge in main.c). */
            int held = sleep_on != 2 ? xbox_GuestCpuRelease(0 /* XBOX_GUEST_CPU_KERNEL */, 159) : 0;
            int tries = sleep_on >= 4 ? 50 : 1;
            while (tries-- > 0 && !(walked ? nv2a_pb_semaphore_wait(target, 20)
                                           : nv2a_pb_semaphore_wait_sent(target, 20)))
                ;
            if (held)
                xbox_GuestCpuAcquire();
        }
    }
    if (!fz_sync_log) {
        fz_bot_gen(target);
        return;
    }
    if (fz_guest_ptr_ok(dev) && fz_guest_ptr_ok(MEM32(dev + 0x30))) {
        cur = MEM32(dev + 0x2C);
        sem = MEM32(MEM32(dev + 0x30));
        blocked = (uint32_t)(cur - target) < (uint32_t)(cur - sem);   /* the title's own test */
    }
    calls++;
    if (blocked)
        t0 = fz_bot_now_ms();
    fz_bot_gen(target);
    now = fz_bot_now_ms();
    if (blocked) {
        double ms = now - t0;
        uint32_t k;
        waited++;
        wait_ms += ms;
        behind_sum += (double)(uint32_t)(cur - target);
        ahead_sum += (double)(uint32_t)(target - sem);
        for (k = 0; k < ret_n && rets[k].ret != ret; k++)
            ;
        if (k == ret_n && ret_n < 16)
            rets[ret_n++].ret = ret;
        if (k < 16) {
            rets[k].ms += ms;
            rets[k].n++;
        }
    }
    if (!next)
        next = now + 10000.0;
    if (now >= next) {
        uint32_t k, best;
        fprintf(stderr, "[FZ-SYNC] 10 s: D3D_BlockOnTime %u calls, %u waited, %.0f ms waiting (%.2f ms a wait);"
                        " target behind the submitted time by %.1f, ahead of the semaphore by %.1f (averages)\n",
                calls, waited, wait_ms, waited ? wait_ms / waited : 0.0,
                waited ? behind_sum / waited : 0.0, waited ? ahead_sum / waited : 0.0);
        for (k = 0; k < 3; k++) {
            uint32_t i;
            best = 16;
            for (i = 0; i < ret_n; i++)
                if (rets[i].n && (best == 16 || rets[i].ms > rets[best].ms))
                    best = i;
            if (best == 16)
                break;
            fprintf(stderr, "[FZ-SYNC]   caller 0x%08X: %u waits, %.0f ms\n", rets[best].ret, rets[best].n,
                    rets[best].ms);
            rets[best].n = 0;
        }
        memset(rets, 0, sizeof rets);
        ret_n = 0;
        calls = waited = 0;
        wait_ms = behind_sum = ahead_sum = 0.0;
        next = now + 10000.0;
    }
}

/* Lock2DSurface (0x003BF720; resource, face, level, D3DLOCKED_RECT *, RECT *,
 * flags; ret 24): the one function behind D3DSurface_LockRect and
 * D3DTexture_LockRect. A surface the GPU drew is on the host's card, not in
 * guest memory: the picture of a new car for the garage (0x33B9F0) is drawn,
 * locked and compressed by the CPU, and came out black; a livery to be saved
 * (0x1C83D0) goes the same way. The library's own body waits first; then the
 * runtime writes the pixels the lock covers, if the GPU has newer ones
 * (nv2a_cpu_read.h). D3DLOCK_NOOVERWRITE (0x20) waits for nothing and promises
 * not to touch what is in use: no pixels are fetched for it. */
extern void sub_003BF720_gen(void);
extern int nv2a_cpu_read(uint32_t va, uint32_t bytes);                     /* nv2a_cpu_read.h */

void sub_003BF720(void)
{
    const uint32_t res = MEM32(g_esp + 4), level = MEM32(g_esp + 12);
    const uint32_t out = MEM32(g_esp + 16), box = MEM32(g_esp + 20), flags = MEM32(g_esp + 24);
    uint32_t format, size, rows;

    sub_003BF720_gen();
    if (flags & 0x20)
        return;
    format = MEM32(res + 0xC);
    size = MEM32(res + 0x10);               /* 0: a power of two, its logs in format */
    rows = size ? (size >> 12 & 0xFFF) + 1 : 1u << (format >> 24 & 0xF) >> level;
    if (box)
        rows = MEM32(box + 12) - MEM32(box + 4);
    switch (format >> 8 & 0xFF) {
    case 0x0C: case 0x0E: case 0x0F:        /* DXT: a row of blocks for four lines */
        rows = (rows + 3) / 4;
        break;
    }
    nv2a_cpu_read(MEM32(out + 4), MEM32(out) * (rows ? rows : 1));
}

/* CDevice_KickOff (0x3BD370, thiscall on the device, fpo leaf): hands the
 * push buffer written so far to the GPU. As the title's code, except the
 * write-buffer flush: the title sets 0x100410 bit 16 and spins until it
 * clears, three access faults on the trapped PFB page, at ~110-140 kickoffs
 * a frame; xbox_Nv2aPfbFlush does the same handshake in one call. Registers
 * on return as the title's code leaves them. FZ_KICKOFF_NATIVE=0: the lifted
 * code; alt: a second each (fz_frame_tick). */
extern void sub_003BD370_gen(void);
extern void sub_003B9EE0(void);
void xbox_Nv2aPfbFlush(uint32_t spin_va);

static int fz_kick_mode = -1;
void sub_003BD370(void)
{
    int mode = fz_kick_mode;
    uint32_t dev, flags, put, bp;

    if (mode < 0) {
        const char *e = getenv("FZ_KICKOFF_NATIVE");
        mode = fz_kick_mode = !e ? 1 : !_stricmp(e, "alt") ? 2 : atoi(e) > 0;
        if (mode == 2)
            fz_alt_any = 1;
        fprintf(stderr, "[FZ-KICK] D3D kickoff: %s\n", mode == 2 ? "in C and lifted, a second each"
                : mode ? "in C (one flush call)" : "lifted (trapped flush)");
    }
    if (!mode || (mode == 2 && !fz_alt_side)) {
        sub_003BD370_gen();
        return;
    }
    dev = g_ecx;
    bp = g_seh_ebp;                        /* fpo leaf: the caller's frame */
    PUSH32(g_esp, g_esi);
    g_esi = dev;
    flags = MEM32(dev + 8);
    g_eax = flags;
    put = (flags & 4u) ? MEM32(dev + 0x770) : MEM32(dev);
    g_edx = put;
    if (flags & 0x2000u) {                 /* test ah, 0x20 */
        uint32_t c = 0x003C8590u - 0x40u, p = MEM32(dev) & 0x0FFFFFFFu;
        MEM32(dev + 0x1C20) = c;
        MEM32(c + 0x40) = p;
        MEM32(MEM32(dev + 0x1C20) + 0x44) = p;
        g_eax = MEM32(dev + 0x2C) - 2u;
        g_ecx = MEM32(dev + 0x30);
        MEM32(g_ecx) = g_eax;
        g_edx = MEM32(dev + 0x2478);
        MEM32(dev + 0x1DE4) = g_edx;
    } else {
        g_eax = MEM32(MEM32(0x003C8A48u) + 0x1C28);   /* the register base */
        xbox_Nv2aPfbFlush(0x003BD3BAu);
        g_ecx = MEM32(dev + 0x1C20);
        g_edx = put & 0x0FFFFFFFu;
        MEMIO32_W(g_ecx + 0x40, g_edx);    /* DMA_PUT: a register (folded addresses need MEMIO) */
        g_eax = MEM32(0x003C85A0u);
        if (g_eax) {
            do {
                g_ebp = bp;                /* the frame stays current across calls */
                g_seh_ebp = bp;
                PUSH32(g_esp, 0x003BD3D9u);
                sub_003B9EE0();
            } while (g_eax);
            MEM32(g_esi + 8) |= 0x2000u;
        }
    }
    POP32(g_esp, g_esi);
    g_ebp = bp;
    g_seh_ebp = bp;
    g_esp += 4;                            /* ret */
}

/* FZ_AUDIO_DIST_LOG=1 (diagnosis): DirectSound's distance volume for a 3D
 * source, CFullHRTFSource::GetDistanceVolume (0x003F58E6) and
 * CHRTFSource::GetDistanceVolume (0x003F1161), static stdcall
 * (float scale, float min, float max, const float *curve, DWORD points,
 * float distance, int flag, LONG *volume): scale is the listener's distance
 * factor times the source's rolloff factor; nothing is attenuated within
 * min. The title reaches them through CDirectSound3DCalculator_GetVoiceData
 * (XACT's 3D sources). One row per (min, max, curve, flag): calls, the
 * distance range and the volume (mB, the whole voice's, read after the call)
 * last seen per distance bucket, printed every 5 s. */
static int fz_dist_log = -1;
/* Set by the wrapper on entry: through CHRTFSource's forwarder (frame
 * g_ebp) to GetVoiceData (its saved frame) and that one's return address. */
static uint32_t fz_dist_caller;
static long fz_dist_next;
static struct {
    float mn, mx, scale;
    uint32_t curve, points, caller;    /* GetVoiceData's return address */
    unsigned zeros;                    /* calls at distance 0 */
    float seq[8];                      /* the last eight distances */
    long seqv[8];                      /* and the volumes they gave */
    int flag;
    unsigned calls;
    float dmin, dmax;
    unsigned bucket[8];            /* <5, <10, <20, <40, <80, <160, <320, more */
    long bucket_v[8];
} fz_dist[24];

/* a: the eight arguments as they were on entry (the function uses its
 * distance, maximum and point-count slots as scratch). */
static void fz_dist_record(const uint32_t a[8])
{
    float scale, mn, mx, d;
    uint32_t curve = a[3], points = a[4], out = a[7];
    int flag = (int)a[6];
    long v;
    int i, k;

    memcpy(&scale, &a[0], 4);
    memcpy(&mn, &a[1], 4);
    memcpy(&mx, &a[2], 4);
    memcpy(&d, &a[5], 4);
    v = out ? (long)(int32_t)MEM32(out) : 0;
    for (i = 0; i < 24; i++) {
        if (fz_dist[i].calls == 0) {
            fz_dist[i].mn = mn; fz_dist[i].mx = mx; fz_dist[i].scale = scale;
            fz_dist[i].curve = curve; fz_dist[i].points = points; fz_dist[i].flag = flag;
            fz_dist[i].caller = fz_dist_caller;
            fz_dist[i].dmin = 1e30f;
        }
        if (fz_dist[i].mn == mn && fz_dist[i].mx == mx && fz_dist[i].curve == curve
            && fz_dist[i].flag == flag) {
            k = d < 5 ? 0 : d < 10 ? 1 : d < 20 ? 2 : d < 40 ? 3 : d < 80 ? 4 : d < 160 ? 5 : d < 320 ? 6 : 7;
            fz_dist[i].seq[fz_dist[i].calls & 7] = d;
            fz_dist[i].seqv[fz_dist[i].calls & 7] = v;
            if (d == 0.0f)
                fz_dist[i].zeros++;
            fz_dist[i].calls++;
            fz_dist[i].bucket[k]++;
            fz_dist[i].bucket_v[k] = v;
            if (d < fz_dist[i].dmin) fz_dist[i].dmin = d;
            if (d > fz_dist[i].dmax) fz_dist[i].dmax = d;
            break;
        }
    }
    if ((long)clock() >= fz_dist_next) {
        fz_dist_next = (long)clock() + 5 * CLOCKS_PER_SEC;
        for (i = 0; i < 24 && fz_dist[i].calls; i++) {
            char line[400];
            int n = 0;
            for (k = 0; k < 8; k++)
                if (fz_dist[i].bucket[k])
                    n += snprintf(line + n, sizeof line - (size_t)n, " %s:%ld/%u",
                                  k == 0 ? "<5" : k == 1 ? "<10" : k == 2 ? "<20" : k == 3 ? "<40"
                                  : k == 4 ? "<80" : k == 5 ? "<160" : k == 6 ? "<320" : "more",
                                  fz_dist[i].bucket_v[k], fz_dist[i].bucket[k]);
            n += snprintf(line + n, sizeof line - (size_t)n, " | last:");
            for (k = 0; k < 8 && k < (int)fz_dist[i].calls; k++) {
                int j = (int)((fz_dist[i].calls - 8u + (unsigned)k) & 7u);
                if (fz_dist[i].calls < 8)
                    j = k;
                n += snprintf(line + n, sizeof line - (size_t)n, " %.1f>%ld",
                              (double)fz_dist[i].seq[j], fz_dist[i].seqv[j]);
            }
            line[n] = 0;
            fprintf(stderr, "[FZ-DIST] min %.1f max %.1f scale %.2f flag %d curve %08X/%u from %08X | %u calls"
                            " (%u at 0 m), dist %.1f..%.1f m | volume (mB) / calls by distance:%s\n",
                    (double)fz_dist[i].mn, (double)fz_dist[i].mx, (double)fz_dist[i].scale,
                    fz_dist[i].flag, fz_dist[i].curve, fz_dist[i].points, fz_dist[i].caller, fz_dist[i].calls,
                    fz_dist[i].zeros, (double)fz_dist[i].dmin, (double)fz_dist[i].dmax, line);
        }
        memset(fz_dist, 0, sizeof fz_dist);
    }
}

static int fz_dist_on(void)
{
    if (fz_dist_log < 0) {
        const char *e = getenv("FZ_AUDIO_DIST_LOG");
        fz_dist_log = e && *e && *e != '0';
    }
    return fz_dist_log;
}

/* FZ_AUDIO_DISTANCE=realistic (launcher "Engine sound distance"): the
 * title's 3D sources fade linearly in amplitude between their minimum and
 * maximum distance (a one-point rolloff curve, 1 m to 90 m for the engines),
 * so a car 20 m away is 2 dB under one beside the camera, and seven cars
 * around bury the player's own engine. Realistic adds the inverse-distance
 * law past FZ_DIST_REF_M (-6 dB per doubling) and keeps whichever volume is
 * lower, so nothing gets louder than the original and sources at the camera
 * (the player's car, its own sounds) stay as they were. */
#define FZ_DIST_REF_M 6.0f
static int fz_dist_mode = -1;     /* 0 original, 1 realistic */

extern void sub_003F58E6_gen(void);
void sub_003F58E6(void)
{
    uint32_t a[8];
    int k;
    for (k = 0; k < 8; k++)
        a[k] = MEM32(g_esp + 4 + 4u * (uint32_t)k);
    if (fz_dist_log > 0)
        fz_dist_caller = MEM32(MEM32(g_ebp) + 4);
    sub_003F58E6_gen();
    if (fz_dist_mode < 0) {
        const char *e = getenv("FZ_AUDIO_DISTANCE");
        fz_dist_mode = e && !_stricmp(e, "realistic");
        fprintf(stderr, "[FZ-DIST] engine sound distance: %s\n",
                fz_dist_mode ? "realistic (inverse distance past 6 m)" : "original");
    }
    if (fz_dist_mode) {
        /* Only the sources with a rolloff curve (the engines: one point,
         * 1 m to 90 m); the others (impacts, XACT sources) keep the title's
         * own law, and nothing changes within the source's minimum. */
        uint32_t out = a[7], curve = a[3], points = a[4];
        float d, mn, ref;
        memcpy(&d, &a[5], 4);
        memcpy(&mn, &a[1], 4);
        ref = mn > FZ_DIST_REF_M ? mn : FZ_DIST_REF_M;
        if (out && curve && points && d > ref) {
            long inv = (long)(-2000.0 * log10((double)d / ref));
            long cur = (long)(int32_t)MEM32(out);
            if (inv < -10000)
                inv = -10000;
            if (inv < cur)
                MEM32(out) = (uint32_t)(int32_t)inv;
        }
    }
    if (fz_dist_on())
        fz_dist_record(a);
}

extern void sub_003F1161_gen(void);
void sub_003F1161(void)
{
    /* It forwards its eight arguments through the pointer at 0x00410650
     * (the full source's function above, which records the call). */
    sub_003F1161_gen();
}

/* FZ_AUDIO_DIST_LOG also follows XACT's sound sources: the two stdcall
 * wrappers IXACTSoundSource_* at 0x0042A633 (-> 0x0042EDE8) and 0x0042A65C
 * (-> 0x0042EED1), both (source, x, y, z, apply): position and velocity by
 * the XDK's order. Per source: calls, the last vector and apply flag. */
static struct {
    uint32_t src;
    unsigned calls[2];
    float v[2][3];
    uint32_t apply[2];
} fz_src[32];
static long fz_src_next;

static void fz_src_record(int which, uint32_t esp)
{
    uint32_t src = MEM32(esp + 4);
    int i, k;
    for (i = 0; i < 32; i++) {
        if (fz_src[i].src == 0)
            fz_src[i].src = src;
        if (fz_src[i].src == src) {
            for (k = 0; k < 3; k++) {
                uint32_t w = MEM32(esp + 8 + 4u * (uint32_t)k);
                memcpy(&fz_src[i].v[which][k], &w, 4);
            }
            fz_src[i].apply[which] = MEM32(esp + 20);
            fz_src[i].calls[which]++;
            break;
        }
    }
    if ((long)clock() >= fz_src_next) {
        fz_src_next = (long)clock() + 5 * CLOCKS_PER_SEC;
        for (i = 0; i < 32 && fz_src[i].src; i++)
            fprintf(stderr, "[FZ-SRC] source %08X: A x%u (%.2f %.2f %.2f, apply %u) B x%u (%.2f %.2f %.2f,"
                            " apply %u)\n", fz_src[i].src,
                    fz_src[i].calls[0], (double)fz_src[i].v[0][0], (double)fz_src[i].v[0][1],
                    (double)fz_src[i].v[0][2], fz_src[i].apply[0],
                    fz_src[i].calls[1], (double)fz_src[i].v[1][0], (double)fz_src[i].v[1][1],
                    (double)fz_src[i].v[1][2], fz_src[i].apply[1]);
        memset(fz_src, 0, sizeof fz_src);
    }
}

extern void sub_0042A633_gen(void);
void sub_0042A633(void)
{
    uint32_t esp = g_esp;
    if (fz_dist_on())
        fz_src_record(0, esp);
    sub_0042A633_gen();
}

extern void sub_0042A65C_gen(void);
void sub_0042A65C(void)
{
    uint32_t esp = g_esp;
    if (fz_dist_on())
        fz_src_record(1, esp);
    sub_0042A65C_gen();
}

/* FZ_AUDIO_DIST_LOG also follows the title's own DirectSound buffers:
 * IDirectSoundBuffer_SetVolume (0x003F2DC9, stdcall (buffer, LONG mB)) and
 * IDirectSoundBuffer_SetPosition (0x003F408A, stdcall (buffer, x, y, z,
 * apply)). Per buffer: the callers' return addresses, calls, the last volume
 * and position, printed every 5 s with the other tables. */
static struct {
    uint32_t buf, vol_caller, pos_caller;
    unsigned vols, poss;
    long vol;
    float p[3];
} fz_buf[48];
static long fz_buf_next;

static int fz_buf_slot(uint32_t buf)
{
    int i;
    for (i = 0; i < 48; i++) {
        if (fz_buf[i].buf == 0)
            fz_buf[i].buf = buf;
        if (fz_buf[i].buf == buf)
            return i;
    }
    return -1;
}

static void fz_buf_report(void)
{
    int i;
    if ((long)clock() < fz_buf_next)
        return;
    fz_buf_next = (long)clock() + 5 * CLOCKS_PER_SEC;
    for (i = 0; i < 48 && fz_buf[i].buf; i++)
        fprintf(stderr, "[FZ-BUF] buffer %08X: volume x%u %ld mB (from %08X) | position x%u"
                        " %.2f %.2f %.2f |%.1f| (from %08X)\n", fz_buf[i].buf, fz_buf[i].vols,
                fz_buf[i].vol, fz_buf[i].vol_caller, fz_buf[i].poss, (double)fz_buf[i].p[0],
                (double)fz_buf[i].p[1], (double)fz_buf[i].p[2],
                sqrt((double)fz_buf[i].p[0] * fz_buf[i].p[0] + (double)fz_buf[i].p[1] * fz_buf[i].p[1]
                     + (double)fz_buf[i].p[2] * fz_buf[i].p[2]), fz_buf[i].pos_caller);
    memset(fz_buf, 0, sizeof fz_buf);
}

extern void sub_003F2DC9_gen(void);
void sub_003F2DC9(void)
{
    if (fz_dist_on()) {
        int i = fz_buf_slot(MEM32(g_esp + 4));
        if (i >= 0) {
            fz_buf[i].vols++;
            fz_buf[i].vol = (long)(int32_t)MEM32(g_esp + 8);
            fz_buf[i].vol_caller = MEM32(g_esp);
        }
        fz_buf_report();
    }
    if (fz_dsound_on()) { dsh_IDirectSoundBuffer_SetVolume(); return; }
    sub_003F2DC9_gen();
}

extern void sub_003F408A_gen(void);
void sub_003F408A(void)
{
    if (fz_dist_on()) {
        int i = fz_buf_slot(MEM32(g_esp + 4)), k;
        if (i >= 0) {
            fz_buf[i].poss++;
            for (k = 0; k < 3; k++) {
                uint32_t w = MEM32(g_esp + 8 + 4u * (uint32_t)k);
                memcpy(&fz_buf[i].p[k], &w, 4);
            }
            fz_buf[i].pos_caller = MEM32(g_esp);
        }
        fz_buf_report();
    }
    if (fz_dsound_on()) { dsh_IDirectSoundBuffer_SetPosition(); return; }
    sub_003F408A_gen();
}

/* BEGIN agent-managed:dsound-hle */
/* DirectSound in software (dsound_hle.c): with FZ_DSOUND=1 each XDK DSOUND
 * function the title calls runs on the host mixer instead of the emulated
 * APU. Addresses from analysis/dsound_hle_functions.json (names from the
 * library signatures; each one's stdcall argument count checked against its
 * "ret N"). DirectSoundDoWork, IDirectSoundBuffer_SetVolume and
 * IDirectSoundBuffer_SetPosition have wrappers of their own above. */

/* IDirectSound_Release */
extern void sub_003F12C1_gen(void);
void sub_003F12C1(void)
{
    if (fz_dsound_on()) { dsh_IDirectSound_Release(); return; }
    sub_003F12C1_gen();
}

/* IDirectSoundBuffer_Unlock */
extern void sub_003F12D7_gen(void);
void sub_003F12D7(void)
{
    if (fz_dsound_on()) { dsh_IDirectSoundBuffer_Unlock(); return; }
    sub_003F12D7_gen();
}

/* IDirectSoundBuffer_Release */
extern void sub_003F12DC_gen(void);
void sub_003F12DC(void)
{
    if (fz_dsound_on()) { dsh_IDirectSoundBuffer_Release(); return; }
    sub_003F12DC_gen();
}

/* DirectSoundUseFullHRTF */
extern void sub_003F12F2_gen(void);
void sub_003F12F2(void)
{
    if (fz_dsound_on()) { dsh_DirectSoundUseFullHRTF(); return; }
    sub_003F12F2_gen();
}

/* IDirectSound_DownloadEffectsImage */
extern void sub_003F2CF9_gen(void);
void sub_003F2CF9(void)
{
    if (fz_dsound_on()) { dsh_IDirectSound_DownloadEffectsImage(); return; }
    sub_003F2CF9_gen();
}

/* IDirectSound_GetEffectData */
extern void sub_003F2D20_gen(void);
void sub_003F2D20(void)
{
    if (fz_dsound_on()) { dsh_IDirectSound_GetEffectData(); return; }
    sub_003F2D20_gen();
}

/* IDirectSound_SetEffectData */
extern void sub_003F2D47_gen(void);
void sub_003F2D47(void)
{
    if (fz_dsound_on()) { dsh_IDirectSound_SetEffectData(); return; }
    sub_003F2D47_gen();
}

/* IDirectSound_SetMixBinHeadroom */
extern void sub_003F2D71_gen(void);
void sub_003F2D71(void)
{
    if (fz_dsound_on()) { dsh_IDirectSound_SetMixBinHeadroom(); return; }
    sub_003F2D71_gen();
}

/* IDirectSound_GetOutputLevels */
extern void sub_003F2D91_gen(void);
void sub_003F2D91(void)
{
    if (fz_dsound_on()) { dsh_IDirectSound_GetOutputLevels(); return; }
    sub_003F2D91_gen();
}

/* IDirectSound_SynchPlayback */
extern void sub_003F2DB1_gen(void);
void sub_003F2DB1(void)
{
    if (fz_dsound_on()) { dsh_IDirectSound_SynchPlayback(); return; }
    sub_003F2DB1_gen();
}

/* IDirectSoundBuffer_SetPitch */
extern void sub_003F2DE5_gen(void);
void sub_003F2DE5(void)
{
    if (fz_dsound_on()) { dsh_IDirectSoundBuffer_SetPitch(); return; }
    sub_003F2DE5_gen();
}

/* IDirectSoundBuffer_SetLFO */
extern void sub_003F2E01_gen(void);
void sub_003F2E01(void)
{
    if (fz_dsound_on()) { dsh_IDirectSoundBuffer_SetLFO(); return; }
    sub_003F2E01_gen();
}

/* IDirectSoundBuffer_SetEG */
extern void sub_003F2E1D_gen(void);
void sub_003F2E1D(void)
{
    if (fz_dsound_on()) { dsh_IDirectSoundBuffer_SetEG(); return; }
    sub_003F2E1D_gen();
}

/* IDirectSoundBuffer_SetFilter */
extern void sub_003F2E39_gen(void);
void sub_003F2E39(void)
{
    if (fz_dsound_on()) { dsh_IDirectSoundBuffer_SetFilter(); return; }
    sub_003F2E39_gen();
}

/* IDirectSoundBuffer_SetHeadroom */
extern void sub_003F2E55_gen(void);
void sub_003F2E55(void)
{
    if (fz_dsound_on()) { dsh_IDirectSoundBuffer_SetHeadroom(); return; }
    sub_003F2E55_gen();
}

/* IDirectSoundBuffer_SetMixBinVolumes_8 */
extern void sub_003F2E71_gen(void);
void sub_003F2E71(void)
{
    if (fz_dsound_on()) { dsh_IDirectSoundBuffer_SetMixBinVolumes_8(); return; }
    sub_003F2E71_gen();
}

/* IDirectSoundBuffer_Play */
extern void sub_003F2E8D_gen(void);
void sub_003F2E8D(void)
{
    if (fz_dsound_on()) { dsh_IDirectSoundBuffer_Play(); return; }
    sub_003F2E8D_gen();
}

/* IDirectSoundBuffer_PlayEx */
extern void sub_003F2EB1_gen(void);
void sub_003F2EB1(void)
{
    if (fz_dsound_on()) { dsh_IDirectSoundBuffer_PlayEx(); return; }
    sub_003F2EB1_gen();
}

/* IDirectSoundBuffer_Stop */
extern void sub_003F2ED5_gen(void);
void sub_003F2ED5(void)
{
    if (fz_dsound_on()) { dsh_IDirectSoundBuffer_Stop(); return; }
    sub_003F2ED5_gen();
}

/* IDirectSoundBuffer_StopEx */
extern void sub_003F2EED_gen(void);
void sub_003F2EED(void)
{
    if (fz_dsound_on()) { dsh_IDirectSoundBuffer_StopEx(); return; }
    sub_003F2EED_gen();
}

/* IDirectSoundBuffer_SetLoopRegion */
extern void sub_003F2F11_gen(void);
void sub_003F2F11(void)
{
    if (fz_dsound_on()) { dsh_IDirectSoundBuffer_SetLoopRegion(); return; }
    sub_003F2F11_gen();
}

/* IDirectSoundBuffer_GetStatus */
extern void sub_003F2F31_gen(void);
void sub_003F2F31(void)
{
    if (fz_dsound_on()) { dsh_IDirectSoundBuffer_GetStatus(); return; }
    sub_003F2F31_gen();
}

/* IDirectSoundBuffer_GetCurrentPosition */
extern void sub_003F2F4D_gen(void);
void sub_003F2F4D(void)
{
    if (fz_dsound_on()) { dsh_IDirectSoundBuffer_GetCurrentPosition(); return; }
    sub_003F2F4D_gen();
}

/* IDirectSoundBuffer_SetCurrentPosition */
extern void sub_003F2F6D_gen(void);
void sub_003F2F6D(void)
{
    if (fz_dsound_on()) { dsh_IDirectSoundBuffer_SetCurrentPosition(); return; }
    sub_003F2F6D_gen();
}

/* IDirectSoundBuffer_Lock */
extern void sub_003F2F89_gen(void);
void sub_003F2F89(void)
{
    if (fz_dsound_on()) { dsh_IDirectSoundBuffer_Lock(); return; }
    sub_003F2F89_gen();
}

/* IDirectSoundBuffer_GetVoiceProperties */
extern void sub_003F2FB9_gen(void);
void sub_003F2FB9(void)
{
    if (fz_dsound_on()) { dsh_IDirectSoundBuffer_GetVoiceProperties(); return; }
    sub_003F2FB9_gen();
}

/* IDirectSoundBuffer_Set3DVoiceData */
extern void sub_003F2FD5_gen(void);
void sub_003F2FD5(void)
{
    if (fz_dsound_on()) { dsh_IDirectSoundBuffer_Set3DVoiceData(); return; }
    sub_003F2FD5_gen();
}

/* IDirectSoundBuffer_Use3DVoiceData */
extern void sub_003F2FF1_gen(void);
void sub_003F2FF1(void)
{
    if (fz_dsound_on()) { dsh_IDirectSoundBuffer_Use3DVoiceData(); return; }
    sub_003F2FF1_gen();
}

/* IDirectSoundStream_SetVolume */
extern void sub_003F300D_gen(void);
void sub_003F300D(void)
{
    if (fz_dsound_on()) { dsh_IDirectSoundStream_SetVolume(); return; }
    sub_003F300D_gen();
}

/* IDirectSoundStream_SetPitch */
extern void sub_003F3012_gen(void);
void sub_003F3012(void)
{
    if (fz_dsound_on()) { dsh_IDirectSoundStream_SetPitch(); return; }
    sub_003F3012_gen();
}

/* IDirectSoundStream_SetLFO */
extern void sub_003F3017_gen(void);
void sub_003F3017(void)
{
    if (fz_dsound_on()) { dsh_IDirectSoundStream_SetLFO(); return; }
    sub_003F3017_gen();
}

/* IDirectSoundStream_SetEG */
extern void sub_003F301C_gen(void);
void sub_003F301C(void)
{
    if (fz_dsound_on()) { dsh_IDirectSoundStream_SetEG(); return; }
    sub_003F301C_gen();
}

/* IDirectSoundStream_SetFilter */
extern void sub_003F3021_gen(void);
void sub_003F3021(void)
{
    if (fz_dsound_on()) { dsh_IDirectSoundStream_SetFilter(); return; }
    sub_003F3021_gen();
}

/* IDirectSoundStream_SetHeadroom */
extern void sub_003F3026_gen(void);
void sub_003F3026(void)
{
    if (fz_dsound_on()) { dsh_IDirectSoundStream_SetHeadroom(); return; }
    sub_003F3026_gen();
}

/* IDirectSoundStream_SetMixBinVolumes_8 */
extern void sub_003F302B_gen(void);
void sub_003F302B(void)
{
    if (fz_dsound_on()) { dsh_IDirectSoundStream_SetMixBinVolumes_8(); return; }
    sub_003F302B_gen();
}

/* IDirectSoundStream_Pause */
extern void sub_003F3030_gen(void);
void sub_003F3030(void)
{
    if (fz_dsound_on()) { dsh_IDirectSoundStream_Pause(); return; }
    sub_003F3030_gen();
}

/* IDirectSoundStream_FlushEx */
extern void sub_003F3035_gen(void);
void sub_003F3035(void)
{
    if (fz_dsound_on()) { dsh_IDirectSoundStream_FlushEx(); return; }
    sub_003F3035_gen();
}

/* IDirectSoundStream_GetVoiceProperties */
extern void sub_003F304D_gen(void);
void sub_003F304D(void)
{
    if (fz_dsound_on()) { dsh_IDirectSoundStream_GetVoiceProperties(); return; }
    sub_003F304D_gen();
}

/* IDirectSoundStream_Set3DVoiceData */
extern void sub_003F3052_gen(void);
void sub_003F3052(void)
{
    if (fz_dsound_on()) { dsh_IDirectSoundStream_Set3DVoiceData(); return; }
    sub_003F3052_gen();
}

/* IDirectSoundStream_Use3DVoiceData */
extern void sub_003F3057_gen(void);
void sub_003F3057(void)
{
    if (fz_dsound_on()) { dsh_IDirectSoundStream_Use3DVoiceData(); return; }
    sub_003F3057_gen();
}

/* IDirectSound3DCalculator_GetVoiceData */
extern void sub_003F305C_gen(void);
void sub_003F305C(void)
{
    /* runs as is with FZ_DSOUND too: the title's 3D math, no hardware */
    sub_003F305C_gen();
}

/* XAudioSetEffectData */
extern void sub_003F308E_gen(void);
void sub_003F308E(void)
{
    if (fz_dsound_on()) { dsh_XAudioSetEffectData(); return; }
    sub_003F308E_gen();
}

/* IDirectSoundBuffer_SetFrequency */
extern void sub_003F3F55_gen(void);
void sub_003F3F55(void)
{
    if (fz_dsound_on()) { dsh_IDirectSoundBuffer_SetFrequency(); return; }
    sub_003F3F55_gen();
}

/* IDirectSoundBuffer_SetOutputBuffer */
extern void sub_003F3F71_gen(void);
void sub_003F3F71(void)
{
    if (fz_dsound_on()) { dsh_IDirectSoundBuffer_SetOutputBuffer(); return; }
    sub_003F3F71_gen();
}

/* IDirectSoundBuffer_SetMixBins */
extern void sub_003F3F8D_gen(void);
void sub_003F3F8D(void)
{
    if (fz_dsound_on()) { dsh_IDirectSoundBuffer_SetMixBins(); return; }
    sub_003F3F8D_gen();
}

/* IDirectSoundBuffer_SetConeAngles */
extern void sub_003F3FA9_gen(void);
void sub_003F3FA9(void)
{
    if (fz_dsound_on()) { dsh_IDirectSoundBuffer_SetConeAngles(); return; }
    sub_003F3FA9_gen();
}

/* IDirectSoundBuffer_SetConeOrientation */
extern void sub_003F3FCD_gen(void);
void sub_003F3FCD(void)
{
    if (fz_dsound_on()) { dsh_IDirectSoundBuffer_SetConeOrientation(); return; }
    sub_003F3FCD_gen();
}

/* IDirectSoundBuffer_SetConeOutsideVolume */
extern void sub_003F4002_gen(void);
void sub_003F4002(void)
{
    if (fz_dsound_on()) { dsh_IDirectSoundBuffer_SetConeOutsideVolume(); return; }
    sub_003F4002_gen();
}

/* IDirectSoundBuffer_SetMaxDistance */
extern void sub_003F4022_gen(void);
void sub_003F4022(void)
{
    if (fz_dsound_on()) { dsh_IDirectSoundBuffer_SetMaxDistance(); return; }
    sub_003F4022_gen();
}

/* IDirectSoundBuffer_SetMinDistance */
extern void sub_003F4046_gen(void);
void sub_003F4046(void)
{
    if (fz_dsound_on()) { dsh_IDirectSoundBuffer_SetMinDistance(); return; }
    sub_003F4046_gen();
}

/* IDirectSoundBuffer_SetMode */
extern void sub_003F406A_gen(void);
void sub_003F406A(void)
{
    if (fz_dsound_on()) { dsh_IDirectSoundBuffer_SetMode(); return; }
    sub_003F406A_gen();
}

/* IDirectSoundBuffer_SetVelocity */
extern void sub_003F40BF_gen(void);
void sub_003F40BF(void)
{
    if (fz_dsound_on()) { dsh_IDirectSoundBuffer_SetVelocity(); return; }
    sub_003F40BF_gen();
}

/* IDirectSoundBuffer_SetDopplerFactor */
extern void sub_003F40F4_gen(void);
void sub_003F40F4(void)
{
    if (fz_dsound_on()) { dsh_IDirectSoundBuffer_SetDopplerFactor(); return; }
    sub_003F40F4_gen();
}

/* IDirectSoundBuffer_SetRolloffCurve */
extern void sub_003F4118_gen(void);
void sub_003F4118(void)
{
    if (fz_dsound_on()) { dsh_IDirectSoundBuffer_SetRolloffCurve(); return; }
    sub_003F4118_gen();
}

/* IDirectSoundBuffer_SetI3DL2Source */
extern void sub_003F413C_gen(void);
void sub_003F413C(void)
{
    if (fz_dsound_on()) { dsh_IDirectSoundBuffer_SetI3DL2Source(); return; }
    sub_003F413C_gen();
}

/* IDirectSoundBuffer_SetPlayRegion */
extern void sub_003F415C_gen(void);
void sub_003F415C(void)
{
    if (fz_dsound_on()) { dsh_IDirectSoundBuffer_SetPlayRegion(); return; }
    sub_003F415C_gen();
}

/* IDirectSoundStream_SetOutputBuffer */
extern void sub_003F417C_gen(void);
void sub_003F417C(void)
{
    if (fz_dsound_on()) { dsh_IDirectSoundStream_SetOutputBuffer(); return; }
    sub_003F417C_gen();
}

/* IDirectSoundStream_SetMixBins */
extern void sub_003F4181_gen(void);
void sub_003F4181(void)
{
    if (fz_dsound_on()) { dsh_IDirectSoundStream_SetMixBins(); return; }
    sub_003F4181_gen();
}

/* IDirectSoundBuffer_SetFormat */
extern void sub_003F47A5_gen(void);
void sub_003F47A5(void)
{
    if (fz_dsound_on()) { dsh_IDirectSoundBuffer_SetFormat(); return; }
    sub_003F47A5_gen();
}

/* IDirectSoundBuffer_SetBufferData */
extern void sub_003F47C1_gen(void);
void sub_003F47C1(void)
{
    if (fz_dsound_on()) { dsh_IDirectSoundBuffer_SetBufferData(); return; }
    sub_003F47C1_gen();
}

/* IDirectSoundStream_SetFormat */
extern void sub_003F47E1_gen(void);
void sub_003F47E1(void)
{
    if (fz_dsound_on()) { dsh_IDirectSoundStream_SetFormat(); return; }
    sub_003F47E1_gen();
}

/* IDirectSound3DCalculator_Calculate3D */
extern void sub_003F47E6_gen(void);
void sub_003F47E6(void)
{
    /* runs as is with FZ_DSOUND too: the title's 3D math, no hardware */
    sub_003F47E6_gen();
}

/* IDirectSound_CommitDeferredSettings */
extern void sub_003F4CA6_gen(void);
void sub_003F4CA6(void)
{
    if (fz_dsound_on()) { dsh_IDirectSound_CommitDeferredSettings(); return; }
    sub_003F4CA6_gen();
}

/* IDirectSound_CreateSoundBuffer */
extern void sub_003F4F6D_gen(void);
void sub_003F4F6D(void)
{
    if (fz_dsound_on()) { dsh_IDirectSound_CreateSoundBuffer(); return; }
    sub_003F4F6D_gen();
}

/* IDirectSound_CreateSoundStream */
extern void sub_003F4F91_gen(void);
void sub_003F4F91(void)
{
    if (fz_dsound_on()) { dsh_IDirectSound_CreateSoundStream(); return; }
    sub_003F4F91_gen();
}

/* IDirectSound_SetDopplerFactor */
extern void sub_003F4FB5_gen(void);
void sub_003F4FB5(void)
{
    if (fz_dsound_on()) { dsh_IDirectSound_SetDopplerFactor(); return; }
    sub_003F4FB5_gen();
}

/* IDirectSound_SetI3DL2Listener */
extern void sub_003F4FD9_gen(void);
void sub_003F4FD9(void)
{
    if (fz_dsound_on()) { dsh_IDirectSound_SetI3DL2Listener(); return; }
    sub_003F4FD9_gen();
}

/* DirectSoundCreate */
extern void sub_003F519F_gen(void);
void sub_003F519F(void)
{
    if (fz_dsound_on()) { dsh_DirectSoundCreate(); return; }
    sub_003F519F_gen();
}

/* DirectSoundCreateBuffer */
extern void sub_003F51E6_gen(void);
void sub_003F51E6(void)
{
    if (fz_dsound_on()) { dsh_DirectSoundCreateBuffer(); return; }
    sub_003F51E6_gen();
}

/* DirectSoundCreateStream */
extern void sub_003F523D_gen(void);
void sub_003F523D(void)
{
    if (fz_dsound_on()) { dsh_DirectSoundCreateStream(); return; }
    sub_003F523D_gen();
}
/* END agent-managed:dsound-hle */

/* ---- Hot functions of the title's thread, in C ----------------------------
 * The same results as the lifted code, for less. FZ_NATIVE_HOT=0 runs the
 * lifted code instead; =verify checks them against it. */
static int fz_hot = -1;

static int fz_hot_get(void)
{
    const char *e = getenv("FZ_NATIVE_HOT");
    fz_hot = e && *e == '0' ? 0 : e && *e == 'v' ? 2 : 1;
    return fz_hot;
}
#define FZ_HOT() (fz_hot < 0 ? fz_hot_get() : fz_hot)

/* Two bodies of the physics against each other (cdecl: body, body, ...; 1 when
 * they touch). The lifted code asks both whether they sleep, through their
 * vtables, then compares the spheres around them, which turns nearly every
 * pair away. Here the spheres come first; the answer for a pair apart is 0
 * either way. Only for bodies whose slot 1 changes nothing: the plain getter
 * of the sleeping mark (0x000F3740, MEM32(body + 0x2D0)), or "return 0".
 *
 * Physics_Step (0x000B0F60) calls it for each car against each loose object of
 * the track, and for these against each other, in every step: 120 objects are
 * 7,000 pairs, nearly all of things standing still. Those two loops keep the
 * object's index in ESI, so this also looks ahead, four spheres at a time, and
 * leaves ESI just before the next object that does touch (or at the last). */
#define FZ_BODIES 512
static __m128 fz_bx[FZ_BODIES / 4], fz_by[FZ_BODIES / 4], fz_bz[FZ_BODIES / 4], fz_br[FZ_BODIES / 4];
static uint32_t fz_bodies;                  /* objects in the arrays, 0: none */

static int fz_body_plain(uint32_t body)
{
    const uint32_t f = MEM32(MEM32(body) + 4);
    return f == 0x000F3740u || (MEM32(f) & 0xFFFFFFu) == 0xC3C033u;     /* xor eax, eax; ret */
}

/* the original's arithmetic and order, in single precision */
static int fz_spheres_apart(uint32_t a, uint32_t b)
{
    const __m128 x = _mm_sub_ss(_mm_load_ss((const float *)XBOX_PTR(b + 4)),
                                _mm_load_ss((const float *)XBOX_PTR(a + 4)));
    const __m128 y = _mm_sub_ss(_mm_load_ss((const float *)XBOX_PTR(b + 8)),
                                _mm_load_ss((const float *)XBOX_PTR(a + 8)));
    const __m128 z = _mm_sub_ss(_mm_load_ss((const float *)XBOX_PTR(b + 12)),
                                _mm_load_ss((const float *)XBOX_PTR(a + 12)));
    const __m128 r = _mm_add_ss(_mm_load_ss((const float *)XBOX_PTR(a + 0x100)),
                                _mm_load_ss((const float *)XBOX_PTR(b + 0x100)));
    const __m128 d = _mm_add_ss(_mm_add_ss(_mm_mul_ss(x, x), _mm_mul_ss(y, y)), _mm_mul_ss(z, z));
    return !_mm_comige_ss(_mm_mul_ss(r, r), d);
}

/* The loose objects' spheres side by side. One that is not plain gets a
 * sphere without end: it always goes to the lifted code. */
static void fz_bodies_gather(void)
{
    const uint32_t n = MEM32(0x5209C0), list = MEM32(0x5209B8);
    float *x = (float *)fz_bx, *y = (float *)fz_by, *z = (float *)fz_bz, *r = (float *)fz_br;
    uint32_t i;

    fz_bodies = 0;
    if ((int32_t)n <= 0 || n > FZ_BODIES)
        return;
    for (i = 0; i < n; i++) {
        const uint32_t o = MEM32(list + i * 4);
        x[i] = MEMF(o + 4);
        y[i] = MEMF(o + 8);
        z[i] = MEMF(o + 12);
        r[i] = fz_body_plain(o) ? MEMF(o + 0x100) : (float)HUGE_VAL;
    }
    fz_bodies = n;
}

/* The first object from index i on that may touch body a, or the count. */
static uint32_t fz_bodies_next(uint32_t a, uint32_t i)
{
    const __m128 ax = _mm_load1_ps((const float *)XBOX_PTR(a + 4)), ay = _mm_load1_ps((const float *)XBOX_PTR(a + 8));
    const __m128 az = _mm_load1_ps((const float *)XBOX_PTR(a + 12)), ar = _mm_load1_ps((const float *)XBOX_PTR(a + 0x100));
    uint32_t k = i / 4;
    int skip = (0xF << (i & 3)) & 0xF;

    for (; k * 4 < fz_bodies; k++, skip = 0xF) {
        const __m128 x = _mm_sub_ps(fz_bx[k], ax), y = _mm_sub_ps(fz_by[k], ay), z = _mm_sub_ps(fz_bz[k], az);
        const __m128 r = _mm_add_ps(ar, fz_br[k]);
        const __m128 d = _mm_add_ps(_mm_add_ps(_mm_mul_ps(x, x), _mm_mul_ps(y, y)), _mm_mul_ps(z, z));
        int m = _mm_movemask_ps(_mm_cmple_ps(d, _mm_mul_ps(r, r))) & skip;
        if (m) {
            uint32_t j = k * 4;
            for (; !(m & 1); m >>= 1)
                j++;
            return j < fz_bodies ? j : fz_bodies;
        }
    }
    return fz_bodies;
}

extern void sub_000FF4F0_gen(void);
void sub_000FF4F0(void)
{
    const int mode = FZ_HOT();
    const uint32_t from = MEM32(g_esp), a = MEM32(g_esp + 4), b = MEM32(g_esp + 8);
    /* the first of a loop over the objects: they have moved since the last */
    const int loop = mode && (from == 0x000B14E8u || from == 0x000B146Fu);
    int apart;

    if (!mode) {
        sub_000FF4F0_gen();
        return;
    }
    if (loop && g_esi == (from == 0x000B14E8u ? 1u : 0u))
        fz_bodies_gather();
    apart = fz_spheres_apart(a, b) && fz_body_plain(a) && fz_body_plain(b);
    if (!apart || mode == 2) {
        static uint32_t pairs, wrong;
        sub_000FF4F0_gen();
        if (g_eax && loop)
            fz_bodies_gather();             /* pushed apart: they moved */
        if (mode == 2) {
            wrong += apart && g_eax != 0;
            if (!(++pairs & 0xFFFFu) || (apart && g_eax && wrong < 8))
                fprintf(stderr, "[FZ-HOT] pairs %u, wrong %u\n", pairs, wrong);
        }
    } else {
        g_eax = 0;
        g_esp += 4;
    }
    if (loop && fz_bodies && fz_body_plain(a)) {
        const uint32_t next = fz_bodies_next(a, g_esi + 1);
        if (mode == 2) {
            static uint32_t ahead, missed;
            const uint32_t list = MEM32(0x5209B8);
            uint32_t j;
            for (j = g_esi + 1; j < next; j++)
                missed += !fz_spheres_apart(a, MEM32(list + j * 4)) || !fz_body_plain(MEM32(list + j * 4));
            missed += next < fz_bodies && fz_spheres_apart(a, MEM32(list + next * 4)) && fz_body_plain(MEM32(list + next * 4));
            if (!(++ahead & 0x3FFFu))
                fprintf(stderr, "[FZ-HOT] looked ahead %u times over %u objects, wrong %u\n", ahead, fz_bodies, missed);
        }
        g_esi = next - 1;
    }
}

/* Vertex shader constants through the title's shadow copy (cdecl: register,
 * data, vec4 count): what is there already is not sent. The lifted compare
 * goes a byte at a time and most calls are repeats. A difference goes to the
 * lifted code, which copies and sends. */
extern void sub_001DA100_gen(void);
#ifdef FZ_NATIVE_FILES                    /* the complete form: native/render_state.c */
extern void nat_001DA100(void);
void sub_001DA100(void) { nat_001DA100(); }
#else
void sub_001DA100(void)
{
    if (FZ_HOT() && MEM8(0x554904) != 0) {
        uint32_t n = MEM32(g_esp + 12);
        uint32_t shadow = (MEM32(g_esp + 4) << 4) + 0x5DE190u;
        if (n - 1u < 256u && memcmp(XBOX_PTR(shadow), XBOX_PTR(MEM32(g_esp + 8)), n * 16u) == 0) {
            g_esp += 4;
            return;
        }
    }
    sub_001DA100_gen();
}
#endif

/* __RTDynamicCast (cdecl: object, vfptr offset, source type, target type,
 * is reference). Without virtual bases the answer depends only on the class
 * (the vtable) and the types, and the lifted code finds it by comparing type
 * names; the title asks the same few questions hundreds of times a frame. */
static struct { uint32_t vtable, vfdelta, source, target; int32_t delta; int known; } fz_casts[256];

extern void sub_002F881D_gen(void);
void sub_002F881D(void)
{
    uint32_t obj = MEM32(g_esp + 4), vfdelta = MEM32(g_esp + 8);
    uint32_t source = MEM32(g_esp + 12), target = MEM32(g_esp + 16);
    uint32_t vtable, locator, r;
    int mode = FZ_HOT(), known, i;

    if (!mode || !obj || (MEM32(g_esp + 20) & 0xFFu)) {
        sub_002F881D_gen();
        return;
    }
    vtable = MEM32(obj);
    i = (int)(((vtable >> 2) ^ (vtable >> 10) ^ (target >> 4) ^ (source >> 6)) & 255u);
    known = fz_casts[i].known && fz_casts[i].vtable == vtable && fz_casts[i].target == target
        && fz_casts[i].source == source && fz_casts[i].vfdelta == vfdelta;
    if (known && mode == 1) {
        g_eax = fz_casts[i].known == 2 ? 0u : obj + (uint32_t)fz_casts[i].delta;
        g_esp += 4;
        return;
    }
    sub_002F881D_gen();
    r = g_eax;
    if (known) {
        if (r != (fz_casts[i].known == 2 ? 0u : obj + (uint32_t)fz_casts[i].delta))
            fprintf(stderr, "[FZ-HOT] cast of vtable %08X to %08X differs: %08X\n", vtable, target, r);
        return;
    }
    locator = MEM32(vtable - 4);          /* +8 construction offset, +16 class hierarchy */
    if (MEM32(locator + 8) != 0 || (MEM32(MEM32(locator + 16) + 4) & 2u))
        return;                           /* virtual bases: depends on the object */
    fz_casts[i].vtable = vtable;
    fz_casts[i].vfdelta = vfdelta;
    fz_casts[i].source = source;
    fz_casts[i].target = target;
    fz_casts[i].delta = (int32_t)(r - obj);
    fz_casts[i].known = r ? 1 : 2;
}

/* D3DDevice_DrawIndexedVertices (stdcall: primitive, index count, indices).
 * The commands are the library's own, in packets of the same sizes; the index
 * copy is one memcpy a packet in place of its MMX streaming loop, which the
 * lifted code carries out through eight registers in memory. Indices drawn
 * before and not written since go as one word (nv2a_index_lists.h). */
extern void sub_003BD810(void);           /* BeginStateBig(dwords) -> put */
extern void sub_003BD490(void);
extern void sub_003C44A0(void);           /* CDevice::SetStateVB(this, base) */

static uint32_t fz_begin_state(uint32_t dwords)
{
    PUSH32(g_esp, dwords);
    PUSH32(g_esp, 0u);                    /* return address slot */
    sub_003BD810();
    return g_eax;
}

extern void sub_003BAA40_gen(void);
void sub_003BAA40(void)
{
    uint32_t prim, count, data, dev, put, align, dwords, flags, list;

    if (!FZ_HOT()) {
        sub_003BAA40_gen();
        return;
    }
    prim = MEM32(g_esp + 4);
    count = MEM32(g_esp + 8);
    data = MEM32(g_esp + 12);
    dev = MEM32(0x3C8A48);
    PUSH32(g_esp, MEM32(dev + 0x1C));
    g_ecx = dev;
    PUSH32(g_esp, 0u);
    sub_003C44A0();
    MEM32(dev + 8) |= 0x800u;             /* the library's "inside a draw" mark */
    put = fz_begin_state(0x209);
    MEM32(put) = 0x417FCu;                /* SET_BEGIN_END */
    MEM32(put + 4) = prim;
    put += 8;
    list = nv2a_index_list_ask(data, count);
    if (list) {
        MEM32(put) = 0x40000u | NV2A_INDEX_LIST_METHOD;
        MEM32(put + 4) = list;
        put += 8;
        goto end;
    }
    align = ((0u - put) >> 2) & 7u;       /* dwords to a 32-byte line */
    if (count >= 2u * align + 0x3Eu) {
        if (align) {
            dwords = align - 1u;
            MEM32(put) = 0x40001800u + (dwords << 18);   /* ARRAY_ELEMENT16, no increment */
            memcpy(XBOX_PTR(put + 4), XBOX_PTR(data), dwords * 4u);
            data += dwords * 4u;
            put += dwords * 4u + 4u;
            count -= dwords * 2u;
        }
        dwords = count % 0x3FEu;          /* the odd packet goes first */
        dwords = dwords < 0x3Eu ? 0x1FFu : (((dwords >> 1) + 1u) & ~15u) - 1u;
        do {
            MEM32(put) = 0x40001800u + (dwords << 18);
            memcpy(XBOX_PTR(put + 4), XBOX_PTR(data), dwords * 4u);
            data += dwords * 4u;
            count -= dwords * 2u;
            MEM32(dev) = put + dwords * 4u + 4u;
            put = fz_begin_state(0x204);
            dwords = 0x1FFu;
        } while (count >= 0x3FEu);
    }
    dwords = count >> 1;
    MEM32(put) = 0x40001800u + (dwords << 18);
    memcpy(XBOX_PTR(put + 4), XBOX_PTR(data), dwords * 4u);
    data += dwords * 4u;
    put += dwords * 4u + 4u;
    if (count & 1u) {
        MEM32(put) = 0x41808u;            /* ARRAY_ELEMENT32 */
        MEM32(put + 4) = MEM16(data);
        put += 8;
    }
end:
    MEM32(put) = 0x417FCu;
    MEM32(put + 4) = 0u;
    flags = MEM32(dev + 8);
    MEM32(dev) = put + 8;
    MEM32(dev + 8) = flags & 0xFFFFE7FFu;
    if (flags & 0x1000u) {
        PUSH32(g_esp, 1u);
        PUSH32(g_esp, 0u);
        sub_003BD490();
    }
    g_esp += 16;
}

/* BEGIN hot-equiv (tests/hot_equiv compiles this part against the lifted code)
 * Same picture, less work. FZ_NATIVE_HOT=verify runs the lifted code as well,
 * compares the results and counts them in the run log. */
enum { FZ_HC_TEXTURE, FZ_HC_BOX, FZ_HC_COLOUR, FZ_HC_LEADER, FZ_HC_TEXT, FZ_HC_ROW,
       FZ_HC_TYRE, FZ_HC_LINE, FZ_HC_SPEED, FZ_HC_TOUCH, FZ_HC_CLEAR, FZ_HC_ASLEEP, FZ_HC_COUNT };

static const char *const fz_hot_name[FZ_HC_COUNT] = { "texture handles", "car boxes", "colours", "leader", "text sizes", "text rows (height)",
                                                 "tyre scales", "racing line", "AI speeds", "triangles", "bodies clear of the track", "sleeping objects" };
static uint32_t fz_hot_n[FZ_HC_COUNT], fz_hot_wrong[FZ_HC_COUNT];

static void fz_hot_check(int k, int same)
{
    static const uint32_t every[FZ_HC_COUNT] = { 0x3FFFFu, 0x1FFFu, 0x7FFFFu, 0xFFFFu, 0x1FFFFu, 0xFFFu,
                                                   0x3FFFFu, 0xFFFFFu, 0xFFFFFu, 0xFFFFFu, 0xFFFFu, 0xFFFFu };

    fz_hot_wrong[k] += !same;
    if (++fz_hot_n[k] == 1u || !(fz_hot_n[k] & every[k]) || (!same && fz_hot_wrong[k] < 8))
        fprintf(stderr, "[FZ-HOT] %s %u, wrong %u\n", fz_hot_name[k], fz_hot_n[k], fz_hot_wrong[k]);
}

/* The totals, when the program ends (main.c). Without "verify" there are none. */
void fz_hot_report(void);
void fz_hot_report(void)
{
    int k;
    for (k = 0; k < FZ_HC_COUNT; k++)
        if (fz_hot_n[k])
            fprintf(stderr, "[FZ-HOT] at the end: %s %u, wrong %u\n", fz_hot_name[k], fz_hot_n[k], fz_hot_wrong[k]);
}

/* TextureHandle_GetTexture (0x001D1650, thiscall: the handle; 230 calls a
 * frame): entry handle - 1 of the table at 0x5D9A44, its texture at +0x10.
 * The title takes the table's lock to read one word. Only the append below
 * (TextureHandleTable_Add, 0x001E7630) moves the table, and it publishes the
 * new one before it has copied the entries, so the read counts its passes: a
 * pass under way, or one since, sends the read through the lock after all.
 * A texture still loading goes to the lifted code, which waits for it. */
static volatile long fz_textab_moves, fz_textab_moving;

extern void sub_001E7630_gen(void);
void sub_001E7630(void)
{
    _InterlockedIncrement(&fz_textab_moving);
    _InterlockedIncrement(&fz_textab_moves);
    sub_001E7630_gen();
    _InterlockedDecrement(&fz_textab_moving);
}

extern void sub_001D1650_gen(void);
void sub_001D1650(void)
{
    const int mode = FZ_HOT();
    if (mode) {
        const long moves = fz_textab_moves;
        if (!fz_textab_moving) {
            const uint32_t item = MEM32(MEM32(0x5D9A44) + MEM32(g_ecx) * 4u - 4u);
            if (!fz_textab_moving && fz_textab_moves == moves && item && MEM32(item + 8) == 1u) {
                const uint32_t texture = MEM32(item + 0x10);
                if (mode == 2) {
                    sub_001D1650_gen();
                    fz_hot_check(FZ_HC_TEXTURE, g_eax == texture);
                    return;
                }
                g_eax = texture;
                g_esp += 4;
                return;
            }
        }
    }
    sub_001D1650_gen();
}

/* CarModel_GetBoundingBox (0x001FA140, thiscall: min, max): the box around the
 * boxes of the model's parts (list +0x970, count +0x978). A part works its own
 * out once (0x001F8B80, mark +9); until all have, the lifted code runs. */
extern void sub_001FA140_gen(void);
void sub_001FA140(void)
{
    const int mode = FZ_HOT();
    const uint32_t model = g_ecx, out_min = MEM32(g_esp + 4), out_max = MEM32(g_esp + 8);
    const uint32_t list = MEM32(model + 0x970);
    const int32_t n = (int32_t)MEM32(model + 0x978);
    float lo[3], hi[3];
    int32_t i;
    int k;

    if (!mode || !MEM8(MEM32(list) + 9)) {
        sub_001FA140_gen();
        return;
    }
    memcpy(lo, (void *)XBOX_PTR(MEM32(list) + 0x68), sizeof lo);
    memcpy(hi, (void *)XBOX_PTR(MEM32(list) + 0x74), sizeof hi);
    for (i = 1; i < n; i++) {
        const uint32_t part = MEM32(list + (uint32_t)i * 4u);
        if (!MEM8(part + 9)) {
            sub_001FA140_gen();
            return;
        }
        for (k = 0; k < 3; k++) {
            const float a = MEMF(part + 0x68 + 4 * k), b = MEMF(part + 0x74 + 4 * k);
            if (b > hi[k])
                hi[k] = b;
            if (lo[k] > a)
                lo[k] = a;
        }
    }
    if (mode == 2) {
        sub_001FA140_gen();
        fz_hot_check(FZ_HC_BOX, !memcmp(lo, (void *)XBOX_PTR(out_min), sizeof lo) && !memcmp(hi, (void *)XBOX_PTR(out_max), sizeof hi));
        return;
    }
    memcpy((void *)XBOX_PTR(out_min), lo, sizeof lo);
    memcpy((void *)XBOX_PTR(out_max), hi, sizeof hi);
    g_esp += 12;
}

/* Color_UnpackPremultiplied (0x00207C30, cdecl: float[4], D3DCOLOR; 525 calls a
 * frame): red, green, blue and alpha, each times alpha. The original's
 * arithmetic, with its rounding to single precision (RECOMP_FP_PC). */
extern void sub_00207C30_gen(void);
void sub_00207C30(void)
{
    const int mode = FZ_HOT();
    const uint32_t out = MEM32(g_esp + 4), c = MEM32(g_esp + 8);
    float v[4];

    if (!mode) {
        sub_00207C30_gen();
        return;
    }
    {
        const double unit = MEMF(0x48800C);                         /* 1/255 */
        const double r = RECOMP_FP_PC((double)(int32_t)(c >> 16 & 0xFFu) * unit);
        const double g = RECOMP_FP_PC((double)(int32_t)(c >> 8 & 0xFFu) * unit);
        const float b = (float)RECOMP_FP_PC((double)(int32_t)(c & 0xFFu) * unit);
        const float a = (float)RECOMP_FP_PC((double)(int32_t)(c >> 24) * unit);
        v[0] = (float)RECOMP_FP_PC(r * a);
        v[1] = (float)RECOMP_FP_PC(g * a);
        v[2] = (float)RECOMP_FP_PC((double)b * a);
        v[3] = (float)RECOMP_FP_PC((double)a * a);
    }
    if (mode == 2) {
        sub_00207C30_gen();
        fz_hot_check(FZ_HC_COLOUR, !memcmp(v, (void *)XBOX_PTR(out), sizeof v));
        return;
    }
    memcpy((void *)XBOX_PTR(out), v, sizeof v);
    g_eax = g_edx = out;
    memcpy(&g_ecx, &v[3], sizeof g_ecx);
    g_esp += 4;
}

/* CGame_GetLeadingLocalPlayer (0x000AF920, thiscall): the driver of the car list at +0x18
 * with the lowest place (+0xBC) among those of kind 0 and 3 (+0x14). */
extern void sub_000AF920_gen(void);
void sub_000AF920(void)
{
    const int mode = FZ_HOT();
    const uint32_t list = MEM32(g_ecx + 0x18 + 4), n = MEM32(g_ecx + 0x18 + 0x10);
    int32_t best = 100000;
    uint32_t leader = 0, i;

    if (!mode || (int32_t)n < 0) {
        sub_000AF920_gen();
        return;
    }
    for (i = 0; i < n; i++) {
        const uint32_t driver = MEM32(list + i * 4u), kind = MEM32(driver + 0x14);
        if ((kind == 0u || kind == 3u) && (int32_t)MEM32(driver + 0xBC) < best) {
            best = (int32_t)MEM32(driver + 0xBC);
            leader = driver;
        }
    }
    if (mode == 2) {
        sub_000AF920_gen();
        fz_hot_check(FZ_HC_LEADER, g_eax == leader);
        return;
    }
    g_eax = leader;
    g_esp += 4;
}

/* CarRender_UpdateLooseParts (0x0021E790, thiscall: time step), for each car in
 * each simulation step: CarPart_StepSpring (0x0021D000) for each part of the
 * model, which returns at once unless the part hangs loose (+4 is 1), so it is
 * called for those only; then the antennas (0x001F5100). */
extern void sub_0021D000(void);
extern void sub_0021E790_gen(void);
void sub_0021E790(void)
{
    const uint32_t model = g_ecx, step = MEM32(g_esp + 4);
    int32_t i;

    if (!FZ_HOT() || (int32_t)MEM32(model + 0xBF4) > 0) {
        sub_0021E790_gen();
        return;
    }
    for (i = 0; i < (int32_t)MEM32(model + 0x978); i++) {
        const uint32_t part = MEM32(MEM32(model + 0x970) + (uint32_t)i * 4u);
        if (MEM32(part + 4) == 1u) {
            g_ecx = part;
            PUSH32(g_esp, step);
            PUSH32(g_esp, 0x0021E7B4u);
            sub_0021D000();
        }
    }
    g_esp += 8;
}

/* CXBFont_MeasureText (0x002788E0, thiscall: text, width, height, first line
 * only, most characters; 118 calls a frame): the size of a text at the font's
 * scale (+0x6C). Fonts with a slot in the glyph cache and glyphs found by
 * search (+0x39, 0x00278860) stay with the lifted code. */
static uint32_t fz_glyph(uint32_t font, uint16_t ch)
{
    const uint32_t glyphs = MEM32(font + 0x40);
    return ch > MEM16(font + 0x30) ? glyphs : glyphs + MEM16(MEM32(font + 0x34) + ch * 2u) * 24u;
}

/* The two loops which go through a text row by row ask for the size of each row
 * once they know where the next one starts: CXBFont_DrawTextInRect (0x00279720,
 * next row in ebx) and the height of a wrapped text (0x00278B00, in edi). Both
 * pass "first line only", which GlyphCache_MeasureText (0x00287690) does not
 * get: with a font in the glyph cache every row measures all the rest of the
 * text, 0.8 s a frame for the names of 871 cars. They read the height only,
 * and that is the font's, whatever the text. So: this row alone.
 *
 * The glyph cache ends up the same. A measure moves each glyph to the front of
 * the list of the last used ones; the order that stays is that of each glyph's
 * last place in the text, which lies in the row that is measured last with it,
 * now as before. That holds if the loop gets to the last row: a text that does
 * not scroll (byte +0x278 of the first loop's frame is 0) can end early with
 * an ellipsis, so it is left to the title. A missing glyph is asked for when
 * the text gets to it, in the same order. (The cache holds 1024 glyphs, 0x281FD0;
 * with one too small for the glyphs of a single text it would not be so.)
 *
 * tests/text_rows compares the picture and the cache with the title's. "verify"
 * cannot: the full measure runs last there and leaves the title's cache, and the
 * height does not depend on the text. It shows that this runs, and the height.
 *
 * Returns 1 when done. The width and eax (a glyph is missing), which neither
 * loop reads, are the row's. */
extern void sub_002788E0_gen(void);
static int fz_measure_row(uint32_t font, int mode)
{
    const uint32_t sp = g_esp, from = MEM32(sp), text = MEM32(sp + 4), out_h = MEM32(sp + 12);
    const uint32_t next = from == 0x00279A03u ? g_ebx : from == 0x00278BABu ? g_edi : 0u;
    uint32_t args[6];

    if (next <= text || ((next - text) & 1u) || MEM32(sp + 16) != 1u || MEM32(sp + 20) != 0xFFFFFFFFu)
        return 0;                           /* also the last row: next is 0 */
    if (from == 0x00279A03u && !MEM8(sp + 24u + 0x278u))
        return 0;
    memcpy(args, (void *)XBOX_PTR(sp), sizeof args);
    MEM32(sp + 20) = (next - text) / 2u;
    g_ecx = font;
    sub_002788E0_gen();
    if (mode == 2) {
        const uint32_t height = MEM32(out_h);
        g_esp = sp;
        memcpy((void *)XBOX_PTR(sp), args, sizeof args);
        g_ecx = font;
        sub_002788E0_gen();
        fz_hot_check(FZ_HC_ROW, MEM32(out_h) == height);
    }
    return 1;
}

extern void sub_0027FEB0(void);
void sub_002788E0(void)
{
    const int mode = FZ_HOT();
    const uint32_t font = g_ecx, out_w = MEM32(g_esp + 8), out_h = MEM32(g_esp + 12);
    const uint32_t first_line = MEM32(g_esp + 16);
    uint32_t text = MEM32(g_esp + 4), left = MEM32(g_esp + 20);
    float w = 0.0f, h = 0.0f, x = 0.0f, y;
    uint16_t ch;

    if (!mode || !font || !text || !out_w || !out_h || MEM8(font + 0x39)) {
        sub_002788E0_gen();
        return;
    }
    PUSH32(g_esp, (uint32_t)MEM8(font + 0x70));
    PUSH32(g_esp, 0x002788FBu);
    sub_0027FEB0();                       /* FontCache_GetSlot, cdecl */
    g_esp += 4;
    if (g_eax) {
        if (fz_measure_row(font, mode))
            return;
        g_ecx = font;
        sub_002788E0_gen();
        return;
    }
    y = MEMF(font + 4) + MEMF(font + 0x14);
    y = y * MEMF(font + 0x6C);
    y = y + MEMF(0x486E7C);
    for (ch = MEM16(text); ch && left; ch = MEM16(text)) {
        uint32_t glyph;
        float advance, start;
        text += 2;
        left--;
        if (ch == 10) {
            float line;
            if (first_line)
                break;
            x = 0.0f;
            line = MEMF(font + 4) + MEMF(font + 0x14);
            line = line * MEMF(font + 0x6C);
            line = line + MEMF(0x486E7C);
            y = line + y;
        }
        glyph = fz_glyph(font, ch);
        advance = (float)(int32_t)SMEM16(glyph + 0x14);
        advance = advance + MEMF(font + 0x18);
        advance = advance * MEMF(font + 0x6C);
        start = (float)(int32_t)SMEM16(glyph + 0x10);
        start = start + x;
        x = advance + start;
        if (x > w)
            w = x;
        if (y > h)
            h = y;
    }
    if (mode == 2) {
        g_ecx = font;
        sub_002788E0_gen();
        fz_hot_check(FZ_HC_TEXT, !g_eax && !memcmp(&w, (void *)XBOX_PTR(out_w), 4) && !memcmp(&h, (void *)XBOX_PTR(out_h), 4));
        return;
    }
    MEMF(out_w) = w;
    MEMF(out_h) = h;
    g_eax = 0;
    g_esp += 24;
}

/* ---- the simulation: tyres, contacts, and the driving of the AI ----
 * All of it runs in every step (60 a second, for each car). Every float
 * operation has a statement of its own: single precision after each, as the
 * original's SSE code has it, on 32-bit builds too. */

/* recomp_leaf.h is written for the lifted code, which has these. */
#ifndef XMN_LOAD_SS
#define XMN_LOAD_SS(addr) _mm_load_ss((const float *)XBOX_PTR(addr))
#define XMN_STORE_SS(addr, x) _mm_store_ss((float *)XBOX_PTR(addr), (x))
#define XMN_LOADU(addr) _mm_loadu_ps((const float *)XBOX_PTR(addr))
#endif
#ifndef RECOMP_MEMBASE_DECL
#define RECOMP_MEMBASE_DECL ((void)0)
#endif
#ifdef RECOMP_HOST_SSE
#include "recomp_leaf.h"
#else
#define RECOMP_HOST_SSE
#include "recomp_leaf.h"
#undef RECOMP_HOST_SSE
#endif

static __forceinline void fz_return_x87(double v)
{
    g_fp_top = (g_fp_top + 7u) & 7u;
    g_fp_stack[g_fp_top] = v;
}

/* A float function's end: the value on the x87 stack, or with verify the lifted
 * code's own beside it. args: the bytes the callee pops. */
static void fz_return_float(int mode, int what, void (*lifted)(void), double v, uint32_t args)
{
    if (mode == 2) {
        lifted();
        fz_hot_check(what, !memcmp(&g_fp_stack[g_fp_top], &v, sizeof v));
        return;
    }
    fz_return_x87(v);
    g_esp += 4 + args;
}

/* CCarDynamics_GetLateralFrictionScale (0x000DD220), ..GetBrakeFrictionScale
 * (0x000DD290) and ..GetAccelFrictionScale (0x000DD320), thiscall: the four
 * tyres' tables must hold the same value, or the title reports it (the lifted
 * code does). The original tests each pair through the flags of the FPU. */
static __forceinline int fz_tyres_match(uint32_t car, uint32_t at)
{
    const float v = MEMF(MEM32(car + 0x1128) + at);
    return v == MEMF(MEM32(car + 0x1400) + at) && v == MEMF(MEM32(car + 0x16D8) + at)
        && v == MEMF(MEM32(car + 0x19B0) + at);
}

extern void sub_000DD220_gen(void);
void sub_000DD220(void)
{
    const int mode = FZ_HOT();
    const uint32_t car = g_ecx;
    if (!mode || !fz_tyres_match(car, 0)) {
        sub_000DD220_gen();
        return;
    }
    fz_return_float(mode, FZ_HC_TYRE, sub_000DD220_gen, MEMF(MEM32(car + 0x1128)), 0);
}

extern void sub_000DD290_gen(void);
void sub_000DD290(void)
{
    const int mode = FZ_HOT();
    const uint32_t car = g_ecx;
    double v;
    if (!mode || !fz_tyres_match(car, 4)) {
        sub_000DD290_gen();
        return;
    }
    v = MEMF(car + 0xCB4);
    v = RECOMP_FP_PC(v * MEMF(MEM32(car + 0x1128) + 4));
    v = RECOMP_FP_PC(v * (MEM32(car + 0xC68) ? MEMF(0x486E7C) : MEMF(0x59535C)));     /* ABS on: 1 */
    fz_return_float(mode, FZ_HC_TYRE, sub_000DD290_gen, v, 0);
}

extern void sub_000DD320_gen(void);
void sub_000DD320(void)
{
    const int mode = FZ_HOT();
    const uint32_t car = g_ecx;
    if (!mode || !fz_tyres_match(car, 8) || MEMF(MEM32(car + 0x1128) + 0xC) != MEMF(MEM32(car + 0x16D8) + 0xC)) {
        sub_000DD320_gen();
        return;
    }
    fz_return_float(mode, FZ_HC_TYRE, sub_000DD320_gen, MEMF(car + 0xC60), 0);
}

/* The remainder the original gets from IDIV. Nearly every index here is at most
 * one round too large, so one subtraction does. FZ_RING: sizes it is right for. */
#define FZ_RING(n) ((uint32_t)(n) - 1u < 0x3FFFFFFFu)
static __forceinline uint32_t fz_wrap(uint32_t x, uint32_t n)
{
    if (x < n)
        return x;
    if (x - n < n)
        return x - n;
    return (uint32_t)((int32_t)x % (int32_t)n);
}

/* CRaceCoordinator_GetBufferIndex (0x00250B60, thiscall: waypoint): its slot in
 * the ring around the car (+0x98 slots, the first at +0x30, +0xC0 waypoints
 * behind the car's, +0xBC in use, on a lap of +0x10); outside it, the slot
 * before the first. 0: a size the short way is not right for. */
static __forceinline int fz_line_slot(uint32_t race, uint32_t waypoint, uint32_t *slot)
{
    const uint32_t lap = MEM32(race + 0x10), ring = MEM32(race + 0x98);
    const uint32_t first = MEM32(race + 0x30), behind = MEM32(race + 0xC0);
    uint32_t k;
    if (!FZ_RING(lap) || !FZ_RING(ring))
        return 0;
    k = fz_wrap(lap - MEM32(race + 0x24) + behind + waypoint, lap);
    if ((int32_t)k < (int32_t)MEM32(race + 0xBC) && (int32_t)k >= 0) {
        *slot = fz_wrap(first + ring + k, ring);
        if (*slot != 0xFFFFFFFFu)
            return 1;
    }
    *slot = fz_wrap(first - behind + ring - 1u, ring);
    return 1;
}

extern void sub_00250B60_gen(void);
void sub_00250B60(void)
{
    const int mode = FZ_HOT();
    uint32_t slot;
    if (!mode || !fz_line_slot(g_ecx, MEM32(g_esp + 4), &slot)) {
        sub_00250B60_gen();
        return;
    }
    if (mode == 2) {
        sub_00250B60_gen();
        fz_hot_check(FZ_HC_LINE, g_eax == slot);
        return;
    }
    g_eax = g_edx = slot;                 /* ecx stays: 0x002515A0 counts on it */
    g_esp += 8;
}

/* CRaceCoordinator_GetChi (0x002515A0, thiscall: waypoint): where to drive
 * there, -1 to 1 across the track; and CRacingLine_GetOffset (0x00243F30), the
 * same for a waypoint of any lap. */
extern void sub_002515A0_gen(void);
void sub_002515A0(void)
{
    const int mode = FZ_HOT();
    const uint32_t race = g_ecx;
    uint32_t slot;
    if (!mode || !fz_line_slot(race, MEM32(g_esp + 4), &slot)) {
        sub_002515A0_gen();
        return;
    }
    if (mode != 2) {
        g_eax = g_edx = slot;
        g_ecx = MEM32(race + 0x70);
    }
    fz_return_float(mode, FZ_HC_LINE, sub_002515A0_gen, MEMF(MEM32(race + 0x70) + slot * 4u), 4);
}

/* The waypoint on the lap of the line, negative ones counted from its end. */
static __forceinline uint32_t fz_line_waypoint(uint32_t waypoint, uint32_t lap)
{
    const uint32_t w = fz_wrap(waypoint, lap);
    return (int32_t)w < 0 ? w + lap : w;
}

extern void sub_00243F30_gen(void);
void sub_00243F30(void)
{
    const int mode = FZ_HOT();
    const uint32_t line = g_ecx, lap = MEM32(line + 4), race = MEM32(line + 8);
    uint32_t slot;
    if (!mode || !FZ_RING(lap) || !fz_line_slot(race, fz_line_waypoint(MEM32(g_esp + 4), lap), &slot)) {
        sub_00243F30_gen();
        return;
    }
    if (mode != 2) {
        g_eax = g_edx = slot;
        g_ecx = MEM32(race + 0x70);
    }
    fz_return_float(mode, FZ_HC_LINE, sub_00243F30_gen, MEMF(MEM32(race + 0x70) + slot * 4u), 4);
}

/* A point of the line: the middle of the track at the waypoint (+0x30, +0x44,
 * +0x58: x, z, y) plus the offset times the way across (+0x6C, +0x80, +0x94). */
static __forceinline void fz_line_point(uint32_t race, uint32_t waypoint, uint32_t slot, float p[3])
{
    const uint32_t track = MEM32(race), at = waypoint * 4u;
    const float offset = MEMF(MEM32(race + 0x70) + slot * 4u);
    p[0] = MEMF(MEM32(track + 0x6C) + at) * offset;
    p[1] = MEMF(MEM32(track + 0x94) + at) * offset;
    p[2] = MEMF(MEM32(track + 0x80) + at) * offset;
    p[0] = p[0] + MEMF(MEM32(track + 0x30) + at);
    p[1] = p[1] + MEMF(MEM32(track + 0x58) + at);
    p[2] = p[2] + MEMF(MEM32(track + 0x44) + at);
}

static __forceinline uint32_t fz_float_bits(float v)
{
    uint32_t u;
    memcpy(&u, &v, sizeof u);
    return u;
}

/* The end of a function that fills in a vector and returns where. */
static void fz_return_point(int mode, void (*lifted)(void), uint32_t out, const float p[3], uint32_t args)
{
    if (mode == 2) {
        lifted();
        fz_hot_check(FZ_HC_LINE, !memcmp(p, (void *)XBOX_PTR(out), 12));
        return;
    }
    memcpy((void *)XBOX_PTR(out), p, 12);
    g_eax = g_ecx = out;
    g_edx = fz_float_bits(p[2]);
    g_esp += 4 + args;
}

/* CRacingLine_GetPosition (0x00243F70, thiscall: out, waypoint). The AI's
 * planner asks 20 times for each group of 5 waypoints, of which there are 5. */
extern void sub_00243F70_gen(void);
void sub_00243F70(void)
{
    const int mode = FZ_HOT();
    const uint32_t line = g_ecx, lap = MEM32(line + 4), race = MEM32(line + 8);
    uint32_t w, slot;
    float p[3];
    if (!mode || !FZ_RING(lap)) {
        sub_00243F70_gen();
        return;
    }
    w = fz_line_waypoint(MEM32(g_esp + 8), lap);
    if (!fz_line_slot(race, w, &slot)) {
        sub_00243F70_gen();
        return;
    }
    fz_line_point(race, w, slot, p);
    fz_return_point(mode, sub_00243F70_gen, MEM32(g_esp + 4), p, 8);
}

/* CRacingLine_GetPositionXZ (0x00244030, thiscall: waypoint, out): the same for
 * a waypoint that is on the lap already. */
extern void sub_00244030_gen(void);
void sub_00244030(void)
{
    const int mode = FZ_HOT();
    const uint32_t race = MEM32(g_ecx + 8), w = MEM32(g_esp + 4);
    uint32_t slot;
    float p[3];
    if (!mode || !fz_line_slot(race, w, &slot)) {
        sub_00244030_gen();
        return;
    }
    fz_line_point(race, w, slot, p);
    fz_return_point(mode, sub_00244030_gen, MEM32(g_esp + 8), p, 8);
}

/* CRacingLine_GetDirection (0x00243E80, thiscall: out, waypoint, unused): from
 * a waypoint to the next, of length 1 (0x0026DCE6, D3DXVec3Normalize). For the
 * one class of line there is (table 0x4C8D58), whose length and positions the
 * original asks through the table. */
extern void sub_0026DCE6(void);
extern void sub_00243E80_gen(void);
#ifdef FZ_NATIVE_FILES                    /* the complete form: native/ai_predict.c */
extern void nat_00243E80(void);
void sub_00243E80(void) { nat_00243E80(); }
#else
void sub_00243E80(void)
{
    const int mode = FZ_HOT();
    const uint32_t line = g_ecx, out = MEM32(g_esp + 4), waypoint = MEM32(g_esp + 8);
    const uint32_t lap = MEM32(line + 4), race = MEM32(line + 8), esp = g_esp;
    uint32_t w, next, slot, slot2;
    float a[3], b[3], d[3];
    if (!mode || MEM32(line) != 0x4C8D58u || !FZ_RING(lap)) {
        sub_00243E80_gen();
        return;
    }
    w = fz_line_waypoint(waypoint, lap);
    next = fz_line_waypoint(waypoint + 1u, lap);
    if (!fz_line_slot(race, w, &slot) || !fz_line_slot(race, next, &slot2)) {
        sub_00243E80_gen();
        return;
    }
    fz_line_point(race, w, slot, a);
    fz_line_point(race, next, slot2, b);
    d[0] = b[0] - a[0];
    d[1] = b[1] - a[1];
    d[2] = b[2] - a[2];
    g_esp = esp - 0x3Cu;                  /* as deep as the original's frame */
    memcpy((void *)XBOX_PTR(g_esp + 0x18), d, sizeof d);
    PUSH32(g_esp, esp - 0x3Cu + 0x18u);
    PUSH32(g_esp, esp - 0x3Cu + 0x24u);
    PUSH32(g_esp, 0x00243F0Cu);
    sub_0026DCE6();
    memcpy(d, (void *)XBOX_PTR(esp - 0x3Cu + 0x24u), sizeof d);
    g_esp = esp;
    if (mode == 2)
        g_ecx = line;
    fz_return_point(mode, sub_00243E80_gen, out, d, 12);
}
#endif

/* CSpeedComputer_GetOptimalSpeed (0x002587B0, thiscall: waypoint, top speed,
 * sideways acceleration): the speed of a bend, kept for the last +0x18
 * waypoints (+0x4C which, +0x24 the speed). Nearly every call finds it there.
 * A speed of 0 is reported by the title, so the lifted code returns it. */
static __forceinline int fz_speed_slot(uint32_t computer, uint32_t waypoint, uint32_t *slot)
{
    const uint32_t ring = MEM32(computer + 0x18);
    if (!FZ_RING(ring))
        return 0;
    *slot = !(ring & (ring - 1u)) && (int32_t)waypoint >= 0 ? waypoint & (ring - 1u) : fz_wrap(waypoint, ring);
    return 1;
}

static __forceinline int fz_speed_kept(uint32_t computer, uint32_t waypoint, uint32_t slot, float *speed)
{
    if (MEM32(MEM32(computer + 0x4C) + slot * 4u) != waypoint)
        return 0;
    *speed = MEMF(MEM32(computer + 0x24) + slot * 4u);
    return *speed != 0.0f;
}

extern void sub_002587B0_gen(void);
void sub_002587B0(void)
{
    const int mode = FZ_HOT();
    const uint32_t computer = g_ecx;
    uint32_t slot;
    float speed;
    if (!mode || !fz_speed_slot(computer, MEM32(g_esp + 4), &slot)
        || !fz_speed_kept(computer, MEM32(g_esp + 4), slot, &speed)) {
        sub_002587B0_gen();
        return;
    }
    if (mode != 2) {
        g_ecx = MEM32(computer + 0x24);
        g_edx = slot;
    }
    fz_return_float(mode, FZ_HC_SPEED, sub_002587B0_gen, speed, 12);
}

static __forceinline float fz_speed_at(uint32_t computer, uint32_t waypoint, uint32_t slot, uint32_t top, uint32_t side)
{
    float speed;
    if (fz_speed_kept(computer, waypoint, slot, &speed))
        return speed;
    PUSH32(g_esp, side);
    PUSH32(g_esp, top);
    PUSH32(g_esp, waypoint);
    PUSH32(g_esp, 0x00258B2Eu);
    g_ecx = computer;
    sub_002587B0_gen();
    speed = (float)g_fp_stack[g_fp_top];
    g_fp_top = (g_fp_top + 1u) & 7u;
    return speed;
}

/* CSpeedComputer_GetBrakeAdjustedOptimalSpeed (0x00258A60, thiscall: unused,
 * waypoint, top speed, sideways and braking acceleration): the speed from which
 * the car still brakes for the next 160 m: 40 points, from the far end back.
 * Kept too (+0x88 which waypoint, +0x74 the speed, +0x60 for which braking).
 * 0: something the title reports; the lifted code goes through it again. */
static int fz_brake_speed(uint32_t computer, uint32_t *kept, float *speed)
{
    const uint32_t waypoint = MEM32(g_esp + 8), top = MEM32(g_esp + 12), side = MEM32(g_esp + 16);
    const float top_speed = MEMF(g_esp + 12), braking = MEMF(g_esp + 20);
    const uint32_t points = MEM32(computer + 0x10);
    const float full = MEMF(0x48C754), low = MEMF(0x489588), four = MEMF(0x486F48);
    float here, v = MEMF(0x486E5C), per_top;
    uint32_t slot, at, s, i;

    if (!(top_speed > MEMF(0x486E7C)) || !FZ_RING(points) || !fz_speed_slot(computer, waypoint, &slot))
        return 0;
    *kept = slot;
    if (MEMF(MEM32(computer + 0x60) + slot * 4u) == braking && MEM32(MEM32(computer + 0x88) + slot * 4u) == waypoint) {
        *speed = MEMF(MEM32(computer + 0x74) + slot * 4u);
        g_eax = MEM32(computer + 0x74);
        g_ecx = MEM32(computer + 0x88);
        g_edx = slot;
        return 1;
    }
    here = fz_speed_at(computer, waypoint, slot, top, side);
    at = fz_wrap(points + waypoint + 0x50u, points);
    per_top = MEMF(0x486E7C) / top_speed;
    for (i = 0; i < 40; i++) {
        float bend, slow, time;
        fz_speed_slot(computer, at, &s);
        bend = fz_speed_at(computer, at, s, top, side);
        if (v > bend)
            v = bend;
        if (!(v > MEMF(0x486E50)))
            return 0;
        slow = per_top * bend;
        slow = slow * full;
        slow = slow + low;
        slow = slow * braking;
        time = four / v;
        slow = slow + MEMF(MEM32(computer + 0x38) + s * 4u);          /* the slope */
        slow = slow * time;
        v = v - slow;
        at = fz_wrap(points + at - 2u, points);
    }
    if (here > v)
        here = v;
    MEM32(MEM32(computer + 0x88) + slot * 4u) = at;
    MEMF(MEM32(computer + 0x74) + slot * 4u) = here;
    MEMF(MEM32(computer + 0x60) + slot * 4u) = braking;
    g_eax = slot;
    g_ecx = MEM32(computer + 0x60);
    g_edx = MEM32(computer + 0x74);
    *speed = here;
    return 1;
}

extern void sub_00258A60_gen(void);
#ifdef FZ_NATIVE_FILES                    /* the complete form: native/ai_predict.c */
extern void nat_00258A60(void);
void sub_00258A60(void) { nat_00258A60(); }
#else
void sub_00258A60(void)
{
    const int mode = FZ_HOT();
    const uint32_t computer = g_ecx;
    uint32_t slot;
    float speed;

    if (mode == 2 && MEM32(computer + 0x18) <= 256u) {
        /* both fill the same tables: each starts from the same ones */
        static const uint32_t table[6] = { 0x24, 0x38, 0x4C, 0x60, 0x74, 0x88 };
        static uint32_t before[6][256], after[6][256];
        const uint32_t size = MEM32(computer + 0x18) * 4u;
        int k, same = 1, done;
        for (k = 0; k < 6; k++)
            memcpy(before[k], (void *)XBOX_PTR(MEM32(computer + table[k])), size);
        done = fz_brake_speed(computer, &slot, &speed);
        for (k = 0; k < 6; k++) {
            memcpy(after[k], (void *)XBOX_PTR(MEM32(computer + table[k])), size);
            memcpy((void *)XBOX_PTR(MEM32(computer + table[k])), before[k], size);
        }
        g_ecx = computer;
        sub_00258A60_gen();
        for (k = 0; k < 6; k++)
            same &= !memcmp(after[k], (void *)XBOX_PTR(MEM32(computer + table[k])), size);
        if (done)
            fz_hot_check(FZ_HC_SPEED, same && g_fp_stack[g_fp_top] == speed);
        return;
    }
    if (mode != 1 || !fz_brake_speed(computer, &slot, &speed)) {
        g_ecx = computer;
        sub_00258A60_gen();
        return;
    }
    fz_return_x87(speed);
    g_esp += 24;
}
#endif

/* Tri_TouchesSphere (0x000F20C0, cdecl: polygon, point, radius): is the point,
 * brought onto the polygon's plane (normal +0x10), nearer than the radius to
 * the triangle (corners +4, +8, +0xC)? The distance is Tri_PointDistSq
 * (0x000F1BD0) as recomp_leaf.h has it. */
static __forceinline int fz_triangle_touches(uint32_t poly, const float p[3], double radius, uint32_t scratch)
{
    const uint32_t v0 = MEM32(poly + 4);
    const float nx = MEMF(poly + 0x10), ny = MEMF(poly + 0x14), nz = MEMF(poly + 0x18);
    float dx = p[0] - MEMF(v0), dy = p[1] - MEMF(v0 + 4), dz = p[2] - MEMF(v0 + 8), away, k;
    uint32_t edx;
    dz = nz * dz;
    dy = ny * dy;
    dx = dx * nx;
    away = dz + dy;
    away = away + dx;
    k = nx * away;
    MEMF(scratch) = p[0] - k;
    k = ny * away;
    MEMF(scratch + 4) = p[1] - k;
    k = nz * away;
    MEMF(scratch + 8) = p[2] - k;
    return RECOMP_FP_PC(radius * radius)
         > recomp_leaf_000F1BD0(&edx, 0, scratch, v0, MEM32(poly + 8), MEM32(poly + 0xC));
}

extern void sub_000F20C0_gen(void);
void sub_000F20C0(void)
{
    const int mode = FZ_HOT();
    const uint32_t point = MEM32(g_esp + 8);
    float p[3];
    int touches;
    if (!mode) {
        sub_000F20C0_gen();
        return;
    }
    memcpy(p, (void *)XBOX_PTR(point), sizeof p);
    touches = fz_triangle_touches(MEM32(g_esp + 4), p, MEMF(g_esp + 12), g_esp - 0x24u);
    if (mode == 2) {
        sub_000F20C0_gen();
        fz_hot_check(FZ_HC_TOUCH, g_eax == (uint32_t)touches);
        return;
    }
    g_eax = (uint32_t)touches;
    g_edx = g_esp - 0x48u;
    g_esp += 4;
}

/* Frame_TransformPoint (0x000F9CF0): the point turned by the frame's rotation
 * (+0xC) and moved by its place, the sums in the original's order. */
static __forceinline void fz_frame_point(uint32_t frame, uint32_t v, float p[3])
{
    const uint32_t m = frame + 0xC;
    const float x = MEMF(v), y = MEMF(v + 4), z = MEMF(v + 8);
    float a, b;
    a = MEMF(m + 0x18) * z;
    b = MEMF(m + 0xC) * y;
    a = a + b;
    b = MEMF(m) * x;
    a = a + b;
    p[0] = a + MEMF(frame);
    a = MEMF(m + 0x1C) * z;
    b = MEMF(m + 4) * x;
    a = a + b;
    b = MEMF(m + 0x10) * y;
    a = a + b;
    p[1] = a + MEMF(frame + 4);
    a = MEMF(m + 0x20) * z;
    b = MEMF(m + 8) * x;
    a = a + b;
    b = MEMF(m + 0x14) * y;
    a = a + b;
    p[2] = a + MEMF(frame + 8);
}

/* How far a point lies above the polygon's plane. */
static __forceinline float fz_above_plane(uint32_t poly, const float p[3])
{
    const uint32_t v0 = MEM32(poly + 4);
    float dx = p[0] - MEMF(v0), dy = p[1] - MEMF(v0 + 4), dz = p[2] - MEMF(v0 + 8), away;
    dy = MEMF(poly + 0x14) * dy;
    dz = MEMF(poly + 0x18) * dz;
    away = dy + dz;
    dx = MEMF(poly + 0x10) * dx;
    return away + dx;
}

/* Body_CollideWithPolys (0x000FEAD0, thiscall: polygons, count, time step): the
 * spheres of a body (+0x10C, a radius before each at +0x108, +0x104 of them)
 * against the track. Most calls find nothing, and that is all this one looks
 * for, in the order of the original's own tests: the plane against the body's
 * box, the depth of each sphere, the triangle. The original first works out
 * place and speed of every sphere; here the places wait for the first polygon
 * that passes, and the speeds are not needed. The first sphere that touches
 * hands the call to the lifted code, which starts anew: nothing is written.
 * 1: nothing touches. */
static int fz_body_is_clear(uint32_t body, uint32_t polys, uint32_t count)
{
    enum { MOST = 24 };                   /* the original's room for spheres */
    const uint32_t spheres = MEM32(body + 0x104), frame = body + 4;
    const float deepest = MEMF(0x49CBDC);
    float centre[3], at[MOST][3];
    const float hx = MEMF(body + 0x294), hy = MEMF(body + 0x298), hz = MEMF(body + 0x29C);
    uint32_t i, k, placed = 0;

    if (spheres > MOST)
        return 0;
    fz_frame_point(frame, body + 0x288, centre);
    for (i = 0; i < count; i++) {
        const uint32_t poly = MEM32(polys + i * 4u);
        const double nx = MEMF(poly + 0x10), ny = MEMF(poly + 0x14), nz = MEMF(poly + 0x18);
        const float away = fz_above_plane(poly, centre);
        double a, b, sum;
        float reach, t;
        a = RECOMP_FP_PC(ny * MEMF(body + 0x2C));
        b = RECOMP_FP_PC(nz * MEMF(body + 0x30));
        a = RECOMP_FP_PC(a + b);
        b = RECOMP_FP_PC(MEMF(body + 0x28) * nx);
        a = RECOMP_FP_PC(a + b);
        a = RECOMP_FP_PC(a * hz);
        sum = fabs(a);
        a = RECOMP_FP_PC(nz * MEMF(body + 0x24));
        b = RECOMP_FP_PC(ny * MEMF(body + 0x20));
        a = RECOMP_FP_PC(a + b);
        b = RECOMP_FP_PC(MEMF(body + 0x1C) * nx);
        a = RECOMP_FP_PC(a + b);
        a = RECOMP_FP_PC(a * hy);
        sum = RECOMP_FP_PC(sum + fabs(a));
        a = RECOMP_FP_PC(ny * MEMF(body + 0x14));
        b = RECOMP_FP_PC(nz * MEMF(body + 0x18));
        a = RECOMP_FP_PC(a + b);
        b = RECOMP_FP_PC(nx * MEMF(body + 0x10));
        a = RECOMP_FP_PC(a + b);
        a = RECOMP_FP_PC(a * hx);
        reach = (float)RECOMP_FP_PC(sum + fabs(a));
        t = away - reach;
        if (t > 0.0f)
            continue;
        t = reach + away;
        if (deepest > t)
            continue;
        for (k = 0; k < spheres; k++) {
            const uint32_t sphere = body + 0x108 + k * 0x10u;
            float depth;
            if (k == placed) {
                fz_frame_point(frame, sphere + 4, at[k]);
                placed++;
            }
            depth = fz_above_plane(poly, at[k]);
            depth = depth - MEMF(sphere);
            if (0.0f > depth && depth > deepest
                && fz_triangle_touches(poly, at[k], MEMF(sphere), g_esp - 0x24u))
                return 0;
        }
    }
    return 1;
}

extern void sub_000FEAD0_gen(void);
void sub_000FEAD0(void)
{
    const int mode = FZ_HOT();
    const uint32_t body = g_ecx, asleep = MEM32(MEM32(body) + 4);
    if (!mode || (asleep != 0xA2D20u && (asleep != 0xF3740u || MEM32(body + 0x2D0)))
        || !fz_body_is_clear(body, MEM32(g_esp + 4), MEM32(g_esp + 8))) {
        g_ecx = body;
        sub_000FEAD0_gen();
        return;
    }
    if (mode == 2) {
        sub_000FEAD0_gen();
        fz_hot_check(FZ_HC_CLEAR, !(g_eax & 0xFFu));
        return;
    }
    MEMF(body + 0x2B8) = 0.0f;
    MEMF(body + 0x2BC) = 0.0f;
    MEMF(body + 0x2C0) = 0.0f;
    g_eax &= 0xFFFFFF00u;
    g_esp += 16;
}

/* CCollObj_Integrate (0x000F4300, thiscall: time step) for a loose object that
 * sleeps (+0x2D0; the cones of the track, about 78 a step): with no timer
 * running (+0x304, +0x308) and nothing to give up (+0x38C) the original looks
 * at these words in five functions and changes nothing. */
extern void sub_000F4300_gen(void);
void sub_000F4300(void)
{
    const int mode = FZ_HOT();
    const uint32_t object = g_ecx;
    uint8_t before[0x390];
    if (!mode || !MEM32(object + 0x2D0) || MEM32(object + 0x304) || MEM32(object + 0x308)
        || MEM32(object + 0x38C) || MEM32(MEM32(object) + 4) != 0xF3740u) {
        sub_000F4300_gen();
        return;
    }
    if (mode == 2) {
        memcpy(before, (void *)XBOX_PTR(object), sizeof before);
        sub_000F4300_gen();
        fz_hot_check(FZ_HC_ASLEEP, !memcmp(before, (void *)XBOX_PTR(object), sizeof before));
        return;
    }
    g_eax = MEM32(object + 0x2D0);
    g_esp += 8;
}

/* END hot-equiv */

/* ── "Quit Game" in the title's menus (quit_menu.c) ─────────── */

/* What quit_menu.c calls: the lift keeps the names this file mentions. */
extern void sub_000594D0(void);
extern void sub_000777F0(void);
extern void sub_00077AC0(void);
extern void sub_00079610(void);
extern void sub_0007C8F0(void);
extern void sub_00085100(void);
extern void sub_000851C0(void);
extern void sub_00094E60(void);
extern void sub_000960B0(void);
extern void sub_000975F0(void);
extern void sub_00097610(void);
extern void sub_00124080(void);
extern void sub_001298E0(void);
extern void sub_00129BF0(void);
extern void sub_00196C90(void);
extern void sub_00196FE0(void);
extern void sub_00271B00(void);
extern void sub_00275B00(void);

extern void sub_001935E0_gen(void);
extern void sub_001A2110_gen(void);
extern void sub_001A1060_gen(void);
extern void sub_001988A0_gen(void);
extern void sub_00197420_gen(void);
void sub_001935E0(void) { pc_settings_append(); if (!quit_menu_append()) sub_001935E0_gen(); }
void sub_001A2110(void) { if (!pc_settings_choice() && !quit_menu_choice()) sub_001A2110_gen(); }
void sub_001A1060(void) { if (!quit_menu_answer()) sub_001A1060_gen(); }
void sub_001988A0(void) { if (!quit_menu_front_end()) sub_001988A0_gen(); }
void sub_00197420(void) { if (!quit_menu_popup_input()) sub_00197420_gen(); }

/* ── "PC Settings" in the title's menus (pc_settings_menu.c) ── */

extern void sub_001981A0(void);         /* pc_settings_menu.c calls it */

extern void sub_0015A2F0_gen(void);
extern void sub_0015A5F0_gen(void);
extern void sub_00065E10_gen(void);
extern void sub_00272B10_gen(void);
extern void sub_000500E0_gen(void);
void sub_0015A2F0(void) { sub_0015A2F0_gen(); pc_settings_options(); }
void sub_0015A5F0(void) { pc_settings_input(); sub_0015A5F0_gen(); pc_settings_input_done(); }
void sub_00065E10(void)
{
    const uint32_t from = MEM32(g_esp);
    sub_00065E10_gen();
    if (from == 0x0015A637u)
        pc_settings_button();
}
void sub_00272B10(void) { if (!pc_settings_message()) sub_00272B10_gen(); }

/* What the settings menu can change while the game runs. Each of these is read
 * from its variable where it is used, when its number is below 0; after a change
 * of the settings the ones whose variable is another go back there. The two
 * switches with an "alternate" share the clock that alternates. */
static const struct { const char *name; int *read; } fz_live[] = {
    { "FZ_WORLD_LOD", &fz_world_high }, { "FZ_WORLD_LOD", &fz_near_zones },
    { "FZ_WORLD_LOD", &fz_hold_textures }, { "FZ_WORLD_LOD", &fz_hold_meshes },
    { "FZ_SHORT_VIEW_LIMIT", &fz_world_high },
    { "FZ_VIS_NATIVE", &fz_vis_mode }, { "FZ_VIS_NATIVE", &fz_kick_mode },
    { "FZ_KICKOFF_NATIVE", &fz_vis_mode }, { "FZ_KICKOFF_NATIVE", &fz_kick_mode },
    { "FZ_GEO_STATS", &fz_vis_mode }, { "FZ_GEO_STATS", &fz_kick_mode },
    { "FZ_CAR_LOD", &fz_lod_read }, { "FZ_LOD_SCALE", &fz_lod_read },
    { "FZ_LOD_LOG", &fz_lod_log }, { "FZ_TEX_LOG", &fz_tex_log }, { "FZ_AGC_LOG", &fz_agc_log },
    { "FZ_SYNC_LOG", &fz_sync_log }, { "FZ_AUDIO_DIST_LOG", &fz_dist_log },
    { "FZ_AUDIO_DISTANCE", &fz_dist_mode }, { "FZ_GT4_CARS", &gt4_cars_read },
};

static void fz_settings_again(void)
{
    static char was[sizeof fz_live / sizeof fz_live[0]][16];
    static int before;
    size_t k;
    for (k = 0; k < sizeof fz_live / sizeof fz_live[0]; k++) {
        const char *e = getenv(fz_live[k].name);
        if (!e)
            e = "";
        if (!strncmp(was[k], e, sizeof was[k] - 1))
            continue;
        snprintf(was[k], sizeof was[k], "%s", e);
        if (!before)
            continue;
        *fz_live[k].read = -1;
        if (fz_live[k].read == &fz_vis_mode)
            fz_alt_any = 0;
    }
    if (before) {
        fz_detail_read = 0;
        if (fz_time_step_known)
            fz_time_step_apply("a change of the settings");
        if (fz_dsound_on())
            fz_dsound_fx_again();
    }
    before = 1;
}

/* Frame_Start: once a frame on the title's main thread, the frames a menu runs
 * for its question included. */
void sub_000500E0(void)
{
    static unsigned seen;
    if (recomp_settings_new(&seen))
        fz_settings_again();
    pc_settings_frame();
    sub_000500E0_gen();
}

/* ── Tyres for the loose ground of a course (course_tyres.c) ── */

extern void sub_00082260_gen(void);
extern void sub_00082710_gen(void);
extern void sub_00082940_gen(void);
void sub_00082260(void) { course_tyres_load(MEM32(g_esp + 4u)); sub_00082260_gen(); }
void sub_00082940(void) { course_tyres_load(MEM32(g_esp + 4u)); sub_00082940_gen(); }
void sub_00082710(void) { sub_00082710_gen(); course_tyres_unload(); }

/* ── Best laps of added courses (best_laps.c) ──────────────── */

/* What best_laps.c calls: the lift keeps the names this file mentions. */
extern void sub_00034180(void);
extern void sub_000594D0(void);
extern void sub_00072110(void);
extern void sub_0007AEF0(void);
extern void sub_0007B0A0(void);
extern void sub_0007B880(void);
extern void sub_00099CF0(void);
extern void sub_0009A6F0(void);
extern void sub_0009AE90(void);
extern void sub_000C4180(void);
extern void sub_00275B00(void);
extern void sub_00275B70(void);
extern void sub_002753B0(void);
extern void sub_00331220(void);

extern void sub_0032E1A0_gen(void);
extern void sub_0009A7A0_gen(void);
extern void sub_0009AA60_gen(void);
extern void sub_000A2340_gen(void);
void sub_0032E1A0(void) { best_laps_key(); sub_0032E1A0_gen(); }
void sub_0009A7A0(void) { if (!best_laps_make()) sub_0009A7A0_gen(); }
void sub_0009AA60(void) { best_laps_add(sub_0009AA60_gen); }
void sub_000A2340(void) { best_laps_store(sub_000A2340_gen); }

/* ── Cars drawn as Gran Turismo 4 does (gt4_cars.c) ────────── */

/* What gt4_cars.c calls: the lift keeps the names this file mentions. */
extern void sub_00025800(void);
extern void sub_000594D0(void);
extern void sub_001D8E80(void);
extern void sub_001D8EA0(void);
extern void sub_001DAB10(void);
extern void sub_001F5C30(void);
extern void sub_001F5C70(void);
extern void sub_00215140(void);
extern void sub_00215560(void);
extern void sub_00216840(void);
extern void sub_002188A0(void);
extern void sub_003B78D0(void);
extern void sub_003BAA40(void);
extern void sub_003BB5D0(void);

extern void sub_0021ABF0_gen(void);
void sub_0021ABF0(void)
{
    const uint32_t car = g_ecx, material = MEM32(g_esp + 4u), pass = MEM32(g_esp + 8u), section = MEM32(g_esp + 12u);
    const int both = gt4_cars_before(car, material);
    g_ecx = car;
    sub_0021ABF0_gen();
    if (both) {
        const uint32_t eax = g_eax, ecx = g_ecx, edx = g_edx;
        gt4_cars_after(car, material, pass, section);
        g_eax = eax; g_ecx = ecx; g_edx = edx;
    }
}

/* ── More than 300 cars (car_list.c) ───────────────────────── */

/* What car_list.c calls: the lift keeps the names this file mentions. */
extern void sub_0005BC00(void);
extern void sub_000644A0(void);
extern void sub_001421C0(void);
extern void sub_001BF730(void);
extern void sub_001C0010(void);
extern void sub_0027A7B0(void);
extern void sub_0027AF40(void);
extern void sub_002F8078(void);
extern void sub_0033B9F0(void);
extern void sub_00371F20(void);

extern void sub_0027A960_gen(void);
extern void sub_00044340_gen(void);
extern void sub_00052A00_gen(void);
extern void sub_001F2B10_gen(void);
extern void sub_00056A40_gen(void);
extern void sub_00056B40_gen(void);
extern void sub_0021EBF0_gen(void);
extern void sub_0016B0E0_gen(void);
extern void sub_00058040_gen(void);
extern void sub_00179C40_gen(void);
extern void sub_000550D0_gen(void);
extern void sub_00372280_gen(void);
extern void sub_00371B70_gen(void);
extern void sub_00371870_gen(void);
extern void sub_003718C0_gen(void);
void sub_0027A960(void) { if (!car_list_root()) sub_0027A960_gen(); }
void sub_00044340(void) { sub_00044340_gen(); car_list_loaded(); }
void sub_00052A00(void) { if (!car_list_by_ordinal()) sub_00052A00_gen(); }
void sub_001F2B10(void) { if (!car_list_by_name()) sub_001F2B10_gen(); }
void sub_00056A40(void) { if (!car_list_entry_known()) sub_00056A40_gen(); }
void sub_00056B40(void) { if (!car_list_entry_known()) sub_00056B40_gen(); }
void sub_0021EBF0(void) { if (!car_list_names()) sub_0021EBF0_gen(); }
void sub_0016B0E0(void)
{
    const uint32_t from = MEM32(g_esp);
    sub_0016B0E0_gen();
    g_eax = car_list_bit(g_eax, from);
}
void sub_00058040(void)
{
    const uint32_t from = MEM32(g_esp), to = MEM32(g_esp + 4u);
    sub_00058040_gen();
    car_list_reward(to, from);
}
void sub_00179C40(void)
{
    const uint32_t from = MEM32(g_esp), table = MEM32(g_ecx);
    sub_00179C40_gen();
    if (g_eax & 0xFFu)
        car_list_garage(table, from);
}
void sub_000550D0(void) { car_list_parts(); sub_000550D0_gen(); }
void sub_00372280(void) { if (!car_icons_create()) sub_00372280_gen(); }
void sub_00371B70(void) { car_icons_destroy(); sub_00371B70_gen(); }
void sub_00371870(void) { if (!car_icons_get()) sub_00371870_gen(); }
void sub_003718C0(void) { if (!car_icons_draw()) sub_003718C0_gen(); }

/* ── More tracks than a saved Drivatar knows ────────────────── */

/* CRaceTableCollection_ReadIndex (thiscall, ret 8) reads RTCIndex.bin of a
 * Drivatar. Its "trackStats", one number per track of the track list, take the
 * size they have in the file; CRaceTableCollection_Save (0x2544B0) writes one
 * for every track of today's list, whatever the array holds. A Drivatar saved
 * with 30 tracks and saved again with 32 so gets 8 bytes of the heap behind
 * the array into its file. Tracks that came later have the number they have in
 * a new Drivatar, 0. With as many tracks as in the file nothing changes.
 *   +0x1C the array, +0x20 its length, +0x26 the same as one row of the
 *   matrix, +0x28 tracks in the list. */
extern void sub_00253880_gen(void);
void sub_00253880(void)
{
    const uint32_t set = g_ecx;
    uint32_t result, tracks, known, old, grown, i;
    sub_00253880_gen();
    tracks = MEM32(set + 0x28u);
    known = MEM32(set + 0x20u);
    old = MEM32(set + 0x1Cu);
    if (known >= tracks || !old)
        return;
    result = g_eax;
    grown = fz_guest_cdecl(sub_000594D0, 1, tracks * 4u, 0);
    if (grown) {
        for (i = 0; i < tracks; i++)
            MEM32(grown + 4u * i) = i < known ? MEM32(old + 4u * i) : 0u;
        MEM32(set + 0x1Cu) = grown;
        MEM32(set + 0x20u) = tracks;
        MEM16(set + 0x26u) = (uint16_t)tracks;
        fz_guest_cdecl(sub_00059560, 1, old, 0);
    }
    g_eax = result;
}

/* ── More than 50 track signs ───────────────────────────────── */

/* The track menu (its show function, 0x36AAD0) cuts 50 signs of 108 x 60 out
 * of ico_tracklogo_sm.xpr and takes the one with a track's "icon" of
 * tracklist.xml without a look at the number. The sheet has room for 60. A
 * track with a sign after the 50th got the heap behind the array as its sign,
 * and the title counted references and called functions through that: the heap
 * broke, and the menu hung. The other places that show signs and track maps
 * look at the number themselves.
 *
 * 0x141DC0 (cdecl: sheet, width, height, array, count; returns the texture)
 * adds the places of a sheet to an array. For the track menu it goes on to the
 * end of the sheet; never fewer than the title asks for, and those the title
 * made stay as they are.
 *   array:   +4 the signs, +8 room for (31 bits), +0xC how many
 *   sign:    0x18 bytes: +4 texture, +8 x, +0xC y, +0x10 width, +0x14 height
 *   texture: +0x120 the Direct3D one, 0 if not loaded; +0x138 width, +0x13C height */
#define TRACK_MENU_SHEET 0x0036AB0Bu        /* return addresses in 0x36AAD0 */
#define TRACK_MENU_ROW   0x0036ABCEu
extern void sub_00127B60(void);
extern void sub_00141DC0_gen(void);
extern void sub_00168A30_gen(void);
void sub_00141DC0(void)
{
    const uint32_t from = MEM32(g_esp), width = MEM32(g_esp + 8u), height = MEM32(g_esp + 0xCu);
    const uint32_t array = MEM32(g_esp + 0x10u), first = MEM32(array + 0xCu);
    uint32_t texture, columns, places, made, i;
    sub_00141DC0_gen();
    texture = g_eax;
    if (from != TRACK_MENU_SHEET || !texture || !MEM32(texture + 0x120u) || !width || !height)
        return;
    columns = MEM32(texture + 0x138u) / width;
    places = columns * (MEM32(texture + 0x13Cu) / height);
    made = MEM32(array + 0xCu) - first;
    if (places <= made)
        return;
    if ((MEM32(array + 8u) & 0x7FFFFFFFu) < first + places) {
        const uint32_t ecx = g_ecx;
        g_ecx = array;                      /* thiscall: room for so many, keeps what is there */
        fz_guest_cdecl(sub_00127B60, 1, first + places, 0);
        g_ecx = ecx;
        g_eax = texture;
    }
    if (!MEM32(array + 4u) || (MEM32(array + 8u) & 0x7FFFFFFFu) < first + places)
        return;
    for (i = made; i < places; i++) {
        const uint32_t sign = MEM32(array + 4u) + 0x18u * (first + i);
        MEM32(sign + 4u) = texture;
        MEMF(sign + 8u) = (float)(i % columns * width);
        MEMF(sign + 0xCu) = (float)(i / columns * height);
        MEMF(sign + 0x10u) = (float)width;
        MEMF(sign + 0x14u) = (float)height;
    }
    MEM32(array + 0xCu) = first + places;
}

/* The constructor of a row (thiscall, ret 0x20; third argument the sign, which
 * it copies to +0x28). A track whose sign the array does not have gets a row
 * without one: the title draws nothing where the texture is 0. The menu itself
 * is what 0x36AAD0 loads from its frame right after the call. */
void sub_00168A30(void)
{
    const uint32_t row = g_ecx, sign = MEM32(g_esp + 0xCu);
    uint32_t menu, signs, i;
    if (MEM32(g_esp) != TRACK_MENU_ROW) {
        sub_00168A30_gen();
        return;
    }
    menu = MEM32(g_esp + 0x3Cu);
    signs = MEM32(menu + 0x2868u);
    if (signs && sign >= signs && sign - signs < 0x18u * MEM32(menu + 0x2870u)) {
        sub_00168A30_gen();
        return;
    }
    MEM32(g_esp + 0xCu) = g_esp + 4u;       /* anything that can be read; cleared below */
    sub_00168A30_gen();
    for (i = 0x2Cu; i < 0x40u; i += 4u)
        MEM32(row + i) = 0;
}
/* BEGIN agent-managed:native-entries */
/* Generated from the entry points in src/native. */
extern void sub_00019F60(void);
extern void sub_0003A320(void);
extern void sub_0003FF60(void);
extern void sub_00040D60(void);
extern void sub_00040EB0(void);
extern void sub_000521F0(void);
extern void sub_00052240(void);
extern void sub_00072660(void);
extern void sub_000726E0(void);
extern void sub_00073780(void);
extern void sub_000771A0(void);
extern void sub_000AF490(void);
extern void sub_000B2CD0(void);
extern void sub_000BD9C0(void);
extern void sub_000BE250(void);
extern void sub_000BE2C0(void);
extern void sub_000BF540(void);
extern void sub_000BF650(void);
extern void sub_000C2050(void);
extern void sub_000DBC70(void);
extern void sub_000DC250(void);
extern void sub_000DE870(void);
extern void sub_000E3F60(void);
extern void sub_000E4300(void);
extern void sub_000E5790(void);
extern void sub_000F4300(void);
extern void sub_000F78B0(void);
extern void sub_000F7900(void);
extern void sub_000FEAD0(void);
extern void sub_000FF4F0(void);
extern void sub_001011E0(void);
extern void sub_00101D50(void);
extern void sub_00101E60(void);
extern void sub_001D2270(void);
extern void sub_001D22B0(void);
extern void sub_00227590(void);
extern void sub_002278F0(void);
extern void sub_0023DB80(void);
extern void sub_00241270(void);
extern void sub_0024FA00(void);
extern void sub_002525D0(void);
extern void sub_00258660(void);
extern void sub_0026ED0A(void);
extern void sub_0026FF20(void);
extern void sub_002F881D(void);
extern void sub_003B74D0(void);
extern void sub_003B7800(void);
extern void sub_003B7840(void);
extern void sub_003B7880(void);
extern void sub_003B78D0(void);
extern void sub_003B7940(void);
extern void sub_003B7980(void);
extern void sub_003B79C0(void);
extern void sub_003B7A20(void);
extern void sub_003B7A90(void);
extern void sub_003B7B10(void);
extern void sub_003B7B90(void);
extern void sub_003B7BF0(void);
extern void sub_003B7C40(void);
extern void sub_003B7CA0(void);
extern void sub_003B7D20(void);
extern void sub_003B7D70(void);
extern void sub_003B7E80(void);
extern void sub_003B7EF0(void);
extern void sub_003B7F30(void);
extern void sub_003B80D0(void);
extern void sub_003B87F0(void);
extern void sub_003B8880(void);
extern void sub_003B8920(void);
extern void sub_003B8990(void);
extern void sub_003B89C0(void);
extern void sub_003B8A30(void);
extern void sub_003B8AA0(void);
extern void sub_003B8AC0(void);
extern void sub_003B8AE0(void);
extern void sub_003B8B00(void);
extern void sub_003B8B30(void);
extern void sub_003B8B60(void);
extern void sub_003B8BE0(void);
extern void sub_003B8C30(void);
extern void sub_003BBDF0(void);
extern void sub_003BD490(void);
extern void sub_003BD6C0(void);
extern void sub_003BD990(void);
extern void sub_003C4420(void);
#include "native/native_select.h"
#ifndef FZ_NATIVE_FILES     /* set where src/native is built: CMakeLists.txt, FORZA_NATIVE_ON */
#define nat_000120A0 sub_000120A0_gen
#define nat_00018A70 sub_00018A70_gen
#define nat_00025800 sub_00025800_gen
#define nat_00027FB0 sub_00027FB0_gen
#define nat_00032190 sub_00032190_gen
#define nat_000322A0 sub_000322A0_gen
#define nat_00032AB0 sub_00032AB0_gen
#define nat_000431D0 sub_000431D0_gen
#define nat_0004CA70 sub_0004CA70_gen
#define nat_00057E90 sub_00057E90_gen
#define nat_00075530 sub_00075530_gen
#define nat_000769C0 sub_000769C0_gen
#define nat_00076A00 sub_00076A00_gen
#define nat_00076E80 sub_00076E80_gen
#define nat_00077060 sub_00077060_gen
#define nat_000804B0 sub_000804B0_gen
#define nat_000804E0 sub_000804E0_gen
#define nat_000B0610 sub_000B0610_gen
#define nat_000B0730 sub_000B0730_gen
#define nat_000B0F60 sub_000B0F60_gen
#define nat_000B1B50 sub_000B1B50_gen
#define nat_000B24A0 sub_000B24A0_gen
#define nat_000B2E00 sub_000B2E00_gen
#define nat_000DA050 sub_000DA050_gen
#define nat_000DA1B0 sub_000DA1B0_gen
#define nat_000DA2E0 sub_000DA2E0_gen
#define nat_000DB260 sub_000DB260_gen
#define nat_000DB600 sub_000DB600_gen
#define nat_000DB6E0 sub_000DB6E0_gen
#define nat_000DBAF0 sub_000DBAF0_gen
#define nat_000DC1F0 sub_000DC1F0_gen
#define nat_000DC2F0 sub_000DC2F0_gen
#define nat_000DCA20 sub_000DCA20_gen
#define nat_000DD3A0 sub_000DD3A0_gen
#define nat_000DD6C0 sub_000DD6C0_gen
#define nat_000DE8D0 sub_000DE8D0_gen
#define nat_000DE920 sub_000DE920_gen
#define nat_000DE980 sub_000DE980_gen
#define nat_000DF200 sub_000DF200_gen
#define nat_000DF310 sub_000DF310_gen
#define nat_000DF570 sub_000DF570_gen
#define nat_000DF980 sub_000DF980_gen
#define nat_000DFAF0 sub_000DFAF0_gen
#define nat_000DFB80 sub_000DFB80_gen
#define nat_000DFEB0 sub_000DFEB0_gen
#define nat_000E00B0 sub_000E00B0_gen
#define nat_000E0B70 sub_000E0B70_gen
#define nat_000E0D30 sub_000E0D30_gen
#define nat_000E0F50 sub_000E0F50_gen
#define nat_000E1130 sub_000E1130_gen
#define nat_000E1210 sub_000E1210_gen
#define nat_000E12D0 sub_000E12D0_gen
#define nat_000E1570 sub_000E1570_gen
#define nat_000E1810 sub_000E1810_gen
#define nat_000E1E80 sub_000E1E80_gen
#define nat_000E24A0 sub_000E24A0_gen
#define nat_000E2A00 sub_000E2A00_gen
#define nat_000E2BC0 sub_000E2BC0_gen
#define nat_000E2FA0 sub_000E2FA0_gen
#define nat_000E3150 sub_000E3150_gen
#define nat_000E32E0 sub_000E32E0_gen
#define nat_000E44C0 sub_000E44C0_gen
#define nat_000E4520 sub_000E4520_gen
#define nat_000E4EF0 sub_000E4EF0_gen
#define nat_000E5070 sub_000E5070_gen
#define nat_000E58D0 sub_000E58D0_gen
#define nat_000E5A00 sub_000E5A00_gen
#define nat_000E5CA0 sub_000E5CA0_gen
#define nat_000E5F50 sub_000E5F50_gen
#define nat_000E5FA0 sub_000E5FA0_gen
#define nat_000E6050 sub_000E6050_gen
#define nat_000E6090 sub_000E6090_gen
#define nat_000E6A00 sub_000E6A00_gen
#define nat_000E6FD0 sub_000E6FD0_gen
#define nat_000E75C0 sub_000E75C0_gen
#define nat_000E8320 sub_000E8320_gen
#define nat_000E8450 sub_000E8450_gen
#define nat_000E8C90 sub_000E8C90_gen
#define nat_000E9080 sub_000E9080_gen
#define nat_000E9500 sub_000E9500_gen
#define nat_000E9590 sub_000E9590_gen
#define nat_000F1B20 sub_000F1B20_gen
#define nat_000F3370 sub_000F3370_gen
#define nat_000F48C0 sub_000F48C0_gen
#define nat_000F48F0 sub_000F48F0_gen
#define nat_000F6A70 sub_000F6A70_gen
#define nat_000F6C60 sub_000F6C60_gen
#define nat_000F9BE0 sub_000F9BE0_gen
#define nat_000F9D40 sub_000F9D40_gen
#define nat_000F9DB0 sub_000F9DB0_gen
#define nat_000FA000 sub_000FA000_gen
#define nat_000FAA10 sub_000FAA10_gen
#define nat_000FAAC0 sub_000FAAC0_gen
#define nat_001007F0 sub_001007F0_gen
#define nat_00100820 sub_00100820_gen
#define nat_00100FC0 sub_00100FC0_gen
#define nat_00101230 sub_00101230_gen
#define nat_00101450 sub_00101450_gen
#define nat_001017B0 sub_001017B0_gen
#define nat_00101F60 sub_00101F60_gen
#define nat_001D8D80 sub_001D8D80_gen
#define nat_001D8DC0 sub_001D8DC0_gen
#define nat_001D8E00 sub_001D8E00_gen
#define nat_001D8E40 sub_001D8E40_gen
#define nat_001D8E80 sub_001D8E80_gen
#define nat_001D9EF0 sub_001D9EF0_gen
#define nat_001DA670 sub_001DA670_gen
#define nat_001DA830 sub_001DA830_gen
#define nat_001DAA70 sub_001DAA70_gen
#define nat_001DAB10 sub_001DAB10_gen
#define nat_001FAA60 sub_001FAA60_gen
#define nat_0022DC70 sub_0022DC70_gen
#define nat_0022DF30 sub_0022DF30_gen
#define nat_0022E120 sub_0022E120_gen
#define nat_0022E1A0 sub_0022E1A0_gen
#define nat_0022E7B0 sub_0022E7B0_gen
#define nat_0022EC50 sub_0022EC50_gen
#define nat_0022ECD0 sub_0022ECD0_gen
#define nat_0022EF30 sub_0022EF30_gen
#define nat_0022F840 sub_0022F840_gen
#define nat_0022F880 sub_0022F880_gen
#define nat_0022FBF0 sub_0022FBF0_gen
#define nat_00230F90 sub_00230F90_gen
#define nat_00231DB0 sub_00231DB0_gen
#define nat_0023A2F0 sub_0023A2F0_gen
#define nat_0023A3C0 sub_0023A3C0_gen
#define nat_0023A930 sub_0023A930_gen
#define nat_00242070 sub_00242070_gen
#define nat_00243D80 sub_00243D80_gen
#define nat_00243DB0 sub_00243DB0_gen
#define nat_00244390 sub_00244390_gen
#define nat_0024C070 sub_0024C070_gen
#define nat_0024C680 sub_0024C680_gen
#define nat_0024C760 sub_0024C760_gen
#define nat_0024C900 sub_0024C900_gen
#define nat_0024CB70 sub_0024CB70_gen
#define nat_0024CF30 sub_0024CF30_gen
#define nat_0024D530 sub_0024D530_gen
#define nat_0024D750 sub_0024D750_gen
#define nat_0024D7B0 sub_0024D7B0_gen
#define nat_0024DDD0 sub_0024DDD0_gen
#define nat_0024E080 sub_0024E080_gen
#define nat_0024E140 sub_0024E140_gen
#define nat_0024E2A0 sub_0024E2A0_gen
#define nat_0024FCA0 sub_0024FCA0_gen
#define nat_00250550 sub_00250550_gen
#define nat_00250A50 sub_00250A50_gen
#define nat_00250BC0 sub_00250BC0_gen
#define nat_00256790 sub_00256790_gen
#define nat_003B7500 sub_003B7500_gen
#define nat_003B82C0 sub_003B82C0_gen
#define nat_003BACA0 sub_003BACA0_gen
#define nat_003BACE0 sub_003BACE0_gen
#define nat_003BAD40 sub_003BAD40_gen
#define nat_003BAD90 sub_003BAD90_gen
#define nat_003BADD0 sub_003BADD0_gen
#define nat_003BB080 sub_003BB080_gen
#define nat_003BB4A0 sub_003BB4A0_gen
#define nat_003BB4F0 sub_003BB4F0_gen
#define nat_003BB5D0 sub_003BB5D0_gen
#define nat_003BB970 sub_003BB970_gen
#define nat_003BD810 sub_003BD810_gen
#define nat_003C0290 sub_003C0290_gen
#endif
extern void sub_000120A0_gen(void);
extern void nat_000120A0(void);
void sub_000120A0(void) { nat_000120A0(); }
extern void sub_00018A70_gen(void);
extern void nat_00018A70(void);
void sub_00018A70(void) { nat_00018A70(); }
extern void sub_00025800_gen(void);
extern void nat_00025800(void);
void sub_00025800(void) { nat_00025800(); }
extern void sub_00027FB0_gen(void);
extern void nat_00027FB0(void);
void sub_00027FB0(void) { nat_00027FB0(); }
extern void sub_00032190_gen(void);
extern void nat_00032190(void);
void sub_00032190(void) { nat_00032190(); }
extern void sub_000322A0_gen(void);
extern void nat_000322A0(void);
void sub_000322A0(void) { nat_000322A0(); }
extern void sub_00032AB0_gen(void);
extern void nat_00032AB0(void);
void sub_00032AB0(void) { nat_00032AB0(); }
extern void sub_000431D0_gen(void);
extern void nat_000431D0(void);
void sub_000431D0(void) { nat_000431D0(); }
extern void sub_0004CA70_gen(void);
extern void nat_0004CA70(void);
void sub_0004CA70(void) { nat_0004CA70(); }
extern void sub_00057E90_gen(void);
extern void nat_00057E90(void);
void sub_00057E90(void) { nat_00057E90(); }
extern void sub_00075530_gen(void);
extern void nat_00075530(void);
void sub_00075530(void) { nat_00075530(); }
extern void sub_000769C0_gen(void);
extern void nat_000769C0(void);
void sub_000769C0(void) { nat_000769C0(); }
extern void sub_00076A00_gen(void);
extern void nat_00076A00(void);
void sub_00076A00(void) { nat_00076A00(); }
extern void sub_00076E80_gen(void);
extern void nat_00076E80(void);
void sub_00076E80(void) { nat_00076E80(); }
extern void sub_00077060_gen(void);
extern void nat_00077060(void);
void sub_00077060(void) { nat_00077060(); }
extern void sub_000804B0_gen(void);
extern void nat_000804B0(void);
void sub_000804B0(void) { nat_000804B0(); }
extern void sub_000804E0_gen(void);
extern void nat_000804E0(void);
void sub_000804E0(void) { nat_000804E0(); }
extern void sub_000B0610_gen(void);
extern void nat_000B0610(void);
void sub_000B0610(void) { nat_000B0610(); }
extern void sub_000B0730_gen(void);
extern void nat_000B0730(void);
void sub_000B0730(void) { nat_000B0730(); }
extern void sub_000B0F60_gen(void);
extern void nat_000B0F60(void);
void sub_000B0F60(void) { nat_000B0F60(); }
extern void sub_000B1B50_gen(void);
extern void nat_000B1B50(void);
void sub_000B1B50(void) { nat_000B1B50(); }
extern void sub_000B24A0_gen(void);
extern void nat_000B24A0(void);
void sub_000B24A0(void) { nat_000B24A0(); }
extern void sub_000B2E00_gen(void);
extern void nat_000B2E00(void);
/* Race_AdvanceTime, once a frame while the race's clock runs: never in a menu or
 * a pause. The D-pad steers the car then, and up or down beside it must not end
 * the steering (input_latch.h). 250 ms: longer than a slow frame. */
extern void xbox_InputLatchDiagonals(uint32_t ms);
void sub_000B2E00(void) { xbox_InputLatchDiagonals(250); nat_000B2E00(); }
extern void sub_000DA050_gen(void);
extern void nat_000DA050(void);
void sub_000DA050(void) { nat_000DA050(); }
extern void sub_000DA1B0_gen(void);
extern void nat_000DA1B0(void);
void sub_000DA1B0(void) { nat_000DA1B0(); }
extern void sub_000DA2E0_gen(void);
extern void nat_000DA2E0(void);
void sub_000DA2E0(void) { nat_000DA2E0(); }
extern void sub_000DB260_gen(void);
extern void nat_000DB260(void);
void sub_000DB260(void) { nat_000DB260(); }
extern void sub_000DB600_gen(void);
extern void nat_000DB600(void);
void sub_000DB600(void) { nat_000DB600(); }
extern void sub_000DB6E0_gen(void);
extern void nat_000DB6E0(void);
void sub_000DB6E0(void) { nat_000DB6E0(); }
extern void sub_000DBAF0_gen(void);
extern void nat_000DBAF0(void);
void sub_000DBAF0(void) { nat_000DBAF0(); }
extern void sub_000DC1F0_gen(void);
extern void nat_000DC1F0(void);
void sub_000DC1F0(void) { nat_000DC1F0(); }
extern void sub_000DC2F0_gen(void);
extern void nat_000DC2F0(void);
void sub_000DC2F0(void) { nat_000DC2F0(); }
extern void sub_000DCA20_gen(void);
extern void nat_000DCA20(void);
void sub_000DCA20(void) { nat_000DCA20(); }
extern void sub_000DD3A0_gen(void);
extern void nat_000DD3A0(void);
void sub_000DD3A0(void) { nat_000DD3A0(); }
extern void sub_000DD6C0_gen(void);
extern void nat_000DD6C0(void);
void sub_000DD6C0(void) { nat_000DD6C0(); }
extern void sub_000DE8D0_gen(void);
extern void nat_000DE8D0(void);
void sub_000DE8D0(void) { nat_000DE8D0(); }
extern void sub_000DE920_gen(void);
extern void nat_000DE920(void);
void sub_000DE920(void) { nat_000DE920(); }
extern void sub_000DE980_gen(void);
extern void nat_000DE980(void);
void sub_000DE980(void) { nat_000DE980(); }
extern void sub_000DF200_gen(void);
extern void nat_000DF200(void);
void sub_000DF200(void) { nat_000DF200(); }
extern void sub_000DF310_gen(void);
extern void nat_000DF310(void);
void sub_000DF310(void) { nat_000DF310(); }
extern void sub_000DF570_gen(void);
extern void nat_000DF570(void);
void sub_000DF570(void) { nat_000DF570(); }
extern void sub_000DF980_gen(void);
extern void nat_000DF980(void);
void sub_000DF980(void) { nat_000DF980(); }
extern void sub_000DFAF0_gen(void);
extern void nat_000DFAF0(void);
void sub_000DFAF0(void) { nat_000DFAF0(); }
extern void sub_000DFB80_gen(void);
extern void nat_000DFB80(void);
void sub_000DFB80(void) { nat_000DFB80(); }
extern void sub_000DFEB0_gen(void);
extern void nat_000DFEB0(void);
void sub_000DFEB0(void) { nat_000DFEB0(); }
extern void sub_000E00B0_gen(void);
extern void nat_000E00B0(void);
void sub_000E00B0(void) { nat_000E00B0(); }
extern void sub_000E0B70_gen(void);
extern void nat_000E0B70(void);
void sub_000E0B70(void) { nat_000E0B70(); }
extern void sub_000E0D30_gen(void);
extern void nat_000E0D30(void);
void sub_000E0D30(void) { nat_000E0D30(); }
extern void sub_000E0F50_gen(void);
extern void nat_000E0F50(void);
void sub_000E0F50(void) { nat_000E0F50(); }
extern void sub_000E1130_gen(void);
extern void nat_000E1130(void);
void sub_000E1130(void) { nat_000E1130(); }
extern void sub_000E1210_gen(void);
extern void nat_000E1210(void);
void sub_000E1210(void) { nat_000E1210(); }
extern void sub_000E12D0_gen(void);
extern void nat_000E12D0(void);
void sub_000E12D0(void) { nat_000E12D0(); }
extern void sub_000E1570_gen(void);
extern void nat_000E1570(void);
void sub_000E1570(void) { nat_000E1570(); }
extern void sub_000E1810_gen(void);
extern void nat_000E1810(void);
void sub_000E1810(void) { nat_000E1810(); }
extern void sub_000E1E80_gen(void);
extern void nat_000E1E80(void);
void sub_000E1E80(void) { nat_000E1E80(); }
extern void sub_000E24A0_gen(void);
extern void nat_000E24A0(void);
void sub_000E24A0(void) { nat_000E24A0(); }
extern void sub_000E2A00_gen(void);
extern void nat_000E2A00(void);
void sub_000E2A00(void) { nat_000E2A00(); }
extern void sub_000E2BC0_gen(void);
extern void nat_000E2BC0(void);
void sub_000E2BC0(void) { nat_000E2BC0(); }
extern void sub_000E2FA0_gen(void);
extern void nat_000E2FA0(void);
void sub_000E2FA0(void) { nat_000E2FA0(); }
extern void sub_000E3150_gen(void);
extern void nat_000E3150(void);
void sub_000E3150(void) { nat_000E3150(); }
extern void sub_000E32E0_gen(void);
extern void nat_000E32E0(void);
void sub_000E32E0(void) { nat_000E32E0(); }
extern void sub_000E44C0_gen(void);
extern void nat_000E44C0(void);
void sub_000E44C0(void) { nat_000E44C0(); }
extern void sub_000E4520_gen(void);
extern void nat_000E4520(void);
void sub_000E4520(void) { nat_000E4520(); }
extern void sub_000E4EF0_gen(void);
extern void nat_000E4EF0(void);
void sub_000E4EF0(void) { nat_000E4EF0(); }
extern void sub_000E5070_gen(void);
extern void nat_000E5070(void);
void sub_000E5070(void) { nat_000E5070(); }
extern void sub_000E58D0_gen(void);
extern void nat_000E58D0(void);
void sub_000E58D0(void) { nat_000E58D0(); }
extern void sub_000E5A00_gen(void);
extern void nat_000E5A00(void);
void sub_000E5A00(void) { nat_000E5A00(); }
extern void sub_000E5CA0_gen(void);
extern void nat_000E5CA0(void);
void sub_000E5CA0(void) { nat_000E5CA0(); }
extern void sub_000E5F50_gen(void);
extern void nat_000E5F50(void);
void sub_000E5F50(void) { nat_000E5F50(); }
extern void sub_000E5FA0_gen(void);
extern void nat_000E5FA0(void);
void sub_000E5FA0(void) { nat_000E5FA0(); }
extern void sub_000E6050_gen(void);
extern void nat_000E6050(void);
void sub_000E6050(void) { nat_000E6050(); }
extern void sub_000E6090_gen(void);
extern void nat_000E6090(void);
void sub_000E6090(void) { nat_000E6090(); }
extern void sub_000E6A00_gen(void);
extern void nat_000E6A00(void);
void sub_000E6A00(void) { nat_000E6A00(); }
extern void sub_000E6FD0_gen(void);
extern void nat_000E6FD0(void);
void sub_000E6FD0(void) { nat_000E6FD0(); }
extern void sub_000E75C0_gen(void);
extern void nat_000E75C0(void);
void sub_000E75C0(void) { nat_000E75C0(); }
extern void sub_000E8320_gen(void);
extern void nat_000E8320(void);
void sub_000E8320(void) { nat_000E8320(); }
extern void sub_000E8450_gen(void);
extern void nat_000E8450(void);
void sub_000E8450(void) { nat_000E8450(); }
extern void sub_000E8C90_gen(void);
extern void nat_000E8C90(void);
void sub_000E8C90(void) { nat_000E8C90(); }
extern void sub_000E9080_gen(void);
extern void nat_000E9080(void);
void sub_000E9080(void) { nat_000E9080(); }
extern void sub_000E9500_gen(void);
extern void nat_000E9500(void);
void sub_000E9500(void) { nat_000E9500(); }
extern void sub_000E9590_gen(void);
extern void nat_000E9590(void);
void sub_000E9590(void) { nat_000E9590(); }
extern void sub_000F1B20_gen(void);
extern void nat_000F1B20(void);
void sub_000F1B20(void) { nat_000F1B20(); }
extern void sub_000F3370_gen(void);
extern void nat_000F3370(void);
void sub_000F3370(void) { nat_000F3370(); }
extern void sub_000F48C0_gen(void);
extern void nat_000F48C0(void);
void sub_000F48C0(void) { nat_000F48C0(); }
extern void sub_000F48F0_gen(void);
extern void nat_000F48F0(void);
void sub_000F48F0(void) { nat_000F48F0(); }
extern void sub_000F6A70_gen(void);
extern void nat_000F6A70(void);
void sub_000F6A70(void) { nat_000F6A70(); }
extern void sub_000F6C60_gen(void);
extern void nat_000F6C60(void);
void sub_000F6C60(void) { nat_000F6C60(); }
extern void sub_000F9BE0_gen(void);
extern void nat_000F9BE0(void);
void sub_000F9BE0(void) { nat_000F9BE0(); }
extern void sub_000F9D40_gen(void);
extern void nat_000F9D40(void);
void sub_000F9D40(void) { nat_000F9D40(); }
extern void sub_000F9DB0_gen(void);
extern void nat_000F9DB0(void);
void sub_000F9DB0(void) { nat_000F9DB0(); }
extern void sub_000FA000_gen(void);
extern void nat_000FA000(void);
void sub_000FA000(void) { nat_000FA000(); }
extern void sub_000FAA10_gen(void);
extern void nat_000FAA10(void);
void sub_000FAA10(void) { nat_000FAA10(); }
extern void sub_000FAAC0_gen(void);
extern void nat_000FAAC0(void);
void sub_000FAAC0(void) { nat_000FAAC0(); }
extern void sub_001007F0_gen(void);
extern void nat_001007F0(void);
void sub_001007F0(void) { nat_001007F0(); }
extern void sub_00100820_gen(void);
extern void nat_00100820(void);
void sub_00100820(void) { nat_00100820(); }
extern void sub_00100FC0_gen(void);
extern void nat_00100FC0(void);
void sub_00100FC0(void) { nat_00100FC0(); }
extern void sub_00101230_gen(void);
extern void nat_00101230(void);
void sub_00101230(void) { nat_00101230(); }
extern void sub_00101450_gen(void);
extern void nat_00101450(void);
void sub_00101450(void) { nat_00101450(); }
extern void sub_001017B0_gen(void);
extern void nat_001017B0(void);
void sub_001017B0(void) { nat_001017B0(); }
extern void sub_00101F60_gen(void);
extern void nat_00101F60(void);
void sub_00101F60(void) { nat_00101F60(); }
extern void sub_001D8D80_gen(void);
extern void nat_001D8D80(void);
void sub_001D8D80(void) { nat_001D8D80(); }
extern void sub_001D8DC0_gen(void);
extern void nat_001D8DC0(void);
void sub_001D8DC0(void) { nat_001D8DC0(); }
extern void sub_001D8E00_gen(void);
extern void nat_001D8E00(void);
void sub_001D8E00(void) { nat_001D8E00(); }
extern void sub_001D8E40_gen(void);
extern void nat_001D8E40(void);
void sub_001D8E40(void) { nat_001D8E40(); }
extern void sub_001D8E80_gen(void);
extern void nat_001D8E80(void);
void sub_001D8E80(void) { nat_001D8E80(); }
extern void sub_001D9EF0_gen(void);
extern void nat_001D9EF0(void);
void sub_001D9EF0(void) { nat_001D9EF0(); }
extern void sub_001DA670_gen(void);
extern void nat_001DA670(void);
void sub_001DA670(void) { nat_001DA670(); }
extern void sub_001DA830_gen(void);
extern void nat_001DA830(void);
void sub_001DA830(void) { nat_001DA830(); }
extern void sub_001DAA70_gen(void);
extern void nat_001DAA70(void);
void sub_001DAA70(void) { nat_001DAA70(); }
extern void sub_001DAB10_gen(void);
extern void nat_001DAB10(void);
void sub_001DAB10(void) { nat_001DAB10(); }
extern void sub_001FAA60_gen(void);
extern void nat_001FAA60(void);
void sub_001FAA60(void) { nat_001FAA60(); }
extern void sub_0022DC70_gen(void);
extern void nat_0022DC70(void);
void sub_0022DC70(void) { nat_0022DC70(); }
extern void sub_0022DF30_gen(void);
extern void nat_0022DF30(void);
void sub_0022DF30(void) { nat_0022DF30(); }
extern void sub_0022E120_gen(void);
extern void nat_0022E120(void);
void sub_0022E120(void) { nat_0022E120(); }
extern void sub_0022E1A0_gen(void);
extern void nat_0022E1A0(void);
void sub_0022E1A0(void) { nat_0022E1A0(); }
extern void sub_0022E7B0_gen(void);
extern void nat_0022E7B0(void);
void sub_0022E7B0(void) { nat_0022E7B0(); }
extern void sub_0022EC50_gen(void);
extern void nat_0022EC50(void);
void sub_0022EC50(void) { nat_0022EC50(); }
extern void sub_0022ECD0_gen(void);
extern void nat_0022ECD0(void);
void sub_0022ECD0(void) { nat_0022ECD0(); }
extern void sub_0022EF30_gen(void);
extern void nat_0022EF30(void);
void sub_0022EF30(void) { nat_0022EF30(); }
extern void sub_0022F840_gen(void);
extern void nat_0022F840(void);
void sub_0022F840(void) { nat_0022F840(); }
extern void sub_0022F880_gen(void);
extern void nat_0022F880(void);
void sub_0022F880(void) { nat_0022F880(); }
extern void sub_0022FBF0_gen(void);
extern void nat_0022FBF0(void);
void sub_0022FBF0(void) { nat_0022FBF0(); }
extern void sub_00230F90_gen(void);
extern void nat_00230F90(void);
void sub_00230F90(void) { nat_00230F90(); }
extern void sub_00231DB0_gen(void);
extern void nat_00231DB0(void);
void sub_00231DB0(void) { nat_00231DB0(); }
extern void sub_0023A2F0_gen(void);
extern void nat_0023A2F0(void);
void sub_0023A2F0(void) { nat_0023A2F0(); }
extern void sub_0023A3C0_gen(void);
extern void nat_0023A3C0(void);
void sub_0023A3C0(void) { nat_0023A3C0(); }
extern void sub_0023A930_gen(void);
extern void nat_0023A930(void);
void sub_0023A930(void) { nat_0023A930(); }
extern void sub_00242070_gen(void);
extern void nat_00242070(void);
void sub_00242070(void) { nat_00242070(); }
extern void sub_00243D80_gen(void);
extern void nat_00243D80(void);
void sub_00243D80(void) { nat_00243D80(); }
extern void sub_00243DB0_gen(void);
extern void nat_00243DB0(void);
void sub_00243DB0(void) { nat_00243DB0(); }
extern void sub_00244390_gen(void);
extern void nat_00244390(void);
void sub_00244390(void) { nat_00244390(); }
extern void sub_0024C070_gen(void);
extern void nat_0024C070(void);
void sub_0024C070(void) { nat_0024C070(); }
extern void sub_0024C680_gen(void);
extern void nat_0024C680(void);
void sub_0024C680(void) { nat_0024C680(); }
extern void sub_0024C760_gen(void);
extern void nat_0024C760(void);
void sub_0024C760(void) { nat_0024C760(); }
extern void sub_0024C900_gen(void);
extern void nat_0024C900(void);
void sub_0024C900(void) { nat_0024C900(); }
extern void sub_0024CB70_gen(void);
extern void nat_0024CB70(void);
void sub_0024CB70(void) { nat_0024CB70(); }
extern void sub_0024CF30_gen(void);
extern void nat_0024CF30(void);
void sub_0024CF30(void) { nat_0024CF30(); }
extern void sub_0024D530_gen(void);
extern void nat_0024D530(void);
void sub_0024D530(void) { nat_0024D530(); }
extern void sub_0024D750_gen(void);
extern void nat_0024D750(void);
void sub_0024D750(void) { nat_0024D750(); }
extern void sub_0024D7B0_gen(void);
extern void nat_0024D7B0(void);
void sub_0024D7B0(void) { nat_0024D7B0(); }
extern void sub_0024DDD0_gen(void);
extern void nat_0024DDD0(void);
void sub_0024DDD0(void) { nat_0024DDD0(); }
extern void sub_0024E080_gen(void);
extern void nat_0024E080(void);
void sub_0024E080(void) { nat_0024E080(); }
extern void sub_0024E140_gen(void);
extern void nat_0024E140(void);
void sub_0024E140(void) { nat_0024E140(); }
extern void sub_0024E2A0_gen(void);
extern void nat_0024E2A0(void);
void sub_0024E2A0(void) { nat_0024E2A0(); }
extern void sub_0024FCA0_gen(void);
extern void nat_0024FCA0(void);
void sub_0024FCA0(void) { nat_0024FCA0(); }
extern void sub_00250550_gen(void);
extern void nat_00250550(void);
void sub_00250550(void) { nat_00250550(); }
extern void sub_00250A50_gen(void);
extern void nat_00250A50(void);
void sub_00250A50(void) { nat_00250A50(); }
extern void sub_00250BC0_gen(void);
extern void nat_00250BC0(void);
void sub_00250BC0(void) { nat_00250BC0(); }
extern void sub_00256790_gen(void);
extern void nat_00256790(void);
void sub_00256790(void) { nat_00256790(); }
extern void sub_003B7500_gen(void);
extern void nat_003B7500(void);
void sub_003B7500(void) { nat_003B7500(); }
extern void sub_003B82C0_gen(void);
extern void nat_003B82C0(void);
void sub_003B82C0(void) { nat_003B82C0(); }
extern void sub_003BACA0_gen(void);
extern void nat_003BACA0(void);
void sub_003BACA0(void) { nat_003BACA0(); }
extern void sub_003BACE0_gen(void);
extern void nat_003BACE0(void);
void sub_003BACE0(void) { nat_003BACE0(); }
extern void sub_003BAD40_gen(void);
extern void nat_003BAD40(void);
void sub_003BAD40(void) { nat_003BAD40(); }
extern void sub_003BAD90_gen(void);
extern void nat_003BAD90(void);
void sub_003BAD90(void) { nat_003BAD90(); }
extern void sub_003BADD0_gen(void);
extern void nat_003BADD0(void);
void sub_003BADD0(void) { nat_003BADD0(); }
extern void sub_003BB080_gen(void);
extern void nat_003BB080(void);
void sub_003BB080(void) { nat_003BB080(); }
extern void sub_003BB4A0_gen(void);
extern void nat_003BB4A0(void);
void sub_003BB4A0(void) { nat_003BB4A0(); }
extern void sub_003BB4F0_gen(void);
extern void nat_003BB4F0(void);
void sub_003BB4F0(void) { nat_003BB4F0(); }
extern void sub_003BB5D0_gen(void);
extern void nat_003BB5D0(void);
void sub_003BB5D0(void) { nat_003BB5D0(); }
extern void sub_003BB970_gen(void);
extern void nat_003BB970(void);
void sub_003BB970(void) { nat_003BB970(); }
extern void sub_003BD810_gen(void);
extern void nat_003BD810(void);
void sub_003BD810(void) { nat_003BD810(); }
extern void sub_003C0290_gen(void);
extern void nat_003C0290(void);
void sub_003C0290(void) { nat_003C0290(); }
/* END agent-managed:native-entries */
