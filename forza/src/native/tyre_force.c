/* The forces on one car for one evaluation of the physics step: the tree of
 * CCarDynamics_ComputeDerivatives (0x000E9080), from the tyre's grip up. Three
 * calls leave it: the steering and the two drivetrains.
 *
 * How it differs from the original, with the same bits:
 *   - the place and the speed of a wheel's contact are computed once for the
 *     spring and the tyre (nothing they read changes in between);
 *   - the friction scales, the weight and the drift factor once per car;
 *   - one x87 operation on two floats whose result is stored as a float at
 *     once is done in SSE: 53 bits hold enough of a sum, a product, a quotient
 *     or a root of floats for the second rounding to change nothing, and at 24
 *     bits there is no second rounding. Two operations in a row stay on the x87;
 *   - a factor of 1 or -1 is applied to the sign bit.
 *
 * Exact for a car whose state holds no NaN; the guest entries send one that
 * does to the lifted code, and so a car whose four tyres have different
 * friction scales (the title reports that). */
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
#include "drivetrain.h"

/* a float field, an integer field and a byte of a structure by its offset */
#define AT(p, off)   ((p) + (off) / 4)
#define INT(p, off)  (*(uint32_t *)((p) + (off) / 4))
#define BYTE_(p, off) (*((uint8_t *)(p) + (off)))
#define NOINLINE     static __declspec(noinline)
#define SIGN         0x80000000u

/* the title's constants, by guest address */
#define K_GRAVITY    0x0049A240u    /* 9.80665 */
#define K_PER_G      0x0048C540u    /* 1 / 9.80665 */
#define K_QUARTER    0x00489588u
#define K_DEGREE     0x0048C2D0u    /* pi / 180 */
#define K_NEAR_LO    0x004CEAC0u    /* a squared length this near 1 is taken as 1 */
#define K_NEAR_HI    0x0048BCF8u
#define K_NO_LENGTH  0x004CEAD0u
#define G_LIFT_OFF   0x005952E0u    /* gravity's factors: no wheel down */
#define G_PER_WHEEL  0x005952E4u    /* and one for each wheel that is not */
#define G_OVERALL    0x005952DCu
#define G_BRAKE      0x0059535Cu    /* brake friction with ABS off */
#define G_TYRE_TEST  0x005D586Cu    /* byte */

typedef struct { NmSlot v[3]; } TfVec;

/* what does not change between the wheels of a car */
typedef struct {
    float lateral, accel, brake;            /* friction scales */
    double brake_x87;                       /* as the function returns it */
    float quarter_weight;
    float drift;                            /* 0 .. 1 over the drift angle */
} TfCar;

/* a wheel's contact: from the car's position, and its speed */
typedef struct { TfVec r, v; } TfContact;

/* one tyre's load and speeds at the ground */
typedef struct { NmSlot load, along, across, slip; } TfSlip;

/* (float)i for a column of a friction curve */
#define I4(n) { (float)(n), 0.0f }, { (float)((n) + 1), 0.0f }, { (float)((n) + 2), 0.0f }, { (float)((n) + 3), 0.0f }
#define I16(n) I4(n), I4((n) + 4), I4((n) + 8), I4((n) + 12)
#define TF_ITOF_N 128
static const __declspec(align(64)) NmSlot tf_itof[TF_ITOF_N] = {
    I16(0), I16(16), I16(32), I16(48), I16(64), I16(80), I16(96), I16(112)
};
#undef I16
#undef I4

/* r = (a2 * b2 + a1 * b1) + a0 * b0, the order of nearly every dot product
 * here; t is scratch. The a are loaded (movlps), the b are memory operands. */
#define DOT3(r, t, a2, b2, a1, b1, a0, b0) do {                          \
    NM_L(r, a2); r = NM_MUL(r, NM_M(b2));                                \
    NM_L(t, a1); t = NM_MUL(t, NM_M(b1)); r = NM_ADD(r, t);              \
    NM_L(t, a0); t = NM_MUL(t, NM_M(b0)); r = NM_ADD(r, t);              \
} while (0)
/* r = a1 * b1 - a2 * b2 */
#define CROSS(r, t, a1, b1, a2, b2) do {                                 \
    NM_L(r, a1); r = NM_MUL(r, NM_M(b1));                                \
    NM_L(t, a2); t = NM_MUL(t, NM_M(b2)); r = NM_SUB(r, t);              \
} while (0)

/* ---- small helpers ------------------------------------------------------- */

/* The sign bit of -1 where x >= 0 (-0 too) and of 1 below: the title's factor
 * against the motion. */
static __forceinline uint32_t tf_against(uint32_t bits)
{
    return bits > SIGN ? 0u : SIGN;
}

/* x > 0, for an x that has been stored: a float above 0 is an int above 0. */
static __forceinline int tf_positive(const float *x)
{
    return *(const int32_t *)x > 0;
}

/* Float_Clamp (0x000F5800) on registers. maxss and minss return their second
 * operand when the two are equal, which is x here, as in the original. */
static __forceinline __m128 tf_clamp(__m128 x, __m128 a, __m128 b)
{
    if (_mm_comigt_ss(a, b)) { const __m128 t = a; a = b; b = t; }
    return _mm_min_ss(b, _mm_max_ss(a, x));
}

/* XGVec3Normalize (0x0026DCE6) on registers: a vector whose squared length is
 * nearly 1 stays as it is, one without length becomes 0. */
static __forceinline void tf_normalize(__m128 *x, __m128 *y, __m128 *z)
{
    const __m128 len = NM_ADD(NM_ADD(NM_MUL(*x, *x), NM_MUL(*y, *y)), NM_MUL(*z, *z));
    __m128 one = _mm_setzero_ps(), hi = one;
    const __m128 d = NM_SUB(len, NM_M(&NM_K(NM_ONE)));
    NM_L(hi, &NM_K(K_NEAR_HI));
    if (_mm_comige_ss(hi, d) && _mm_comige_ss(d, NM_M(&NM_K(K_NEAR_LO))))
        return;
    if (!_mm_comigt_ss(len, NM_M(&NM_K(K_NO_LENGTH)))) {
        *x = *y = *z = _mm_setzero_ps();
        return;
    }
    NM_L(one, &NM_K(NM_ONE));
    one = NM_DIV(one, _mm_sqrt_ss(len));
    *x = NM_MUL(*x, one);
    *y = NM_MUL(*y, one);
    *z = NM_MUL(*z, one);
}

/* fpatan of two floats, y then x in memory, kept as the double the lifted code
 * keeps. By hand and naked: inline assembler in a C function costs it its
 * registers. The other form rounds where the lifted code does: not after fpatan;
 * the caller rounds the plain root. */
#if defined(_MSC_VER) && defined(_M_IX86)
static __declspec(naked) double __fastcall tf_atan2(const float *yx)
{
    __asm {
        fld     dword ptr [ecx]
        fld     dword ptr [ecx + 4]
        fpatan
        sub     esp, 8
        fstp    qword ptr [esp]
        fld     qword ptr [esp]
        add     esp, 8
        ret
    }
}

static __declspec(naked) double __fastcall tf_sqrt_sum(const float *ab)     /* sqrt(a * a + b * b) */
{
    __asm {
        fld     dword ptr [ecx]
        fmul    st(0), st(0)
        fld     dword ptr [ecx + 4]
        fmul    st(0), st(0)
        faddp   st(1), st(0)
        fsqrt
        ret
    }
}

static __declspec(naked) double __fastcall tf_sqrt(const float *x)
{
    __asm {
        fld     dword ptr [ecx]
        fsqrt
        ret
    }
}
#else
static __forceinline double tf_atan2(const float *yx)
{
    return recomp_atan2(yx[0], yx[1]);
}

static __forceinline double tf_sqrt_sum(const float *ab)
{
    const double a = RECOMP_FP_PC((double)ab[0] * ab[0]), b = RECOMP_FP_PC((double)ab[1] * ab[1]);
    return RECOMP_FP_PC(sqrt(RECOMP_FP_PC(a + b)));
}

static __forceinline double tf_sqrt(const float *x)
{
    return sqrt((double)*x);
}
#endif

/* ---- the friction curves -------------------------------------------------- */

/* The cell of an axis with even steps: trunc(off / step), at most last. The
 * original truncates the exact product; the float product can only differ from
 * it by reaching the next integer, and then it is that integer. off is held to
 * the axis, so the product is far below 2^31. */
NOINLINE uint32_t tf_cell_exact(float off, const float *inv, uint32_t last)
{
    return Uint_Min(nm_ftol_product(&off, inv), last);
}

static __forceinline uint32_t tf_cell(__m128 off, const float *inv, uint32_t last)
{
    const __m128 p = NM_MUL(off, NM_M(inv));
    const uint32_t c = (uint32_t)_mm_cvttss_si32(p);
    if (c >= last)                      /* also where the exact cell is one less: that is last */
        return c == last ? tf_cell_exact(_mm_cvtss_f32(off), inv, last) : last;
    if (c && (c >= TF_ITOF_N || _mm_comieq_ss(p, NM_M(&tf_itof[c].f))))
        return tf_cell_exact(_mm_cvtss_f32(off), inv, last);
    return c;
}

/* The place on an axis (first; +4 last, +8 step, +12 1 / step, +16 count; the
 * loads have an unused field after the first): the cell, and how far into it. */
static __forceinline uint32_t tf_axis(const float *first, const float *end, const float *step, __m128 x, __m128 *held, float *frac)
{
    const uint32_t last = *(const uint32_t *)(step + 2) - 2u;
    __m128 lo = _mm_setzero_ps(), hi = lo;
    uint32_t cell;
    float off;
    NM_L(lo, first);
    NM_L(hi, end);
    /* as integers the bounds compare as the floats do unless one is negative */
    if ((*(const int32_t *)first | *(const int32_t *)end) >= 0 && *(const int32_t *)first <= *(const int32_t *)end)
        x = _mm_min_ss(hi, _mm_max_ss(lo, x));
    else
        x = tf_clamp(x, lo, hi);
    *held = x;
    x = NM_SUB(x, NM_M(first));
    cell = last ? tf_cell(x, step + 1, last) : 0u;
    if (!cell) {                        /* off - 0 * step is off: one operation is left */
        NM_ST(frac, NM_MUL(x, NM_M(step + 1)));
        return 0u;
    }
    NM_ST(&off, x);
    {
        const double k = cell < TF_ITOF_N ? tf_itof[cell].f : (double)cell;
        double v = RECOMP_FP_PC(k * step[0]);
        v = RECOMP_FP_PC(off - v);
        *frac = (float)RECOMP_FP_PC(v * step[1]);
    }
    return cell;
}

/* A friction curve at a load: the two rows around it. */
typedef struct {
    const float *row0, *row1;
    float load, frac;                   /* the load held to the curve's range */
    float peak;                         /* the slip at the peak */
} TfRow;

static __forceinline void tf_row(TfRow *r, const float *curve, __m128 load)
{
    __m128 held;
    const uint32_t cell = tf_axis(curve, curve + 3, curve + 4, load, &held, &r->frac);
    NM_ST(&r->load, held);
    r->row0 = AT(curve, TF_CURVE_ROW) + cell * (TF_CURVE_ROW_SIZE / 4);
    r->row1 = r->row0 + TF_CURVE_ROW_SIZE / 4;
    r->peak = (float)Float_Lerp(r->row0[0], r->row1[0], r->frac);
}

/* The friction at a slip, between the two rows. */
static __forceinline double tf_friction(const TfRow *r, const float *curve, __m128 slip)
{
    const float *s = AT(curve, TF_CURVE_SLIP);
    __m128 held;
    float frac, a, b;
    const uint32_t c = tf_axis(s, s + 1, s + 2, slip, &held, &frac);
    a = (float)Float_Lerp(r->row0[2 + c], r->row0[3 + c], frac);
    b = (float)Float_Lerp(r->row1[2 + c], r->row1[3 + c], frac);
    return Float_Lerp(a, b, r->frac);
}

/* ---- the tyre ------------------------------------------------------------- */

/* A spinning driven wheel (CF_LIMIT_SPIN): the wheel's speed goes to where the
 * tyre is at its peak, in the wheel and in the step's saved state. */
