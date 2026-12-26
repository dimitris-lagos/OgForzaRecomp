/* The hot functions of recomp_manual.c against the lifted code they replace, on
 * synthetic guest data: the results, the stack pointer and the registers a
 * callee keeps must be the same. Then the time of a call on each side.
 *
 *     hot_equiv [cases per function]      exit 0: all equal */
#include <windows.h>
#include <stdio.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include "recomp_types.h"
#include "recomp_manual_memory.h"

RECOMP_TLS uint32_t g_eax, g_ecx, g_edx, g_esp, g_ebx, g_esi, g_edi, g_ebp, g_seh_ebp;
RECOMP_TLS double g_fp_stack[8];
RECOMP_TLS int g_fp_top;
RECOMP_TLS uint16_t g_fp_control_word = 0x007F;      /* single precision, as the title sets it */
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
uint32_t g_xbox_code_lo, g_xbox_code_hi = 0x01000000u;
volatile uint32_t g_icall_trace[ICALL_TRACE_SIZE];
volatile uint32_t g_icall_trace_idx;
volatile uint64_t g_icall_count;
static void unreachable(const char *what, uint32_t va)
{
    printf("reached %s (%08X): the test cannot follow it\n", what, (unsigned)va);
    exit(3);
}
void recomp_icall_fail_log(uint32_t va) { unreachable("an indirect call", va); }
void recomp_icall_not_code_log(uint32_t va) { unreachable("an indirect call", va); }

extern void sub_001D1650(void), sub_001E7630(void), sub_001FA140(void), sub_00207C30(void);
extern void sub_000AF920(void), sub_0021E790(void), sub_002788E0(void);
extern void sub_000DD220(void), sub_000DD290(void), sub_000DD320(void);
extern void sub_00250B60(void), sub_002515A0(void), sub_00243F30(void), sub_00243F70(void), sub_00244030(void);
extern void sub_00243E80(void), sub_002587B0(void), sub_00258A60(void), sub_000F20C0(void), sub_000FEAD0(void);
extern void sub_000F4300(void), sub_000F3740(void), sub_000A2D20(void), sub_00053580(void);

int hot_mode;                             /* 0 the lifted code, 1 the C, 2 both compared */
static uint8_t *guest;
#define AT(va) ((void *)XBOX_PTR(va))

/* ---- what the functions call besides each other ---- */
#define ENTER_VA 0x00F00010u              /* what the import slots of the lock hold */
#define LEAVE_VA 0x00F00020u
static CRITICAL_SECTION host_lock;
static int locks;
static void lock_enter(void) { EnterCriticalSection(&host_lock); locks++; g_eax = 0; g_esp += 8; }
static void lock_leave(void) { LeaveCriticalSection(&host_lock); g_eax = 0; g_esp += 8; }
#define PRINT_VA 0x00F00030u              /* a line for the title's log */
#define WAKE_VA  0x00F00040u
static uint32_t printed, woken;
static void print_line(void) { printed++; g_eax = g_ecx = g_edx = 0xDEAD0004u; g_esp += 8; }
static void wake(void) { woken++; g_esp += 4; }
static recomp_func_t lookup(uint32_t va)
{
    switch (va) {
    case ENTER_VA: return lock_enter;
    case LEAVE_VA: return lock_leave;
    case PRINT_VA: return print_line;
    case WAKE_VA: return wake;
    case 0x000A2D20u: return sub_000A2D20;
    case 0x000F3740u: return sub_000F3740;
    case 0x00053580u: return sub_00053580;
    case 0x00243F70u: return sub_00243F70;
    }
    return 0;
}
recomp_func_t recomp_lookup(uint32_t va) { return lookup(va); }
recomp_func_t recomp_lookup_kernel(uint32_t va) { return lookup(va); }
recomp_func_t recomp_lookup_manual(uint32_t va) { return lookup(va); }

static uint32_t waits, grow_during_add;
void sub_0027F480(void) { waits++; MEM32(MEM32(g_esp + 4) + 8) = 1; g_esp += 8; }    /* ResourceManager_WaitForItem */
void sub_001E7630_gen(void) { hot_mode = 1; if (grow_during_add) { g_ecx = grow_during_add; PUSH32(g_esp, 0u); sub_001D1650(); } g_esp += 8; }
void sub_001F8B80(void)                                /* a part's own box; the mark says it is there */
{
    MEM8(g_ecx + 9) = 1;
    g_esp += 4;
}
static uint32_t slot;
void sub_0027FEB0(void) { g_eax = slot; g_ecx = 0xDEAD0001u; g_edx = 0xDEAD0002u; g_esp += 4; }   /* FontCache_GetSlot */
static uint32_t cached;
void sub_00287690(void) { cached++; g_eax = 0x1234; g_esp += 4; }                    /* GlyphCache_MeasureText */
void sub_002787B0(void) { g_eax = MEM32(g_esp + 4); g_esp += 4; }                    /* search in a sorted font */
static uint32_t springs, spring_sum, antennas;
void sub_0021D000(void)                                /* CarPart_StepSpring: only a loose part moves */
{
    PUSH32(g_esp, g_ebp);
    if (MEM32(g_ecx + 4) == 1u) {
        springs++;
        spring_sum = spring_sum * 31u + g_ecx + MEM32(g_esp + 8);
        if (!(MEM32(g_ecx + 0x20) & 7u))
            MEM32(g_ecx + 4) = 2;                      /* falls off */
    }
    POP32(g_esp, g_ebp);
    g_eax = g_ecx = 0xDEAD0003u;
    g_esp += 8;
}
void sub_001F5100(void) { antennas++; g_esp += 8; }

