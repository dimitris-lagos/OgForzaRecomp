/* The step of a car's physics (Car_StepPhysics and what it calls): the driver's
 * aids, tyre temperature, pressure and wear, the integration of the state, and
 * the slow values that follow it.
 *
 * One tick of the car is one call of Car_StepPhysics. It runs the per-tick
 * part (fuel, drive state, tyre conditions) once and then a few substeps, each:
 * inputs, brakes, derivatives of the state, integration, tyres on the surface,
 * forces stored, turbo, brakes' heat, clutch.
 *
 * Layout of the file: calls that leave it, the tyres, the integration, after a
 * substep, engine and gearbox, the tick, the root, the guest entries.
 *
 * Time is passed as a CarTime: dt as a slot, so that it is the first operand of
 * a product by movlps and the derivative (just stored, float by float) is the
 * memory operand. */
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
#include "tyre_force.h"
#include "tyre_ground.h"
#include "car.h"
#include "drivetrain.h"

/* A field of an object by its byte offset: float, uint32, byte, double. */
#define CF(p, off)  (*(float *)((uint8_t *)(p) + (off)))
#define CU(p, off)  (*(uint32_t *)((uint8_t *)(p) + (off)))
#define CB(p, off)  (*((uint8_t *)(p) + (off)))
#define CD(p, off)  (*(double *)((uint8_t *)(p) + (off)))
#define CP(p, off)  ((float *)((uint8_t *)(p) + (off)))

/* constants of the title used here */
#define K_TENTH       0x0048725Cu
#define K_BYTE        0x0048800Cu    /* 1/255 */
#define K_ZERO_D      0x004877F8u    /* double */
#define K_RAD         0x0048C2D0u    /* degrees to radians */
#define K_ROUGH       0x0049A2B8u    /* 0.95: a surface at least this good is the road */
#define K_FIVE_HUNDREDTHS 0x0049A278u
#define K_FIFTEEN     0x0049A28Cu

/* the title's tuning values, guest addresses */
#define G_LINE_DIST0      0x005952CCu
#define G_LINE_DIST1      0x005952D0u
#define G_LINE_SCALE0     0x005952D4u
#define G_LINE_SCALE1     0x005952D8u
#define G_BY_TEMP         0x00595298u
#define G_BY_PRESSURE     0x0059529Cu
#define G_BY_WEAR         0x005952A0u
#define G_BY_CAMBER       0x005952A4u
#define G_CAMBER_FRIC0    0x0059534Cu
#define G_CAMBER_FRIC1    0x00595350u
#define G_CAMBER_OFFSET   0x00595354u
#define G_CAMBER_HACK     0x00595358u
#define G_FUEL_SCALE      0x00595340u
#define G_LIMITER_DAMAGE  0x00595334u
#define G_SPUTTER_LEVEL   0x00595338u
#define G_SPUTTER_RATE    0x0059533Cu
#define G_WIND_ON         0x0059543Cu
#define G_SLIDE_ON        0x00595480u
#define G_GIMBAL_ON       0x005954DCu
#define G_GIMBAL_COS0     0x005954E0u

/* 1 as a register operand: the title's own, read through NM_M more than once in
 * a function, would become a movups. */
#define CAR_ONE   _mm_set_ss(1.0f)

/* fsqrt itself: sqrt() is a call of the C library here. */
static __forceinline double car_fsqrt(double v)
{
#if defined(_M_IX86)
    __asm {
        fld v
        fsqrt
        fstp v
    }
    return v;
#else
    return sqrt(v);
#endif
}

typedef struct { NmSlot dt, inv; } CarTime;     /* seconds, and 1 / seconds */

static __forceinline void car_time(CarTime *t, const float *dt)
{
    const __m128 v = NM_LD(dt);
    NM_SLOT_ST(t->dt, v);
    NM_SLOT_ST(t->inv, NM_DIV(NM_LD(&NM_K(NM_ONE)), v));
}

/* ---- calls that leave this file ----------------------------------------- */

extern void sub_000726E0(void), sub_00072660(void), sub_000DB600(void), sub_000DBC70(void), sub_000DC250(void);
extern void sub_000DE870(void), sub_000E6050(void), sub_000E8450(void), sub_000E9080(void);
extern void sub_000F78B0(void), sub_000F7900(void);

#define CAR_PUSH(v)  (g_esp -= 4, MEM32(g_esp) = (uint32_t)(v))

/* a thiscall function: the arguments are pushed, the callee pops them */
static __forceinline void car_call(void (*fn)(void), uint32_t self)
{
    CAR_PUSH(0);
    g_ecx = self;
    fn();
}

static __forceinline double car_pop_x87(void)
{
    const double v = g_fp_stack[g_fp_top];
    g_fp_top = (g_fp_top + 1) & 7;
    return v;
}

static __declspec(noinline) double car_call_EvalTorqueCurve(uint32_t engine, float throttle, float speed)
{
    if (FZ_HOT() == 1 && nm_no_nan(&throttle, 1) && nm_no_nan(&speed, 1))
        return Engine_EvalTorqueCurve(engine, throttle, speed);
    CAR_PUSH(nm_bits(&speed));
    CAR_PUSH(nm_bits(&throttle));
    car_call(sub_000DB600, engine);
    return car_pop_x87();
}

static __declspec(noinline) double car_call_GetClutchCapacity(uint32_t car, float torque)
{
    CAR_PUSH(nm_bits(&torque));
    car_call(sub_000DBC70, car);
    return car_pop_x87();
}

static uint32_t car_call_PickGearForSpeed(uint32_t car)
{
    car_call(sub_000DC250, car);
    return g_eax;
}

static void car_call_DamageUpdateScale(uint32_t level, uint32_t def)
{
    CAR_PUSH(def);
    car_call(sub_000DE870, level);
}

/* native unless a wheel or the frame holds a NaN; the control word is set */
static void car_call_KeepTyresOnSurface(uint32_t car)
{
    if (ground_car_ok(car))
        CCarDynamics_KeepTyresOnSurface(car);
    else
        car_call(sub_000E6050, car);
}

static void car_call_UpdateBrakesAndTraction(uint32_t car, const CarTime *t)
{
    if (FZ_HOT() == 1 && CCarDynamics_TryUpdateBrakesAndTraction(car, &t->dt.f))
        return;
    CAR_PUSH(nm_bits(&t->dt.f));
    car_call(sub_000E8450, car);
}

/* The typed form asks by itself for what it does not do; with verify the
 * guest call, whose parts are compared. */
static void car_call_ComputeDerivatives(uint32_t car, uint32_t out, const CarTime *t)
{
    if (FZ_HOT() == 1) {
        CCarDynamics_ComputeDerivatives(car, out, nm_bits(&t->dt.f));
        return;
    }
    CAR_PUSH(nm_bits(&t->dt.f));
    CAR_PUSH(out);
    car_call(sub_000E9080, car);
}

static uint32_t car_call_IsHumanDriven(uint32_t driver)
{
    car_call(sub_00072660, driver);
    return g_eax;
}

/* The gearbox's notice to sound and pad (0x000F78B0, cdecl). */
static void car_call_NotifyGearChange(uint32_t car, uint32_t next, uint32_t gear, uint32_t state)
{
    CAR_PUSH(state);
    CAR_PUSH(gear);
    CAR_PUSH(next);
    CAR_PUSH(car);
    CAR_PUSH(0);
    sub_000F78B0();
    g_esp += 16;
}

/* The turbo's notice to the sound when the throttle closes (0x000F7900, cdecl). */
static void car_call_NotifyTurboDump(uint32_t car)
{
    CAR_PUSH(car);
    CAR_PUSH(0);
    sub_000F7900();
    g_esp += 4;
}

/* ---- small pieces -------------------------------------------------------- */

/* x held in [a, b], either way round: Float_Clamp by SSE compares. It returns
 * one of the three, so the bits are those of the x87 form. */
static __forceinline __m128 car_clamp(__m128 x, __m128 a, __m128 b)
{
    if (_mm_comigt_ss(a, b)) { const __m128 s = a; a = b; b = s; }
    return _mm_comigt_ss(a, x) ? a : _mm_comigt_ss(x, b) ? b : x;
}

static __forceinline __m128 car_clamp01(__m128 x)
{
    const __m128 zero = _mm_setzero_ps();
    if (_mm_comigt_ss(zero, x))
        return zero;
    if (_mm_comigt_ss(x, CAR_ONE))
        return CAR_ONE;
    return x;
}

/* A pedal's byte as 0..1. */
static __forceinline __m128 car_pedal(uint8_t v)
{
    __m128 k = _mm_setzero_ps();
    NM_L(k, &NM_K(K_BYTE));
    return NM_MUL(k, _mm_cvtsi32_ss(_mm_setzero_ps(), v));
}

/* Squared length, (x^2 + y^2) + z^2: Vec3_ComputeLength's sum. */
static __forceinline __m128 car_length2(const float *v)
{
    __m128 x = NM_LD(v + 0), y = NM_LD(v + 1), z = NM_LD(v + 2);
    x = NM_MUL(x, x);
    y = NM_MUL(y, y);
    z = NM_MUL(z, z);
    return NM_ADD(NM_ADD(x, y), z);
}

/* FloatTable_Interpolate, once in the code: the two tables of wear. */
static __declspec(noinline) double car_table(const void *table, __m128 x)
{
    return FloatTable_Interpolate(table, x);
}

/* The record of the surface a wheel stands on, or NULL in the air. */
static __forceinline const float *car_wheel_surface(const float *w)
{
    return CB(w, CWH_ON_GROUND) ? NM_F(SurfaceType_Get(CB(w, CWH_SURFACE))) : NULL;
}
#define SURF_ROAD     0x44      /* how good the surface is: under 0.95 is off the road */
#define SURF_FRICTION 0x48

/* ---- tyres --------------------------------------------------------------- */

/* The peak slip at a quarter of the car's weight is the same for every wheel
 * with the same tyre: kept from one wheel to the next. */
typedef struct { uint32_t tyre; double slip; } CarPeak;

/* A friction scale from its table, 1 + (y - 1) * weight, less 1: what the sum
 * wants. */
static __declspec(noinline) __m128 car_scale_term(const void *table, __m128 x, float weight)
{
    const float y = (float)FloatTable_Interpolate(table, x);
    const float v = (float)Float_Lerp(1.0, y, weight);
    return NM_SUB(NM_LD(&v), CAR_ONE);
}

/* a weight times the surface's: 0 leaves its scale at exactly 1 */
static __forceinline float car_weight(uint32_t tuning, const NmSlot *surface)
{
    __m128 v = _mm_setzero_ps();
    float w;
    NM_SLOT_L(v, *surface);
    NM_ST(&w, NM_MUL(v, NM_M(&NM_K(tuning))));
    return w;
}
#define CAR_IS_ZERO(f)  (!(nm_bits(&(f)) << 1))

/* CCarDynamics_UpdateTyreThermal (0x000E00B0, thiscall: car; wheel, dt): heat
 * from rolling and sliding into the three zones of the tread and the core,
 * cooling by the air, pressure and wear, and the two friction scales the grip
 * is multiplied with. */
