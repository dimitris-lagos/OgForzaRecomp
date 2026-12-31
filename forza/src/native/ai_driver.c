/* The AI's driver, natively: CPredictiveController_ComputeCarControls
 * (0x00250550) with everything below it, and the two drivers above it.
 *
 * What the original does again and again and this does once a step:
 *   - the racing line's window is opened once and a point of the line is read
 *     from it directly (AdLine), not through a virtual call and a ring lookup;
 *   - whether the line is a learned one is asked once, not ten times;
 *   - the way across the track at the car gives the width and the camber from
 *     one root, and the track's tangent there serves steering and slope.
 *
 * Left to the lifted code, before anything is written: a start (its own small
 * controller), a player whose use the title reports, a line of another class,
 * a NaN in what comes from the car. */
#include <intrin.h>
#include <xmmintrin.h>
#include <stdio.h>
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <math.h>

#define RECOMP_X87_LOCALS       /* the host's x87 does the title's x87 arithmetic */
#include "recomp_types.h"
#include "recomp_manual_memory.h"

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

#include "native_math.h"
#include "ai_line.h"
#include "ai_predict.h"
#include "ai_driver.h"

/* Floats of the title's data this file uses, at their guest addresses. */
#define AD_K_HUNDREDTH    0x00486F10u   /* 0.01 */
#define AD_K_FIFTH        0x00486F14u   /* 0.2 */
#define AD_K_ONE_HALF     0x00486F24u   /* 1.5 */
#define AD_K_FOUR         0x00486F48u
#define AD_K_NEG_HALF     0x00486F58u
#define AD_K_THOUSAND     0x00486E5Cu
#define AD_K_HUNDRED      0x00487248u
#define AD_K_TEN          0x00487258u
#define AD_K_TENTH        0x0048725Cu   /* 0.1 */
#define AD_K_FIVE         0x00487DC8u
#define AD_K_08           0x0048864Cu   /* 0.8 */
#define AD_K_09           0x00488658u   /* 0.9 */
#define AD_K_QUARTER      0x00489588u
#define AD_K_TWO_PI       0x00489B6Cu
#define AD_K_FORTY        0x0048A3E4u
#define AD_K_FIFTEEN      0x0048A4C8u
#define AD_K_255          0x0048BCECu
#define AD_K_UNIT_HI      0x0048BCF8u   /* 1e-5 and -1e-5: a squared length that counts as 1 */
#define AD_K_UNIT_LO      0x004CEAC0u
#define AD_K_LENGTH_MIN   0x004CEAD0u   /* 1e-10, squared */
#define AD_K_THREE        0x0048BFB4u
#define AD_K_THREE_4TH    0x0048C754u   /* 0.75 */
#define AD_K_25           0x0048C83Cu   /* 2.5 */
#define AD_K_04           0x0048C8F0u   /* 0.4 */
#define AD_K_11           0x0048C934u   /* 1.1 */
#define AD_K_125          0x0048C9C8u   /* 1.25 */
#define AD_K_NEG_FIVE     0x00494ED4u
#define AD_K_FORTIETH     0x0049511Cu   /* 0.025 */
#define AD_K_FAR          0x00496D80u   /* 10000 */
#define AD_K_SIX          0x0049BBC4u
#define AD_K_EIGHTH       0x0049F72Cu   /* 0.125 */
#define AD_K_105          0x004A6728u   /* 1.05 */
#define AD_K_GRAVITY      0x004C83A4u   /* 9.81 */
#define AD_K_NEG_GRAVITY  0x004C9544u
#define AD_K_STEER_LO     0x004C8B08u   /* -1.01 */
#define AD_K_BRAKE_GAIN   0x004C94B4u   /* -0.015 */
#define AD_K_LOOK_BACK    0x004C9540u   /* -0.6 */
#define AD_K_2_32         0x00486118u   /* 2^32 */
#define AD_K_FULL_BRAKE   0x0056B54Cu   /* these two are in writable data */
#define AD_K_HOLD_GRIP    0x0056B550u
/* ... and its doubles */
#define AD_KD(addr)       (*(const double *)XBOX_PTR(addr))
#define AD_KD_HALF        0x0048B2A8u
#define AD_KD_TENTH       0x0048C9A8u   /* 0.1 */
#define AD_KD_FIFTH       0x00492608u   /* 0.2 */
#define AD_KD_ONE_HALF    0x00499DE0u   /* 1.5 */
#define AD_KD_NEG_1_5     0x004C94B8u
#define AD_KD_STEER_HI    0x004C8430u   /* 1.01 */

/* Globals of the title. */
#define AD_GAME           0x00592D6Cu   /* -> the game object */
#define AD_GAME_CARS      0x18          /* list of cars: +4 the array, +0x10 the count */
#define AD_GAME_DEMO      0x7F          /* byte: the cars stand and rev */
#define AD_GAME_STEP      0x84
#define AD_GAME_CLOCK     0xB0          /* double */
#define AD_CAR_COUNT      0x0058DD54u   /* int32 */
#define AD_CHECK_ALONE    0x005882DCu   /* byte */
#define AD_ROAD_TABLE     0x005E1448u   /* -> a table by track segment, read from a file */
#define AD_ROAD_DEFAULT   0x0056C1D4u   /* its values without the file */
#define AD_ROAD_SPEED     2u            /* the column used here: below 0 off the road, else a scale */
#define AD_KIND_BASE      0x0023EAE0u   /* AD_DRV_KIND of one kind of driver */

typedef uint8_t AdPc;                   /* a controller in host memory */
#define AD_FP(o, off)     ((float *)((o) + (off)))
#define AD_F(o, off)      (*AD_FP(o, off))
#define AD_U(o, off)      (*(uint32_t *)((o) + (off)))
#define AD_COPY(to, from) (*(uint32_t *)(to) = nm_bits(from))

/* ---- calls that leave this file ------------------------------------------------ */

#define AD_PUSH(v)      do { g_esp -= 4; MEM32(g_esp) = (v); } while (0)
#define AD_PUSH_F(p)    AD_PUSH(nm_bits(p))

static __forceinline double ad_pop_fp(void)
{
    const double v = g_fp_stack[g_fp_top & 7];
    g_fp_top = (g_fp_top + 1) & 7;
    return v;
}

/* Assert_Report (0x0026FF20, cdecl): the title's report of a broken condition.
 * It logs and comes back. */
extern void sub_0026FF20(void);
static __declspec(noinline) void ai_driver_call_Assert(uint32_t expression, uint32_t function, uint32_t file,
                                                       uint32_t line, uint32_t text)
{
    const uint32_t esp = g_esp;
    AD_PUSH(1);
    AD_PUSH(text);
    AD_PUSH(line);
    AD_PUSH(file);
    AD_PUSH(function);
    AD_PUSH(expression);
    AD_PUSH(0x0025073Bu);
    sub_0026FF20();
    g_esp = esp;
    nm_x87_enter();
}

/* CCarDynamics_GetPeakSteerAngle (0x000E4EF0, thiscall: right). */
extern void sub_000E4EF0(void);
static double ai_driver_call_GetPeakSteerAngle(uint32_t dynamics, int right)
{
    const uint32_t esp = g_esp;
    AD_PUSH((uint32_t)right);
    AD_PUSH(0x0024CB97u);
    g_ecx = dynamics;
    sub_000E4EF0();
    g_esp = esp;
    return ad_pop_fp();
}

/* CCarDynamics_GetZeroTorqueThrottle (0x000DC1F0, thiscall). */
extern void sub_000DC1F0(void);
static double ai_driver_call_GetZeroTorqueThrottle(uint32_t dynamics)
{
    const uint32_t esp = g_esp;
    AD_PUSH(0x0024E12Cu);
    g_ecx = dynamics;
    sub_000DC1F0();
    g_esp = esp;
    return ad_pop_fp();
}

/* CSpeedComputer_Init (0x00258660, thiscall: track, line): once per car. */
extern void sub_00258660(void);
static __declspec(noinline) void ai_driver_call_OpenSpeedComputer(uint32_t computer, uint32_t track, uint32_t line)
{
    const uint32_t esp = g_esp;
    AD_PUSH(line);
    AD_PUSH(track);
    AD_PUSH(0x0024C7BAu);
    g_ecx = computer;
    sub_00258660();
    g_esp = esp;
}

/* CSpeedComputer_GetBrakeAdjustedOptimalSpeed (0x00258A60, thiscall: speed,
 * waypoint, top speed, sideways, braking), for what the typed form refuses. */
extern void sub_00258A60(void);
static __declspec(noinline) double ai_driver_call_GetBrakeAdjustedOptimalSpeed(uint32_t computer, const float *speed,
                                    uint32_t waypoint, const float *top, const float *side, const float *braking)
{
    const uint32_t esp = g_esp;
    AD_PUSH_F(braking);
    AD_PUSH_F(side);
    AD_PUSH_F(top);
    AD_PUSH(waypoint);
    AD_PUSH_F(speed);
    AD_PUSH(0x0024C863u);
    g_ecx = computer;
    sub_00258A60();
    g_esp = esp;
    return ad_pop_fp();
}

/* RatioTable_Add (0x0024FA00, thiscall: sum, weight, x, ratio, share): what
 * the car's last step taught about its steering. */
extern void sub_0024FA00(void);
static __declspec(noinline) void ai_driver_call_LearnRatio(uint32_t self, const float *x, const float *ratio, const float *weight)
{
    const uint32_t esp = g_esp;
    AD_PUSH_F(weight);
    AD_PUSH_F(ratio);
    AD_PUSH_F(x);
    AD_PUSH(self + PC_RATIO_WEIGHT);
    AD_PUSH(self + PC_RATIO_SUM);
    AD_PUSH(0x002504F8u);
    g_ecx = self;
    sub_0024FA00();
    g_esp = esp;
}

/* CRaceCoordinator_Update (0x002525D0, thiscall: position, speed, lap, two
 * bytes of the car): moves the window of the line to the car. It reads the
 * position and the speed from the guest's stack, where the original has them. */
extern void sub_002525D0(void);
static __forceinline void ai_driver_call_UpdateRaceCoordinator(uint32_t race, const float *position, const float *speed,
                                                              uint32_t lap, uint32_t flag0, uint32_t flag1)
{
    const uint32_t esp = g_esp, place = esp - 16;
    AD_COPY(NM_F(place + 0), position + 0);
    AD_COPY(NM_F(place + 4), position + 1);
    AD_COPY(NM_F(place + 8), position + 2);
    AD_COPY(NM_F(place + 12), speed);
    g_esp = place;
    AD_PUSH(flag1);
    AD_PUSH(flag0);
    AD_PUSH(lap);
    AD_PUSH(place + 12);
    AD_PUSH(place);
    AD_PUSH(0x0024449Bu);
    g_ecx = race;
    sub_002525D0();
    g_esp = esp;
}

/* CMetaAIDriver_DoLateInitialization (0x0023DB80, thiscall): once, before its first step. */
extern void sub_0023DB80(void);
static void ai_driver_call_DoLateInitialization(uint32_t driver)
{
    AD_PUSH(0x00242080u);
    g_ecx = driver;
    sub_0023DB80();
}

/* CMetaAIDriver_HandleStateTransitions (0x00241270, thiscall). */
extern void sub_00241270(void);
static void ai_driver_call_HandleStateTransitions(uint32_t driver)
{
    AD_PUSH(0x0024211Au);
    g_ecx = driver;
    sub_00241270();
}

/* A virtual function without arguments of an object; `back` is the return
 * address the original leaves on the stack. */
static uint32_t ai_driver_call_Virtual(uint32_t object, uint32_t offset, uint32_t back)
{
    const uint32_t esp = g_esp, target = MEM32(MEM32(object) + offset);
    AD_PUSH(back);
    g_ecx = object;
    RECOMP_ICALL_SAFE_AT(target, esp, back - 3);
    return g_eax;
}

/* The state of the meta driver: a function it keeps the address of (thiscall:
 * 0), as 0x0025AEE0 calls it. */
static void ai_driver_call_State(uint32_t driver)
{
    const uint32_t esp = g_esp, target = MEM32(driver + AD_DRV_KIND);
    AD_PUSH(0);
    AD_PUSH(0x0025AEECu);
    g_ecx = driver;
    RECOMP_ICALL_SAFE_AT(target, esp, 0x0025AEE9u);
}

/* ---- small arithmetic -------------------------------------------------------------- */

/* A constant of the title in a register: nothing has just written it, so
 * movlps may read it. */
static __forceinline __m128 ad_k(uint32_t at)
{
    __m128 v = _mm_setzero_ps();
    return NM_L(v, &NM_K(at));
}

/* v held in [lo, hi] as the title does it: v itself where neither compare
 * holds, so a NaN and the sign of a zero stay. */
static __forceinline __m128 ad_clamp(__m128 v, __m128 lo, __m128 hi)
{
    return _mm_min_ss(hi, _mm_max_ss(lo, v));       /* min: a < b ? a : b, max: a > b ? a : b */
}

