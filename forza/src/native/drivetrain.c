/* Engine, gearbox, brakes and steering of the physics' car. Roots, each called
 * by the car step: the inputs (once a tick), the brakes with ABS, traction and
 * stability control, the steering, and the drivetrain, which gives a substep
 * the accelerations of the engine and the four wheels.
 *
 * Layout of the file: calls that leave it, small pieces, engine, gearbox and
 * clutch, a wheel's brake and inertia, the two solvers, the brakes, the inputs,
 * the steering, the guest entries.
 *
 * Lifted still: steering from a wheel controller (0x000E3F60) and to an
 * absolute angle (0x000E4300), which no car of a race with pads uses. */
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
#include "drivetrain.h"

/* A field of an object by its byte offset: float, uint32, byte; its address. */
#define DF(p, off)  (*(float *)((uint8_t *)(p) + (off)))
#define DU(p, off)  (*(uint32_t *)((uint8_t *)(p) + (off)))
#define DB(p, off)  (*((uint8_t *)(p) + (off)))
#define DP(p, off)  ((float *)((uint8_t *)(p) + (off)))
#define P(v)        RECOMP_FP_PC(v)         /* one x87 operation of the title */

/* constants of the title used here */
#define K_BYTE        0x0048800Cu   /* 1/255 */
#define K_255         0x0048BCECu
#define K_STICK       0x0049A354u   /* 1/127 */
#define K_QUARTER_G   0x0049A358u   /* a quarter of g, in 100 N */
#define K_G           0x0049A240u
#define K_FOUR        0x00486F48u
#define K_QUARTER     0x00489588u
#define K_SIXTEENTH   0x0049A3B4u
#define K_FIFTH       0x0049A2B0u
#define K_MPH_SQUARED 0x0049A38Cu   /* (m/s in a mph) squared */
#define K_SHIFT_SLIP  0x0048C934u   /* no shift up with a driven wheel over this slip */
#define K_HELD_SHARE  0x0049A2B8u   /* 0.95 of the redline */
#define K_LAUNCH_SLIP 0x0049A268u
#define K_CLUTCH_LEAD 0x0049A298u   /* s the engine's speed is looked at ahead */
#define K_CLUTCH_GAIN 0x0049A2C0u
#define K_FRONT_SLIDE 0x0049A290u
#define K_NINE_TENTHS 0x00488658u
#define K_CLUTCH_SPAN 0x00520698u   /* speed difference that brings the clutch's full torque */

/* the title's tuning values, guest addresses */
#define G_STABILITY_MPH  0x005952B8u
#define G_TCS_MPH        0x005952BCu
#define G_TCS_RANGE      0x005952C0u
#define G_REVERSE_PAUSE  0x005952C8u
#define G_TCS_LAT_1      0x005952FCu   /* what lateral slip leaves of the slip allowed, by drive type */
#define G_TCS_LAT_0      0x00595300u
#define G_TCS_LAT_2      0x00595304u
#define G_REAR_SLIDE     0x00595324u
#define G_BRAKE_IN       0x005954F8u   /* three brake inputs and what they become */
#define G_BRAKE_OUT      0x00595504u
#define G_THROTTLE_DELAY 0x00595510u
#define G_BRAKE_DELAY    0x00595514u
#define G_HANDBRAKE_DELAY 0x00595518u

#define DT_PI  3.14159274101257324      /* the float nearest to pi */

/* ---- calls that leave this file ----------------------------------------- */

extern void sub_000E3F60(void), sub_000E4300(void), sub_000E75C0_gen(void);

#define DT_PUSH(v)  (g_esp -= 4, MEM32(g_esp) = (uint32_t)(v))

/* The two steering modes that are lifted (thiscall: out, dt; the callee pops). */
static void drivetrain_call_SteerFromWheel(uint32_t car, uint32_t out, const float *dt)
{
    DT_PUSH(nm_bits(dt));
    DT_PUSH(out);
    DT_PUSH(0);
    g_ecx = car;
    sub_000E3F60();
}

static void drivetrain_call_SteerAbsolute(uint32_t car, uint32_t out, const float *dt)
{
    DT_PUSH(nm_bits(dt));
    DT_PUSH(out);
    DT_PUSH(0);
    g_ecx = car;
    sub_000E4300();
}

/* The lifted form of the solver below, for a system it does not cover. */
static __declspec(noinline) void drivetrain_call_SolveAWD(uint32_t car, uint32_t out)
{
    DT_PUSH(0);
    DT_PUSH(out);
    DT_PUSH(0);
    g_ecx = car;
    sub_000E75C0_gen();
}

/* ---- small pieces -------------------------------------------------------- */

/* A float where movlps is not safe (just stored) or a register is wanted. */
#define dt_load(p)   NM_LD(p)
#define DT_ONE       _mm_set_ss(1.0f)

static __forceinline __m128 dt_int(int32_t v)
{
    return _mm_cvtsi32_ss(_mm_setzero_ps(), v);
}

/* A pedal's byte as 0..1. */
static __forceinline __m128 dt_pedal(uint8_t v)
{
    return NM_MUL(dt_int(v), dt_load(&NM_K(K_BYTE)));
}

/* (v[2] * w[2] + v[1] * w[1]) + v[0] * w[0]: the title's order here. */
static __forceinline __m128 dt_dot(const float *v, const float *w)
{
    __m128 a = _mm_setzero_ps(), t = a;
    NM_L(a, v + 2); a = NM_MUL(a, NM_M(w + 2));
    NM_L(t, v + 1); t = NM_MUL(t, NM_M(w + 1)); a = NM_ADD(a, t);
    NM_L(t, v + 0); t = NM_MUL(t, NM_M(w + 0)); return NM_ADD(a, t);
}

/* The car's speed along its own axis. */
static __forceinline __m128 dt_forward_speed(const float *car)
{
    return dt_dot(DP(car, DT_VELOCITY), DP(car, DT_FORWARD));
}

/* (x^2 + y^2) + z^2 */
static __forceinline __m128 dt_length2(__m128 x, __m128 y, __m128 z)
{
    return NM_ADD(NM_ADD(NM_MUL(x, x), NM_MUL(y, y)), NM_MUL(z, z));
}

static __forceinline __m128 dt_speed2(const float *car)
{
    __m128 x = _mm_setzero_ps(), y = x, z = x;
    NM_L(x, DP(car, DT_VELOCITY + 0));
    NM_L(y, DP(car, DT_VELOCITY + 4));
    NM_L(z, DP(car, DT_VELOCITY + 8));
    return dt_length2(x, y, z);
}

/* A tuning speed in mph as (m/s)^2. */
static __forceinline __m128 dt_mph2(uint32_t mph)
{
    const __m128 v = dt_load(&NM_K(mph));
    return NM_MUL(NM_MUL(v, v), NM_M(&NM_K(K_MPH_SQUARED)));
}

/* The whole part of p on the x87, for 0 <= p < 2^23, as int32 and as a number:
 * _ftol2 and floor give the same for such a p. p rounded to float can only
 * reach the next integer, never pass it, and then it is greater than p: that
 * is the one correction. */
static __forceinline int32_t dt_whole(double p, double *whole)
{
    const float f = (float)p;
    int32_t i = _mm_cvttss_si32(_mm_load_ss(&f));
    double d = (double)i;
    if (d > p) {
        i--;
        d -= 1.0;
    }
    *whole = d;
    return i;
}
#define DT_WHOLE_OK(p)  ((p) > 0.0 && (p) < 8388608.0)

/* Float_MoveToward (0x000F5920, cdecl: x, target, step): x moved to target by
 * at most step. The title adds on the x87 and its callers store a float at
 * once: one operation, the same bits as addss. */
static __forceinline __m128 dt_move_toward(__m128 x, __m128 target, __m128 step)
{
    const __m128 d = NM_SUB(target, x);
    if (_mm_comigt_ss(d, step))
        return NM_ADD(x, step);
    if (_mm_comigt_ss(NM_SUB(_mm_setzero_ps(), step), d))
        return NM_SUB(x, step);
    return target;
}

/* Float_RemapThreePoint (0x000F5A50, cdecl: x, in[3], out[3]): x through two
 * straight pieces, held at the ends. */
static __forceinline __m128 dt_remap3(__m128 x, const float *in, const float *out)
{
    const __m128 mid = dt_load(in + 1);
    __m128 lo, hi, y0, y1;
    if (_mm_comige_ss(mid, x)) {
        lo = dt_load(in + 0); hi = mid;
        y0 = dt_load(out + 0); y1 = dt_load(out + 1);
    } else {
        lo = mid; hi = dt_load(in + 2);
        y0 = dt_load(out + 1); y1 = dt_load(out + 2);
    }
    if (_mm_comigt_ss(lo, hi)) { const __m128 s = lo; lo = hi; hi = s; }
    if (_mm_comige_ss(lo, x))
        return y0;
    if (_mm_comige_ss(x, hi))
        return y1;
    x = NM_DIV(NM_SUB(x, lo), NM_SUB(hi, lo));
    return NM_ADD(NM_MUL(x, NM_SUB(y1, y0)), y0);
}

/* A curve of values at even steps read with Catmull-Rom, result on the x87:
 * Steer_EvalMaxAngleCurve (0x000DB510) and CCarDynamics_EvalBrakeCurve
 * (0x000DE510), the same code on two tables. Outside the table the next value
 * is the last step carried on. The cell comes from the position rounded to
 * float, the fraction from floor of the position itself, as in the original. */
static __declspec(noinline) double __fastcall dt_curve(const float *curve, const float *at)
{
    const float *y = DP(curve, DT_C_VALUES);
    const uint32_t last = DU(curve, DT_C_COUNT) - 1;
    const double p = P(Float_Clamp(*at, 0.0, DF(curve, DT_C_MAX)) * DF(curve, DT_C_INV_STEP));
    const float pf = (float)p;
    float t, t2, t3_15, t3_05, before, after;
    double half, v, w;
    uint32_t i, j;
    if (DT_WHOLE_OK(p)) {
        double whole;
        i = (uint32_t)_mm_cvttss_si32(_mm_load_ss(&pf));
        whole = (double)(int32_t)i;
        if (whole > p)
            whole -= 1.0;
        t = (float)P(pf - whole);
    } else {
        t = (float)P(pf - recomp_leaf_002F95E7(p));
        i = (uint32_t)recomp_leaf_002F8078(pf);
    }
    if (i >= last) i = last;
    j = i + 1;
    if (j >= last) j = last;
    if (i > 0)
        before = y[i - 1];
    else
        NM_ST(&before, NM_ADD(NM_SUB(dt_load(y + i), dt_load(y + j)), dt_load(y + i)));
    if (j < last)
        after = y[j + 1];
    else
        NM_ST(&after, NM_ADD(NM_SUB(dt_load(y + j), dt_load(y + i)), dt_load(y + j)));
    /* 0x000F5B70, cdecl: before, y[i], y[j], after, t */
    {
        const __m128 a = dt_load(&t), b = NM_MUL(a, a), c = NM_MUL(b, a);
        NM_ST(&t2, b);
        NM_ST(&t3_15, NM_MUL(c, NM_M(&NM_K(0x00486F24u))));     /* 1.5 */
        NM_ST(&t3_05, NM_MUL(c, NM_M(&NM_K(NM_HALF))));
    }
    half = P((double)t * 0.5);
    v = P((double)t2 * 2.5);
    v = P(t3_15 - v);
    v = P(v + 1.0);
    v = P(v * y[i]);
    w = P((double)t2 * 0.5);
    w = P(t3_05 - w);
    w = P(w * after);
    v = P(v + w);
    w = P((double)t2 + t2);
    w = P(w - t3_15);
    w = P(w + half);
    w = P(w * y[j]);
    v = P(v + w);
    w = P((double)t2 - t3_05);
    w = P(w - half);
    w = P(w * before);
    return P(v + w);
}