static void car_tyre_thermal(float *car, float *w, const float *surface, const CarTime *t, CarPeak *peak)
{
    const uint32_t tyre_va = CU(w, CWH_TYRE);
    const float *tyre = NM_F(tyre_va);
    const uint32_t wears = CU(car, CAR_WEAR_MODE);
    __m128 v = _mm_setzero_ps(), a = v, b = v, c = v, hot = v, d0 = v, d1 = v, d2 = v, mean = v, f, corerate, cool = v;
    NmSlot grip, load;                  /* the surface's own friction; the load on the tyre */
    float sine, camber_abs, camber_x, temp, ratio, speed, rate0, rate1, rate2, heat, core, flow, pressure;
    float r[3];

    NM_SLOT_ST(grip, surface ? NM_LD(CP(surface, SURF_FRICTION)) : CAR_ONE);

    /* sine of the camber: the wheel's up vector against the ground's normal */
    NM_L(a, CP(w, CWH_NORMAL + 8)); a = NM_MUL(a, NM_M(CP(w, CWH_UP + 8)));
    NM_L(b, CP(w, CWH_NORMAL + 4)); b = NM_MUL(b, NM_M(CP(w, CWH_UP + 4))); a = NM_ADD(a, b);
    NM_L(b, CP(w, CWH_NORMAL + 0)); b = NM_MUL(b, NM_M(CP(w, CWH_UP + 0))); a = NM_ADD(a, b);
    NM_ST(&sine, a);
    if ((int32_t)CU(w, CWH_SLIDE_LONG) > 0)
        a = NM_SUB(_mm_setzero_ps(), a);
    NM_ST(&camber_abs, a);

    /* the tuning's two camber offsets: one grows with the camber, one is fixed */
    {
        const double side = *Float_SignOf(CP(w, CWH_SIDE));
        const double leans = -RECOMP_FP_PC(side * CF(w, CWH_CAMBER));       /* exact: side is 1 or -1 */
        const float most = (float)RECOMP_FP_PC((double)NM_K(G_CAMBER_OFFSET) * NM_K(K_RAD));
        const float fixed = (float)RECOMP_FP_PC((double)NM_K(G_CAMBER_HACK) * NM_K(K_RAD));
        const float grows = (float)Float_RangeMap(leans, NM_K(G_CAMBER_FRIC0), NM_K(G_CAMBER_FRIC1), 0.0, most);
        camber_x = (float)RECOMP_FP_PC(sine - RECOMP_FP_PC(side * grows));
        camber_x = (float)RECOMP_FP_PC(camber_x - RECOMP_FP_PC(side * fixed));
    }

    NM_L(mean, CP(w, CWH_TEMP + 8));
    mean = NM_ADD(mean, NM_M(CP(w, CWH_TEMP + 4)));
    mean = NM_ADD(mean, NM_M(CP(w, CWH_TEMP + 0)));
    mean = NM_MUL(mean, NM_M(&NM_K(0x0048C6B0u)));
    mean = NM_ADD(mean, NM_M(CP(w, CWH_TEMP_CORE)));
    NM_ST(&temp, mean);

    /* slip against the slip of most grip, that at this load brought to that at
     * the car's own weight */
    v = NM_LD(CP(w, CWH_LOAD));
    v = NM_ADD(v, NM_M(CP(w, CWH_LOAD_AERO)));
    NM_SLOT_ST(load, v);
    ratio = (float)TyreFrictionCurve_GetPeakSlip(CP(tyre, CTY_CURVE), &load.f);
    if (peak->tyre != tyre_va) {
        float quarter;
        NM_ST(&quarter, NM_MUL(NM_LD(CP(car, CAR_MASS)), NM_M(&NM_K(0x0049A340u))));
        peak->slip = TyreFrictionCurve_GetPeakSlip(CP(tyre, CTY_CURVE), &quarter);
        peak->tyre = tyre_va;
    }
    ratio = (float)RECOMP_FP_PC(RECOMP_FP_PC(ratio / peak->slip) * CF(w, CWH_SLIP));

    /* the speed of the contact point */
    NM_L(a, CP(w, CWH_POINT + 0)); NM_ST(r + 0, NM_SUB(a, NM_M(CP(car, CAR_POSITION + 0))));
    NM_L(a, CP(w, CWH_POINT + 4)); NM_ST(r + 1, NM_SUB(a, NM_M(CP(car, CAR_POSITION + 4))));
    NM_L(a, CP(w, CWH_POINT + 8)); NM_ST(r + 2, NM_SUB(a, NM_M(CP(car, CAR_POSITION + 8))));
    Frame_VelocityAtOffset3(CP(car, CAR_FRAME), r, &a, &b, &c);
    a = NM_MUL(a, a);
    b = NM_MUL(b, b);
    c = NM_MUL(c, c);
    v = _mm_sqrt_ss(NM_ADD(NM_ADD(a, b), c));
    NM_ST(&speed, v);

    /* cooling of the three zones toward 70 degrees, more when over the hot mark */
    f = NM_ADD(NM_MUL(v, NM_M(CP(tyre, CTY_COOL_SPEED))), CAR_ONE);
    NM_L(hot, CP(tyre, CTY_HOT));
    NM_L(cool, CP(tyre, CTY_COOL));
#define CAR_ZONE(d, zone)                                                            \
    NM_L(d, &NM_K(0x0049A248u)); d = NM_SUB(d, NM_M(CP(w, CWH_TEMP + 4 * (zone))));  \
    d = NM_MUL(d, f); d = NM_MUL(d, cool);                      \
    NM_L(a, CP(w, CWH_TEMP + 4 * (zone)));                                           \
    if (_mm_comigt_ss(a, hot))                                                       \
        d = NM_SUB(d, NM_MUL(NM_SUB(a, hot), NM_M(CP(tyre, CTY_COOL_HOT))))
    CAR_ZONE(d0, 0); NM_ST(&rate0, d0);
    CAR_ZONE(d1, 1); NM_ST(&rate1, d1);
    CAR_ZONE(d2, 2); NM_ST(&rate2, d2);
#undef CAR_ZONE

    heat = 0.0f;
    core = 0.0f;
    if (surface) {
        const double along = CF(w, CWH_SLIDE_LONG), across = CF(w, CWH_SLIDE_LAT);
        const float slide = (float)RECOMP_FP_PC(car_fsqrt(RECOMP_FP_PC(RECOMP_FP_PC(across * across) + RECOMP_FP_PC(along * along))));
        const int first = _mm_comigt_ss(NM_LD(CP(tyre, CTY_SLIP1)), NM_M(&ratio));
        const float share = (float)(first
            ? Float_RangeMap(ratio, CF(tyre, CTY_SLIP0), CF(tyre, CTY_SLIP1), CF(tyre, CTY_SHARE0), CF(tyre, CTY_SHARE1))
            : Float_RangeMap(ratio, CF(tyre, CTY_SLIP1), CF(tyre, CTY_SLIP2), CF(tyre, CTY_SHARE1), CF(tyre, CTY_SHARE2)));
        const float core_share = (float)Float_RangeMap(ratio, CF(tyre, CTY_CORE_SLIP0), CF(tyre, CTY_CORE_SLIP1),
                                                       CF(tyre, CTY_CORE_SHARE0), CF(tyre, CTY_CORE_SHARE1));
        float by_load, sliding;
        double rolling;
        NM_SLOT_L(v, load);
        v = NM_ADD(NM_MUL(v, NM_M(CP(tyre, CTY_HEAT_BY_LOAD))), CAR_ONE);
        NM_ST(&by_load, v);
        a = NM_ADD(NM_MUL(NM_LD(&slide), NM_M(CP(tyre, CTY_HEAT_BY_SLIDE))), CAR_ONE);
        v = NM_MUL(NM_MUL(v, a), NM_M(&grip.f));
        NM_ST(&sliding, v);
        NM_ST(&core, NM_MUL(NM_MUL(NM_LD(&core_share), v), NM_M(CP(tyre, CTY_CORE_HEAT))));
        rolling = RECOMP_FP_PC(fabs((double)CF(w, CWH_SPEED)) * CF(w, CWH_RADIUS));
        rolling = RECOMP_FP_PC(rolling * by_load);
        rolling = RECOMP_FP_PC(rolling * CF(tyre, CTY_HEAT_ROLL));
        heat = (float)RECOMP_FP_PC(rolling + RECOMP_FP_PC(RECOMP_FP_PC((double)sliding * share) * CF(tyre, CTY_HEAT_SLIDE)));
    }

    /* the camber shifts the heat from one edge of the tread to the other; the
     * core exchanges heat with the air and the zones */
    corerate = NM_SUB(NM_LD(&core), NM_MUL(NM_LD(CP(w, CWH_TEMP_CORE)), NM_M(CP(tyre, CTY_CORE_COOL))));
    NM_L(hot, CP(tyre, CTY_CORE_HOT));
    if (_mm_comigt_ss(mean, hot))
        corerate = NM_SUB(corerate, NM_MUL(NM_SUB(mean, hot), NM_M(CP(tyre, CTY_CORE_COOL_HOT))));
    NM_ST(&core, corerate);
    rate1 = (float)RECOMP_FP_PC((double)heat + rate1);      /* an addss: one sum of floats rounds the same */
    NM_ST(&flow, NM_MUL(NM_LD(CP(w, CWH_TEMP_CORE)), NM_M(CP(tyre, CTY_CORE_FLOW))));
    {
        const double dt = t->dt.f;
        const double full = CF(tyre, CTY_CAMBER_FULL), most = CF(tyre, CTY_CAMBER_SHARE);
        const double lean = Float_RangeMap(camber_x, -full, full, -most, most);
        const double limit = CF(tyre, CTY_CORE_FLOW_MAX), out = limit > flow ? flow : limit;
        double x = RECOMP_FP_PC(RECOMP_FP_PC(RECOMP_FP_PC(lean + 1.0) * heat) + rate0);
        rate0 = (float)x;
        x = RECOMP_FP_PC(RECOMP_FP_PC(RECOMP_FP_PC(1.0 - lean) * heat) + rate2);
        rate2 = (float)x;
        CF(w, CWH_TEMP_CORE) = (float)RECOMP_FP_PC(RECOMP_FP_PC(RECOMP_FP_PC(core - out) * dt) + CF(w, CWH_TEMP_CORE));
        CF(w, CWH_TEMP + 0) = (float)RECOMP_FP_PC(RECOMP_FP_PC(RECOMP_FP_PC(rate0 + out) * dt) + CF(w, CWH_TEMP + 0));
        CF(w, CWH_TEMP + 4) = (float)RECOMP_FP_PC(RECOMP_FP_PC(RECOMP_FP_PC(rate1 + out) * dt) + CF(w, CWH_TEMP + 4));
        CF(w, CWH_TEMP + 8) = (float)RECOMP_FP_PC(RECOMP_FP_PC(RECOMP_FP_PC(rate2 + out) * dt) + CF(w, CWH_TEMP + 8));
    }

    /* pressure follows the absolute temperature (Kelvin from Fahrenheit) */
    NM_L(f, &NM_K(0x0049A2F0u));
    NM_L(c, &NM_K(0x0049A2ECu));
    a = NM_ADD(NM_MUL(mean, f), c);
    NM_L(b, CP(w, CWH_COLD_TEMP));
    b = NM_ADD(NM_MUL(b, f), c);
    a = NM_MUL(NM_DIV(a, b), NM_M(CP(w, CWH_COLD_PRESSURE)));
    NM_L(b, CP(w, CWH_PRESSURE));
    a = NM_SUB(a, b);
    a = NM_MUL(NM_MUL(a, NM_M(CP(tyre, CTY_PRESSURE_RATE))), NM_M(&t->dt.f));
    a = NM_ADD(a, b);
    NM_ST(&pressure, a);
    CF(w, CWH_PRESSURE) = pressure;

    /* With wear off the rate is multiplied by 0 and the wear held in [0, 0]:
     * a wear of +0 stays, and neither table matters. */
    if (wears | CU(w, CWH_WEAR) | ((nm_bits(&heat) & 0x7F800000u) == 0x7F800000u)) {
        const __m128 limit = wears ? CAR_ONE : _mm_setzero_ps();
        const float by_pressure = (float)car_table(CP(tyre, CTY_WEAR_BY_PRESSURE), NM_LD(&pressure));
        double x = car_table(CP(tyre, CTY_WEAR_BY_TEMP), NM_LD(&temp));
        float rate;
        x = RECOMP_FP_PC(x * by_pressure);
        x = RECOMP_FP_PC(x * heat);
        rate = (float)RECOMP_FP_PC(x * CF(tyre, CTY_WEAR_RATE));
        a = NM_MUL(NM_MUL(NM_LD(&rate), limit), NM_M(&t->dt.f));
        a = NM_ADD(a, NM_M(CP(w, CWH_WEAR)));
        NM_ST(CP(w, CWH_WEAR), car_clamp(a, _mm_setzero_ps(), limit));
    }

    /* The friction scales. Each is 1 + (table - 1) * weight; the sum adds what
     * each differs from 1 by, so one with weight 0 is left out. */
    if (CU(car, CAR_FIXED_FRICTION)) {
        CU(w, CWH_FRICTION_LAT) = CU(w, CWH_FRICTION);
        CU(w, CWH_FRICTION_LONG) = CU(w, CWH_FRICTION);
        return;
    }
    {
        const uint32_t simplified = CU(car, CAR_SIMPLIFIED);
        const float by_temp = car_weight(G_BY_TEMP, &grip);
        const float by_pressure = car_weight(G_BY_PRESSURE, &grip);
        const float by_wear = car_weight(G_BY_WEAR, &grip);
        const float by_camber = car_weight(G_BY_CAMBER, &grip);
        __m128 sum = car_scale_term(CP(tyre, CTY_BY_SPEED), NM_LD(&speed), grip.f);
        float partial;
        if (!simplified && wears && !CAR_IS_ZERO(by_wear))
            sum = NM_ADD(sum, car_scale_term(CP(tyre, CTY_BY_WEAR), NM_LD(CP(w, CWH_WEAR)), by_wear));
        if (!CAR_IS_ZERO(by_pressure)) {
            NM_ST(&partial, sum);
            sum = car_scale_term(CP(tyre, CTY_BY_PRESSURE), NM_LD(&pressure), by_pressure);
            sum = NM_ADD(sum, NM_M(&partial));
        }
        if (!simplified && !CAR_IS_ZERO(by_temp)) {
            NM_ST(&partial, sum);
            sum = car_scale_term(CP(tyre, CTY_BY_TEMP), NM_LD(&temp), by_temp);
            sum = NM_ADD(sum, NM_M(&partial));
        }
        NM_ST(&partial, sum);
        a = b = _mm_setzero_ps();
        if (!CAR_IS_ZERO(by_camber)) {
            NmSlot lat;
            NM_SLOT_ST(lat, car_scale_term(CP(tyre, CTY_LAT_BY_CAMBER), NM_LD(&camber_abs), by_camber));
            b = car_scale_term(CP(tyre, CTY_LONG_BY_CAMBER), NM_LD(&camber_abs), by_camber);
            NM_SLOT_L(a, lat);
        }
        a = NM_MUL(NM_ADD(NM_ADD(a, NM_M(&partial)), CAR_ONE), NM_M(CP(w, CWH_FRICTION)));
        NM_ST(CP(w, CWH_FRICTION_LAT), a);
        b = NM_MUL(NM_ADD(NM_ADD(b, NM_M(&partial)), CAR_ONE), NM_M(CP(w, CWH_FRICTION)));
        NM_ST(CP(w, CWH_FRICTION_LONG), b);
    }
}