static __forceinline __m128 ad_clamp_k(__m128 v, uint32_t lo, uint32_t hi)
{
    return ad_clamp(v, ad_k(lo), ad_k(hi));
}

static __forceinline __m128 ad_clamp_01(__m128 v)
{
    return ad_clamp(v, _mm_setzero_ps(), ad_k(NM_ONE));
}

static __forceinline float ad_float(__m128 v)
{
    float f;
    NM_ST(&f, v);
    return f;
}

/* (x * x + y * y) + z * z, the order of the title's packed form. */
static __forceinline __m128 ad_length_sq(__m128 x, __m128 y, __m128 z)
{
    return NM_ADD(NM_ADD(NM_MUL(x, x), NM_MUL(y, y)), NM_MUL(z, z));
}

static __forceinline __m128 ad_length(const float *v)
{
    return _mm_sqrt_ss(ad_length_sq(NM_LD(v + 0), NM_LD(v + 1), NM_LD(v + 2)));
}

/* a . b in the ground plane, two floats each. */
static __forceinline __m128 ad_dot2(const float *a, const float *b)
{
    return NM_ADD(NM_MUL(NM_LD(a + 0), NM_M(b + 0)), NM_MUL(NM_LD(a + 1), NM_M(b + 1)));
}

/* across . b, with across = (a[1], 0 - a[0]): the sine of the angle from a to
 * b, held in [-1, 1]. */
static __forceinline __m128 ad_sine2(const float *a, const float *b)
{
    const __m128 zero = _mm_setzero_ps();
    const __m128 x = NM_MUL(NM_LD(a + 1), NM_M(b + 0));
    const __m128 y = NM_MUL(NM_SUB(zero, NM_LD(a + 0)), NM_M(b + 1));
    return ad_clamp_k(NM_ADD(x, y), NM_NEG1, NM_ONE);
}

/* fsqrt in place, at the precision nm_x87_enter() set: with /arch:SSE the
 * compiler calls the library for sqrt(). */
static __forceinline double ad_fsqrt(double v)
{
#if defined(_MSC_VER) && defined(_M_IX86)
    double r;
    __asm {
        fld v
        fsqrt
        fstp r
    }
    return r;
#else
    return RECOMP_FP_PC(sqrt(v));
#endif
}

/* The title's asin (0x002F951C) for |v| <= 1:
 * atan2(v, sqrt((1 + v) * (1 - v))), and half of pi at the ends. */
static double ad_asin(float x)
{
    const double v = x;
    double a, b;
    if (!(fabs(v) < 1.0))
        return v < 0.0 ? -1.5707963267948966 : 1.5707963267948966;
    a = RECOMP_FP_PC(1.0 + v);
    b = RECOMP_FP_PC(1.0 - v);
    a = RECOMP_FP_PC(a * b);
    return recomp_atan2(v, ad_fsqrt(a));     /* fpatan does not round to the guest's precision */
}

/* A squared length the title's normalisations take as 1 already. The original
 * subtracts on the x87; the float difference is exact in [0.5, 2] and nowhere
 * near the bounds outside. */
static __forceinline int ad_is_unit(__m128 length_sq)
{
    const __m128 d = NM_SUB(length_sq, NM_M(&NM_K(NM_ONE)));
    return _mm_comige_ss(d, ad_k(AD_K_UNIT_LO)) && _mm_comige_ss(ad_k(AD_K_UNIT_HI), d);
}

/* XGVec2Normalize (0x0026DBCF) in place: v / |v|, v itself when its length
 * counts as 1, zeros when it has none. Root, reciprocal and products are x87. */
static void ad_normalize2(float v[2])
{
    const __m128 x = NM_LD(v + 0), y = NM_LD(v + 1);
    const __m128 s = NM_ADD(NM_MUL(x, x), NM_MUL(y, y));
    float length_sq;
    double k;
    if (ad_is_unit(s))
        return;
    NM_ST(&length_sq, s);
    if (!(length_sq > NM_K(AD_K_LENGTH_MIN))) {
        v[0] = v[1] = 0.0f;
        return;
    }
    k = ad_fsqrt(length_sq);
    k = RECOMP_FP_PC(NM_K(NM_ONE) / k);
    v[0] = (float)RECOMP_FP_PC(k * v[0]);
    v[1] = (float)RECOMP_FP_PC(k * v[1]);
}

static __forceinline uint32_t ad_wrap(uint32_t x, uint32_t n)
{
    return (uint32_t)line_wrap((int32_t)x, (int32_t)n);
}

/* ---- the racing line ------------------------------------------------------------------ */

/* The coordinator's ring of waypoints around the car and the arrays a point of
 * the line is made of (as RlWindow of ai_predict.c). */
typedef struct {
    uint32_t lap, shift, in_use, first, ring, outside;
    const float *chi, *speed;
    const float *middle_x, *middle_y, *middle_z, *side_x, *side_y, *side_z;
    int learned;                        /* CRaceCoordinator_IsLearnedLine (0x00250A50) */
} AdLine;

/* CRaceCoordinator_IsLearnedLine (0x00250A50) of a line. */
static __forceinline int ad_is_learned(uint32_t line)
{
    const uint32_t reader = MEM32(MEM32(line + RL_RACE) + RL_RACE_READER);
    return MEM32(MEM32(MEM32(reader) + RL_READER_TABLE) + RL_TABLE_KIND) == 1;
}

/* 0: another class of line, or sizes the short arithmetic is not right for. */
static int ad_open_line(AdLine *w, uint32_t line)
{
    const uint8_t *const l = NM_B(line), *r, *track;
    uint32_t behind, shift;
    if (AD_U(l, 0) != RL_CLASS)
        return 0;
    r = NM_B(AD_U(l, RL_RACE));
    behind = AD_U(r, RL_RACE_BEHIND);
    w->lap = AD_U(r, RL_RACE_LAP);
    w->ring = AD_U(r, RL_RACE_RING);
    w->first = AD_U(r, RL_RACE_FIRST);
    w->in_use = AD_U(r, RL_RACE_IN_USE);
    shift = w->lap - AD_U(r, RL_RACE_WAYPOINT) + behind;
    if (AD_U(l, RL_LAP) != w->lap || w->lap - 1u >= 0x1FFFFFFFu || w->ring - 1u >= 0x1FFFFFFFu
        || shift >= 0x3FFFFFFFu || w->first >= w->ring || w->in_use > w->ring)
        return 0;
    w->shift = ad_wrap(shift, w->lap);
    w->outside = (uint32_t)((int32_t)(w->first - behind + w->ring - 1u) % (int32_t)w->ring);
    w->chi = NM_F(AD_U(r, RL_RACE_CHI));
    w->speed = NM_F(AD_U(r, RL_RACE_SPEED));
    track = NM_B(AD_U(r, RL_RACE_TRACK));
    w->middle_x = NM_F(AD_U(track, RL_TR_X));
    w->middle_y = NM_F(AD_U(track, RL_TR_Y));
    w->middle_z = NM_F(AD_U(track, RL_TR_Z));
    w->side_x = NM_F(AD_U(track, RL_TR_SIDE_X));
    w->side_y = NM_F(AD_U(track, RL_TR_SIDE_Y));
    w->side_z = NM_F(AD_U(track, RL_TR_SIDE_Z));
    w->learned = ad_is_learned(line);
    return 1;
}

/* CRaceCoordinator_GetBufferIndex (0x00250B60) for a waypoint of the lap. */
static __forceinline int32_t ad_slot(const AdLine *w, uint32_t waypoint)
{
    uint32_t k = w->shift + waypoint;
    if (k >= w->lap)
        k -= w->lap;
    if (k >= w->in_use)
        return (int32_t)w->outside;
    k += w->first;
    return (int32_t)(k >= w->ring ? k - w->ring : k);
}

/* CRacingLine_GetPosition (0x00243F70): the middle of the track plus the
 * line's offset times the way to the edge. */
static __forceinline void ad_point(const AdLine *w, uint32_t waypoint, float p[3])
{
    const __m128 k = NM_LD(w->chi + ad_slot(w, waypoint));
    __m128 a = _mm_setzero_ps(), b = a, c = a;
    NM_L(a, w->side_x + waypoint); a = NM_MUL(a, k);
    NM_L(b, w->side_y + waypoint); b = NM_MUL(b, k);
    NM_L(c, w->side_z + waypoint); c = NM_MUL(c, k);
    NM_ST(p + 0, NM_ADD(a, NM_M(w->middle_x + waypoint)));
    NM_ST(p + 1, NM_ADD(b, NM_M(w->middle_y + waypoint)));
    NM_ST(p + 2, NM_ADD(c, NM_M(w->middle_z + waypoint)));
}

static __forceinline uint32_t ad_next(const AdLine *w, uint32_t waypoint)
{
    return waypoint + 1u == w->lap ? 0 : waypoint + 1u;
}

/* The way of the line at a waypoint in the ground plane, length 1:
 * CRacingLine_GetDirection (0x00243E80), of which every caller here takes x and
 * z, and the normalisation of those two. */
static void ad_line_way(const AdLine *w, uint32_t waypoint, float way[2])
{
    float p0[3], p1[3], length;
    __m128 x, y, z, s, k;
    ad_point(w, waypoint, p0);
    ad_point(w, ad_next(w, waypoint), p1);
    x = NM_SUB(NM_LD(p1 + 0), NM_M(p0 + 0));
    y = NM_SUB(NM_LD(p1 + 1), NM_M(p0 + 1));
    z = NM_SUB(NM_LD(p1 + 2), NM_M(p0 + 2));
    s = ad_length_sq(x, y, z);
    if (!ad_is_unit(s)) {
        if (_mm_comigt_ss(s, NM_M(&NM_K(AD_K_LENGTH_MIN)))) {
            NM_ST(&length, _mm_sqrt_ss(s));
            k = NM_DIV(ad_k(NM_ONE), NM_M(&length));
            x = NM_MUL(x, k);
            z = NM_MUL(z, k);
        } else {
            x = z = _mm_setzero_ps();
        }
    }
    NM_ST(way + 0, x);
    NM_ST(way + 1, z);
    ad_normalize2(way);
}

/* ---- the road ------------------------------------------------------------------------- */

/* The way across the track at a waypoint, x y z: Track_GetSideVector
 * (0x00027F50, thiscall: out, waypoint). */
static __forceinline void ad_side(const uint32_t *spline, uint32_t waypoint, float side[3])
{
    AD_COPY(side + 0, TS_ARRAY(spline, TS_SIDE_X) + waypoint);
    AD_COPY(side + 1, TS_ARRAY(spline, TS_SIDE_Y) + waypoint);
    AD_COPY(side + 2, TS_ARRAY(spline, TS_SIDE_Z) + waypoint);
}

/* TrackMatrix_GetNormalSlope (0x0024D750): the rise of the track by its length,
 * from the tangent. */
static __forceinline double ad_slope(const float tangent[3])
{
    float length;
    NM_ST(&length, ad_length(tangent));
    return RECOMP_FP_PC((double)tangent[1] / length);
}

/* TrackSegmentation_FindSegment (0x0025A990) as Track_FindSegment (0x0023A290)
 * asks it: the segment a waypoint is in, the last one if in none. */
static uint32_t ad_segment(int32_t waypoint)
{
    const uint8_t *const g = NM_B(NM_U(*NM_U(TS_TRACK))[TS_SPLINE / 4] + 0x104u);
    const int32_t last = (int32_t)AD_U(g, 0) - 1;
    const int32_t *const start = (const int32_t *)NM_U(AD_U(g, 0x10)), *const end = (const int32_t *)NM_U(AD_U(g, 0x24));
    int32_t i;
    for (i = 0; i < last; i++)
        if (waypoint >= start[i] && waypoint < end[i])
            return (uint32_t)i;
    return (uint32_t)last;
}

/* The road table's value for the segment of a waypoint (0x0023A180). */
static __forceinline float ad_road_speed(uint32_t waypoint)
{
    const uint32_t table = *NM_U(AD_ROAD_TABLE), segment = ad_segment((int32_t)waypoint);
    if (!*NM_B(table))
        return NM_K(AD_ROAD_DEFAULT + AD_ROAD_SPEED * 4);
    /* a signed index: without a segment it is -1 */
    return NM_F(MEM32(table + 0x0C))[(int32_t)((uint32_t)MEM16(table + 0x16) * AD_ROAD_SPEED + segment)];
}

/* ---- one step of one controller -------------------------------------------------------- */

typedef struct {
    AdPc *s;                            /* the controller */
    uint32_t self;
    AdLine line;
    const uint32_t *spline;             /* the track's */
    float tangent[3];                   /* the track's at the car's waypoint */
} AdStep;

static __forceinline void ad_tangent(AdStep *c)
{
    TrackSpline_GetTangent(*NM_U(TS_TRACK), c->tangent, (int32_t)AD_U(c->s, PC_WAYPOINT));
}

/* Everything a function here reads the line for; waypoint is the car's. 0 with
 * nothing written: the lifted code's. */
