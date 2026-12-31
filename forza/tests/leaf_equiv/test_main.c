/* Leaf equivalence test: every leaf of recomp_leaf.h, inline at a call site
 * as the game's build puts it, against the lifted function it replaces.
 *
 * Both run from the same state on synthetic inputs (random floats of many
 * kinds, special values, values at integers and halves, aliased pointers,
 * random constants) under each x87 precision and rounding direction and with
 * the host's flush-to-zero and denormals-are-zero off and on. What a caller
 * can see afterwards must be the same bits: the general and SSE registers
 * (except those the declaration calls dead), esp, ebp, the x87 stack (top,
 * result and the values below it), control and status words, the guest's and
 * the host's MXCSR, the data the pointers reach and the caller's frame. Not
 * compared: the stack below the caller's stack pointer, the argument area (the
 * callee's), and the exception flags of the host's MXCSR, which no lifted code
 * can read. Two different NaNs are equal only in a floating-point result.
 *
 *     leaf_equiv [iterations per mode] [control word 7F, 27F or 37F]
 *                                           exit 0: all equal */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <float.h>
#include <math.h>
#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif
#include "recomp_types.h"
#include "leaf_case.h"

/* The runtime's register file, which the lifted code and the callers use. */
RECOMP_TLS uint32_t g_eax, g_ecx, g_edx, g_esp, g_ebx, g_esi, g_edi, g_ebp, g_seh_ebp;
RECOMP_TLS double g_fp_stack[8];
RECOMP_TLS int g_fp_top;
RECOMP_TLS uint16_t g_fp_control_word = 0x027F;
RECOMP_TLS int g_fp_cmp;
RECOMP_TLS uint16_t g_fp_cc;
RECOMP_TLS uint32_t g_mxcsr = 0x1F80;
RECOMP_TLS int g_df;
RECOMP_TLS uint32_t g_eflags;
RECOMP_TLS uint32_t g_fs_base;
RECOMP_TLS RecompXmm g_xmm0, g_xmm1, g_xmm2, g_xmm3, g_xmm4, g_xmm5, g_xmm6, g_xmm7;
ptrdiff_t g_xbox_mem_offset;
int32_t g_xbox_guest_cpu_preempt;
void xbox_GuestCpuPreempt(uint32_t va) { (void)va; }

/* What the lifted callees of some leaves (the C runtime's error paths: an
 * indirect call, a debug service) refer to. A leaf test never reaches them. */
uint32_t g_xbox_code_lo, g_xbox_code_hi;
volatile uint32_t g_icall_trace[ICALL_TRACE_SIZE];
volatile uint32_t g_icall_trace_idx;
volatile uint64_t g_icall_count;
static void unreachable(const char *what, uint32_t va)
{
    printf("reached %s (%08X): the leaf test cannot follow it\n", what, (unsigned)va);
    exit(3);
}
void recomp_debug_service(uint32_t service, uint32_t arg_va) { (void)arg_va; unreachable("debug service", service); }
void recomp_icall_fail_log(uint32_t va) { unreachable("an indirect call", va); }
void recomp_icall_not_code_log(uint32_t va) { unreachable("an indirect call", va); }
recomp_func_t recomp_lookup(uint32_t va) { unreachable("an indirect call", va); return 0; }
recomp_func_t recomp_lookup_kernel(uint32_t va) { unreachable("a kernel call", va); return 0; }
recomp_func_t recomp_lookup_manual(uint32_t va) { unreachable("an indirect call", va); return 0; }

#define GUEST_SIZE   0x01000000u      /* guest 0 .. 16 MB: data, constants, stack */
#define DATA         0x00800000u
#define DATA_SIZE    0x400u
#define STACK_TOP    0x00E00000u      /* esp at the call */
#define STACK_LOW    (STACK_TOP - 0x1000u)
#define STACK_HIGH   (STACK_TOP + 0x200u)
#define MARKS        3                /* x87 values the caller holds below its arguments */
#define KINDS        8
#define HOLDS_NANS(kind) ((kind) == 3 || (kind) == 4)

static uint8_t *guest;

typedef struct Mode {
    uint16_t control;        /* the guest's x87 control word */
    uint32_t host, mxcsr;    /* the host's MXCSR (always to nearest) and the guest's */
} Mode;