/* CCarDynamics_UpdateTyreConditions (0x000E5CA0, thiscall: car; dt), once a
 * tick: the grip of the racing line, the friction the acceleration limit
 * uses, and the four tyres. */
static void car_tyre_conditions(float *car, const CarTime *t)
{
    const float *curve = NM_F(CU(car, CAR_ACCEL_CURVE));
    const float line = (float)Float_RangeMap(0.0, NM_K(G_LINE_DIST0), NM_K(G_LINE_DIST1), NM_K(G_LINE_SCALE0), NM_K(G_LINE_SCALE1));
    float speed2, lo, hi;
    CarPeak peak = { 0, 0.0 };
    int i;
    __m128 v;
    NM_ST(&speed2, car_length2(CP(car, CAR_VELOCITY)));
    v = NM_LD(&curve[0x10 / 4]); NM_ST(&lo, NM_MUL(v, v));
    v = NM_LD(&curve[0x14 / 4]); NM_ST(&hi, NM_MUL(v, v));
    CF(car, CAR_ACCEL_FRICTION) = (float)Float_RangeMap(speed2, lo, hi, curve[0x08 / 4], curve[0x0C / 4]);
    for (i = 0; i < 4; i++) {
        float *w = CP(car, CAR_WHEELS + i * CWH_SIZE);
        const float *surface = car_wheel_surface(w);
        CF(w, CWH_LINE_FRICTION) = surface && CF(surface, SURF_ROAD) >= NM_K(K_ROUGH) ? line : 1.0f;
        car_tyre_thermal(car, w, surface, t, &peak);
    }
}

/* ---- the integration ------------------------------------------------------ */

/* CCarDynamics_GetState (0x000DA050, thiscall: car; out) */
static __forceinline void car_get_state(const float *car, float *s)
{
    int i;
    for (i = 0; i < 15; i++)                    /* position, rotation, velocity */
        CU(s, i * 4) = CU(car, CAR_POSITION + i * 4);
    for (i = 0; i < 3; i++) {
        CU(s, CST_MOMENTUM + i * 4) = CU(car, CAR_MOMENTUM + i * 4);
        CU(s, CST_ANGULAR + i * 4) = CU(car, CAR_ANGULAR + i * 4);
    }
    CU(s, CST_STEER) = CU(car, CAR_STEER);
    CU(s, CST_STEER_LAGGED) = CU(car, CAR_STEER_LAGGED);
    CU(s, CST_ENGINE_SPEED) = CU(car, CAR_ENGINE_SPEED);
    CU(s, CST_CLUTCH) = CU(car, CAR_CLUTCH);
    for (i = 0; i < 4; i++) {
        const float *w = CP(car, CAR_WHEELS + i * CWH_SIZE);
        CU(s, CST_WHEELS + i * 12 + 0) = CU(w, CWH_HEIGHT);
        CU(s, CST_WHEELS + i * 12 + 4) = CU(w, CWH_SPEED);
        CU(s, CST_WHEELS + i * 12 + 8) = CU(w, CWH_ANGLE);
    }
}

/* CCarDynamics_UpdateWheelSteerAngles (0x000DB260, thiscall: car): the angle of
 * each steered wheel so that all turn about one point (Ackermann), for the
 * steering and for the steering that lags behind it. */
static __forceinline float car_wheel_angle(double turn, const float *side, double base)
{
    const double d = RECOMP_FP_PC(turn - *side);
    return (float)recomp_atan2(RECOMP_FP_PC(base / d), 1.0);
}

static void car_wheel_steer_angles(float *car)
{
    const float steer = CF(car, CAR_STEER), lagged = CF(car, CAR_STEER_LAGGED);
    const int turns = fabs((double)steer) > NM_K(0x0048B250u);
    const int lagged_turns = fabs((double)lagged) > NM_K(0x0048B250u);
    const int same = nm_bits(&steer) == nm_bits(&lagged);
    float base, radius = 0.0f, lagged_radius = 0.0f;
    int i;
    NM_ST(&base, NM_SUB(NM_LD(CP(car, CAR_WHEELS + CWH_SIZE + CWH_ALONG)), NM_M(CP(car, CAR_WHEELS + 2 * CWH_SIZE + CWH_ALONG))));
    if (turns)
        radius = (float)RECOMP_FP_PC(base / recomp_x87_tan(steer));
    if (lagged_turns && !same)
        lagged_radius = (float)RECOMP_FP_PC(base / recomp_x87_tan(lagged));
    for (i = 0; i < 4; i++) {
        float *w = CP(car, CAR_WHEELS + i * CWH_SIZE);
        if (!CU(w, CWH_STEERS))
            continue;
        if (turns)
            CF(w, CWH_STEER) = car_wheel_angle(radius, CP(w, CWH_SIDE), base);
        else
            CU(w, CWH_STEER) = nm_bits(&steer);
        if (same)
            CU(w, CWH_STEER_LAGGED) = CU(w, CWH_STEER);
        else if (lagged_turns)
            CF(w, CWH_STEER_LAGGED) = car_wheel_angle(lagged_radius, CP(w, CWH_SIDE), base);
        else
            CU(w, CWH_STEER_LAGGED) = nm_bits(&lagged);
    }
}

/* CCarDynamics_UpdateDriveSpeed (0x000DBAF0, thiscall: car): the speed of the
 * driven wheels at the gearbox, and with the clutch locked the engine's. */
static void car_drive_speed(float *car)
{
    const uint32_t *driven = &CU(car, CAR_DRIVEN);
    const __m128 half = _mm_set_ss(0.5f);
    __m128 v = NM_ADD(NM_LD(CP(NM_F(driven[1]), CWH_SPEED)), NM_M(CP(NM_F(driven[0]), CWH_SPEED)));
    if (CU(car, CAR_DRIVE_TYPE) == 2) {
        __m128 r = NM_ADD(NM_LD(CP(NM_F(driven[3]), CWH_SPEED)), NM_M(CP(NM_F(driven[2]), CWH_SPEED)));
        r = NM_MUL(NM_MUL(r, NM_M(CP(car, CAR_FINAL_REAR))), half);
        v = NM_MUL(NM_MUL(v, NM_M(CP(car, CAR_FINAL_FRONT))), half);
        v = NM_MUL(NM_ADD(r, v), half);
    } else {
        v = NM_MUL(NM_MUL(v, NM_M(CP(car, CAR_FINAL))), half);
    }
    NM_ST(CP(car, CAR_DRIVE_SPEED), v);
    if (!CU(car, CAR_CLUTCH_SLIPS))
        NM_ST(CP(car, CAR_ENGINE_SPEED), NM_MUL(v, NM_M(CP(car, CAR_GEAR_TABLE + CU(car, CAR_GEAR) * 12))));
}

/* Where the integration writes: a CST_ block, or straight into the car. */
typedef struct {
    float *position, *rotation, *velocity, *momentum, *angular, *steer, *lagged, *engine, *clutch;
    uint8_t *wheels;
    int stride, speed, angle;
} CarTarget;

/* x + rate * dt, the title's sum: dt is loaded, the rate and x are memory */
#define CAR_EULER(reg, x, rate) \
    (NM_L(reg, &t->dt), reg = NM_MUL(reg, NM_M(rate)), reg = NM_ADD(reg, NM_M(x)))

/* CCarDynamics_IntegrateState (0x000DF570, thiscall: car; out, state,
 * derivatives, dt): one Euler step. The target may be the state itself. The new
 * rotation also goes into `rotation`. keep_stops: also zero the speed of a
 * stopped wheel in the state and the derivatives, as the original does; nothing
 * in a substep reads them afterwards. */
static __forceinline void car_integrate(const float *car, const CarTarget *o, NmRot *rotation, float *s, float *d,
                                        const CarTime *t, int keep_stops)
{
    __m128 v = _mm_setzero_ps(), a = v, b = v, c = v, dt = v;
    int i;

    /* velocity from the force, momentum from the torque */
    for (i = 0; i < 3; i++) {
        v = NM_MUL(NM_MUL(NM_LD(CP(d, CDV_FORCE + i * 4)), NM_M(CP(car, CAR_INV_MASS))), NM_M(&t->dt.f));
        NM_ST(o->velocity + i, NM_ADD(v, NM_M(CP(s, CST_VELOCITY + i * 4))));
    }
    for (i = 0; i < 3; i++) {
        CAR_EULER(v, CP(s, CST_MOMENTUM + i * 4), CP(d, CDV_TORQUE + i * 4));
        NM_ST(o->momentum + i, v);
    }

    /* angular velocity, held to 6 rad/s */
    car_mul_mat3(o->angular, CP(car, CAR_WORLD_INV_INERTIA), o->momentum);
    v = car_length2(o->angular);
    if (_mm_comigt_ss(v, _mm_set_ss(36.0f))) {
        float len2;
        double k;
        NM_ST(&len2, v);
        k = RECOMP_FP_PC(NM_K(0x0049A258u) / RECOMP_FP_PC(car_fsqrt(len2)));
        for (i = 0; i < 3; i++)
            o->angular[i] = (float)RECOMP_FP_PC(k * o->angular[i]);
        car_mul_mat3(o->momentum, CP(car, CAR_WORLD_INERTIA), o->angular);
    }

    for (i = 0; i < 3; i++) {
        CAR_EULER(v, CP(s, CST_POSITION + i * 4), o->velocity + i);
        NM_ST(o->position + i, v);
    }
    NM_L(a, &t->dt); a = NM_MUL(a, NM_M(o->angular + 0));
    NM_L(b, &t->dt); b = NM_MUL(b, NM_M(o->angular + 1));
    NM_L(c, &t->dt); c = NM_MUL(c, NM_M(o->angular + 2));
    Mat3_RotateByVectorTo(o->rotation, rotation, CP(s, CST_ROTATION), a, b, c);

    /* steering, and the lagging angle that follows it at a limited rate */
    CAR_EULER(v, CP(s, CST_STEER), CP(d, CDV_STEER_RATE));
    v = Float_ClampAbs(v, NM_LD(CP(car, CAR_STEER_MAX)));
    NM_ST(o->steer, v);
    NM_L(a, CP(s, CST_STEER_LAGGED));
    NM_L(dt, &t->dt);
    v = NM_DIV(NM_SUB(v, a), dt);
    v = Float_ClampAbs(v, NM_LD(CP(car, CAR_STEER_LAG_RATE)));
    v = NM_ADD(NM_MUL(v, dt), a);
    NM_ST(o->lagged, Float_ClampAbs(v, NM_LD(CP(car, CAR_STEER_MAX))));

    CAR_EULER(v, CP(s, CST_ENGINE_SPEED), CP(d, CDV_ENGINE_ACCEL));
    NM_ST(o->engine, v);
    CAR_EULER(v, CP(s, CST_CLUTCH), CP(d, CDV_CLUTCH_RATE));
    NM_ST(o->clutch, car_clamp01(v));

    for (i = 0; i < 4; i++) {
        const float *w = CP(car, CAR_WHEELS + i * CWH_SIZE);
        float *out = (float *)(o->wheels + i * o->stride);
        const float *in = CP(s, CST_WHEELS + i * 12);
        const float *rate = CP(d, CDV_WHEELS + i * CDV_WHEEL_SIZE);
        const float *speed = in + 1, *accel = rate + 1;
        /* a nearly still wheel under the brake stops */
        if (!(fabs((double)*speed) > NM_K(0x00489B70u)) && CF(w, CWH_BRAKE) >= NM_K(0x0048864Cu)) {
            speed = accel = &NM_K(NM_ZERO);
            if (keep_stops) {
                CP(s, CST_WHEELS + i * 12)[1] = 0.0f;
                CP(d, CDV_WHEELS + i * CDV_WHEEL_SIZE)[1] = 0.0f;
            }
        }
        CAR_EULER(v, in + 0, rate + 0);
        NM_L(a, CP(w, CWH_HEIGHT_MIN));
        NM_L(b, CP(w, CWH_HEIGHT_MAX));
        NM_ST(out, car_clamp(v, a, b));
        CAR_EULER(v, speed, accel);
        NM_ST(&CF(out, o->speed), v);
        v = NM_ADD(NM_MUL(v, NM_M(&t->dt.f)), NM_M(in + 2));
        NM_ST(&CF(out, o->angle), Angle_Wrap(v));
    }
}