/* ---- engine -------------------------------------------------------------- */

/* Engine_EvalTorqueCurve (0x000DB600, thiscall: engine; throttle, speed): the
 * torque with the throttle closed and open at this speed, each interpolated
 * in its table, and between the two by the throttle. Result on the x87. The
 * original also clamps the fraction and the throttle and drops the results. */
static double dt_torque_curve(const float *engine, double throttle, double speed)
{
    const double at = Float_Clamp(speed, 0.0, DF(engine, ENG_MAX_SPEED));
    const double p = P(at * DF(engine, ENG_INV_STEP));
    const uint32_t most = DU(engine, ENG_COUNT) - 2;
    const float *y;
    double whole;
    uint32_t i;
    float t, closed, open;
    if (DT_WHOLE_OK(p)) {
        i = (uint32_t)dt_whole(p, &whole);
        if (i > most) {
            i = most;
            whole = (double)(int32_t)i;
        }
    } else {
        i = Uint_Clamp((uint32_t)recomp_leaf_002F8078(p), 0, most);
        whole = (double)i;
    }
    whole = P(whole * DF(engine, ENG_STEP));
    whole = P(at - whole);
    t = (float)P(whole * DF(engine, ENG_INV_STEP));
    y = engine + i;
    closed = (float)Float_Lerp(DF(y, ENG_CLOSED), DF(y, ENG_CLOSED + 4), t);
    open = (float)Float_Lerp(DF(y, ENG_OPEN), DF(y, ENG_OPEN + 4), t);
    return Float_Lerp(closed, open, throttle);
}

double Engine_EvalTorqueCurve(uint32_t engine, double throttle, double speed)
{
    return dt_torque_curve(NM_F(engine), throttle, speed);
}

/* Engine_ComputeTorque (0x000DB6E0, thiscall: car): the curve's torque, times
 * one plus what cam, ignition, nitrous, turbo and supercharger add, a fifth of
 * it without fuel, times the tuning's and the damage's scale. Result on the
 * x87. The title sums (scale - 1) of all five; a part that is not fitted adds
 * +0 to a sum that is never -0, and is left out here. */
static double dt_engine_torque(const float *car)
{
    const double speed = DF(car, DT_ENGINE_SPEED);
    float torque, throttle, scale;
    __m128 sum = _mm_setzero_ps(), v;
    NM_ST(&throttle, dt_pedal(DB(car, DT_THROTTLE)));
    torque = (float)dt_torque_curve(DP(car, DT_ENGINE), throttle, speed);
    if (torque > 0.0f) {
#define DT_ADD_SCALE()  (sum = NM_ADD(sum, NM_SUB(dt_load(&scale), NM_M(&NM_K(NM_ONE)))))
        if (DU(car, DT_IGNITION) != 0x3F800000u) {
            const double turn = Float_RangeMap(speed, 0.0, DF(car, DT_REDLINE), 0.0, 6.28318548202514648);
            const double wave = nm_fsin(turn);
            double x = P(DF(car, DT_IGNITION) - 1.0);
            x = P(x * -wave);
            scale = (float)P(x + 1.0);
            DT_ADD_SCALE();
        }
        if (DU(car, DT_CAM) != 0x3F800000u) {
            const double at_end = DF(car, DT_CAM);
            const float at_rest = (float)P(2.0 - at_end);
            scale = (float)Float_RangeMap(speed, 0.0, DF(car, DT_REDLINE), at_rest, at_end);
            DT_ADD_SCALE();
        }
        if (DU(car, DT_HAS_SUPER)) {
            const double k = DF(car, DT_SUPER_SCALE0);
            scale = (float)Float_RangeMap(DF(car, DT_SUPER_BOOST), DF(car, DT_SUPER_BOOST0), DF(car, DT_SUPER_BOOST1),
                                          1.0 > k ? k : 1.0, DF(car, DT_SUPER_SCALE1));
            DT_ADD_SCALE();
        }
        if (DU(car, DT_HAS_TURBO)) {
            scale = (float)Float_RangeMap(DF(car, DT_TURBO_BOOST), DF(car, DT_TURBO_BOOST0), DF(car, DT_TURBO_BOOST1),
                                          DF(car, DT_TURBO_SCALE0), DF(car, DT_TURBO_SCALE1));
            DT_ADD_SCALE();
        }
        if (DU(car, DT_NITROUS_ON)) {
            v = NM_DIV(dt_load(DP(car, DT_NITROUS_TIME)), NM_M(DP(car, DT_NITROUS_RISE)));
            NM_ST(&scale, v);
            scale = (float)Float_Lerp(1.0, DF(car, DT_NITROUS_SCALE), scale > 1.0f ? 1.0 : (double)scale);
            DT_ADD_SCALE();
        }
#undef DT_ADD_SCALE
        v = NM_MUL(NM_ADD(sum, NM_M(&NM_K(NM_ONE))), NM_M(&torque));
        if (DU(car, DT_SPUTTERS))
            v = NM_MUL(v, NM_M(&NM_K(K_FIFTH)));
        NM_ST(&torque, NM_MUL(v, NM_M(DP(car, DT_TORQUE_SCALE))));
    }
    return P((double)torque * DF(car, DT_ENGINE_DAMAGE_SCALE));
}

/* ---- gearbox and clutch --------------------------------------------------- */

static __forceinline const float *dt_gear(const float *car, uint32_t gear)
{
    return DP(car, DT_GEAR_TABLE + gear * GEAR_SIZE);
}

/* CCarDynamics_PickGearForSpeed (0x000DC250, thiscall: car): the lowest forward
 * gear whose shift-up speed, times 0.9, is above the car's speed; the highest
 * if none is, 0 in reverse. */
static uint32_t dt_pick_gear(const float *car)
{
    const uint32_t gears = DU(car, DT_GEARS);
    uint32_t i;
    if (!DU(car, DT_GEAR))
        return 0;
    if (gears > 1) {
        const float *w0 = NM_F(DU(car, DT_DRIVEN)), *gear = dt_gear(car, 1);
        const __m128 speed = dt_forward_speed(car), share = dt_load(&NM_K(K_NINE_TENTHS));
        const __m128 radius = dt_load(DP(w0, DT_W_RADIUS)), final = dt_load(DP(car, DT_FINAL));
        for (i = 1; i < gears; i++, gear = DP(gear, GEAR_SIZE)) {
            __m128 v = _mm_setzero_ps(), k = v;
            NM_L(v, DP(gear, GEAR_UP_SPEED)); v = NM_MUL(v, radius);
            NM_L(k, DP(gear, GEAR_RATIO)); k = NM_MUL(k, final);
            if (_mm_comigt_ss(NM_MUL(NM_DIV(v, k), share), speed))
                return i;
        }
    }
    return gears - 1;
}

uint32_t CCarDynamics_PickGearForSpeed(uint32_t car)
{
    return dt_pick_gear(NM_F(car));
}

/* CCarDynamics_GetClutchTorque (0x000DBBB0, thiscall: car; torque): what a
 * slipping clutch passes on: its capacity (at least the engine's torque and
 * 400 N m), by how far it is closed, by the difference of the speeds of engine
 * and gearbox. Result on the x87. */
static __forceinline double dt_clutch_torque(const float *car, double torque, const float *ratio)
{
    const float least = (float)P(fabs(torque) + 4.0);
    const double most = DF(car, DT_CLUTCH_MAX), span = NM_K(K_CLUTCH_SPAN);
    float gearbox, slip, capacity;
    __m128 v;
    NM_ST(&gearbox, NM_MUL(dt_load(ratio), NM_M(DP(car, DT_DRIVE_SPEED))));
    v = NM_SUB(dt_load(DP(car, DT_ENGINE_SPEED)), NM_M(&gearbox));
    NM_ST(&slip, v);
    capacity = (float)P(P(1.0 - DF(car, DT_CLUTCH)) * (least > most ? (double)least : most));
    return P(Float_RangeMap(slip, -span, span, -1.0, 1.0) * capacity);
}

/* A launch (0x000E46B0, drive state 1): the clutch follows the difference
 * between the engine's speed and the one wanted, which rises with the throttle
 * and moves over the first 1.5 s from the launch speeds to a little above
 * them. When the wheels are fast enough for that without slip, the launch is
 * over: the gear is chosen and the clutch closes. */
static __declspec(noinline) double dt_launch_clutch(float *car)
{
    const uint32_t n = DU(car, DT_DRIVE_TYPE) == 2 ? 4 : 2;
    const double speed0 = DF(car, DT_LAUNCH_SPEED0), speed1 = DF(car, DT_LAUNCH_SPEED1);
    const double since = DF(car, DT_SINCE_LAUNCH);
    const __m128 share = dt_load(n == 4 ? &NM_K(K_QUARTER) : &NM_K(NM_HALF));   /* 1 / n */
    __m128 v, inv, zero = _mm_setzero_ps();
    float shaft, slip, throttle, wanted, low, high, low1, high1;
    double sum = 0.0, target;
    uint32_t i, gear;
    if (!_mm_comigt_ss(dt_load(DP(car, DT_CLUTCH)), zero))
        return 0.0;
    v = zero;
    for (i = 0; i < n; i++) {
        const float *w = NM_F(DU(car, DT_DRIVEN + 4 * i));
        sum = P(sum + fabs(DF(w, DT_W_SLIP_LONG)));
        v = NM_ADD(v, NM_M(DP(w, DT_W_SPEED)));
    }
    slip = (float)sum;
    NM_ST(&slip, NM_MUL(dt_load(&slip), share));
    v = NM_MUL(v, share);
    gear = DU(car, DT_GEAR);
    if (DU(car, DT_AUTOMATIC) == 1 && gear > 1)
        gear = 1;
    NM_ST(&shaft, NM_MUL(NM_MUL(dt_load(dt_gear(car, gear)), NM_M(DP(car, DT_FINAL))), v));

    low = (float)Float_Lerp(speed0, speed1, 0.2f);
    low1 = (float)Float_Lerp(speed0, speed1, 0.01f);
    if (DU(car, DT_NO_AIDS)) {
        float most;
        NM_ST(&most, NM_MUL(dt_load(DP(car, DT_REDLINE)), NM_M(&NM_K(K_HELD_SHARE))));
        high = high1 = (float)Float_Clamp(DF(car, DT_LAUNCH_HELD_SPEED), speed1, most);
    } else {
        high = (float)Float_Lerp(speed1, DF(car, DT_REDLINE), 0.2f);
        high1 = (float)Float_Lerp(speed0, speed1, 0.3f);
    }
    low = (float)Float_RangeMap(since, 0.0, 1.5, low, low1);
    high = (float)Float_RangeMap(since, 0.0, 1.5, high, high1);
    NM_ST(&throttle, dt_pedal(DB(car, DT_THROTTLE)));
    target = Float_Lerp(low, high, throttle);
    wanted = (float)target;
    if (shaft > target && NM_K(K_LAUNCH_SLIP) > slip) {
        if (DU(car, DT_AUTOMATIC) == 1) {
            gear = dt_pick_gear(car);
            DU(car, DT_GEAR_NEXT) = gear;
            DU(car, DT_GEAR) = gear;
        }
        DU(car, DT_SINCE_LAUNCH) = 0;
        DU(car, DT_DRIVE_STATE) = DT_CLUTCH_OUT;
        return 0.0 - DF(car, DT_CLUTCH_OUT_RATE);
    }
    inv = NM_DIV(DT_ONE, NM_M(DP(car, DT_REDLINE)));
    v = NM_ADD(NM_MUL(dt_load(DP(car, DT_ENGINE_ACCEL)), NM_M(&NM_K(K_CLUTCH_LEAD))), NM_M(DP(car, DT_ENGINE_SPEED)));
    v = NM_SUB(NM_MUL(inv, NM_M(&wanted)), NM_MUL(v, inv));
    NM_ST(&wanted, NM_MUL(v, NM_M(&NM_K(K_CLUTCH_GAIN))));
    return wanted;
}

