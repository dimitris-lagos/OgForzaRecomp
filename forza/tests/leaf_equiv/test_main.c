/* Leaf equivalence test: every leaf of recomp_leaf.h, inline at a call site
 * as the game's build puts it, against the lifted function it replaces.
 *
 * Both run from the same state on synthetic inputs (random floats of many
 * kinds, special values, aliased pointers, random constants) under each x87
 * precision and with SSE flush-to-zero off and on. What a caller can see
 * afterwards must be the same bits: the general and SSE registers (except
 * those the declaration calls dead), esp, ebp, the x87 stack top and result,
 * the data the pointers reach and the caller's frame. Not compared: the stack
 * below the caller's stack pointer and the argument area (the callee's), and
 * the x87 condition codes (compiled code reads them only right after a compare).
 *
 *     leaf_equiv [iterations per mode]      exit 0: all equal */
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

static uint8_t *guest;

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

/* A float of the iteration's kind. */
static float value(int kind)
{
    switch (kind) {
    case 0: case 6: return (float)(unit() * 20.0 - 10.0);  /* 6: also no aliasing */
    case 1: return (float)((int)(rnd() % 7) - 3);                 /* ties, zeros */
    case 2: return (float)((unit() * 2.0 - 1.0) * pow(10.0, unit() * 60.0 - 30.0));
    case 3: return rnd() % 4 ? (float)(unit() * 4.0 - 2.0) : special();
    case 4: return f_of(rnd());                                   /* any bits */
    default: return (float)(unit() * 2.0 - 1.0);
    }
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
    return k == 10 || (kind != 3 && kind != 4) ? value(0) : special();
}

typedef struct State {
    uint32_t gpr[6], esp, ebp, seh_ebp;
    RecompXmm xmm[8];
    int fp_top;
    double fp0;
    uint8_t data[DATA_SIZE];
    uint8_t frame[STACK_HIGH - STACK_TOP];
} State;

static RecompXmm *xmm_reg(int i)
{
    RecompXmm *r[8] = { &g_xmm0, &g_xmm1, &g_xmm2, &g_xmm3, &g_xmm4, &g_xmm5, &g_xmm6, &g_xmm7 };
    return r[i];
}

static void set_regs(const State *s)
{
    int i;
    g_eax = s->gpr[0]; g_ecx = s->gpr[1]; g_edx = s->gpr[2];
    g_ebx = s->gpr[3]; g_esi = s->gpr[4]; g_edi = s->gpr[5];
    g_ebp = s->ebp; g_seh_ebp = s->seh_ebp;
    for (i = 0; i < 8; i++) *xmm_reg(i) = s->xmm[i];
    g_fp_top = s->fp_top;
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
    s->fp0 = g_fp_stack[g_fp_top & 7];
    memcpy(s->data, guest + DATA, DATA_SIZE);
    memset(s->frame, 0, sizeof s->frame);
    memcpy(s->frame + arg_bytes, guest + STACK_TOP + arg_bytes, sizeof s->frame - arg_bytes);
}

static const char *reg_name[14] = { "eax", "ecx", "edx", "ebx", "esi", "edi",
    "xmm0", "xmm1", "xmm2", "xmm3", "xmm4", "xmm5", "xmm6", "xmm7" };

/* how often each path a native leaf marks was taken (RECOMP_LEAF_COVER) */
unsigned leaf_cover[32];

static int bit_count(uint64_t v) { int n = 0; for (; v; v &= v - 1) n++; return n; }

static int is_nan32(uint32_t u) { return (u & 0x7F800000u) == 0x7F800000u && (u & 0x007FFFFFu); }

/* Two words: 0 equal, 1 different, 2 both NaNs (which NaN, see run_case). */
static int word_differs(uint32_t x, uint32_t y)
{
    return x == y ? 0 : is_nan32(x) && is_nan32(y) ? 2 : 1;
}

/* What differs, in why; returns 0 equal, 1 different, 2 different only in
 * which NaN some words hold. */