static __forceinline void car_target_state(CarTarget *o, float *s)
{
    o->position = CP(s, CST_POSITION); o->rotation = CP(s, CST_ROTATION); o->velocity = CP(s, CST_VELOCITY);
    o->momentum = CP(s, CST_MOMENTUM); o->angular = CP(s, CST_ANGULAR); o->steer = CP(s, CST_STEER);
    o->lagged = CP(s, CST_STEER_LAGGED); o->engine = CP(s, CST_ENGINE_SPEED); o->clutch = CP(s, CST_CLUTCH);
    o->wheels = &CB(s, CST_WHEELS); o->stride = 12; o->speed = 4; o->angle = 8;
}

static __forceinline void car_target_car(CarTarget *o, float *car)
{
    o->position = CP(car, CAR_POSITION); o->rotation = CP(car, CAR_ROTATION); o->velocity = CP(car, CAR_VELOCITY);
    o->momentum = CP(car, CAR_MOMENTUM); o->angular = CP(car, CAR_ANGULAR); o->steer = CP(car, CAR_STEER);
    o->lagged = CP(car, CAR_STEER_LAGGED); o->engine = CP(car, CAR_ENGINE_SPEED); o->clutch = CP(car, CAR_CLUTCH);
    o->wheels = &CB(car, CAR_WHEELS); o->stride = CWH_SIZE; o->speed = CWH_SPEED; o->angle = CWH_ANGLE;
}

/* What follows a new state: the tail of CCarDynamics_SetState. */
static void car_state_changed(float *car, const NmRot *rotation)
{
    Frame_UpdateWorldInertia(CP(car, CAR_FRAME), rotation);
    car_wheel_steer_angles(car);
    car_drive_speed(car);
}

/* CCarDynamics_SetState (0x000E58D0, thiscall: car; state) */
static void car_set_state(float *car, const float *s)
{
    NmRot rotation;
    int i;
    car_keep_rotation(&rotation, CP(s, CST_ROTATION));
    for (i = 0; i < 15; i++)
        CU(car, CAR_POSITION + i * 4) = CU(s, i * 4);
    for (i = 0; i < 3; i++) {
        CU(car, CAR_MOMENTUM + i * 4) = CU(s, CST_MOMENTUM + i * 4);
        CU(car, CAR_ANGULAR + i * 4) = CU(s, CST_ANGULAR + i * 4);
    }
    CU(car, CAR_STEER) = CU(s, CST_STEER);
    CU(car, CAR_STEER_LAGGED) = CU(s, CST_STEER_LAGGED);
    CU(car, CAR_ENGINE_SPEED) = CU(s, CST_ENGINE_SPEED);
    CU(car, CAR_CLUTCH) = CU(s, CST_CLUTCH);
    for (i = 0; i < 4; i++) {
        float *w = CP(car, CAR_WHEELS + i * CWH_SIZE);
        CU(w, CWH_HEIGHT) = CU(s, CST_WHEELS + i * 12 + 0);
        CU(w, CWH_SPEED) = CU(s, CST_WHEELS + i * 12 + 4);
        CU(w, CWH_ANGLE) = CU(s, CST_WHEELS + i * 12 + 8);
    }
    car_state_changed(car, &rotation);
}

/* One value of a wheel into its ring of four, and the ring's mean behind it:
 * the value at off, the mean at off + 4, the ring from off + 8 on (for the
 * first group the value lies 4 lower). The slot just written is not loaded as
 * the 8-byte first operand: when it is one of the first two, the sum starts
 * from the derivative instead, which is the same float. */
#define CAR_MEAN(from, value, mean) do {                                             \
    float *ring_ = CP(w, (mean) + 4);                                                \
    const uint32_t v_ = CU(d, from);                                                 \
    CU(w, value) = v_;                                                               \
    ((uint32_t *)ring_)[slot] = v_;                                                  \
    if (early) {                                                                     \
        NM_L(sum, CP(d, from)); sum = NM_ADD(sum, NM_M(ring_ + (slot ^ 1)));         \
    } else {                                                                         \
        NM_L(sum, ring_); sum = NM_ADD(sum, NM_M(ring_ + 1));                        \
    }                                                                                \
    sum = NM_ADD(sum, NM_M(ring_ + 2));                                              \
    sum = NM_ADD(sum, NM_M(ring_ + 3));                                              \
    NM_ST(CP(w, mean), NM_MUL(sum, quarter));                                          \
} while (0)

static __forceinline void car_store_wheels(float *car, const float *d, uint32_t slot, int early)
{
    const __m128 quarter = NM_LD(&NM_K(0x00520694u));
    __m128 sum = _mm_setzero_ps();
    float *w = CP(car, CAR_WHEELS);
    int i;
    d = CP(d, CDV_WHEELS + 8);
    for (i = 0; i < 4; i++, w = CP(w, CWH_SIZE), d = CP(d, CDV_WHEEL_SIZE)) {
        CU(w, CWH_FORCES + 0) = CU(d, 0x00);
        CU(w, CWH_FORCES + 4) = CU(d, 0x04);
        CAR_MEAN(0x08, 0x140, 0x144);
        CAR_MEAN(0x0C, 0x158, 0x15C);
        CAR_MEAN(0x10, 0x170, CWH_LONG_SLIP_MEAN);
        CAR_MEAN(0x14, 0x188, CWH_CAMBER);
        CAR_MEAN(0x18, 0x1A0, CWH_SLIP);
        CU(w, CWH_LOAD) = CU(d, 0x1C);
        CU(w, CWH_SLIDE_LONG) = CU(d, 0x20);
        CU(w, CWH_SLIDE_LONG + 4) = CU(d, 0x24);
        CU(w, CWH_SLIDE_LAT) = CU(d, 0x28);
    }
}

/* CCarDynamics_StoreForcesAndAverages (0x000DF310, thiscall: car; derivatives) */
static void car_store_forces(float *car, const float *d)
{
    const uint32_t slot = CB(car, CAR_RING);
    __m128 inv = NM_LD(CP(car, CAR_INV_MASS));
    int i;
    for (i = 0; i < 3; i++)
        NM_ST(CP(car, CAR_ACCEL + i * 4), NM_MUL(NM_LD(CP(d, CDV_FORCE + i * 4)), inv));
    if (slot < 2)
        car_store_wheels(car, d, slot, 1);
    else
        car_store_wheels(car, d, slot, 0);
    CB(car, CAR_RING) = (uint8_t)((slot + 1) & 3);
    CU(car, CAR_ENGINE_ACCEL) = CU(d, CDV_ENGINE_ACCEL);
}

/* CCarDynamics_IntegrateSubstep (0x000E9500, thiscall: car; dt). State and
 * derivatives lie on the guest's stack where the original has them: the
 * derivatives' code reads both, the state through CAR_STATE_PTR. That pointer
 * keeps showing the state before the step while the tyres are put back on the
 * surface; nothing there reads it, so the step goes straight into the car.
 * g_esp is where the caller's call would have pushed dt. */
static void car_integrate_substep(uint32_t car_va, float *car, const CarTime *t)
{
    const uint32_t sp = g_esp, frame = sp - 8;
    const uint32_t state = frame - 0x188, derivatives = frame - 0xF4;
    CarTarget out;
    NmRot rotation;
    CU(car, CAR_STATE_PTR) = state;
    car_get_state(car, NM_F(state));
    g_esp = frame - 0x190;
    car_call_ComputeDerivatives(car_va, derivatives, t);
    car_target_car(&out, car);
    car_integrate(car, &out, &rotation, NM_F(state), NM_F(derivatives), t, 0);
    car_state_changed(car, &rotation);
    car_call_KeepTyresOnSurface(car_va);
    car_store_forces(car, NM_F(derivatives));
    CU(car, CAR_STATE_PTR) = 0;
    g_esp = sp;
}

/* ---- after a substep ------------------------------------------------------ */

/* CCarDynamics_UpdateTurbo (0x000DF980, thiscall: car; dt): the turbine follows
 * the engine's power, the boost the turbine; a closed throttle dumps it. */
static void car_turbo(uint32_t car_va, float *car, const CarTime *t)
{
    __m128 v, throttle, old;
    float power, target;
    if (!CU(car, CAR_HAS_TURBO))
        return;
    throttle = car_pedal(CB(car, CAR_THROTTLE));
    if (CU(car, CAR_TURBO_DUMPED)) {
        if (_mm_comigt_ss(throttle, NM_M(&NM_K(K_FIVE_HUNDREDTHS))))
            CU(car, CAR_TURBO_DUMPED) = 0;
    } else if (_mm_comilt_ss(throttle, NM_LD(&NM_K(0x00486F10u))) && !CU(car, CAR_REV_CUT) && !CU(car, CAR_SPUTTER)) {
        CU(car, CAR_TURBO_DUMPED) = 1;
        car_call_NotifyTurboDump(car_va);
    }
    if (CU(car, CAR_TURBO_DUMPED)) {
        v = _mm_setzero_ps();
    } else {
        static const uint32_t least = 0x429523D5u, most = 0x45E907FDu;      /* 0.1 and 10 horsepower in watts */
        v = car_clamp(NM_LD(CP(car, CAR_ENGINE_POWER)), NM_LD((const float *)&least), NM_LD((const float *)&most));
    }
    old = NM_LD(CP(car, CAR_TURBO_POWER));
    v = NM_DIV(NM_SUB(v, old), NM_M(CP(car, CAR_TURBO_LAG)));
    v = NM_ADD(NM_MUL(v, NM_M(&t->dt.f)), old);
    v = car_clamp(v, _mm_setzero_ps(), NM_LD(CP(car, CAR_TURBO_POWER1)));
    NM_ST(&power, v);
    CF(car, CAR_TURBO_POWER) = power;
    if (CU(car, CAR_TURBO_DUMPED))
        target = NM_K(0x0049A338u);
    else
        target = (float)Float_RangeMap(power, CF(car, CAR_TURBO_POWER0), CF(car, CAR_TURBO_POWER1),
                                       CF(car, CAR_TURBO_BOOST0), CF(car, CAR_TURBO_BOOST1));
    old = NM_LD(CP(car, CAR_TURBO_BOOST));
    v = NM_SUB(NM_LD(&target), old);
    v = NM_MUL(NM_MUL(v, NM_M(&NM_K(K_FIFTEEN))), NM_M(&t->dt.f));
    NM_ST(CP(car, CAR_TURBO_BOOST), NM_ADD(v, old));
}