NOINLINE void tf_limit_spin(const float *car, float *w, uint32_t wheel, uint32_t against, float *slip, float *abs_slip)
{
    const float dir = against ? -1.0f : 1.0f;
    uint32_t p;
    __m128 x0, x1;
    if (!_mm_comigt_ss(NM_LD(slip), NM_LD(&NM_K(NM_ONE)))
        || !_mm_comige_ss(NM_MUL(NM_LD(&dir), NM_LD(AT(w, TF_SPIN))), NM_LD(&NM_K(NM_ZERO))))
        return;
    if (INT(car, CF_DRIVEN_WHEELS) != 2u && wheel != INT(car, CF_DRIVEN_A) && wheel != INT(car, CF_DRIVEN_B))
        return;
    x1 = NM_DIV(NM_LD(&NM_K(NM_ONE)), NM_LD(slip));
    x0 = NM_MUL(NM_SUB(x1, NM_LD(&NM_K(NM_ONE))), NM_LD(&dir));
    x1 = NM_MUL(x1, NM_LD(abs_slip));
    x0 = NM_MUL(NM_MUL(x0, NM_LD(abs_slip)), NM_LD(AT(w, TF_SPIN_SHARE)));
    NM_ST(abs_slip, x1);
    NM_ST(AT(w, TF_SPIN), NM_ADD(x0, NM_LD(AT(w, TF_SPIN))));
    *slip = 1.0f;
    p = INT(car, CF_SPIN_STATE);
    if (p) {
        float *at = NM_F(p + 0x68u + INT(w, TF_INDEX) * 12u);
        NM_ST(at, NM_ADD(x0, NM_LD(at)));
    }
}

/* CCarDynamics_ComputeTyreGrip (0x000E32E0, thiscall: car; wheel, load, speed
 * along, across and of the slip, &long, &lat). Both slips over the slip at the
 * peak make one length m; each friction curve is read at m, and each force is
 * its slip's share of that friction, against the motion. */
NOINLINE void tf_tyre_grip(const TfCar *k, const float *car, uint32_t wheel, const TfSlip *in, float *out_long, float *out_lat)
{
    float *const w = NM_F(wheel);
    const float *const tyre = NM_F(INT(w, TF_TYRE));
    const float *const curve_a = AT(tyre, TF_TYRE_CURVE_LONG), *const curve_b = AT(tyre, TF_TYRE_CURVE_LAT);
    const float *const s = NM_F(SurfaceType_Get(BYTE_(w, TF_SURFACE)));
    const uint32_t along = nm_bits(&in->along.f), across = nm_bits(&in->across.f), slip = nm_bits(&in->slip.f);
    const uint32_t neg_long = tf_against(slip), neg_lat = tf_against(across);
    __m128 a = _mm_setzero_ps(), b = a, m = a;
    TfRow ra, rb;
    float dir[2];                               /* |across|, |along| */
    float len[2];                               /* the two slips over their peaks: lateral, longitudinal */
    float abs_slip, scale, scale_a, scale_b, den, root, inv, f;
    double fa, fb;
    *(uint32_t *)&dir[0] = across & ~SIGN;
    *(uint32_t *)&dir[1] = along & ~SIGN;
    *(uint32_t *)&abs_slip = slip & ~SIGN;

    NM_L(a, AT(s, 0x44));
    a = NM_MUL(a, NM_M(AT(w, TF_GRIP_WEAR)));
    a = NM_MUL(a, NM_M(AT(w, TF_GRIP)));
    NM_ST(&scale, a);
    b = NM_LD(AT(w, TF_GRIP_LONG));             /* not movlps: the pedal's, next to it, was stored a moment ago */
    b = NM_MUL(b, NM_M(AT(w, TF_GRIP_PEDAL)));
    b = NM_MUL(b, a);
    NM_ST(&scale_a, b);
    fa = RECOMP_FP_PC((double)k->lateral * *AT(w, TF_GRIP_LAT));
    scale_b = (float)RECOMP_FP_PC(fa * scale);

    NM_SLOT_L(m, in->load);
    tf_row(&ra, curve_a, m);
    if (!((INT(curve_a, 0x00) ^ INT(curve_b, 0x00)) | (INT(curve_a, 0x0C) ^ INT(curve_b, 0x0C)) | (INT(curve_a, 0x10) ^ INT(curve_b, 0x10))
          | (INT(curve_a, 0x14) ^ INT(curve_b, 0x14)) | (INT(curve_a, 0x18) ^ INT(curve_b, 0x18)))) {
        rb.row0 = curve_b + (ra.row0 - curve_a);    /* both curves have the same loads */
        rb.row1 = rb.row0 + TF_CURVE_ROW_SIZE / 4;
        *(uint32_t *)&rb.load = nm_bits(&ra.load);
        *(uint32_t *)&rb.frac = nm_bits(&ra.frac);
        rb.peak = (float)Float_Lerp(rb.row0[0], rb.row1[0], rb.frac);
    } else {
        NM_SLOT_L(m, in->load);
        tf_row(&rb, curve_b, m);
    }

    /* A loose surface moves the peak and the grip by its share, +0x4C. With
     * none both factors are 1 + (x - 1) * 0 = 1; x is finite when the peak is
     * an ordinary number. */
    fa = ra.peak;
    *(uint32_t *)&den = nm_bits(&rb.peak);
    if (BYTE_(NM_U(G_TYRE_TEST), 0) || nm_bits(AT(s, 0x4C)) || nm_bits(&rb.peak) - 0x30000000u > 0x40000000u) {
        const float *const data = NM_F(INT(w, TF_TYRE));
        const int test = BYTE_(NM_U(G_TYRE_TEST), 0);
        const float *const slip0 = test ? AT(data, TF_TYRE_TEST_SLIP) : &NM_K(NM_ONE);
        const float *const force0 = test ? AT(data, TF_TYRE_TEST_FORCE) : &NM_K(NM_ONE);
        const float *const force1 = test ? AT(s, 0x50) : &NM_K(NM_ONE);
        float slip1, by;
        NM_ST(&slip1, NM_DIV(NM_MUL(NM_LD(test ? AT(s, 0x58) : AT(s, 0x54)), NM_LD(&NM_K(K_DEGREE))), NM_LD(&rb.peak)));
        by = (float)Float_Lerp(*slip0, slip1, *AT(s, 0x4C));
        fb = Float_Lerp(*force0, *force1, *AT(s, 0x4C));
        den = (float)RECOMP_FP_PC((double)by * rb.peak);
        scale_a = (float)RECOMP_FP_PC(fb * scale_a);
        scale_b = (float)RECOMP_FP_PC(fb * scale_b);
        fa = RECOMP_FP_PC((double)by * ra.peak);
    }
    fb = RECOMP_FP_PC((double)abs_slip / (dir[1] > 6.0f ? (double)dir[1] : 6.0));
    len[1] = (float)RECOMP_FP_PC(fb / fa);
    if (INT(car, CF_LIMIT_SPIN))
        tf_limit_spin(car, w, wheel, neg_long, &len[1], &abs_slip);

    /* the slip angle over its peak; near standstill a straight line instead */
    NM_SLOT_L(a, in->along);
    a = NM_MUL(a, a);
    NM_SLOT_L(b, in->across);
    b = NM_MUL(b, b);
    a = NM_ADD(a, b);
    if (_mm_comigt_ss(a, NM_M(&NM_K(NM_ONE)))) {
        len[0] = (float)RECOMP_FP_PC(tf_atan2(dir) / den);
    } else {
        float line;
        NM_ST(&line, NM_MUL(NM_LD(&dir[0]), NM_LD(&NM_K(0x0049A270))));
        if (_mm_comigt_ss(NM_LD(&NM_K(0x0049A350)), a)) {
            len[0] = line;
        } else {
            float t, angle;
            double v;
            NM_ST(&t, a);
            v = RECOMP_FP_PC(tf_sqrt(&t));
            v = RECOMP_FP_PC(v - NM_K(0x0049A268));
            t = (float)RECOMP_FP_PC(v * NM_K(0x0049A34C));
            angle = (float)RECOMP_FP_PC(tf_atan2(dir) / den);
            len[0] = (float)Float_Lerp(line, angle, t);
        }
    }

    root = (float)tf_sqrt_sum(len);
    {
        static const NmSlot least = { 1e-4f, 0.0f };    /* 0x38D1B717, in the title's code */
        NM_SLOT_L(m, least);
        m = _mm_max_ss(m, NM_M(&root));
    }
    NM_ST(AT(w, TF_SLIP_LENGTH), m);
    NM_L(a, &NM_K(NM_ONE));
    NM_ST(&inv, NM_DIV(a, m));
    a = NM_MUL(m, NM_M(&ra.peak));
    b = NM_MUL(m, NM_M(&rb.peak));

    fa = tf_friction(&ra, curve_a, a);
    fa = RECOMP_FP_PC(fa * RECOMP_FP_PC((double)len[1] * inv));
    fa = RECOMP_FP_PC(fa * ra.load);
    f = (float)RECOMP_FP_PC(fa * scale_a);
    INT(w, TF_FORCE_LONG) = *(uint32_t *)out_long = nm_bits(&f) ^ neg_long;

    fb = tf_friction(&rb, curve_b, b);
    fb = RECOMP_FP_PC(fb * RECOMP_FP_PC((double)len[0] * inv));
    fb = RECOMP_FP_PC(fb * rb.load);
    f = (float)RECOMP_FP_PC(fb * scale_b);
    if ((int32_t)INT(w, TF_INDEX) >= 2) {               /* a drifting car keeps its tail */
        const float rear = (float)Float_RangeMap(fabs(len[0]), *AT(car, CF_SLIDE_SLIP_LO), *AT(car, CF_SLIDE_SLIP_HI),
                                                 *AT(car, CF_SLIDE_GRIP), 1.0);
        fb = Float_Lerp(rear, 1.0, k->drift);
        f = (float)RECOMP_FP_PC(fb * f);
    }
    INT(w, TF_FORCE_LAT) = *(uint32_t *)out_lat = nm_bits(&f) ^ neg_lat;

    fa = Float_Lerp(ra.row0[1], ra.row1[1], ra.frac);
    fa = RECOMP_FP_PC(fa * ra.load);
    *AT(w, TF_LIMIT_LONG) = (float)RECOMP_FP_PC(fa * scale_a);
    fb = Float_Lerp(rb.row0[1], rb.row1[1], rb.frac);
    fb = RECOMP_FP_PC(fb * rb.load);
    *AT(w, TF_LIMIT_LAT) = (float)RECOMP_FP_PC(fb * scale_b);

    /* 0 - (-1 * |x|) for x >= 0 and 0 - (1 * |x|) below: 0 + x */
    INT(w, TF_SLIP_LONG) = nm_bits(&len[1]) ^ neg_long;
    INT(w, TF_SLIP_LAT) = nm_bits(&len[0]) ^ neg_lat;
    a = _mm_setzero_ps();
    NM_ST(AT(w, TF_SPEED_LAT), NM_ADD(a, NM_M(&in->across.f)));
    a = _mm_setzero_ps();
    NM_ST(AT(w, TF_SPEED_LONG), NM_ADD(a, NM_M(&in->along.f)));
    *(uint32_t *)&f = nm_bits(&abs_slip) ^ neg_long ^ SIGN;
    a = _mm_setzero_ps();
    NM_ST(AT(w, TF_SPEED_SLIP), NM_ADD(a, NM_M(&f)));
    BYTE_(w, TF_HAS_FORCES) = 1;
}

/* Where the wheel touches the ground, from the car's position, and how fast
 * that point of the car moves. */
static __forceinline void tf_contact(const float *car, const float *w, TfContact *c)
{
    __m128 x = _mm_setzero_ps(), y = x, z = x, k = x, t = x;
    NM_L(k, AT(w, TF_RADIUS));
    NM_L(x, AT(w, TF_HUB) + 0); NM_L(t, AT(w, TF_STRUT) + 0); x = NM_SUB(NM_SUB(x, NM_MUL(t, k)), NM_M(AT(car, CF_POSITION) + 0));
    NM_L(y, AT(w, TF_HUB) + 1); NM_L(t, AT(w, TF_STRUT) + 1); y = NM_SUB(NM_SUB(y, NM_MUL(t, k)), NM_M(AT(car, CF_POSITION) + 1));
    NM_L(z, AT(w, TF_HUB) + 2); NM_L(t, AT(w, TF_STRUT) + 2); z = NM_SUB(NM_SUB(z, NM_MUL(t, k)), NM_M(AT(car, CF_POSITION) + 2));
    NM_SLOT_ST(c->r.v[0], x);
    NM_SLOT_ST(c->r.v[1], y);
    NM_SLOT_ST(c->r.v[2], z);
    /* v + angular x r, as Frame_GetVelocityAtOffset */
    {
        const float *const v = AT(car, CF_VELOCITY), *const q = AT(car, CF_ANGULAR);
        __m128 a = _mm_setzero_ps(), b = a, d = a;
        NM_L(a, q + 1); a = NM_MUL(a, z); NM_L(t, q + 2); t = NM_MUL(t, y); a = NM_ADD(NM_SUB(a, t), NM_M(v + 0));
        NM_L(b, q + 2); b = NM_MUL(b, x); NM_L(t, q + 0); t = NM_MUL(t, z); b = NM_ADD(NM_SUB(b, t), NM_M(v + 1));
        NM_L(d, q + 0); d = NM_MUL(d, y); NM_L(t, q + 1); t = NM_MUL(t, x); d = NM_ADD(NM_SUB(d, t), NM_M(v + 2));
        NM_SLOT_ST(c->v.v[0], a);
        NM_SLOT_ST(c->v.v[1], b);
        NM_SLOT_ST(c->v.v[2], d);
    }
}