static int ad_open(AdStep *c, uint32_t self, uint32_t waypoint)
{
    AdPc *const s = NM_B(self);
    c->s = s;
    c->self = self;
    if (!ad_open_line(&c->line, AD_U(s, PC_LINE)) || AD_U(s, PC_LAP) != c->line.lap || waypoint >= c->line.lap)
        return 0;
    c->spline = line_spline(*NM_U(TS_TRACK));
    return 1;
}

/* No NaN in what the last steps left, where two could meet. */
static __forceinline int ad_sound(const AdPc *s)
{
    return nm_no_nan(AD_FP(s, PC_FORWARD), 9) && nm_no_nan(AD_FP(s, PC_OFFSET), 5) && nm_no_nan(AD_FP(s, PC_SIDE_ACCEL), 10)
        && nm_no_nan(AD_FP(s, PC_LAST_FORWARD), 2) && nm_no_nan(AD_FP(s, PC_LAST_STEER), 4);
}

/* ReadCarState (0x0024DDD0): where the car is, how fast and how far off the
 * line, from the player's context. */
static void ad_read_car_state(AdStep *c)
{
    AdPc *const s = c->s;
    const uint8_t *const player = NM_B(MEM32(AD_U(s, PC_CAR) + AP_CAR_PLAYER));
    const uint32_t waypoint = AD_U(player, AP_PL_WAYPOINT), place = AD_U(player, AP_PL_ON_TRACK);
    const float *const chi = c->line.chi + ad_slot(&c->line, waypoint);
    const float *const offset = place ? NM_F(place + AP_ON_OFFSET) : &NM_K(NM_ZERO);
    float side[3], width, off;
    double edge;
    int i;
    AD_U(s, PC_WAYPOINT) = waypoint;
    for (i = 0; i < 3; i++) {
        AD_U(s, PC_FORWARD + i * 4) = AD_U(player, AP_PL_FORWARD + i * 4);
        AD_U(s, PC_VELOCITY + i * 4) = AD_U(player, AP_PL_VELOCITY + i * 4);
        AD_U(s, PC_POSITION + i * 4) = AD_U(player, AP_PL_POSITION + i * 4);
    }
    NM_ST(AD_FP(s, PC_SPEED), ad_length(AD_FP(player, AP_PL_VELOCITY)));
    s[PC_STANDING] = MEM32(AD_U(s, PC_DYNAMICS) + AD_DYN_GEAR) == 0;
    AD_COPY(AD_FP(s, PC_OFFSET), offset);
    AD_F(s, PC_OFF_LINE) = (float)RECOMP_FP_PC((double)*offset - *chi);
    ad_side(c->spline, waypoint, side);
    NM_ST(&width, ad_length(side));
    AD_COPY(AD_FP(s, PC_HALF_WIDTH), &width);
    off = ad_float(NM_MUL(NM_LD(&width), NM_M(AD_FP(s, PC_OFF_LINE))));
    AD_F(s, PC_OFF_LINE_M) = off;
    AD_F(s, PC_CAMBER) = (float)-RECOMP_FP_PC((double)side[1] / width);     /* Track_GetCamberSine (0x0022E120) */
    s[PC_AT_EDGE] = 0;
    if (off > 0.0f && *chi > 0.0f) {
        edge = RECOMP_FP_PC((double)TS_ARRAY(c->spline, TS_OFFSET_MAX)[waypoint] - NM_K(NM_ONE));
        s[PC_AT_EDGE] = NM_K(NM_TWO) > RECOMP_FP_PC(fabs(edge) * width);
    }
    if (0.0f > off && 0.0f > *chi) {
        edge = RECOMP_FP_PC((double)TS_ARRAY(c->spline, TS_OFFSET_MIN)[waypoint] + NM_K(NM_ONE));
        s[PC_AT_EDGE] = NM_K(NM_TWO) > RECOMP_FP_PC(fabs(edge) * width);
    }
    if ((int32_t)AD_U(s, PC_BOOST) > 0) {
        const __m128 grip = NM_ADD(NM_LD(AD_FP(s, PC_BOOST_GRIP)), NM_M(&NM_K(NM_ONE)));
        NM_ST(AD_FP(s, PC_SIDE_SCALE), grip);
        NM_ST(AD_FP(s, PC_BRAKE_SCALE), grip);
        s[PC_BRAKE_HELP] = 1;
        s[PC_TURN_HELP] = 1;
    }
}

/* UpdateWheelSlip (0x0024C680): the mean of the wheels' slip, with a quarter
 * more for each wheel that has none at all. */
static void ad_update_slip(AdPc *s)
{
    const float *const slip = NM_F(AD_U(s, PC_DYNAMICS) + AD_DYN_WHEEL_SLIP);
    const __m128 quarter = ad_k(AD_K_QUARTER);
    __m128 sum = NM_LD(slip), v;
    uint32_t still = *slip == 0.0f, i;
    for (i = 1; i < 4; i++) {
        const float *const w = slip + i * (CL_WHEEL_STEP / 4);
        still += *w == 0.0f;
        sum = NM_ADD(NM_LD(w), sum);
    }
    v = NM_MUL(NM_LD(&nm_itof_table[still].f), quarter);
    v = NM_ADD(v, sum);
    v = NM_MUL(v, quarter);
    v = NM_ADD(v, NM_MUL(NM_LD(AD_FP(s, PC_SLIP)), _mm_setzero_ps()));
    NM_ST(AD_FP(s, PC_SLIP), v);
}

/* UpdateGrip (0x0024E080): the sideways and braking acceleration to plan with. */
static void ad_update_grip(AdPc *s, int learned)
{
    if (learned) {
        AD_U(s, PC_BRAKE_ACCEL) = AD_U(s, PC_BRAKE_LEARNED);
        AD_U(s, PC_SIDE_ACCEL) = AD_U(s, PC_SIDE_LEARNED);
    } else {
        const double at = RECOMP_FP_PC(RECOMP_FP_PC((double)AD_F(s, PC_SPEED) / AD_F(s, PC_SPEED_STEP)) * AD_KD(AD_KD_FIFTH));
        int32_t i = (int32_t)recomp_leaf_002F8078(at);
        __m128 v;
        if (i > 0x13)
            i = 0x13;
        v = NM_LD(NM_F(AD_U(s, PC_SIDE_TABLE) + 0x20));
        v = NM_MUL(v, NM_M(AD_FP(s, PC_SIDE_SHARE)));
        v = NM_MUL(v, NM_M(AD_FP(s, PC_SIDE_SCALE)));
        NM_ST(AD_FP(s, PC_SIDE_ACCEL), v);
        v = NM_LD(NM_F(AD_U(s, PC_BRAKE_TABLE)) + i);
        v = NM_MUL(v, NM_M(AD_FP(s, PC_BRAKE_SHARE)));
        v = NM_MUL(v, NM_M(AD_FP(s, PC_BRAKE_SCALE)));
        NM_ST(AD_FP(s, PC_BRAKE_ACCEL), v);
    }
    AD_F(s, PC_HOLD_THROTTLE) = (float)ai_driver_call_GetZeroTorqueThrottle(AD_U(s, PC_DYNAMICS));
}

/* ---- steering ----------------------------------------------------------------------------- */

/* FindLookAheadPoint (0x0024C070): the place on the line `distance` metres
 * ahead of the car: a waypoint and the fraction of the way to the next. */
static void ad_find_look_ahead(const AdStep *c, const float *distance, uint32_t *waypoint, float *fraction)
{
    const AdLine *const w = &c->line;
    const uint32_t place = MEM32(MEM32(AD_U(c->s, PC_CAR) + AP_CAR_PLAYER) + AP_PL_ON_TRACK);
    const __m128 zero = _mm_setzero_ps(), one = ad_k(NM_ONE), far = NM_LD(distance);
    uint32_t at = AD_U(c->s, PC_WAYPOINT), next = ad_next(w, at);
    __m128 part = place ? NM_LD(NM_F(place + AP_ON_FRACTION)) : ad_k(NM_ZERO);
    __m128 gone = zero, x0, y0, z0, x1, y1, z1, length, sum;
    float p[3];
    ad_point(w, at, p);
    x0 = NM_LD(p + 0); y0 = NM_LD(p + 1); z0 = NM_LD(p + 2);
    for (;;) {
        ad_point(w, next, p);
        x1 = NM_LD(p + 0); y1 = NM_LD(p + 1); z1 = NM_LD(p + 2);
        length = _mm_sqrt_ss(ad_length_sq(NM_SUB(x1, x0), NM_SUB(y1, y0), NM_SUB(z1, z0)));
        sum = NM_ADD(NM_MUL(NM_SUB(one, part), length), gone);
        if (_mm_comige_ss(sum, far))
            break;
        gone = sum;
        part = zero;
        at = next;
        next = ad_next(w, next);
        x0 = x1; y0 = y1; z0 = z1;
    }
    part = NM_ADD(NM_DIV(NM_SUB(far, gone), length), part);
    if (_mm_comigt_ss(zero, part) || _mm_comigt_ss(part, one))
        part = one;
    *waypoint = at;
    NM_ST(fraction, part);
}

double RatioTable_Interpolate(uint32_t sum, uint32_t weight, const float *x)
{
    const int32_t n = (int32_t)MEM32(sum + 0x0C);
    const float *const a = NM_F(MEM32(sum + 8)), *const b = NM_F(MEM32(weight + 8));
    int32_t i = (int32_t)recomp_leaf_002F8078(recomp_leaf_002F95E7(*x)), j = i;
    const float part = ad_float(NM_SUB(NM_LD(x), _mm_cvtsi32_ss(_mm_setzero_ps(), i)));
    double share, u, v;
    if (NM_K(NM_HALF) > part && i > 0)
        j = i - 1;
    if (part >= NM_K(NM_HALF) && i < n - 1)
        j = i + 1;
    if (i >= n)
        i = n - 1;
    if (j >= n)
        j = n - 1;
    share = fabs(RECOMP_FP_PC(AD_KD(AD_KD_HALF) - part));
    u = RECOMP_FP_PC((double)a[i] / b[i]);
    u = RECOMP_FP_PC(u * RECOMP_FP_PC(NM_K(NM_ONE) - share));
    v = RECOMP_FP_PC((double)a[j] / b[j]);
    v = RECOMP_FP_PC(v * share);
    return RECOMP_FP_PC(u + v);
}

/* SteerToPoint (0x0024E2A0): the steering that brings the car to `point` going
 * the way `way`. A cubic from the car (its direction) to the point is followed
 * for a part of its length; there its direction and the way to it from the car
 * give two angles, whose mix, over the ratio learned for this speed, is the
 * steering. way comes back as the curve's direction there. */