/* CCarDynamics_UpdateSupercharger (0x000DFAF0, thiscall: car; dt): the boost
 * follows engine speed and throttle. */
static void car_supercharger(float *car, const CarTime *t)
{
    float throttle, full;
    double v;
    if (!CU(car, CAR_HAS_SUPER))
        return;
    throttle = (float)RECOMP_FP_PC((double)(int32_t)CB(car, CAR_THROTTLE) * NM_K(K_BYTE));
    full = (float)Float_RangeMap(CF(car, CAR_ENGINE_SPEED), 0.0, CF(car, CAR_REDLINE),
                                 CF(car, CAR_SUPER_BOOST0), CF(car, CAR_SUPER_BOOST1));
    v = Float_Lerp(CF(car, CAR_SUPER_CLOSED), full, throttle);
    v = RECOMP_FP_PC(v - CF(car, CAR_SUPER_BOOST));
    v = RECOMP_FP_PC(v * NM_K(K_FIFTEEN));
    v = RECOMP_FP_PC(v * t->dt.f);
    CF(car, CAR_SUPER_BOOST) = (float)RECOMP_FP_PC(v + CF(car, CAR_SUPER_BOOST));
}

/* The disturbances (gusts, unsteady slides) are for some cars only. */
static __forceinline int car_is_disturbed(const float *car, uint32_t tuning_on)
{
    uint32_t p;
    if (CU(car, CAR_NO_RANDOM) || !*NM_B(tuning_on) || CU(car, CAR_SIMPLIFIED))
        return 0;
    p = CU(car, CAR_OWNER);
    if (p)
        p = MEM32(p + CCAR_DRIVER);
    return !p || (int32_t)MEM32(p + CDRV_KIND) <= 2;
}

/* A new gust: its force and point, and how long it lasts. Its chance grows
 * with the square of the speed. */
static __declspec(noinline) void car_new_gust(float *car, const CarTime *t)
{
    uint32_t *seed = &CU(car, CAR_RANDOM);
    float speed, share, rate, x;
    double v;
    __m128 k;
    int i;
    NM_ST(&speed, _mm_sqrt_ss(car_length2(CP(car, CAR_VELOCITY))));
    v = Float_RangeMap(speed, NM_K(0x00595440u), NM_K(0x00595444u), 0.0, 1.0);
    share = (float)RECOMP_FP_PC(v * v);
    rate = (float)Float_Lerp(NM_K(0x00595448u), NM_K(0x0059544Cu), share);
    v = RECOMP_FP_PC(Random_NextFloat(seed) * rate);
    if (!(t->dt.f > v))
        return;
    for (i = 0; i < 3; i++)
        CF(car, CAR_GUST_FORCE + i * 4) = (float)Random_NextInRange(seed, NM_K(0x00595458u + i * 8), NM_K(0x0059545Cu + i * 8));
    k = NM_MUL(NM_LD(CP(car, CAR_GRAVITY)), NM_M(CP(car, CAR_MASS)));
    k = NM_MUL(NM_MUL(k, NM_M(&share)), NM_M(&NM_K(0x0049A240u)));
    for (i = 0; i < 3; i++)
        NM_ST(CP(car, CAR_GUST_FORCE + i * 4), NM_MUL(k, NM_M(CP(car, CAR_GUST_FORCE + i * 4))));
    x = (float)Random_NextInRange(seed, NM_K(0x00595470u), NM_K(0x00595474u));
    k = x > 0.0f ? NM_LD(CP(car, CAR_WHEELS + CWH_SIZE + CWH_SIDE)) : NM_SUB(_mm_setzero_ps(), NM_M(CP(car, CAR_WHEELS + CWH_SIDE)));
    NM_ST(CP(car, CAR_GUST_POINT + 0), NM_MUL(k, NM_M(&x)));
    CF(car, CAR_GUST_POINT + 4) = 0.0f;
    x = (float)Random_NextInRange(seed, NM_K(0x00595478u), NM_K(0x0059547Cu));
    k = x > 0.0f ? NM_LD(CP(car, CAR_WHEELS + CWH_ALONG)) : NM_SUB(_mm_setzero_ps(), NM_M(CP(car, CAR_WHEELS + 3 * CWH_SIZE + CWH_ALONG)));
    NM_ST(CP(car, CAR_GUST_POINT + 8), NM_MUL(k, NM_M(&x)));
    x = (float)Float_Lerp(NM_K(0x00595450u), NM_K(0x00595454u), share);
    CF(car, CAR_GUST_LENGTH) = x;
    CF(car, CAR_GUST) = x;
}

/* CCarDynamics_UpdateWindGust (0x000DFB80, thiscall: car; dt) */
static void car_wind_gust(float *car, const CarTime *t)
{
    if (car_is_disturbed(car, G_WIND_ON)) {
        if (!(CU(car, CAR_GUST) << 1))
            car_new_gust(car, t);
        if (CF(car, CAR_GUST) > 0.0f) {
            const __m128 left = NM_SUB(NM_LD(CP(car, CAR_GUST)), NM_M(&t->dt.f));
            CU(car, CAR_GUST_NOW + 0) = CU(car, CAR_GUST_FORCE + 0);
            CU(car, CAR_GUST_NOW + 4) = CU(car, CAR_GUST_FORCE + 4);
            CU(car, CAR_GUST_NOW + 8) = CU(car, CAR_GUST_FORCE + 8);
            NM_ST(CP(car, CAR_GUST), _mm_comigt_ss(_mm_setzero_ps(), left) ? _mm_setzero_ps() : left);
            return;
        }
    }
    CU(car, CAR_GUST_NOW + 0) = CU(car, CAR_GUST_NOW + 4) = CU(car, CAR_GUST_NOW + 8) = 0;
}

/* CCarDynamics_UpdateSlidingInstability (0x000DFEB0, thiscall: car; dt): a tyre
 * that slides on the road grips by turns more and less, for random times. */
static void car_sliding_instability(float *car, const CarTime *t)
{
    int i;
    if (!car_is_disturbed(car, G_SLIDE_ON)) {
        for (i = 0; i < 4; i++)
            CF(car, CAR_WHEELS + i * CWH_SIZE + CWH_SLIDE_SCALE) = 1.0f;
        return;
    }
    for (i = 0; i < 4; i++) {
        float *w = CP(car, CAR_WHEELS + i * CWH_SIZE);
        const float *surface = car_wheel_surface(w);
        const float slides = (float)Float_RangeMap(CF(w, CWH_SLIP), NM_K(0x00595484u), NM_K(0x00595488u), 0.0, 1.0);
        __m128 depth = _mm_setzero_ps(), v;
        float time = CF(w, CWH_SLIDE_TIME);
        if (surface && CF(surface, SURF_ROAD) >= NM_K(K_ROUGH))
            depth = NM_MUL(NM_LD(&NM_K(0x00595498u)), NM_M(&slides));
        v = NM_MUL(NM_LD(CP(w, CWH_SLIDE_PERIOD)), _mm_set_ss(0.5f));
        if (_mm_comige_ss(NM_LD(&time), v)) {
            time = 0.0f;
            if (CF(w, CWH_SLIDE_LEVEL) > 0.0f) {
                CU(w, CWH_SLIDE_LEVEL) = *NM_U(0x0049A33Cu);
            } else {
                const float spread = NM_K(0x00595494u);
                const double mid = Float_Lerp(NM_K(0x0059548Cu), NM_K(0x00595490u), slides);
                const float lo = (float)RECOMP_FP_PC(RECOMP_FP_PC(1.0 - spread) * mid);
                const float hi = (float)RECOMP_FP_PC(RECOMP_FP_PC(spread + 1.0) * mid);
                CU(w, CWH_SLIDE_LEVEL) = *NM_U(0x0048C934u);
                CF(w, CWH_SLIDE_PERIOD) = (float)Random_NextInRange(&CU(car, CAR_RANDOM), lo, hi);
            }
        }
        NM_ST(CP(w, CWH_SLIDE_TIME), NM_ADD(NM_LD(&time), NM_M(&t->dt.f)));
        v = NM_ADD(NM_MUL(depth, NM_M(CP(w, CWH_SLIDE_LEVEL))), CAR_ONE);
        NM_ST(CP(w, CWH_SLIDE_SCALE), v);
    }
}

/* CCarDynamics_UpdateAfterSubstep (0x000E5A00, thiscall: car; dt) */
static void car_after_substep(uint32_t car_va, float *car, const CarTime *t)
{
    const uint32_t owner = CU(car, CAR_OWNER);
    const int local = !owner || !MEM32(owner + CCAR_REMOTE);
    double air = 0.0;
    __m128 v = _mm_setzero_ps(), k = v, old = v;
    int i;
    if (local) {
        float speed;
        car_turbo(car_va, car, t);
        car_supercharger(car, t);
        NM_ST(&speed, _mm_sqrt_ss(car_length2(CP(car, CAR_VELOCITY))));
        air = RECOMP_FP_PC(RECOMP_FP_PC((double)NM_K(0x0056A504u) * speed) + *(const double *)XBOX_PTR(0x00486E60u));
    }
    car_wind_gust(car, t);
    car_sliding_instability(car, t);
    for (i = 0; i < 4; i++) {
        float *w = CP(car, CAR_WHEELS + i * CWH_SIZE);
        if (local) {
            /* the brake disc: heated by torque times speed, cooled by the air */
            const double was = CF(w, CWH_BRAKE_HEAT);
            double x = RECOMP_FP_PC((double)CF(w, CWH_HEAT_RATE) * CF(w, CWH_BRAKE_TORQUE));
            float gain, heat;
            x = RECOMP_FP_PC(x * fabs((double)CF(w, CWH_SPEED)));
            gain = (float)RECOMP_FP_PC(x * NM_K(0x0056A4FCu));
            x = RECOMP_FP_PC(RECOMP_FP_PC((double)gain * t->dt.f) + was);
            x = RECOMP_FP_PC(x - RECOMP_FP_PC(RECOMP_FP_PC(air * RECOMP_FP_PC(NM_K(0x0056A500u) * was)) * t->dt.f));
            heat = (float)x;
            if (0.0 > x)
                heat = 0.0f;
            else if (heat > 1.0f)
                heat = 1.0f;
            CF(w, CWH_BRAKE_HEAT) = heat;
        }
        /* the smoothed slip rises and falls at two rates */
        NM_L(v, &NM_K(K_TENTH));
        v = NM_MUL(v, NM_M(CP(w, CWH_SLIP)));
        NM_L(old, CP(w, CWH_SLIP_SMOOTH));
        k = NM_SUB(v, old);
        if (_mm_comigt_ss(v, old))
            k = NM_MUL(k, NM_M(&NM_K(0x005206E0u)));
        else
            k = NM_MUL(k, NM_M(&NM_K(0x005206DCu)));
        k = NM_ADD(NM_MUL(k, NM_M(&t->dt.f)), old);
        NM_ST(CP(w, CWH_SLIP_SMOOTH), car_clamp01(k));
        /* how fast the mean longitudinal slip changes */
        v = NM_SUB(NM_LD(CP(w, CWH_LONG_SLIP_MEAN)), NM_M(CP(w, CWH_LONG_SLIP_LAST)));
        NM_ST(CP(w, CWH_LONG_SLIP_RATE), NM_MUL(v, NM_M(&t->inv.f)));
        CU(w, CWH_LONG_SLIP_LAST) = CU(w, CWH_LONG_SLIP_MEAN);
    }
    /* once a minute the rounding is taken out of the rotation */
    NM_L(v, &t->dt);
    v = NM_ADD(v, NM_M(CP(car, CAR_ORTHO_TIME)));
    if (_mm_comigt_ss(v, NM_M(&NM_K(0x0048A3CCu)))) {
        Mat3_Orthonormalize(CP(car, CAR_ROTATION));
        v = _mm_setzero_ps();
    }
    NM_ST(CP(car, CAR_ORTHO_TIME), v);
    NM_L(v, &t->dt);
    NM_ST(CP(car, CAR_SINCE_LAUNCH), NM_ADD(v, NM_M(CP(car, CAR_SINCE_LAUNCH))));
}