/* ---- what the simulation's functions call ---- */
static void push_float(double v) { g_fp_top = (g_fp_top + 7) & 7; g_fp_stack[g_fp_top] = v; }
static uint32_t asserts, bends, hits, hit_sum, dropped, bend_seed;
static uint32_t mix(uint32_t h, uint32_t v) { h = (h ^ v) * 0x9E3779B1u; return h ^ h >> 15; }
void sub_0026FF20(void) { asserts++; g_eax = g_ecx = g_edx = 0xDEAD0005u; g_esp += 4; }      /* a failed check */
void sub_0026DBCF(void) { g_eax = MEM32(g_esp + 4); g_esp += 12; }                           /* D3DXVec2Normalize */
void sub_0022DF30(void) { push_float(MEMF(MEM32(g_esp + 8)) * 0.5f); g_esp += 4; }           /* the bend's radius */
void sub_0024D750(void) { push_float((float)(int)(mix(bend_seed, MEM32(g_esp + 4)) % 21) * 0.01f - 0.1f); g_esp += 8; }
void sub_0022E1A0(void)                                /* the speed of a bend: any, some of them 0 or less */
{
    const uint32_t h = mix(bend_seed + 1, MEM32(g_esp + 8));
    bends++;
    push_float(h % 97 == 0 && bend_seed % 8 == 0 ? (float)(int)(h >> 8 & 1) - 1.0f : 8.0f + (float)(h % 9000) * 0.01f);
    g_esp += 4;
}
static void contacts(uint32_t kind)                    /* the contacts found: this, list, count, last */
{
    const uint32_t list = MEM32(g_esp + 4), n = MEM32(g_esp + 8);
    uint32_t i;
    hits++;
    hit_sum = mix(mix(hit_sum, kind), n);
    for (i = 0; i < n * 9; i++)
        if (i % 9 != 8)
            hit_sum = mix(hit_sum, MEM32(list + 4 * i));
    g_esp += 16;
}
void sub_000FDA40(void) { contacts(1); }
void sub_000FAB30(void) { contacts(2); }
void sub_000F38C0(void) { g_eax = 1; g_esp += 8; }     /* falls asleep at once */
void sub_000F3840(void) { dropped++; g_esp += 4; }
void sub_000418F0(void) { dropped += 100; g_esp += 8; }
#define NOT_REACHED(name) void name(void) { unreachable(#name, 0); }
NOT_REACHED(sub_000F9C80) NOT_REACHED(sub_000F64D0) NOT_REACHED(sub_000F9BB0) NOT_REACHED(sub_00018B90)

/* ---- the guest ---- */
#define STACK 0x00E00000u
#define DATA  0x00800000u
static uint64_t rng = 0x9E3779B97F4A7C15ull;
static uint32_t rnd(void) { rng ^= rng << 13; rng ^= rng >> 7; rng ^= rng << 17; return (uint32_t)(rng >> 16); }
static float real(float size) { return (float)((rnd() / 4294967296.0 * 2 - 1) * size); }

static int failures;
static void check(const char *what, int ok) { if (!ok && ++failures < 20) printf("FAILED: %s\n", what); }

/* One call on one side from the same registers; what came back in out. */
typedef struct { uint32_t eax, esp, ebx, esi, edi, ebp; int fp_top; double fp; } Regs;
static Regs call(int mode, void (*f)(void), uint32_t ecx, const uint32_t *args, int n)
{
    Regs r;
    int i;
    hot_mode = mode;
    g_esp = STACK;
    g_ebx = 0x11111111u; g_esi = 0x22222222u; g_edi = 0x33333333u; g_ebp = g_seh_ebp = 0x44444444u;
    g_eax = g_edx = 0x55555555u;
    g_ecx = ecx;
    g_fp_top = 0;
    for (i = n; i-- > 0; )
        PUSH32(g_esp, args[i]);
    PUSH32(g_esp, 0x00001234u);
    f();
    r.eax = g_eax; r.esp = g_esp; r.ebx = g_ebx; r.esi = g_esi; r.edi = g_edi; r.ebp = g_ebp; r.fp_top = g_fp_top;
    r.fp = g_fp_stack[g_fp_top];
    return r;
}
static int same(const Regs *a, const Regs *b, int with_eax)
{
    return a->esp == b->esp && a->ebx == b->ebx && a->esi == b->esi && a->edi == b->edi && a->ebp == b->ebp
        && a->fp_top == b->fp_top && (!with_eax || a->eax == b->eax);
}

static int same_float(const Regs *a, const Regs *b)
{
    return same(a, b, 0) && a->fp_top == 7 && !memcmp(&a->fp, &b->fp, sizeof a->fp);
}