/* CCarDynamics_GetClutchRate (0x000E46B0, thiscall: car): how fast the clutch
 * opens (+) or closes, 1/s, by the drive state. Result on the x87. */
static __forceinline double dt_clutch_rate(float *car)
{
    switch (DU(car, DT_DRIVE_STATE)) {
    case DT_LAUNCH:     return dt_launch_clutch(car);
    case DT_CLUTCH_IN:  return DF(car, DT_CLUTCH_IN_RATE);
    case DT_CLUTCH_OUT: return -(double)DF(car, DT_CLUTCH_OUT_RATE);
    default:            return 0.0;
    }
}

/* ---- a wheel's brake and inertia ------------------------------------------ */

/* What is the same for a car's wheels in one substep, computed at the first
 * wheel that asks. */
typedef struct {
    float *car;
    double weight;          /* mass * a quarter of g */
    double by_speed;        /* the brake curve at the car's speed */
    int have_speed;
    uint32_t input;         /* the brake that `shaped` belongs to */
    float shaped;
    int have_shaped;
} DtBrakes;

static __forceinline void dt_brakes_start(DtBrakes *b, float *car)
{
    b->car = car;
    b->weight = P((double)DF(car, DT_MASS) * NM_K(K_QUARTER_G));
    b->have_speed = b->have_shaped = 0;
}

/* CCarDynamics_GetWheelBrakeTorque (0x000E4580, thiscall: car; wheel), result
 * on the x87: brake * largest coefficient * damage, shaped by the car's speed
 * and the input for cars that are not simplified, plus the handbrake; times
 * the wheel's share of the weight and its radius; against the turning, and
 * less as the wheel comes to a stand (from 1 at -pi to -1 at pi rad/s). */
static __declspec(noinline) double __fastcall dt_brake_torque(DtBrakes *b, float *w)
{
    const float *car = b->car;
    const int simplified = DU(car, DT_SIMPLIFIED) != 0;
    __m128 v = _mm_setzero_ps();
    double d;
    float x;
    NM_L(v, DP(w, DT_W_BRAKE_MAX)); v = NM_MUL(v, NM_M(DP(w, DT_W_BRAKE_DAMAGE)));
    v = NM_MUL(v, NM_M(DP(w, DT_W_BRAKE)));
    NM_ST(&x, v);
    if (!simplified && _mm_comigt_ss(v, _mm_setzero_ps())) {
        const uint32_t input = DU(w, DT_W_BRAKE);
        if (!b->have_speed) {
            float speed;
            NM_ST(&speed, dt_forward_speed(car));
            b->by_speed = dt_curve(DP(car, DT_BRAKE_CURVE), &speed);
            b->have_speed = 1;
        }
        if (!b->have_shaped || b->input != input) {
            NM_ST(&b->shaped, dt_remap3(dt_load(DP(w, DT_W_BRAKE)), &NM_K(G_BRAKE_IN), &NM_K(G_BRAKE_OUT)));
            b->input = input;
            b->have_shaped = 1;
        }
        x = (float)P(b->by_speed * x);
        x = (float)P((double)b->shaped * x);
    }
    if (DB(car, DT_FLAGS) & DT_F_HANDBRAKE) {
        v = dt_load(DP(w, DT_W_HANDBRAKE_MAX));
        if (!simplified)                    /* a simplified car's is on or off: times 1 */
            v = NM_MUL(v, NM_M(DP(car, DT_HANDBRAKE_NOW)));
        NM_ST(&x, NM_ADD(v, NM_M(&x)));
    }
    DF(w, DT_W_BRAKE_COEFF) = x;
    d = P(b->weight * DF(w, DT_W_RADIUS));
    x = (float)P(d * x);
    return P(Float_RangeMap(DF(w, DT_W_SPEED), -DT_PI, DT_PI, 1.0, -1.0) * x);
}

/* Brake torque less what the road's force takes: the torque on a wheel apart
 * from the engine and the differentials. */
static __forceinline double dt_wheel_torque(DtBrakes *b, float *w)
{
    const double brake = dt_brake_torque(b, w);
    return P(brake - P((double)DF(w, DT_W_RADIUS) * DF(w, DT_W_FORCE_LONG)));
}

/* CCarDynamics_GetSlowSlipInertiaScale (0x000DE920, thiscall: wheel), result
 * on the x87: 2 while the contact slides slowly, down to 1 at 15 m/s across or
 * 25 along. At 1 the second map gives 1 for every speed. */
static __forceinline double dt_slow_slip_scale(const float *w)
{
    const float scale = (float)Float_RangeMap(fabs(DF(w, DT_W_SLIDE_LAT)), 10.0, 15.0, 2.0, 1.0);
    if (scale == 1.0f)
        return 1.0;
    return Float_RangeMap(fabs(DF(w, DT_W_SLIDE_LONG)), 20.0, 25.0, scale, 1.0);
}

/* A wheel's inertia with its tyre's, times that scale and the car's. */
static __declspec(noinline) double __fastcall dt_wheel_inertia(const float *w, const float *scale)
{
    const float *tyre = NM_F(DU(w, DT_W_TYRE));
    const double inertia = P((double)DF(tyre, DT_TYRE_INERTIA) + DF(w, DT_W_INERTIA));
    return P(P(dt_slow_slip_scale(w) * inertia) * *scale);
}

/* ---- the drivetrain ------------------------------------------------------- */

typedef struct {
    float *car;
    float *w[4];            /* the driven wheels first */
    DtBrakes brakes;
    int slips;              /* the clutch: the engine turns by itself */
    float inertia[4];
    float gear;             /* the gear's ratio */
    float scale;            /* DT_INERTIA_SCALE */
    float shaft, x0;        /* 2WD: here, not in locals, or they are kept in 16 bytes across the calls */
    float torque;           /* the engine's, less what traction control cuts */
    float clutch;           /* what a slipping clutch passes on */
} DtSolve;

/* The part the two solvers share: inertias of the wheels (twice as large at a
 * stand as from 20 m/s on) and the engine's torque. */
static void dt_solve_begin(DtSolve *s, float *car)
{
    float speed2, scale, torque;
    int k;
    s->car = car;
    s->slips = DU(car, DT_CLUTCH_SLIPS) != 0;
    s->gear = DF(dt_gear(car, DU(car, DT_GEAR)), GEAR_RATIO);
    s->scale = DF(car, DT_INERTIA_SCALE);
    NM_ST(&speed2, dt_speed2(car));
    scale = (float)P(Float_RangeMap(speed2, 0.0, 400.0, 2.0, 1.0) * s->scale);
    for (k = 0; k < 4; k++) {
        s->w[k] = NM_F(DU(car, DT_DRIVEN + 4 * k));
        s->inertia[k] = (float)dt_wheel_inertia(s->w[k], &scale);
    }
    torque = (float)dt_engine_torque(car);
    s->torque = (float)Float_Lerp(torque, 0.0, DF(car, DT_THROTTLE_CUT));
    dt_brakes_start(&s->brakes, car);
}

/* x as a share of the largest: x * at[0], or 0 - x * at[2] for x < 0; in [-1, 1]. */
static __forceinline void dt_store_share(float *out, __m128 x, const float *at)
{
    __m128 v;
    if (_mm_comige_ss(x, _mm_setzero_ps()))
        v = NM_MUL(x, NM_M(at));
    else
        v = NM_SUB(_mm_setzero_ps(), NM_MUL(x, NM_M(at + 2)));
    NM_ST(out, Float_ClampAbs(v, DT_ONE));
}

/* The end of both: the derivatives, and torque and power for the gauges.
 * accel: the wheels' accelerations; turned: the engine's as the wheels turn it,
 * not used while the clutch slips. */
static void dt_solve_end(const DtSolve *s, float *out, const float *accel, const float *turned)
{
    float *car = s->car;
    const float *wheels = DP(car, DT_WHEELS);
    __m128 v, engine;
    float engine_accel;
    int k;
    if (s->slips) {
        v = NM_SUB(dt_load(&s->torque), NM_M(&s->clutch));
        NM_ST(&engine_accel, NM_DIV(v, NM_M(DP(car, DT_ENGINE_INERTIA))));
    } else {
        engine_accel = *turned;
    }
    for (k = 0; k < 4; k++) {
        const int32_t index = (int32_t)((const uint8_t *)s->w[k] - (const uint8_t *)wheels) / DT_W_SIZE;
        DU(out, DT_D_WHEEL_ACCEL + index * DT_D_WHEEL_SIZE) = nm_bits(accel + k);
    }
    DF(out, DT_D_ENGINE_ACCEL) = engine_accel;
    DF(out, DT_D_CLUTCH_RATE) = (float)dt_clutch_rate(car);
    engine = dt_load(&s->torque);
    NM_ST(DP(car, DT_TORQUE), engine);
    dt_store_share(DP(car, DT_TORQUE_SHOWN), engine, DP(car, DT_TORQUE_SHARE));
    v = NM_MUL(dt_load(DP(car, DT_ENGINE_SPEED)), engine);
    NM_ST(DP(car, DT_POWER), v);
    dt_store_share(DP(car, DT_POWER_SHOWN), v, DP(car, DT_POWER_SHARE));
    v = NM_MUL(dt_load(&engine_accel), NM_M(DP(car, DT_ENGINE_INERTIA)));
    NM_ST(DP(car, DT_TORQUE_OUT), NM_SUB(engine, v));
}