static void ad_steer_to_point(const AdStep *c, const float point[3], float way[2], float *steer)
{
    AdPc *const s = c->s;
    float dir[2], to[2], aim[2], v[2], length, inv, first, angle, off, turn, ratio_x, speed;
    __m128 x, z, l, t0x, t0z, t1x, t1z, dx, dz, bx, bz, cx, cz, t, k2, k3, k;
    double a, b, u, sine;
    uint8_t *player;
    int i;

    AD_COPY(dir + 0, AD_FP(s, PC_FORWARD));
    AD_COPY(dir + 1, AD_FP(s, PC_FORWARD + 8));
    ad_normalize2(dir);
    dx = NM_SUB(NM_LD(point + 0), NM_M(AD_FP(s, PC_POSITION)));
    dz = NM_SUB(NM_LD(point + 2), NM_M(AD_FP(s, PC_POSITION + 8)));
    l = _mm_sqrt_ss(NM_ADD(NM_MUL(dx, dx), NM_MUL(dz, dz)));
    /* the curve pos + t0 t + b t^2 + c t^3 */
    t0x = NM_MUL(NM_LD(dir + 0), l);
    t0z = NM_MUL(NM_LD(dir + 1), l);
    t1x = NM_MUL(NM_LD(way + 0), l);
    t1z = NM_MUL(NM_LD(way + 1), l);
    k = ad_k(NM_TWO);
    k3 = ad_k(AD_K_THREE);
    bx = NM_SUB(NM_SUB(NM_MUL(dx, k3), NM_MUL(t0x, k)), t1x);
    bz = NM_SUB(NM_SUB(NM_MUL(dz, k3), NM_MUL(t0z, k)), t1z);
    cx = NM_SUB(NM_ADD(t1x, t0x), NM_MUL(dx, k));
    cz = NM_SUB(NM_ADD(t1z, t0z), NM_MUL(dz, k));
    t = NM_LD(AD_FP(s, PC_CURVE_AT));
    x = NM_ADD(NM_MUL(t0x, t), NM_M(AD_FP(s, PC_POSITION)));
    x = NM_ADD(x, NM_MUL(NM_MUL(bx, t), t));
    x = NM_ADD(x, NM_MUL(NM_MUL(NM_MUL(cx, t), t), t));
    z = NM_ADD(NM_LD(AD_FP(s, PC_POSITION + 8)), NM_MUL(t0z, t));
    z = NM_ADD(z, NM_MUL(NM_MUL(bz, t), t));
    z = NM_ADD(z, NM_MUL(NM_MUL(NM_MUL(cz, t), t), t));
    NM_ST(aim + 0, x);
    NM_ST(aim + 1, z);
    /* its direction there */
    k3 = NM_MUL(NM_MUL(t, t), k3);
    k2 = NM_MUL(t, k);
    bx = NM_ADD(NM_ADD(NM_MUL(bx, k2), t0x), NM_MUL(cx, k3));
    bz = NM_ADD(NM_ADD(NM_MUL(bz, k2), t0z), NM_MUL(cz, k3));
    k = NM_DIV(ad_k(NM_ONE), _mm_sqrt_ss(NM_ADD(NM_MUL(bx, bx), NM_MUL(bz, bz))));
    NM_ST(way + 0, NM_MUL(bx, k));
    NM_ST(way + 1, NM_MUL(bz, k));
    /* and the way to it from the car */
    x = NM_SUB(x, NM_M(AD_FP(s, PC_POSITION)));
    z = NM_SUB(z, NM_M(AD_FP(s, PC_POSITION + 8)));
    NM_ST(&length, _mm_sqrt_ss(NM_ADD(NM_MUL(x, x), NM_MUL(z, z))));
    k = NM_DIV(ad_k(NM_ONE), NM_M(&length));
    NM_ST(&inv, k);
    NM_ST(to + 0, NM_MUL(x, k));
    NM_ST(to + 1, NM_MUL(z, k));

    first = (float)ad_asin(ad_float(ad_sine2(dir, to)));
    a = ad_asin(ad_float(ad_sine2(dir, way)));
    a = RECOMP_FP_PC(a * AD_F(s, PC_AIM_SHARE));
    b = RECOMP_FP_PC((double)NM_K(NM_ONE) - AD_F(s, PC_AIM_SHARE));
    b = RECOMP_FP_PC(b * first);
    angle = (float)RECOMP_FP_PC(a + b);

    sine = nm_fsin((double)angle);              /* fsin and fcos do not round to the guest's precision either */
    off = (float)fabs((double)AD_F(s, PC_OFFSET));
    speed = AD_F(s, PC_SPEED);
    turn = angle;
    if (NM_K(AD_K_11) > off) {
        a = RECOMP_FP_PC(sine * speed);
        a = RECOMP_FP_PC(a * inv);
        turn = (float)RECOMP_FP_PC(a + a);
    }
    if (s[PC_LIMITS_TURN] && !AD_U(s, PC_BOOST) && NM_K(AD_K_09) > off && speed > 0.0f) {
        /* no more than the grip gives */
        a = RECOMP_FP_PC(sine * inv);
        u = RECOMP_FP_PC((double)AD_F(s, PC_TURN_SHARE) * AD_F(s, PC_SIDE_ACCEL));
        u = RECOMP_FP_PC(u / RECOMP_FP_PC((double)speed * speed));
        first = (float)fabs(RECOMP_FP_PC(a / u));
        if (first > NM_K(NM_ONE))
            turn = ad_float(NM_DIV(NM_LD(&turn), NM_M(&first)));
    }
    AD_F(s, PC_TURN_GRIP) = 0.0f;
    if (s[PC_TURN_HELP] && speed > 0.0f) {
        const float *const most = AD_FP(s, (int32_t)AD_U(s, PC_BOOST) > 0 ? PC_BOOST_GRIP : PC_TURN_GRIP_MAX);
        a = RECOMP_FP_PC(sine * inv);
        u = RECOMP_FP_PC((double)AD_F(s, PC_SIDE_ACCEL) / AD_F(s, PC_SIDE_SCALE));
        u = RECOMP_FP_PC(u / RECOMP_FP_PC((double)speed * speed));
        first = (float)fabs(RECOMP_FP_PC(a / u));
        if (first > NM_K(AD_K_08)) {
            x = NM_SUB(NM_LD(&first), NM_M(&NM_K(AD_K_08)));
            NM_ST(AD_FP(s, PC_TURN_GRIP), ad_clamp(x, _mm_setzero_ps(), NM_LD(most)));
        }
    }
    if (s[PC_HOLDS_CAMBER] && speed > 0.0f) {
        x = NM_DIV(NM_LD(AD_FP(s, PC_CAMBER)), NM_M(&speed));
        x = NM_MUL(x, NM_M(&NM_K(AD_K_GRAVITY)));
        NM_ST(&turn, NM_ADD(x, NM_M(&turn)));
    }
    NM_ST(&ratio_x, NM_MUL(NM_LD(&speed), NM_M(&NM_K(AD_K_FIFTH))));
    a = RatioTable_Interpolate(c->self + PC_RATIO_SUM, c->self + PC_RATIO_WEIGHT, &ratio_x);
    AD_F(s, PC_STEER_RATIO) = (float)a;
    *steer = (float)RECOMP_FP_PC(turn / a);

    /* against the turn the car makes already */
    a = ad_asin(ad_float(ad_sine2(dir, AD_FP(s, PC_LAST_FORWARD))));
    a = RECOMP_FP_PC(a / NM_F(*NM_U(AD_GAME))[AD_GAME_STEP / 4]);
    b = RECOMP_FP_PC((double)AD_F(s, PC_LEARN_GAIN) * AD_F(s, PC_LEARN_GAIN));
    a = RECOMP_FP_PC(a * b);
    a = RECOMP_FP_PC(a * AD_F(s, PC_DAMPING));
    v[0] = (float)a;
    x = NM_ADD(NM_LD(steer), NM_M(v + 0));
    if (_mm_comigt_ss(_mm_setzero_ps(), NM_MUL(x, NM_M(steer))))
        x = _mm_setzero_ps();
    NM_ST(steer, ad_clamp_k(x, NM_NEG1, NM_ONE));

    AD_COPY(AD_FP(s, PC_AIM_POINT), aim + 0);
    AD_U(s, PC_AIM_POINT + 4) = AD_U(s, PC_POSITION + 4);
    AD_COPY(AD_FP(s, PC_AIM_POINT + 8), aim + 1);
    for (i = 0; i < 3; i++)
        AD_U(s, PC_AIM_FROM + i * 4) = AD_U(s, PC_FORWARD + i * 4);
    player = NM_B(MEM32(AD_U(s, PC_CAR) + AP_CAR_PLAYER));
    for (i = 0; i < 3; i++) {
        const uint32_t p = nm_bits(point + i);
        AD_U(player, AD_PL_AIM + i * 4) = p;
        AD_U(player, AD_PL_AIM + 0x0C + i * 4) = p;
        AD_U(player, AD_PL_AIM + 0x18 + i * 4) = p;
    }
    AD_U(player, AD_PL_AIM_AGE) = 0;
}

/* Line2D_Intersect (0x0022DBC0, cdecl: a0, a1, b0, b1, on_b, on_a): where two
 * lines in the ground plane meet, as fractions of b and of a. Parallel ones
 * leave both results as they are. */
static __forceinline void ad_intersect(const float *a0, const float *a1, const float *b0, const float *b1, float *on_b, float *on_a)
{
    const __m128 b0x = NM_LD(b0 + 0), b0z = NM_LD(b0 + 2);
    const __m128 bx = NM_SUB(NM_LD(b1 + 0), b0x), bz = NM_SUB(NM_LD(b1 + 2), b0z);
    const __m128 ax = NM_SUB(NM_LD(a0 + 0), NM_LD(a1 + 0)), az = NM_SUB(NM_LD(a0 + 2), NM_LD(a1 + 2));
    const __m128 x = NM_SUB(NM_LD(a0 + 0), b0x), z = NM_SUB(NM_LD(a0 + 2), b0z);
    const __m128 d = NM_SUB(NM_MUL(az, bx), NM_MUL(bz, ax));
    __m128 k;
    if (ad_float(d) == 0.0f)
        return;
    k = NM_DIV(ad_k(NM_ONE), d);
    NM_ST(on_b, NM_MUL(NM_SUB(NM_MUL(x, az), NM_MUL(z, ax)), k));
    NM_ST(on_a, NM_MUL(NM_SUB(NM_MUL(z, bx), NM_MUL(x, bz)), k));
}

/* The part of ComputeSteering for a car that leaves the line and is on the
 * track: another point to go to, and the way back to the line. */
static __declspec(noinline) void ad_return_to_line(const AdStep *c, const float dir[2], const float *distance, float target[3], float way[2])
{
    AdPc *const s = c->s;
    float side[3], back_way[2], back[3], to[2], ahead[3], beyond[3], on_b, on_a;
    const __m128 off = NM_LD(AD_FP(s, PC_OFF_LINE_M));
    __m128 k, rest;
    double w;
    uint32_t waypoint;
    int32_t steps;
    int i;
    ad_side(c->spline, AD_U(s, PC_LOOK_WAYPOINT), side);
    NM_ST(&on_b, ad_length(side));
    steps = _mm_cvttss_si32(NM_MUL(NM_LD(distance), NM_M(&NM_K(AD_K_NEG_HALF))));
    waypoint = ad_wrap(c->line.lap - (uint32_t)steps + AD_U(s, PC_LOOK_WAYPOINT), c->line.lap);
    ad_line_way(&c->line, waypoint, back_way);
    ad_point(&c->line, waypoint, back);
    k = NM_DIV(NM_LD(AD_FP(s, PC_RETURN_LENGTH)), NM_M(&on_b));
    k = NM_MUL(k, off);
    for (i = 0; i < 3; i++)
        NM_ST(target + i, NM_ADD(NM_MUL(NM_LD(side + i), k), NM_M(target + i)));
    w = fabs((double)AD_F(s, PC_OFF_LINE_M));
    w = RECOMP_FP_PC(RECOMP_FP_PC(w - NM_K(NM_ONE)) * NM_K(AD_K_QUARTER));
    on_a = (float)w;
    if (0.0 > w)
        on_a = 0.0f;
    else if (on_a > 1.0f)
        on_a = 1.0f;
    NM_ST(to + 0, NM_SUB(NM_LD(target + 0), NM_M(AD_FP(s, PC_POSITION))));
    NM_ST(to + 1, NM_SUB(NM_LD(target + 2), NM_M(AD_FP(s, PC_POSITION + 8))));
    ad_normalize2(to);
    k = NM_LD(&on_a);
    rest = NM_SUB(ad_k(NM_ONE), k);
    NM_ST(way + 0, NM_ADD(NM_MUL(rest, NM_M(way + 0)), NM_MUL(NM_LD(to + 0), k)));
    NM_ST(way + 1, NM_ADD(NM_MUL(NM_LD(way + 1), rest), NM_MUL(NM_LD(to + 1), k)));
    if (!(fabs((double)AD_F(s, PC_OFF_LINE_M)) > NM_K(NM_ONE)))
        return;
    /* the car's way: does it cross the way to the line, and then the edge? */
    for (i = 0; i < 3; i += 2)
        NM_ST(ahead + i, NM_ADD(NM_LD(AD_FP(s, PC_FORWARD + i * 4)), NM_M(AD_FP(s, PC_POSITION + i * 4))));
    ad_intersect(AD_FP(s, PC_POSITION), ahead, target, back, &on_b, &on_a);
    if (!(on_b > 0.0f && 1.0f > on_b))
        return;
    for (i = 0; i < 3; i += 2)
        NM_ST(beyond + i, NM_ADD(NM_LD(target + i), NM_M(side + i)));
    ad_intersect(AD_FP(s, PC_POSITION), ahead, target, beyond, &on_b, &on_a);
    if (!(ad_float(NM_MUL(NM_LD(AD_FP(s, PC_OFF_LINE)), NM_M(&on_b))) > 0.0f))
        return;
    k = NM_LD(&on_a);
    for (i = 0; i < 3; i++)
        NM_ST(target + i, NM_ADD(NM_MUL(k, NM_M(AD_FP(s, PC_FORWARD + i * 4))), NM_M(AD_FP(s, PC_POSITION + i * 4))));
    AD_COPY(way + 0, dir + 0);
    AD_COPY(way + 1, dir + 1);
}

/* The end of ComputeSteering for a driver that learns: how far the last
 * steering turned the car in this step. */
static void ad_learn_steering(AdStep *c, const float dir[2])
{
    AdPc *const s = c->s;
    const float last = AD_F(s, PC_LAST_STEER);
    float turned, size, ratio, weight, x;
    if (last == 0.0f || !(NM_K(AD_K_08) > fabs((double)AD_F(s, PC_OFFSET))))
        return;
    turned = (float)ad_asin(ad_float(ad_sine2(AD_FP(s, PC_LAST_FORWARD), dir)));
    if (!(AD_F(s, PC_LEARN_SLIP) > AD_F(s, PC_SLIP)))
        return;
    if (!(ad_float(NM_MUL(NM_LD(&turned), NM_M(&last))) > 0.0f))
        return;
    size = (float)fabs((double)last);
    if (!(size > NM_K(AD_K_FORTIETH)) || !(NM_K(AD_K_QUARTER) > size))
        return;
    ratio = (float)RECOMP_FP_PC(RECOMP_FP_PC((double)turned / NM_F(*NM_U(AD_GAME))[AD_GAME_STEP / 4]) * last);
    NM_ST(&weight, NM_MUL(NM_LD(&last), NM_M(&last)));
    NM_ST(&x, NM_MUL(NM_LD(AD_FP(s, PC_SPEED)), NM_M(&NM_K(AD_K_FIFTH))));
    ai_driver_call_LearnRatio(c->self, &x, &ratio, &weight);
    if (AD_F(s, PC_LAST_SPEED) >= NM_K(AD_K_FIFTEEN) && NM_K(AD_K_FORTY) >= AD_F(s, PC_LAST_SPEED)) {
        NM_ST(AD_FP(s, PC_LEARN_SUM), NM_ADD(NM_LD(AD_FP(s, PC_LEARN_SUM)), NM_M(&ratio)));
        NM_ST(AD_FP(s, PC_LEARN_WEIGHT), NM_ADD(NM_LD(&weight), NM_M(AD_FP(s, PC_LEARN_WEIGHT))));
    }
}