static uint64_t rng = 0x9E3779B97F4A7C15ull;
static uint32_t rnd(void)
{
    rng ^= rng << 13;
    rng ^= rng >> 7;
    rng ^= rng << 17;
    return (uint32_t)(rng >> 16);
}
static double unit(void) { return rnd() / 4294967296.0; }

static float f_of(uint32_t u) { float f; memcpy(&f, &u, 4); return f; }

static float special(void)
{
    static const uint32_t bits[] = {
        0x00000000u, 0x80000000u, 0x7F800000u, 0xFF800000u, 0x7FC00000u, 0xFFC00001u,
        0x7FA00000u /* signalling */, 0x00000001u, 0x807FFFFFu, 0x00800000u, 0x7F7FFFFFu,
        0xFF7FFFFFu, 0x3F800000u, 0xBF800000u, 0x3F800001u, 0x3F7FFFFFu, 0x34000000u };
    return f_of(bits[rnd() % (sizeof bits / sizeof bits[0])]);
}

/* Zeros, subnormals and the smallest normal numbers, of either sign. */
static float tiny(void)
{
    uint32_t sign = rnd() << 31;
    switch (rnd() % 4) {
    case 0: return f_of(sign);
    case 1: return f_of(sign | (rnd() & 0x007FFFFFu));
    case 2: return f_of(sign | (0x00800000u + (rnd() & 0x01FFFFFFu)));
    default: return f_of(sign | (0x1E000000u + (rnd() & 0x03FFFFFFu)));   /* tiny squares */
    }
}

/* A float of the iteration's kind. */
static float value(int kind)
{
    switch (kind) {
    case 0: case 6: return (float)(unit() * 20.0 - 10.0);  /* 6: also no aliasing */
    case 1: return (float)((int)(rnd() % 7) - 3);                 /* ties, zeros */
    case 2: return (float)((unit() * 2.0 - 1.0) * pow(10.0, unit() * 60.0 - 30.0));
    case 3: return rnd() % 4 ? (float)(unit() * 4.0 - 2.0) : special();
    case 4: return f_of(rnd());                                   /* any bits */
    case 7: return rnd() % 3 ? tiny() : (float)(unit() * 4.0 - 2.0);
    default: return (float)(unit() * 2.0 - 1.0);
    }
}

/* A double where a conversion to an integer has its edges: at and beside
 * integers, halves and the powers of two that bound the integer types, the
 * infinities, zeros and subnormals. */
static double edge(void)
{
    static const double at[] = { 0.0, 1.0, 2.0, 3.0, 255.0, 65536.0, 8388608.0, 16777216.0,
        1073741824.0, 2147483647.0, 2147483648.0, 4294967295.0, 4294967296.0, 4503599627370496.0,
        9007199254740992.0, 4611686018427387904.0, 9223372036854775808.0, 18446744073709551616.0 };
    static const double off[] = { 0.0, 0.0, 0.5, -0.5, 0.25, 0.75, 1.0, -1.0, 1.5 };
    double v;
    switch (rnd() % 8) {
    case 0: case 1: case 2: v = at[rnd() % (sizeof at / sizeof at[0])]; break;
    case 3: v = (double)(rnd() % 1000); break;
    case 4: v = (double)rnd(); break;
    case 5: v = (double)(((uint64_t)rnd() << 32 | rnd()) >> (rnd() % 63 + 1)); break;
    case 6: v = ldexp(1.0 + unit(), -(int)(rnd() % 1074)); break;    /* down to the subnormals */
    default: v = rnd() % 4 ? unit() : rnd() % 2 ? INFINITY : ldexp(1.0 + unit(), (int)(rnd() % 1023)); break;
    }
    v += off[rnd() % (sizeof off / sizeof off[0])];
    if (rnd() % 3 == 0) v = nextafter(v, rnd() % 2 ? INFINITY : -INFINITY);
    return rnd() % 2 ? v : -v;
}

static void fill_data(int kind)
{
    uint32_t a;
    for (a = 0; a < DATA_SIZE; a += 4) {
        float f = value(kind);
        memcpy(guest + DATA + a, &f, 4);
    }
    if (kind == 5) {
        /* unit vectors, a few ulps off: the "already normalized" paths */
        for (a = 0; a + 16 <= DATA_SIZE; a += 16) {
            float v[4];
            double n;
            int i, dims = 2 + (int)(rnd() % 2);
            memcpy(v, guest + DATA + a, 16);
            for (n = 0, i = 0; i < dims; i++) n += (double)v[i] * v[i];
            n = sqrt(n);
            for (i = 0; i < dims && n > 0; i++) {
                uint32_t u;
                v[i] = (float)(v[i] / n);
                memcpy(&u, &v[i], 4);
                u += (rnd() % 5) - 2;
                memcpy(&v[i], &u, 4);
            }
            memcpy(guest + DATA + a, v, 16);
        }
    }
}