/* The locking torque of a limited-slip differential for the torque that goes
 * through it and the difference of speeds of its two sides: positive when the
 * first side is the faster. Result on the x87. */
static __forceinline double dt_differential(const float *diff, double load, double difference)
{
    const float most = (float)Float_RangeMap(load, 0.0, DF(diff, DT_DIFF_LOAD), DF(diff, DT_DIFF_LOCK0), DF(diff, DT_DIFF_LOCK1));
    const double range = DF(diff, DT_DIFF_RANGE);
    return Float_RangeMap(difference, P(0.0 - range), range, -(double)most, most);
}

static __forceinline float dt_speed_difference(const float *a, const float *b)
{
    return (float)P((double)DF(a, DT_W_SPEED) - DF(b, DT_W_SPEED));
}

/* CCarDynamics_SolveDrivetrain2WD (0x000E6FD0, thiscall: car; derivatives,
 * time step). The two driven wheels hang on one shaft of inertia J, each with
 * half of it:   (I + J/4) a + J/4 b = torque   for either wheel. */
void CCarDynamics_SolveDrivetrain2WD(uint32_t car_va, uint32_t out)
{
    DtSolve s;
    float *car = NM_F(car_va);
    const float *diff;
    float accel[4], drive, half, lock, x1, turned;
    __m128 j, v, a, b, i0, i1, four, n0, n1, den;

    dt_solve_begin(&s, car);
    diff = NM_F(DU(car, DT_DIFF_DRIVEN));
    v = dt_load(&s.scale);
    a = NM_MUL(dt_load(DP(car, DT_INERTIA_ENGINE)), v);
    b = NM_MUL(dt_load(DP(car, DT_INERTIA_SHAFT)), v);
    v = dt_load(diff);                                  /* DT_DIFF_RATIO */
    if (!s.slips) {
        const __m128 gear = dt_load(&s.gear);
        j = NM_MUL(NM_MUL(dt_load(DP(car, DT_ENGINE_INERTIA)), gear), gear);
        a = NM_ADD(j, a);
        n0 = NM_MUL(NM_MUL(gear, NM_M(&s.torque)), NM_M(DP(car, DT_EFFICIENCY)));
        NM_ST(&drive, NM_MUL(n0, v));
        NM_ST(&s.shaft, NM_MUL(NM_MUL(NM_ADD(a, b), v), v));
    } else {
        double t;
        NM_ST(&s.shaft, NM_MUL(NM_MUL(NM_ADD(a, b), v), v));
        t = dt_clutch_torque(car, s.torque, &s.gear);
        s.clutch = (float)t;
        t = P(t * s.gear);
        t = P(t * DF(car, DT_EFFICIENCY));
        drive = (float)P(t * DF(diff, DT_DIFF_RATIO));
    }
    lock = (float)dt_differential(diff, drive, dt_speed_difference(s.w[0], s.w[1]));
    half = (float)P(drive * 0.5);                       /* exact: also what mulss gives */
    s.x0 = (float)dt_wheel_torque(&s.brakes, s.w[0]);
    v = NM_SUB(NM_ADD(dt_load(&s.x0), NM_M(&half)), NM_M(&lock));
    NM_ST(&s.x0, v);
    x1 = (float)P(P(dt_wheel_torque(&s.brakes, s.w[1]) + half) + lock);

    i0 = dt_load(&s.inertia[0]);
    i1 = dt_load(&s.inertia[1]);
    j = dt_load(&s.shaft);
    four = dt_load(&NM_K(K_FOUR));
    den = NM_ADD(NM_MUL(NM_ADD(i1, i0), j), NM_MUL(NM_MUL(i1, i0), four));
    a = dt_load(&s.x0);
    b = dt_load(&x1);
    n0 = NM_MUL(NM_MUL(a, i1), four);
    n1 = NM_MUL(NM_MUL(b, i0), four);
    a = NM_MUL(a, j);
    b = NM_MUL(b, j);
    v = NM_DIV(NM_ADD(n0, NM_SUB(a, b)), den);
    NM_ST(&accel[0], v);
    a = NM_DIV(NM_ADD(n1, NM_SUB(b, a)), den);
    NM_ST(&accel[1], a);
    accel[2] = (float)P(dt_wheel_torque(&s.brakes, s.w[2]) / s.inertia[2]);
    accel[3] = (float)P(dt_wheel_torque(&s.brakes, s.w[3]) / s.inertia[3]);

    v = NM_MUL(NM_ADD(dt_load(&accel[1]), NM_M(&accel[0])), NM_M(diff));
    v = NM_MUL(NM_MUL(v, NM_M(&NM_K(NM_HALF))), NM_M(&s.gear));
    NM_ST(&turned, v);
    dt_solve_end(&s, NM_F(out), accel, &turned);
}

/* The solution of M a = v by the inverse of M, for
 *
 *     | A+i0  A     C     C    |      The title inverts any 4 x 4 matrix
 *     | A     A+i1  C     C    |      (0x0026E075: eight minors of the left
 * M = | C     C     B+i2  B    |      half, eight of the right, on the x87)
 *     | C     C     B     B+i3 |      and multiplies v by it (0x000F5FF0).
 *
 * The matrix is symmetric in blocks, so half of those minors are equal, two
 * are C * C - C * C = +0, and products with them drop out of the sums: x - 0
 * and x + 0 are x for x that is not 0, which is asked below. What is left are
 * the title's operations in its order, up to the sides of a product and to
 * (-x) + y written y - x. Returns 0, nothing written, for a matrix that this
 * does not hold for. */
static int dt_solve4(float *out, const float *v, double a0, double a1, double b2, double b3, double a, double b, double c)
{
    float u, w, q, gf, r, adj[4][4], n[4];
    double g, h, k, x, uc, wc, qb, hc, gc, ka, det;
    int i;
    q = (float)P(P(a1 * a0) - P(a * a));                    /* rows 0 and 1, columns 0 and 1 */
    x = P(c * a0);
    det = P(c * a);
    u = (float)P(x - det);                                  /* rows 2 or 3 and 0 */
    w = (float)P(det - P(c * a1));                          /* rows 2 or 3 and 1 */
    x = P(c * b);
    g = P(x - P(b2 * c));                                   /* the right half: rows 0 or 1 and 2 */
    gf = (float)g;
    h = P(P(c * b3) - x);                                   /* rows 0 or 1 and 3 */
    k = P(P(b2 * b3) - P(b * b));                           /* rows 2 and 3 */
    if (u == 0.0f || w == 0.0f || q == 0.0f || gf == 0.0f || h == 0.0 || k == 0.0)
        return 0;
    uc = P(c * u);
    wc = P(c * w);
    qb = P(b * q);
    adj[3][3] = (float)P(P(wc - uc) + P(b2 * q));
    adj[2][3] = adj[3][2] = (float)P(P(uc - qb) - wc);
    adj[2][2] = (float)P(P(wc - uc) + P(q * b3));
    x = P(b * u);
    adj[3][1] = (float)P(x - P(b2 * u));
    adj[2][1] = (float)P(x - P(u * b3));
    x = P(b * w);
    adj[3][0] = (float)P(P(b2 * w) - x);
    adj[2][0] = (float)P(P(w * b3) - x);
    hc = P(h * c);
    gc = P(g * c);
    x = P(gf * c);                                          /* the title has this one rounded in places */
    ka = P(k * a);
    adj[0][3] = (float)P(P(gf * a1) - P(g * a));
    adj[0][2] = (float)P(P(h * a) - P(h * a1));
    adj[0][1] = (float)P(P(hc - x) - ka);
    adj[0][0] = (float)P(P(P(k * a1) - hc) + gc);
    adj[1][3] = (float)P(P(g * a0) - P(gf * a));
    adj[1][2] = (float)P(P(h * a) - P(h * a0));
    adj[1][1] = (float)P(P(P(a0 * k) - hc) + x);
    adj[1][0] = (float)P(P(hc - gc) - ka);
    det = P(P(adj[0][3] * c) + P(adj[0][2] * c));
    det = P(det + P(adj[0][1] * a));
    det = P(det + P(adj[0][0] * a0));
    r = (float)P(1.0 / det);
    if ((nm_bits(&r) & 0x7F800000u) == 0x7F800000u)
        return 0;
    for (i = 0; i < 4; i++) {
        __m128 s = _mm_setzero_ps(), t;
        n[0] = (float)P((double)adj[i][0] * r);
        n[1] = (float)P((double)adj[i][1] * r);
        n[2] = (float)P((double)adj[i][2] * r);
        n[3] = (float)P((double)adj[i][3] * r);
        s = NM_MUL(dt_load(v + 0), NM_M(&n[0]));
        t = NM_MUL(dt_load(v + 1), NM_M(&n[1])); s = NM_ADD(s, t);
        t = NM_MUL(dt_load(v + 2), NM_M(&n[2])); s = NM_ADD(s, t);
        t = NM_MUL(dt_load(v + 3), NM_M(&n[3])); s = NM_ADD(s, t);
        NM_ST(out + i, s);
    }
    return 1;
}

/* CCarDynamics_SolveDrivetrainAWD (0x000E75C0, thiscall: car; derivatives,
 * time step): the same with a differential on each axle and one between them,
 * four equations. Until dt_solve4 has answered only the wheels' brake
 * coefficients are written, which the lifted form computes afresh. */