static int differ(const LeafCase *c, const State *a, const State *b, char *why, size_t n)
{
    int i, k, d, real = 0, nan = 0;
#define NOTE(...) snprintf(why + strlen(why), n - strlen(why), __VA_ARGS__)
#define SEEN(x) do { int d_ = (x); real |= d_ == 1; nan |= d_ == 2; } while (0)
    why[0] = 0;
    for (i = 0; i < 6; i++)
        if (!(c->dead >> i & 1) && (d = word_differs(a->gpr[i], b->gpr[i])) != 0) {
            NOTE("%s %08X/%08X ", reg_name[i], a->gpr[i], b->gpr[i]);
            SEEN(d);
        }
    for (i = 0; i < 8; i++)
        for (k = 0; k < 4; k++)
            if (!(c->dead >> (6 + i) & 1) && (d = word_differs(a->xmm[i].u[k], b->xmm[i].u[k])) != 0) {
                NOTE("%s[%d] %08X/%08X ", reg_name[6 + i], k, a->xmm[i].u[k], b->xmm[i].u[k]);
                SEEN(d);
            }
    if (a->esp != b->esp) { NOTE("esp %08X/%08X ", a->esp, b->esp); SEEN(1); }
    if (a->ebp != b->ebp || a->seh_ebp != b->seh_ebp) { NOTE("ebp "); SEEN(1); }
    if (a->fp_top != b->fp_top) { NOTE("fp_top %d/%d ", a->fp_top, b->fp_top); SEEN(1); }
    if (c->result_kind == LEAF_FP && memcmp(&a->fp0, &b->fp0, 8)) {
        NOTE("st0 %.9g/%.9g ", a->fp0, b->fp0);
        SEEN(a->fp0 != a->fp0 && b->fp0 != b->fp0 ? 2 : 1);
    }
    for (i = 0; i < DATA_SIZE; i += 4) {
        uint32_t x, y;
        memcpy(&x, a->data + i, 4); memcpy(&y, b->data + i, 4);
        if ((d = word_differs(x, y)) != 0) {
            NOTE("data+%X %08X/%08X ", i, x, y);
            SEEN(d);
        }
    }
    if (memcmp(a->frame, b->frame, sizeof a->frame)) { NOTE("frame "); SEEN(1); }
#undef NOTE
#undef SEEN
    return real ? 1 : nan ? 2 : 0;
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

static uint8_t snapshot[STACK_HIGH - STACK_LOW];
static uint8_t snapshot_data[DATA_SIZE];

static int run_case(const LeafCase *c, int iterations, int pc, int ftz)
{
    static const uint32_t bufs[4] = { DATA, DATA + 0x100, DATA + 0x200, DATA + 0x304 };
    char kinds[8], why[512];
    int nargs = arg_count(c->args, kinds), it, bad = 0, nan_choice = 0, variant;
    uint64_t signatures = 0;
    memset(leaf_cover, 0, sizeof leaf_cover);
    for (it = 0; it < iterations; it++) {
        State start, lifted, native;
        uint32_t off = 0, ptrs[8];
        double st0 = 0.0;
        int i, d, kind = (int)(rnd() % 7), first = (int)(rnd() % 4);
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
                double d = (double)value(kind) * (rnd() % 2 ? 1.0 : 1e6 * unit());
                memcpy(guest + STACK_TOP + off, &d, 8);
                off += 8;
            } else if (kinds[i] == 'e') {
                ptrs[i] = 0;                  /* the stack pointer: no value to make */
            } else {
                st0 = (double)value(kind) * (rnd() % 2 ? 1.0 : pow(2.0, unit() * 70.0));
            }
        }
        for (i = 0; i < 6; i++)
            start.gpr[i] = c->reads >> i & 1 ? bufs[rnd() % 4] : rnd();
        start.ebp = start.seh_ebp = STACK_TOP + 0x40;
        for (i = 0; i < 8; i++) {
            int k;
            for (k = 0; k < 4; k++) start.xmm[i].u[k] = rnd();
        }
        start.fp_top = (int)(rnd() % 8);
        for (i = 0; i < 8; i++) g_fp_stack[i] = value(0);
        memcpy(snapshot, guest + STACK_LOW, sizeof snapshot);
        memcpy(snapshot_data, guest + DATA, DATA_SIZE);

        for (variant = 0; variant < 2; variant++) {
            double fp_saved[8];
            memcpy(fp_saved, g_fp_stack, sizeof fp_saved);
            /* the lifted function, entered as a call does */
            set_regs(&start);
            g_fp_stack[start.fp_top & 7] = st0;
            g_esp = STACK_TOP - 4;
            memcpy(guest + g_esp, &(uint32_t){ 0x00001234u }, 4);
            c->lifted();
            capture(&lifted, c->arg_bytes);
            /* the inline C, at a call site */
            memcpy(guest + STACK_LOW, snapshot, sizeof snapshot);
            memcpy(guest + DATA, snapshot_data, DATA_SIZE);
            memcpy(g_fp_stack, fp_saved, sizeof fp_saved);
            set_regs(&start);
            g_fp_stack[start.fp_top & 7] = st0;
            g_esp = STACK_TOP;
            (variant ? c->native_global : c->native_named)();
            capture(&native, c->arg_bytes);
            memcpy(guest + STACK_LOW, snapshot, sizeof snapshot);
            memcpy(guest + DATA, snapshot_data, DATA_SIZE);
            memcpy(g_fp_stack, fp_saved, sizeof fp_saved);
            /* Two NaNs met in one SSE add or multiply: the hardware gives the
             * first. The lifted code leaves that order to the compiler, which
             * may swap the operands, so its choice changes from build to build;
             * the leaves give the first. Only inputs of kind 3 and 4 hold NaNs
             * to begin with: with the others any difference counts. */
            d = differ(c, &lifted, &native, why, sizeof why);
            if (d == 2 && (kind == 3 || kind == 4)) {
                nan_choice++;
            } else if (d) {
                if (bad < 5)
                    printf("  %08X pc%d ftz%d %s caller, input kind %d: %s\n", c->addr, pc, ftz,
                           variant ? "global" : "named", kind, why);
                bad++;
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
            sig |= c->result_kind == LEAF_FP && lifted.fp0 != lifted.fp0 ? 32u : 0u;
            signatures |= 1ull << sig;
        }
    }
    printf("%08X pc%d ftz%d: %d runs x 2 callers, %d differ, %d only in which of two NaNs, "
           "%d outcome classes\n", c->addr, pc, ftz, iterations, bad, nan_choice, bit_count(signatures));
    for (int k = 0; k < 32; k++)
        if (leaf_cover[k]) printf("  path %d: %u\n", k, leaf_cover[k]);
    return bad;
}