/* Constants: ordinary values, and special ones only with inputs of kind 3
 * and 4 (the only ones that hold NaNs from the start). */
static float const_value(int kind)
{
    static const float pick[] = { 1.0f, 0.5f, 2.0f, -1e-5f, 1e-5f, 1e-6f, 1e-3f, 0.0f, -0.0f, 1e-12f };
    uint32_t k = rnd() % 12;
    if (k < 10) return pick[k];
    return k == 10 || !HOLDS_NANS(kind) ? value(0) : special();
}

typedef struct State {
    uint32_t gpr[6], esp, ebp, seh_ebp;
    RecompXmm xmm[8];
    int fp_top, fp_cmp;
    uint16_t control, status;
    uint32_t mxcsr, host;
    double fp[8];                  /* from the top */
    uint8_t data[DATA_SIZE];
    uint8_t frame[STACK_HIGH - STACK_TOP];
} State;

static RecompXmm *xmm_reg(int i)
{
    RecompXmm *r[8] = { &g_xmm0, &g_xmm1, &g_xmm2, &g_xmm3, &g_xmm4, &g_xmm5, &g_xmm6, &g_xmm7 };
    return r[i];
}

static void host_mode(const Mode *m)
{
#if defined(_M_IX86)
    unsigned int cw;
    _controlfp_s(&cw, (m->control & 0x300u) == 0 ? _PC_24 : (m->control & 0x300u) == 0x200u ? _PC_53 : _PC_64,
                 _MCW_PC);
#endif
    _mm_setcsr(m->host);
}

static void host_plain(void)
{
#if defined(_M_IX86)
    unsigned int cw;
    _controlfp_s(&cw, _PC_53, _MCW_PC);
#endif
    _mm_setcsr(0x1F80u);
}

static void set_regs(const State *s)
{
    int i;
    g_eax = s->gpr[0]; g_ecx = s->gpr[1]; g_edx = s->gpr[2];
    g_ebx = s->gpr[3]; g_esi = s->gpr[4]; g_edi = s->gpr[5];
    g_ebp = s->ebp; g_seh_ebp = s->seh_ebp;
    for (i = 0; i < 8; i++) *xmm_reg(i) = s->xmm[i];
    g_fp_top = s->fp_top;
    for (i = 0; i < 8; i++) memcpy(&g_fp_stack[(s->fp_top + i) & 7], &s->fp[i], 8);
    g_fp_control_word = s->control;
    g_fp_cc = s->status;
    g_fp_cmp = s->fp_cmp;
    g_mxcsr = s->mxcsr;
    g_df = 0;
}

static void capture(State *s, int arg_bytes)
{
    int i;
    s->gpr[0] = g_eax; s->gpr[1] = g_ecx; s->gpr[2] = g_edx;
    s->gpr[3] = g_ebx; s->gpr[4] = g_esi; s->gpr[5] = g_edi;
    s->esp = g_esp; s->ebp = g_ebp; s->seh_ebp = g_seh_ebp;
    for (i = 0; i < 8; i++) s->xmm[i] = *xmm_reg(i);
    s->fp_top = g_fp_top;
    for (i = 0; i < 8; i++) memcpy(&s->fp[i], &g_fp_stack[(g_fp_top + i) & 7], 8);
    s->control = g_fp_control_word;
    s->status = g_fp_cc;
    s->fp_cmp = g_fp_cmp;
    s->mxcsr = g_mxcsr;
    memcpy(s->data, guest + DATA, DATA_SIZE);
    memset(s->frame, 0, sizeof s->frame);
    memcpy(s->frame + arg_bytes, guest + STACK_TOP + arg_bytes, sizeof s->frame - arg_bytes);
}

static uint8_t snapshot[STACK_HIGH - STACK_LOW];
static uint8_t snapshot_data[DATA_SIZE];