void CCarDynamics_SolveDrivetrainAWD(uint32_t car_va, uint32_t out)
{
    DtSolve s;
    float *car = NM_F(car_va);
    const float *front = DP(car, DT_DIFF_FRONT), *rear = DP(car, DT_DIFF_REAR), *centre = DP(car, DT_DIFF_CENTRE);
    float drive, load, lock, half, a, b, c, m[4], v[4], x[4], accel[4], turned;
    __m128 e, i, gf, gr, k, t, d, sum;
    double y;

    dt_solve_begin(&s, car);
    t = dt_load(&s.scale);
    e = NM_MUL(dt_load(DP(car, DT_INERTIA_ENGINE)), t);
    i = NM_MUL(dt_load(DP(car, DT_INERTIA_SHAFT)), t);      /* the same for either axle */
    if (!s.slips) {
        const __m128 gear = dt_load(&s.gear);
        e = NM_ADD(NM_MUL(NM_MUL(dt_load(DP(car, DT_ENGINE_INERTIA)), gear), gear), e);
        NM_ST(&drive, NM_MUL(NM_MUL(dt_load(DP(car, DT_EFFICIENCY)), NM_M(&s.torque)), gear));
    }
    gf = dt_load(front);                                    /* DT_DIFF_RATIO */
    gr = dt_load(rear);
    t = NM_MUL(e, dt_load(&NM_K(K_SIXTEENTH)));
    k = NM_ADD(NM_MUL(i, dt_load(&NM_K(K_QUARTER))), t);
    NM_ST(&c, NM_MUL(NM_MUL(NM_MUL(e, gr), gf), dt_load(&NM_K(K_SIXTEENTH))));
    d = NM_MUL(NM_MUL(k, gf), gf);
    NM_ST(&a, d);
    NM_ST(&m[0], NM_ADD(d, NM_M(&s.inertia[0])));
    NM_ST(&m[1], NM_ADD(d, NM_M(&s.inertia[1])));
    d = NM_MUL(NM_MUL(k, gr), gr);
    NM_ST(&b, d);
    NM_ST(&m[2], NM_ADD(d, NM_M(&s.inertia[2])));
    NM_ST(&m[3], NM_ADD(d, NM_M(&s.inertia[3])));
    if (s.slips) {
        y = dt_clutch_torque(car, s.torque, &s.gear);
        s.clutch = (float)y;
        drive = (float)P(P(y * DF(car, DT_EFFICIENCY)) * s.gear);
    }
    load = (float)P((double)drive * DF(car, DT_FINAL));

    lock = (float)dt_differential(front, load, dt_speed_difference(s.w[0], s.w[1]));
    x[0] = (float)P(dt_wheel_torque(&s.brakes, s.w[0]) - lock);
    x[1] = (float)P(dt_wheel_torque(&s.brakes, s.w[1]) + lock);
    lock = (float)dt_differential(rear, load, dt_speed_difference(s.w[2], s.w[3]));
    x[2] = (float)P(dt_wheel_torque(&s.brakes, s.w[2]) - lock);
    x[3] = (float)P(dt_wheel_torque(&s.brakes, s.w[3]) + lock);

    /* the centre: the front axle's speed as the rear one's at the same road speed */
    t = NM_MUL(NM_ADD(dt_load(DP(s.w[1], DT_W_SPEED)), NM_M(DP(s.w[0], DT_W_SPEED))), dt_load(&NM_K(NM_HALF)));
    d = NM_MUL(NM_ADD(dt_load(DP(s.w[3], DT_W_SPEED)), NM_M(DP(s.w[2], DT_W_SPEED))), dt_load(&NM_K(NM_HALF)));
    sum = NM_MUL(dt_load(DP(s.w[2], DT_W_INV_RADIUS)), NM_M(DP(s.w[0], DT_W_RADIUS)));
    NM_ST(&lock, NM_SUB(NM_MUL(sum, t), d));
    y = dt_differential(centre, load, lock);
    y = P(y + y);
    lock = (float)y;
    half = (float)P(lock * 0.5);                            /* exact: also what mulss gives */
    d = dt_load(&half);
    t = dt_load(&drive);
    sum = NM_MUL(NM_MUL(t, dt_load(front)), dt_load(&NM_K(K_QUARTER)));
    sum = NM_SUB(sum, d);                                   /* the title adds -half */
    NM_ST(&v[0], NM_ADD(sum, NM_M(&x[0])));
    NM_ST(&v[1], NM_ADD(sum, NM_M(&x[1])));
    sum = NM_MUL(NM_MUL(t, dt_load(rear)), dt_load(&NM_K(K_QUARTER)));
    sum = NM_ADD(sum, d);
    NM_ST(&v[2], NM_ADD(sum, NM_M(&x[2])));
    NM_ST(&v[3], NM_ADD(sum, NM_M(&x[3])));
    if (!dt_solve4(accel, v, m[0], m[1], m[2], m[3], a, b, c)) {
        drivetrain_call_SolveAWD(car_va, out);
        nm_x87_enter();
        return;
    }
    t = NM_MUL(NM_ADD(dt_load(&accel[3]), NM_M(&accel[2])), dt_load(rear));
    d = NM_MUL(NM_ADD(dt_load(&accel[1]), NM_M(&accel[0])), dt_load(front));
    t = NM_MUL(t, dt_load(&NM_K(NM_HALF)));
    d = NM_MUL(d, dt_load(&NM_K(NM_HALF)));
    t = NM_MUL(NM_ADD(t, d), dt_load(&NM_K(NM_HALF)));
    NM_ST(&turned, NM_MUL(t, NM_M(&s.gear)));
    dt_solve_end(&s, NM_F(out), accel, &turned);
}

/* ---- brakes, ABS, stability, traction ------------------------------------- */

#define DT_WHEEL(car, k)  DP(car, DT_WHEELS + (k) * DT_W_SIZE)

/* CCarDynamics_UpdateStability (0x000E5DD0, thiscall: car): above a speed,
 * going forward, with the rear wheels sliding sideways, brakes the outer
 * wheels and lets go of the inner ones (CCarDynamics_ApplyStabilityBrakes,
 * 0x000E13D0, which it alone calls, always with 0 as its first argument). The
 * share is 0..1 as Float_RangeMap gives it: that function's clamp does nothing. */
static void dt_stability(float *car, __m128 speed2)
{
    double limit0, limit1, slide;
    float mean, share;
    __m128 add, sub;
    float *more0, *more1, *less0, *less1;
    DU(car, DT_STABILITY_ACTS) = 0;
    if (!DU(car, DT_STABILITY_ON) || _mm_comigt_ss(dt_mph2(G_STABILITY_MPH), speed2)
        || _mm_comigt_ss(_mm_setzero_ps(), dt_forward_speed(car)))
        return;
    if (DU(car, DT_SIMPLIFIED)) {
        limit0 = 1.0;
        limit1 = 2.0;
    } else {
        limit0 = DF(car, DT_STABILITY_SLIP0);
        limit1 = DF(car, DT_STABILITY_SLIP1);
    }
    slide = P((double)DF(DT_WHEEL(car, 3), DT_W_SLIP_LAT) + DF(DT_WHEEL(car, 2), DT_W_SLIP_LAT));
    slide = P(slide * 0.5);
    mean = (float)slide;
    slide = fabs(slide);
    if (limit0 > slide)
        return;
    share = (float)Float_RangeMap((float)slide, limit0, limit1, 0.0, 1.0);
    if (mean > 0.0f) {
        more0 = DT_WHEEL(car, 0); more1 = DT_WHEEL(car, 3);
        less0 = DT_WHEEL(car, 1); less1 = DT_WHEEL(car, 2);
    } else {
        more0 = DT_WHEEL(car, 1); more1 = DT_WHEEL(car, 2);
        less0 = DT_WHEEL(car, 0); less1 = DT_WHEEL(car, 3);
    }
    add = dt_load(&share);
    sub = NM_MUL(add, NM_M(&NM_K(NM_HALF)));
    /* 1 > x ? x : 1 and x > 0 ? x : 0 are minss and maxss with x first */
    NM_ST(DP(more0, DT_W_BRAKE), _mm_min_ss(NM_ADD(dt_load(DP(more0, DT_W_BRAKE)), add), DT_ONE));
    NM_ST(DP(more1, DT_W_BRAKE), _mm_min_ss(NM_ADD(dt_load(DP(more1, DT_W_BRAKE)), add), DT_ONE));
    NM_ST(DP(less0, DT_W_BRAKE), _mm_max_ss(NM_SUB(dt_load(DP(less0, DT_W_BRAKE)), sub), _mm_setzero_ps()));
    NM_ST(DP(less1, DT_W_BRAKE), _mm_max_ss(NM_SUB(dt_load(DP(less1, DT_W_BRAKE)), sub), _mm_setzero_ps()));
    DU(car, DT_STABILITY_ACTS) = 1;
}

/* The ABS (in 0x000E8450): a wheel that slips against its turning over the
 * release slip gets no brake for a time; one in the air gets what stops it
 * within its own inertia. */
static void dt_abs(float *car)
{
    float limit[2];                         /* front, rear */
    const __m128 zero = _mm_setzero_ps(), hold = dt_load(DP(car, DT_ABS_TIME));
    uint32_t acts = 0;
    int k;
    if (DU(car, DT_SIMPLIFIED)) {
        limit[0] = limit[1] = DF(car, DT_ABS_SLIP);
    } else {
        const float stick = (float)P(fabs((double)(int8_t)DB(car, DT_STICK)) * NM_K(K_STICK));
        limit[0] = (float)Float_Lerp(DF(car, DT_ABS_FRONT0), DF(car, DT_ABS_FRONT1), stick);
        limit[1] = (float)Float_Lerp(DF(car, DT_ABS_REAR0), DF(car, DT_ABS_REAR1), stick);
    }
    for (k = 0; k < 4; k++) {
        float *w = DT_WHEEL(car, k);
        __m128 brake, slip, speed, most;
        if (_mm_comigt_ss(hold, dt_load(DP(w, DT_W_ABS_AGE)))) {
            NM_ST(DP(w, DT_W_BRAKE), zero);
            acts = 1;
            continue;
        }
        brake = dt_load(DP(w, DT_W_BRAKE));
        if (!_mm_comigt_ss(brake, zero))
            continue;
        most = dt_load(&limit[k >> 1]);
        slip = dt_load(DP(w, DT_W_SLIP_LONG));
        speed = dt_load(DP(w, DT_W_SPEED));
        if ((_mm_comigt_ss(slip, most) && _mm_comige_ss(zero, speed))
            || (_mm_comigt_ss(NM_SUB(zero, most), slip) && _mm_comige_ss(speed, zero))) {
            NM_ST(DP(w, DT_W_BRAKE), zero);
        } else {
            const float *tyre;
            float stop, full, x;
            __m128 v;
            if (DB(w, DT_W_ON_GROUND))
                continue;
            tyre = NM_F(DU(w, DT_W_TYRE));
            stop = (float)P(P((double)DF(tyre, DT_TYRE_INERTIA) + DF(w, DT_W_INERTIA)) * NM_K(K_G));
            v = NM_MUL(dt_load(DP(car, DT_MASS)), NM_M(&NM_K(K_QUARTER_G)));
            speed = dt_load(DP(w, DT_W_RADIUS));
            slip = NM_MUL(NM_MUL(dt_load(DP(w, DT_W_BRAKE_MAX)), speed), speed);
            NM_ST(&full, NM_MUL(slip, v));
            x = (float)P(stop / (9.99999974737875164e-05 > full ? 9.99999974737875164e-05 : (double)full));
            v = dt_load(&x);
            v = _mm_comigt_ss(brake, v) ? v : brake;
            if (_mm_comigt_ss(zero, v)) v = zero;
            else if (_mm_comigt_ss(v, DT_ONE)) v = DT_ONE;
            NM_ST(DP(w, DT_W_BRAKE), v);
        }
        NM_ST(DP(w, DT_W_ABS_AGE), zero);
        acts = 1;
    }
    if (acts)
        DU(car, DT_ABS_ACTS) = 1;
}

/* A launch with wheels that spin over the allowed slip (in 0x000E8450): takes
 * speed off the driven wheels, and off the engine with them. */