/* CCarDynamics_ComputeWheelDirections (0x000E3150, thiscall: car; normal,
 * wheel, &along, &across): the axle laid into the ground's plane
 * (Vec3_ProjectOntoPlane, 0x000F7450) and made a unit vector, and the
 * direction it rolls in. */
static __forceinline void tf_directions(const float *n, const float *axle, TfVec *along, TfVec *across)
{
    __m128 x = _mm_setzero_ps(), y = x, z = x, d = x, t = x;
    DOT3(d, t, axle + 1, n + 1, axle + 0, n + 0, n + 2, axle + 2);
    NM_L(x, axle + 0); NM_L(t, n + 0); x = NM_SUB(x, NM_MUL(t, d));
    NM_L(y, axle + 1); NM_L(t, n + 1); y = NM_SUB(y, NM_MUL(t, d));
    NM_L(z, axle + 2); NM_L(t, n + 2); z = NM_SUB(z, NM_MUL(t, d));
    tf_normalize(&x, &y, &z);
    NM_SLOT_ST(across->v[0], x);
    NM_SLOT_ST(across->v[1], y);
    NM_SLOT_ST(across->v[2], z);
    NM_L(d, n + 2); d = NM_MUL(d, y); NM_L(t, n + 1); t = NM_MUL(t, z); NM_SLOT_ST(along->v[0], NM_SUB(d, t));
    NM_L(d, n + 0); d = NM_MUL(d, z); NM_L(t, n + 2); t = NM_MUL(t, x); NM_SLOT_ST(along->v[1], NM_SUB(d, t));
    NM_L(d, n + 1); d = NM_MUL(d, x); NM_L(t, n + 0); t = NM_MUL(t, y); NM_SLOT_ST(along->v[2], NM_SUB(d, t));
}

/* The surface's drag at a speed: from lo to hi over the surface's range of
 * speeds, times a ramp from 0 to 4 m/s. The ramp is ((x - 0) / 4) * 1 + 0:
 * a quarter of x exactly. */
static __forceinline float tf_drag(const float *s, uint32_t speed, const float *lo, const float *hi, double load, const float *grip)
{
    const uint32_t abs_bits = speed & ~SIGN;
    const double x = *(const float *)&abs_bits;
    float r = (float)Float_RangeMap(x, *AT(s, 0x60), *AT(s, 0x6C), *lo, *hi);
    double v;
    if (x < 4.0)
        r = (float)RECOMP_FP_PC(RECOMP_FP_PC(x * 0.25) * r);
    v = RECOMP_FP_PC(r * load);
    r = (float)RECOMP_FP_PC(v * *grip);
    *(uint32_t *)&r = nm_bits(&r) ^ tf_against(speed);
    return r;
}

/* Wheel_ClearForces (0x000E3210, cdecl: wheel). */
static __forceinline void tf_clear_forces(float *w)
{
    memset(AT(w, TF_LIMIT_LONG), 0, 0x1B8 - TF_LIMIT_LONG);
    INT(w, TF_SPEED_LAT) = 0;
    INT(w, TF_SPEED_LONG) = 0;
    INT(w, TF_SPEED_SLIP) = 0;
    BYTE_(w, TF_HAS_FORCES) = 0;
}

/* CCarDynamics_ComputeTyreForce (0x000E6A00, thiscall: car; force, torque,
 * wheel) for a wheel on the ground: the speeds of the contact along and across
 * the wheel, the tyre's grip there, the surface's drag, and the two as a force
 * in the world. The torque's force has each part over its friction scale. */
NOINLINE void tf_tyre_force(const TfCar *k, const float *car, uint32_t wheel, const TfContact *c, TfVec *force, TfVec *torque)
{
    float *const w = NM_F(wheel);
    const float *const n = AT(w, TF_NORMAL);
    const float *const s = NM_F(SurfaceType_Get(BYTE_(w, TF_SURFACE)));
    __m128 x = _mm_setzero_ps(), y = x, z = x, d = x, t = x, u = x;
    TfVec along, across, v;                         /* unit vectors; the speed in the ground's plane */
    TfSlip slip;
    NmSlot grip_lat, grip_long;
    float long_, lat, drag_long, drag_lat;

    tf_directions(n, AT(w, TF_AXLE), &along, &across);

    NM_L(t, AT(w, TF_LOAD_AIR));
    NM_SLOT_ST(slip.load, NM_ADD(t, NM_M(AT(w, TF_LOAD))));
    DOT3(d, t, &c->v.v[1].f, n + 1, &c->v.v[0].f, n + 0, n + 2, &c->v.v[2].f);
    NM_SLOT_L(x, c->v.v[0]); NM_L(t, n + 0); x = NM_SUB(x, NM_MUL(t, d));
    NM_SLOT_L(y, c->v.v[1]); NM_L(t, n + 1); y = NM_SUB(y, NM_MUL(t, d));
    NM_SLOT_L(z, c->v.v[2]); NM_L(t, n + 2); z = NM_SUB(z, NM_MUL(t, d));
    NM_SLOT_ST(v.v[0], x);
    NM_SLOT_ST(v.v[1], y);
    NM_SLOT_ST(v.v[2], z);
    DOT3(d, t, &across.v[1].f, &v.v[1].f, &across.v[2].f, &v.v[2].f, &across.v[0].f, &v.v[0].f);
    NM_SLOT_ST(slip.across, d);
    DOT3(d, t, &v.v[1].f, &along.v[1].f, &v.v[2].f, &along.v[2].f, &v.v[0].f, &along.v[0].f);
    NM_SLOT_ST(slip.along, d);
    /* the same against the wheel's own surface */
    NM_L(u, AT(w, TF_RADIUS)); u = NM_MUL(u, NM_M(AT(w, TF_SPIN)));
    NM_SLOT_L(t, along.v[0]); x = NM_SUB(x, NM_MUL(t, u));
    NM_SLOT_L(t, along.v[1]); y = NM_SUB(y, NM_MUL(t, u));
    NM_SLOT_L(t, along.v[2]); z = NM_SUB(z, NM_MUL(t, u));
    NM_SLOT_L(t, along.v[1]); y = NM_MUL(y, t);
    NM_SLOT_L(t, along.v[2]); z = NM_MUL(z, t);
    NM_SLOT_L(t, along.v[0]); x = NM_MUL(x, t);
    y = NM_ADD(NM_ADD(y, z), x);
    NM_SLOT_ST(slip.slip, y);
    NM_L(t, AT(w, TF_SPIN)); t = NM_MUL(t, y);
    INT(w, TF_GRIP_PEDAL) = nm_bits(_mm_comige_ss(t, _mm_setzero_ps()) ? &k->brake : &k->accel);

    tf_tyre_grip(k, car, wheel, &slip, &long_, &lat);

    INT(w, TF_DIR_LONG + 0) = nm_bits(&along.v[0].f);
    INT(w, TF_DIR_LONG + 4) = nm_bits(&along.v[1].f);
    INT(w, TF_DIR_LONG + 8) = nm_bits(&along.v[2].f);
    INT(w, TF_DIR_LAT + 0) = nm_bits(&across.v[0].f);
    INT(w, TF_DIR_LAT + 4) = nm_bits(&across.v[1].f);
    INT(w, TF_DIR_LAT + 8) = nm_bits(&across.v[2].f);

    NM_L(x, AT(w, TF_GRIP));
    NM_SLOT_ST(grip_long, NM_MUL(x, NM_M(AT(w, TF_GRIP_PEDAL))));
    NM_L(x, AT(w, TF_GRIP));
    NM_SLOT_ST(grip_lat, NM_MUL(x, NM_M(&k->lateral)));
    {
        const float load = (float)Float_Lerp(slip.load.f, k->quarter_weight, 0.5);
        drag_long = tf_drag(s, nm_bits(&slip.along.f), AT(s, 0x68), AT(s, 0x74), load, &grip_long.f);
        drag_lat = tf_drag(s, nm_bits(&slip.across.f), AT(s, 0x64), AT(s, 0x70), load, &grip_lat.f);
    }

    /* d along, u across */
    d = NM_ADD(NM_LD(&drag_long), NM_M(&long_));
    u = NM_ADD(NM_LD(&drag_lat), NM_M(&lat));
    NM_SLOT_L(x, along.v[0]); x = NM_MUL(x, d); NM_SLOT_L(t, across.v[0]); t = NM_MUL(t, u); NM_SLOT_ST(force->v[0], NM_ADD(x, t));
    NM_SLOT_L(x, along.v[1]); x = NM_MUL(x, d); NM_SLOT_L(t, across.v[1]); t = NM_MUL(t, u); NM_SLOT_ST(force->v[1], NM_ADD(x, t));
    NM_SLOT_L(x, along.v[2]); x = NM_MUL(x, d); NM_SLOT_L(t, across.v[2]); t = NM_MUL(t, u); NM_SLOT_ST(force->v[2], NM_ADD(x, t));

    NM_L(d, AT(s, 0x78)); d = NM_ADD(NM_MUL(d, NM_M(&drag_long)), NM_M(&long_));
    NM_L(u, AT(s, 0x78)); u = NM_ADD(NM_MUL(u, NM_M(&drag_lat)), NM_M(&lat));
    d = NM_DIV(d, NM_M(&grip_long.f));
    u = NM_DIV(u, NM_M(&grip_lat.f));
    NM_SLOT_L(x, along.v[0]); x = NM_MUL(x, d); NM_SLOT_L(t, across.v[0]); x = NM_ADD(x, NM_MUL(t, u));
    NM_SLOT_L(y, along.v[1]); y = NM_MUL(y, d); NM_SLOT_L(t, across.v[1]); y = NM_ADD(y, NM_MUL(t, u));
    NM_SLOT_L(z, along.v[2]); z = NM_MUL(z, d); NM_SLOT_L(t, across.v[2]); z = NM_ADD(z, NM_MUL(t, u));
    NM_SLOT_L(d, c->r.v[1]); d = NM_MUL(d, z); NM_SLOT_L(t, c->r.v[2]); t = NM_MUL(t, y); NM_SLOT_ST(torque->v[0], NM_SUB(d, t));
    NM_SLOT_L(d, c->r.v[2]); d = NM_MUL(d, x); NM_SLOT_L(t, c->r.v[0]); t = NM_MUL(t, z); NM_SLOT_ST(torque->v[1], NM_SUB(d, t));
    NM_SLOT_L(d, c->r.v[0]); d = NM_MUL(d, y); NM_SLOT_L(t, c->r.v[1]); t = NM_MUL(t, x); NM_SLOT_ST(torque->v[2], NM_SUB(d, t));
}

/* ---- the suspension -------------------------------------------------------- */

/* CCarDynamics_ComputeSpringForce (0x000E2BC0, thiscall: car; force, torque,
 * wheel) for a wheel on the ground: spring, damper, sway bar and bump stop
 * against the ground's normal. 0: no force (the ground is not below the car);
 * force and torque are then not written. */