/* One side: from the start state to what it leaves. */
static void run_side(const LeafCase *c, const Mode *mode, const State *start, void (*side)(void),
                     int lifted, State *end)
{
    memcpy(guest + STACK_LOW, snapshot, sizeof snapshot);
    memcpy(guest + DATA, snapshot_data, DATA_SIZE);
    set_regs(start);
    g_esp = STACK_TOP;
    if (lifted) {                    /* entered as a call does */
        const uint32_t ret = 0x00001234u;
        g_esp -= 4;
        memcpy(guest + g_esp, &ret, 4);
    }
    host_mode(mode);
    side();
    end->host = _mm_getcsr();
    host_plain();
    capture(end, c->arg_bytes);
}

static const char *reg_name[14] = { "eax", "ecx", "edx", "ebx", "esi", "edi",
    "xmm0", "xmm1", "xmm2", "xmm3", "xmm4", "xmm5", "xmm6", "xmm7" };

/* how often each path a native leaf marks was taken (RECOMP_LEAF_COVER) */
unsigned leaf_cover[32];

static int bit_count(uint64_t v) { int n = 0; for (; v; v &= v - 1) n++; return n; }

static int is_nan32(uint32_t u) { return (u & 0x7F800000u) == 0x7F800000u && (u & 0x007FFFFFu); }

enum { SAME = 0, DIFFERENT = 1, WHICH_NAN = 2 /* a result that is a NaN in both */,
       STATUS = 4 /* only the x87 status word */ };

/* What differs, in why: a set of the values above. */
static int differ(const LeafCase *c, const State *a, const State *b, char *why, size_t n)
{
    int i, k, seen = SAME, result = c->result_kind == LEAF_FP;
#define NOTE(...) snprintf(why + strlen(why), n - strlen(why), __VA_ARGS__)
    why[0] = 0;
    for (i = 0; i < 6; i++)
        if (!(c->dead >> i & 1) && a->gpr[i] != b->gpr[i]) {
            NOTE("%s %08X/%08X ", reg_name[i], a->gpr[i], b->gpr[i]);
            seen |= DIFFERENT;
        }
    for (i = 0; i < 8; i++)
        for (k = 0; k < 4; k++) {
            uint32_t x = a->xmm[i].u[k], y = b->xmm[i].u[k];
            if ((c->dead >> (6 + i) & 1) || x == y) continue;
            NOTE("%s[%d] %08X/%08X ", reg_name[6 + i], k, x, y);
            seen |= (c->floats >> (6 + i) & 1) && is_nan32(x) && is_nan32(y) ? WHICH_NAN : DIFFERENT;
        }
    if (a->esp != b->esp) { NOTE("esp %08X/%08X ", a->esp, b->esp); seen |= DIFFERENT; }
    if (a->ebp != b->ebp || a->seh_ebp != b->seh_ebp) { NOTE("ebp "); seen |= DIFFERENT; }
    if (a->fp_top != b->fp_top) { NOTE("fp_top %d/%d ", a->fp_top, b->fp_top); seen |= DIFFERENT; }
    if (result && memcmp(&a->fp[0], &b->fp[0], 8)) {
        NOTE("st0 %.17g/%.17g ", a->fp[0], b->fp[0]);
        seen |= a->fp[0] != a->fp[0] && b->fp[0] != b->fp[0] ? WHICH_NAN : DIFFERENT;
    }
    if (memcmp(&a->fp[result], &b->fp[result], MARKS * sizeof a->fp[0])) {
        NOTE("x87 values below ");
        seen |= DIFFERENT;
    }
    if (a->control != b->control) { NOTE("control word "); seen |= DIFFERENT; }
    if (a->mxcsr != b->mxcsr) { NOTE("mxcsr "); seen |= DIFFERENT; }
    if ((a->host ^ b->host) & 0xFFC0u) { NOTE("host mxcsr %04X/%04X ", a->host, b->host); seen |= DIFFERENT; }
    if (a->status != b->status || a->fp_cmp != b->fp_cmp) {
        NOTE("status %04X/%04X ", a->status, b->status);
        seen |= STATUS;
    }
    for (i = 0; i < DATA_SIZE; i += 4) {
        uint32_t x, y;
        memcpy(&x, a->data + i, 4); memcpy(&y, b->data + i, 4);
        if (x != y) {
            NOTE("data+%X %08X/%08X ", i, x, y);
            seen |= DIFFERENT;
        }
    }
    if (memcmp(a->frame, b->frame, sizeof a->frame)) { NOTE("frame "); seen |= DIFFERENT; }
#undef NOTE
    return seen;
}