static __declspec(noinline) void dt_launch_wheels(float *car, float *const *w, uint32_t n, const float *slip, const float *slide)
{
    const float share = DF(car, DT_TCS_SLIP) / *slip;
    const float d = (float)P(P(1.0 - Float_Clamp(share, 0.0, 1.0)) * *slide);
    const __m128 change = dt_load(&d), half = dt_load(&NM_K(NM_HALF));
    __m128 a, b;
    uint32_t k;
    for (k = 0; k < n; k++)
        NM_ST(DP(w[k], DT_W_SPEED), NM_ADD(NM_MUL(dt_load(DP(w[k], DT_W_INV_RADIUS)), change), NM_M(DP(w[k], DT_W_SPEED))));
    a = NM_ADD(dt_load(DP(w[1], DT_W_SPEED)), NM_M(DP(w[0], DT_W_SPEED)));
    if (n == 4) {
        b = NM_ADD(dt_load(DP(w[2], DT_W_SPEED)), NM_M(DP(w[3], DT_W_SPEED)));
        a = NM_MUL(NM_MUL(a, NM_M(DP(car, DT_DIFF_FRONT))), half);
        b = NM_MUL(NM_MUL(b, NM_M(DP(car, DT_DIFF_REAR))), half);
        a = NM_ADD(a, b);
    } else {
        a = NM_MUL(a, NM_M(DP(car, DT_FINAL)));
    }
    a = NM_MUL(a, half);
    NM_ST(DP(car, DT_DRIVE_SPEED), a);
    if (!DU(car, DT_CLUTCH_SLIPS))
        NM_ST(DP(car, DT_ENGINE_SPEED), NM_MUL(dt_load(dt_gear(car, DU(car, DT_GEAR))), a));
}

/* Traction control (in 0x000E8450): the mean slip of the driven wheels over
 * what is allowed cuts the throttle. Less is allowed above a speed and with
 * lateral slip. */
static void dt_traction(float *car, __m128 speed2)
{
    const uint32_t type = DU(car, DT_DRIVE_TYPE), n = type == 2 ? 4 : 2;
    const __m128 zero = _mm_setzero_ps();
    const __m128 share = dt_load(n == 4 ? &NM_K(K_QUARTER) : &NM_K(NM_HALF));     /* 1 / n */
    const __m128 way = dt_load(DU(car, DT_GEAR) ? &NM_K(NM_ONE) : &NM_K(NM_NEG1));
    float *w[4];
    __m128 v, slip = zero, lateral = zero, slide = zero;
    float level, slip_mean, lateral_mean, slide_mean, range;
    double x;
    uint32_t k;

    /* the speed without the part that goes against the gear */
    v = _mm_max_ss(zero, NM_SUB(zero, NM_MUL(way, dt_forward_speed(car))));      /* 0 > x ? 0 : x */
    v = NM_MUL(v, way);
    if (_mm_comineq_ss(v, zero)) {
        __m128 a = zero, b = zero, c = zero;
        NM_L(a, DP(car, DT_FORWARD + 0)); a = NM_ADD(NM_MUL(a, v), NM_M(DP(car, DT_VELOCITY + 0)));
        NM_L(b, DP(car, DT_FORWARD + 4)); b = NM_ADD(NM_MUL(b, v), NM_M(DP(car, DT_VELOCITY + 4)));
        NM_L(c, DP(car, DT_FORWARD + 8)); c = NM_ADD(NM_MUL(c, v), NM_M(DP(car, DT_VELOCITY + 8)));
        speed2 = dt_length2(a, b, c);
    }
    level = DU(car, DT_SIMPLIFIED) ? 1.0f : DF(car, DT_TCS_SLIP);
    if (_mm_comigt_ss(speed2, dt_mph2(G_TCS_MPH)))
        level = DF(car, DT_TCS_SLIP_FAST);

    for (k = 0; k < n; k++) {
        w[k] = NM_F(DU(car, DT_DRIVEN + 4 * k));
        v = NM_MUL(dt_load(DP(w[k], DT_W_SLIP_LONG)), way);
        slip = NM_ADD(_mm_max_ss(zero, v), slip);
        lateral = NM_ADD(lateral, NM_M(DP(w[k], DT_W_SLIP_LAT)));
        slide = NM_ADD(slide, NM_M(DP(w[k], DT_W_SLIDE_LAT)));
    }
    NM_ST(&slip_mean, NM_MUL(slip, share));
    NM_ST(&lateral_mean, NM_MUL(lateral, share));
    NM_ST(&slide_mean, NM_MUL(slide, share));

    x = type == 0 ? NM_K(G_TCS_LAT_0) : type == 1 ? NM_K(G_TCS_LAT_1) : type == 2 ? NM_K(G_TCS_LAT_2) : 1.0;
    x = P(Float_RangeMap(fabs(lateral_mean), 0.0, 1.0, 1.0, x) * level);
    level = (float)x;
    range = (float)P((double)level + NM_K(G_TCS_RANGE));
    DF(car, DT_THROTTLE_CUT) = (float)Float_RangeMap(slip_mean, level, range, 0.0, 1.0);
    if (DU(car, DT_DRIVE_STATE) == DT_LAUNCH && slip_mean > DF(car, DT_TCS_SLIP))
        dt_launch_wheels(car, w, n, &slip_mean, &slide_mean);
}

/* CCarDynamics_UpdateBrakesAndTraction (0x000E8450, thiscall: car; time step). */
void CCarDynamics_UpdateBrakesAndTraction(uint32_t car_va, const float *dt)
{
    float *car = NM_F(car_va);
    const __m128 step = dt_load(dt), brake = dt_pedal(DB(car, DT_BRAKE)), speed2 = dt_speed2(car);
    int k;
    for (k = 0; k < 4; k++) {
        float *w = DT_WHEEL(car, k);
        NM_ST(DP(w, DT_W_ABS_AGE), NM_ADD(step, NM_M(DP(w, DT_W_ABS_AGE))));
        NM_ST(DP(w, DT_W_BRAKE), brake);
    }
    dt_stability(car, speed2);
    DU(car, DT_ABS_ACTS) = 0;
    if (DU(car, DT_ABS_ON))
        dt_abs(car);
    DU(car, DT_THROTTLE_CUT) = 0;
    if (!DU(car, DT_NO_AIDS) && DU(car, DT_TCS_ON))
        dt_traction(car, speed2);
}

/* ---- the driver's inputs -------------------------------------------------- */

/* Brake held with no throttle at less than 1 m/s: the wish to change direction. */
static __forceinline int dt_wants_turn(__m128 speed, __m128 throttle, __m128 brake)
{
    const __m128 zero = _mm_setzero_ps(), one = DT_ONE;
    return _mm_comigt_ss(one, speed) && _mm_comigt_ss(speed, NM_SUB(zero, one))
        && _mm_comigt_ss(brake, NM_M(&NM_K(NM_HALF))) && _mm_comieq_ss(throttle, zero);
}

/* The time that wish has lasted, with this step; 1 when it is long enough. */
static __forceinline int dt_turn_waited(float *car, const float *dt)
{
    const __m128 t = NM_ADD(dt_load(DP(car, DT_REVERSE_TIME)), NM_M(dt));
    NM_ST(DP(car, DT_REVERSE_TIME), t);
    return _mm_comigt_ss(t, NM_M(&NM_K(G_REVERSE_PAUSE)));
}

/* The clutch open and the box on its way to `gear`. */
static __forceinline void dt_select(float *car, uint32_t gear)
{
    DU(car, DT_GEAR_NEXT) = gear;
    DU(car, DT_DRIVE_STATE) = DT_IDLE;
    DU(car, DT_CLUTCH) = 0x3F800000u;       /* 1 */
    DU(car, DT_CLUTCH_SLIPS) = 1;
}

/* The automatic box in a forward gear, engaged: shifts by the engine's speed,
 * up only while no driven wheel spins. */
static __forceinline void dt_automatic_shift(float *car, uint8_t flags)
{
    const uint32_t gear = DU(car, DT_GEAR);
    const float *g = dt_gear(car, gear);
    const float speed = DF(car, DT_ENGINE_SPEED);
    if (DF(g, GEAR_DOWN_SPEED) > speed) {
        if (gear > 1)
            DB(car, DT_FLAGS) = flags | DT_F_GEAR_DOWN;
    } else if (speed > DF(g, GEAR_UP_SPEED)) {
        const uint32_t n = DU(car, DT_DRIVE_TYPE) == 2 ? 4 : 2;
        uint32_t k;
        for (k = 0; k < n; k++)
            if (DF(NM_F(DU(car, DT_DRIVEN + 4 * k)), DT_W_SLIP_LONG) > NM_K(K_SHIFT_SLIP))
                return;
        if (gear < DU(car, DT_GEARS) - 1)
            DB(car, DT_FLAGS) = flags | DT_F_GEAR_UP;
    }
}

static __forceinline void dt_automatic(float *car, const float *dt)
{
    const uint8_t flags = DB(car, DT_FLAGS) & (uint8_t)~(DT_F_GEAR_UP | DT_F_GEAR_DOWN);
    const __m128 throttle = dt_pedal(DB(car, DT_THROTTLE)), brake = dt_pedal(DB(car, DT_BRAKE));
    const __m128 speed = dt_forward_speed(car);
    const int reverse = flags & DT_F_REVERSE;
    DB(car, DT_FLAGS) = flags;
    if (DU(car, DT_GEAR)) {
        if (DU(car, DT_DRIVE_STATE) == DT_IDLE)
            DU(car, DT_GEAR_NEXT) = DU(car, DT_GEAR) = 1;
        if (reverse || dt_wants_turn(speed, throttle, brake)) {
            if (dt_turn_waited(car, dt) || reverse) {
                dt_select(car, 0);
                DB(car, DT_REVERSE_ARMED) = 0;
                DU(car, DT_REVERSE_TIME) = 0;
            }
        } else {
            DU(car, DT_REVERSE_TIME) = 0;
        }
        if (DU(car, DT_DRIVE_STATE) == DT_ENGAGED && !DU(car, DT_CLUTCH_SLIPS))
            dt_automatic_shift(car, flags);
        return;
    }
    /* in reverse: the brake drives, once the pedals have been let go */
    if (reverse) {
        if (!DU(car, DT_SIMPLIFIED))
            DB(car, DT_THROTTLE) = 0xFF;
        DB(car, DT_REVERSE_ARMED) = 0;
    } else if (_mm_comigt_ss(throttle, _mm_setzero_ps())) {
        dt_select(car, 1);
    } else if (DB(car, DT_REVERSE_ARMED)) {
        if (dt_wants_turn(speed, throttle, brake)) {
            if (!dt_turn_waited(car, dt))
                return;
            DB(car, DT_REVERSE_ARMED) = 0;
        }
    } else {
        const uint8_t pedal = DB(car, DT_BRAKE);
        DB(car, DT_THROTTLE) = pedal;
        DB(car, DT_BRAKE) = 0;
        if (!pedal && (_mm_comigt_ss(speed, DT_ONE) || _mm_comigt_ss(NM_SUB(_mm_setzero_ps(), DT_ONE), speed)))
            DB(car, DT_REVERSE_ARMED) = 1;
    }
    DU(car, DT_REVERSE_TIME) = 0;
}

/* A pedal behind its delay: `now` follows the byte's value at a rate; the byte
 * becomes the nearest whole number. At the pedal's own value it stays. */