static __forceinline int tf_spring_force(const float *car, float *w, const TfContact *c, TfVec *force, TfVec *torque)
{
    const float *const n = AT(w, TF_NORMAL), *const up = AT(car, CF_UP);
    __m128 x = _mm_setzero_ps(), y = x, z = x, t = x, p = x, q = x;
    float cos_, speed, damper, push, held;
    INT(w, TF_SPRING_FORCE) = 0;
    INT(w, TF_LOAD) = 0;
    DOT3(x, t, up + 1, n + 1, up + 2, n + 2, up + 0, n + 0);
    if (_mm_comige_ss(_mm_setzero_ps(), x))
        return 0;
    NM_ST(&cos_, x);
    DOT3(y, t, n + 1, &c->v.v[1].f, n + 2, &c->v.v[2].f, n + 0, &c->v.v[0].f);
    NM_ST(&speed, y);
    if (_mm_comige_ss(_mm_setzero_ps(), y))
        damper = (float)Float_Lerp(*AT(w, TF_DAMPER_IN_TILTED), *AT(w, TF_DAMPER_IN), cos_);
    else
        *(uint32_t *)&damper = INT(w, TF_DAMPER_OUT);
    if (!INT(car, CF_FULL_DAMPING)) {
        NM_L(t, AT(w, TF_DAMPING_SCALE));
        NM_ST(&damper, NM_MUL(t, NM_M(&damper)));
    }
    NM_L(t, AT(w, TF_TRAVEL));
    t = NM_MUL(NM_MUL(NM_SUB(t, NM_M(AT(w, TF_TRAVEL_REST))), x), NM_M(AT(w, TF_SPRING)));
    p = NM_ADD(NM_MUL(x, NM_M(AT(w, TF_BAR_FORCE))), t);
    q = NM_SUB(_mm_setzero_ps(), NM_MUL(y, NM_M(&damper)));
    q = NM_ADD(q, NM_MUL(x, NM_M(AT(w, TF_BAR_DAMPING))));
    NM_L(z, AT(w, TF_BUMP));
    if (_mm_comigt_ss(z, NM_M(&NM_K(0x0048B250)))) {        /* on the bump stop */
        float hit, sum;
        NM_ST(&sum, q);
        z = NM_MUL(z, NM_M(AT(w, TF_BUMP_SPRING)));
        t = NM_ADD(t, z);
        p = NM_ADD(p, z);
        NM_ST(&hit, _mm_max_ss(_mm_setzero_ps(), NM_SUB(_mm_setzero_ps(), NM_LD(&speed))));
        sum = (float)RECOMP_FP_PC(RECOMP_FP_PC((double)hit * *AT(w, TF_BUMP_DAMPER)) + sum);
        q = NM_LD(&sum);
    }
    NM_ST(AT(w, TF_SPRING_FORCE), t);
    NM_L(t, AT(w, TF_DAMPING_MAX));
    q = tf_clamp(q, NM_SUB(_mm_setzero_ps(), NM_M(AT(w, TF_DAMPING_MIN))), t);
    p = NM_ADD(q, p);
    if (_mm_comigt_ss(p, NM_M(&NM_K(NM_ZERO))))
        p = NM_MUL(p, NM_M(AT(w, TF_LOAD_SCALE)));
    NM_L(t, AT(car, CF_MASS));
    p = _mm_max_ss(p, NM_MUL(t, NM_M(&NM_K(0x0049A348))));  /* it pulls with a wheel's weight at most */
    NM_ST(&push, p);
    NM_ST(&held, _mm_max_ss(p, _mm_setzero_ps()));
    INT(w, TF_LOAD) = nm_bits(&held);
    NM_L(x, n + 0); x = NM_MUL(x, NM_M(&push)); NM_SLOT_ST(force->v[0], x);
    NM_L(y, n + 1); y = NM_MUL(y, NM_M(&push)); NM_SLOT_ST(force->v[1], y);
    NM_L(z, n + 2); z = NM_MUL(z, NM_M(&push)); NM_SLOT_ST(force->v[2], z);
    NM_SLOT_L(p, c->r.v[1]); p = NM_MUL(p, z); NM_SLOT_L(t, c->r.v[2]); t = NM_MUL(t, y); NM_SLOT_ST(torque->v[0], NM_SUB(p, t));
    NM_SLOT_L(p, c->r.v[2]); p = NM_MUL(p, x); NM_SLOT_L(t, c->r.v[0]); t = NM_MUL(t, z); NM_SLOT_ST(torque->v[1], NM_SUB(p, t));
    NM_SLOT_L(p, c->r.v[0]); p = NM_MUL(p, y); NM_SLOT_L(t, c->r.v[1]); t = NM_MUL(t, x); NM_SLOT_ST(torque->v[2], NM_SUB(p, t));
    return 1;
}

/* CCarDynamics_ApplySwayBar (0x000E2FA0, thiscall: car; bar): the difference
 * in travel and in speed of an axle's two wheels, on one side as it is and on
 * the other the opposite. */
NOINLINE void tf_sway_bar(const float *car, const float *bar)
{
    float *const a = NM_F(INT(bar, TF_BAR_WHEEL_A)), *const b = NM_F(INT(bar, TF_BAR_WHEEL_B));
    const float *const pos = AT(car, CF_POSITION), *const up = AT(car, CF_UP);
    __m128 x = _mm_setzero_ps(), y = x, z = x, t = x, scale = x;
    TfVec va, vb;
    float r[3];
    NM_L(x, AT(a, TF_HUB) + 0); NM_ST(r + 0, NM_SUB(x, NM_M(pos + 0)));
    NM_L(x, AT(a, TF_HUB) + 1); NM_ST(r + 1, NM_SUB(x, NM_M(pos + 1)));
    NM_L(x, AT(a, TF_HUB) + 2); NM_ST(r + 2, NM_SUB(x, NM_M(pos + 2)));
    Frame_VelocityAtOffset3(AT(car, CF_FRAME), r, &x, &y, &z);
    NM_SLOT_ST(va.v[0], x);
    NM_SLOT_ST(va.v[1], y);
    NM_SLOT_ST(va.v[2], z);
    NM_L(x, AT(b, TF_HUB) + 0); NM_ST(r + 0, NM_SUB(x, NM_M(pos + 0)));
    NM_L(x, AT(b, TF_HUB) + 1); NM_ST(r + 1, NM_SUB(x, NM_M(pos + 1)));
    NM_L(x, AT(b, TF_HUB) + 2); NM_ST(r + 2, NM_SUB(x, NM_M(pos + 2)));
    Frame_VelocityAtOffset3(AT(car, CF_FRAME), r, &x, &y, &z);
    NM_SLOT_ST(vb.v[0], x);
    NM_SLOT_ST(vb.v[1], y);
    NM_SLOT_ST(vb.v[2], z);

    NM_SLOT_L(z, va.v[2]); z = NM_MUL(NM_SUB(z, NM_M(&vb.v[2].f)), NM_M(up + 2));
    NM_SLOT_L(y, va.v[1]); y = NM_MUL(NM_SUB(y, NM_M(&vb.v[1].f)), NM_M(up + 1));
    NM_SLOT_L(x, va.v[0]); x = NM_MUL(NM_SUB(x, NM_M(&vb.v[0].f)), NM_M(up + 0));
    z = NM_ADD(NM_ADD(z, y), x);
    z = NM_MUL(z, NM_M(AT(bar, TF_BAR_DAMPER)));
    if (!INT(car, CF_FULL_DAMPING)) {               /* else a factor of 1 */
        NM_L(scale, AT(b, TF_DAMPING_SCALE));
        scale = NM_MUL(NM_ADD(scale, NM_M(AT(a, TF_DAMPING_SCALE))), NM_M(&NM_K(NM_HALF)));
        z = NM_MUL(z, scale);
    }
    NM_L(x, AT(a, TF_TRAVEL)); x = NM_SUB(x, NM_M(AT(b, TF_TRAVEL)));
    x = NM_MUL(x, NM_M(AT(bar, TF_BAR_STIFFNESS)));
    /* the first operands are loaded with movss: the caller has just zeroed them */
    NM_ST(AT(a, TF_BAR_FORCE), NM_ADD(x, NM_M(AT(a, TF_BAR_FORCE))));
    t = NM_LD(AT(b, TF_BAR_FORCE));
    NM_ST(AT(b, TF_BAR_FORCE), NM_SUB(t, x));
    y = NM_SUB(_mm_setzero_ps(), z);
    NM_ST(AT(a, TF_BAR_DAMPING), NM_ADD(y, NM_M(AT(a, TF_BAR_DAMPING))));
    t = NM_LD(AT(b, TF_BAR_DAMPING));
    NM_ST(AT(b, TF_BAR_DAMPING), NM_SUB(t, y));
}

/* ---- the air ---------------------------------------------------------------- */

/* The push of an outside force at its point: CF_PUSH_FORCE. */
NOINLINE void tf_push(const float *car, TfVec *force, TfVec *torque)
{
    __m128 x = _mm_setzero_ps(), t = x;
    float f[3], r[3];
    Frame_RotateVector(AT(car, CF_FRAME), f, AT(car, CF_PUSH_FORCE));
    Frame_RotateVector(AT(car, CF_FRAME), r, AT(car, CF_PUSH_POINT));
    NM_SLOT_ST(force->v[0], NM_ADD(NM_LD(f + 0), NM_LD(&force->v[0].f)));
    NM_SLOT_ST(force->v[1], NM_ADD(NM_LD(f + 1), NM_LD(&force->v[1].f)));
    NM_SLOT_ST(force->v[2], NM_ADD(NM_LD(f + 2), NM_LD(&force->v[2].f)));
    x = NM_MUL(NM_LD(r + 1), NM_LD(f + 2)); t = NM_MUL(NM_LD(r + 2), NM_LD(f + 1));
    NM_SLOT_ST(torque->v[0], NM_ADD(NM_SUB(x, t), NM_LD(&torque->v[0].f)));
    x = NM_MUL(NM_LD(r + 2), NM_LD(f + 0)); t = NM_MUL(NM_LD(f + 2), NM_LD(r + 0));
    NM_SLOT_ST(torque->v[1], NM_ADD(NM_SUB(x, t), NM_LD(&torque->v[1].f)));
    x = NM_MUL(NM_LD(f + 1), NM_LD(r + 0)); t = NM_MUL(NM_LD(r + 1), NM_LD(f + 0));
    NM_SLOT_ST(torque->v[2], NM_ADD(NM_SUB(x, t), NM_LD(&torque->v[2].f)));
}

/* Frame_RotateVector into slots. A call: inline twice, the compiler keeps the
 * matrix's floats for the second and spills them as 16 bytes each. */
NOINLINE void tf_arm(const float *frame, TfVec *out, const float *v)
{
    float a[3];
    Frame_RotateVector(frame, a, v);
    NM_SLOT_ST(out->v[0], NM_LD(a + 0));
    NM_SLOT_ST(out->v[1], NM_LD(a + 1));
    NM_SLOT_ST(out->v[2], NM_LD(a + 2));
}

/* drag along one axis: (((0 - k) * sign) * v) * v, v in a register */
static __forceinline __m128 tf_square_drag(const float *k, uint32_t neg, __m128 v)
{
    float f;
    __m128 r = NM_SUB(_mm_setzero_ps(), NM_M(k));
    NM_ST(&f, r);
    *(uint32_t *)&f ^= neg;
    return NM_MUL(NM_MUL(v, NM_M(&f)), v);
}

/* the moment of a wing: cross(arm, side force) + cross(arm, down) * share */
static __forceinline void tf_wing_moment(TfVec *out, const TfVec *arm, const TfVec *side, const TfVec *down, const float *share)
{
    __m128 x = _mm_setzero_ps(), t = x, u = x, s = x;
    NM_L(s, share);
#define TERM(i, j, k)                                                                                    \
    CROSS(x, t, &arm->v[j].f, &down->v[k].f, &arm->v[k].f, &down->v[j].f); x = NM_MUL(x, s);             \
    CROSS(u, t, &arm->v[j].f, &side->v[k].f, &arm->v[k].f, &side->v[j].f);                               \
    NM_SLOT_ST(out->v[i], NM_ADD(u, x))
    TERM(0, 1, 2);
    TERM(1, 2, 0);
    TERM(2, 0, 1);
#undef TERM
}

/* CCarDynamics_ComputeAero (0x000DA2E0, thiscall: car; force, torque): the
 * body's drag along its three axes, the two wings' drag, side force and lift,
 * and the wheels' share of the load. */
