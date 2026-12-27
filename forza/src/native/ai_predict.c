/* The AI's path ahead of a car, natively: CLinePrediction_Update (0x0022FBF0)
 * with everything below it, and the limits of a car it asks for,
 * CCarDynamics_GetMaxBrakeAccel (0x000DD6C0) and ..GetMaxLateralAccel
 * (0x000DD3A0).
 *
 * What the original does again and again and this does once:
 *   - the car's constants, the tyre curves' spans and the driver's line are
 *     read and prepared once per update (CarLimits, RlWindow, ScTables), not
 *     once per wheel, iteration and point: nothing in an update writes them;
 *   - the position of a waypoint is computed once; the original asks 20 times
 *     for the 6 positions of each group of 5 points;
 *   - the length of a piece of the line and its direction share one root.
 *
 * Left to the lifted code, before anything is written: a speed computer that
 * is not set up yet, a state the title reports as an error, a NaN in the
 * state. Finding the track piece under a point (0x0023A3C0, 0x0023A930) is
 * the line family's. */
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

/* Floats of the title's data this file uses, at their guest addresses. */
#define AP_K_GRAVITY      0x0049A240u   /* 9.80665 */
#define AP_K_GRAVITY_981  0x004C83A4u   /* 9.81 */
#define AP_K_INV_GRAVITY  0x004C83A8u   /* 1 / 9.81 */
#define AP_K_NEG_GRAVITY  0x004C9544u   /* -9.81 */
#define AP_K_NO_LIMIT     0x00486E5Cu   /* 1000 */
#define AP_K_FAR          0x00496D80u   /* 10000 */
#define AP_K_NO_SPEED     0x004C84E8u   /* -1.1111 */
#define AP_K_CURVE_SPEED  0x004A332Cu   /* 2/3 */
#define AP_K_PERCENT      0x00486F10u   /* 0.01 */
#define AP_K_CLOSE        0x004C84E4u   /* 1.34112 m/s: 3 mph */
#define AP_K_SLOWEST      0x004C8450u   /* 0.22352 m/s: 0.5 mph */
#define AP_K_TIME_MAX     0x0049CB98u   /* 3.5 s */
#define AP_K_TIME_ENOUGH  0x004C8440u   /* 1.75 s */
#define AP_K_ROOT_SLACK   0x004B649Cu   /* -0.01 */
#define AP_K_FIFTH        0x00486F14u   /* 0.2 */
#define AP_K_STEP         0x004C5EE8u   /* 0.06 */
#define AP_K_NEARLY_ONE   0x0049A184u   /* 0.999 */
#define AP_K_STANDING     0x0048725Cu   /* 0.1 */
#define AP_K_ABS_OFF      0x0059535Cu   /* braking without ABS; the game sets it */
#define AP_K_SHARE_FRONT  0x0048C8F0u   /* 0.4 */
#define AP_K_SHARE_REAR   0x0049A2A0u   /* 0.6 */
#define AP_K_SHARE_ALL    0x00488658u   /* 0.9 */
#define AP_K_FULL         0x0048C754u   /* 0.75 */
#define AP_K_LOW          0x00489588u   /* 0.25 */
#define AP_K_FOUR         0x00486F48u
#define AP_K_UNIT_LO      0x004CEAC0u   /* -1e-5 and 1e-5: a squared length that counts as 1 */
#define AP_K_UNIT_HI      0x0048BCF8u
#define AP_K_LENGTH_MIN   0x004CEAD0u   /* 1e-10, squared */
/* ... and its doubles */
#define AP_KD(addr)       (*(const double *)XBOX_PTR(addr))
#define AP_KD_STANDING    0x0048C9F0u   /* 0.05 */
#define AP_KD_HALF        0x0048B2A8u
#define AP_KD_OFFSET_KEPT 0x004C8448u   /* 0.95 */
#define AP_KD_SLOW        0x0048C9A8u   /* 0.1 */
#define AP_KD_STEP        0x004C8438u   /* 0.06 */
#define AP_KD_HORIZON     0x00487300u   /* 2 s */
#define AP_KD_FRACTION_LO 0x0048C9E0u   /* -0.01 */
#define AP_KD_FRACTION_HI 0x004C8430u   /* 1.01 */

#define AP_FULL_SPEED_BYTE 0x005881B1u  /* 0x00044590: non-zero skips two of the title's checks */

#define AP_AT(object, offset)  (*(const uint32_t *)((const uint8_t *)(object) + (offset)))
#define AP_FLT(object, offset) ((const float *)((const uint8_t *)(object) + (offset)))
#define AP_SET(object, offset) (*(uint32_t *)((uint8_t *)(object) + (offset)))
#define AP_BYTE(object, offset) (*((uint8_t *)(object) + (offset)))

/* ---- calls that leave this file ------------------------------------------- */

#define AP_PUSH(v)      do { g_esp -= 4; MEM32(g_esp) = (v); } while (0)

/* Assert_Report (0x0026FF20, cdecl): the title's report of a broken condition.
 * It logs and comes back. Never reached in a sound race. */
extern void sub_0026FF20(void);
static __declspec(noinline) void ai_predict_call_Assert(uint32_t expression, uint32_t function, uint32_t file,
                                                        uint32_t line, uint32_t text)
{
    const uint32_t esp = g_esp;
    AP_PUSH(1);
    AP_PUSH(text);
    AP_PUSH(line);
    AP_PUSH(file);
    AP_PUSH(function);
    AP_PUSH(expression);
    AP_PUSH(0x00230208u);
    sub_0026FF20();
    g_esp = esp;
    nm_x87_enter();
}

/* CSession_RunsAlone (0x00072660, thiscall): asks the race's list of cars. */
extern void sub_00072660(void);
static uint32_t ai_predict_call_00072660(uint32_t race)
{
    AP_PUSH(0x00076E9Cu);
    g_ecx = race;
    sub_00072660();
    return g_eax;
}

/* ---- small arithmetic ------------------------------------------------------ */

/* The squared length of three floats in the title's packed form, lane 0:
 * (x * x + y * y) + z * z. */
static __forceinline __m128 ap_length_sq(__m128 x, __m128 y, __m128 z)
{
    x = NM_MUL(x, x);
    y = NM_MUL(y, y);
    z = NM_MUL(z, z);
    return NM_ADD(NM_ADD(x, y), z);
}

static __forceinline __m128 ap_length_sq_of(const float *v)
{
    __m128 x = _mm_setzero_ps(), y = x, z = x;
    NM_L(x, v + 0);
    NM_L(y, v + 1);
    z = NM_LD(v + 2);
    return ap_length_sq(x, y, z);
}

/* A squared length the title's normalisations take as 1 already: the
 * difference from 1 within 1e-5. The original subtracts on the x87; for a
 * value in [0.5, 2] the float difference is exact, and outside of it neither
 * is anywhere near the bounds. */
static __forceinline int ap_is_unit(__m128 length_sq)
{
    const __m128 d = NM_SUB(length_sq, NM_M(&NM_K(NM_ONE)));
    return _mm_comige_ss(d, NM_M(&NM_K(AP_K_UNIT_LO))) && _mm_comile_ss(d, NM_M(&NM_K(AP_K_UNIT_HI)));
}

/* fsqrt in place, at the precision nm_x87_enter() set: with /arch:SSE the
 * compiler calls the library for sqrt(). */
static __forceinline double ap_fsqrt(double v)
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

/* XGVec3Normalize (0x0026DCE6) with the squared length and its root known:
 * v / |v|, v itself when its length counts as 1, zeros when it has none. The
 * original takes the root on the x87 and stores it as a float: the float root
 * (53 bits hold more than twice a float's 24 and two over).
 * Floats by address: MSVC 14.29 passes a fourth __m128 of a static function
 * by value and reads it as an address when it does not put it inline. */
static __declspec(noinline) void ap_normalize3_short(float *out, const float *x, const float *y, const float *z,
                                                     const float *length_sq, const float *length)
{
    const __m128 s = NM_LD(length_sq);
    __m128 k = _mm_setzero_ps();
    if (ap_is_unit(s)) {
        const uint32_t a = nm_bits(x), b = nm_bits(y), c = nm_bits(z);
        ((uint32_t *)out)[0] = a;
        ((uint32_t *)out)[1] = b;
        ((uint32_t *)out)[2] = c;
        return;
    }
    if (!_mm_comigt_ss(s, NM_M(&NM_K(AP_K_LENGTH_MIN)))) {
        out[0] = out[1] = out[2] = 0.0f;
        return;
    }
    NM_L(k, &NM_K(NM_ONE));
    k = NM_DIV(k, NM_M(length));
    NM_ST(out + 0, NM_MUL(NM_LD(x), k));
    NM_ST(out + 1, NM_MUL(NM_LD(y), k));
    NM_ST(out + 2, NM_MUL(NM_LD(z), k));
}

static __forceinline void ap_normalize3(float *out, const float *x, const float *y, const float *z,
                                        const float *length_sq, const float *length)
{
    __m128 k = _mm_setzero_ps(), a, b, c;
    /* a piece of the line is 2 m long, so this is the way; a squared length is
     * never negative and its bits compare as integers */
    if (nm_bits(length_sq) - 0x40000001u < 0x3F7FFFFFu) {       /* above 2, below infinity */
        NM_L(k, &NM_K(NM_ONE));
        k = NM_DIV(k, NM_M(length));
        a = NM_MUL(k, NM_M(x));
        b = NM_MUL(k, NM_M(y));
        c = NM_MUL(k, NM_M(z));
        NM_ST(out + 0, a);
        NM_ST(out + 1, b);
        NM_ST(out + 2, c);
        return;
    }
    ap_normalize3_short(out, x, y, z, length_sq, length);
}

/* XGVec2Normalize (0x0026DBCF) in place: the same for two floats, the root,
 * the reciprocal and the products on the x87. */
static __forceinline void ap_normalize2(float v[2])
{
    const __m128 x = NM_LD(v + 0), y = NM_LD(v + 1);
    const __m128 s = NM_ADD(NM_MUL(x, x), NM_MUL(y, y));
    float length_sq;
    double k;
    if (ap_is_unit(s))
        return;
    NM_ST(&length_sq, s);
    if (!(length_sq > NM_K(AP_K_LENGTH_MIN))) {
        v[0] = v[1] = 0.0f;
        return;
    }
    k = ap_fsqrt(length_sq);
    k = RECOMP_FP_PC(NM_K(NM_ONE) / k);
    v[0] = (float)RECOMP_FP_PC(k * v[0]);
    v[1] = (float)RECOMP_FP_PC(k * v[1]);
}

/* ---- what a car's tyres can take -------------------------------------------- */

/* A tyre's friction curve ready to be read many times: TyreFrictionCurve_
 * GetPeakFriction (0x000804B0) with the two differences taken in advance, as
 * doubles, at the precision the x87 has. The loads are compared as integers:
 * for a curve from 0 up that is the order of the floats, whatever the sign of
 * the load. */
typedef struct { double span, rise; int32_t lo_bits, hi_bits; float lo, at_lo, at_hi; } ClCurve;

/* 0: a curve this order does not hold for (or one the original turns round) */
static __forceinline int cl_open_curve(ClCurve *c, const float *t)
{
    const uint32_t lo = nm_bits(&t[TFC_LOAD_MIN / 4]), hi = nm_bits(&t[TFC_LOAD_MAX / 4]);
    c->span = RECOMP_FP_PC((double)t[TFC_LOAD_MAX / 4] - t[TFC_LOAD_MIN / 4]);
    c->rise = RECOMP_FP_PC((double)t[TFC_FRICTION_AT_MAX / 4] - t[TFC_FRICTION_AT_MIN / 4]);
    c->lo_bits = (int32_t)lo;
    c->hi_bits = (int32_t)hi;
    *(uint32_t *)&c->lo = lo;
    *(uint32_t *)&c->at_lo = nm_bits(&t[TFC_FRICTION_AT_MIN / 4]);
    *(uint32_t *)&c->at_hi = nm_bits(&t[TFC_FRICTION_AT_MAX / 4]);
    return lo <= hi && hi < 0x7F800000u;
}

static __forceinline double cl_peak(const ClCurve *c, const float *load)
{
    const int32_t bits = (int32_t)nm_bits(load);
    double v;
    if (bits <= c->lo_bits) return c->at_lo;
    if (bits >= c->hi_bits) return c->at_hi;
    v = RECOMP_FP_PC((double)*load - c->lo);
    v = RECOMP_FP_PC(v / c->span);
    v = RECOMP_FP_PC(v * c->rise);
    return RECOMP_FP_PC(v + c->at_lo);
}

enum { CL_FL, CL_FR, CL_RL, CL_RR };
typedef struct {
    ClCurve side[4], brake[2];          /* brake: front left and rear left stand for their axles */
    double side_scale, brake_scale;
    const float *car;
    float grip[4];
    float wing_front, wing_front_rest, wing_rear, wing_rear_rest;       /* a wing's share per axle */
    float side_front, side_rear;        /* the axles' weights as the two functions compute them: */
    float per_track_front, per_track_rear;      /* not in the same order, so not always the same bits */
    float brake_front, brake_rear;
    float weight, weight_moment, behind, base, height;
    float height_front, height_rear;
    float brake_at_rest;                /* GetMaxBrakeAccel(0), when known */
    int brake_at_rest_known;
} CarLimits;