static __forceinline void dt_pedal_delay(float *now, uint8_t *pedal, uint32_t rate, const float *dt)
{
    const uint8_t was = *pedal;
    const __m128 target = dt_int(was);
    const __m128 step = NM_MUL(NM_MUL(dt_load(&NM_K(rate)), NM_M(dt)), NM_M(&NM_K(K_255)));
    const __m128 v = dt_move_toward(dt_load(now), target, step);
    double x, whole;
    NM_ST(now, v);
    if (_mm_comieq_ss(v, target))
        return;
    x = P(Float_Clamp(*now, 0.0, 255.0) + 0.5);
    *pedal = (uint8_t)dt_whole(x, &whole);
}

/* CCarDynamics_ProcessInputs (0x000DCA20, thiscall: car; time step). */
void CCarDynamics_ProcessInputs(uint32_t car_va, const float *dt)
{
    float *car = NM_F(car_va);
    DU(car, DT_CONTROLS + 0) = DU(car, DT_PEDALS + 0);
    DU(car, DT_CONTROLS + 4) = DU(car, DT_PEDALS + 4);
    if (DU(car, DT_AUTOMATIC) == 1 && DU(car, DT_DRIVE_STATE) != DT_LOCKED)
        dt_automatic(car, dt);
    if (!DU(car, DT_SIMPLIFIED)) {
        __m128 step;
        dt_pedal_delay(DP(car, DT_THROTTLE_NOW), &DB(car, DT_THROTTLE), G_THROTTLE_DELAY, dt);
        dt_pedal_delay(DP(car, DT_BRAKE_NOW), &DB(car, DT_BRAKE), G_BRAKE_DELAY, dt);
        step = NM_MUL(dt_load(&NM_K(G_HANDBRAKE_DELAY)), NM_M(dt));
        NM_ST(DP(car, DT_HANDBRAKE_NOW), dt_move_toward(dt_load(DP(car, DT_HANDBRAKE_NOW)),
                                                        dt_int(DB(car, DT_FLAGS) & DT_F_HANDBRAKE), step));
    }
    NM_ST(DP(car, DT_THROTTLE_INPUT), dt_pedal(DB(car, DT_THROTTLE)));
}

/* ---- steering ------------------------------------------------------------- */

/* The rate of the steering angle, where the title keeps it. */
static __forceinline void dt_steer_rate(float *car, float *out, __m128 rate)
{
    NM_ST(DP(car, DT_STEER_RATE), rate);
    NM_ST(DP(out, DT_D_STEER_RATE), rate);
}

/* Steer_MoveWithAccel (0x000DB070, thiscall: car; out, target, rate, accel,
 * dt): the rate grows by accel toward the target, starting from 0 when it has
 * the other sign, and ends on the target rather than past it. */
static __forceinline void dt_steer_accel_by(float *car, float *out, __m128 target, __m128 most, __m128 accel, const float *dt)
{
    const __m128 zero = _mm_setzero_ps(), step = dt_load(dt);
    __m128 left, way, rate, old = dt_load(DP(car, DT_STEER_RATE));
    float left_f, rate_f;
    NM_ST(DP(car, DT_STEER_TARGET), target);
    left = NM_SUB(target, NM_M(DP(car, DT_STEER)));
    NM_ST(&left_f, left);
    way = _mm_comigt_ss(zero, left) ? dt_load(&NM_K(NM_NEG1)) : dt_load(&NM_K(NM_ONE));
    if (_mm_comigt_ss(old, zero) != _mm_comigt_ss(left, zero))
        old = zero;
    rate = NM_ADD(NM_MUL(NM_MUL(way, accel), step), old);
    rate = Float_ClampAbs(rate, most);
    NM_ST(&rate_f, rate);
    if (P(fabs(rate_f) * *dt) > fabs(left_f))
        rate = NM_DIV(left, step);
    dt_steer_rate(car, out, rate);
}

/* The same with the acceleration both callers here give it. */
static void dt_steer_accel(float *car, float *out, __m128 target, __m128 most, const float *dt)
{
    dt_steer_accel_by(car, out, target, most, NM_DIV(most, NM_M(DP(car, DT_STEER_RISE_TIME))), dt);
}

/* Steer_MoveAtRate (0x000DB1E0, thiscall: car; out, target, rate, dt). */
static __forceinline void dt_steer_at_rate(float *car, float *out, __m128 target, const float *rate, const float *dt)
{
    const __m128 zero = _mm_setzero_ps(), left = NM_SUB(target, NM_M(DP(car, DT_STEER)));
    float left_f;
    NM_ST(DP(car, DT_STEER_TARGET), target);
    NM_ST(&left_f, left);
    if (fabs(left_f) > P((double)*rate * *dt))
        dt_steer_rate(car, out, NM_MUL(_mm_comigt_ss(zero, left) ? dt_load(&NM_K(NM_NEG1)) : dt_load(&NM_K(NM_ONE)), NM_M(rate)));
    else
        dt_steer_rate(car, out, NM_DIV(left, NM_M(dt)));
}

/* CCarDynamics_SteerFromPad (0x000E3B70, thiscall: car; out, dt). The stick
 * asks for a share of the largest useful angle at this speed. With the stick
 * at its end and the angle there too, and grip left in front, the angle creeps
 * on for as long. Slow, sliding, or with the stick against the wheels, it is a
 * share of the largest angle of all, at rates of its own. */
static void dt_steer_from_pad(float *car, float *out, const float *dt)
{
    const __m128 zero = _mm_setzero_ps(), half = dt_load(&NM_K(NM_HALF));
    const float *w0 = DT_WHEEL(car, 0), *w1 = DT_WHEEL(car, 1), *w2 = DT_WHEEL(car, 2), *w3 = DT_WHEEL(car, 3);
    const int stick = (int8_t)DB(car, DT_STICK);
    const float steer = DF(car, DT_STEER);
    float front, rear;
    int slides, simple;

    NM_ST(&front, NM_MUL(NM_ADD(dt_load(DP(w1, DT_W_SLIP_LAT)), NM_M(DP(w0, DT_W_SLIP_LAT))), half));
    NM_ST(&rear, NM_MUL(NM_ADD(dt_load(DP(w3, DT_W_SLIP_LAT)), NM_M(DP(w2, DT_W_SLIP_LAT))), half));
    slides = fabs(rear) > NM_K(G_REAR_SLIDE);
    simple = slides || _mm_comigt_ss(dt_load(&NM_K(NM_TWO)), dt_forward_speed(car));
    if (steer > 0.0f)
        simple |= 0.0f > DF(w0, DT_W_SLIP_LAT) || stick <= 0;
    else
        simple |= DF(w1, DT_W_SLIP_LAT) > 0.0f || (steer < 0.0f ? stick >= 0 : stick == 0);

    if (!simple) {
        const float *curve = DP(car, DT_STEER_CURVE);
        const double speed0 = DF(car, DT_STEER_SPEED0), speed1 = DF(car, DT_STEER_SPEED1);
        const int full = stick >= 0x7C || stick <= -0x7C;
        float speed, held, most, at0, rate, target;
        __m128 v;
        double d;
        NM_ST(&speed, _mm_sqrt_ss(dt_speed2(car)));
        most = (float)dt_curve(curve, &speed);
        most = (float)Float_Clamp(most, DF(car, DT_STEER_LEAST), DF(car, DT_STEER_MAX));
        target = (float)P(P((double)stick * NM_K(K_STICK)) * most);
        held = (float)Float_Clamp(speed, speed0, speed1);
        at0 = (float)dt_curve(curve, DP(car, DT_STEER_SPEED0));
        d = P(dt_curve(curve, &held) / at0);
        rate = (float)P(d * DF(car, DT_STEER_TURN_RATE));
        rate = (float)P(Float_RangeMap(speed, speed0, speed1, 1.0, DF(car, DT_STEER_RATE_AT_1)) * rate);
        if (full) {
            d = P(most - P((double)rate * *dt));
            if (fabs(steer) >= d && !(fabs(front) >= NM_K(K_FRONT_SLIDE))) {
                v = NM_ADD(dt_load(dt), NM_M(DP(car, DT_STEER_HOLD_TIME)));
                NM_ST(DP(car, DT_STEER_HOLD_TIME), v);
                if (_mm_comige_ss(v, zero)) {
                    if (!(DF(car, DT_STEER_EXTRA_RATE) > rate))
                        rate = DF(car, DT_STEER_EXTRA_RATE);
                    d = 0.0f > target ? -(double)rate : (double)rate;
                    DF(car, DT_STEER_EXTRA) = (float)P(P(d * *dt) + DF(car, DT_STEER_EXTRA));
                }
            } else {
                DU(car, DT_STEER_HOLD_TIME) = 0;
            }
        } else {
            DU(car, DT_STEER_EXTRA) = 0;
            DU(car, DT_STEER_HOLD_TIME) = 0;
        }
        v = NM_ADD(dt_load(DP(car, DT_STEER_EXTRA)), NM_M(&target));
        v = Float_ClampAbs(v, dt_load(DP(car, DT_STEER_MAX)));
        if (full) {                         /* never back toward the middle */
            const __m128 now = dt_load(DP(car, DT_STEER));
            if (stick > 0 ? _mm_comigt_ss(now, v) : _mm_comigt_ss(v, now))
                v = now;
        }
        dt_steer_accel(car, out, v, dt_load(&rate), dt);
        return;
    }
    {
        const __m128 target = NM_MUL(NM_MUL(dt_int(stick), NM_M(&NM_K(K_STICK))), NM_M(DP(car, DT_STEER_MAX)));
        if (slides) {
            dt_steer_at_rate(car, out, target, DP(car, DT_STEER_SLIDE_RATE), dt);
        } else {                            /* Steer_MoveFromPad (0x000DB160) */
            const __m128 now = dt_load(DP(car, DT_STEER));
            const int turns = (_mm_comige_ss(now, zero) && _mm_comigt_ss(target, now))
                           || (_mm_comige_ss(zero, now) && _mm_comigt_ss(now, target));
            dt_steer_accel(car, out, target, dt_load(DP(car, turns ? DT_STEER_TURN_RATE : DT_STEER_BACK_RATE)), dt);
        }
    }
    DU(car, DT_STEER_HOLD_TIME) = 0;
    DU(car, DT_STEER_EXTRA) = 0;
}

/* CCarDynamics_SteerDirect (0x000E4460, thiscall: car; out, input, dt): the
 * rate that brings the angle to input times the largest within dt. */
static __forceinline void dt_steer_direct(float *car, float *out, const float *input, const float *dt)
{
    const __m128 most = dt_load(DP(car, DT_STEER_MAX)), least = NM_SUB(_mm_setzero_ps(), most);
    __m128 v = NM_MUL(most, NM_M(input));
    if (_mm_comigt_ss(least, v))
        v = least;
    if (_mm_comigt_ss(v, most))
        v = most;
    NM_ST(DP(car, DT_STEER_TARGET), v);
    v = NM_SUB(v, NM_M(DP(car, DT_STEER)));
    dt_steer_rate(car, out, NM_DIV(v, NM_M(dt)));
}