/* ComputeSteering (0x0024FCA0). c->tangent must be the car's waypoint's. */
static void ad_compute_steering(AdStep *c, float *steer)
{
    AdPc *const s = c->s;
    const AdLine *const w = &c->line;
    const __m128 zero = _mm_setzero_ps();
    float dir[2], v[2], way[2], target[3], p0[3], p1[3], over, distance, fraction;
    __m128 x, y, k, rest;
    double far, u;
    int same, i;

    AD_COPY(dir + 0, AD_FP(s, PC_FORWARD));
    AD_COPY(dir + 1, AD_FP(s, PC_FORWARD + 8));
    ad_normalize2(dir);
    AD_COPY(v + 0, c->tangent + 0);
    AD_COPY(v + 1, c->tangent + 2);
    ad_normalize2(v);
    NM_ST(AD_FP(s, PC_ALONG_TRACK), ad_dot2(dir, v));
    ad_line_way(w, AD_U(s, PC_WAYPOINT), v);
    NM_ST(AD_FP(s, PC_ALONG_LINE), ad_dot2(dir, v));

    /* how far ahead: a time, longer the less the steering does, times the
     * speed, and more for a car beside the track */
    u = RECOMP_FP_PC(fabs((double)AD_F(s, PC_OFFSET)) - NM_K(NM_ONE));
    over = (float)u;
    if (0.0 > u)
        over = 0.0f;
    else if (over > 1.0f)
        over = 1.0f;
    x = NM_DIV(NM_LD(AD_FP(s, PC_LEARN_SUM)), NM_M(AD_FP(s, PC_LEARN_WEIGHT)));
    y = NM_DIV(ad_k(NM_TWO), x);
    NM_ST(AD_FP(s, PC_LEARN_RATIO), x);
    NM_ST(AD_FP(s, PC_LEARN_GAIN), y);
    x = NM_MUL(NM_LD(AD_FP(s, PC_LOOK_TIME_SCALE)), y);
    x = ad_clamp(x, zero, NM_LD(AD_FP(s, PC_LOOK_TIME_MAX)));
    NM_ST(AD_FP(s, PC_LOOK_TIME), x);
    x = NM_MUL(x, NM_M(AD_FP(s, PC_SPEED)));
    x = ad_clamp(x, NM_LD(AD_FP(s, PC_LOOK_MIN)), NM_LD(AD_FP(s, PC_LOOK_MAX)));
    NM_ST(&distance, x);
    u = RECOMP_FP_PC((double)(int32_t)AD_U(s, PC_LOOK_EXTRA) * AD_F(s, PC_LOOK_EXTRA_SCALE));
    far = RECOMP_FP_PC(recomp_leaf_002F95E7(u) * over);
    far = RECOMP_FP_PC(far + distance);
    distance = (float)far;
    if (AD_F(s, PC_LOOK_MIN) > far)
        AD_COPY(&distance, AD_FP(s, PC_LOOK_MIN));
    if (distance > AD_F(s, PC_LOOK_MAX))
        AD_COPY(&distance, AD_FP(s, PC_LOOK_MAX));
    ad_find_look_ahead(c, &distance, &AD_U(s, PC_LOOK_WAYPOINT), &fraction);

    /* CRacingLine_GetPositionInterpolated (0x00243DB0) */
    ad_point(w, AD_U(s, PC_LOOK_WAYPOINT), p0);
    ad_point(w, ad_next(w, AD_U(s, PC_LOOK_WAYPOINT)), p1);
    k = NM_LD(&fraction);
    rest = NM_SUB(ad_k(NM_ONE), k);
    for (i = 0; i < 3; i++)
        NM_ST(target + i, NM_ADD(NM_MUL(NM_LD(p0 + i), rest), NM_MUL(NM_LD(p1 + i), k)));
    ad_line_way(w, AD_U(s, PC_LOOK_WAYPOINT), way);

    if (!s[PC_AT_EDGE] && s[PC_LEAVES_LINE] && NM_K(AD_K_09) > fabs((double)AD_F(s, PC_OFFSET)))
        ad_return_to_line(c, dir, &distance, target, way);
    ad_steer_to_point(c, target, way, steer);

    same = ad_float(NM_MUL(NM_LD(AD_FP(s, PC_OFF_LINE_M)), NM_M(steer))) > 0.0f;
    if (w->learned && !(*steer == 0.0f)) {
        float more = 0.0f;
        if (same)
            more = (float)Float_RangeMap((float)fabs((double)AD_F(s, PC_OFF_LINE_M)), 0.1f, 1.0, 0.0, 1.5);
        x = NM_ADD(NM_LD(&more), NM_M(&NM_K(AD_K_ONE_HALF)));
        NM_ST(AD_FP(s, PC_STEER_GAIN), x);
        NM_ST(steer, NM_MUL(NM_LD(steer), x));
    }
    if (s[PC_OFF_ROAD] && same)
        NM_ST(steer, NM_MUL(NM_LD(AD_FP(s, PC_OFF_GAIN)), NM_M(steer)));
    if (s[PC_LEARNS] && s[PC_HAS_LAST])
        ad_learn_steering(c, dir);
}

/* LimitSteering (0x0024CB70): no further than where the front tyres hold most. */
static void ad_limit_steering(AdPc *s, float *steer)
{
    const uint32_t dynamics = AD_U(s, PC_DYNAMICS);
    float peak;
    __m128 scale;
    double most;
    most = ai_driver_call_GetPeakSteerAngle(dynamics, *steer > 0.0f);
    peak = (float)RECOMP_FP_PC(most / NM_F(dynamics)[AD_DYN_STEER_LOCK / 4]);
    AD_F(s, PC_PEAK_STEER) = peak;
    scale = ad_k(NM_ONE);
    if (s[PC_LIMITS_STEER])
        scale = ad_clamp_k(NM_SUB(ad_k(AD_K_105), NM_M(AD_FP(s, PC_SLIP))), AD_K_TENTH, NM_ONE);
    NM_ST(AD_FP(s, PC_STEER_SCALE), scale);
    if (fabs((double)*steer) > RECOMP_FP_PC(fabs((double)peak) * AD_F(s, PC_STEER_SCALE)))
        *steer = peak;
}

/* ---- pedals ----------------------------------------------------------------------------------- */

/* GetTargetSpeed (0x0024C760): how fast the car may be at a waypoint. */
static float ad_target_speed(AdStep *c, uint32_t waypoint)
{
    AdPc *const s = c->s;
    const int learned = c->line.learned;
    const float *const side = AD_FP(s, learned ? PC_SIDE_LEARNED : PC_SIDE_ACCEL);
    const float *const braking = AD_FP(s, learned ? PC_BRAKE_LEARNED : PC_BRAKE_ACCEL);
    const uint32_t computer = c->self + PC_COMPUTER;
    float speed, scale;
    double v;
    if (!AD_U(s, PC_COMPUTER)) {
        const uint32_t matrix = *NM_U(TS_TRACK);
        ai_driver_call_OpenSpeedComputer(computer, *NM_B(matrix + 8) ? MEM32(matrix + 4) : 0, learned ? 0 : AD_U(s, PC_LINE));
    }
    if (!CSpeedComputer_GetBrakeAdjustedOptimalSpeed(computer, waypoint, AD_FP(s, PC_TOP_SPEED), side, braking, &v))
        v = ai_driver_call_GetBrakeAdjustedOptimalSpeed(computer, AD_FP(s, PC_SPEED), waypoint, AD_FP(s, PC_TOP_SPEED), side, braking);
    speed = (float)v;
    if (learned) {
        scale = (float)fabs((double)c->line.speed[ad_slot(&c->line, waypoint)]);
        if (scale == NM_K(AD_K_HUNDRED))
            return speed;
        return ad_float(NM_MUL(NM_MUL(NM_LD(&speed), NM_M(&scale)), NM_M(&NM_K(AD_K_HUNDREDTH))));
    }
    scale = (float)fabs((double)ad_road_speed(waypoint));
    if (NM_K(AD_K_QUARTER) > scale)
        return ad_float(NM_MUL(ad_k(AD_K_QUARTER), NM_M(&speed)));
    if (scale > NM_K(AD_K_25))
        scale = NM_K(AD_K_25);
    return ad_float(NM_MUL(NM_LD(&scale), NM_M(&speed)));
}

/* The waypoint the speed is planned for, and that speed. */
static __forceinline int ad_plan_speed(AdStep *c)
{
    AdPc *const s = c->s;
    const int ahead = c->line.learned ? 3 : 5;
    AD_U(s, PC_TARGET_WAYPOINT) = ad_wrap(AD_U(s, PC_WAYPOINT) + (uint32_t)ahead, c->line.lap);
    AD_F(s, PC_TARGET_SPEED) = ad_target_speed(c, AD_U(s, PC_TARGET_WAYPOINT));
    return ahead;
}

/* ComputeAccelBrake (0x0024D7B0) while the cars stand and rev. */
static __declspec(noinline) void ad_rev(const AdPc *s, float *throttle, float *brake)
{
    const float t = (float)RECOMP_FP_PC(AD_KD(*NM_U(AD_GAME) + AD_GAME_CLOCK) * AD_KD(AD_KD_FIFTH));
    const int32_t ticks = (int32_t)MEM32(AD_U(s, PC_CAR) + AD_CAR_TICKS);
    double v = (double)ticks, w, level;
    float phase;
    if (ticks < 0)
        v = RECOMP_FP_PC(v + NM_K(AD_K_2_32));
    phase = (float)RECOMP_FP_PC(v * NM_K(AD_K_EIGHTH));
    level = Float_RangeMap(t, 0.0, 1.0, NM_K(AD_K_04), 1.0);
    v = RECOMP_FP_PC((double)phase - NM_K(AD_K_04));
    v = RECOMP_FP_PC(v + v);
    v = RECOMP_FP_PC(v + NM_K(AD_K_SIX));
    v = RECOMP_FP_PC(v * t);
    w = RECOMP_FP_PC((double)phase * NM_K(AD_K_QUARTER));
    v = RECOMP_FP_PC(v + w);
    v = RECOMP_FP_PC(v * NM_K(AD_K_TWO_PI));
    v = nm_fcos(v);
    v = RECOMP_FP_PC(v + NM_K(NM_ONE));
    v = RECOMP_FP_PC(v * NM_K(NM_HALF));
    *throttle = (float)RECOMP_FP_PC(level * v);
    *brake = 0.0f;
}

/* ComputeAccelBrake (0x0024D7B0): throttle and brake for the speed planned a
 * few waypoints ahead. c->tangent must be the car's waypoint's. */