/* CCarDynamics_GetAeroLoads (0x000DA1B0, thiscall: front, rear, speed): the
 * downforce on the two axles. The wings' shares are Float_Lerp (0x000F5890)
 * of the car's constants. */
static __forceinline void cl_open_aero(CarLimits *c, const float *car)
{
    const double one = NM_K(NM_ONE);
    __m128 k = _mm_setzero_ps(), rest = k;
    c->car = car;
    c->wing_front = (float)Float_Lerp(car[CL_FRONT_SHARE / 4], one, car[CL_WING_FRONT_AT / 4]);
    NM_L(k, &NM_K(NM_ONE));
    rest = NM_SUB(k, NM_M(&car[CL_FRONT_SHARE / 4]));
    NM_ST(&c->wing_rear, rest);
    c->wing_rear = (float)Float_Lerp(c->wing_rear, one, car[CL_WING_REAR_AT / 4]);
    NM_ST(&c->wing_front_rest, NM_SUB(k, NM_M(&c->wing_front)));
    NM_ST(&c->wing_rear_rest, NM_SUB(k, NM_M(&c->wing_rear)));
}

static __forceinline void cl_aero(const CarLimits *c, const float *speed, __m128 *front, __m128 *rear)
{
    const float *car = c->car;
    __m128 q = _mm_max_ss(NM_LD(speed), _mm_setzero_ps());     /* speed > 0 ? speed : 0 */
    __m128 a = _mm_setzero_ps(), b = a, w = a, x;
    q = NM_MUL(q, q);
    NM_L(a, &car[CL_LIFT_FRONT / 4]); a = NM_MUL(a, q);
    NM_L(b, &car[CL_LIFT_REAR / 4]);  b = NM_MUL(b, q);
    NM_L(w, &car[CL_WING_FRONT / 4]); w = NM_MUL(w, q);
    x = NM_MUL(w, NM_M(&c->wing_front));
    a = NM_ADD(x, a);
    w = NM_MUL(w, NM_M(&c->wing_front_rest));
    b = NM_ADD(w, b);
    NM_L(w, &car[CL_WING_REAR / 4]);  w = NM_MUL(w, q);
    x = NM_MUL(w, NM_M(&c->wing_rear_rest));
    *front = NM_ADD(x, a);
    w = NM_MUL(w, NM_M(&c->wing_rear));
    *rear = NM_ADD(w, b);
}

/* The four tyres must have the same scale: the title reports it if not. */
static __forceinline int cl_tyres_match(const float *const tyre[4], uint32_t at)
{
    const float v = tyre[CL_FL][at / 4];
    return v == tyre[CL_FR][at / 4] && v == tyre[CL_RL][at / 4] && v == tyre[CL_RR][at / 4];
}

#define CL_WHEEL(car, wheel, field) ((car)[((field) + (wheel) * CL_WHEEL_STEP) / 4])

/* The parts of CarLimits both functions need; 0 for a state left to the
 * lifted code. */
static __forceinline int cl_open(CarLimits *c, uint32_t dynamics, const float *tyre[4])
{
    const float *car = NM_F(dynamics);
    __m128 h = _mm_setzero_ps();
    int i;
    cl_open_aero(c, car);
    c->brake_at_rest_known = 0;
    for (i = 0; i < 4; i++) {
        const uint32_t grip = nm_bits(&CL_WHEEL(car, i, CL_WH_GRIP));
        tyre[i] = NM_F(*(const uint32_t *)&CL_WHEEL(car, i, CL_WH_TYRE));
        if ((grip << 1) > 0xFF000000u)
            return 0;
        *(uint32_t *)&c->grip[i] = grip;
    }
    NM_L(h, &CL_WHEEL(car, CL_FL, CL_WH_HEIGHT));
    NM_ST(&c->height_front, NM_SUB(h, NM_M(&CL_WHEEL(car, CL_FL, CL_WH_RADIUS))));
    NM_L(h, &CL_WHEEL(car, CL_RL, CL_WH_HEIGHT));
    NM_ST(&c->height_rear, NM_SUB(h, NM_M(&CL_WHEEL(car, CL_RL, CL_WH_RADIUS))));
    return nm_no_nan(&c->wing_front, 4) && nm_no_nan(&car[CL_LIFT_FRONT / 4], 2)
        && nm_no_nan(&car[CL_WING_FRONT / 4], 1) && nm_no_nan(&car[CL_WING_REAR / 4], 1);
}

static __forceinline int cl_open_side(CarLimits *c, const float *const tyre[4])
{
    const float *car = c->car;
    __m128 one = _mm_setzero_ps(), x = one;
    int i, ok = cl_tyres_match(tyre, CL_TY_SIDE_SCALE);
    for (i = 0; i < 4; i++)
        ok &= cl_open_curve(&c->side[i], tyre[i] + CL_TY_SIDE_CURVE / 4);
    c->side_scale = tyre[CL_FL][CL_TY_SIDE_SCALE / 4];
    NM_L(one, &NM_K(NM_ONE));
    NM_L(x, &car[CL_MASS / 4]);
    x = NM_MUL(x, NM_M(&car[CL_FRONT_SHARE / 4]));
    NM_ST(&c->side_front, NM_MUL(x, NM_M(&NM_K(AP_K_GRAVITY))));
    x = NM_SUB(one, NM_M(&car[CL_FRONT_SHARE / 4]));
    x = NM_MUL(x, NM_M(&car[CL_MASS / 4]));
    NM_ST(&c->side_rear, NM_MUL(x, NM_M(&NM_K(AP_K_GRAVITY))));
    NM_ST(&c->per_track_front, NM_DIV(one, NM_M(&car[CL_TRACK_FRONT / 4])));
    NM_ST(&c->per_track_rear, NM_DIV(one, NM_M(&car[CL_TRACK_REAR / 4])));
    return ok && nm_no_nan(&c->side_front, 4) && nm_no_nan(&c->height_front, 2);
}

static __forceinline int cl_open_brake(CarLimits *c, const float *const tyre[4])
{
    const float *car = c->car;
    __m128 w = _mm_setzero_ps(), x = w, y = w;
    int ok = cl_tyres_match(tyre, CL_TY_BRAKE_SCALE);
    double v;
    ok &= cl_open_curve(&c->brake[0], tyre[CL_FL] + CL_TY_BRAKE_CURVE / 4);
    ok &= cl_open_curve(&c->brake[1], tyre[CL_RL] + CL_TY_BRAKE_CURVE / 4);
    /* CCarDynamics_GetBrakeFrictionScale (0x000DD290) */
    v = RECOMP_FP_PC((double)car[CL_BRAKE_SCALE / 4] * tyre[CL_FL][CL_TY_BRAKE_SCALE / 4]);
    c->brake_scale = RECOMP_FP_PC(v * *(AP_AT(car, CL_ABS) ? &NM_K(NM_ONE) : &NM_K(AP_K_ABS_OFF)));
    NM_L(w, &car[CL_MASS / 4]);
    w = NM_MUL(w, NM_M(&NM_K(AP_K_GRAVITY)));
    NM_ST(&c->weight, w);
    NM_L(x, &NM_K(NM_ONE));
    x = NM_SUB(x, NM_M(&car[CL_FRONT_SHARE / 4]));
    NM_ST(&c->brake_rear, NM_MUL(x, w));
    NM_L(x, &car[CL_FRONT_SHARE / 4]);
    NM_ST(&c->brake_front, NM_MUL(x, w));
    x = NM_ADD(NM_LD(&c->height_rear), NM_M(&c->height_front));
    NM_ST(&c->height, NM_MUL(x, NM_M(&NM_K(NM_HALF))));
    NM_L(y, &CL_WHEEL(car, CL_FL, CL_WH_X));
    NM_ST(&c->weight_moment, NM_MUL(w, y));
    x = NM_SUB(_mm_setzero_ps(), NM_M(&CL_WHEEL(car, CL_RL, CL_WH_X)));
    NM_ST(&c->behind, x);
    NM_ST(&c->base, NM_ADD(x, y));
    return ok && nm_no_nan(&c->brake_front, 7);
}

/* CCarDynamics_GetMaxLateralAccel (0x000DD3A0, thiscall: speed), in m/s2: the
 * loads of the four wheels and the sideways force they allow depend on each
 * other; six rounds from the loads at rest. A round's force moves load from
 * the inner to the outer wheel of each axle. All six are needed: in the race
 * images the sixth still changes the last bits. */
static __declspec(noinline) double cl_max_side(const CarLimits *c, const float *speed)
{
    __m128 fl, fr, rl, rr, s, u, x = _mm_setzero_ps();
    NmSlot front, rear, half_front, half_rear;
    float load[4], mu[4], sum;
    int round;

    /* The loads stay in registers for the products and go to memory for the
     * curves. Whole slots of 8 bytes, as they are loaded with movlps. */
    cl_aero(c, speed, &fl, &rl);
    fl = NM_ADD(fl, NM_M(&c->side_front));
    rl = NM_ADD(rl, NM_M(&c->side_rear));
    NM_SLOT_ST(front, fl);
    NM_SLOT_ST(rear, rl);
    fl = NM_MUL(fl, NM_M(&NM_K(NM_HALF)));
    rl = NM_MUL(rl, NM_M(&NM_K(NM_HALF)));
    NM_SLOT_ST(half_front, fl);
    NM_SLOT_ST(half_rear, rl);
    fr = fl;
    rr = rl;
    for (round = 0; round < 6; round++) {
        NM_ST(&load[CL_FL], fl);
        NM_ST(&load[CL_FR], fr);
        NM_ST(&load[CL_RL], rl);
        NM_ST(&load[CL_RR], rr);
        mu[CL_FL] = (float)RECOMP_FP_PC(cl_peak(&c->side[CL_FL], &load[CL_FL]) * c->grip[CL_FL]);
        mu[CL_FR] = (float)RECOMP_FP_PC(cl_peak(&c->side[CL_FR], &load[CL_FR]) * c->grip[CL_FR]);
        mu[CL_RR] = (float)RECOMP_FP_PC(cl_peak(&c->side[CL_RR], &load[CL_RR]) * c->grip[CL_RR]);
        mu[CL_RL] = (float)RECOMP_FP_PC(cl_peak(&c->side[CL_RL], &load[CL_RL]) * c->grip[CL_RL]);
        fl = NM_MUL(fl, NM_M(&mu[CL_FL]));
        fr = NM_MUL(fr, NM_M(&mu[CL_FR]));
        rl = NM_MUL(rl, NM_M(&mu[CL_RL]));
        rr = NM_MUL(rr, NM_M(&mu[CL_RR]));
        s = NM_ADD(fr, fl);
        s = NM_MUL(s, NM_M(&c->height_front));
        s = NM_MUL(s, NM_M(&c->per_track_front));
        u = NM_ADD(rl, rr);
        u = NM_MUL(u, NM_M(&c->height_rear));
        u = NM_MUL(u, NM_M(&c->per_track_rear));
        /* 0 > x ? 0 : x and x > whole ? whole : x, as the original's max and min */
        NM_SLOT_L(x, half_front);
        fl = _mm_max_ss(_mm_setzero_ps(), NM_SUB(x, s));
        s = NM_ADD(s, x);
        NM_SLOT_L(x, front);
        fr = _mm_min_ss(x, s);
        NM_SLOT_L(x, half_rear);
        rr = _mm_max_ss(_mm_setzero_ps(), NM_SUB(x, u));
        u = NM_ADD(u, x);
        NM_SLOT_L(x, rear);
        rl = _mm_min_ss(x, u);
    }
    /* The last loads with the friction of the loads before them. NM_LD and not
     * NM_M: the compiler would share the load with the loop's and make it a
     * movups from four bytes just written. */
    rl = NM_MUL(NM_LD(&mu[CL_RL]), rl);
    rl = NM_ADD(rl, NM_MUL(NM_LD(&mu[CL_RR]), rr));
    rl = NM_ADD(rl, NM_MUL(NM_LD(&mu[CL_FR]), fr));
    rl = NM_ADD(rl, NM_MUL(NM_LD(&mu[CL_FL]), fl));
    NM_ST(&sum, NM_MUL(rl, NM_M(&c->car[CL_INV_MASS / 4])));
    return RECOMP_FP_PC((double)sum * c->side_scale);
}

/* CCarDynamics_GetMaxBrakeAccel (0x000DD6C0, thiscall: speed, front, rear), in
 * m/s2: the same for braking, load moving from the rear axle to the front.
 * *front and *rear are the axles' forces of the last round. */