static void times(const char *name, void (*f)(void), uint32_t ecx, const uint32_t *args, int n)
{
    LARGE_INTEGER q, a, b;
    double ns[2];
    int mode, i, round;
    QueryPerformanceFrequency(&q);
    for (mode = 0; mode < 2; mode++) {
        ns[mode] = 1e30;
        for (round = 0; round < 7; round++) {
            double t;
            QueryPerformanceCounter(&a);
            for (i = 0; i < 50000; i++)
                call(mode, f, ecx, args, n);
            QueryPerformanceCounter(&b);
            t = (double)(b.QuadPart - a.QuadPart) * 1e9 / (double)q.QuadPart / 50000;
            if (t < ns[mode])
                ns[mode] = t;
        }
    }
    printf("%-28s lifted %7.1f ns a call, C %7.1f ns\n", name, ns[0], ns[1]);
}

/* ---- the simulation ---- */
static void put_floats(uint32_t va, uint32_t n, float size) { while (n--) { MEMF(va) = real(size); va += 4; } }

static void tyres(int cases)
{
    static void (*const f[3])(void) = { sub_000DD220, sub_000DD290, sub_000DD320 };
    static const uint32_t at[4] = { 0x1128, 0x1400, 0x16D8, 0x19B0 };
    const uint32_t car = DATA + 0x40000, table = DATA + 0x42000;
    int c, i, k;
    for (c = 0; c < cases; c++) {
        const int last = c == cases - 1;
        Regs a, b;
        uint32_t want;
        for (k = 0; k < 4; k++) {
            const float v = real(3);
            for (i = 0; i < 4; i++) {
                MEM32(car + at[i]) = table + 0x100 * i;
                MEMF(table + 0x100 * i + 4 * k) = v;
            }
        }
        if (!last && rnd() % 4 == 0)
            MEMF(table + 0x100 * (rnd() % 4) + 4 * (rnd() % 4)) = rnd() % 2 ? real(3) : 0.0f;
        if (!last && rnd() % 16 == 0)
            for (i = 0; i < 4; i++)
                MEM32(table + 0x100 * i + 4 * (c & 3)) = 0x7FC00000u;
        MEMF(car + 0xCB4) = real(2);
        MEMF(car + 0xC60) = real(2);
        MEM32(car + 0xC68) = rnd() % 2;
        for (k = 0; k < 3; k++) {
            printed = 0;
            a = call(0, f[k], car, NULL, 0);
            want = printed;
            printed = 0;
            b = call(1, f[k], car, NULL, 0);
            check("a tyre scale", same_float(&a, &b) && printed == want);
        }
    }
    times("GetLateralFrictionScale", sub_000DD220, car, NULL, 0);
    times("GetBrakeFrictionScale", sub_000DD290, car, NULL, 0);
    times("GetAccelFrictionScale", sub_000DD320, car, NULL, 0);
}

#define RACE  (DATA + 0x50000)
#define LINE  (DATA + 0x50200)
#define TRACK (DATA + 0x50300)
#define SPEED (DATA + 0x50400)
#define KEPT  (DATA + 0x51000)            /* six tables of 0x400 */
#define LAPS  (DATA + 0x60000)            /* seven tables of 0x8000 */
static uint32_t lap;
static void new_line(void)
{
    static const uint32_t track[6] = { 0x30, 0x44, 0x58, 0x6C, 0x80, 0x94 };
    static const uint32_t kept[6] = { 0x24, 0x38, 0x4C, 0x60, 0x74, 0x88 };
    const uint32_t ring = rnd() % 4 ? 220 : 1 + rnd() % 300;
    int i;
    lap = rnd() % 4 ? 500 + rnd() % 3000 : 1 + rnd() % 400;
    MEM32(RACE) = TRACK;
    MEM32(RACE + 0x10) = lap;
    MEM32(RACE + 0x24) = rnd() % lap;
    MEM32(RACE + 0x30) = rnd() % ring;
    MEM32(RACE + 0x70) = LAPS + 6 * 0x8000;
    MEM32(RACE + 0x98) = ring;
    MEM32(RACE + 0xBC) = rnd() % 8 ? ring : rnd() % (ring + 1);
    MEM32(RACE + 0xC0) = rnd() % 8 ? ring / 11 : rnd() % ring;
    MEM32(LINE) = 0x4C8D60;
    MEM32(LINE + 4) = lap;
    MEM32(LINE + 8) = RACE;
    for (i = 0; i < 6; i++) {
        MEM32(TRACK + track[i]) = LAPS + 0x8000 * i;
        MEM32(SPEED + kept[i]) = KEPT + 0x400 * i;
    }
    put_floats(LAPS, 6 * 0x2000, 900);
    put_floats(LAPS + 6 * 0x8000, 0x2000, 1);
    MEM32(SPEED) = TRACK;
    MEM32(SPEED + 4) = LINE;
    MEM32(SPEED + 0x10) = lap;
    MEM32(SPEED + 0x18) = rnd() % 4 ? 128 : 1 + rnd() % 256;
    memset(AT(KEPT), 0xFF, 6 * 0x400);
    bend_seed = rnd();
}