NOINLINE void tf_aero(float *car, TfVec *force, TfVec *torque)
{
    const float *const v = AT(car, CF_VELOCITY);
    const float *const right = AT(car, CF_RIGHT), *const up = AT(car, CF_UP), *const fwd = AT(car, CF_FORWARD);
    const float *const front = AT(car, CF_FRONT_WING), *const rear = AT(car, CF_REAR_WING);
    __m128 x = _mm_setzero_ps(), y = x, z = x, t = x, d = x, one = x;
    TfVec drag, side_f, side_r, lift, arm_f, arm_r, down_f, down_r, moment_f, moment_r;
    NmSlot ahead, aside, ground;
    float cos_, air_f, air_r, air, lift_f, lift_r;
    uint32_t neg_ahead, neg_aside, neg_up;
    int i;

    /* how far the air comes from ahead */
    NM_L(x, v + 0);
    NM_L(y, v + 1);
    NM_L(z, v + 2);
    tf_normalize(&x, &y, &z);
    z = NM_MUL(z, NM_M(fwd + 2));
    y = NM_MUL(y, NM_M(fwd + 1));
    x = NM_MUL(x, NM_M(fwd + 0));
    NM_ST(&cos_, NM_ADD(NM_ADD(z, y), x));

    ground.f = 1.0f;
    ground.unused = 0.0f;
    /* less of it once the springs carry more than the car weighs */
    if (BYTE_(car, CF_AIRBORNE_CHECK)) {
        const float *const w = AT(car, CF_WHEELS + TF_SPRING_FORCE);
        double sum = RECOMP_FP_PC((double)w[0] + w[TF_SIZE / 4]);
        float held, lo, hi;
        sum = RECOMP_FP_PC(sum + w[2 * TF_SIZE / 4]);
        held = (float)RECOMP_FP_PC(sum + w[3 * TF_SIZE / 4]);
        NM_L(y, AT(car, CF_MASS));
        NM_L(z, &NM_K(K_GRAVITY));
        NM_L(x, AT(car, CF_AIRBORNE_LO));
        NM_ST(&lo, NM_MUL(NM_MUL(x, y), z));
        NM_L(x, AT(car, CF_AIRBORNE_HI));
        NM_ST(&hi, NM_MUL(NM_MUL(x, y), z));
        ground.f = (float)Float_RangeMap(held, lo, hi, 1.0, 0.0);
    }

    tf_arm(AT(car, CF_FRAME), &arm_f, AT(front, TF_WING_ARM));
    tf_arm(AT(car, CF_FRAME), &arm_r, AT(rear, TF_WING_ARM));
    NM_L(x, AT(car, CF_DRAFT_FRONT)); NM_ST(&air_f, NM_MUL(x, NM_M(AT(car, CF_AIR_LIFT_FRONT))));
    NM_L(x, AT(car, CF_DRAFT_REAR)); NM_ST(&air_r, NM_MUL(x, NM_M(AT(car, CF_AIR_LIFT_REAR))));
    NM_L(x, AT(car, CF_DRAFT_BODY)); NM_ST(&air, NM_MUL(x, NM_M(AT(car, CF_AIR_BODY))));

    /* the body */
    DOT3(d, t, v + 2, fwd + 2, v + 1, fwd + 1, v + 0, fwd + 0);
    NM_SLOT_ST(ahead, d);
    neg_ahead = tf_positive(&ahead.f) ? 0u : SIGN;
    d = NM_MUL(tf_square_drag(AT(car, CF_DRAG_FORWARD), neg_ahead, d), NM_M(&air));
    NM_L(t, fwd + 0); NM_SLOT_ST(drag.v[0], NM_MUL(t, d));
    NM_L(t, fwd + 1); NM_SLOT_ST(drag.v[1], NM_MUL(t, d));
    NM_L(t, fwd + 2); NM_SLOT_ST(drag.v[2], NM_MUL(t, d));

    DOT3(d, t, v + 2, right + 2, v + 1, right + 1, v + 0, right + 0);
    NM_SLOT_ST(aside, d);
    neg_aside = tf_positive(&aside.f) ? 0u : SIGN;
    {
        float square;                               /* sign * v * v * air */
        *(uint32_t *)&square = nm_bits(&aside.f) ^ neg_aside;
        d = NM_MUL(NM_MUL(d, NM_M(&square)), NM_M(&air));
    }
    y = NM_MUL(NM_SUB(_mm_setzero_ps(), NM_M(AT(car, CF_DRAG_SIDE_FRONT))), d);
    z = NM_MUL(NM_SUB(_mm_setzero_ps(), NM_M(AT(car, CF_DRAG_SIDE_REAR))), d);
    for (i = 0; i < 3; i++) {
        NM_L(t, right + i); NM_SLOT_ST(side_f.v[i], NM_MUL(t, y));
        NM_L(t, right + i); NM_SLOT_ST(side_r.v[i], NM_MUL(t, z));
    }

    DOT3(d, t, v + 2, up + 2, v + 1, up + 1, v + 0, up + 0);
    neg_up = _mm_comigt_ss(d, _mm_setzero_ps()) ? 0u : SIGN;
    d = NM_MUL(tf_square_drag(AT(car, CF_DRAG_UP), neg_up, d), NM_M(&air));
    NM_L(t, up + 0); NM_SLOT_ST(lift.v[0], NM_MUL(t, d));
    NM_L(t, up + 1); NM_SLOT_ST(lift.v[1], NM_MUL(t, d));
    NM_L(t, up + 2); NM_SLOT_ST(lift.v[2], NM_MUL(t, d));

    {
        double q = Float_RangeMap(cos_, *AT(car, CF_LIFT_COS), 1.0, 0.0, 1.0), l;
        q = RECOMP_FP_PC(q * ahead.f);
        q = RECOMP_FP_PC(q * ahead.f);
        l = RECOMP_FP_PC(-(double)*AT(car, CF_LIFT_FRONT) * q);
        lift_f = (float)RECOMP_FP_PC(l * air_f);
        l = RECOMP_FP_PC(-(double)*AT(car, CF_LIFT_REAR) * q);
        lift_r = (float)RECOMP_FP_PC(l * air_r);
    }

    /* the wings: drag on the front one is added to the side force there, and
     * air_f, air_r become the wing's own lift */
#define WING(wing, side, aircur) do {                                                                    \
        double q = Float_RangeMap(cos_, *AT(wing, TF_WING_COS), 1.0, 0.0, 1.0);                          \
        q = RECOMP_FP_PC(-(double)*AT(wing, TF_WING_LIFT) * q);                                          \
        q = RECOMP_FP_PC(q * ahead.f);                                                                   \
        q = RECOMP_FP_PC(q * ahead.f);                                                                   \
        aircur = (float)RECOMP_FP_PC(q * aircur);                                                        \
        for (i = 0; i < 3; i++) {                                                                        \
            NM_SLOT_L(x, side.v[i]);                                                                     \
            NM_L(t, fwd + i); x = NM_ADD(x, NM_MUL(t, y));                                               \
            NM_L(t, right + i); x = NM_ADD(x, NM_MUL(t, z));                                             \
            NM_SLOT_ST(side.v[i], x);                                                                    \
        }                                                                                                \
    } while (0)
    if (!INT(car, CF_NO_FRONT_WING)) {              /* ((0 - k) * sign) * v * v * air */
        NM_SLOT_L(y, ahead);
        NM_SLOT_L(z, aside);
        NM_L(t, AT(car, CF_AIR_FRONT));
        y = NM_MUL(tf_square_drag(AT(front, TF_WING_DRAG), neg_ahead, y), t);
        z = NM_MUL(tf_square_drag(AT(front, TF_WING_SIDE), neg_aside, z), t);
        WING(front, side_f, air_f);
    } else
        air_f = 0.0f;
    if (!INT(car, CF_NO_REAR_WING)) {               /* ((0 - k) * air) * sign * v * v */
        float ka;
        float kb;
        NM_L(t, AT(car, CF_AIR_REAR));
        NM_ST(&ka, NM_MUL(NM_SUB(_mm_setzero_ps(), NM_M(AT(rear, TF_WING_DRAG))), t));
        NM_ST(&kb, NM_MUL(NM_SUB(_mm_setzero_ps(), NM_M(AT(rear, TF_WING_SIDE))), t));
        *(uint32_t *)&ka ^= neg_ahead;
        *(uint32_t *)&kb ^= neg_aside;
        NM_SLOT_L(y, ahead); y = NM_MUL(NM_MUL(y, NM_M(&ka)), y);
        NM_SLOT_L(z, aside); z = NM_MUL(NM_MUL(z, NM_M(&kb)), z);
        WING(rear, side_r, air_r);
    } else
        air_r = 0.0f;
#undef WING

    /* lift, all of it along the car's up axis and less near the ground's limit */
    NM_SLOT_L(d, ground);
    y = NM_MUL(NM_LD(&lift_f), d);
    z = NM_MUL(NM_LD(&lift_r), d);
    for (i = 0; i < 3; i++) {
        NM_L(t, up + i); t = NM_MUL(t, y); NM_SLOT_ST(side_f.v[i], NM_ADD(t, NM_M(&side_f.v[i].f)));
        NM_L(t, up + i); t = NM_MUL(t, z); NM_SLOT_ST(side_r.v[i], NM_ADD(t, NM_M(&side_r.v[i].f)));
    }
    y = NM_MUL(NM_LD(&air_f), d);
    z = NM_MUL(NM_LD(&air_r), d);
    for (i = 0; i < 3; i++) {
        NM_L(t, up + i); NM_SLOT_ST(down_f.v[i], NM_MUL(t, y));
        NM_L(t, up + i); NM_SLOT_ST(down_r.v[i], NM_MUL(t, z));
    }

    /* what each axle carries of it: half on each wheel */
    {
        const float share_f = (float)Float_Lerp(*AT(car, CF_LOAD_SPLIT), 1.0, *AT(front, TF_WING_SHARE));
        float split, share_r;
        __m128 on_f, on_r, rest;
        NM_L(one, &NM_K(NM_ONE));
        NM_ST(&split, NM_SUB(one, NM_M(AT(car, CF_LOAD_SPLIT))));
        share_r = (float)Float_Lerp(split, 1.0, *AT(rear, TF_WING_SHARE));
        /* on_f = ((0 - lift_f) - air_f * share_f) - (1 - share_r) * air_r
         * on_r = ((0 - air_r) - (1 - share_f) * air_f) - air_r * share_r */
        x = NM_LD(&air_f);
        y = NM_LD(&air_r);
        t = NM_LD(&share_f);
        NM_L(one, &NM_K(NM_ONE)); rest = NM_MUL(NM_SUB(one, t), x);
        on_f = NM_SUB(NM_SUB(_mm_setzero_ps(), NM_LD(&lift_f)), NM_MUL(x, t));
        on_r = NM_SUB(NM_SUB(_mm_setzero_ps(), y), rest);
        t = NM_LD(&share_r);
        NM_L(one, &NM_K(NM_ONE)); rest = NM_MUL(NM_SUB(one, t), y);
        on_f = NM_SUB(on_f, rest);
        on_r = NM_SUB(on_r, NM_MUL(y, t));
        NM_L(one, &NM_K(NM_ONE));
        rest = NM_SUB(one, d);
        NM_L(t, &NM_K(NM_HALF));
        on_f = NM_MUL(NM_MUL(on_f, rest), t);
        on_r = NM_MUL(NM_MUL(on_r, rest), t);
        NM_ST(AT(car, CF_WHEELS + 1 * TF_SIZE + TF_LOAD_AIR), on_f);
        NM_ST(AT(car, CF_WHEELS + 0 * TF_SIZE + TF_LOAD_AIR), on_f);
        NM_ST(AT(car, CF_WHEELS + 3 * TF_SIZE + TF_LOAD_AIR), on_r);
        NM_ST(AT(car, CF_WHEELS + 2 * TF_SIZE + TF_LOAD_AIR), on_r);
    }

    tf_wing_moment(&moment_f, &arm_f, &side_f, &down_f, AT(front, TF_WING_SHARE));
    tf_wing_moment(&moment_r, &arm_r, &side_r, &down_r, AT(rear, TF_WING_SHARE));
    for (i = 0; i < 3; i++) {
        NM_SLOT_L(x, lift.v[i]);
        x = NM_ADD(x, NM_M(&drag.v[i].f));
        x = NM_ADD(x, NM_M(&side_f.v[i].f));
        x = NM_ADD(x, NM_M(&side_r.v[i].f));
        x = NM_ADD(x, NM_M(&down_f.v[i].f));
        NM_SLOT_ST(force->v[i], NM_ADD(x, NM_M(&down_r.v[i].f)));
        NM_SLOT_L(x, moment_r.v[i]);
        NM_SLOT_ST(torque->v[i], NM_ADD(x, NM_M(&moment_f.v[i].f)));
    }

    /* An outside force of 0 gives zeros, and x + 0 is x unless x is -0. */
    {
        const uint32_t *const p = &INT(car, CF_PUSH_FORCE);
        if (((p[0] | p[1] | p[2] | p[3] | p[4] | p[5]) & ~SIGN) || nm_bits(&force->v[0].f) == SIGN || nm_bits(&force->v[1].f) == SIGN
            || nm_bits(&force->v[2].f) == SIGN || nm_bits(&torque->v[0].f) == SIGN || nm_bits(&torque->v[1].f) == SIGN
            || nm_bits(&torque->v[2].f) == SIGN)
            tf_push(car, force, torque);
    }
}