static __declspec(noinline) double cl_max_brake(const CarLimits *c, const float *speed, float *force_front, float *force_rear)
{
    __m128 f, r, x = _mm_setzero_ps();
    NmSlot lo, hi, total, moment;
    float load[2], half[2], mu[2], force[2];
    double v, w;
    int round;

    cl_aero(c, speed, &f, &r);
    x = NM_ADD(NM_ADD(NM_LD(&c->weight), f), r);
    NM_SLOT_ST(total, x);
    NM_SLOT_ST(hi, x);
    NM_SLOT_ST(lo, _mm_setzero_ps());
    x = NM_ADD(NM_LD(&c->weight_moment), NM_MUL(r, NM_M(&c->behind)));
    NM_SLOT_ST(moment, NM_ADD(x, NM_MUL(r, NM_M(&CL_WHEEL(c->car, CL_FL, CL_WH_X)))));
    r = NM_ADD(r, NM_M(&c->brake_rear));
    f = NM_ADD(f, NM_M(&c->brake_front));
    if (nm_bits(&total.f) > 0x80000000u) {      /* below 0: Float_Clamp (0x000F5800) swaps its bounds */
        hi = lo;
        lo = total;
    }
    for (round = 0; round < 6; round++) {
        x = NM_MUL(f, NM_M(&NM_K(NM_HALF)));
        NM_ST(&half[0], x);
        x = NM_MUL(r, NM_M(&NM_K(NM_HALF)));
        NM_ST(&half[1], x);
        /* the rear axle too has the front left wheel's grip, as in the original */
        mu[0] = (float)RECOMP_FP_PC(cl_peak(&c->brake[0], &half[0]) * c->grip[CL_FL]);
        mu[1] = (float)RECOMP_FP_PC(cl_peak(&c->brake[1], &half[1]) * c->grip[CL_FL]);
        f = NM_MUL(f, NM_M(&mu[0]));
        r = NM_MUL(r, NM_M(&mu[1]));
        NM_ST(&force[0], f);
        NM_ST(&force[1], r);
        f = NM_MUL(f, NM_M(&c->height));
        r = NM_MUL(r, NM_M(&c->height));
        NM_SLOT_L(x, moment);
        x = NM_SUB(NM_SUB(x, f), r);
        x = NM_DIV(x, NM_M(&c->base));
        NM_SLOT_L(r, lo);
        x = _mm_max_ss(r, x);           /* lo > x ? lo : x */
        NM_SLOT_L(r, hi);
        r = _mm_min_ss(r, x);           /* x > hi ? hi : x */
        /* The front axle gets the rest. The original holds it between 0 and
         * the total as well: it is, as the rear load is. Its subtraction is
         * the x87's, stored as a float at once: the bits of subss. */
        NM_SLOT_L(f, total);
        f = NM_SUB(f, r);
    }
    NM_ST(&load[0], f);
    NM_ST(&load[1], r);
    if (force_front) *(uint32_t *)force_front = nm_bits(&force[0]);
    if (force_rear) *(uint32_t *)force_rear = nm_bits(&force[1]);
    *(uint32_t *)&half[0] = nm_bits(&mu[0]);    /* a copy: else each round stores mu twice */
    *(uint32_t *)&half[1] = nm_bits(&mu[1]);
    v = RECOMP_FP_PC((double)half[1] * load[1]);
    w = RECOMP_FP_PC((double)half[0] * load[0]);
    v = RECOMP_FP_PC(v + w);
    v = RECOMP_FP_PC(v * c->car[CL_INV_MASS / 4]);
    return RECOMP_FP_PC(v * c->brake_scale);
}

/* CCarDynamics_GetMaxAccelAtSpeed (0x000E5070, thiscall: speed), in m/s2: what
 * the tyres take at rest, or what the engine's power gives if that is less. */
static double cl_max_accel(CarLimits *c, const float *speed)
{
    static const uint32_t share[3] = { AP_K_SHARE_FRONT, AP_K_SHARE_REAR, AP_K_SHARE_ALL };
    const float *car = c->car;
    const uint32_t drive = AP_AT(car, CL_DRIVE);
    __m128 p, m;
    float power;
    if (!c->brake_at_rest_known) {
        const float rest = 0.0f;
        c->brake_at_rest = (float)cl_max_brake(c, &rest, NULL, NULL);
        c->brake_at_rest_known = 1;
    }
    if (AP_KD(AP_KD_SLOW) > *speed)
        return c->brake_at_rest;
    p = NM_LD(&car[CL_POWER / 4]);
    p = NM_MUL(p, NM_M(&NM_K(drive < 3 ? share[drive] : NM_ONE)));
    m = NM_LD(&car[CL_MASS / 4]);
    m = NM_MUL(m, NM_M(speed));
    p = NM_DIV(p, m);
    NM_ST(&power, p);
    return c->brake_at_rest > power ? power : c->brake_at_rest;
}

int CCarDynamics_GetMaxLateralAccel(uint32_t dynamics, const float *speed, double *accel)
{
    CarLimits c;
    const float *tyre[4];
    if (!nm_no_nan(speed, 1) || !cl_open(&c, dynamics, tyre) || !cl_open_side(&c, tyre))
        return 0;
    *accel = cl_max_side(&c, speed);
    return 1;
}

int CCarDynamics_GetMaxBrakeAccel(uint32_t dynamics, const float *speed, float *front, float *rear, double *accel)
{
    CarLimits c;
    const float *tyre[4];
    if (!nm_no_nan(speed, 1) || !cl_open(&c, dynamics, tyre) || !cl_open_brake(&c, tyre))
        return 0;
    *accel = cl_max_brake(&c, speed, front, rear);
    return 1;
}

int CCarDynamics_GetMaxAccelAtSpeed(uint32_t dynamics, const float *speed, double *accel)
{
    CarLimits c;
    const float *tyre[4];
    if (!nm_no_nan(speed, 1) || !cl_open(&c, dynamics, tyre) || !cl_open_brake(&c, tyre))
        return 0;
    *accel = cl_max_accel(&c, speed);
    return 1;
}

/* ---- the racing line ---------------------------------------------------------- */

/* The remainder the original gets from IDIV. Nearly every index is at most one
 * round too large, so one subtraction does. */
static __forceinline uint32_t ap_wrap(uint32_t x, uint32_t n)
{
    if (x < n)
        return x;
    if (x - n < n)
        return x - n;
    return (uint32_t)((int32_t)x % (int32_t)n);
}

/* The coordinator's ring of waypoints around the car (CRaceCoordinator_
 * GetBufferIndex, 0x00250B60) and the arrays a position of the line is made
 * of, read once. */
typedef struct {
    uint32_t lap, shift, in_use, first, ring, outside;
    const float *chi, *speed;
    const float *middle_x, *middle_y, *middle_z, *side_x, *side_y, *side_z;
    int learned;                        /* CRaceCoordinator_IsLearnedLine (0x00250A50) */
} RlWindow;

/* CRaceTableReader_IsLearned (0x00256790): asks the reader's table. */
static __forceinline int rl_is_learned(uint32_t reader)
{
    return MEM32(MEM32(MEM32(reader) + RL_READER_TABLE) + RL_TABLE_KIND) == 1;
}

/* 0: sizes the short arithmetic below is not right for. */
static int rl_open_race(RlWindow *w, uint32_t race)
{
    const uint8_t *const r = NM_B(race), *track;
    const uint32_t lap = AP_AT(r, RL_RACE_LAP), ring = AP_AT(r, RL_RACE_RING), behind = AP_AT(r, RL_RACE_BEHIND);
    const uint32_t first = AP_AT(r, RL_RACE_FIRST), in_use = AP_AT(r, RL_RACE_IN_USE);
    const uint32_t shift = lap - AP_AT(r, RL_RACE_WAYPOINT) + behind;
    if (lap - 1u >= 0x1FFFFFFFu || ring - 1u >= 0x1FFFFFFFu || shift >= 0x3FFFFFFFu || first >= ring || in_use > ring)
        return 0;
    w->lap = lap;
    w->shift = ap_wrap(shift, lap);
    w->in_use = in_use;
    w->first = first;
    w->ring = ring;
    w->outside = (uint32_t)((int32_t)(first - behind + ring - 1u) % (int32_t)ring);
    w->chi = NM_F(AP_AT(r, RL_RACE_CHI));
    w->speed = NM_F(AP_AT(r, RL_RACE_SPEED));
    track = NM_B(AP_AT(r, RL_RACE_TRACK));
    w->middle_x = NM_F(AP_AT(track, RL_TR_X));
    w->middle_y = NM_F(AP_AT(track, RL_TR_Y));
    w->middle_z = NM_F(AP_AT(track, RL_TR_Z));
    w->side_x = NM_F(AP_AT(track, RL_TR_SIDE_X));
    w->side_y = NM_F(AP_AT(track, RL_TR_SIDE_Y));
    w->side_z = NM_F(AP_AT(track, RL_TR_SIDE_Z));
    return 1;
}

static __forceinline int rl_open(RlWindow *w, uint32_t line)
{
    const uint8_t *const l = NM_B(line);
    return AP_AT(l, 0) == RL_CLASS && rl_open_race(w, AP_AT(l, RL_RACE)) && AP_AT(l, RL_LAP) == w->lap;
}

/* The waypoint's place in the window, for a waypoint of the lap; at or beyond
 * in_use it is not in it (CRacingLine_IsWaypointValid, 0x00243D80, with
 * CRaceCoordinator_IsWaypointBuffered, 0x00250BC0). */
static __forceinline uint32_t rl_place(const RlWindow *w, uint32_t waypoint)
{
    const uint32_t k = w->shift + waypoint;
    return k >= w->lap ? k - w->lap : k;
}

static __forceinline int32_t rl_slot(const RlWindow *w, uint32_t waypoint)
{
    uint32_t k = rl_place(w, waypoint);
    if (k >= w->in_use)
        return (int32_t)w->outside;
    k += w->first;
    return (int32_t)(k >= w->ring ? k - w->ring : k);
}

/* A point of the line (CRacingLine_GetPosition, 0x00243F70): the middle of the
 * track plus the offset times the way to the edge. *chi is the offset
 * (CRacingLine_GetOffset, 0x00243F30). */
static __forceinline void rl_point(const RlWindow *w, uint32_t waypoint, const float **chi, __m128 *x, __m128 *y, __m128 *z)
{
    const float *const at = w->chi + rl_slot(w, waypoint);
    __m128 a = _mm_setzero_ps(), b = a, c = a, k = a;
    *chi = at;
    NM_L(k, at);
    NM_L(a, w->side_x + waypoint); a = NM_MUL(a, k);
    NM_L(b, w->side_y + waypoint); b = NM_MUL(b, k);
    NM_L(c, w->side_z + waypoint); c = NM_MUL(c, k);
    *x = NM_ADD(a, NM_M(w->middle_x + waypoint));
    *y = NM_ADD(b, NM_M(w->middle_y + waypoint));
    *z = NM_ADD(c, NM_M(w->middle_z + waypoint));
}

static __forceinline void rl_point_to(const RlWindow *w, uint32_t waypoint, float p[3])
{
    const float *chi;
    __m128 x, y, z;
    rl_point(w, waypoint, &chi, &x, &y, &z);
    NM_ST(p + 0, x);
    NM_ST(p + 1, y);
    NM_ST(p + 2, z);
}

/* ---- the track ------------------------------------------------------------------ */

/* TrackGeometry_GetTangent (0x001FAA60, thiscall: waypoint, out): half the way
 * from the waypoint before to the one behind. */
static __forceinline void ap_track_tangent(uint32_t matrix, uint32_t waypoint, float out[3])
{
    const uint8_t *const track = NM_B(MEM32(matrix + RL_MATRIX_TRACK));
    const uint32_t lap = AP_AT(track, RL_TR_LAP);
    const uint32_t before = waypoint ? waypoint - 1u : lap - 1u;
    const uint32_t behind = (uint32_t)((int32_t)(waypoint + 1u) % (int32_t)lap);
    const float *const px = NM_F(AP_AT(track, RL_TR_X));
    const float *const py = NM_F(AP_AT(track, RL_TR_Y));
    const float *const pz = NM_F(AP_AT(track, RL_TR_Z));
    __m128 x = _mm_setzero_ps(), y = x, z = x;
    NM_L(x, px + (int32_t)behind); x = NM_SUB(x, NM_M(px + (int32_t)before));
    NM_L(y, py + (int32_t)behind); y = NM_SUB(y, NM_M(py + (int32_t)before));
    NM_L(z, pz + (int32_t)behind); z = NM_SUB(z, NM_M(pz + (int32_t)before));
    NM_ST(out + 0, NM_MUL(x, NM_M(&NM_K(NM_HALF))));
    NM_ST(out + 1, NM_MUL(y, NM_M(&NM_K(NM_HALF))));
    NM_ST(out + 2, NM_MUL(z, NM_M(&NM_K(NM_HALF))));
}

/* Track_GetCamberSine (0x0022E120, thiscall: waypoint): how far the way to the
 * edge falls, by its length. */
static __forceinline double ap_track_camber(uint32_t matrix, uint32_t waypoint)
{
    const uint8_t *const track = NM_B(MEM32(matrix + RL_MATRIX_TRACK));
    const float *const y = NM_F(AP_AT(track, RL_TR_SIDE_Y)) + (int32_t)waypoint;
    __m128 a = _mm_setzero_ps(), b = a, c = a;
    float length;
    NM_L(a, NM_F(AP_AT(track, RL_TR_SIDE_X)) + (int32_t)waypoint);
    NM_L(b, y);
    NM_L(c, NM_F(AP_AT(track, RL_TR_SIDE_Z)) + (int32_t)waypoint);
    NM_ST(&length, _mm_sqrt_ss(ap_length_sq(a, b, c)));
    return -RECOMP_FP_PC((double)*y / length);
}

/* Curve_CurvatureFrom3Points (0x0022DF30, cdecl: p0, p1, p2, dip): curvature
 * in the ground plane, signed; *dip the same in height. */