static void ad_compute_accel_brake(AdStep *c, float *throttle, float *brake)
{
    AdPc *const s = c->s;
    const int learned = c->line.learned;
    const __m128 zero = _mm_setzero_ps();
    const float now = AD_F(s, PC_SPEED);
    enum { STOP = 1, COAST, FULL, BRAKE } state;
    float dv, time, pull, x, ahead;
    int capped = 0, hard;
    __m128 v;
    double u;

    if (s[PC_STANDING]) {
        AD_COPY(throttle, &NM_K(NM_ONE));
        *brake = 0.0f;
        return;
    }
    if (*NM_B(*NM_U(AD_GAME) + AD_GAME_DEMO)) {
        ad_rev(s, throttle, brake);
        return;
    }
    ahead = (float)ad_plan_speed(c);
    if (!learned) {
        s[PC_OFF_ROAD] = 0.0f > ad_road_speed(AD_U(s, PC_TARGET_WAYPOINT));
        if (s[PC_OFF_ROAD]) {
            /* a piece of road the car should not be on: slower the further off,
             * and more so on the way out */
            float off = (float)fabs((double)AD_F(s, PC_OFF_LINE_M)), out;
            u = RECOMP_FP_PC(off - fabs((double)AD_F(s, PC_OFF_LAST)));
            out = (float)u;
            if (0.0 > u)
                off = ad_float(NM_ADD(NM_LD(&out), NM_M(&off)));
            off = (float)Float_RangeMap(off, 0.5, 3.0, 0.0, 0.5);
            x = (float)RECOMP_FP_PC((double)off * NM_K(AD_K_FOUR));
            AD_F(s, PC_OFF_GAIN) = (float)Float_RangeMap(x, 0.0, 0.5, 1.0, 2.0);
            if (off > 0.0f)
                NM_ST(AD_FP(s, PC_SPEED_LIMIT), NM_MUL(NM_SUB(ad_k(NM_ONE), NM_M(&off)), NM_M(AD_FP(s, PC_TARGET_SPEED))));
            AD_U(s, PC_OFF_LAST) = AD_U(s, PC_OFF_LINE_M);
        }
    }
    if (AD_F(s, PC_TARGET_SPEED) > AD_F(s, PC_SPEED_LIMIT)) {
        AD_U(s, PC_TARGET_SPEED) = AD_U(s, PC_SPEED_LIMIT);
        capped = 1;
    }

    /* the change of speed wanted, less what the slope does by itself */
    v = NM_LD(AD_FP(s, PC_TARGET_SPEED));
    NM_ST(&dv, NM_SUB(v, NM_M(&now)));
    v = NM_MUL(NM_ADD(v, NM_M(&now)), NM_M(&NM_K(NM_HALF)));
    NM_ST(&time, NM_DIV(NM_MUL(NM_LD(&ahead), NM_M(&NM_K(NM_TWO))), v));
    pull = (float)RECOMP_FP_PC(ad_slope(c->tangent) * NM_K(AD_K_NEG_GRAVITY));
    AD_F(s, PC_ROAD_ACCEL) = pull;
    NM_ST(&x, NM_MUL(NM_LD(&pull), NM_M(&time)));
    if (0.0f > x && 0.0f > dv) {
        if (dv > x)
            x = dv;
    } else if (x > 0.0f && dv > 0.0f && x > dv) {
        x = dv;
    }
    NM_ST(&dv, NM_SUB(NM_LD(&dv), NM_M(&x)));

    hard = 1;
    if (learned) {
        const float percent = c->line.speed[ad_slot(&c->line, AD_U(s, PC_WAYPOINT))];
        hard = (percent > 0.0f && percent != NM_K(AD_K_HUNDRED)) || NM_K(AD_K_NEG_FIVE) > dv;
    }
    if (AD_F(s, PC_TARGET_SPEED) == 0.0f)
        state = STOP;
    else if (NM_K(NM_ONE) >= fabs((double)dv))
        state = COAST;
    else
        state = dv > NM_K(NM_ONE) ? FULL : BRAKE;
    if (!capped) {
        /* the speed a little nearer the car */
        const int32_t back = _mm_cvttss_si32(NM_MUL(NM_LD(&now), NM_M(&NM_K(AD_K_LOOK_BACK))));
        float near_speed;
        if (state == BRAKE && !hard)
            state = COAST;
        near_speed = ad_target_speed(c, ad_wrap(c->line.lap - (uint32_t)back + AD_U(s, PC_TARGET_WAYPOINT), c->line.lap));
        if (!learned && state == COAST && ad_float(NM_SUB(NM_LD(&near_speed), NM_M(&NM_K(NM_ONE)))) >= now) {
            NM_ST(&dv, NM_SUB(NM_LD(&near_speed), NM_M(&now)));
            state = FULL;
        } else if (!learned && state == BRAKE && NM_K(AD_K_HUNDREDTH) >= AD_F(s, PC_LAST_BRAKE) && near_speed >= now) {
            state = COAST;
        }
    }
    v = zero;
    switch (state) {
    case STOP: {
        const float size = (float)fabs((double)now);
        *throttle = 0.0f;
        if (NM_K(NM_HALF) > size)
            AD_COPY(brake, &NM_K(NM_HALF));
        else
            NM_ST(brake, _mm_min_ss(ad_k(NM_ONE), NM_LD(&size)));
        break;
    }
    case COAST:
        v = NM_LD(AD_FP(s, PC_HOLD_THROTTLE));
        NM_ST(throttle, NM_ADD(NM_MUL(v, NM_M(&dv)), v));
        *brake = 0.0f;
        break;
    case FULL:
        AD_COPY(throttle, &NM_K(NM_ONE));
        *brake = 0.0f;
        break;
    case BRAKE:
        *throttle = 0.0f;
        if (learned)
            AD_COPY(brake, &NM_K(NM_ONE));
        else
            NM_ST(brake, NM_DIV(NM_LD(&dv), NM_MUL(NM_LD(AD_FP(s, PC_BRAKE_ACCEL)), NM_M(&time))));
        break;
    }
    NM_ST(throttle, ad_clamp_01(NM_LD(throttle)));
    NM_ST(brake, ad_clamp_01(NM_LD(brake)));
}

/* Along the car, of its acceleration: half of it, signed (inside FollowPedals). */
static __forceinline float ad_half_accel(uint32_t dynamics)
{
    const float *const m = NM_F(dynamics + AD_DYN_BASIS), *const a = NM_F(dynamics + AD_DYN_ACCEL);
    const __m128 x = NM_LD(a + 0), y = NM_LD(a + 1), z = NM_LD(a + 2);
    float v[3], length;
    NM_ST(v + 0, NM_ADD(NM_ADD(NM_MUL(NM_LD(m + 1), y), NM_MUL(NM_LD(m + 2), z)), NM_MUL(x, NM_M(m + 0))));
    NM_ST(v + 1, NM_ADD(NM_ADD(NM_MUL(NM_LD(m + 4), y), NM_MUL(NM_LD(m + 3), x)), NM_MUL(NM_LD(m + 5), z)));
    NM_ST(v + 2, NM_ADD(NM_ADD(NM_MUL(NM_LD(m + 7), y), NM_MUL(NM_LD(m + 6), x)), NM_MUL(NM_LD(m + 8), z)));
    NM_ST(&length, ad_length(v));
    return (float)RECOMP_FP_PC((v[2] > 0.0f ? (double)length : -(double)length) * NM_K(NM_HALF));
}

/* CPlayerContext's own check, as each of its small functions makes it. */
static __forceinline void ad_check_player(uint32_t player)
{
    if (*NM_B(player + AP_PL_REMOVED))
        ai_driver_call_Assert(0x00486E84u, 0x00489CE4u, 0x00486ED4u, 0x50, 0x00486EFCu);
}

/* ComputeFollowPedals (0x0024CF30): throttle and brake to stay the set gap
 * behind another car, at its speed. */
static void ad_compute_follow_pedals(AdStep *c, float *throttle, float *brake)
{
    AdPc *const s = c->s;
    const uint32_t mine = AD_U(s, PC_CAR), other = AD_U(s, PC_FOLLOWED);
    const uint32_t player_a = MEM32(mine + AP_CAR_PLAYER), player_b = MEM32(other + AP_CAR_PLAYER);
    const uint32_t dyn_a = MEM32(mine + AP_CAR_DYNAMICS) + AP_DYNAMICS, dyn_b = MEM32(other + AP_CAR_DYNAMICS) + AP_DYNAMICS;
    const float *const pa = NM_F(player_a + AP_PL_POSITION), *const pb = NM_F(player_b + AP_PL_POSITION);
    const float *const m = NM_F(dyn_a + AD_DYN_BASIS);
    const float want = AD_F(s, PC_FOLLOW_GAP), limit = AD_F(s, PC_SPEED_CAP);
    float gap, half_a, half_b, soon_a, soon_b, mid_a, mid_b, speed_a, closing, error, accel, left;
    __m128 dx, dy, dz, v;
    double fa, fb, u, w;

    if (s[PC_STANDING]) {
        AD_COPY(throttle, &NM_K(NM_ONE));
        *brake = 0.0f;
        return;
    }
    ad_plan_speed(c);
    ad_check_player(player_a);
    ad_check_player(player_b);

    dx = NM_SUB(NM_LD(pb + 0), NM_M(pa + 0));
    dy = NM_SUB(NM_LD(pb + 1), NM_M(pa + 1));
    dz = NM_SUB(NM_LD(pb + 2), NM_M(pa + 2));
    v = NM_ADD(NM_ADD(NM_MUL(NM_LD(m + 7), dy), NM_MUL(NM_LD(m + 6), dx)), NM_MUL(NM_LD(m + 8), dz));
    half_a = ad_half_accel(dyn_a);
    half_b = ad_half_accel(dyn_b);
    fa = CPlayerContext_GetForwardSpeed(player_a);
    fb = CPlayerContext_GetForwardSpeed(player_b);
    soon_a = (float)RECOMP_FP_PC(fa + half_a);
    mid_a = (float)RECOMP_FP_PC(fa + RECOMP_FP_PC(half_a * AD_KD(AD_KD_HALF)));
    soon_b = (float)RECOMP_FP_PC(fb + half_b);
    mid_b = (float)RECOMP_FP_PC(fb + RECOMP_FP_PC(half_b * AD_KD(AD_KD_HALF)));
    v = NM_SUB(v, NM_ADD(NM_LD(NM_F(dyn_b + AD_DYN_LENGTH)), NM_M(NM_F(dyn_a + AD_DYN_LENGTH))));
    NM_ST(&gap, v);
    speed_a = (float)fa;
    closing = (float)RECOMP_FP_PC(speed_a - fb);

    /* the acceleration that brings the gap in half a second to the one wanted */
    v = NM_MUL(NM_SUB(NM_LD(&mid_b), NM_M(&mid_a)), NM_M(&NM_K(NM_HALF)));
    v = NM_SUB(NM_ADD(v, NM_M(&gap)), NM_LD(&want));
    NM_ST(&error, v);
    u = RECOMP_FP_PC((double)soon_a - soon_b);
    if (error > 0.0f || want == 0.0f) {
        w = RECOMP_FP_PC(error * AD_KD(AD_KD_ONE_HALF));
    } else {
        w = RECOMP_FP_PC((double)error * error);
        w = RECOMP_FP_PC(w * AD_KD(AD_KD_NEG_1_5));
        w = RECOMP_FP_PC(w / want);
    }
    accel = (float)-RECOMP_FP_PC(u - w);
    if (RECOMP_FP_PC(fa + accel) > AD_F(s, PC_TARGET_SPEED))
        accel = (float)RECOMP_FP_PC(AD_F(s, PC_TARGET_SPEED) - fa);

    /* seconds until the cars touch */
    if (AD_KD(AD_KD_TENTH) >= closing)
        AD_COPY(&left, &NM_K(AD_K_FAR));
    else if (AD_KD(AD_KD_HALF) > gap)
        left = 0.0f;
    else
        NM_ST(&left, NM_DIV(NM_LD(&gap), NM_M(&closing)));
    if (accel > NM_K(AD_K_NEG_FIVE) && NM_K(AD_K_FIVE) > accel && left > NM_K(AD_K_THREE_4TH)) {
        *brake = 0.0f;
        v = NM_ADD(NM_MUL(NM_LD(&accel), NM_M(&NM_K(AD_K_HUNDREDTH))), NM_M(AD_FP(s, PC_LAST_THROTTLE)));
        NM_ST(throttle, v);
        if (0.0f >= *throttle && RECOMP_FP_PC(want * AD_KD(AD_KD_HALF)) > gap && 0.0f > accel)
            NM_ST(brake, NM_ADD(NM_MUL(NM_LD(&accel), NM_M(&NM_K(AD_K_BRAKE_GAIN))), NM_M(AD_FP(s, PC_LAST_BRAKE))));
    } else if (accel > 0.0f) {
        AD_COPY(throttle, &NM_K(NM_ONE));
        *brake = 0.0f;
    } else {
        NM_ST(brake, NM_DIV(NM_LD(&accel), NM_MUL(NM_LD(AD_FP(s, PC_BRAKE_ACCEL)), ad_k(NM_HALF))));
        *throttle = 0.0f;
    }
    NM_ST(throttle, ad_clamp_01(NM_LD(throttle)));
    NM_ST(brake, ad_clamp_01(NM_LD(brake)));
    if (limit == 0.0f) {
        *throttle = 0.0f;
        if (0.0f > closing)
            *brake = 0.0f;
        else
            AD_COPY(brake, &NM_K(NM_ONE));
    }
    if (!s[PC_HOLDS]) {
        if (limit == 0.0f || (*brake > NM_K(AD_K_FULL_BRAKE) && closing > 0.0f)) {
            s[PC_HOLDS] = 1;
            AD_COPY(AD_FP(s, PC_HOLD_GRIP), &NM_K(AD_K_HOLD_GRIP));
        }
    } else if (!(closing > 0.0f) && limit > 0.0f) {
        s[PC_HOLDS] = 0;
        AD_F(s, PC_HOLD_GRIP) = 0.0f;
    }
}

/* LimitPedals (0x0024C900): less throttle for slipping wheels, a car across
 * the track or a hard turn; a brake that comes on slowly and leaves faster. */