/* ---- the whole car ----------------------------------------------------------- */

/* CCarDynamics_LimitTyreYawTorque (0x000E2A00, thiscall: car; torque in and
 * out): the part of the tyres' torque about the car's up axis, scaled and held
 * to a limit that depend on the speed and on whether it turns the car further.
 * speed2 is the squared speed. */
static __forceinline void tf_limit_yaw(float *car, TfVec *torque, const float *speed2)
{
    const float *const up = AT(car, CF_UP), *const q = AT(car, CF_ANGULAR);
    const float t = (float)Float_RangeMap(*speed2, 100.0, 400.0, 0.0, 1.0);
    __m128 y = _mm_setzero_ps(), s = y, u = y;
    const float *gain, *limit;
    float yaw, turn, low, scale, bound, held;
    double v;
    DOT3(y, u, up + 2, &torque->v[2].f, up + 1, &torque->v[1].f, up + 0, &torque->v[0].f);
    DOT3(s, u, q + 2, up + 2, q + 1, up + 1, q + 0, up + 0);
    NM_ST(&yaw, y);
    NM_ST(&turn, s);
    if (tf_positive(&yaw) == tf_positive(&turn)) {
        gain = AT(car, CF_YAW_GAIN_WITH);
        limit = AT(car, CF_YAW_LIMIT_WITH);
    } else {
        gain = AT(car, CF_YAW_GAIN_AGAINST);
        limit = AT(car, CF_YAW_LIMIT_AGAINST);
    }
    INT(car, CF_YAW_TORQUE) = nm_bits(&yaw);
    scale = (float)Float_Lerp(1.0, *gain, t);
    NM_L(s, limit);
    NM_ST(&low, NM_MUL(s, NM_M(&NM_K(0x0049A280))));
    bound = (float)Float_Lerp(low, *limit, t);
    v = RECOMP_FP_PC((double)scale * yaw);
    held = (float)v;
    y = NM_SUB(Float_ClampAbs(NM_LD(&held), NM_LD(&bound)), NM_M(&yaw));
    NM_L(u, up + 0); u = NM_MUL(u, y); NM_SLOT_ST(torque->v[0], NM_ADD(u, NM_M(&torque->v[0].f)));
    NM_L(u, up + 1); u = NM_MUL(u, y); NM_SLOT_ST(torque->v[1], NM_ADD(u, NM_M(&torque->v[1].f)));
    NM_L(u, up + 2); u = NM_MUL(u, y); NM_SLOT_ST(torque->v[2], NM_ADD(u, NM_M(&torque->v[2].f)));
}

/* What holds the car along one axis: the speed there gone within dt and the
 * other forces' acceleration taken away, or as much of it as friction gives
 * (limit, in g: grip times the share of the weight that is on the wheels).
 * 0: the axis slides; that is judged by grip, without the share. */
static int tf_hold(const float *car, const float *axis, const TfVec *force, float grip, float limit, const float *dt, __m128 *hold)
{
    const float *const v = AT(car, CF_VELOCITY);
    __m128 speed = _mm_setzero_ps(), acc = speed, t = speed, a;
    float speed_f, acc_f, in_g, abs_speed;
    DOT3(speed, t, axis + 2, v + 2, axis + 1, v + 1, axis + 0, v + 0);
    DOT3(acc, t, axis + 2, &force->v[2].f, axis + 1, &force->v[1].f, axis + 0, &force->v[0].f);
    acc = NM_MUL(acc, NM_M(AT(car, CF_INV_MASS)));
    NM_ST(&speed_f, speed);
    NM_ST(&acc_f, acc);
    NM_ST(&in_g, NM_MUL(acc, NM_M(&NM_K(K_PER_G))));
    *(uint32_t *)&in_g &= ~SIGN;
    if (!(grip > in_g))
        return 0;
    *(uint32_t *)&abs_speed = nm_bits(&speed_f) & ~SIGN;
    if (!(NM_K(0x0049A278) > abs_speed)) {          /* it must not turn round within dt */
        float then;
        NM_ST(&then, NM_ADD(NM_MUL(NM_LD(&acc_f), NM_LD(dt)), NM_LD(&speed_f)));
        if ((speed_f >= 0.0f) != (then >= 0.0f))
            return 0;
    }
    if (_mm_comigt_ss(NM_DIV(NM_LD(&abs_speed), NM_LD(dt)), NM_MUL(NM_LD(&limit), NM_LD(&NM_K(K_GRAVITY))))) {
        const double sign = speed_f >= 0.0f ? -1.0 : 1.0;
        double r = RECOMP_FP_PC((double)limit - in_g);
        r = RECOMP_FP_PC(sign * r);
        speed_f = (float)RECOMP_FP_PC(r * NM_K(K_GRAVITY));
        a = NM_LD(&speed_f);
    } else
        a = NM_SUB(NM_MUL(NM_DIV(NM_LD(&NM_K(NM_NEG1)), NM_LD(dt)), NM_LD(&speed_f)), NM_LD(&acc_f));
    *hold = NM_MUL(a, NM_LD(AT(car, CF_MASS)));
    return 1;
}

/* CCarDynamics_ApplyStandstillFriction (0x000E6090, thiscall: car; force,
 * torque, the forces so far, the torque so far, dt): holds a car that stands,
 * across by its tyres and along by its brakes. Only for a car with four
 * wheels down at 2 m/s or less; speed2 is its squared speed. */
static void tf_standstill(const TfCar *k, const float *car, TfVec *out_f, TfVec *out_t, const TfVec *force, const float *dt)
{
    const uint32_t neutral = INT(car, CF_GEAR) == 8u;
    const uint32_t throttle = BYTE_(car, CF_THROTTLE), brake = BYTE_(car, CF_BRAKE), hand_brake = BYTE_(car, CF_BUTTONS) & 1u;
    float load[4], r[4][3];
    float sum = 0.0f, grip = 0.0f, inv, limit, by, part[3];
    __m128 hold;
    double v;
    int i, j, pass;
    if (_mm_comigt_ss(Vec3_GetLengthSquared(AT(car, CF_ANGULAR)), NM_LD(&NM_K(0x0049A2F8)))
        || _mm_comigt_ss(NM_LD(&NM_K(0x0049A268)), NM_LD(AT(car, CF_UP) + 1)))
        return;
    if (!neutral) {
        const int32_t steer = (int8_t)BYTE_(car, CF_STEER);
        if (throttle)
            return;
        if ((steer < 0 ? -steer : steer) > 0x14 && brake < throttle + 0x32u && !hand_brake)
            return;
    }
    for (i = 0; i < 4; i++) {
        const float *const w = AT(car, CF_WHEELS) + i * (TF_SIZE / 4);
        const float *const s = NM_F(SurfaceType_Get(BYTE_(w, TF_SURFACE)));
        TfContact c;
        NM_ST(&load[i], NM_ADD(NM_LD(AT(w, TF_LOAD_AIR)), NM_LD(AT(w, TF_LOAD))));
        if (0.0f > load[i])
            load[i] = 0.0f;
        sum = (float)RECOMP_FP_PC((double)sum + load[i]);
        v = RECOMP_FP_PC((double)load[i] * *AT(s, 0x44));
        grip = (float)RECOMP_FP_PC(v + grip);
        tf_contact(car, w, &c);
        for (j = 0; j < 3; j++)
            r[i][j] = c.r.v[j].f;
        if (fabs(*AT(w, TF_SPEED_LAT)) > 2.0 || fabs(*AT(w, TF_SPEED_LONG)) > 2.0 || fabs(*AT(w, TF_SPEED_SLIP)) > 2.0)
            return;
    }
    if (!(sum > 0.0f))
        return;
    inv = (float)RECOMP_FP_PC(1.0 / sum);
    v = RECOMP_FP_PC((double)inv * grip);
    grip = (float)RECOMP_FP_PC(k->lateral * v);
    NM_ST(&by, NM_DIV(NM_LD(&sum), NM_MUL(NM_LD(AT(car, CF_MASS)), NM_LD(&NM_K(K_GRAVITY)))));
    limit = (float)RECOMP_FP_PC((by > 1.0f ? 1.0 : (double)by) * grip);

    /* across, then along: the wheels carry it in proportion to their load */
    for (pass = 0; pass < 2; pass++) {
        const float *const axis = AT(car, pass ? CF_FORWARD : CF_RIGHT);
        if (pass && brake <= 0x64u && !hand_brake)
            return;
        if (!tf_hold(car, axis, force, grip, limit, dt, &hold))
            continue;
        for (j = 0; j < 3; j++) {
            NM_ST(&part[j], NM_MUL(NM_LD(axis + j), hold));
            NM_SLOT_ST(out_f->v[j], NM_ADD(NM_LD(&part[j]), NM_LD(&out_f->v[j].f)));
        }
        for (i = 0; i < 4; i++) {
            __m128 x, y, z;
            v = RECOMP_FP_PC((double)load[i] * inv);
            if (pass)
                by = (float)RECOMP_FP_PC(v / k->brake_x87);
            else {
                by = (float)v;
                by = (float)RECOMP_FP_PC((double)by / k->lateral);
            }
            x = NM_MUL(NM_LD(&part[0]), NM_LD(&by));
            y = NM_MUL(NM_LD(&part[1]), NM_LD(&by));
            z = NM_MUL(NM_LD(&part[2]), NM_LD(&by));
            NM_SLOT_ST(out_t->v[0], NM_ADD(NM_SUB(NM_MUL(NM_LD(&r[i][1]), z), NM_MUL(NM_LD(&r[i][2]), y)), NM_LD(&out_t->v[0].f)));
            NM_SLOT_ST(out_t->v[1], NM_ADD(NM_SUB(NM_MUL(NM_LD(&r[i][2]), x), NM_MUL(NM_LD(&r[i][0]), z)), NM_LD(&out_t->v[1].f)));
            NM_SLOT_ST(out_t->v[2], NM_ADD(NM_SUB(NM_MUL(NM_LD(&r[i][0]), y), NM_MUL(NM_LD(&r[i][1]), x)), NM_LD(&out_t->v[2].f)));
        }
    }
}

/* CCarDynamics_CountWheelsOnGround (0x000E4520). */
static __forceinline uint32_t tf_wheels_down(const float *car)
{
    return (uint32_t)(BYTE_(car, CF_WHEELS + 0 * TF_SIZE + TF_CONTACT) != 0) + (BYTE_(car, CF_WHEELS + 1 * TF_SIZE + TF_CONTACT) != 0)
         + (BYTE_(car, CF_WHEELS + 2 * TF_SIZE + TF_CONTACT) != 0) + (BYTE_(car, CF_WHEELS + 3 * TF_SIZE + TF_CONTACT) != 0);
}

/* The friction scales (0x000DD220, 0x000DD290, 0x000DD320: the four tyres'
 * tables must hold the same values) and the rest of TfCar. 0: a table differs,
 * or the car's place or motion holds a NaN; nothing has been written. */
static int tf_car_setup(const float *car, TfCar *k)
{
    const float *const t0 = NM_F(INT(car, CF_WHEELS + 0 * TF_SIZE + TF_TYRE)), *const t1 = NM_F(INT(car, CF_WHEELS + 1 * TF_SIZE + TF_TYRE));
    const float *const t2 = NM_F(INT(car, CF_WHEELS + 2 * TF_SIZE + TF_TYRE)), *const t3 = NM_F(INT(car, CF_WHEELS + 3 * TF_SIZE + TF_TYRE));
    __m128 x = _mm_setzero_ps();
    float drift;
    double v;
    int i;
    for (i = 0; i < 3; i++)
        if ((nm_bits(t0 + i) ^ nm_bits(t1 + i)) | (nm_bits(t0 + i) ^ nm_bits(t2 + i)) | (nm_bits(t0 + i) ^ nm_bits(t3 + i)))
            return 0;
    if (nm_bits(t0 + 3) != nm_bits(t2 + 3) || !nm_no_nan(t0, 4) || !nm_no_nan(AT(car, CF_POSITION), 18))
        return 0;
    *(uint32_t *)&k->lateral = nm_bits(AT(t0, TF_TYRE_LATERAL));
    *(uint32_t *)&k->accel = INT(car, CF_ACCEL_SCALE);
    v = RECOMP_FP_PC((double)*AT(car, CF_BRAKE_SCALE) * *AT(t0, TF_TYRE_BRAKE));
    if (!INT(car, CF_ABS))
        v = RECOMP_FP_PC(v * NM_K(G_BRAKE));
    k->brake_x87 = v;
    k->brake = (float)v;
    NM_L(x, AT(car, CF_MASS));
    NM_ST(&k->quarter_weight, NM_MUL(NM_MUL(x, NM_M(&NM_K(K_GRAVITY))), NM_M(&NM_K(K_QUARTER))));
    *(uint32_t *)&drift = INT(car, CF_DRIFT_ANGLE) & ~SIGN;
    k->drift = (float)Float_RangeMap(drift, *AT(car, CF_SLIDE_ANGLE_LO), *AT(car, CF_SLIDE_ANGLE_HI), 0.0, 1.0);
    return 1;
}