static double ap_curvature(const float *p0, const float *p1, const float *p2, float *dip)
{
    __m128 one = _mm_setzero_ps(), x1 = one, y1 = one, z1 = one, x2 = one, y2 = one, z2 = one;
    __m128 a, b, c, r, k, p, q, s, t, two = one;
    float d1x, d1z, d2x, d2z, l1, l2, result;
    double v, w;
    x1 = NM_SUB(NM_LD(p1 + 0), NM_M(p0 + 0));
    y1 = NM_SUB(NM_LD(p1 + 1), NM_M(p0 + 1));
    z1 = NM_SUB(NM_LD(p1 + 2), NM_M(p0 + 2));
    x2 = NM_SUB(NM_LD(p2 + 0), NM_M(p1 + 0));
    y2 = NM_SUB(NM_LD(p2 + 1), NM_M(p1 + 1));
    z2 = NM_SUB(NM_LD(p2 + 2), NM_M(p1 + 2));
    NM_ST(&d1x, x1);
    NM_ST(&d1z, z1);
    NM_ST(&d2x, x2);
    NM_ST(&d2z, z2);
    v = RECOMP_FP_PC((double)d1z * d1z);
    w = RECOMP_FP_PC((double)d1x * d1x);
    v = RECOMP_FP_PC(v + w);
    l1 = (float)ap_fsqrt(v);
    v = RECOMP_FP_PC((double)d2z * d2z);
    w = RECOMP_FP_PC((double)d2x * d2x);
    v = RECOMP_FP_PC(v + w);
    v = ap_fsqrt(v);
    l2 = (float)v;
    v = RECOMP_FP_PC(v * l1);
    if (!(v > NM_K(NM_ZERO))) {
        *dip = 0.0f;
        return 0.0;
    }
    NM_L(one, &NM_K(NM_ONE));
    NM_L(two, &NM_K(NM_TWO));
    a = NM_DIV(one, NM_M(&l2));                         /* 1 / l2 */
    b = NM_DIV(one, NM_M(&l1));                         /* 1 / l1 */
    k = NM_DIV(one, NM_ADD(NM_LD(&l2), NM_M(&l1)));
    r = NM_MUL(b, NM_M(&l2));
    p = NM_MUL(a, x2);
    q = NM_MUL(a, z2);
    c = NM_MUL(a, y2);
    s = NM_ADD(NM_MUL(r, x1), NM_MUL(p, NM_M(&l1)));
    s = NM_MUL(s, k);
    t = NM_MUL(NM_MUL(NM_SUB(q, NM_MUL(b, z1)), k), two);
    s = NM_MUL(s, t);
    t = NM_ADD(NM_MUL(q, NM_M(&l1)), NM_MUL(r, z1));
    t = NM_MUL(t, k);
    p = NM_MUL(NM_MUL(NM_SUB(p, NM_MUL(b, x1)), k), two);
    t = NM_MUL(t, p);
    NM_ST(&result, NM_SUB(s, t));
    c = NM_SUB(c, NM_MUL(b, y1));
    NM_ST(dip, NM_MUL(NM_MUL(c, k), two));
    return result;
}

/* Track_MaxCornerSpeed (0x0022E1A0, cdecl: direction, waypoint, slope,
 * curvature, dip, grip, bank): the speed in m/s at which the grip, in m/s2,
 * just holds the car in the bend, with the road's camber and slope. *bank is
 * the lean of the road into the bend; it is not written on a straight. The
 * tangent of the track at the waypoint is the caller's to give. */
static double ap_corner_speed(const float direction[2], uint32_t matrix, uint32_t waypoint, const float *tangent3,
                              const float *slope, const float *curvature, const float *dip, const float *grip, float *bank)
{
    const uint8_t *track;
    float along[2], across[2], camber, d_along, d_across, lean, upright, into, sum;
    __m128 p, q;
    double v, w, u;
    if (AP_KD(0x004877F8u) == *curvature && AP_KD(0x004877F8u) == *dip)
        return NM_K(AP_K_NO_LIMIT);
    track = NM_B(MEM32(matrix + RL_MATRIX_TRACK));
    along[0] = tangent3[0];
    along[1] = tangent3[2];
    ap_normalize2(along);
    across[0] = NM_F(AP_AT(track, RL_TR_SIDE_X))[(int32_t)waypoint];
    across[1] = NM_F(AP_AT(track, RL_TR_SIDE_Z))[(int32_t)waypoint];
    ap_normalize2(across);
    camber = (float)ap_track_camber(matrix, waypoint);
    p = NM_MUL(NM_LD(direction + 0), NM_M(along + 0));
    q = NM_MUL(NM_LD(direction + 1), NM_M(along + 1));
    NM_ST(&d_along, NM_ADD(p, q));
    p = NM_MUL(NM_LD(direction + 0), NM_M(across + 0));
    q = NM_MUL(NM_LD(direction + 1), NM_M(across + 1));
    NM_ST(&d_across, NM_ADD(p, q));
    v = RECOMP_FP_PC((double)d_across * *slope);
    w = RECOMP_FP_PC((double)d_along * camber);
    v = RECOMP_FP_PC(v + w);
    lean = (float)v;
    v = RECOMP_FP_PC(v * lean);
    v = RECOMP_FP_PC(NM_K(NM_ONE) - v);
    upright = (float)ap_fsqrt(v);
    v = RECOMP_FP_PC((double)*Float_SignOf(curvature) * lean);
    into = (float)v;
    *bank = (float)v;
    v = RECOMP_FP_PC((double)upright * *grip);
    v = RECOMP_FP_PC(v * NM_K(AP_K_INV_GRAVITY));
    v = RECOMP_FP_PC(v + into);
    sum = (float)v;
    v = RECOMP_FP_PC(v * NM_K(AP_K_GRAVITY_981));
    u = RECOMP_FP_PC((double)into * *grip);
    u = RECOMP_FP_PC(u * NM_K(AP_K_INV_GRAVITY));
    u = RECOMP_FP_PC(upright - u);
    w = fabs((double)*curvature);
    w = RECOMP_FP_PC(w * u);
    u = RECOMP_FP_PC((double)sum * *dip);
    w = RECOMP_FP_PC(w - u);
    v = RECOMP_FP_PC(v / w);
    if (!(v >= NM_K(NM_ZERO)))
        return NM_K(AP_K_NO_LIMIT);
    return ap_fsqrt(v);
}

/* ---- the speed computer ------------------------------------------------------------ */

typedef struct {
    uint32_t points, keep, line;
    const uint8_t *track;
    float *speed, *slope, *brake_for, *brake_speed;
    uint32_t *which, *brake_which;
    RlWindow window;                    /* of its line, if it has one */
} ScTables;

static int sc_open(ScTables *s, uint32_t computer)
{
    const uint8_t *const c = NM_B(computer);
    s->points = AP_AT(c, SC_POINTS);
    s->keep = AP_AT(c, SC_KEEP);
    s->line = AP_AT(c, SC_LINE);
    s->track = NM_B(AP_AT(c, SC_TRACK));
    s->speed = NM_F(AP_AT(c, SC_SPEED));
    s->slope = NM_F(AP_AT(c, SC_SLOPE));
    s->which = NM_U(AP_AT(c, SC_WHICH));
    s->brake_for = NM_F(AP_AT(c, SC_BRAKE_FOR));
    s->brake_speed = NM_F(AP_AT(c, SC_BRAKE_SPEED));
    s->brake_which = NM_U(AP_AT(c, SC_BRAKE_WHICH));
    if (s->points - 0x50u >= 0x1FFFFFFFu || s->keep - 1u >= 0x1FFFFFFFu)
        return 0;
    return !s->line || (rl_open_race(&s->window, MEM32(s->line + RL_RACE)) && s->window.lap == s->points);
}

static __forceinline uint32_t sc_slot(const ScTables *s, uint32_t waypoint)
{
    return !(s->keep & (s->keep - 1u)) ? waypoint & (s->keep - 1u) : ap_wrap(waypoint, s->keep);
}

static __forceinline void sc_ideal_point(const uint8_t *track, uint32_t waypoint, float p[3])
{
    const __m128 k = NM_LD(NM_F(AP_AT(track, RL_TR_IDEAL)) + waypoint);
    __m128 a = _mm_setzero_ps(), b = a, c = a;
    NM_L(a, NM_F(AP_AT(track, RL_TR_SIDE_X)) + waypoint); a = NM_MUL(a, k);
    NM_L(b, NM_F(AP_AT(track, RL_TR_SIDE_Y)) + waypoint); b = NM_MUL(b, k);
    NM_L(c, NM_F(AP_AT(track, RL_TR_SIDE_Z)) + waypoint); c = NM_MUL(c, k);
    NM_ST(p + 0, NM_ADD(a, NM_M(NM_F(AP_AT(track, RL_TR_X)) + waypoint)));
    NM_ST(p + 1, NM_ADD(b, NM_M(NM_F(AP_AT(track, RL_TR_Y)) + waypoint)));
    NM_ST(p + 2, NM_ADD(c, NM_M(NM_F(AP_AT(track, RL_TR_Z)) + waypoint)));
}

/* CSpeedComputer_GetOptimalSpeed (0x002587B0, thiscall: waypoint, top speed,
 * sideways acceleration) for a waypoint its table does not hold: the speed of
 * the bend through the points 8 waypoints before and behind, kept in the slot
 * with the slope of the road there. The tangent of the track serves the slope
 * (TrackMatrix_GetNormalSlope, 0x0024D750) and the bend. */
static __declspec(noinline) void sc_compute_speed(ScTables *s, uint32_t waypoint, uint32_t slot, const float *top, const float *side)
{
    const uint32_t matrix = MEM32(RL_TRACK_MATRIX);
    const uint32_t before = ap_wrap(s->points + waypoint - 8u, s->points), behind = ap_wrap(s->points + waypoint + 8u, s->points);
    float a[3], b[3], c[3], tangent[3], direction[2], curvature, dip, slope, length, bank, speed;
    double v;
    if (s->line) {
        rl_point_to(&s->window, before, a);
        rl_point_to(&s->window, waypoint, b);
        rl_point_to(&s->window, behind, c);
    } else {
        sc_ideal_point(s->track, before, a);
        sc_ideal_point(s->track, waypoint, b);
        sc_ideal_point(s->track, behind, c);
    }
    NM_ST(direction + 0, NM_SUB(NM_LD(c + 0), NM_M(a + 0)));
    NM_ST(direction + 1, NM_SUB(NM_LD(c + 2), NM_M(a + 2)));
    ap_normalize2(direction);
    curvature = (float)ap_curvature(a, b, c, &dip);
    ap_track_tangent(matrix, waypoint, tangent);
    NM_ST(&length, _mm_sqrt_ss(ap_length_sq(NM_LD(tangent + 0), NM_LD(tangent + 1), NM_LD(tangent + 2))));
    v = RECOMP_FP_PC((double)tangent[1] / length);
    slope = (float)v;
    s->slope[slot] = (float)RECOMP_FP_PC(v * NM_K(AP_K_NEG_GRAVITY));
    speed = (float)ap_corner_speed(direction, matrix, waypoint, tangent, &slope, &curvature, &dip, side, &bank);
    s->speed[slot] = speed > *top ? *top : speed;
    s->which[slot] = waypoint;
}

/* Where the speed at the waypoint is kept, after computing it if it was not. */
static __forceinline const float *sc_optimal_speed(ScTables *s, uint32_t waypoint, uint32_t slot, const float *top, const float *side)
{
    if (s->which[slot] != waypoint)
        sc_compute_speed(s, waypoint, slot, top, side);
    if (!(nm_bits(&s->speed[slot]) << 1))
        ai_predict_call_Assert(0x004C9DD8u, 0x004C9DF0u, 0x004C9E10u, 0x8B, 0x004C9E30u);
    return &s->speed[slot];
}

/* From the far end back: the speed at the point before is what the braking the
 * road and the speed leave allows over 4 m, and no more than that point's bend
 * allows. *lowest is the smallest speed met; report: the title's own complaint
 * about one that is not above 0. */
#define SC_AHEAD 40
static __forceinline __m128 sc_walk_back(const float *bend, const float *slope, const float *top, const float *braking,
                                         float *lowest, int report)
{
    __m128 v = _mm_setzero_ps(), per_top = v, low, x, t = v;
    float now;
    int i;
    NM_L(per_top, &NM_K(NM_ONE));
    per_top = NM_DIV(per_top, NM_M(top));
    NM_L(v, &NM_K(AP_K_NO_LIMIT));
    low = v;
    for (i = 0; i < SC_AHEAD; i++) {
        v = _mm_min_ss(NM_LD(bend + i), v);                     /* v > bend ? bend : v */
        if (report) {
            NM_ST(&now, v);
            if (!(now > NM_K(NM_ZERO)))
                ai_predict_call_Assert(0x004C9E44u, 0x004C9DF0u, 0x004C9EA0u, 0xD9, 0x004C9E64u);
        }
        low = _mm_min_ss(low, v);
        NM_L(t, &NM_K(AP_K_FOUR));
        t = NM_DIV(t, v);
        x = NM_MUL(per_top, NM_M(bend + i));
        x = NM_MUL(x, NM_M(&NM_K(AP_K_FULL)));
        x = NM_ADD(x, NM_M(&NM_K(AP_K_LOW)));
        x = NM_MUL(x, NM_M(braking));
        x = NM_ADD(x, NM_M(slope + i));
        x = NM_MUL(x, t);
        v = NM_SUB(v, x);
    }
    NM_ST(lowest, low);
    return v;
}

static __declspec(noinline) void sc_walk_back_report(const float *bend, const float *slope, const float *top, const float *braking)
{
    float lowest;
    sc_walk_back(bend, slope, top, braking, &lowest, 1);
}