static void line(int cases)
{
    int c;
    uint32_t args[3];
    for (c = 0; c < cases; c++) {
        Regs a, b;
        float want[3];
        uint32_t w;
        if (c % 200 == 0)
            new_line();
        w = rnd() % 4 ? MEM32(RACE + 0x24) + rnd() % 260 - 30 : rnd() % 8 ? rnd() % (4 * lap) - lap : rnd() % 0x20000000u;
        args[0] = w;
        a = call(0, sub_00250B60, RACE, args, 1);
        b = call(1, sub_00250B60, RACE, args, 1);
        check("a slot of the ring", same(&a, &b, 1) && g_ecx == RACE);
        a = call(0, sub_002515A0, RACE, args, 1);
        b = call(1, sub_002515A0, RACE, args, 1);
        check("where to drive", same_float(&a, &b));
        a = call(0, sub_00243F30, LINE, args, 1);
        b = call(1, sub_00243F30, LINE, args, 1);
        check("an offset of the line", same_float(&a, &b));
        args[0] = DATA + 0xA000;
        args[1] = w;
        args[2] = 0;
        memset(AT(DATA + 0xA000), 0xEE, 12);
        a = call(0, sub_00243F70, LINE, args, 2);
        memcpy(want, AT(DATA + 0xA000), 12);
        memset(AT(DATA + 0xA000), 0xEE, 12);
        b = call(1, sub_00243F70, LINE, args, 2);
        check("a point of the line", same(&a, &b, 1) && !memcmp(want, AT(DATA + 0xA000), 12));
        memset(AT(DATA + 0xA000), 0xEE, 12);
        a = call(0, sub_00243E80, LINE, args, 3);
        memcpy(want, AT(DATA + 0xA000), 12);
        memset(AT(DATA + 0xA000), 0xEE, 12);
        b = call(1, sub_00243E80, LINE, args, 3);
        check("a direction of the line", same(&a, &b, 1) && !memcmp(want, AT(DATA + 0xA000), 12));
        args[0] = rnd() % lap;
        args[1] = DATA + 0xA000;
        memset(AT(DATA + 0xA000), 0xEE, 12);
        a = call(0, sub_00244030, LINE, args, 2);
        memcpy(want, AT(DATA + 0xA000), 12);
        memset(AT(DATA + 0xA000), 0xEE, 12);
        b = call(1, sub_00244030, LINE, args, 2);
        check("a point on the lap", same(&a, &b, 1) && !memcmp(want, AT(DATA + 0xA000), 12));
    }
    args[0] = MEM32(RACE + 0x24) + 60;
    times("CRaceCoordinator_GetChi", sub_002515A0, RACE, args, 1);
    args[0] = DATA + 0xA000;
    args[1] = MEM32(RACE + 0x24) + 60;
    times("CRacingLine_GetPosition", sub_00243F70, LINE, args, 2);
    times("CRacingLine_GetDirection", sub_00243E80, LINE, args, 3);
}

static void speed_again(void) { MEM32(KEPT + 5 * 0x400 + 4 * (MEM32(g_esp + 8) % MEM32(SPEED + 0x18))) = 0xFFFFFFFFu; sub_00258A60(); }
static void speeds(int cases)
{
    static uint8_t before[0x1800], want[0x1800];
    uint32_t args[5], w = 0;
    union { float f; uint32_t u; } top, side, brake;
    int c, mode;
    top.f = 70; side.f = 12; brake.f = -9;
    for (c = 0; c < cases; c++) {
        Regs a, b;
        uint32_t n, m;
        if (c % 50 == 0) {
            new_line();
            w = rnd() % lap;
        }
        if (rnd() % 3 == 0) w = (w + 1) % lap;
        if (rnd() % 40 == 0) w = rnd() % lap;
        if (rnd() % 8 == 0) top.f = rnd() % 20 ? 20 + (float)(rnd() % 80) : 1.0f;
        if (rnd() % 8 == 0) side.f = 5 + (float)(rnd() % 20);
        if (rnd() % 3 == 0) brake.f = rnd() % 30 ? -1 - (float)(rnd() % 1500) * 0.01f : -900.0f;
        args[0] = w; args[1] = top.u; args[2] = side.u;
        memcpy(before, AT(KEPT), sizeof before);
        asserts = bends = 0;
        a = call(0, sub_002587B0, SPEED, args, 3);
        n = asserts; m = bends;
        memcpy(want, AT(KEPT), sizeof want);
        memcpy(AT(KEPT), before, sizeof before);
        asserts = bends = 0;
        b = call(1, sub_002587B0, SPEED, args, 3);
        check("the speed of a bend", same_float(&a, &b) && n == asserts && m == bends && !memcmp(want, AT(KEPT), sizeof want));
        args[0] = rnd(); args[1] = w; args[2] = top.u; args[3] = side.u; args[4] = brake.u;
        memcpy(before, AT(KEPT), sizeof before);
        asserts = 0;
        a = call(0, sub_00258A60, SPEED, args, 5);
        n = asserts;
        memcpy(want, AT(KEPT), sizeof want);
        for (mode = 1; mode < 3; mode++) {
            memcpy(AT(KEPT), before, sizeof before);
            asserts = 0;
            b = call(mode, sub_00258A60, SPEED, args, 5);
            /* a speed of 0 is reported again when the lifted code starts anew */
            check("the speed to brake from", same_float(&a, &b) && (n ? asserts >= n : !asserts) && !memcmp(want, AT(KEPT), sizeof want));
        }
    }
    do new_line(); while (MEM32(SPEED + 0x18) != 128 || lap < 500 || bend_seed % 8 == 0);
    args[0] = 0; args[1] = 100; args[2] = top.u = 0x428C0000u; args[3] = side.u; args[4] = brake.u = 0xC1100000u;
    times("GetBrakeAdjusted.. (kept)", sub_00258A60, SPEED, args, 5);
    times("GetBrakeAdjusted.. (anew)", speed_again, SPEED, args, 5);
}