static int arg_count(const char *args, char kinds[8])
{
    int n = 0;
    const char *p = args;
    while (*p && n < 8) {
        if (!strncmp(p, "stack:u32", 9)) kinds[n++] = 'u';
        else if (!strncmp(p, "stack:float", 11)) kinds[n++] = 'f';
        else if (!strncmp(p, "stack:double", 12)) kinds[n++] = 'd';
        else if (!strncmp(p, "st0", 3)) kinds[n++] = 's';
        else if (!strncmp(p, "esp", 3)) kinds[n++] = 'e';
        p = strchr(p, ' ');
        if (!p) break;
        p++;
    }
    return n;
}

/* Per leaf over all modes. */
typedef struct Tally {
    uint64_t runs, which_nan, status, outcomes;
    int bad, shown;
    unsigned cover[32];
} Tally;

static void run_case(const LeafCase *c, int iterations, const Mode *mode, Tally *t)
{
    static const uint32_t bufs[4] = { DATA, DATA + 0x100, DATA + 0x200, DATA + 0x304 };
    static State start, lifted, native;
    char kinds[8], why[2048];
    int nargs = arg_count(c->args, kinds), it, variant;
    memset(leaf_cover, 0, sizeof leaf_cover);
    for (it = 0; it < iterations; it++) {
        uint32_t off = 0, ptrs[8];
        double st0 = 0.0;
        int i, d, kind = (int)(rnd() % KINDS), first = (int)(rnd() % 4);
        fill_data(kind);
        for (i = 0; i < c->const_count; i++) {
            float f = const_value(kind);
            memcpy(guest + c->consts[i], &f, 4);
        }
        for (i = 0; i < (int)(STACK_HIGH - STACK_LOW); i += 4) {
            uint32_t r = rnd();
            memcpy(guest + STACK_LOW + i, &r, 4);
        }
        for (i = 0; i < nargs; i++) {
            if (kinds[i] == 'u') {
                if (kind == 6) ptrs[i] = bufs[(first + i) % 4];  /* each its own buffer */
                else ptrs[i] = (i && kinds[i - 1] == 'u' && rnd() % 5 == 0) ? ptrs[i - 1] : bufs[rnd() % 4];
                memcpy(guest + STACK_TOP + off, &ptrs[i], 4);
                off += 4;
            } else if (kinds[i] == 'f') {
                float f = rnd() % 3 ? value(kind) : value(0) * 7.0f;
                memcpy(guest + STACK_TOP + off, &f, 4);
                off += 4;
            } else if (kinds[i] == 'd') {
                double v = rnd() % 2 ? edge() : (double)value(kind) * (rnd() % 2 ? 1.0 : 1e6 * unit());
                memcpy(guest + STACK_TOP + off, &v, 8);
                off += 8;
            } else if (kinds[i] == 'e') {
                ptrs[i] = 0;                  /* the stack pointer: no value to make */
            } else {
                st0 = rnd() % 2 ? edge() : (double)value(kind) * (rnd() % 2 ? 1.0 : pow(2.0, unit() * 70.0));
            }
        }
        for (i = 0; i < 6; i++)
            start.gpr[i] = c->reads >> i & 1 ? bufs[rnd() % 4] : rnd();
        start.ebp = start.seh_ebp = STACK_TOP + 0x40;
        for (i = 0; i < 8; i++) {
            int k;
            for (k = 0; k < 4; k++) start.xmm[i].u[k] = rnd();
        }
        /* the arguments on the x87 stack, the caller's values below them, and
         * other values in the registers that are free */
        start.fp_top = (int)(rnd() % 8);
        for (i = 0; i < 8; i++) start.fp[i] = (double)value(0) + unit();
        if (c->fp_args) start.fp[0] = st0;
        start.control = mode->control;
        start.status = (uint16_t)(rnd() & 0x4700u);
        start.fp_cmp = (int)(rnd() % 4) - 1;
        start.mxcsr = mode->mxcsr;
        memcpy(snapshot, guest + STACK_LOW, sizeof snapshot);
        memcpy(snapshot_data, guest + DATA, DATA_SIZE);

        run_side(c, mode, &start, c->lifted, 1, &lifted);
        for (variant = 0; variant < LEAF_CALLERS; variant++) {
            run_side(c, mode, &start, c->native[variant], 0, &native);
            t->runs++;
            d = differ(c, &lifted, &native, why, sizeof why);
            if (d & WHICH_NAN) t->which_nan++;
            if (d & STATUS) t->status++;
            if (d & DIFFERENT) {
                if (t->shown++ < 6)
                    printf("  %08X control %04X host %04X, caller %s, input kind %d, st0 %.17g: %s\n", c->addr,
                           mode->control, mode->host, leaf_caller_name[variant], kind, st0, why);
                t->bad++;
            }
        }
        {
            /* a rough picture of the paths taken: eax 0, 1 or other; data
             * written; all of it zeros; ecx a pointer argument; a NaN result */
            uint32_t sig = lifted.gpr[0] == 0 ? 0u : lifted.gpr[0] == 1 ? 1u : 2u, w, zero = 1;
            int changed = 0;
            for (i = 0; i < DATA_SIZE; i += 4) {
                if (memcmp(lifted.data + i, snapshot_data + i, 4)) {
                    memcpy(&w, lifted.data + i, 4);
                    changed = 1;
                    zero &= w == 0;
                }
            }
            sig |= changed ? 4u : 0u;
            sig |= changed && zero ? 8u : 0u;
            for (i = 0; i < nargs; i++)
                if (kinds[i] == 'u' && lifted.gpr[1] == ptrs[i]) sig |= 16u;
            sig |= c->result_kind == LEAF_FP && lifted.fp[0] != lifted.fp[0] ? 32u : 0u;
            t->outcomes |= 1ull << sig;
        }
    }
    for (int k = 0; k < 32; k++) t->cover[k] += leaf_cover[k];
}