/* CSpeedComputer_GetBrakeAdjustedOptimalSpeed (0x00258A60, thiscall: unused,
 * waypoint, top speed, sideways and braking acceleration): the speed from
 * which the car still brakes for the next 160 m: 40 points, from the far end
 * back. Kept for the waypoint and the very same braking. Returns where.
 * The original looks each point's speed up as it walks. Here all are taken
 * first, in the same order: at the end of a lap two of the points can share a
 * slot, and then the later one replaces the earlier. */
static __declspec(noinline) const float *sc_brake_speed(ScTables *s, uint32_t waypoint, const float *top, const float *side,
                                                        const float *braking)
{
    const uint32_t slot = sc_slot(s, waypoint);
    float bend[SC_AHEAD], slope[SC_AHEAD], here, lowest;
    __m128 v;
    uint32_t at, i;

    if (!(*top > NM_K(NM_ONE)))
        ai_predict_call_Assert(0x004C9E78u, 0x004C9DF0u, 0x004C9EA0u, 0x94, 0x004C9ED0u);
    if (s->brake_for[slot] == *braking && s->brake_which[slot] == waypoint)
        return &s->brake_speed[slot];
    *(uint32_t *)&here = nm_bits(sc_optimal_speed(s, waypoint, slot, top, side));
    at = ap_wrap(s->points + waypoint + 0x50u, s->points);
    for (i = 0; i < SC_AHEAD; i++) {
        const uint32_t k = sc_slot(s, at);
        const uint32_t speed = nm_bits(sc_optimal_speed(s, at, k, top, side));
        *(uint32_t *)&bend[i] = speed;
        *(uint32_t *)&slope[i] = nm_bits(&s->slope[k]);
        at = at >= 2 ? at - 2 : at + s->points - 2;
    }
    v = sc_walk_back(bend, slope, top, braking, &lowest, 0);
    if ((int32_t)nm_bits(&lowest) <= 0)
        sc_walk_back_report(bend, slope, top, braking);
    s->brake_which[slot] = at;
    NM_ST(&s->brake_speed[slot], _mm_min_ss(v, NM_LD(&here)));  /* here > v ? v : here */
    *(uint32_t *)&s->brake_for[slot] = nm_bits(braking);
    return &s->brake_speed[slot];
}

int CSpeedComputer_GetBrakeAdjustedOptimalSpeed(uint32_t computer, uint32_t waypoint, const float *top_speed,
                                                const float *side, const float *braking, double *speed)
{
    ScTables s;
    if (!sc_open(&s, computer) || waypoint >= s.points || !nm_no_nan(top_speed, 1) || !nm_no_nan(side, 1) || !nm_no_nan(braking, 1))
        return 0;
    *speed = *sc_brake_speed(&s, waypoint, top_speed, side, braking);
    return 1;
}

/* ---- the path ahead of a car ---------------------------------------------------------- */

/* CLinePrediction_ClearCollisionCache (0x0022F840, thiscall): what this car
 * and the others know of each other is out of date. */
static __forceinline void ap_clear_collisions(uint8_t *p)
{
    const uint32_t *const others = (const uint32_t *)(p + AP_OTHERS);
    const uint32_t mine = AP_AT(NM_B(AP_AT(p, AP_CAR)), AP_CAR_INDEX) * AP_COLLISION_STEP + AP_COLLISION;
    uint32_t i;
    for (i = 0; i < AP_CARS; i++) {
        p[AP_COLLISION + i * AP_COLLISION_STEP] = 0;
        if (others[i])
            *NM_B(others[i] + mine) = 0;
    }
}

/* CPlayerContext_GetWaypointFraction (0x000769C0) and ..GetTrackOffset
 * (0x000769E0): where the car is between two waypoints and across the track. */
static __forceinline const float *ap_on_track(const uint8_t *player, uint32_t field)
{
    const uint32_t on = AP_AT(player, AP_PL_ON_TRACK);
    return on ? NM_F(on + field) : &NM_K(NM_ZERO);
}

/* CPlayerContext_GetForwardSpeed (0x00077060): the velocity along the car. */
static __forceinline double ap_forward_speed(const uint8_t *player)
{
    const float *const v = AP_FLT(player, AP_PL_VELOCITY), *const f = AP_FLT(player, AP_PL_FORWARD);
    float length;
    double a, b;
    NM_ST(&length, _mm_sqrt_ss(ap_length_sq_of(f)));
    a = RECOMP_FP_PC((double)v[2] * f[2]);
    b = RECOMP_FP_PC((double)v[1] * f[1]);
    a = RECOMP_FP_PC(a + b);
    b = RECOMP_FP_PC((double)v[0] * f[0]);
    a = RECOMP_FP_PC(a + b);
    return RECOMP_FP_PC(a / length);
}

static __forceinline void ap_copy3(uint32_t *to, const uint32_t *from)
{
    const uint32_t a = from[0], b = from[1], c = from[2];
    to[0] = a;
    to[1] = b;
    to[2] = c;
}

typedef struct { float *time, *offset, *speed, *direction; } ApPlan;

static __forceinline void ap_plan_of(ApPlan *plan, const uint8_t *p)
{
    plan->time = NM_F(AP_AT(p, AP_TIME));
    plan->offset = NM_F(AP_AT(p, AP_OFFSET));
    plan->speed = NM_F(AP_AT(p, AP_SPEED));
    plan->direction = NM_F(AP_AT(p, AP_DIRECTION));
}

/* The two points behind the last: the last again, very far away in time. */
static __forceinline void ap_close_plan(const ApPlan *plan, uint32_t n)
{
    const uint32_t offset = nm_bits(&plan->offset[n - 1]), speed = nm_bits(&plan->speed[n - 1]);
    const uint32_t far_away = nm_bits(&NM_K(AP_K_FAR));
    uint32_t *const direction = (uint32_t *)plan->direction;
    ((uint32_t *)plan->time)[n] = ((uint32_t *)plan->time)[n + 1] = far_away;
    ((uint32_t *)plan->offset)[n] = ((uint32_t *)plan->offset)[n + 1] = offset;
    ((uint32_t *)plan->speed)[n] = ((uint32_t *)plan->speed)[n + 1] = speed;
    ap_copy3(direction + 3 * n, direction + 3 * n - 3);
    ap_copy3(direction + 3 * n + 3, direction + 3 * n - 3);
}

/* One point between two steps of the extrapolation, x the way from the first
 * to the second. The velocity goes the other way, v0 + (v0 - v1) * x: the
 * original's. */
static void ap_between(const ApPlan *plan, uint32_t n, __m128 x, float time0, float time1, float offset0, float offset1,
                       const float v0[3], const float v1[3])
{
    __m128 a, b, c, s;
    float vx, vy, vz, length_sq;
    a = NM_MUL(NM_SUB(NM_LD(&time1), NM_M(&time0)), x);
    NM_ST(&plan->time[n], NM_ADD(a, NM_M(&time0)));
    a = NM_MUL(NM_SUB(NM_LD(&offset1), NM_M(&offset0)), x);
    NM_ST(&plan->offset[n], NM_ADD(a, NM_M(&offset0)));
    a = NM_ADD(NM_MUL(NM_SUB(NM_LD(v0 + 0), NM_M(v1 + 0)), x), NM_M(v0 + 0));
    b = NM_ADD(NM_MUL(NM_SUB(NM_LD(v0 + 1), NM_M(v1 + 1)), x), NM_M(v0 + 1));
    c = NM_ADD(NM_MUL(NM_SUB(NM_LD(v0 + 2), NM_M(v1 + 2)), x), NM_M(v0 + 2));
    s = ap_length_sq(a, b, c);
    NM_ST(&vx, a);
    NM_ST(&vy, b);
    NM_ST(&vz, c);
    NM_ST(&length_sq, s);
    NM_ST(&plan->speed[n], _mm_sqrt_ss(s));
    ap_normalize3(plan->direction + 3 * n, &vx, &vy, &vz, &length_sq, &plan->speed[n]);
}

/* CLinePrediction_PredictByExtrapolation (0x0022EF30, thiscall): the plan of a
 * car no AI drives: position and velocity ahead in steps of 0.06 s with the
 * average of the last five accelerations, a point of the plan for every
 * waypoint passed, up to 2 s or the end of the arrays. */
static void ap_extrapolate(uint8_t *p, const uint8_t *player)
{
    const uint8_t *const body = NM_B(AP_AT(NM_B(AP_AT(p, AP_CAR)), AP_CAR_DYNAMICS));
    const int32_t next = (int32_t)AP_AT(p, AP_ACCEL_NEXT);
    const uint32_t matrix = MEM32(RL_TRACK_MATRIX), lap = MEM32(MEM32(matrix + RL_MATRIX_TRACK) + RL_TR_LAP);
    const uint32_t capacity = AP_AT(p, AP_CAPACITY);
    float position[3], velocity[3], position0[3], velocity0[3], step[3];
    float fraction, fraction1, offset, offset1, time, time0, length;
    uint32_t waypoint, n = 0;
    ApPlan plan;
    int i;

    AP_SET(p, AP_ACCEL_NEXT) = (uint32_t)((next + 1) % 5);
    ap_copy3((uint32_t *)(p + (next < 0 ? AP_ACCEL_NEXT : AP_ACCEL)) + next * 3, (const uint32_t *)(body + AP_DYNAMICS_ACCEL));
    if (next < 0) {                     /* fewer than five so far */
        AP_SET(p, AP_ACCEL_NEXT) = (uint32_t)((next + 1) % 5);
        AP_BYTE(p, AP_VALID) = 0;
        AP_SET(p, AP_STATUS) = 8;
        return;
    }
    ap_plan_of(&plan, p);
    for (i = 0; i < 3; i++) {
        const float *a = AP_FLT(p, AP_ACCEL) + i;
        __m128 s = NM_LD(a + 3);
        s = NM_ADD(s, NM_LD(a + 0));
        s = NM_ADD(s, NM_LD(a + 6));
        s = NM_ADD(s, NM_LD(a + 9));
        s = NM_ADD(s, NM_LD(a + 12));
        s = NM_MUL(s, NM_M(&NM_K(AP_K_FIFTH)));
        NM_ST(&step[i], NM_MUL(s, NM_M(&NM_K(AP_K_STEP))));
    }
    waypoint = AP_AT(player, AP_PL_WAYPOINT);
    fraction = *ap_on_track(player, AP_ON_FRACTION);
    offset = *ap_on_track(player, AP_ON_OFFSET);
    fraction1 = offset1 = time = time0 = 0.0f;
    memcpy(position, player + AP_PL_POSITION, 12);
    memcpy(velocity, player + AP_PL_VELOCITY, 12);
    memcpy(position0, position, 12);
    memcpy(velocity0, velocity, 12);
    AP_SET(p, AP_NEXT_WAYPOINT) = (uint32_t)((int32_t)(waypoint + 1u) % (int32_t)lap);
    NM_ST(&length, _mm_sqrt_ss(ap_length_sq(NM_LD(velocity + 0), NM_LD(velocity + 1), NM_LD(velocity + 2))));
    if (NM_K(AP_K_STANDING) >= length)
        AP_SET(p, AP_STATUS) = 9;
    else do {
        uint32_t found;
        time = (float)RECOMP_FP_PC(time + AP_KD(AP_KD_STEP));
        for (i = 0; i < 3; i++) {
            const __m128 v = NM_ADD(NM_LD(&velocity[i]), NM_M(&step[i]));
            NM_ST(&velocity[i], v);
            NM_ST(&position[i], NM_ADD(NM_MUL(v, NM_M(&NM_K(AP_K_STEP))), NM_M(&position[i])));
        }
        found = (uint32_t)Track_FindWaypointQuad(matrix, position, (int32_t)waypoint, 20, 1);
        if (found == 0xFFFFFFFFu) {
            AP_SET(p, AP_STATUS) = 0xA;
            break;
        }
        if (found != waypoint) {
            const uint32_t in0 = (uint32_t)Track_GetFractionAndOffsetInQuad(matrix, position0, (int32_t)waypoint, &fraction, &offset);
            const uint32_t in1 = (uint32_t)Track_GetFractionAndOffsetInQuad(matrix, position, (int32_t)found, &fraction1, &offset1);
            nm_x87_enter();
            if (!(in0 & in1)) {
                AP_SET(p, AP_STATUS) = 0xB;
                break;
            }
            if (!(fraction >= AP_KD(AP_KD_FRACTION_LO)) || !(AP_KD(AP_KD_FRACTION_HI) >= fraction)
                || !(fraction1 >= AP_KD(AP_KD_FRACTION_LO)) || !(AP_KD(AP_KD_FRACTION_HI) >= fraction1)) {
                AP_SET(p, AP_STATUS) = 0xC;
                break;
            }
        }
        if (found == (uint32_t)((int32_t)(waypoint + 1u) % (int32_t)lap)) {
            __m128 x;
            if (fraction > NM_K(AP_K_NEARLY_ONE))
                x = NM_LD(&NM_K(AP_K_PERCENT));
            else
                x = NM_DIV(NM_SUB(NM_LD(&NM_K(NM_ONE)), NM_M(&fraction)),
                           NM_SUB(NM_ADD(NM_LD(&fraction1), NM_M(&NM_K(NM_ONE))), NM_M(&fraction)));
            ap_between(&plan, n, x, time0, time, offset, offset1, velocity0, velocity);
            if ((int32_t)++n >= (int32_t)capacity - 1) {
                AP_SET(p, AP_STATUS) = 0xD;
                break;
            }
            waypoint = found;
        } else if (found != waypoint) {
            /* several waypoints in one step, or a jump to somewhere else */
            const int32_t half = (int32_t)lap / 2, ahead = (int32_t)(found - waypoint);
            int32_t pieces = ahead > half ? (int32_t)(waypoint - found + lap) : ahead < -half ? ahead + (int32_t)lap
                           : ahead >= 0 ? ahead : -ahead;
            if (pieces < 0) {
                AP_SET(p, AP_STATUS) = 0xE;
                break;
            }
            if (pieces < 20) {
                int32_t j;
                for (j = 0; j < pieces; j++) {
                    const __m128 rest = NM_SUB(NM_LD(&NM_K(NM_ONE)), NM_M(&fraction));
                    __m128 all = _mm_cvtsi32_ss(_mm_setzero_ps(), pieces - 1), x = _mm_cvtsi32_ss(_mm_setzero_ps(), j);
                    all = NM_ADD(NM_ADD(all, rest), NM_M(&fraction1));
                    x = NM_DIV(NM_ADD(x, rest), all);
                    ap_between(&plan, n, x, time0, time, offset, offset1, velocity0, velocity);
                    if ((int32_t)++n >= (int32_t)capacity - 1) {
                        AP_SET(p, AP_STATUS) = 0xF;
                        break;
                    }
                }
                if (j < pieces)
                    break;
                waypoint = found;
            }
        }
        if ((int32_t)n > 0 && plan.time[n - 1] == NM_K(NM_ZERO))
            break;
        memcpy(position0, position, 12);
        memcpy(velocity0, velocity, 12);
        time0 = time;
    } while (AP_KD(AP_KD_HORIZON) > time);

    if (!n) {
        *(uint32_t *)&plan.offset[0] = nm_bits(ap_on_track(player, AP_ON_OFFSET));
        ap_copy3((uint32_t *)plan.direction, (const uint32_t *)(player + AP_PL_FORWARD));
        plan.speed[0] = length;
        plan.time[0] = 0.0f;
        n = 1;
    }
    AP_SET(p, AP_COUNT) = n;
    AP_BYTE(p, AP_VALID) = 1;
    ap_close_plan(&plan, n);
}