#define BODY  (DATA + 0x20000)
#define POLYS (DATA + 0x24000)
#define VERTS (DATA + 0x28000)
#define LISTP (DATA + 0x23000)
static void put_polygon(uint32_t poly, uint32_t v, float spread, float x, float y, float z)
{
    float e[2][3], n[3], len;
    int i, k;
    for (i = 0; i < 3; i++) {
        MEM32(poly + 4 + 4 * i) = v + 12 * i;
        MEMF(v + 12 * i) = x + real(spread);
        MEMF(v + 12 * i + 4) = y + real(spread * (rnd() % 2 ? 0.05f : 1.0f));
        MEMF(v + 12 * i + 8) = z + real(spread);
    }
    if (rnd() % 100 == 0)                              /* no area */
        memcpy(AT(v + 12), AT(v), 12);
    for (i = 0; i < 2; i++)
        for (k = 0; k < 3; k++)
            e[i][k] = MEMF(v + 12 * (i + 1) + 4 * k) - MEMF(v + 4 * k);
    n[0] = e[0][1] * e[1][2] - e[0][2] * e[1][1];
    n[1] = e[0][2] * e[1][0] - e[0][0] * e[1][2];
    n[2] = e[0][0] * e[1][1] - e[0][1] * e[1][0];
    len = (float)sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
    for (k = 0; k < 3; k++)
        MEMF(poly + 0x10 + 4 * k) = len > 0 ? n[k] / len : 0.0f;
    MEM8(poly + 1) = (uint8_t)(rnd() % 8);
}