/* ---- engine, clutch and gearbox ------------------------------------------- */

/* CCarDynamics_UpdateClutchLock (0x000DF200, thiscall: car): a slipping clutch
 * locks when engine and gearbox pass each other; a locked one slips again when
 * the torque is more than it holds. */
static void car_clutch_lock(uint32_t car_va, float *car)
{
    const __m128 engine = NM_LD(CP(car, CAR_ENGINE_SPEED));
    const __m128 shaft = NM_MUL(NM_LD(CP(car, CAR_GEAR_TABLE + CU(car, CAR_GEAR) * 12)), NM_M(CP(car, CAR_DRIVE_SPEED)));
    const uint32_t state = CU(car, CAR_DRIVE_STATE);
    float diff, gear_speed;
    NM_ST(&gear_speed, shaft);
    NM_ST(&diff, NM_SUB(engine, shaft));
    if (CU(car, CAR_CLUTCH_SLIPS)) {
        int lock = 0;
        if (state == CDS_ENGAGED && NM_K(0x0052069Cu) > fabs((double)diff))
            lock = 1;
        else if (state == CDS_ENGAGED || NM_K(0x0049A334u) > CF(car, CAR_CLUTCH))
            lock = (CF(car, CAR_CLUTCH_DIFF) > 0.0f) != (diff > 0.0f);
        if (lock) {
            CF(car, CAR_ENGINE_SPEED) = gear_speed;
            CU(car, CAR_CLUTCH_SLIPS) = 0;
        }
    } else if (state != CDS_ENGAGED && CF(car, CAR_CLUTCH) > 0.0f) {
        const float torque = (float)fabs((double)CF(car, CAR_ENGINE_TORQUE));
        if (torque > car_call_GetClutchCapacity(car_va, torque))
            CU(car, CAR_CLUTCH_SLIPS) = 1;
    }
    CF(car, CAR_CLUTCH_DIFF) = diff;
}

/* CCarDynamics_GetZeroTorqueThrottle (0x000DC1F0, thiscall: car), on the x87:
 * the throttle at which the engine neither pulls nor brakes. */
static double car_zero_torque_throttle(uint32_t car_va, const float *car)
{
    const float speed = CF(car, CAR_ENGINE_SPEED);
    const float closed = (float)car_call_EvalTorqueCurve(car_va + CAR_ENGINE, 0.0f, speed);
    const float open = (float)car_call_EvalTorqueCurve(car_va + CAR_ENGINE, 1.0f, CF(car, CAR_ENGINE_SPEED));
    return Float_RangeMap(0.0, closed, open, 0.0, 1.0);
}

/* CCarDynamics_UpdateRevMatch (0x000E0F50, thiscall: car; dt): the throttle the
 * gearbox gives between two gears. */
static void car_rev_match(uint32_t car_va, float *car, const CarTime *t)
{
    const uint32_t state = CU(car, CAR_DRIVE_STATE);
    const double redline = CF(car, CAR_REDLINE), idle = CF(car, CAR_IDLE_SPEED);
    double v, w;
    float x, y;
    if (state != CDS_REV_MATCH && state != CDS_CLUTCH_OUT)
        return;
    if (CB(car, CAR_SHIFTING)) {
        /* up to the speed the next gear needs at the car's forward speed */
        const float *vel = CP(car, CAR_VELOCITY), *forward = CP(car, CAR_ROTATION + 0x18);
        v = RECOMP_FP_PC((double)vel[2] * forward[2]);
        v = RECOMP_FP_PC(v + RECOMP_FP_PC((double)vel[1] * forward[1]));
        v = RECOMP_FP_PC(v + RECOMP_FP_PC((double)vel[0] * forward[0]));
        v = RECOMP_FP_PC(v * CF(car, CAR_GEAR_TABLE + CU(car, CAR_GEAR_NEXT) * 12));
        v = RECOMP_FP_PC(v * CF(car, CAR_FINAL));
        x = (float)RECOMP_FP_PC(v / CF(NM_F(CU(car, CAR_DRIVEN)), CWH_RADIUS));
        v = redline > x ? x : redline;
        CB(car, CAR_THROTTLE) = 0xFF;
        CF(car, CAR_MATCH_THROTTLE) = 1.0f;
        if (CF(car, CAR_ENGINE_SPEED) < v)
            return;
        CB(car, CAR_SHIFTING) = 0;
        CF(car, CAR_MATCH_THROTTLE) = (float)car_zero_torque_throttle(car_va, car);
        CU(car, CAR_DRIVE_STATE) = CDS_CLUTCH_OUT;
        return;
    }
    NM_ST(&x, NM_MUL(NM_LD(CP(car, CAR_GEAR_TABLE + CU(car, CAR_GEAR) * 12)), NM_M(CP(car, CAR_DRIVE_SPEED))));
    y = (float)Float_RangeMap(x, idle, redline, 0.0, 1.0);
    {
        static const uint32_t near_full = 0x3F733333u;              /* 0.95 */
        const double most = *(const float *)&near_full;
        w = most > y ? y : most;
    }
    v = RECOMP_FP_PC((double)CF(car, CAR_THROTTLE_INPUT) * NM_K(0x0049A2B0u));
    x = (float)RECOMP_FP_PC(v + w);
    x = (float)Float_Clamp(x, 0.0, 1.0);
    v = Float_RangeMap(CF(car, CAR_ENGINE_SPEED), idle, redline, 0.0, 1.0);
    v = RECOMP_FP_PC(x - v);
    x = (float)RECOMP_FP_PC(v * NM_K(0x0049A27Cu));
    NM_ST(&x, car_clamp01(NM_ADD(NM_MUL(NM_LD(&x), NM_M(&t->dt.f)), NM_M(CP(car, CAR_MATCH_THROTTLE)))));
    CF(car, CAR_MATCH_THROTTLE) = x;
    v = Float_Lerp(CF(car, CAR_THROTTLE_INPUT), x, CF(car, CAR_CLUTCH));
    CB(car, CAR_THROTTLE) = (uint8_t)recomp_leaf_002F8078(RECOMP_FP_PC(v * NM_K(0x0048BCECu)));
}

/* A cut of the throttle for a short time: on until it has lasted `longest`. */
static __forceinline void car_throttle_cut(float *car, uint32_t flag, uint32_t time, uint32_t longest, const CarTime *t)
{
    if (!CU(car, flag))
        return;
    if (CF(car, time) > NM_K(longest)) {
        CU(car, flag) = 0;
        return;
    }
    CB(car, CAR_THROTTLE) = 0;
    NM_ST(CP(car, time), NM_ADD(NM_LD(&t->dt.f), NM_M(CP(car, time))));
}

/* CCarDynamics_UpdateRevLimiter (0x000E1130, thiscall: car; dt) */
static void car_rev_limiter(uint32_t car_va, float *car, const CarTime *t)
{
    if (CF(car, CAR_ENGINE_SPEED) > CF(car, CAR_REV_LIMIT)) {
        if (!CU(car, CAR_REV_CUT) && !CU(car, CAR_SIMPLIFIED) && CU(car, CAR_DAMAGE_MODE) == 2) {
            float level;
            NM_ST(&level, NM_ADD(NM_LD(CP(car, CAR_ENGINE_DAMAGE)), NM_M(&NM_K(G_LIMITER_DAMAGE))));
            CF(car, CAR_ENGINE_DAMAGE) = 1.0f > level ? level : 1.0f;
            car_call_DamageUpdateScale(car_va + CAR_ENGINE_DAMAGE, car_va + CAR_ENGINE_DAMAGE_DEF);
        }
        CU(car, CAR_REV_CUT) = 1;
        CF(car, CAR_REV_CUT_TIME) = 0.0f;
    }
    car_throttle_cut(car, CAR_REV_CUT, CAR_REV_CUT_TIME, 0x0049A298u, t);
}

/* CCarDynamics_UpdateDamageSputter (0x000E1210, thiscall: car; dt): a damaged
 * engine misses at random. The random number is drawn whatever the damage; a
 * chance of 0 is never above it. */
static void car_damage_sputter(float *car, const CarTime *t)
{
    const float start = NM_K(G_SPUTTER_LEVEL);
    float level;
    NM_ST(&level, car_clamp01(NM_LD(CP(car, CAR_ENGINE_DAMAGE))));
    if (level <= start && start <= 1.0f) {
        CU(car, CAR_RANDOM) = CU(car, CAR_RANDOM) * 0x41C64E6Du + 0x3039u;
    } else {
        const float rate = (float)Float_RangeMap(level, start, 1.0, 0.0, NM_K(G_SPUTTER_RATE));
        const double draw = Random_NextFloat(&CU(car, CAR_RANDOM));
        if (RECOMP_FP_PC((double)rate * t->dt.f) > draw) {
            CU(car, CAR_SPUTTER) = 1;
            CF(car, CAR_SPUTTER_TIME) = 0.0f;
        }
    }
    car_throttle_cut(car, CAR_SPUTTER, CAR_SPUTTER_TIME, 0x0049A29Cu, t);
}

/* CCarDynamics_UpdateNitrous (0x000E12D0, thiscall: car; dt). The original
 * tells 0x00034310 when it goes on or off, which is empty. */
static void car_nitrous(float *car, const CarTime *t)
{
    if (CU(car, CAR_NITROUS_ARMED)
        && _mm_comige_ss(car_pedal(CB(car, CAR_THROTTLE)), NM_M(&NM_K(0x0049A334u)))
        && CF(car, CAR_NITROUS_MIN_SPEED) <= CF(car, CAR_ENGINE_SPEED)
        && CF(car, CAR_ENGINE_SPEED) <= CF(car, CAR_NITROUS_MAX_SPEED)
        && CF(car, CAR_NITROUS_USED) <= CF(car, CAR_NITROUS_LIMIT)) {
        const __m128 dt = NM_LD(&t->dt.f);
        CU(car, CAR_NITROUS_ON) = 1;
        NM_ST(CP(car, CAR_NITROUS_USED), NM_ADD(dt, NM_M(CP(car, CAR_NITROUS_USED))));
        NM_ST(CP(car, CAR_NITROUS_TIME), NM_ADD(dt, NM_M(CP(car, CAR_NITROUS_TIME))));
        return;
    }
    CU(car, CAR_NITROUS_ON) = 0;
    CU(car, CAR_NITROUS_TIME) = 0;
}

/* CCarDynamics_ApplyGimbalLimit (0x000E0D30, thiscall: car; dt): a car that has
 * tipped too far is pushed back by a spring about the horizontal axis square to
 * its up vector. */
static __declspec(noinline) void car_gimbal_push(float *car, const CarTime *t)
{
    const float up = CF(car, CAR_ROTATION + 0x10);
    float *spin = CP(car, CAR_ANGULAR);
    float axis[3], x[3];
    __m128 zero = _mm_setzero_ps(), a, b, c, along, k, damp;
    axis[0] = CF(car, CAR_ROTATION + 0x0C);
    axis[1] = 0.0f;
    axis[2] = CF(car, CAR_ROTATION + 0x14);
    car_normalize(axis);
    /* the horizontal direction turned into the axis, with the products by 0 the
     * original has: they decide the sign of a zero */
    a = NM_LD(axis + 2);
    b = NM_LD(axis + 1);
    c = NM_LD(axis + 0);
    NM_ST(x + 0, NM_SUB(a, NM_MUL(b, zero)));
    NM_ST(x + 1, NM_SUB(NM_MUL(c, zero), NM_MUL(a, zero)));
    NM_ST(x + 2, NM_SUB(NM_MUL(b, zero), c));
#define CAR_ALONG() NM_ADD(NM_ADD(NM_MUL(NM_LD(spin + 1), NM_LD(x + 1)), NM_MUL(NM_LD(spin + 2), NM_LD(x + 2))), \
                           NM_MUL(NM_LD(spin + 0), NM_LD(x + 0)))
    along = CAR_ALONG();
    if (NM_K(0x005954E4u) > up && _mm_comigt_ss(along, zero)) {
        k = NM_MUL(NM_ADD(NM_LD(&NM_K(0x005954F4u)), NM_M(&NM_K(NM_ONE))), along);
        NM_ST(spin + 0, NM_SUB(NM_LD(spin + 0), NM_MUL(k, NM_M(x + 0))));
        NM_ST(spin + 1, NM_SUB(NM_LD(spin + 1), NM_MUL(k, NM_M(x + 1))));
        NM_ST(spin + 2, NM_SUB(NM_LD(spin + 2), NM_MUL(k, NM_M(x + 2))));
        along = CAR_ALONG();
    }