/* (float)k * 0.2f and 1 - that, for k = 1 to 5: how much of the speed at the
 * end of a group of five points a point has, and of the speed at its start.
 * The original computes them from the floats 0.2 and 1 of its data. */
static const NmSlot ap_part_end[5] = { { 0.2f, 0 }, { 0.4f, 0 }, { 0.6000000238418579f, 0 }, { 0.8f, 0 }, { 1.0f, 0 } };
static const NmSlot ap_part_start[5] = { { 0.8f, 0 }, { 0.6000000238418579f, 0 }, { 0.3999999761581421f, 0 },
                                         { 0.19999998807907104f, 0 }, { 0.0f, 0 } };

/* CLinePrediction_Update (0x0022FBF0, thiscall: extrapolate, dt). With a dt the
 * plan only ages; with 0 it is made anew: groups of five waypoints along the
 * driver's line, each with the speed the car can reach or must brake to at
 * its end, until 1.75 s are covered or the arrays are full. */
int CLinePrediction_Update(uint32_t prediction, uint32_t extrapolate, const float *dt)
{
    uint8_t *const p = NM_B(prediction);
    const uint8_t *player, *driver;
    const float *top;
    CarLimits limits;
    RlWindow line;
    ScTables computer;
    ApPlan plan;
    uint32_t waypoint, lap, n, capacity;
    float speed, target, time, offset, first_part, length[5];
    float px, py, pz;                               /* the last point of the line taken */
    float dx[6], dy[6], dz[6], piece_sq[6], piece[6];       /* piece i: from point i of the group to the next */
    const float *chi[7];                            /* the line's offset at point i */
    const float *chi_before;
    int slowest = 0, i;

    if (*dt != AP_KD(0x004877F8u) && p[AP_HAS_PLAN]) {
        ap_clear_collisions(p);
        if ((int32_t)AP_AT(p, AP_COUNT) < 2) {
            AP_SET(p, AP_STATUS) = 1;
        } else {
            NM_ST((float *)(p + AP_AGE), NM_ADD(NM_LD(dt), NM_M(AP_FLT(p, AP_AGE))));
            AP_SET(p, AP_STATUS) = 2;
        }
        return 1;
    }

    /* all that can send the call to the lifted code comes before the first write */
    {
        const uint8_t *const car = NM_B(AP_AT(p, AP_CAR));
        player = NM_B(AP_AT(car, AP_CAR_PLAYER));
        driver = !(extrapolate & 0xFFu) && AP_AT(player, AP_PL_DRIVER) ? NM_B(AP_AT(player, AP_PL_DRIVER)) : NULL;
        if (player[AP_PL_REMOVED] && (driver || (extrapolate & 0xFFu)))
            return 0;
        if ((extrapolate & 0xFFu) && !nm_no_nan(AP_FLT(player, AP_PL_POSITION), 6))
            return 0;
        if (driver) {
            const uint32_t to_line = AP_AT(driver, AP_DRV_LINE);
            const float *tyre[4];
            const uint32_t dynamics = AP_AT(car, AP_CAR_DYNAMICS) + AP_DYNAMICS;
            top = AP_FLT(driver, AP_DRV_TOP_SPEED);
            waypoint = AP_AT(player, AP_PL_WAYPOINT);
            speed = (float)ap_forward_speed(player);
            lap = MEM32(MEM32(MEM32(RL_TRACK_MATRIX) + RL_MATRIX_TRACK) + RL_TR_LAP);
            if (!(*top > NM_K(NM_ONE)) || !MEM32(AP_AT(p, AP_COMPUTER)) || !nm_no_nan(&speed, 1)
                || !rl_open(&line, to_line) || line.lap != lap || lap < 16 || waypoint >= lap
                || !sc_open(&computer, AP_AT(p, AP_COMPUTER)) || computer.points != lap
                || !cl_open(&limits, dynamics, tyre) || !cl_open_side(&limits, tyre) || !cl_open_brake(&limits, tyre))
                return 0;
            line.learned = rl_is_learned(MEM32(MEM32(to_line + RL_RACE) + RL_RACE_READER));
        }
    }

    ap_clear_collisions(p);
    AP_SET(p, AP_STATUS) = 0xFFFFFFFDu;
    AP_SET(p, AP_AGE) = 0;
    p[AP_HAS_PLAN] = 1;
    if (extrapolate & 0xFFu) {
        ap_extrapolate(p, player);
        return 1;
    }
    if (!driver) {
        p[AP_VALID] = 0;
        AP_SET(p, AP_STATUS) = 3;
        return 1;
    }
    if (rl_place(&line, waypoint) >= line.in_use) {
        AP_SET(p, AP_STATUS) = 9;
        p[AP_VALID] = 0;
        return 1;
    }
    ap_plan_of(&plan, p);
    AP_SET(p, AP_NEXT_WAYPOINT) = waypoint + 1u == lap ? 0 : waypoint + 1u;
    offset = *ap_on_track(player, AP_ON_OFFSET);

    if (!(AP_KD(AP_KD_STANDING) < speed)) {         /* standing: two points where it is */
        const uint32_t *const forward = (const uint32_t *)(player + AP_PL_FORWARD);
        plan.time[0] = 0.0f;
        plan.offset[0] = offset;
        ap_copy3((uint32_t *)plan.direction, forward);
        plan.speed[0] = 0.0f;
        *(uint32_t *)&plan.time[1] = nm_bits(&NM_K(AP_K_FAR));
        plan.offset[1] = offset;
        ap_copy3((uint32_t *)plan.direction + 3, forward);
        plan.speed[1] = 0.0f;
        AP_SET(p, AP_COUNT) = 1;
        p[AP_VALID] = 1;
        AP_SET(p, AP_STATUS) = 4;
        return 1;
    }

    for (i = 0; i < 3; i++)
        *(uint32_t *)&plan.speed[i] = nm_bits(&NM_K(AP_K_NO_SPEED));
    capacity = AP_AT(p, AP_CAPACITY);
    n = 0;
    time = 0.0f;
    NM_ST(&first_part, NM_SUB(NM_LD(&NM_K(NM_ONE)), NM_M(ap_on_track(player, AP_ON_FRACTION))));
    {                                               /* point 0, and piece 0 as "piece 5" of a group before */
        __m128 x, y, z, x1, y1, z1;
        const uint32_t next = waypoint + 1u == lap ? 0 : waypoint + 1u;
        rl_point(&line, waypoint, &chi[5], &x, &y, &z);
        rl_point(&line, next, &chi[6], &x1, &y1, &z1);
        NM_ST(&px, x1);
        NM_ST(&py, y1);
        NM_ST(&pz, z1);
        x = NM_SUB(x1, x);
        y = NM_SUB(y1, y);
        z = NM_SUB(z1, z);
        NM_ST(&dx[5], x);
        NM_ST(&dy[5], y);
        NM_ST(&dz[5], z);
        x = ap_length_sq(x, y, z);
        NM_ST(&piece_sq[5], x);
        NM_ST(&piece[5], _mm_sqrt_ss(x));
    }
    chi_before = chi[5];

    while ((int32_t)n < (int32_t)capacity) {
        uint32_t end = waypoint + 5u, at;
        float distance, side, brake, rest;
        double v;

        if (end >= lap) end -= lap;
        if (rl_place(&line, end) >= line.in_use)
            break;

        /* the pieces from this group's points 1 to 5 on; the first is known */
        chi[1] = chi[6];
        piece[0] = piece[5];
        at = waypoint + 2u;
        if (at >= lap) at -= lap;
        for (i = 1; i < 6; i++) {
            __m128 x, y, z, a, b, c;
            rl_point(&line, at, &chi[i + 1], &x, &y, &z);
            a = NM_SUB(x, NM_M(&px));
            b = NM_SUB(y, NM_M(&py));
            c = NM_SUB(z, NM_M(&pz));
            NM_ST(&px, x);
            NM_ST(&py, y);
            NM_ST(&pz, z);
            NM_ST(&dx[i], a);
            NM_ST(&dy[i], b);
            NM_ST(&dz[i], c);
            a = ap_length_sq(a, b, c);
            NM_ST(&piece_sq[i], a);
            NM_ST(&piece[i], _mm_sqrt_ss(a));
            if (++at == lap) at = 0;
        }
        {
            __m128 s = NM_MUL(NM_LD(&piece[0]), NM_M(&first_part));
            NM_ST(&length[0], s);                   /* the others are whole: times 1 */
            for (i = 1; i < 5; i++) {
                *(uint32_t *)&length[i] = nm_bits(&piece[i]);
                s = NM_ADD(s, NM_M(&piece[i]));
            }
            NM_ST(&distance, s);
            *(uint32_t *)&first_part = nm_bits(&NM_K(NM_ONE));
        }

        /* the speed for the end of the group */
        if (line.learned) {
            const float *kept = line.speed + rl_slot(&line, end);
            side = (float)cl_max_side(&limits, &speed);
            rest = (float)cl_max_brake(&limits, &speed, NULL, NULL);
            brake = -rest;
            v = fabs((double)*kept);
            v = RECOMP_FP_PC(v * NM_K(AP_K_PERCENT));
            v = RECOMP_FP_PC(*sc_brake_speed(&computer, end, top, &side, &brake) * v);
        } else {
            float slower = (float)RECOMP_FP_PC((double)speed * NM_K(AP_K_CURVE_SPEED));
            side = (float)cl_max_side(&limits, &slower);
            brake = (float)-cl_max_brake(&limits, &slower, NULL, NULL);
            NM_ST(&brake, NM_MUL(NM_LD(AP_FLT(driver, AP_DRV_BRAKE)), NM_M(&brake)));
            NM_ST(&side, NM_MUL(NM_LD(AP_FLT(driver, AP_DRV_SIDE)), NM_M(&side)));
            v = *sc_brake_speed(&computer, end, top, &side, &brake);
        }
        target = (float)v;
        if (!(*top > target))
            target = *top;
        v = RECOMP_FP_PC((double)target - speed);
        if (!(NM_K(AP_K_CLOSE) > fabs(v))) {        /* close enough: reached */
            const __m128 way = NM_MUL(NM_LD(&distance), NM_M(&NM_K(NM_TWO)));
            __m128 t2, v2, need, a;
            float limit, square;
            t2 = NM_LD(&target); t2 = NM_MUL(t2, t2);
            v2 = NM_LD(&speed); v2 = NM_MUL(v2, v2);
            if (target > speed) {
                limit = (float)cl_max_accel(&limits, &speed);
                need = NM_DIV(NM_SUB(t2, v2), way);
                a = NM_LD(&limit);
                if (_mm_comigt_ss(need, a)) {
                    a = NM_MUL(NM_MUL(a, NM_M(&distance)), NM_M(&NM_K(NM_TWO)));
                    a = NM_ADD(a, v2);
                    NM_ST(&square, a);
                    if (!(square >= NM_K(NM_ZERO)))
                        ai_predict_call_Assert(0x004C84A8u, 0x004C8510u, 0x004C8528u, 0x2DA, 0x004C84CCu);
                    NM_ST(&rest, _mm_sqrt_ss(a));       /* fsqrt, stored as a float at once */
                    if (!*NM_B(AP_FULL_SPEED_BYTE)
                        && !_mm_comigt_ss(NM_LD(&NM_K(AP_K_PERCENT)), NM_SUB(NM_LD(&rest), NM_M(&target))))
                        ai_predict_call_Assert(0x004C8454u, 0x004C8510u, 0x004C8528u, 0x2DD, 0x004C8488u);
                    target = rest;
                }
            } else {
                /* a learned line's braking was asked for at this very speed */
                limit = line.learned ? rest : (float)cl_max_brake(&limits, &speed, NULL, NULL);
                need = NM_DIV(NM_SUB(v2, t2), way);
                a = NM_LD(&limit);
                if (_mm_comigt_ss(need, a)) {
                    a = NM_MUL(NM_MUL(a, NM_M(&distance)), NM_M(&NM_K(NM_TWO)));
                    a = NM_SUB(v2, a);
                    NM_ST(&square, a);
                    if (!(square >= NM_K(NM_ZERO)))
                        ai_predict_call_Assert(0x004C84A8u, 0x004C8510u, 0x004C8528u, 0x2E9, 0x004C84CCu);
                    v = ap_fsqrt(square);
                    rest = (float)v;
                    v = RECOMP_FP_PC(v - target);
                    if (!(v > NM_K(AP_K_ROOT_SLACK)))
                        ai_predict_call_Assert(0x004C8454u, 0x004C8510u, 0x004C8528u, 0x2EB, 0x004C8468u);
                    target = rest;
                }
            }
        }
        if (NM_K(AP_K_SLOWEST) > target) {
            *(uint32_t *)&target = nm_bits(&NM_K(AP_K_SLOWEST));
            slowest = 1;
        }

        /* the five points */
        for (i = 0; i < 5; i++) {
            __m128 a = _mm_setzero_ps(), b = a;
            float here;
            NM_L(a, &ap_part_start[i].f); a = NM_MUL(a, NM_LD(&speed));
            NM_L(b, &ap_part_end[i].f);   b = NM_MUL(b, NM_LD(&target));
            a = NM_ADD(a, b);
            NM_ST(&here, a);
            NM_ST(&plan.speed[n], a);
            v = RECOMP_FP_PC((double)here + speed);
            v = RECOMP_FP_PC(v * AP_KD(AP_KD_HALF));
            v = RECOMP_FP_PC(length[i] / v);
            v = RECOMP_FP_PC(v + time);
            time = (float)v;
            if (time > NM_K(AP_K_TIME_MAX))
                *(uint32_t *)&time = nm_bits(&NM_K(AP_K_TIME_MAX));
            *(uint32_t *)&plan.time[n] = nm_bits(&time);
            /* the car's own offset fades into the line's */
            v = RECOMP_FP_PC((double)offset - *chi_before);
            v = RECOMP_FP_PC(v * AP_KD(AP_KD_OFFSET_KEPT));
            v = RECOMP_FP_PC(v + *chi[i + 1]);
            offset = (float)v;
            *(uint32_t *)&plan.offset[n] = nm_bits(&offset);
            ap_normalize3(plan.direction + 3 * n, &dx[i + 1], &dy[i + 1], &dz[i + 1], &piece_sq[i + 1], &piece[i + 1]);
            if ((int32_t)n >= (int32_t)capacity - 1)
                break;
            chi_before = chi[i + 1];
            n++;
        }
        if (slowest || time > NM_K(AP_K_TIME_ENOUGH) || (int32_t)n >= (int32_t)capacity - 1)
            break;
        waypoint = end;
        *(uint32_t *)&speed = nm_bits(&target);
    }

    if (!n) {
        AP_SET(p, AP_COUNT) = 0;
        AP_SET(p, AP_STATUS) = 6;
        p[AP_VALID] = 0;
        return 1;
    }
    AP_SET(p, AP_COUNT) = n;
    ap_close_plan(&plan, n);
    p[AP_VALID] = 1;
    AP_SET(p, AP_STATUS) = 5;
    return 1;
}