/* the car's weight with the title's three factors on gravity, as a force up */
static __forceinline float tf_weight(const float *car, uint32_t down)
{
    const float *const lift_off = down ? &NM_K(NM_ONE) : &NM_K(G_LIFT_OFF);
    double v = RECOMP_FP_PC((double)NM_K(G_PER_WHEEL) - 1.0), t;
    v = RECOMP_FP_PC((double)(int32_t)(4u - down) * v);
    v = RECOMP_FP_PC(v + 1.0);
    v = RECOMP_FP_PC(v - 1.0);
    t = RECOMP_FP_PC((double)NM_K(G_OVERALL) - 1.0);
    v = RECOMP_FP_PC(v + t);
    t = RECOMP_FP_PC((double)*lift_off - 1.0);
    v = RECOMP_FP_PC(v + t);
    v = RECOMP_FP_PC(v + 1.0);
    v = RECOMP_FP_PC(v * NM_K(K_GRAVITY));
    v = RECOMP_FP_PC(v * *AT(car, CF_MASS));
    return (float)RECOMP_FP_PC(0.0 - v);
}

static __forceinline void tf_add(TfVec *sum, const TfVec *v)
{
    __m128 x = _mm_setzero_ps();
    NM_SLOT_L(x, v->v[0]); NM_SLOT_ST(sum->v[0], NM_ADD(x, NM_M(&sum->v[0].f)));
    NM_SLOT_L(x, v->v[1]); NM_SLOT_ST(sum->v[1], NM_ADD(x, NM_M(&sum->v[1].f)));
    NM_SLOT_L(x, v->v[2]); NM_SLOT_ST(sum->v[2], NM_ADD(x, NM_M(&sum->v[2].f)));
}

static __forceinline void tf_to_guest(float *out, const TfVec *v)
{
    *(uint32_t *)(out + 0) = nm_bits(&v->v[0].f);
    *(uint32_t *)(out + 1) = nm_bits(&v->v[1].f);
    *(uint32_t *)(out + 2) = nm_bits(&v->v[2].f);
}

/* The sum over the car. A wheel in the air adds zeros: the sums begin at +0,
 * so none is ever -0 and leaving the zeros out changes no bit. */
static void tf_forces(const TfCar *k, uint32_t car_va, float *out_f, float *out_t, const float *dt)
{
    float *const car = NM_F(car_va);
    const uint32_t down = tf_wheels_down(car);
    TfVec force, torque, tyres, f, t;
    float up, speed2;
    int i;
    memset(&torque, 0, sizeof torque);
    memset(&tyres, 0, sizeof tyres);
    memset(&force, 0, sizeof force);
    up = tf_weight(car, down);
    tf_aero(car, &f, &t);
    NM_SLOT_ST(force.v[1], NM_LD(&up));
    tf_add(&force, &f);
    tf_add(&torque, &t);
    for (i = 0; i < 4; i++) {
        float *const w = AT(car, CF_WHEELS) + i * (TF_SIZE / 4);
        INT(w, TF_BAR_FORCE) = 0;
        INT(w, TF_BAR_DAMPING) = 0;
    }
    tf_sway_bar(car, AT(car, CF_SWAY_BAR_FRONT));
    tf_sway_bar(car, AT(car, CF_SWAY_BAR_REAR));
    for (i = 0; i < 4; i++) {
        const uint32_t wheel = car_va + CF_WHEELS + (uint32_t)i * TF_SIZE;
        float *const w = NM_F(wheel);
        TfContact c;
        if (!BYTE_(w, TF_CONTACT)) {
            INT(w, TF_SPRING_FORCE) = 0;
            INT(w, TF_LOAD) = 0;
            tf_clear_forces(w);
            continue;
        }
        tf_contact(car, w, &c);
        if (tf_spring_force(car, w, &c, &f, &t)) {
            tf_add(&force, &f);
            tf_add(&torque, &t);
        }
        tf_tyre_force(k, car, wheel, &c, &f, &t);
        tf_add(&force, &f);
        tf_add(&tyres, &t);
    }
    NM_ST(&speed2, Vec3_GetLengthSquared(AT(car, CF_VELOCITY)));
    tf_limit_yaw(car, &tyres, &speed2);
    tf_add(&torque, &tyres);
    if (down == 4u && !_mm_comigt_ss(NM_LD(&speed2), NM_M(&NM_K(0x00486F48)))) {
        memset(&f, 0, sizeof f);
        memset(&t, 0, sizeof t);
        tf_standstill(k, car, &f, &t, &force, dt);
        tf_add(&force, &f);
        tf_add(&torque, &t);
    }
    tf_to_guest(out_f, &force);
    tf_to_guest(out_t, &torque);
}

/* ---- calls out of the family --------------------------------------------------- */

/* thiscall on the guest's stack; the callee pops the arguments */
static __forceinline void tf_guest_call(void (*callee)(void), uint32_t self, const uint32_t *args, uint32_t n)
{
    uint32_t i;
    g_esp -= 4u * n + 4u;
    for (i = 0; i < n; i++)
        MEM32(g_esp + 4u + 4u * i) = args[i];
    MEM32(g_esp) = 0;                           /* where the return address would be */
    g_ecx = self;
    callee();
}

extern void sub_000E44C0(void);
extern void sub_000E6FD0(void);
extern void sub_000E75C0(void);
extern void sub_000E8C90_gen(void);
extern void sub_000E9080_gen(void);

/* native where that is proven, else the guest's call */
static void tyre_force_call_UpdateSteering(uint32_t car, uint32_t out, uint32_t dt)
{
    const uint32_t args[2] = { out, dt };
    if (FZ_HOT() == 1 && CCarDynamics_TryUpdateSteering(car, out, (const float *)&args[1]))
        return;
    tf_guest_call(sub_000E44C0, car, args, 2);
}

static void tyre_force_call_SolveDrivetrain2WD(uint32_t car, uint32_t out, uint32_t dt)
{
    const uint32_t args[2] = { out, dt };
    if (FZ_HOT() == 1 && CCarDynamics_TrySolveDrivetrain(car, out, 0))
        return;
    tf_guest_call(sub_000E6FD0, car, args, 2);
}

static void tyre_force_call_SolveDrivetrainAWD(uint32_t car, uint32_t out, uint32_t dt)
{
    const uint32_t args[2] = { out, dt };
    if (FZ_HOT() == 1 && CCarDynamics_TrySolveDrivetrain(car, out, 1))
        return;
    tf_guest_call(sub_000E75C0, car, args, 2);
}

/* ---- typed roots ------------------------------------------------------------------ */

void CCarDynamics_ComputeForces(uint32_t car, uint32_t force, uint32_t torque, uint32_t dt)
{
    TfCar k;
    if (!tf_car_setup(NM_F(car), &k)) {
        const uint32_t args[3] = { force, torque, dt };
        tf_guest_call(sub_000E8C90_gen, car, args, 3);
        return;
    }
    tf_forces(&k, car, NM_F(force), NM_F(torque), (const float *)&dt);
}

void CCarDynamics_ComputeDerivatives(uint32_t car_va, uint32_t out_va, uint32_t dt)
{
    const float *const car = NM_F(car_va);
    float *const out = NM_F(out_va);
    int i, j;
    CCarDynamics_ComputeForces(car_va, out_va, out_va + 0xCu, dt);
    tyre_force_call_UpdateSteering(car_va, out_va, dt);
    if (INT(car, CF_DRIVEN_WHEELS) == 2u)
        tyre_force_call_SolveDrivetrainAWD(car_va, out_va, dt);
    else
        tyre_force_call_SolveDrivetrain2WD(car_va, out_va, dt);
    for (i = 0; i < 4; i++) {
        /* a wheel's fields that go into its 0x34 bytes from +0x2C on */
        static const uint8_t field[11] = { 0x138 / 4, 0x13C / 4, 0x140 / 4, 0x158 / 4, 0x170 / 4, 0x188 / 4, 0x1A0 / 4,
                                           0x1C0 / 4, 0x1C8 / 4, 0x1CC / 4, 0x1D0 / 4 };
        const float *const w = AT(car, CF_WHEELS) + i * (TF_SIZE / 4);
        float *const o = out + i * (0x34 / 4);
        const float turn = *AT(w, 0x244);
        *AT(o, 0x24) = 0.0f - turn;
        for (j = 0; j < 11; j++)
            INT(o, 0x2C + 4 * j) = *((const uint32_t *)w + field[j]);
    }
}

/* ---- guest entries ------------------------------------------------------------------ */

#define ARG(n) MEM32(g_esp + 4u * (n))

/* FZ_NATIVE_HOT=verify: the native form, its results kept and the memory put
 * back, then the lifted code, and the two compared. For functions that write
 * only into the car and what their arguments name. */
typedef struct { uint32_t at, size; } TfRegion;
NOINLINE void tf_verify(NmCheck *check, void (*native)(void), void (*lifted)(void), const TfRegion *region, int n)
{
    uint8_t before[0x1C00], after[0x1C00];
    const uint32_t esp = g_esp, ecx = g_ecx;
    uint32_t at = 0;
    int i, same = 1;
    for (i = 0; i < n; at += region[i++].size)
        memcpy(before + at, NM_B(region[i].at), region[i].size);
    native();
    for (at = 0, i = 0; i < n; at += region[i++].size) {
        memcpy(after + at, NM_B(region[i].at), region[i].size);
        memcpy(NM_B(region[i].at), before + at, region[i].size);
    }
    g_esp = esp;
    g_ecx = ecx;
    lifted();
    for (at = 0, i = 0; i < n; at += region[i++].size)
        same &= !memcmp(after + at, NM_B(region[i].at), region[i].size);
    nm_check(check, same);
}

static __forceinline int tf_state_ok(uint32_t car)
{
    return nm_no_nan(NM_F(car + CF_POSITION), 18);
}

/* CCarDynamics_ComputeTyreGrip. The lifted caller wrote the pedal's friction
 * scale into the wheel already. */
extern void sub_000E32E0_gen(void);
static TfCar tf_entry;                          /* the entries' own: the simulation is one thread */
static void run_000E32E0(void)
{
    TfSlip in;
    float long_, lat;
    NM_SLOT_ST(in.load, NM_LD(NM_F(g_esp + 8)));
    NM_SLOT_ST(in.along, NM_LD(NM_F(g_esp + 0xC)));
    NM_SLOT_ST(in.across, NM_LD(NM_F(g_esp + 0x10)));
    NM_SLOT_ST(in.slip, NM_LD(NM_F(g_esp + 0x14)));
    tf_tyre_grip(&tf_entry, NM_F(g_ecx), ARG(1), &in, &long_, &lat);
    *NM_F(ARG(6)) = long_;
    *NM_F(ARG(7)) = lat;
    g_esp += 0x20;
}
void nat_000E32E0(void)
{
    static NmCheck check = { "CCarDynamics_ComputeTyreGrip" };
    const int mode = FZ_HOT();
    if (mode)
        nm_x87_enter();
    if (!mode || !BYTE_(NM_F(ARG(1)), TF_CONTACT) || !nm_no_nan(NM_F(g_esp + 8), 4) || !tf_car_setup(NM_F(g_ecx), &tf_entry)) {
        sub_000E32E0_gen();
        return;
    }
    if (mode == 2) {
        const uint32_t state = MEM32(g_ecx + CF_SPIN_STATE);
        const TfRegion r[4] = { { g_ecx, CF_SIZE }, { ARG(6), 4 }, { ARG(7), 4 }, { state + 0x68, state ? 0x28 : 0 } };
        tf_verify(&check, run_000E32E0, sub_000E32E0_gen, r, 4);
        return;
    }
    run_000E32E0();
}