#undef CAR_ALONG
    damp = _mm_comigt_ss(along, zero) ? NM_LD(&NM_K(0x005954ECu)) : NM_LD(&NM_K(0x005954F0u));
    k = NM_MUL(NM_SUB(NM_LD(&NM_K(G_GIMBAL_COS0)), NM_M(&up)), NM_SUB(zero, NM_M(&NM_K(0x005954E8u))));
    k = NM_MUL(NM_SUB(k, NM_MUL(damp, along)), NM_M(&t->dt.f));
    NM_ST(spin + 0, NM_ADD(NM_MUL(k, NM_M(x + 0)), NM_M(spin + 0)));
    NM_ST(spin + 1, NM_ADD(NM_MUL(k, NM_M(x + 1)), NM_M(spin + 1)));
    NM_ST(spin + 2, NM_ADD(NM_MUL(k, NM_M(x + 2)), NM_M(spin + 2)));
    car_mul_mat3(CP(car, CAR_MOMENTUM), CP(car, CAR_WORLD_INERTIA), spin);
}

static __forceinline void car_gimbal_limit(float *car, const CarTime *t)
{
    if (*NM_B(G_GIMBAL_ON) && CF(car, CAR_ROTATION + 0x10) < NM_K(G_GIMBAL_COS0))
        car_gimbal_push(car, t);
}

/* ---- the tick ------------------------------------------------------------- */

/* CCarDynamics_UpdateFuel (0x000E0B70, thiscall: car; dt): use by speed and
 * throttle; without fuel the engine sputters for 30 s and then dies. */
static void car_fuel(float *car, const CarTime *t)
{
    double fuel, least;
    float left = CF(car, CAR_FUEL);
    if (CU(car, CAR_WEAR_MODE)) {                   /* else the use is multiplied by 0 */
        double fastest = NM_K(0x0049A280u), v;
        float throttle, use;
        int i;
        for (i = 0; i < 4; i++) {
            const float *w = CP(car, CAR_WHEELS + i * CWH_SIZE);
            const float speed = (float)fabs(RECOMP_FP_PC((double)CF(w, CWH_RADIUS) * CF(w, CWH_SPEED)));
            if (!(fastest > speed))
                fastest = speed;
        }
        use = (float)RECOMP_FP_PC(RECOMP_FP_PC(fastest * NM_K(0x0049511Cu)) * NM_K(G_FUEL_SCALE));
        NM_ST(&throttle, car_pedal(CB(car, CAR_THROTTLE)));
        v = Float_Lerp(CF(car, CAR_FUEL_RATE0), CF(car, CAR_FUEL_RATE1), throttle);
        v = RECOMP_FP_PC(v * use);                  /* times 1, the wear mode's scale */
        v = RECOMP_FP_PC(v * t->dt.f);
        left = (float)RECOMP_FP_PC(left - v);
    }
    least = CU(car, CAR_SIMPLIFIED) ? (float)*(const double *)XBOX_PTR(0x00487E88u) : 0.0;
    fuel = least > left ? least : left;
    CF(car, CAR_FUEL) = (float)fuel;
    if (fuel != 0.0) {
        CU(car, CAR_DRY_TIME) = 0;
        CU(car, CAR_DRY_NEXT) = 0;
        CU(car, CAR_DRY_CUT) = 0;
    } else if (CF(car, CAR_DRY_TIME) >= NM_K(0x0049A2A4u)) {
        CB(car, CAR_THROTTLE) = 0;
        CU(car, CAR_DRY_CUT) = 0;
    } else {
        __m128 now = NM_ADD(NM_LD(CP(car, CAR_DRY_TIME)), NM_M(&t->dt.f));
        NM_ST(CP(car, CAR_DRY_TIME), now);
        if (_mm_comige_ss(now, NM_M(CP(car, CAR_DRY_NEXT)))) {
            static const uint32_t shortest = 0x3DCCCCCDu;           /* 0.1 */
            CU(car, CAR_DRY_CUT) = !CU(car, CAR_DRY_CUT);
            fuel = Random_NextInRange(&CU(car, CAR_RANDOM), *(const float *)&shortest, 1.0);
            CF(car, CAR_DRY_NEXT) = (float)RECOMP_FP_PC(fuel + CF(car, CAR_DRY_TIME));
        }
    }
}

/* into a shift: the engine is matched to the new gear first */
static __forceinline void car_begin_rev_match(float *car)
{
    CU(car, CAR_DRIVE_STATE) = CDS_REV_MATCH;
    CU(car, CAR_DRIVE_TIMER) = 0;
    CU(car, CAR_MATCH_THROTTLE) = 0;
}

static __forceinline void car_open_clutch(float *car, uint32_t state)
{
    CU(car, CAR_DRIVE_STATE) = state;
    CF(car, CAR_CLUTCH) = 1.0f;
    CU(car, CAR_CLUTCH_SLIPS) = 1;
}

/* A car standing still with no pedal, or for a second already nearly so, is
 * held by the brake. */
static __forceinline void car_hold_still(float *car, float speed2, float spin2, const CarTime *t)
{
    const uint8_t input = CB(car, CAR_INPUT);
    if (1.0f > speed2 && NM_K(0x00489588u) > spin2
        && !CB(car, CAR_C40) && !CB(car, CAR_C42) && !(CB(car, CAR_C43) & 0x10)
        && !CB(car, CAR_THROTTLE) && !CB(car, CAR_HANDBRAKE) && !(input & 0x11)) {
        const __m128 time = NM_ADD(NM_LD(CP(car, CAR_STAND_TIME)), NM_M(&t->dt.f));
        const float *w = CP(car, CAR_WHEELS + CWH_SPEED);
        NM_ST(CP(car, CAR_STAND_TIME), time);
        if (_mm_comigt_ss(time, CAR_ONE)
            || (NM_K(0x0049A2F8u) > speed2 && NM_K(0x0049A2F4u) > spin2
                && 1.0f > CF(w, 0) && 1.0f > CF(w, CWH_SIZE) && 1.0f > CF(w, 2 * CWH_SIZE) && 1.0f > CF(w, 3 * CWH_SIZE)))
            CB(car, CAR_BRAKE) = 0xFF;
    } else {
        CU(car, CAR_STAND_TIME) = 0;
    }
}

/* CCarDynamics_UpdateDriveState (0x000DC2F0, thiscall: car; dt): the gearbox's
 * state machine (CDS_). */
static void car_drive_state(uint32_t car_va, float *car, const CarTime *t)
{
    float speed2, spin2;
    int handbrake;
    __m128 v;
    NM_ST(&speed2, car_length2(CP(car, CAR_VELOCITY)));
    NM_ST(&spin2, car_length2(CP(car, CAR_ANGULAR)));

    if (CU(car, CAR_DRIVE_STATE) == CDS_LOCKED) {
        CB(car, CAR_INPUT) |= 1;
        CF(car, CAR_C58) = 1.0f;
        CU(car, CAR_GEAR_NEXT) = 1;
        CU(car, CAR_GEAR) = 1;
        CF(car, CAR_CLUTCH) = 1.0f;
        CU(car, CAR_CLUTCH_SLIPS) = 1;
        return;
    }
    if (CB(car, CAR_INPUT) & 4) {
        const uint32_t next = CU(car, CAR_GEAR_NEXT);
        if (next < CU(car, CAR_GEARS) - 1) {
            CU(car, CAR_DRIVE_STATE) = CDS_CLUTCH_IN;
            CU(car, CAR_GEAR_NEXT) = next + 1;
            car_call_NotifyGearChange(car_va, next + 1, CU(car, CAR_GEAR), CDS_CLUTCH_IN);
        }
        CB(car, CAR_INPUT) &= ~4;
    }
    if (CB(car, CAR_INPUT) & 8) {
        uint32_t next = CU(car, CAR_GEAR_NEXT);
        if (next) {
            next--;
            CU(car, CAR_DRIVE_STATE) = CDS_CLUTCH_IN;
            if (NM_K(0x0048BFB0u) > speed2 && next > 1)
                next = 1;
            CU(car, CAR_GEAR_NEXT) = next;
            car_call_NotifyGearChange(car_va, next, CU(car, CAR_GEAR), CDS_CLUTCH_IN);
            CB(car, CAR_SHIFTING) = 1;
        }
        CB(car, CAR_INPUT) &= ~8;
    }
    if (CF(car, CAR_IDLE_SPEED) >= CF(car, CAR_ENGINE_SPEED)) {
        car_open_clutch(car, CDS_IDLE);
        CU(car, CAR_ENGINE_SPEED) = CU(car, CAR_IDLE_SPEED);
    }
    handbrake = CB(car, CAR_INPUT) & 1;
    if (handbrake && (CU(car, CAR_DRIVE_TYPE) == 1 || CF(car, CAR_IDLE_SPEED) >= CF(car, CAR_ENGINE_SPEED)
                      || CU(car, CAR_DRIVE_STATE) <= CDS_LAUNCH))
        car_open_clutch(car, CDS_HANDBRAKE);
    car_hold_still(car, speed2, spin2, t);

    switch (CU(car, CAR_DRIVE_STATE)) {
    case CDS_IDLE: {
        const uint32_t automatic = CU(car, CAR_AUTO_LAUNCH), wheels = CU(car, CAR_DRIVE_TYPE) == 2 ? 4 : 2;
        const uint32_t *driven = &CU(car, CAR_DRIVEN);
        const float inv = wheels == 4 ? 0.25f : 0.5f;
        uint32_t i, gear;
        float at, throttle;
        if (automatic == 1) {
            CU(car, CAR_GEAR) = CU(car, CAR_GEAR_NEXT);
            CU(car, CAR_GEAR_NEXT) = car_call_PickGearForSpeed(car_va);
        }
        gear = CU(car, CAR_GEAR_NEXT);
        CU(car, CAR_GEAR) = gear;
        v = _mm_setzero_ps();
        for (i = 0; i < wheels; i++)
            v = NM_ADD(v, NM_M(CP(NM_F(driven[i]), CWH_SPEED)));
        v = NM_MUL(v, NM_M(&inv));
        if (automatic == 1 && gear > 1)
            gear = 1;
        v = NM_MUL(NM_MUL(NM_LD(CP(car, CAR_GEAR_TABLE + gear * 12)), NM_M(CP(car, CAR_FINAL))), v);
        if (_mm_comigt_ss(v, NM_M(CP(car, CAR_IDLE_SPEED)))) {
            car_begin_rev_match(car);
            CB(car, CAR_SHIFTING) = 1;
            CU(car, CAR_SINCE_LAUNCH) = 0;
            return;
        }
        {
            static const uint32_t fifth = 0x3E4CCCCDu;              /* 0.2 */
            at = (float)Float_Lerp(CF(car, CAR_LAUNCH_SPEED0), CF(car, CAR_LAUNCH_SPEED1), *(const float *)&fifth);
        }
        v = car_pedal(CB(car, CAR_THROTTLE));
        NM_ST(&throttle, v);
        at = (float)Float_Lerp(at, CF(car, CAR_LAUNCH_SPEED1), throttle);
        if (_mm_comigt_ss(v, NM_M(&NM_K(K_TENTH))) && CF(car, CAR_ENGINE_SPEED) > at
            && _mm_comigt_ss(NM_LD(&NM_K(K_TENTH)), car_pedal(CB(car, CAR_BRAKE)))) {
            CU(car, CAR_DRIVE_STATE) = CDS_LAUNCH;
            CU(car, CAR_SINCE_LAUNCH) = 0;
        }
        return;
    }
    case CDS_LAUNCH:
        if (!(CF(car, CAR_CLUTCH) <= 0.0f)) {
            if (handbrake || _mm_comigt_ss(car_pedal(CB(car, CAR_BRAKE)), NM_M(&NM_K(K_TENTH))))
                car_open_clutch(car, CDS_IDLE);
            return;
        }
        CU(car, CAR_CLUTCH) = 0;
        CU(car, CAR_DRIVE_STATE) = CDS_ENGAGED;
        return;
    case CDS_CLUTCH_IN:
        CU(car, CAR_CLUTCH_SLIPS) = 1;
        CB(car, CAR_THROTTLE) = 0;
        if (CF(car, CAR_CLUTCH) < 1.0f)
            return;
        CF(car, CAR_CLUTCH) = 1.0f;
        CU(car, CAR_DRIVE_STATE) = CDS_SHIFTING;
        CU(car, CAR_DRIVE_TIMER) = 0;
        return;
    case CDS_SHIFTING:
        v = NM_ADD(NM_LD(&t->dt.f), NM_M(CP(car, CAR_DRIVE_TIMER)));
        NM_ST(CP(car, CAR_DRIVE_TIMER), v);
        CB(car, CAR_THROTTLE) = 0;
        if (_mm_comige_ss(v, NM_MUL(NM_LD(CP(car, CAR_SHIFT_TIME)), NM_M(CP(car, CAR_SHIFT_SCALE))))) {
            CU(car, CAR_GEAR) = CU(car, CAR_GEAR_NEXT);
            car_begin_rev_match(car);
        }
        return;
    case CDS_REV_MATCH:
        v = NM_ADD(NM_LD(&t->dt.f), NM_M(CP(car, CAR_DRIVE_TIMER)));
        NM_ST(CP(car, CAR_DRIVE_TIMER), v);
        if (_mm_comige_ss(v, NM_M(&NM_K(K_FIVE_HUNDREDTHS))) && !CB(car, CAR_SHIFTING))
            CU(car, CAR_DRIVE_STATE) = CDS_CLUTCH_OUT;
        if (_mm_comige_ss(v, NM_M(&NM_K(0x0049511Cu))))
            car_call_NotifyGearChange(car_va, CU(car, CAR_GEAR), CU(car, CAR_GEAR), CDS_CLUTCH_OUT);
        return;
    case CDS_CLUTCH_OUT:
        if (CF(car, CAR_CLUTCH) <= 0.0f) {
            CU(car, CAR_CLUTCH) = 0;
            CU(car, CAR_DRIVE_STATE) = CDS_ENGAGED;
        }
        return;
    case CDS_HANDBRAKE:
        CU(car, CAR_GEAR) = CU(car, CAR_GEAR_NEXT);
        if (handbrake)
            return;
        if (CU(car, CAR_AUTO_LAUNCH) == 1) {
            const uint32_t gear = car_call_PickGearForSpeed(car_va);
            CU(car, CAR_GEAR_NEXT) = gear;
            CU(car, CAR_GEAR) = gear;
        }
        if (CU(car, CAR_GEAR) > 1) {
            car_begin_rev_match(car);
            CB(car, CAR_SHIFTING) = 1;
        } else {
            CU(car, CAR_DRIVE_STATE) = CDS_LAUNCH;
        }
        CU(car, CAR_SINCE_LAUNCH) = 0;
        return;
    default:
        return;
    }
}