/* CPlayerContext_UpdateLinePrediction (0x00076E80, thiscall: unused, dt): a
 * plan made anew every third step, aged in between. */
extern void sub_0022FBF0_gen(void);
static __declspec(noinline) void ai_predict_call_0022FBF0(uint32_t prediction, uint32_t extrapolate, const float *dt)
{
    const uint32_t bits = nm_bits(dt);
    AP_PUSH(bits);
    AP_PUSH(extrapolate);
    AP_PUSH(0x00076ED8u);
    g_ecx = prediction;
    sub_0022FBF0_gen();
}

void CPlayerContext_UpdateLinePrediction(uint32_t player, const float *dt)
{
    uint8_t *const pl = NM_B(player);
    const float now = 0.0f;
    uint32_t extrapolate, race, prediction;
    int32_t left;
    if (pl[AP_PL_REMOVED])
        return;
    race = AP_AT(pl, AP_PL_RACE);
    extrapolate = AP_AT(NM_B(race), AP_RACE_KIND) == 1
        || ((int32_t)AP_AT(NM_B(race), AP_RACE_KIND) <= 2 && ai_predict_call_00072660(race));
    left = (int32_t)(AP_AT(pl, AP_PL_COUNTDOWN) - 1u);
    AP_SET(pl, AP_PL_COUNTDOWN) = (uint32_t)left;
    prediction = AP_AT(pl, AP_PL_PREDICTION);
    nm_x87_enter();
    if (left <= 0)
        dt = &now;
    if (!CLinePrediction_Update(prediction, extrapolate, dt))
        ai_predict_call_0022FBF0(prediction, extrapolate, dt);
    if (left <= 0)
        AP_SET(pl, AP_PL_COUNTDOWN) = 3;
}

/* ---- guest entries ---------------------------------------------------------------------- */

/* The end of a float function: the value on the guest's x87 stack and the
 * return popped with `args` bytes of arguments, or with verify the lifted
 * code's own result compared with it. As in kernels.c. */
static __forceinline void ap_return_float(int mode, NmCheck *check, void (*lifted)(void), double v, uint32_t args)
{
    if (mode == 2) {
        lifted();
        nm_check(check, !memcmp(&g_fp_stack[g_fp_top], &v, sizeof v));
        return;
    }
    g_fp_top = (g_fp_top + 7u) & 7u;
    g_fp_stack[g_fp_top] = v;
    g_esp += 4 + args;
}

/* verify for the functions that write into the guest's structures: the native
 * form runs on them, what it left is kept, the old contents come back and the
 * lifted code runs. All that they write is in these places. */
#define AP_KEEP_PLACES 24
#define AP_KEEP_BYTES  0x8000u
typedef struct { uint32_t n, bytes, at[AP_KEEP_PLACES], size[AP_KEEP_PLACES]; int full; } ApKeep;
static uint8_t ap_before[AP_KEEP_BYTES], ap_after[AP_KEEP_BYTES];

static void ap_keep(ApKeep *k, uint32_t at, uint32_t size)
{
    if (k->n == AP_KEEP_PLACES || size > AP_KEEP_BYTES - k->bytes) {
        k->full = 1;
        return;
    }
    k->at[k->n] = at;
    k->size[k->n++] = size;
    memcpy(ap_before + k->bytes, NM_B(at), size);
    k->bytes += size;
}

static void ap_keep_computer(ApKeep *k, uint32_t computer)
{
    static const uint32_t table[6] = { SC_SPEED, SC_SLOPE, SC_WHICH, SC_BRAKE_FOR, SC_BRAKE_SPEED, SC_BRAKE_WHICH };
    const uint32_t bytes = MEM32(computer + SC_KEEP) * 4u;
    int i;
    for (i = 0; i < 6; i++)
        ap_keep(k, MEM32(computer + table[i]), bytes);
}

static void ap_keep_prediction(ApKeep *k, uint32_t p)
{
    const uint32_t points = MEM32(p + AP_CAPACITY) + 2u;
    const uint32_t mine = MEM32(MEM32(p + AP_CAR) + AP_CAR_INDEX) * AP_COLLISION_STEP + AP_COLLISION;
    uint32_t i;
    ap_keep(k, p, 0x198);
    ap_keep(k, MEM32(p + AP_TIME), points * 4u);
    ap_keep(k, MEM32(p + AP_OFFSET), points * 4u);
    ap_keep(k, MEM32(p + AP_SPEED), points * 4u);
    ap_keep(k, MEM32(p + AP_DIRECTION), points * 12u);
    for (i = 0; i < AP_CARS; i++)
        if (MEM32(p + AP_OTHERS + 4 * i))
            ap_keep(k, MEM32(p + AP_OTHERS + 4 * i) + mine, 1);
    if (MEM32(p + AP_COMPUTER) && MEM32(MEM32(p + AP_COMPUTER)))
        ap_keep_computer(k, MEM32(p + AP_COMPUTER));
}

static void ap_put_back(const ApKeep *k)
{
    uint32_t i, o = 0;
    for (i = 0; i < k->n; o += k->size[i++]) {
        memcpy(ap_after + o, NM_B(k->at[i]), k->size[i]);
        memcpy(NM_B(k->at[i]), ap_before + o, k->size[i]);
    }
}

static int ap_same(const ApKeep *k)
{
    uint32_t i, o = 0;
    for (i = 0; i < k->n; o += k->size[i++])
        if (memcmp(ap_after + o, NM_B(k->at[i]), k->size[i]))
            return 0;
    return 1;
}

/* CLinePrediction_Update (0x0022FBF0, thiscall: extrapolate, dt). */
void nat_0022FBF0(void)
{
    static NmCheck check = { "CLinePrediction_Update" };
    const int mode = FZ_HOT();
    const uint32_t p = g_ecx, sp = g_esp;
    if (mode) {
        ApKeep k = { 0 };
        if (mode == 2)
            ap_keep_prediction(&k, p);
        nm_x87_enter();
        if (!k.full && CLinePrediction_Update(p, MEM32(sp + 4), NM_F(sp + 8))) {
            if (mode == 2) {
                ap_put_back(&k);
                g_ecx = p;
                sub_0022FBF0_gen();
                nm_check(&check, ap_same(&k));
                return;
            }
            g_esp = sp + 12;
            return;
        }
        g_ecx = p;
    }
    sub_0022FBF0_gen();
}

/* CPlayerContext_UpdateLinePrediction (0x00076E80, thiscall). verify compares
 * one level down, in the lifted caller. */
extern void sub_00076E80_gen(void);
void nat_00076E80(void)
{
    const uint32_t sp = g_esp;
    if (FZ_HOT() != 1) {
        sub_00076E80_gen();
        return;
    }
    CPlayerContext_UpdateLinePrediction(g_ecx, NM_F(sp + 8));
    g_esp = sp + 12;
}

/* CLinePrediction_PredictByExtrapolation (0x0022EF30, thiscall). */
extern void sub_0022EF30_gen(void);
void nat_0022EF30(void)
{
    static NmCheck check = { "CLinePrediction_PredictByExtrapolation" };
    const int mode = FZ_HOT();
    const uint32_t p = g_ecx, sp = g_esp;
    const uint8_t *const player = NM_B(MEM32(MEM32(p + AP_CAR) + AP_CAR_PLAYER));
    ApKeep k = { 0 };
    if (!mode || player[AP_PL_REMOVED] || !nm_no_nan(AP_FLT(player, AP_PL_POSITION), 6)) {
        sub_0022EF30_gen();
        return;
    }
    if (mode == 2) {
        ap_keep_prediction(&k, p);
        if (k.full) {
            sub_0022EF30_gen();
            return;
        }
    }
    nm_x87_enter();
    ap_extrapolate(NM_B(p), player);
    if (mode == 2) {
        ap_put_back(&k);
        g_ecx = p;
        sub_0022EF30_gen();
        nm_check(&check, ap_same(&k));
        return;
    }
    g_esp = sp + 4;
}

/* CLinePrediction_ClearCollisionCache (0x0022F840, thiscall). */
extern void sub_0022F840_gen(void);
void nat_0022F840(void)
{
    if (FZ_HOT() != 1) {
        sub_0022F840_gen();
        return;
    }
    ap_clear_collisions(NM_B(g_ecx));
    g_esp += 4;
}

/* CCarDynamics_GetMaxBrakeAccel (0x000DD6C0, thiscall: speed, front, rear);
 * the last two may be 0. */
extern void sub_000DD6C0_gen(void);
void nat_000DD6C0(void)
{
    static NmCheck check = { "CCarDynamics_GetMaxBrakeAccel" };
    const int mode = FZ_HOT();
    const uint32_t sp = g_esp, front = MEM32(sp + 8), rear = MEM32(sp + 12);
    float f = 0.0f, r = 0.0f;
    double v;
    if (!mode) {
        sub_000DD6C0_gen();
        return;
    }
    nm_x87_enter();
    if (!CCarDynamics_GetMaxBrakeAccel(g_ecx, NM_F(sp + 4), &f, &r, &v)) {
        sub_000DD6C0_gen();
        return;
    }
    if (mode == 2) {
        sub_000DD6C0_gen();
        nm_check(&check, !memcmp(&g_fp_stack[g_fp_top], &v, sizeof v) && (!front || !memcmp(&f, NM_F(front), 4))
                         && (!rear || !memcmp(&r, NM_F(rear), 4)));
        return;
    }
    if (front) MEM32(front) = nm_bits(&f);
    if (rear) MEM32(rear) = nm_bits(&r);
    ap_return_float(mode, &check, sub_000DD6C0_gen, v, 12);
}

/* CCarDynamics_GetMaxLateralAccel (0x000DD3A0) and CCarDynamics_
 * GetMaxAccelAtSpeed (0x000E5070), thiscall: speed. */