static void ad_limit_pedals(AdPc *s, int learned, const float *steer, float *throttle, float *brake)
{
    const __m128 zero = _mm_setzero_ps(), one = ad_k(NM_ONE), slip = NM_LD(AD_FP(s, PC_SLIP));
    __m128 most = one, v, share;
    if (NM_K(AD_K_TENTH) > AD_F(s, PC_ALONG_TRACK))
        most = NM_LD(AD_FP(s, PC_THROTTLE_ACROSS));
    if (AD_F(s, PC_SLIP) > NM_K(AD_K_QUARTER) && !(NM_K(NM_ONE) > fabs((double)AD_F(s, PC_OFFSET)))) {
        v = NM_SUB(ad_k(AD_K_105), slip);
        v = ad_clamp(v, NM_LD(AD_FP(s, PC_THROTTLE_MIN)), NM_LD(AD_FP(s, PC_THROTTLE_MAX)));
        most = _mm_min_ss(most, v);                 /* most < v ? most : v */
    }
    if (fabs((double)*steer) > RECOMP_FP_PC(fabs((double)AD_F(s, PC_PEAK_STEER)) * NM_K(AD_K_THREE_4TH))
        && AD_F(s, PC_SPEED) > NM_K(AD_K_TEN)) {
        v = _mm_max_ss(NM_LD(AD_FP(s, PC_HOLD_THROTTLE)), NM_SUB(ad_k(AD_K_125), slip));
        most = _mm_min_ss(most, v);
    }
    if (s[PC_LIMITS_SLIP]) {
        v = NM_SUB(NM_LD(AD_FP(s, PC_SLIP_AT)), NM_MUL(NM_LD(AD_FP(s, PC_SLIP_MARGIN)), NM_M(&NM_K(AD_K_TENTH))));
        v = NM_ADD(NM_MUL(NM_SUB(v, slip), NM_M(AD_FP(s, PC_SLIP_GAIN))), one);
        v = _mm_max_ss(NM_LD(AD_FP(s, PC_HOLD_THROTTLE)), v);
        most = _mm_min_ss(most, v);
    }
    NM_ST(throttle, ad_clamp(NM_LD(throttle), zero, most));
    if (s[PC_STANDING])
        return;
    v = zero;
    if (s[PC_BRAKE_HELP] && *brake > 0.0f) {
        const __m128 grip = NM_LD(AD_FP(s, (int32_t)AD_U(s, PC_BOOST) > 0 ? PC_BOOST_GRIP : PC_BRAKE_GRIP_MAX));
        v = NM_SUB(NM_MUL(NM_LD(brake), grip), NM_M(AD_FP(s, PC_TURN_GRIP)));
        v = ad_clamp(v, zero, grip);
    }
    NM_ST(AD_FP(s, PC_BRAKE_GRIP), v);
    v = NM_LD(brake);
    if (*brake > AD_F(s, PC_LAST_BRAKE)) {
        share = learned ? one : ad_k(AD_K_QUARTER);
        v = NM_ADD(NM_MUL(NM_SUB(one, share), NM_M(AD_FP(s, PC_LAST_BRAKE))), NM_MUL(v, share));
    } else {
        v = NM_MUL(NM_ADD(NM_LD(AD_FP(s, PC_LAST_BRAKE)), v), NM_M(&NM_K(NM_HALF)));
    }
    NM_ST(brake, v);
}

/* ApplyGripScale (0x0024D530): the grip the title lends the tyres of a car it
 * drives, front and rear (CCarDynamics_SetFrictionScales, 0x000DCEF0). */
static void ad_apply_grip(AdPc *s)
{
    float *const grip = NM_F(AD_U(s, PC_DYNAMICS) + AD_DYN_WHEEL_GRIP);
    const __m128 slip = ad_clamp_01(NM_LD(AD_FP(s, PC_SLIP))), one = ad_k(NM_ONE), two = ad_k(NM_TWO);
    const __m128 brake = NM_LD(AD_FP(s, PC_BRAKE_GRIP)), turn = NM_LD(AD_FP(s, PC_TURN_GRIP));
    __m128 front = one, rear = one, base;
    float at, off = (float)fabs((double)AD_F(s, PC_OFF_LINE_M));
    at = (float)Float_RangeMap(off, AD_F(s, PC_GRIP_NEAR), AD_F(s, PC_GRIP_FAR), 0.0, 1.0);
    if (!AD_U(s, PC_BOOST)) {
        front = NM_ADD(NM_MUL(NM_MUL(NM_LD(AD_FP(s, PC_GRIP_FRONT)), slip), NM_M(&at)), one);
        rear = NM_ADD(NM_MUL(NM_MUL(NM_LD(AD_FP(s, PC_GRIP_REAR)), slip), NM_M(&at)), one);
    }
    base = NM_MUL(NM_LD(AD_FP(s, PC_GRIP_BASE)), slip);
    rear = NM_ADD(NM_ADD(NM_ADD(base, rear), brake), turn);
    rear = NM_ADD(rear, NM_MUL(NM_LD(AD_FP(s, PC_HOLD_GRIP)), NM_M(&NM_K(AD_K_11))));
    front = NM_ADD(NM_ADD(NM_ADD(base, front), brake), turn);
    front = NM_ADD(front, NM_M(AD_FP(s, PC_HOLD_GRIP)));
    front = _mm_min_ss(ad_clamp(front, _mm_setzero_ps(), two), two);        /* a NaN becomes 2 */
    rear = _mm_min_ss(ad_clamp(rear, _mm_setzero_ps(), two), two);
    NM_ST(grip + CL_WHEEL_STEP / 4, front);
    NM_ST(grip, front);
    NM_ST(grip + 3 * CL_WHEEL_STEP / 4, rear);
    NM_ST(grip + 2 * CL_WHEEL_STEP / 4, rear);
}

/* ---- all of it --------------------------------------------------------------------------------- */

/* 0x0024BFE0: the speed limit of a car that is across the track or against it. */
static __forceinline void ad_update_speed_limit(AdPc *s)
{
    const int across = (NM_K(AD_K_TENTH) > AD_F(s, PC_ALONG_TRACK)) + (NM_K(AD_K_NEG_HALF) > AD_F(s, PC_ALONG_TRACK));
    __m128 v;
    AD_U(s, PC_SPEED_LIMIT) = AD_U(s, PC_SPEED_CAP);
    if (!across)
        return;
    v = NM_MUL(NM_LD(&nm_itof_table[3 - across].f), NM_M(AD_FP(s, PC_EDGE_SPEED)));
    v = NM_MUL(v, NM_M(AD_FP(s, PC_TOP_SPEED)));
    v = NM_MUL(v, NM_M(&NM_K(AD_K_HUNDREDTH)));
    v = _mm_min_ss(NM_LD(AD_FP(s, PC_SPEED_CAP)), v);
    NM_ST(AD_FP(s, PC_SPEED_LIMIT), v);
}

/* PtrArray_Contains (0x00075610) of the game's cars. */
static __forceinline int ad_in_race(uint32_t car)
{
    const uint32_t list = *NM_U(AD_GAME) + AD_GAME_CARS, n = MEM32(list + 0x10);
    const uint32_t *const cars = NM_U(MEM32(list + 4));
    uint32_t i;
    for (i = 0; i < n; i++)
        if (cars[i] == car)
            return 1;
    return 0;
}

/* A pedal as the byte the car takes. */
static __forceinline uint8_t ad_pedal(const float *v)
{
    return (uint8_t)_mm_cvttss_si32(ad_clamp(NM_MUL(NM_LD(v), NM_M(&NM_K(AD_K_255))), _mm_setzero_ps(), ad_k(AD_K_255)));
}

int CPredictiveController_ComputeCarControls(uint32_t controller, uint32_t controls)
{
    AdPc *const s = NM_B(controller);
    uint8_t *const out = NM_B(controls);
    const uint32_t player = MEM32(AD_U(s, PC_CAR) + AP_CAR_PLAYER);
    float steer, throttle, brake;
    double mean;
    uint32_t n;
    AdStep c;

    if (s[PC_STARTING] || *NM_B(player + AP_PL_REMOVED) || !nm_no_nan(NM_F(player + AP_PL_POSITION), 9) || !ad_sound(s)
        || !ad_open(&c, controller, MEM32(player + AP_PL_WAYPOINT)))
        return 0;
    ad_read_car_state(&c);
    if (c.line.learned) {
        AD_F(s, PC_GRIP_BASE) = 0.0f;
        AD_F(s, PC_RETURN_LENGTH) = 0.0f;
        AD_COPY(AD_FP(s, PC_LOOK_MIN), &NM_K(AD_K_FIVE));
        AD_COPY(AD_FP(s, PC_BRAKE_GRIP_MAX), &NM_K(AD_K_FIFTH));
        AD_COPY(AD_FP(s, PC_TURN_GRIP_MAX), &NM_K(AD_K_TENTH));
        s[PC_BRAKE_HELP] = 1;
        s[PC_TURN_HELP] = 1;
    }
    ad_update_slip(s);
    ad_update_grip(s, c.line.learned);
    ad_tangent(&c);
    ad_compute_steering(&c, &steer);
    ad_update_speed_limit(s);
    if ((int32_t)*NM_U(AD_CAR_COUNT) > 4 && AD_U(s, PC_FOLLOWED) && !ad_in_race(AD_U(s, PC_FOLLOWED)))
        AD_U(s, PC_FOLLOWED) = 0;
    if (AD_U(s, PC_FOLLOWED)) {
        ad_compute_follow_pedals(&c, &throttle, &brake);
    } else {
        ad_compute_accel_brake(&c, &throttle, &brake);
        if (s[PC_HOLDS]) {
            s[PC_HOLDS] = 0;
            AD_F(s, PC_HOLD_GRIP) = 0.0f;
        }
    }
    ad_limit_pedals(s, c.line.learned, &steer, &throttle, &brake);
    ad_limit_steering(s, &steer);

    AD_COPY(AD_FP(s, PC_LAST_STEER), &steer);
    AD_COPY(AD_FP(s, PC_LAST_THROTTLE), &throttle);
    AD_COPY(AD_FP(s, PC_LAST_BRAKE), &brake);
    AD_U(s, PC_LAST_SPEED) = AD_U(s, PC_SPEED);
    AD_U(s, PC_LAST_FORWARD) = AD_U(s, PC_FORWARD);
    AD_U(s, PC_LAST_FORWARD + 4) = AD_U(s, PC_FORWARD + 8);
    ad_normalize2(AD_FP(s, PC_LAST_FORWARD));
    s[PC_HAS_LAST] = 1;
    AD_COPY(AD_FP(out, AD_CTL_STEER), &steer);
    if (!(steer >= NM_K(AD_K_STEER_LO)) || !(AD_KD(AD_KD_STEER_HI) >= steer))
        ai_driver_call_Assert(0x004C9618u, 0x004C94E8u, 0x004C963Cu, 0x366, 0x004C966Cu);
    out[AD_CTL_FLAGS] |= 0x60;
    out[AD_CTL_THROTTLE] = ad_pedal(&throttle);
    out[AD_CTL_BRAKE] = ad_pedal(&brake);
    out[AD_CTL_FLAGS] &= 0xE2;
    ad_apply_grip(s);

    if (0.0f > AD_F(s, PC_MEAN_OFF_LINE)) {
        AD_F(s, PC_MEAN_OFF_LINE) = 0.0f;
        AD_U(s, PC_MEAN_COUNT) = 0;
    }
    n = AD_U(s, PC_MEAN_COUNT);
    mean = RECOMP_FP_PC((double)(int32_t)n * AD_F(s, PC_MEAN_OFF_LINE));
    AD_U(s, PC_MEAN_COUNT) = ++n;
    AD_F(s, PC_MEAN_OFF_LINE) = (float)RECOMP_FP_PC(fabs((double)AD_F(s, PC_OFF_LINE)) + mean);
    NM_ST(AD_FP(s, PC_MEAN_OFF_LINE), NM_DIV(NM_LD(AD_FP(s, PC_MEAN_OFF_LINE)), _mm_cvtsi32_ss(_mm_setzero_ps(), (int32_t)n)));
    return 1;
}

/* ---- guest entries ------------------------------------------------------------------------------- */

/* The controller's lap has a place for this waypoint and nothing it holds is a
 * NaN; opens its line. In a verify run (FZ_HOT() 2) the lifted code stays:
 * these functions write too much to be run twice. */
static __forceinline int ad_enter(AdStep *c, uint32_t self)
{
    if (FZ_HOT() != 1 || !ad_sound(NM_B(self)) || !ad_open(c, self, MEM32(self + PC_WAYPOINT)))
        return 0;
    nm_x87_enter();
    return 1;
}

static __forceinline void ad_return_fp(double v, uint32_t pop)
{
    g_fp_top = (g_fp_top - 1) & 7;
    g_fp_stack[g_fp_top] = v;
    g_esp += pop;
}

/* CPredictiveController_ComputeCarControls (0x00250550, thiscall: controls). */
extern void sub_00250550_gen(void);
void nat_00250550(void)
{
    if (FZ_HOT() != 1) {
        sub_00250550_gen();
        return;
    }
    nm_x87_enter();
    if (!CPredictiveController_ComputeCarControls(g_ecx, MEM32(g_esp + 4))) {
        sub_00250550_gen();
        return;
    }
    g_esp += 8;
}