int main(int argc, char **argv)
{
    static const uint16_t words[3] = { 0x007F, 0x027F, 0x037F };
    static Tally tally[64];
    int iterations = argc > 1 ? atoi(argv[1]) : 5000, bad = 0, modes = 0, i, p, rc, flush;
    unsigned only = argc > 2 ? (unsigned)strtoul(argv[2], NULL, 16) : 0;
#if defined(_WIN32)
    void *at = NULL;
#if defined(RECOMP_FIXED_BASE)
    at = (void *)(uintptr_t)RECOMP_FIXED_BASE;
#endif
    guest = VirtualAlloc(at, GUEST_SIZE, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    if (!guest || (at && guest != (uint8_t *)at)) {
        printf("cannot map guest memory\n");
        return 2;
    }
#else
    guest = aligned_alloc(4096, GUEST_SIZE);
#endif
    g_xbox_mem_offset = (ptrdiff_t)(uintptr_t)guest;
    if (iterations < 1 || leaf_case_count < 1 || leaf_case_count > 64) {
        printf("nothing to test\n");
        return 2;
    }
    host_plain();
    for (p = 0; p < 3; p++) {
        if (only && words[p] != only) continue;
        for (rc = 0; rc < 4; rc++) {
            for (flush = 0; flush < 4; flush++) {
                const uint32_t bits = (flush & 1 ? 0x8000u : 0u) | (flush & 2 ? 0x0040u : 0u);
                Mode mode;
                mode.control = (uint16_t)(words[p] | rc << 10);
                mode.host = 0x1F80u | bits;
                mode.mxcsr = 0x1F80u | bits | (uint32_t)rc << 13;
                modes++;
                for (i = 0; i < leaf_case_count; i++)
                    run_case(&leaf_cases[i], iterations, &mode, &tally[i]);
            }
        }
    }
    if (!modes) {
        printf("control word %X is not one of 7F, 27F, 37F\n", only);
        return 2;
    }
    for (i = 0; i < leaf_case_count; i++) {
        const Tally *t = &tally[i];
        const LeafCase *c = &leaf_cases[i];
        const int status_dead = (int)(c->dead >> 14 & 1);
        printf("%08X: %llu comparisons in %d modes, %d differ, %llu in the status word%s, "
               "%llu in which NaN the result is, %d outcome classes\n", c->addr,
               (unsigned long long)t->runs, modes, t->bad, (unsigned long long)t->status,
               t->status && status_dead ? " (not read by any caller)" : "",
               (unsigned long long)t->which_nan, bit_count(t->outcomes));
        for (int k = 0; k < 32; k++)
            if (t->cover[k]) printf("  path %d: %u\n", k, t->cover[k]);
        bad += t->bad > 0 || (t->status && !status_dead);
    }
    printf(bad ? "FAIL: %d of %d leaves differ\n" : "PASS: %d of %d leaves differ\n", bad, leaf_case_count);
    return bad ? 1 : 0;
}