#define AP_CAR_LIMIT_ENTRY(va, typed)                                                       \
    void nat_##va(void)                                                                     \
    {                                                                                       \
        static NmCheck check = { #typed };                                                  \
        const int mode = FZ_HOT();                                                          \
        double v;                                                                           \
        if (mode) nm_x87_enter();                                                           \
        if (!mode || !typed(g_ecx, NM_F(g_esp + 4), &v)) {                                  \
            sub_##va##_gen();                                                               \
            return;                                                                         \
        }                                                                                   \
        ap_return_float(mode, &check, sub_##va##_gen, v, 4);                                \
    }
extern void sub_000DD3A0_gen(void);
AP_CAR_LIMIT_ENTRY(000DD3A0, CCarDynamics_GetMaxLateralAccel)
extern void sub_000E5070_gen(void);
AP_CAR_LIMIT_ENTRY(000E5070, CCarDynamics_GetMaxAccelAtSpeed)

/* CCarDynamics_GetAeroLoads (0x000DA1B0, thiscall: front, rear, speed). */
extern void sub_000DA1B0_gen(void);
void nat_000DA1B0(void)
{
    static NmCheck check = { "CCarDynamics_GetAeroLoads" };
    const int mode = FZ_HOT();
    const uint32_t front = MEM32(g_esp + 4), rear = MEM32(g_esp + 8);
    const float *speed = NM_F(g_esp + 12);
    CarLimits c;
    __m128 f, r;
    float a, b;
    if (!mode || !nm_no_nan(speed, 1)) {
        sub_000DA1B0_gen();
        return;
    }
    nm_x87_enter();
    cl_open_aero(&c, NM_F(g_ecx));
    cl_aero(&c, speed, &f, &r);
    NM_ST(&a, f);
    NM_ST(&b, r);
    if (mode == 2) {
        sub_000DA1B0_gen();
        nm_check(&check, !memcmp(&a, NM_F(front), 4) && !memcmp(&b, NM_F(rear), 4));
        return;
    }
    MEM32(front) = nm_bits(&a);
    MEM32(rear) = nm_bits(&b);
    g_esp += 16;
}

/* CSpeedComputer_GetBrakeAdjustedOptimalSpeed (0x00258A60, thiscall: unused,
 * waypoint, top speed, sideways and braking acceleration) and, for lifted
 * callers, CSpeedComputer_GetOptimalSpeed (0x002587B0, thiscall: waypoint, top
 * speed, sideways acceleration). */
extern void sub_00258A60_gen(void);
void nat_00258A60(void)
{
    static NmCheck check = { "CSpeedComputer_GetBrakeAdjustedOptimalSpeed" };
    const int mode = FZ_HOT();
    const uint32_t computer = g_ecx, sp = g_esp;
    ApKeep k = { 0 };
    double v;
    if (mode == 2)
        ap_keep_computer(&k, computer);
    if (mode) nm_x87_enter();
    if (!mode || k.full || !CSpeedComputer_GetBrakeAdjustedOptimalSpeed(computer, MEM32(sp + 8), NM_F(sp + 12),
                                                                        NM_F(sp + 16), NM_F(sp + 20), &v)) {
        g_ecx = computer;
        sub_00258A60_gen();
        return;
    }
    if (mode == 2) {
        ap_put_back(&k);
        g_ecx = computer;
        sub_00258A60_gen();
        nm_check(&check, ap_same(&k) && !memcmp(&g_fp_stack[g_fp_top], &v, sizeof v));
        return;
    }
    ap_return_float(mode, &check, sub_00258A60_gen, v, 20);
}

/* 0x002587B0 has no entry here: for lifted callers the short form of
 * recomp_manual.c, which only looks a kept speed up, is faster. */

/* Track_MaxCornerSpeed (0x0022E1A0, cdecl: direction, waypoint, slope,
 * curvature, dip, grip, bank). */
extern void sub_0022E1A0_gen(void);
void nat_0022E1A0(void)
{
    static NmCheck check = { "Track_MaxCornerSpeed" };
    const int mode = FZ_HOT();
    const uint32_t sp = g_esp, waypoint = MEM32(sp + 8), out = MEM32(sp + 28);
    float tangent[3], bank;
    double v;
    if (!mode || !nm_no_nan(NM_F(MEM32(sp + 4)), 2) || !nm_no_nan(NM_F(sp + 12), 4)) {
        sub_0022E1A0_gen();
        return;
    }
    nm_x87_enter();
    ap_track_tangent(MEM32(RL_TRACK_MATRIX), waypoint, tangent);
    *(uint32_t *)&bank = MEM32(out);
    v = ap_corner_speed(NM_F(MEM32(sp + 4)), MEM32(RL_TRACK_MATRIX), waypoint, tangent, NM_F(sp + 12), NM_F(sp + 16),
                        NM_F(sp + 20), NM_F(sp + 24), &bank);
    if (mode == 2) {
        sub_0022E1A0_gen();
        nm_check(&check, !memcmp(&g_fp_stack[g_fp_top], &v, sizeof v) && !memcmp(&bank, NM_F(out), 4));
        return;
    }
    MEM32(out) = nm_bits(&bank);
    ap_return_float(mode, &check, sub_0022E1A0_gen, v, 0);
}

/* Curve_CurvatureFrom3Points (0x0022DF30, cdecl: p0, p1, p2, dip). */
extern void sub_0022DF30_gen(void);
void nat_0022DF30(void)
{
    static NmCheck check = { "Curve_CurvatureFrom3Points" };
    const int mode = FZ_HOT();
    const uint32_t sp = g_esp, p0 = MEM32(sp + 4), p1 = MEM32(sp + 8), p2 = MEM32(sp + 12), out = MEM32(sp + 16);
    float dip;
    double v;
    if (!mode || !nm_no_nan(NM_F(p0), 3) || !nm_no_nan(NM_F(p1), 3) || !nm_no_nan(NM_F(p2), 3)) {
        sub_0022DF30_gen();
        return;
    }
    nm_x87_enter();
    v = ap_curvature(NM_F(p0), NM_F(p1), NM_F(p2), &dip);
    if (mode == 2) {
        sub_0022DF30_gen();
        nm_check(&check, !memcmp(&g_fp_stack[g_fp_top], &v, sizeof v) && !memcmp(&dip, NM_F(out), 4));
        return;
    }
    MEM32(out) = nm_bits(&dip);
    ap_return_float(mode, &check, sub_0022DF30_gen, v, 0);
}

/* TrackGeometry_GetTangent (0x001FAA60, thiscall: waypoint, out). The original
 * leaves out in eax. */
extern void sub_001FAA60_gen(void);
void nat_001FAA60(void)
{
    static NmCheck check = { "TrackGeometry_GetTangent" };
    const int mode = FZ_HOT();
    const uint32_t waypoint = MEM32(g_esp + 4), out = MEM32(g_esp + 8);
    float t[3];
    if (!mode) {
        sub_001FAA60_gen();
        return;
    }
    ap_track_tangent(g_ecx, waypoint, t);
    if (mode == 2) {
        sub_001FAA60_gen();
        nm_check(&check, !memcmp(t, NM_F(out), sizeof t));
        return;
    }
    ap_copy3(NM_U(out), (const uint32_t *)t);
    g_eax = out;
    g_esp += 12;
}

/* Track_GetCamberSine (0x0022E120, thiscall: waypoint). */
extern void sub_0022E120_gen(void);
void nat_0022E120(void)
{
    static NmCheck check = { "Track_GetCamberSine" };
    const int mode = FZ_HOT();
    if (!mode) {
        sub_0022E120_gen();
        return;
    }
    nm_x87_enter();
    ap_return_float(mode, &check, sub_0022E120_gen, ap_track_camber(g_ecx, MEM32(g_esp + 4)), 4);
}

/* CRacingLine_GetPositionInterpolated (0x00243DB0, thiscall: out, waypoint,
 * fraction): a point between two waypoints of the line. The original leaves
 * out in eax and ecx. */
extern void sub_00243DB0_gen(void);
void nat_00243DB0(void)
{
    static NmCheck check = { "CRacingLine_GetPositionInterpolated" };
    const int mode = FZ_HOT();
    const uint32_t out = MEM32(g_esp + 4), waypoint = MEM32(g_esp + 8);
    const float *const fraction = NM_F(g_esp + 12), *chi;
    RlWindow w;
    __m128 x0, y0, z0, x1, y1, z1, rest, part;
    float p[3];
    if (!mode || !nm_no_nan(fraction, 1) || !rl_open(&w, g_ecx) || waypoint >= w.lap) {
        sub_00243DB0_gen();
        return;
    }
    rl_point(&w, waypoint, &chi, &x0, &y0, &z0);
    rl_point(&w, waypoint + 1u == w.lap ? 0 : waypoint + 1u, &chi, &x1, &y1, &z1);
    part = NM_LD(fraction);
    rest = NM_SUB(NM_LD(&NM_K(NM_ONE)), part);
    NM_ST(p + 0, NM_ADD(NM_MUL(x0, rest), NM_MUL(x1, part)));
    NM_ST(p + 1, NM_ADD(NM_MUL(y0, rest), NM_MUL(y1, part)));
    NM_ST(p + 2, NM_ADD(NM_MUL(z0, rest), NM_MUL(z1, part)));
    if (mode == 2) {
        sub_00243DB0_gen();
        nm_check(&check, !memcmp(p, NM_F(out), sizeof p));
        return;
    }
    ap_copy3(NM_U(out), (const uint32_t *)p);
    g_eax = out;
    g_ecx = out;
    g_esp += 16;
}

/* CRacingLine_GetDirection (0x00243E80, thiscall: out, waypoint, unused): the
 * way to the next waypoint, of length 1. The original leaves out in eax. */
extern void sub_00243E80_gen(void);
void nat_00243E80(void)
{
    static NmCheck check = { "CRacingLine_GetDirection" };
    const int mode = FZ_HOT();
    const uint32_t out = MEM32(g_esp + 4), waypoint = MEM32(g_esp + 8);
    const float *chi;
    RlWindow w;
    __m128 x0, y0, z0, x1, y1, z1;
    float d[3], v[3], length_sq, length;
    if (!mode || !rl_open(&w, g_ecx) || waypoint >= w.lap) {
        sub_00243E80_gen();
        return;
    }
    rl_point(&w, waypoint, &chi, &x0, &y0, &z0);
    rl_point(&w, waypoint + 1u == w.lap ? 0 : waypoint + 1u, &chi, &x1, &y1, &z1);
    x1 = NM_SUB(x1, x0);
    y1 = NM_SUB(y1, y0);
    z1 = NM_SUB(z1, z0);
    NM_ST(v + 0, x1);
    NM_ST(v + 1, y1);
    NM_ST(v + 2, z1);
    x1 = ap_length_sq(x1, y1, z1);
    NM_ST(&length_sq, x1);
    NM_ST(&length, _mm_sqrt_ss(x1));
    ap_normalize3(d, v + 0, v + 1, v + 2, &length_sq, &length);
    if (mode == 2) {
        sub_00243E80_gen();
        nm_check(&check, !memcmp(d, NM_F(out), sizeof d));
        return;
    }
    ap_copy3(NM_U(out), (const uint32_t *)d);
    g_eax = out;
    g_esp += 16;
}

/* CRaceCoordinator_IsWaypointBuffered (0x00250BC0, thiscall: waypoint) and
 * CRacingLine_IsWaypointValid (0x00243D80, thiscall: waypoint), which takes any
 * number and asks it for the waypoint of the lap: al. */
static __forceinline uint32_t rl_is_buffered(uint32_t race, uint32_t waypoint)
{
    const uint8_t *const r = NM_B(race);
    const uint32_t lap = AP_AT(r, RL_RACE_LAP);
    const uint32_t k = AP_AT(r, RL_RACE_BEHIND) - AP_AT(r, RL_RACE_WAYPOINT) + lap + waypoint;
    return (int32_t)ap_wrap(k, lap) < (int32_t)AP_AT(r, RL_RACE_IN_USE);
}

extern void sub_00250BC0_gen(void);
void nat_00250BC0(void)
{
    if (FZ_HOT() != 1) {
        sub_00250BC0_gen();
        return;
    }
    g_eax = rl_is_buffered(g_ecx, MEM32(g_esp + 4));
    g_esp += 8;
}

extern void sub_00243D80_gen(void);
void nat_00243D80(void)
{
    const uint32_t line = g_ecx, waypoint = MEM32(g_esp + 4), lap = MEM32(line + RL_LAP);
    if (FZ_HOT() != 1 || waypoint >= lap) {
        sub_00243D80_gen();
        return;
    }
    g_eax = rl_is_buffered(MEM32(line + RL_RACE), waypoint);
    g_esp += 8;
}

/* CRaceCoordinator_IsLearnedLine (0x00250A50, thiscall) and
 * CRaceTableReader_IsLearned (0x00256790, thiscall): eax. */
extern void sub_00250A50_gen(void);
void nat_00250A50(void)
{
    if (FZ_HOT() != 1) {
        sub_00250A50_gen();
        return;
    }
    g_eax = (uint32_t)rl_is_learned(MEM32(g_ecx + RL_RACE_READER));
    g_esp += 4;
}

extern void sub_00256790_gen(void);
void nat_00256790(void)
{
    if (FZ_HOT() != 1) {
        sub_00256790_gen();
        return;
    }
    g_eax = (uint32_t)rl_is_learned(g_ecx);
    g_esp += 4;
}