static void bodies(int cases)
{
    uint32_t args[3], clear = 0, touched = 0;
    int c, i, k;
    union { float f; uint32_t u; } r;
    for (i = 0; i < 8; i++) {
        MEM8(0x520D48 + 0xA4 * i + 0x84) = (uint8_t)(i & 1);
        MEM32(0x520D48 + 0xA4 * i + 0x94) = rnd();
    }
    for (c = 0; c < cases * 4; c++) {                  /* one triangle, one point */
        Regs a, b;
        put_polygon(POLYS, VERTS, rnd() % 4 ? 3.0f : 30.0f, 0, 0, 0);
        put_floats(DATA + 0xA000, 3, rnd() % 2 ? 2.0f : 8.0f);
        r.f = (float)(rnd() % 1000) * 0.002f;
        args[0] = POLYS; args[1] = DATA + 0xA000; args[2] = r.u;
        a = call(0, sub_000F20C0, 0, args, 3);
        b = call(1, sub_000F20C0, 0, args, 3);
        check("a sphere on a triangle", same(&a, &b, 1) && a.eax < 2);
        touched += a.eax;
    }
    printf("spheres on a triangle: %u of %d\n", (unsigned)touched, cases * 4);
    times("Tri_TouchesSphere", sub_000F20C0, 0, args, 3);

    touched = 0;
    for (c = 0; c < cases + 1; c++) {
        Regs a, b;
        uint8_t before[0x3A0], want[0x3A0];
        uint32_t n[3], g[3];
        const int last = c == cases;
        const uint32_t polys = last ? 30 : rnd() % 41;
        const double turn = rnd() % 628 * 0.01, tilt = real(0.3f);
        put_floats(BODY, 0x3A0 / 4, 1);
        MEM32(BODY) = BODY + 0x400;
        MEM32(BODY + 0x404) = rnd() % 4 ? 0xA2D20 : 0xF3740;
        MEM32(BODY + 0x2D0) = !last && rnd() % 16 == 0;
        put_floats(BODY + 4, 3, 5);
        MEMF(BODY + 0x10) = (float)cos(turn);
        MEMF(BODY + 0x14) = 0;
        MEMF(BODY + 0x18) = (float)-sin(turn);
        MEMF(BODY + 0x1C) = (float)(sin(turn) * sin(tilt));
        MEMF(BODY + 0x20) = (float)cos(tilt);
        MEMF(BODY + 0x24) = (float)(cos(turn) * sin(tilt));
        MEMF(BODY + 0x28) = (float)(sin(turn) * cos(tilt));
        MEMF(BODY + 0x2C) = (float)-sin(tilt);
        MEMF(BODY + 0x30) = (float)(cos(turn) * cos(tilt));
        MEM32(BODY + 0x104) = last ? 12 : rnd() % 17;
        for (i = 0; i < 16; i++) {
            MEMF(BODY + 0x108 + 16 * i) = 0.1f + (float)(rnd() % 40) * 0.01f;
            MEMF(BODY + 0x10C + 16 * i) = real(1);
            MEMF(BODY + 0x110 + 16 * i) = real(0.4f);
            MEMF(BODY + 0x114 + 16 * i) = real(2);
        }
        MEMF(BODY + 0x294) = 1.4f; MEMF(BODY + 0x298) = 0.9f; MEMF(BODY + 0x29C) = 2.5f;
        for (i = 0; i < (int)polys; i++) {
            MEM32(LISTP + 4 * i) = POLYS + 0x40 * i;
            put_polygon(POLYS + 0x40 * i, VERTS + 0x40 * i, 4, MEMF(BODY + 4) + real(6),
                        MEMF(BODY + 8) - (last ? 5.0f : (float)(rnd() % 40) * 0.1f), MEMF(BODY + 12) + real(6));
            if (last) {                                /* flat road, 5 m below */
                MEMF(POLYS + 0x40 * i + 0x10) = 0; MEMF(POLYS + 0x40 * i + 0x14) = 1; MEMF(POLYS + 0x40 * i + 0x18) = 0;
            }
        }
        r.f = 1.0f / 60;
        args[0] = LISTP; args[1] = polys; args[2] = r.u;
        memcpy(before, AT(BODY), sizeof before);
        hits = hit_sum = printed = 0;
        a = call(0, sub_000FEAD0, BODY, args, 3);
        n[0] = hits; n[1] = hit_sum; n[2] = printed;
        memcpy(want, AT(BODY), sizeof want);
        memcpy(AT(BODY), before, sizeof before);
        hits = hit_sum = printed = 0;
        b = call(1, sub_000FEAD0, BODY, args, 3);
        g[0] = hits; g[1] = hit_sum; g[2] = printed;
        check("a body against the track", same(&a, &b, 0) && (a.eax & 0xFF) == (b.eax & 0xFF)
              && !memcmp(n, g, sizeof n) && !memcmp(want, AT(BODY), sizeof want));
        clear += !n[0];
        touched += n[0] != 0;
    }
    printf("bodies clear of the track: %u, in contact: %u\n", (unsigned)clear, (unsigned)touched);
    times("Body_CollideWithPolys (30)", sub_000FEAD0, BODY, args, 3);

    /* loose objects: asleep with and without timers, awake (falls asleep at once) */
    MEM32(BODY + 0x404) = 0xF3740;
    MEM32(BODY + 0x430) = WAKE_VA;
    MEM32(0x58DD14) = 1;
    MEM32(0x58DD10) = BODY;
    for (c = 0; c < cases; c++) {
        static const uint32_t word[5] = { 0x2D0, 0x304, 0x308, 0x38C, 0x300 };
        Regs a, b;
        uint8_t before[0x3A0], want[0x3A0];
        uint32_t n, m;
        put_floats(BODY + 4, 0x39C / 4, 1);
        for (i = 0; i < 5; i++)
            MEM32(BODY + word[i]) = c == cases - 1 ? i == 0 : rnd() % (i ? 4 : 8) == 0 ? i != 0 : i == 0;
        for (k = 0; k < 2; k++)
            MEMF(BODY + 0x30C + 4 * k) = (float)(rnd() % 3) * 0.01f;
        MEM32(BODY + 0x350) = rnd() % 3; MEM32(BODY + 0x34C) = rnd() % 3;
        r.f = 1.0f / 60;
        args[0] = r.u;
        memcpy(before, AT(BODY), sizeof before);
        dropped = woken = 0;
        a = call(0, sub_000F4300, BODY, args, 1);
        n = dropped; m = woken;
        memcpy(want, AT(BODY), sizeof want);
        memcpy(AT(BODY), before, sizeof before);
        dropped = woken = 0;
        b = call(1, sub_000F4300, BODY, args, 1);
        check("a loose object", same(&a, &b, 0) && n == dropped && m == woken && !memcmp(want, AT(BODY), sizeof want));
    }
    times("CCollObj_Integrate (asleep)", sub_000F4300, BODY, args, 1);
}