/* CCarDynamics_UpdateSteering (0x000E44C0, thiscall: car; out, dt). */
void CCarDynamics_UpdateSteering(uint32_t car_va, uint32_t out, const float *dt)
{
    float *car = NM_F(car_va);
    switch (DB(car, DT_FLAGS) >> DT_F_STEER_SHIFT & 3) {
    case 0:
        dt_steer_from_pad(car, NM_F(out), dt);
        break;
    case 1:
        drivetrain_call_SteerFromWheel(car_va, out, dt);
        nm_x87_enter();                     /* guest code ran */
        break;
    case 2:
        drivetrain_call_SteerAbsolute(car_va, out, dt);
        nm_x87_enter();
        break;
    default:
        dt_steer_direct(car, NM_F(out), DP(car, DT_ANALOG), dt);
    }
}

/* CCarDynamics_GetPeakSteerAngle (0x000E4EF0, thiscall: car; right), result on
 * the x87: the angle at which a front tyre (the one on that side, or the other
 * when it is in the air) has its most lateral grip; the largest angle at 1 m/s
 * or less. */
double CCarDynamics_GetPeakSteerAngle(uint32_t car_va, int right)
{
    const float *car = NM_F(car_va), *w = DT_WHEEL(car, right ? 0 : 1);
    const __m128 most = dt_load(DP(car, DT_STEER_MAX));
    __m128 side = dt_load(right ? &NM_K(NM_ONE) : &NM_K(NM_NEG1)), v;
    float angle;
    if (!DB(w, DT_W_ON_GROUND))
        w = DT_WHEEL(car, right ? 1 : 0);
    if (_mm_comigt_ss(dt_forward_speed(car), DT_ONE)) {
        float load, peak;
        side = NM_SUB(side, NM_M(DP(w, DT_W_SLIP_LAT)));
        NM_ST(&load, NM_ADD(dt_load(DP(w, DT_W_LOAD_AERO)), NM_M(DP(w, DT_W_LOAD))));
        peak = (float)TyreFrictionCurve_GetPeakSlip(DP(NM_F(DU(w, DT_W_TYRE)), DT_TYRE_CURVE), &load);
        v = NM_ADD(NM_MUL(dt_load(&peak), side), NM_M(DP(car, DT_STEER)));
    } else {
        v = NM_MUL(most, side);
    }
    NM_ST(&angle, Float_ClampAbs(v, most));
    return angle;
}

/* ---- guest entries -------------------------------------------------------- */

/* What the native code is not proven for: a NaN in what changes from step to
 * step. Asked before anything is written, of what the function reads. */
static __forceinline int dt_no_nan(const float *p, uint32_t off)
{
    return (DU(p, off) << 1) <= 0xFF000000u;
}
#define DT_MOVES(car)  nm_no_nan(DP(car, DT_FORWARD), 6)        /* and DT_VELOCITY */

static int dt_solve_ok(const float *car)
{
    int k;
    if (!DT_MOVES(car) || !nm_no_nan(DP(car, DT_ENGINE_SPEED), 2) || !dt_no_nan(car, DT_ENGINE_DAMAGE_SCALE)
        || !dt_no_nan(car, DT_NITROUS_TIME) || !dt_no_nan(car, DT_TURBO_BOOST) || !dt_no_nan(car, DT_SUPER_BOOST)
        || !dt_no_nan(car, DT_CLUTCH) || !dt_no_nan(car, DT_DRIVE_SPEED) || !dt_no_nan(car, DT_THROTTLE_CUT)
        || !dt_no_nan(car, DT_SINCE_LAUNCH) || !dt_no_nan(car, DT_HANDBRAKE_NOW))
        return 0;
    for (k = 0; k < 4; k++) {
        const float *w = DT_WHEEL(car, k);
        if (!dt_no_nan(w, DT_W_SPEED) || !dt_no_nan(w, DT_W_BRAKE) || !dt_no_nan(w, DT_W_BRAKE_DAMAGE) || !dt_no_nan(w, DT_W_FORCE_LONG)
            || !dt_no_nan(w, DT_W_SLIP_LONG) || !nm_no_nan(DP(w, DT_W_SLIDE_LONG), 2))
            return 0;
    }
    return 1;
}

static int dt_brakes_ok(const float *car)
{
    int k;
    if (!DT_MOVES(car))
        return 0;
    for (k = 0; k < 4; k++) {
        const float *w = DT_WHEEL(car, k);
        if (!dt_no_nan(w, DT_W_SPEED) || !dt_no_nan(w, DT_W_ABS_AGE) || !dt_no_nan(w, DT_W_SLIP_LONG)
            || !dt_no_nan(w, DT_W_SLIP_LAT) || !dt_no_nan(w, DT_W_SLIDE_LAT))
            return 0;
    }
    return 1;
}

/* The slips at `off` of the four wheels. */
static __forceinline int dt_slips_ok(const float *car, uint32_t off)
{
    return dt_no_nan(DT_WHEEL(car, 0), off) && dt_no_nan(DT_WHEEL(car, 1), off)
        && dt_no_nan(DT_WHEEL(car, 2), off) && dt_no_nan(DT_WHEEL(car, 3), off);
}

static __forceinline int dt_inputs_ok(const float *car)
{
    return DT_MOVES(car) && dt_no_nan(car, DT_ENGINE_SPEED) && dt_no_nan(car, DT_REVERSE_TIME)
        && nm_no_nan(DP(car, DT_THROTTLE_NOW), 3) && dt_slips_ok(car, DT_W_SLIP_LONG);
}

/* Four of the seven values matter only to steering from a pad. */
static __forceinline int dt_steer_ok(const float *car)
{
    return dt_no_nan(car, DT_STEER) && nm_no_nan(DP(car, DT_STEER_RATE), 3) && dt_no_nan(car, DT_ANALOG)
        && ((DB(car, DT_FLAGS) >> DT_F_STEER_SHIFT & 3) != 0 || (DT_MOVES(car) && dt_slips_ok(car, DT_W_SLIP_LAT)));
}

static __forceinline int dt_peak_ok(const float *car)
{
    const float *w0 = DT_WHEEL(car, 0), *w1 = DT_WHEEL(car, 1);
    return DT_MOVES(car) && dt_no_nan(car, DT_STEER) && dt_no_nan(w0, DT_W_SLIP_LAT) && nm_no_nan(DP(w0, DT_W_LOAD), 2)
        && dt_no_nan(w1, DT_W_SLIP_LAT) && nm_no_nan(DP(w1, DT_W_LOAD), 2);
}

/* The typed forms for native callers that have not looked for a NaN: 0, with
 * nothing written, where the lifted code has to be asked. */
int CCarDynamics_TryUpdateBrakesAndTraction(uint32_t car, const float *dt)
{
    if (!dt_brakes_ok(NM_F(car)) || !nm_no_nan(dt, 1))
        return 0;
    CCarDynamics_UpdateBrakesAndTraction(car, dt);
    return 1;
}

int CCarDynamics_TryUpdateSteering(uint32_t car, uint32_t out, const float *dt)
{
    if (!dt_steer_ok(NM_F(car)) || !nm_no_nan(dt, 1))
        return 0;
    CCarDynamics_UpdateSteering(car, out, dt);
    return 1;
}

int CCarDynamics_TrySolveDrivetrain(uint32_t car, uint32_t out, int awd)
{
    if (!dt_solve_ok(NM_F(car)))
        return 0;
    if (awd)
        CCarDynamics_SolveDrivetrainAWD(car, out);
    else
        CCarDynamics_SolveDrivetrain2WD(car, out);
    return 1;
}

/* A float result as the guest's caller finds it: on the guest's x87 stack. */
static __forceinline void dt_return_x87(double v)
{
    g_fp_top = (g_fp_top + 7) & 7;
    g_fp_stack[g_fp_top] = v;
}

/* One guest entry: the lifted body if asked for or needed, else the native one
 * and `args` bytes of arguments popped (both names in full: the lifter's and
 * the test's tools look for them). `verify` runs the native form: these
 * functions change the car, so the two cannot run one after the other; the
 * comparison is tests/tree_replay. */
#define DT_ENTRY(entry, lifted, args, ok, ...)                                       \
    extern void lifted(void);                                                        \
    void entry(void)                                                                 \
    {                                                                                \
        const uint32_t self = g_ecx;                                                 \
        float *car = NM_F(self);                                                     \
        const float *arg = NM_F(g_esp + 4);                                          \
        (void)arg; (void)car;                                                        \
        if (!FZ_HOT() || !(ok)) {                                                    \
            lifted();                                                                \
            return;                                                                  \
        }                                                                            \
        nm_x87_enter();                                                              \
        __VA_ARGS__                                                                  \
        g_esp += 4 + (args);                                                         \
    }

DT_ENTRY(nat_000E6FD0, sub_000E6FD0_gen, 8, dt_solve_ok(car), { CCarDynamics_SolveDrivetrain2WD(self, nm_bits(arg)); })
DT_ENTRY(nat_000E75C0, sub_000E75C0_gen, 8, dt_solve_ok(car), { CCarDynamics_SolveDrivetrainAWD(self, nm_bits(arg)); })
DT_ENTRY(nat_000E8450, sub_000E8450_gen, 4, dt_brakes_ok(car) && nm_no_nan(arg, 1), { CCarDynamics_UpdateBrakesAndTraction(self, arg); })
DT_ENTRY(nat_000DB600, sub_000DB600_gen, 8, nm_no_nan(arg, 2), { dt_return_x87(dt_torque_curve(car, arg[0], arg[1])); })
DT_ENTRY(nat_000DE920, sub_000DE920_gen, 0, nm_no_nan(DP(car, DT_W_SLIDE_LONG), 2), { dt_return_x87(dt_slow_slip_scale(car)); })
DT_ENTRY(nat_000DB6E0, sub_000DB6E0_gen, 0,
         dt_no_nan(car, DT_ENGINE_SPEED) && dt_no_nan(car, DT_ENGINE_DAMAGE_SCALE) && dt_no_nan(car, DT_NITROUS_TIME)
         && dt_no_nan(car, DT_TURBO_BOOST) && dt_no_nan(car, DT_SUPER_BOOST), { dt_return_x87(dt_engine_torque(car)); })
DT_ENTRY(nat_000DCA20, sub_000DCA20_gen, 4, dt_inputs_ok(car) && nm_no_nan(arg, 1), { CCarDynamics_ProcessInputs(self, arg); })
DT_ENTRY(nat_000E4EF0, sub_000E4EF0_gen, 4, dt_peak_ok(car), { dt_return_x87(CCarDynamics_GetPeakSteerAngle(self, *(const uint8_t *)arg)); })
DT_ENTRY(nat_000E44C0, sub_000E44C0_gen, 8, dt_steer_ok(car) && nm_no_nan(arg + 1, 1), { CCarDynamics_UpdateSteering(self, nm_bits(arg), arg + 1); })