/* ReadCarState (0x0024DDD0, thiscall). */
extern void sub_0024DDD0_gen(void);
void nat_0024DDD0(void)
{
    const uint32_t player = MEM32(MEM32(g_ecx + PC_CAR) + AP_CAR_PLAYER);
    AdStep c;
    if (FZ_HOT() != 1 || *NM_B(player + AP_PL_REMOVED) || !nm_no_nan(NM_F(player + AP_PL_POSITION), 9)
        || !ad_open(&c, g_ecx, MEM32(player + AP_PL_WAYPOINT))) {
        sub_0024DDD0_gen();
        return;
    }
    nm_x87_enter();
    ad_read_car_state(&c);
    g_esp += 4;
}

/* UpdateWheelSlip (0x0024C680, thiscall). */
extern void sub_0024C680_gen(void);
void nat_0024C680(void)
{
    const float *const slip = NM_F(MEM32(g_ecx + PC_DYNAMICS) + AD_DYN_WHEEL_SLIP);
    if (FZ_HOT() != 1 || !nm_no_nan(NM_F(g_ecx + PC_SLIP), 1) || !nm_no_nan(slip, 1) || !nm_no_nan(slip + CL_WHEEL_STEP / 4, 1)
        || !nm_no_nan(slip + 2 * CL_WHEEL_STEP / 4, 1) || !nm_no_nan(slip + 3 * CL_WHEEL_STEP / 4, 1)) {
        sub_0024C680_gen();
        return;
    }
    ad_update_slip(NM_B(g_ecx));
    g_esp += 4;
}

/* UpdateGrip (0x0024E080, thiscall). */
extern void sub_0024E080_gen(void);
void nat_0024E080(void)
{
    AdPc *const s = NM_B(g_ecx);
    if (FZ_HOT() != 1 || !ad_sound(s)) {
        sub_0024E080_gen();
        return;
    }
    nm_x87_enter();
    ad_update_grip(s, ad_is_learned(AD_U(s, PC_LINE)));
    g_esp += 4;
}

/* FindLookAheadPoint (0x0024C070, thiscall: distance, waypoint, fraction). */
extern void sub_0024C070_gen(void);
void nat_0024C070(void)
{
    const uint32_t sp = g_esp;
    uint32_t waypoint;
    AdStep c;
    if (!nm_no_nan(NM_F(sp + 4), 1) || !ad_enter(&c, g_ecx)) {
        sub_0024C070_gen();
        return;
    }
    ad_find_look_ahead(&c, NM_F(sp + 4), &waypoint, NM_F(MEM32(sp + 12)));
    MEM32(MEM32(sp + 8)) = waypoint;
    g_esp = sp + 16;
}

/* RatioTable_Interpolate (0x0024E140, thiscall: sum, weight, x). */
extern void sub_0024E140_gen(void);
void nat_0024E140(void)
{
    const uint32_t sp = g_esp;
    if (FZ_HOT() != 1 || !nm_no_nan(NM_F(sp + 12), 1)) {
        sub_0024E140_gen();
        return;
    }
    nm_x87_enter();
    ad_return_fp(RatioTable_Interpolate(MEM32(sp + 4), MEM32(sp + 8), NM_F(sp + 12)), 16);
}

/* SteerToPoint (0x0024E2A0, thiscall: point, way, steer). */
extern void sub_0024E2A0_gen(void);
void nat_0024E2A0(void)
{
    const uint32_t sp = g_esp;
    AdStep c;
    if (!nm_no_nan(NM_F(MEM32(sp + 4)), 3) || !nm_no_nan(NM_F(MEM32(sp + 8)), 2) || !ad_enter(&c, g_ecx)) {
        sub_0024E2A0_gen();
        return;
    }
    ad_steer_to_point(&c, NM_F(MEM32(sp + 4)), NM_F(MEM32(sp + 8)), NM_F(MEM32(sp + 12)));
    g_esp = sp + 16;
}

/* ComputeSteering (0x0024FCA0, thiscall: steer). */
extern void sub_0024FCA0_gen(void);
void nat_0024FCA0(void)
{
    const uint32_t sp = g_esp;
    AdStep c;
    if (!ad_enter(&c, g_ecx)) {
        sub_0024FCA0_gen();
        return;
    }
    ad_tangent(&c);
    ad_compute_steering(&c, NM_F(MEM32(sp + 4)));
    g_esp = sp + 8;
}

/* LimitSteering (0x0024CB70, thiscall: steer). */
extern void sub_0024CB70_gen(void);
void nat_0024CB70(void)
{
    const uint32_t sp = g_esp;
    if (FZ_HOT() != 1 || !ad_sound(NM_B(g_ecx)) || !nm_no_nan(NM_F(MEM32(sp + 4)), 1)) {
        sub_0024CB70_gen();
        return;
    }
    nm_x87_enter();
    ad_limit_steering(NM_B(g_ecx), NM_F(MEM32(sp + 4)));
    g_esp = sp + 8;
}

/* GetTargetSpeed (0x0024C760, thiscall: waypoint). */
extern void sub_0024C760_gen(void);
void nat_0024C760(void)
{
    const uint32_t waypoint = MEM32(g_esp + 4);
    AdStep c;
    if (!ad_enter(&c, g_ecx) || waypoint >= c.line.lap) {
        sub_0024C760_gen();
        return;
    }
    ad_return_fp(ad_target_speed(&c, waypoint), 8);
}

/* ComputeAccelBrake (0x0024D7B0) and ComputeFollowPedals (0x0024CF30),
 * thiscall: throttle, brake. */
extern void sub_0024D7B0_gen(void);
void nat_0024D7B0(void)
{
    const uint32_t sp = g_esp;
    AdStep c;
    if (!ad_enter(&c, g_ecx)) {
        sub_0024D7B0_gen();
        return;
    }
    ad_tangent(&c);
    ad_compute_accel_brake(&c, NM_F(MEM32(sp + 4)), NM_F(MEM32(sp + 8)));
    g_esp = sp + 12;
}

extern void sub_0024CF30_gen(void);
void nat_0024CF30(void)
{
    const uint32_t sp = g_esp;
    AdStep c;
    if (!ad_enter(&c, g_ecx)) {
        sub_0024CF30_gen();
        return;
    }
    ad_compute_follow_pedals(&c, NM_F(MEM32(sp + 4)), NM_F(MEM32(sp + 8)));
    g_esp = sp + 12;
}

/* LimitPedals (0x0024C900, thiscall: steer, throttle, brake). */
extern void sub_0024C900_gen(void);
void nat_0024C900(void)
{
    const uint32_t sp = g_esp;
    AdPc *const s = NM_B(g_ecx);
    if (FZ_HOT() != 1 || !ad_sound(s) || !nm_no_nan(NM_F(sp + 4), 1) || !nm_no_nan(NM_F(MEM32(sp + 8)), 1)
        || !nm_no_nan(NM_F(MEM32(sp + 12)), 1)) {
        sub_0024C900_gen();
        return;
    }
    nm_x87_enter();
    ad_limit_pedals(s, ad_is_learned(AD_U(s, PC_LINE)), NM_F(sp + 4), NM_F(MEM32(sp + 8)), NM_F(MEM32(sp + 12)));
    g_esp = sp + 16;
}

/* ApplyGripScale (0x0024D530, thiscall). */
extern void sub_0024D530_gen(void);
void nat_0024D530(void)
{
    if (FZ_HOT() != 1 || !ad_sound(NM_B(g_ecx))) {
        sub_0024D530_gen();
        return;
    }
    nm_x87_enter();
    ad_apply_grip(NM_B(g_ecx));
    g_esp += 4;
}

/* TrackMatrix_GetNormalSlope (0x0024D750, thiscall: waypoint). */
extern void sub_0024D750_gen(void);
void nat_0024D750(void)
{
    float tangent[3];
    if (FZ_HOT() != 1) {
        sub_0024D750_gen();
        return;
    }
    nm_x87_enter();
    TrackSpline_GetTangent(g_ecx, tangent, (int32_t)MEM32(g_esp + 4));
    ad_return_fp(ad_slope(tangent), 8);
}

/* CDrivatarDriverBase_UpdateCarControls (0x00244390, thiscall: time step,
 * unused): moves the coordinator to the car, then lets the controller write the
 * car's controls. A driver that watches a human puts the human's back. */
extern void sub_00250550(void);
extern void sub_00244390_gen(void);
void nat_00244390(void)
{
    const uint32_t self = g_ecx, sp = g_esp;
    const uint32_t car = MEM32(self + AD_DRV_CAR), body = MEM32(car + AP_CAR_DYNAMICS), player = MEM32(car + AP_CAR_PLAYER);
    const float *const v = NM_F(player + AP_PL_VELOCITY), *const d = NM_F(player + AP_PL_FORWARD);
    const uint32_t controls = body + AD_BODY_CONTROLS;
    uint32_t before[2];
    float length, speed;
    __m128 s;
    if (FZ_HOT() != 1 || *NM_B(player + AP_PL_REMOVED) || !nm_no_nan(v, 6)) {
        sub_00244390_gen();
        return;
    }
    NM_ST(&length, ad_length(d));
    s = NM_ADD(NM_MUL(NM_LD(v + 2), NM_M(d + 2)), NM_MUL(NM_LD(v + 1), NM_M(d + 1)));
    s = NM_ADD(s, NM_MUL(NM_LD(v + 0), NM_M(d + 0)));
    NM_ST(&speed, NM_DIV(s, NM_M(&length)));
    before[0] = MEM32(controls);
    before[1] = MEM32(controls + 4);
    ai_driver_call_UpdateRaceCoordinator(MEM32(self + AD_DRV_RACE), NM_F(player + AP_PL_POSITION), &speed,
                                         MEM32(player + AD_PL_LAP), *NM_B(body + AD_BODY_FLAGS), *NM_B(body + AD_BODY_FLAGS + 1));
    if (*NM_B(self + AD_DRV_DRIVES)) {
        const uint32_t controller = MEM32(self + AD_DRV_CONTROLLER);
        nm_x87_enter();
        if (!CPredictiveController_ComputeCarControls(controller, controls)) {
            AD_PUSH(controls);
            AD_PUSH(0x002444ABu);
            g_ecx = controller;
            sub_00250550();
        }
    }
    if (*NM_B(self + AD_DRV_REPLAYS)) {
        MEM32(controls) = before[0];
        MEM32(controls + 4) = before[1];
    }
    g_esp = sp + 8;
}

/* CMetaAIDriver_UpdateCarControls (0x00242070, thiscall: time step): the step
 * of the driver at the top: its late set-up, its transitions, its state (which
 * drives the car), then the steering held in [-1, 1]. */
extern void sub_00242070_gen(void);
void nat_00242070(void)
{
    const uint32_t self = g_ecx, sp = g_esp;
    uint32_t car = MEM32(self + AD_DRV_CAR), controls, controller, far_off;
    float *steer;
    /* with that byte set the step of a car no human drives may go to the child */
    if (FZ_HOT() != 1 || *NM_B(MEM32(car + AP_CAR_PLAYER) + AP_PL_REMOVED)
        || (*NM_B(AD_CHECK_ALONE) && MEM32(car + AD_CAR_KIND) != 1)) {
        sub_00242070_gen();
        return;
    }
    if (*NM_B(self + AD_META_CHANGED)) {
        ai_driver_call_DoLateInitialization(self);
        *NM_B(self + AD_META_CHANGED) = 0;
    }
    MEM32(self + AD_META_STEP) = MEM32(sp + 4);
    car = MEM32(self + AD_DRV_CAR);
    controls = MEM32(car + AP_CAR_DYNAMICS) + AD_BODY_CONTROLS;
    controller = ai_driver_call_Virtual(MEM32(self + AD_DRV_CHILD), 0x34, 0x002420F9u);
    MEM32(self + AD_META_ACTIVE) = controller;
    MEM32(MEM32(MEM32(self + AD_DRV_CAR) + AP_CAR_PLAYER) + AP_PL_DRIVER) = controller;
    if (*NM_B(self + AD_DRV_LEARNS))
        ai_driver_call_HandleStateTransitions(self);
    MEM32(self + AD_META_COUNT) += 1;
    ai_driver_call_State(self);
    far_off = !(*NM_F(self + AD_META_DISTANCE) == NM_K(AD_K_THOUSAND));
    MEM32(MEM32(self + AD_META_ACTIVE) + PC_MODE) = MEM32(self + AD_DRV_KIND) == AD_KIND_BASE ? 1 + 2 * far_off : 2 * far_off;

    steer = NM_F(controls + AD_CTL_STEER);
    if (*NM_B(*NM_U(AD_GAME) + AD_GAME_DEMO))
        *steer = 0.0f;
    if ((*NM_B(controls + AD_CTL_FLAGS) & 0x60) == 0x60
        && (!(*steer >= NM_K(AD_K_STEER_LO)) || !(AD_KD(AD_KD_STEER_HI) >= *steer)))
        ai_driver_call_Assert(0x004C8A74u, 0x004C8978u, 0x004C8AB4u, 0x324, 0x004C8AD8u);
    NM_ST(steer, ad_clamp_k(NM_LD(steer), NM_NEG1, NM_ONE));
    g_esp = sp + 8;
}