/* CCarDynamics_ComputeWheelDirections. */
extern void sub_000E3150_gen(void);
void nat_000E3150(void)
{
    static NmCheck check = { "CCarDynamics_ComputeWheelDirections" };
    const int mode = FZ_HOT();
    const uint32_t n = ARG(1), wheel = ARG(2), along = ARG(3), across = ARG(4);
    TfVec a, b;
    float v[6];
    if (!mode || !nm_no_nan(NM_F(n), 3) || !nm_no_nan(NM_F(wheel + TF_AXLE), 3) || across - n + 11u < 23u || across - along + 11u < 23u) {
        sub_000E3150_gen();
        return;
    }
    tf_directions(NM_F(n), NM_F(wheel + TF_AXLE), &a, &b);
    if (mode == 2) {
        tf_to_guest(v, &a);
        tf_to_guest(v + 3, &b);
        sub_000E3150_gen();
        nm_check(&check, !memcmp(v, NM_F(along), 12) && !memcmp(v + 3, NM_F(across), 12));
        return;
    }
    tf_to_guest(NM_F(along), &a);
    tf_to_guest(NM_F(across), &b);
    g_esp += 0x14;
}

/* CCarDynamics_ComputeTyreForce. */
extern void sub_000E6A00_gen(void);
static void run_000E6A00(void)
{
    const float *const car = NM_F(g_ecx);
    const uint32_t force = ARG(1), torque = ARG(2), wheel = ARG(3);
    float *const w = NM_F(wheel);
    TfContact c;
    TfVec f, t;
    if (BYTE_(w, TF_CONTACT)) {
        tf_contact(car, w, &c);
        tf_tyre_force(&tf_entry, car, wheel, &c, &f, &t);
    } else {
        tf_clear_forces(w);
        memset(&f, 0, sizeof f);
        memset(&t, 0, sizeof t);
    }
    tf_to_guest(NM_F(force), &f);
    tf_to_guest(NM_F(torque), &t);
    g_esp += 0x10;
}
void nat_000E6A00(void)
{
    static NmCheck check = { "CCarDynamics_ComputeTyreForce" };
    const int mode = FZ_HOT();
    if (mode)
        nm_x87_enter();
    if (!mode || !tf_car_setup(NM_F(g_ecx), &tf_entry)) {
        sub_000E6A00_gen();
        return;
    }
    if (mode == 2) {
        const uint32_t state = MEM32(g_ecx + CF_SPIN_STATE);
        const TfRegion r[4] = { { g_ecx, CF_SIZE }, { ARG(1), 12 }, { ARG(2), 12 }, { state + 0x68, state ? 0x28 : 0 } };
        tf_verify(&check, run_000E6A00, sub_000E6A00_gen, r, 4);
        return;
    }
    run_000E6A00();
}

/* CCarDynamics_ComputeSpringForce. */
extern void sub_000E2BC0_gen(void);
static void run_000E2BC0(void)
{
    const float *const car = NM_F(g_ecx);
    const uint32_t force = ARG(1), torque = ARG(2);
    float *const w = NM_F(ARG(3));
    TfContact c;
    TfVec f, t;
    memset(&f, 0, sizeof f);
    memset(&t, 0, sizeof t);
    if (BYTE_(w, TF_CONTACT)) {
        tf_contact(car, w, &c);
        tf_spring_force(car, w, &c, &f, &t);
    } else {
        INT(w, TF_SPRING_FORCE) = 0;
        INT(w, TF_LOAD) = 0;
    }
    tf_to_guest(NM_F(force), &f);
    tf_to_guest(NM_F(torque), &t);
    g_esp += 0x10;
}
void nat_000E2BC0(void)
{
    static NmCheck check = { "CCarDynamics_ComputeSpringForce" };
    const int mode = FZ_HOT();
    if (!mode || !tf_state_ok(g_ecx)) {
        sub_000E2BC0_gen();
        return;
    }
    nm_x87_enter();
    if (mode == 2) {
        const TfRegion r[3] = { { ARG(3), TF_SIZE }, { ARG(1), 12 }, { ARG(2), 12 } };
        tf_verify(&check, run_000E2BC0, sub_000E2BC0_gen, r, 3);
        return;
    }
    run_000E2BC0();
}

/* CCarDynamics_ApplySwayBar. */
extern void sub_000E2FA0_gen(void);
static void run_000E2FA0(void)
{
    tf_sway_bar(NM_F(g_ecx), NM_F(ARG(1)));
    g_esp += 8;
}
void nat_000E2FA0(void)
{
    static NmCheck check = { "CCarDynamics_ApplySwayBar" };
    const int mode = FZ_HOT();
    if (!mode || !tf_state_ok(g_ecx)) {
        sub_000E2FA0_gen();
        return;
    }
    if (mode == 2) {
        const TfRegion r[1] = { { g_ecx, CF_SIZE } };
        tf_verify(&check, run_000E2FA0, sub_000E2FA0_gen, r, 1);
        return;
    }
    run_000E2FA0();
}

/* CCarDynamics_ComputeAero. */
extern void sub_000DA2E0_gen(void);
static void run_000DA2E0(void)
{
    TfVec f, t;
    tf_aero(NM_F(g_ecx), &f, &t);
    tf_to_guest(NM_F(ARG(1)), &f);
    tf_to_guest(NM_F(ARG(2)), &t);
    g_esp += 0xC;
}
void nat_000DA2E0(void)
{
    static NmCheck check = { "CCarDynamics_ComputeAero" };
    const int mode = FZ_HOT();
    if (!mode || !tf_state_ok(g_ecx)) {
        sub_000DA2E0_gen();
        return;
    }
    nm_x87_enter();
    if (mode == 2) {
        const TfRegion r[3] = { { g_ecx, CF_SIZE }, { ARG(1), 12 }, { ARG(2), 12 } };
        tf_verify(&check, run_000DA2E0, sub_000DA2E0_gen, r, 3);
        return;
    }
    run_000DA2E0();
}

/* CCarDynamics_LimitTyreYawTorque. */
extern void sub_000E2A00_gen(void);
static void run_000E2A00(void)
{
    float *const car = NM_F(g_ecx), *const torque = NM_F(ARG(1));
    TfVec t;
    float speed2;
    int i;
    for (i = 0; i < 3; i++)
        NM_SLOT_ST(t.v[i], NM_LD(torque + i));
    NM_ST(&speed2, Vec3_GetLengthSquared(AT(car, CF_VELOCITY)));
    tf_limit_yaw(car, &t, &speed2);
    tf_to_guest(torque, &t);
    g_esp += 8;
}
void nat_000E2A00(void)
{
    static NmCheck check = { "CCarDynamics_LimitTyreYawTorque" };
    const int mode = FZ_HOT();
    if (!mode || !tf_state_ok(g_ecx) || !nm_no_nan(NM_F(ARG(1)), 3)) {
        sub_000E2A00_gen();
        return;
    }
    nm_x87_enter();
    if (mode == 2) {
        const TfRegion r[2] = { { g_ecx, CF_SIZE }, { ARG(1), 12 } };
        tf_verify(&check, run_000E2A00, sub_000E2A00_gen, r, 2);
        return;
    }
    run_000E2A00();
}

/* CCarDynamics_ApplyStandstillFriction. */
extern void sub_000E6090_gen(void);
static void run_000E6090(void)
{
    const float *const car = NM_F(g_ecx), *const so_far = NM_F(ARG(3));
    TfVec f, t, force;
    int i;
    memset(&f, 0, sizeof f);
    memset(&t, 0, sizeof t);
    for (i = 0; i < 3; i++)
        NM_SLOT_ST(force.v[i], NM_LD(so_far + i));
    if (tf_wheels_down(car) == 4u && !_mm_comigt_ss(Vec3_GetLengthSquared(AT(car, CF_VELOCITY)), NM_M(&NM_K(0x00486F48))))
        tf_standstill(&tf_entry, car, &f, &t, &force, NM_F(g_esp + 0x14));
    tf_to_guest(NM_F(ARG(1)), &f);
    tf_to_guest(NM_F(ARG(2)), &t);
    g_esp += 0x18;
}
void nat_000E6090(void)
{
    static NmCheck check = { "CCarDynamics_ApplyStandstillFriction" };
    const int mode = FZ_HOT();
    if (mode)
        nm_x87_enter();
    if (!mode || !nm_no_nan(NM_F(ARG(3)), 3) || !tf_car_setup(NM_F(g_ecx), &tf_entry)) {
        sub_000E6090_gen();
        return;
    }
    if (mode == 2) {
        const TfRegion r[2] = { { ARG(1), 12 }, { ARG(2), 12 } };
        tf_verify(&check, run_000E6090, sub_000E6090_gen, r, 2);
        return;
    }
    run_000E6090();
}

/* CCarDynamics_ComputeForces. */
static void run_000E8C90(void)
{
    tf_forces(&tf_entry, g_ecx, NM_F(ARG(1)), NM_F(ARG(2)), NM_F(g_esp + 0xC));
    g_esp += 0x10;
}
void nat_000E8C90(void)
{
    static NmCheck check = { "CCarDynamics_ComputeForces" };
    const int mode = FZ_HOT();
    if (mode)
        nm_x87_enter();
    if (!mode || !tf_car_setup(NM_F(g_ecx), &tf_entry)) {
        sub_000E8C90_gen();
        return;
    }
    if (mode == 2) {
        const uint32_t state = MEM32(g_ecx + CF_SPIN_STATE);
        const TfRegion r[4] = { { g_ecx, CF_SIZE }, { ARG(1), 12 }, { ARG(2), 12 }, { state + 0x68, state ? 0x28 : 0 } };
        tf_verify(&check, run_000E8C90, sub_000E8C90_gen, r, 4);
        return;
    }
    run_000E8C90();
}

/* CCarDynamics_ComputeDerivatives. verify is left to the lifted body, which
 * comes to the entry above: the drivetrain may run only once. A car the native
 * form is not for goes to the lifted ComputeForces from the typed root. */
void nat_000E9080(void)
{
    const int mode = FZ_HOT();
    const uint32_t car = g_ecx, out = ARG(1), dt = ARG(2);
    if (mode != 1) {
        sub_000E9080_gen();
        return;
    }
    nm_x87_enter();
    CCarDynamics_ComputeDerivatives(car, out, dt);
    g_esp += 0xC;
}

/* Vec3_GetLengthSquared (cdecl: v), result on the x87. */
extern void sub_00018A70_gen(void);
void nat_00018A70(void)
{
    static NmCheck check = { "Vec3_GetLengthSquared" };
    const int mode = FZ_HOT();
    float f;
    double v;
    if (!mode || !nm_no_nan(NM_F(ARG(1)), 3)) {
        sub_00018A70_gen();
        return;
    }
    NM_ST(&f, Vec3_GetLengthSquared(NM_F(ARG(1))));
    v = f;
    if (mode == 2) {
        sub_00018A70_gen();
        nm_check(&check, !memcmp(&g_fp_stack[g_fp_top], &v, sizeof v));
        return;
    }
    g_fp_top = (g_fp_top + 7u) & 7u;
    g_fp_stack[g_fp_top] = v;
    g_esp += 4;
}

/* Frame_RotateVector and Frame_InverseTransformPoint, thiscall: frame; out, v. */
extern void sub_000F9BE0_gen(void);
void nat_000F9BE0(void)
{
    static NmCheck check = { "Frame_RotateVector" };
    const int mode = FZ_HOT();
    const uint32_t out = ARG(1);
    float v[3];
    if (!mode || !nm_no_nan(NM_F(g_ecx + 0xC), 9) || !nm_no_nan(NM_F(ARG(2)), 3)) {
        sub_000F9BE0_gen();
        return;
    }
    if (mode == 2) {
        Frame_RotateVector(NM_F(g_ecx), v, NM_F(ARG(2)));
        sub_000F9BE0_gen();
        nm_check(&check, !memcmp(v, NM_F(out), sizeof v));
        return;
    }
    Frame_RotateVector(NM_F(g_ecx), NM_F(out), NM_F(ARG(2)));
    g_esp += 0xC;
}

extern void sub_000F9D40_gen(void);
void nat_000F9D40(void)
{
    static NmCheck check = { "Frame_InverseTransformPoint" };
    const int mode = FZ_HOT();
    const uint32_t out = ARG(1);
    float v[3];
    if (!mode || !nm_no_nan(NM_F(g_ecx), 12) || !nm_no_nan(NM_F(ARG(2)), 3)) {
        sub_000F9D40_gen();
        return;
    }
    if (mode == 2) {
        Frame_InverseTransformPoint(NM_F(g_ecx), v, NM_F(ARG(2)));
        sub_000F9D40_gen();
        nm_check(&check, !memcmp(v, NM_F(out), sizeof v));
        return;
    }
    Frame_InverseTransformPoint(NM_F(g_ecx), NM_F(out), NM_F(ARG(2)));
    g_esp += 0xC;
}