/* CCarDynamics_BeginTick (0x000E8320, thiscall: car; dt) */
static void car_begin_tick(uint32_t car_va, float *car, const CarTime *t)
{
    const uint32_t owner = CU(car, CAR_OWNER);
    const uint32_t driver = owner ? MEM32(owner + CCAR_DRIVER) : 0;
    uint32_t simplified = 0;
    if (driver) {
        /* a car nobody here drives, unless its driver is of kind 1; both
         * questions only read, so the second is asked only if it matters */
        const uint32_t kind = MEM32(driver + CDRV_KIND);
        if (kind != 1)
            simplified = (kind != 0 && kind != 3) || MEM32(driver + CDRV_MODE) == 5 || !car_call_IsHumanDriven(driver);
    }
    CU(car, CAR_SIMPLIFIED) = simplified;
    car_fuel(car, t);
    car_drive_state(car_va, car, t);
    if (CB(car, CAR_INPUT) & 2) {
        if (CU(car, CAR_HAS_NITROUS))
            CU(car, CAR_NITROUS_ARMED) = !CU(car, CAR_NITROUS_ARMED);
        CB(car, CAR_INPUT) &= ~2;
    }
    car_tyre_conditions(car, t);
    if (CB(car, CAR_ODOMETER_ON)) {
        const float *w = NM_F(CU(car, CAR_DRIVEN + 12));
        double way = RECOMP_FP_PC((double)CF(w, CWH_RADIUS) * CF(w, CWH_SPEED));
        way = fabs(RECOMP_FP_PC(way * t->dt.f));
        CD(car, CAR_ODOMETER) = RECOMP_FP_PC(way + CD(car, CAR_ODOMETER));
        CD(car, CAR_ODOMETER_TIME) = RECOMP_FP_PC(t->dt.f + CD(car, CAR_ODOMETER_TIME));
    }
}

/* ---- the root ------------------------------------------------------------- */

/* Car_StepPhysics (0x000E9590, thiscall: car; dt, factor): the tick, then as
 * many substeps of at most factor / 240 s as dt needs. */
void Car_StepPhysics(uint32_t car_va, float dt, float factor)
{
    float *car = NM_F(car_va);
    const uint32_t sp = g_esp;
    static const uint32_t tenth = 0x3DCCCCCDu;
    const float longest = *(const float *)&tenth;
    CarTime t;
    uint32_t n;
    int32_t whole;
    double v;
    if (!(longest > dt))
        dt = longest;
    car_time(&t, &dt);
    car_begin_tick(car_va, car, &t);
    v = RECOMP_FP_PC((double)factor * NM_K(0x0049A254u));
    v = RECOMP_FP_PC(dt / v);
    whole = (int32_t)recomp_leaf_002F8078(v);           /* the title's ceil, then its truncation */
    n = (uint32_t)(whole + (whole < v));
    if (n < 1)
        n = 1;
    dt = (float)RECOMP_FP_PC(dt / (double)n);
    car_time(&t, &dt);
    g_esp = sp - 0xC;                   /* the three registers the original saves */
    do {
        car_rev_match(car_va, car, &t);
        car_rev_limiter(car_va, car, &t);
        car_damage_sputter(car, &t);
        car_nitrous(car, &t);
        car_call_UpdateBrakesAndTraction(car_va, &t);
        car_gimbal_limit(car, &t);
        car_integrate_substep(car_va, car, &t);
        car_after_substep(car_va, car, &t);
        car_clutch_lock(car_va, car);
    } while (--n);
    g_esp = sp;
}

/* ---- guest entries -------------------------------------------------------- */

/* What the native code is not proven for: a NaN in the pose or the motion, a
 * wear mode the title leaves its own locals unset for, a ring index outside the
 * ring. Asked before anything is written. */
static __forceinline int car_go_lifted(const float *car)
{
    return !FZ_HOT() || CU(car, CAR_WEAR_MODE) > 1 || CB(car, CAR_RING) > 3 || !nm_no_nan(CP(car, CAR_FRAME), 0x54 / 4);
}

/* One guest entry: the lifted body if asked for or needed, else the native one
 * and `args` bytes of arguments popped (both names in full: the lifter's and the
 * test's tools look for them). `verify` runs the native form: these
 * functions change the car, so the two cannot run one after the other; the
 * comparison is tests/tree_replay. */
#define CAR_ENTRY(entry, lifted, args, ...)                                               \
    extern void lifted(void);                                                        \
    void entry(void)                                                                 \
    {                                                                                \
        const uint32_t car_va = g_ecx;                                               \
        float *car = NM_F(car_va);                                                   \
        const float *arg = NM_F(g_esp + 4);                                          \
        (void)arg;                                                                   \
        if (car_go_lifted(car)) {                                                    \
            lifted();                                                                \
            return;                                                                  \
        }                                                                            \
        nm_x87_enter();                                                              \
        __VA_ARGS__                                                                  \
        g_esp += 4 + (args);                                                         \
    }
#define CAR_ENTRY_DT(entry, lifted, ...)                                             \
    CAR_ENTRY(entry, lifted, 4, { CarTime t; car_time(&t, arg); __VA_ARGS__ })

CAR_ENTRY(nat_000E00B0, sub_000E00B0_gen, 8, {
    CarTime t;
    CarPeak peak = { 0, 0.0 };
    float *w = CP(car, CAR_WHEELS + nm_bits(arg) * CWH_SIZE);
    car_time(&t, arg + 1);
    car_tyre_thermal(car, w, car_wheel_surface(w), &t, &peak);
})
CAR_ENTRY(nat_000DF310, sub_000DF310_gen, 4, { car_store_forces(car, NM_F(nm_bits(arg))); })
CAR_ENTRY(nat_000DF570, sub_000DF570_gen, 16, {
    CarTime t;
    CarTarget out;
    NmRot rotation;
    car_time(&t, arg + 3);
    car_target_state(&out, NM_F(nm_bits(arg)));
    car_integrate(car, &out, &rotation, NM_F(nm_bits(arg + 1)), NM_F(nm_bits(arg + 2)), &t, 1);
})
CAR_ENTRY_DT(nat_000E5A00, sub_000E5A00_gen, { car_after_substep(car_va, car, &t); })
CAR_ENTRY(nat_000DB260, sub_000DB260_gen, 0, { car_wheel_steer_angles(car); })
CAR_ENTRY(nat_000E58D0, sub_000E58D0_gen, 4, { car_set_state(car, NM_F(nm_bits(arg))); })
CAR_ENTRY(nat_000DA050, sub_000DA050_gen, 4, { car_get_state(car, NM_F(nm_bits(arg))); })
CAR_ENTRY_DT(nat_000E5CA0, sub_000E5CA0_gen, { car_tyre_conditions(car, &t); })
CAR_ENTRY_DT(nat_000E0B70, sub_000E0B70_gen, { car_fuel(car, &t); })
CAR_ENTRY_DT(nat_000DFEB0, sub_000DFEB0_gen, { car_sliding_instability(car, &t); })
CAR_ENTRY_DT(nat_000E9500, sub_000E9500_gen, { g_esp += 8; car_integrate_substep(car_va, car, &t); g_esp -= 8; })
CAR_ENTRY_DT(nat_000DC2F0, sub_000DC2F0_gen, { car_drive_state(car_va, car, &t); })
CAR_ENTRY_DT(nat_000E1210, sub_000E1210_gen, { car_damage_sputter(car, &t); })
CAR_ENTRY_DT(nat_000DF980, sub_000DF980_gen, { car_turbo(car_va, car, &t); })
CAR_ENTRY(nat_000DBAF0, sub_000DBAF0_gen, 0, { car_drive_speed(car); })
CAR_ENTRY_DT(nat_000DFB80, sub_000DFB80_gen, { car_wind_gust(car, &t); })
CAR_ENTRY(nat_000DF200, sub_000DF200_gen, 0, { car_clutch_lock(car_va, car); })
CAR_ENTRY_DT(nat_000E8320, sub_000E8320_gen, { car_begin_tick(car_va, car, &t); })
CAR_ENTRY_DT(nat_000E1130, sub_000E1130_gen, { car_rev_limiter(car_va, car, &t); })
CAR_ENTRY_DT(nat_000E0D30, sub_000E0D30_gen, { car_gimbal_limit(car, &t); })
CAR_ENTRY(nat_000DC1F0, sub_000DC1F0_gen, 0, {
    const double v = car_zero_torque_throttle(car_va, car);
    g_fp_top = (g_fp_top + 7) & 7;
    g_fp_stack[g_fp_top] = v;
})
CAR_ENTRY_DT(nat_000E0F50, sub_000E0F50_gen, { car_rev_match(car_va, car, &t); })
CAR_ENTRY_DT(nat_000DFAF0, sub_000DFAF0_gen, { car_supercharger(car, &t); })
CAR_ENTRY_DT(nat_000E12D0, sub_000E12D0_gen, { car_nitrous(car, &t); })
CAR_ENTRY(nat_000E9590, sub_000E9590_gen, 8, { Car_StepPhysics(car_va, arg[0], arg[1]); })