int main(int argc, char **argv)
{
    int iterations = argc > 1 ? atoi(argv[1]) : 20000, bad = 0, i, p, ftz;
    static const int pcs[3] = { 24, 53, 64 };
#if defined(_WIN32) && defined(RECOMP_FIXED_BASE)
    guest = VirtualAlloc((void *)(uintptr_t)RECOMP_FIXED_BASE, GUEST_SIZE,
                         MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    if (guest != (uint8_t *)(uintptr_t)RECOMP_FIXED_BASE) {
        printf("cannot map guest memory at %08X\n", (unsigned)RECOMP_FIXED_BASE);
        return 2;
    }
#else
    guest = calloc(1, GUEST_SIZE);
#endif
    g_xbox_mem_offset = (ptrdiff_t)(uintptr_t)guest;
    if (leaf_case_count == 0) {
        printf("no leaves\n");
        return 1;
    }
    for (p = 0; p < 3; p++) {
        for (ftz = 0; ftz < 2; ftz++) {
#if defined(_M_IX86)
            unsigned int cw;
            _controlfp_s(&cw, pcs[p] == 24 ? _PC_24 : pcs[p] == 53 ? _PC_53 : _PC_64, _MCW_PC);
#else
            if (pcs[p] != 53) continue;
#endif
            g_fp_control_word = (uint16_t)(pcs[p] == 24 ? 0x007F : pcs[p] == 53 ? 0x027F : 0x037F);
            _mm_setcsr(ftz ? 0x9F80u : 0x1F80u);
            for (i = 0; i < leaf_case_count; i++)
                bad += run_case(&leaf_cases[i], iterations, pcs[p], ftz);
        }
    }
    _mm_setcsr(0x1F80u);
    printf(bad ? "FAIL: %d differences\n" : "PASS: %d leaves\n", bad ? bad : leaf_case_count);
    return bad ? 1 : 0;
}