int main(int argc, char **argv)
{
    const int cases = argc > 1 ? atoi(argv[1]) : 20000;
    const float unit = 0.003921569f, one = 1.0f;
    uint32_t args[5];
    int c, i, k;

    guest = VirtualAlloc(NULL, 0x01000000u, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    g_xbox_mem_offset = (ptrdiff_t)guest;
    InitializeCriticalSection(&host_lock);
    MEMF(0x48800C) = unit;
    MEMF(0x486118) = 4294967296.0f;
    MEMF(0x486E7C) = one;
    MEM32(0x485D84) = ENTER_VA;
    MEM32(0x485D88) = LEAVE_VA;

    /* texture handles: resident, loading, during and after the table grew */
    MEM32(0x5D9A44) = DATA;
    for (i = 0; i < 64; i++) {
        MEM32(DATA + 4 * i) = DATA + 0x1000 + 0x20 * i;
        MEM32(DATA + 0x1000 + 0x20 * i + 8) = 1;
        MEM32(DATA + 0x1000 + 0x20 * i + 0x10) = rnd();
    }
    for (c = 0; c < cases; c++) {
        Regs a, b;
        MEM32(DATA + 0x2000) = 1 + rnd() % 64;
        a = call(0, sub_001D1650, DATA + 0x2000, NULL, 0);
        k = locks;
        b = call(1, sub_001D1650, DATA + 0x2000, NULL, 0);
        check("a texture handle", same(&a, &b, 1));
        check("a resident texture without the lock", locks == k);
    }
    MEM32(MEM32(DATA) + 8) = 2;
    MEM32(DATA + 0x2000) = 1;
    k = (int)waits;
    call(1, sub_001D1650, DATA + 0x2000, NULL, 0);
    check("a loading texture is waited for", (int)waits == k + 1);
    grow_during_add = DATA + 0x2000;
    k = locks;
    args[0] = 0;
    call(1, sub_001E7630, 0, args, 1);
    check("the lock is taken while the table grows", locks > k);
    grow_during_add = 0;
    k = locks;
    call(1, sub_001D1650, DATA + 0x2000, NULL, 0);
    check("and not afterwards", locks == k);
    times("TextureHandle_GetTexture", sub_001D1650, DATA + 0x2000, NULL, 0);

    /* car boxes: 1 to 40 parts, equal and unordered values, one without a box yet */
    for (c = 0; c < cases; c++) {
        Regs a, b;
        uint8_t box[24];
        const uint32_t n = c == cases - 1 ? 22 : rnd() % 41, list = DATA + 0x4000, parts = DATA + 0x5000;
        MEM32(DATA + 0x3000 + 0x970 - 0x800) = list;
        MEM32(DATA + 0x3000 + 0x978 - 0x800) = n;
        for (i = 0; i < 41; i++) {
            const uint32_t p = parts + 0x100 * i;
            MEM32(list + 4 * i) = p;
            MEM8(p + 9) = c == cases - 1 || rnd() % 200 != 0;
            for (k = 0; k < 6; k++)
                MEMF(p + 0x68 + 4 * k) = rnd() % 8 ? real(300) : (float)(int)(rnd() % 3) - 1.0f;
            if (rnd() % 500 == 0)
                MEM32(p + 0x68 + 4 * (rnd() % 6)) = 0x7FC00000u;
        }
        args[0] = DATA + 0xA000;
        args[1] = DATA + 0xA010;
        memset(AT(DATA + 0xA000), 0, 32);
        a = call(0, sub_001FA140, DATA + 0x3000 - 0x800, args, 2);
        memcpy(box, AT(args[0]), 12);
        memcpy(box + 12, AT(args[1]), 12);
        memset(AT(DATA + 0xA000), 0, 32);
        b = call(1, sub_001FA140, DATA + 0x3000 - 0x800, args, 2);
        check("a car box", same(&a, &b, 0) && !memcmp(box, AT(args[0]), 12) && !memcmp(box + 12, AT(args[1]), 12));
    }
    times("CarModel_GetBoundingBox", sub_001FA140, DATA + 0x3000 - 0x800, args, 2);

    /* colours: every pair of a channel and an alpha, then any */
    for (c = 0; c < 65536 + cases; c++) {
        Regs a, b;
        uint8_t v[16];
        const uint32_t chan = c & 255, alpha = c >> 8 & 255;
        args[0] = DATA + 0xA000;
        args[1] = c < 65536 ? alpha << 24 | chan << 16 | (255 - chan) << 8 | (chan ^ alpha) : rnd();
        a = call(0, sub_00207C30, 0, args, 2);
        memcpy(v, AT(args[0]), 16);
        memset(AT(args[0]), 0, 16);
        b = call(1, sub_00207C30, 0, args, 2);
        check("a colour", same(&a, &b, 1) && !memcmp(v, AT(args[0]), 16));
    }
    times("Color_UnpackPremultiplied", sub_00207C30, 0, args, 2);

    /* the leader among 0 to 12 drivers of any kind and place */
    for (c = 0; c < cases; c++) {
        Regs a, b;
        const uint32_t game = DATA + 0xB000, list = DATA + 0xB100, drivers = DATA + 0xC000;
        MEM32(game + 0x18 + 4) = list;
        MEM32(game + 0x18 + 0x10) = c == cases - 1 ? 8 : rnd() % 13;
        for (i = 0; i < 12; i++) {
            MEM32(list + 4 * i) = drivers + 0x100 * i;
            MEM32(drivers + 0x100 * i + 0x14) = rnd() % 5;
            MEM32(drivers + 0x100 * i + 0xBC) = rnd() % 16 ? rnd() % 9 : rnd();
        }
        a = call(0, sub_000AF920, game, NULL, 0);
        b = call(1, sub_000AF920, game, NULL, 0);
        check("the leader", same(&a, &b, 1));
    }
    times("CGame_GetLeader", sub_000AF920, DATA + 0xB000, NULL, 0);

    /* loose parts: none to all loose, some falling off, with and without antennas */
    for (c = 0; c < cases; c++) {
        Regs a, b;
        uint32_t want[3], got[3], state[41];
        const uint32_t model = DATA + 0x10000, list = DATA + 0x11000, parts = DATA + 0x12000;
        const uint32_t loose = c == cases - 1 ? 0 : rnd() % 4;
        MEM32(model + 0x970) = list;
        MEM32(model + 0x978) = c == cases - 1 ? 22 : rnd() % 41;
        MEM32(model + 0xBEC) = DATA + 0x11800;
        MEM32(model + 0xBF4) = c == cases - 1 ? 0 : rnd() % 8 ? 0 : 2;
        MEM32(DATA + 0x11800) = DATA + 0x11900;
        MEM32(DATA + 0x11804) = DATA + 0x11A00;
        for (i = 0; i < 41; i++) {
            MEM32(list + 4 * i) = parts + 0x100 * i;
            state[i] = loose == 0 ? 0 : rnd() % 3;
            MEM32(parts + 0x100 * i + 4) = state[i];
            MEM32(parts + 0x100 * i + 0x20) = rnd();
        }
        args[0] = rnd();
        springs = spring_sum = antennas = 0;
        a = call(0, sub_0021E790, model, args, 1);
        want[0] = springs; want[1] = spring_sum; want[2] = antennas;
        for (i = 0; i < 41; i++)
            MEM32(parts + 0x100 * i + 4) = state[i];
        springs = spring_sum = antennas = 0;
        b = call(1, sub_0021E790, model, args, 1);
        got[0] = springs; got[1] = spring_sum; got[2] = antennas;
        check("loose parts", same(&a, &b, 0) && !memcmp(want, got, sizeof want));
    }
    times("CarRender_UpdateLooseParts", sub_0021E790, DATA + 0x10000, args, 1);

    /* text: line ends, unknown letters, limits, first line only, cached and searched fonts */
    for (c = 0; c < cases; c++) {
        Regs a, b;
        uint8_t want[8];
        const uint32_t font = DATA + 0x20000, text = DATA + 0x20100, table = DATA + 0x21000, glyphs = DATA + 0x22000;
        const int last = c == cases - 1;
        const uint32_t len = last ? 12 : rnd() % 30;
        MEMF(font + 4) = real(40);
        MEMF(font + 0x14) = real(8);
        MEMF(font + 0x18) = real(4);
        MEMF(font + 0x6C) = rnd() % 10 ? real(2) : 0.0f;
        MEM16(font + 0x30) = 126;
        MEM32(font + 0x34) = table;
        MEM8(font + 0x39) = !last && rnd() % 16 == 0;
        MEM32(font + 0x3C) = 0;
        MEM32(font + 0x40) = glyphs;
        for (i = 0; i <= 126; i++)
            MEM16(table + 2 * i) = (uint16_t)(rnd() % 8 ? 1 + rnd() % 90 : 0);
        for (i = 0; i < 96; i++) {
            MEM16(glyphs + 24 * i + 0x10) = (uint16_t)(rnd() % 40 - 10);
            MEM16(glyphs + 24 * i + 0x14) = (uint16_t)(rnd() % 40 - 5);
        }
        for (i = 0; i < (int)len; i++)
            MEM16(text + 2 * i) = (uint16_t)(!last && rnd() % 10 == 0 ? 10 : !last && rnd() % 20 == 0 ? rnd() : 32 + rnd() % 95);
        MEM16(text + 2 * len) = 0;
        slot = !last && rnd() % 16 == 0 ? 0x777u : 0;
        args[0] = last || rnd() % 50 ? text : 0;
        args[1] = DATA + 0xA000;
        args[2] = last || rnd() % 50 ? DATA + 0xA004 : 0;
        args[3] = rnd() % 2;
        args[4] = last || rnd() % 2 ? 0xFFFFFFFFu : rnd() % 12;
        memset(AT(DATA + 0xA000), 0xEE, 8);
        a = call(0, sub_002788E0, font, args, 5);
        memcpy(want, AT(DATA + 0xA000), 8);
        memset(AT(DATA + 0xA000), 0xEE, 8);
        b = call(1, sub_002788E0, font, args, 5);
        check("a text size", same(&a, &b, 1) && !memcmp(want, AT(DATA + 0xA000), 8));
    }
    times("CXBFont_MeasureText (12)", sub_002788E0, DATA + 0x20000, args, 5);

    MEMF(0x486E50) = 0.0f; MEMF(0x486E5C) = 1000.0f; MEMF(0x486E80) = 2.0f; MEMF(0x486F48) = 4.0f;
    MEMF(0x486F60) = -1.0f; MEMF(0x48C754) = 0.75f; MEMF(0x489588) = 0.25f; MEMF(0x4C9544) = -9.81f;
    MEMF(0x48B250) = 9.999999747378752e-05f; MEMF(0x59535C) = 0.7f;
    MEMF(0x49CBDC) = -1.5f; MEMF(0x49CBE0) = -0.55f; MEMF(0x49CBE8) = 0.1f;
    MEMF(0x4CEAC0) = -9.999999747378752e-06f; MEMF(0x48BCF8) = 9.999999747378752e-06f; MEMF(0x4CEAD0) = 9.999999439624929e-11f;
    MEM32(0x56F694) = MEM32(0x5E4EE0) = DATA + 0x3F000;
    MEM32(DATA + 0x3F000 + 0x34) = PRINT_VA;
    MEM32(0x4C8D60 + 8) = 0x243F70;
    MEM32(0x4C8D60 + 0x10) = 0x53580;
    tyres(cases);
    line(cases);
    speeds(cases);
    bodies(cases);

    printf(failures ? "%d failures\n" : "all equal\n", failures);
    return failures != 0;
}
