/* The AI's line prediction: where a car's planned path is at a time, whether
 * two paths touch, and which piece of track holds a point.
 *
 * Roots while the callers are lifted: CLinePrediction_PredictCollision, with
 * everything it calls inside it, and Track_FindWaypointQuad. The small
 * functions are inline in ai_line.h; here are the large ones and the guest
 * entries of all of them.
 *
 * SSE stays scalar SSE and x87 stays x87, operation by operation. Two things
 * are used throughout, and are exact:
 *   - one x87 operation on floats that is stored to float at once gives the
 *     bits of the scalar SSE operation (the guest at 53 bits);
 *   - a comparison does not depend on which NaN it meets, so a function that
 *     returns an index or a flag needs no NaN test. */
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

/* Constants of the title (guest addresses). */
#define LINE_EPSILON_NEG    0x004C83A0u     /* -1e-6 */
#define LINE_EPSILON        0x004C2F0Cu     /*  1e-6 */
#define LINE_FOUR           0x00486F48u
#define LINE_NEG_HALF       0x00486F58u
#define LINE_FRACTION_LOW   0x0049B9D4u     /* -0.001: the quad's ends, with a margin */
#define LINE_FRACTION_HIGH  0x0049CBFCu     /*  1.001 */
#define LINE_INSIDE_LOW     0x004B649Cu     /* -0.01 */
#define LINE_INSIDE_HIGH    0x00499644u     /*  1.01 */
#define LINE_FAR            0x0049A954u     /*  1e5: start of a search for the nearest */
#define LINE_NO_TIME        0x00496D80u     /*  1e4 */
#define LINE_NO_OFFSET      0x004C8558u     /* -1e4 */
#define LINE_NO_DISTANCE    0x004C44DCu     /*  1e6 */
#define LINE_NEAR_LIMIT     0x00486E5Cu     /*  1000: distances from here on are not remembered */
#define LINE_FAR_STEPS      6               /* waypoints, 12 m: farther apart there is no contact */

/* ---- the quads of the track --------------------------------------------- */

/* The two edge points of the track at waypoint i, in the ground plane:
 * a at the smaller offset, d at the larger, x and z. Each factor is once the
 * first operand of a product and once the memory operand of another, so no
 * register is copied. */
static __forceinline void quad_edges(const uint32_t *s, int32_t i, __m128 *ax, __m128 *az, __m128 *dx, __m128 *dz)
{
    const float *side_x = TS_ARRAY(s, TS_SIDE_X) + i, *side_z = TS_ARRAY(s, TS_SIDE_Z) + i;
    const float *lo = TS_ARRAY(s, TS_OFFSET_MIN) + i, *hi = TS_ARRAY(s, TS_OFFSET_MAX) + i;
    __m128 r = _mm_setzero_ps(), a = r, b = r, c = r, d = r;
    NM_L(a, side_x); a = NM_MUL(a, NM_M(lo));
    NM_L(b, lo);     b = NM_MUL(b, NM_M(side_z));
    NM_L(c, hi);     c = NM_MUL(c, NM_M(side_x));
    NM_L(d, side_z); d = NM_MUL(d, NM_M(hi));
    NM_L(r, TS_ARRAY(s, TS_X) + i); a = NM_ADD(a, r); c = NM_ADD(c, r);
    NM_L(r, TS_ARRAY(s, TS_Z) + i); b = NM_ADD(b, r); d = NM_ADD(d, r);
    *ax = a; *az = b; *dx = c; *dz = d;
}

/* The point's side of the edge from p to q:
 * (p.z - q.z) * (x - p.x) + (q.x - p.x) * (z - p.z) >= 0. */
static __forceinline int quad_side(const NmSlot *p, const NmSlot *q, const NmSlot *point)
{
    __m128 a = _mm_setzero_ps(), b = a, c = a, d = a;
    NM_SLOT_L(a, p[0]);
    NM_SLOT_L(b, point[0]); b = NM_SUB(b, a);
    NM_SLOT_L(c, q[0]);     c = NM_SUB(c, a);
    NM_SLOT_L(a, p[1]);
    NM_SLOT_L(d, point[1]); d = NM_SUB(d, a);
    a = NM_SUB(a, NM_M(&q[1].f));
    a = NM_MUL(a, b);
    c = NM_MUL(c, d);
    return _mm_comige_ss(NM_ADD(a, c), _mm_setzero_ps());
}

/* The quad between waypoints i and j holds the point if the two edges along
 * the track have it on the same side as the two across (`side`). */
static __declspec(noinline) int quad_sides_agree(const uint32_t *s, int32_t i, int32_t j, const NmSlot *point, int side)
{
    NmSlot a[2], b[2], c[2], d[2];
    __m128 ax, az, dx, dz;
    quad_edges(s, i, &ax, &az, &dx, &dz);
    NM_SLOT_ST(a[0], ax); NM_SLOT_ST(a[1], az); NM_SLOT_ST(d[0], dx); NM_SLOT_ST(d[1], dz);
    quad_edges(s, j, &ax, &az, &dx, &dz);
    NM_SLOT_ST(b[0], ax); NM_SLOT_ST(b[1], az); NM_SLOT_ST(c[0], dx); NM_SLOT_ST(c[1], dz);
    return quad_side(a, b, point) == side && quad_side(c, d, point) == side;
}

/* Track_FindWaypointQuad (0x0023A3C0, thiscall: track; point, start, count,
 * exact). From `start` on, `count` quads (-1: the track's own start, all):
 * with exact the first whose four edges all have the point on one side, else
 * -1; without, among those whose two edges across the track do, the one whose
 * waypoint is nearest, else -1.
 *
 * The edges across the track belong to a waypoint, not to a quad: the title
 * makes one waypoint's twice, once as a quad's end and once as the next one's
 * start. With u = d.z - a.z and v = a.x - d.x (a, d the two edge points) the
 * start's value is  u * (x - d.x) + v * (z - d.z),  the end's is the negative
 * of  u * (x - a.x) + v * (z - a.z)  in every bit but the sign of a zero, and
 * `-e >= 0` is `e <= 0` for that too (and false for a NaN, as there). So a
 * waypoint costs one pass, and only the start's answer is carried over.
 * The edges along the track are looked at when those two agree: they have no
 * side effect, and without exact the title ignores them. */
int32_t Track_FindWaypointQuad(uint32_t track, const float *point, int32_t start, int32_t count, int exact)
{
    const uint32_t *t = NM_U(track), *s = line_spline(track);
    const int32_t n = (int32_t)s[TS_COUNT / 4];
    const __m128 zero = _mm_setzero_ps();
    NmSlot at[2], best;                 /* the point's x and z: the caller may have just stored them */
    int32_t i, j, found = -1;
    int side = 0;
    if (start == -1)
        start = (int32_t)t[TS_SEARCH_START / 4];
    if (count == -1)
        count = n;
    if (count <= 0)
        return -1;
    NM_SLOT_ST(at[0], NM_LD(point + 0));
    NM_SLOT_ST(at[1], NM_LD(point + 2));
    NM_SLOT_ST(best, NM_LD(&NM_K(LINE_FAR)));
    j = line_wrap(start, n);
    if (j < 0)
        j += n;
    i = -1;
    for (;;) {
        __m128 ax, az, dx, dz, x = zero, z = zero, xe = zero, ze = zero;
        quad_edges(s, j, &ax, &az, &dx, &dz);
        NM_SLOT_L(xe, at[0]); xe = NM_SUB(xe, ax);
        ax = NM_SUB(ax, dx);                                    /* v */
        NM_SLOT_L(x, at[0]);  x = NM_SUB(x, dx);
        NM_SLOT_L(ze, at[1]); ze = NM_SUB(ze, az);
        NM_SLOT_L(z, at[1]);  z = NM_SUB(z, dz);
        dz = NM_SUB(dz, az);                                    /* u */
        xe = NM_ADD(NM_MUL(xe, dz), NM_MUL(ze, ax));            /* as the end of quad i */
        x = NM_ADD(NM_MUL(x, dz), NM_MUL(z, ax));               /* as the start of quad j */
        if (i >= 0) {
            if (_mm_comile_ss(xe, zero) == side) {
                if (exact) {
                    if (quad_sides_agree(s, i, j, at, side))
                        return i;
                } else {
                    __m128 px = zero, py = zero, pz = zero, b = zero;
                    NM_L(px, TS_ARRAY(s, TS_X) + i); px = NM_SUB(px, NM_M(&at[0].f)); px = NM_MUL(px, px);
                    NM_L(py, TS_ARRAY(s, TS_Y) + i); py = NM_SUB(py, NM_M(point + 1)); py = NM_MUL(py, py);
                    NM_L(pz, TS_ARRAY(s, TS_Z) + i); pz = NM_SUB(pz, NM_M(&at[1].f)); pz = NM_MUL(pz, pz);
                    px = _mm_sqrt_ss(NM_ADD(NM_ADD(px, py), pz));
                    NM_SLOT_L(b, best);
                    if (_mm_comigt_ss(b, px)) {
                        NM_SLOT_ST(best, px);
                        found = i;
                    }
                }
            }
            if (--count == 0)
                return found;
        }
        side = _mm_comige_ss(x, zero);
        i = j;
        if (++j == n)
            j = 0;
    }
}

/* fsqrt in place: with /arch:SSE the compiler calls the library for sqrt(),
 * and every register that lives across the call goes to memory. */
static __forceinline double line_fsqrt(const float *x)
{
#if defined(_MSC_VER) && defined(_M_IX86)
    double r;
    __asm {
        mov eax, x
        fld dword ptr [eax]
        fsqrt
        fstp r
    }
    return r;
#else
    return sqrt((double)*x);
#endif
}

/* The bits of a float the function has just stored, for tests in integer
 * registers: a compare of floats is VectorPath and costs three more
 * instructions to branch on. */
#define LINE_BITS(slot)     nm_bits(&(slot).f)
#define LINE_ABS_BITS(slot) (nm_bits(&(slot).f) & 0x7FFFFFFFu)

/* Where a point lies in a quad given by two points and the directions across
 * at them: the root of the quadratic that makes (point - p0 - t * (p1 - p0))
 * parallel to (side0 + t * (side1 - side0)), then the position along that.
 * The coordinates come as pointers. *t is always set, *o only with the
 * result 1.
 *   with a = point - p0, b = p1 - p0, d = side1 - side0, s = side0:
 *   A = d.x b.z - d.z b.x
 *   B = (s.x b.z - a.z d.x) - (s.z b.x - a.x d.z)
 *   C = a.x s.z - a.z s.x
 * A about 0: t = 1 if B is too, else t = -C / B. Otherwise
 * t = C / (-0.5 * (sign(B) * sqrt(B^2 - 4AC) + B)), in x87; sign(B) is 1 or
 * -1, so its product is exact and becomes an addition or a subtraction.
 * In A, B and C each of the eight values is once a first operand and once a
 * memory operand. The tests on stored floats are on their bits; they answer
 * as the title's compares do, and for a NaN, where that is not so, t or o
 * comes out as a NaN as well. */
static __forceinline int quad_inverse_bilinear(const float *px, const float *pz, const float *p0x, const float *p0z,
                                               const float *s0x, const float *s0z, const float *p1x, const float *p1z,
                                               const float *s1x, const float *s1z, __m128 *t, __m128 *o)
{
    const __m128 zero = _mm_setzero_ps();
    const uint32_t epsilon = nm_bits(&NM_K(LINE_EPSILON));
    NmSlot ax, az, bx, bz, dx, dz, sx, sz, k;
    __m128 a = zero, b = zero, c = zero, u = zero, v = zero, f = zero;
    NM_L(v, p0x);
    u = NM_LD(px); NM_SLOT_ST(ax, NM_SUB(u, v));
    NM_L(u, p1x);  NM_SLOT_ST(bx, NM_SUB(u, v));
    NM_L(v, p0z);
    u = NM_LD(pz); NM_SLOT_ST(az, NM_SUB(u, v));
    NM_L(u, p1z);  NM_SLOT_ST(bz, NM_SUB(u, v));
    NM_L(v, s0x);  NM_SLOT_ST(sx, v);
    NM_L(u, s1x);  NM_SLOT_ST(dx, NM_SUB(u, v));
    NM_L(v, s0z);  NM_SLOT_ST(sz, v);
    NM_L(u, s1z);  NM_SLOT_ST(dz, NM_SUB(u, v));

    NM_SLOT_L(b, bz); b = NM_MUL(b, NM_M(&sx.f));
    NM_SLOT_L(u, az); u = NM_MUL(u, NM_M(&dx.f)); b = NM_SUB(b, u);
    NM_SLOT_L(u, sz); u = NM_MUL(u, NM_M(&bx.f));
    NM_SLOT_L(v, dz); v = NM_MUL(v, NM_M(&ax.f)); u = NM_SUB(u, v);
    b = NM_SUB(b, u);                                       /* B */
    NM_SLOT_L(a, dx); a = NM_MUL(a, NM_M(&bz.f));
    NM_SLOT_L(u, bx); u = NM_MUL(u, NM_M(&dz.f));
    a = NM_SUB(a, u);                                       /* A */
    NM_SLOT_L(c, ax); c = NM_MUL(c, NM_M(&sz.f));
    NM_SLOT_L(u, sx); u = NM_MUL(u, NM_M(&az.f));
    c = NM_SUB(c, u);                                       /* C */
    NM_SLOT_ST(k, a);
    if (LINE_ABS_BITS(k) < epsilon) {
        NM_SLOT_ST(k, b);
        if (LINE_ABS_BITS(k) < epsilon) {
            NM_L(f, &NM_K(NM_ONE));
            goto held;
        }
        NM_ST(&k.f, NM_SUB(zero, NM_DIV(c, b)));
    } else {
        NmSlot bs, cs;
        double r;
        NM_SLOT_ST(bs, b);
        NM_SLOT_ST(cs, c);
        NM_L(u, &NM_K(LINE_FOUR));
        c = NM_MUL(NM_MUL(c, a), u);
        b = NM_SUB(NM_MUL(b, b), c);
        NM_SLOT_ST(k, b);
        if (LINE_BITS(k) > 0x80000000u && LINE_BITS(k) <= 0xFF800000u) {    /* below 0: no root */
            *t = NM_LD(&NM_K(NM_NEG1));
            return 0;
        }
        r = RECOMP_FP_PC(line_fsqrt(&k.f));
        r = LINE_BITS(bs) <= 0x80000000u ? RECOMP_FP_PC(r + bs.f) : RECOMP_FP_PC(bs.f - r);
        r = RECOMP_FP_PC(r * NM_K(LINE_NEG_HALF));
        k.f = (float)RECOMP_FP_PC(cs.f / r);
    }
    f = NM_LD(&k.f);
    if (LINE_BITS(k) > 0x3F800000u) {                       /* not in [0, 1] */
        if (_mm_comigt_ss(NM_LD(&NM_K(LINE_FRACTION_LOW)), f) || _mm_comigt_ss(f, NM_M(&NM_K(LINE_FRACTION_HIGH)))) {
            *t = f;
            return 0;
        }
        if (_mm_comigt_ss(zero, f))
            f = zero;
        else if (_mm_comigt_ss(f, NM_M(&NM_K(NM_ONE))))
            f = NM_LD(&NM_K(NM_ONE));
    }
held:
    *t = f;
    NM_SLOT_L(u, dx); u = NM_ADD(NM_MUL(u, f), NM_M(&sx.f));
    NM_SLOT_L(v, dz); v = NM_ADD(NM_MUL(v, f), NM_M(&sz.f));
    /* divide by the longer component */
    NM_SLOT_ST(dx, u);
    NM_SLOT_ST(dz, v);
    if (LINE_ABS_BITS(dz) > LINE_ABS_BITS(dx)) {
        NM_SLOT_L(a, az); NM_SLOT_L(b, bz);
        *o = NM_DIV(NM_SUB(a, NM_MUL(b, f)), v);
    } else {
        NM_SLOT_L(a, ax); NM_SLOT_L(b, bx);
        *o = NM_DIV(NM_SUB(a, NM_MUL(b, f)), u);
    }
    return 1;
}

/* Quad2D_InverseBilinear (0x0022DC70, cdecl: point, p0, side0, p1, side1,
 * fraction, offset). */
int Quad2D_InverseBilinear(const float *point, const float *p0, const float *side0, const float *p1, const float *side1,
                           float *fraction, float *offset)
{
    __m128 t = _mm_setzero_ps(), o = t;
    const int found = quad_inverse_bilinear(point, point + 1, p0, p0 + 1, side0, side0 + 1, p1, p1 + 1,
                                            side1, side1 + 1, &t, &o);
    NM_ST(fraction, t);
    if (found)
        NM_ST(offset, o);
    return found;
}

/* Track_GetFractionAndOffsetInQuad (0x0023A930, thiscall: track; point,
 * index, unused, fraction, offset): a point's place in the quad after
 * waypoint `index`, held to the quad: the fraction to [0, 1], the offset to
 * the wider of the two waypoints' edges. 1 if the point was inside. */
int Track_GetFractionAndOffsetInQuad(uint32_t track, const float *point, int32_t index, float *fraction, float *offset)
{
    const uint32_t *s = line_spline(track);
    const int32_t n = (int32_t)s[TS_COUNT / 4];
    const __m128 zero = _mm_setzero_ps();
    const float *edge;
    __m128 t = zero, o = zero, lo = zero, hi = zero, held, u = zero;
    int32_t next = line_wrap(index + 1, n);
    int inside;
    if (next < 0)
        next += n;
    if (!quad_inverse_bilinear(point + 0, point + 2,
                               TS_ARRAY(s, TS_X) + index, TS_ARRAY(s, TS_Z) + index,
                               TS_ARRAY(s, TS_SIDE_X) + index, TS_ARRAY(s, TS_SIDE_Z) + index,
                               TS_ARRAY(s, TS_X) + next, TS_ARRAY(s, TS_Z) + next,
                               TS_ARRAY(s, TS_SIDE_X) + next, TS_ARRAY(s, TS_SIDE_Z) + next, &t, &o)) {
        t = zero;
        o = zero;
    }
    inside = _mm_comigt_ss(t, NM_M(&NM_K(LINE_INSIDE_LOW))) && _mm_comigt_ss(NM_LD(&NM_K(LINE_INSIDE_HIGH)), t);
    if (_mm_comigt_ss(zero, t))
        t = zero;
    else if (_mm_comigt_ss(t, NM_M(&NM_K(NM_ONE))))
        t = NM_LD(&NM_K(NM_ONE));
    NM_ST(fraction, t);
    edge = TS_ARRAY(s, TS_OFFSET_MIN);
    NM_L(lo, edge + next); NM_L(u, edge + index);
    if (_mm_comigt_ss(lo, u))
        lo = u;
    edge = TS_ARRAY(s, TS_OFFSET_MAX);
    NM_L(hi, edge + index); NM_L(u, edge + next);
    if (!_mm_comigt_ss(hi, u))
        hi = u;
    held = _mm_comigt_ss(lo, o) ? lo : o;
    if (_mm_comigt_ss(held, hi))
        held = hi;
    NM_ST(offset, held);
    /* equal, and neither a NaN */
    return inside && _mm_comige_ss(o, held) && _mm_comige_ss(held, o);
}

/* ---- a predicted path --------------------------------------------------- */

/* The first point of a path that is not in the past. */
static __forceinline int32_t line_first_ahead(const uint32_t *lp)
{
    const float *time = NM_F(lp[LP_TIMES / 4]);
    const int32_t count = (int32_t)lp[LP_COUNT / 4];
    const __m128 zero = _mm_setzero_ps();
    __m128 now = zero, t = zero;
    int32_t i = 0;
    NM_L(now, (const float *)lp + LP_NOW / 4);
    while (i < count) {
        NM_L(t, time + i);
        if (!_mm_comigt_ss(zero, NM_SUB(t, now)))
            break;
        i++;
    }
    return i;
}

/* CLinePrediction_SampleAtTime (0x0022F880, thiscall: path; time, waypoint,
 * fraction, offset, speed, dir). Before the path's first point it goes from
 * the car's present state to that point; otherwise between the two points
 * around the time. offset and speed are x87 in the first case and SSE in the
 * second, as in the title. */
int CLinePrediction_SampleAtTime(uint32_t self, __m128 time, int32_t *waypoint, float *fraction, float *offset,
                                 float *speed, float *dir)
{
    const uint32_t *lp = NM_U(self);
    const __m128 zero = _mm_setzero_ps();
    const float *times, *p, *q;
    __m128 now = zero, t0 = zero, t1 = zero, w0, w1, u = zero, v = zero, x = zero, y = zero, z = zero;
    int32_t i = 0, count, n;
    if (_mm_comigt_ss(zero, time) || !((const uint8_t *)lp)[LP_VALID])
        return 0;
    times = NM_F(lp[LP_TIMES / 4]);
    count = (int32_t)lp[LP_COUNT / 4];
    NM_L(now, (const float *)lp + LP_NOW / 4);
    for (;;) {
        NM_L(t1, times + i + 1); t1 = NM_SUB(t1, now);
        if (!_mm_comigt_ss(time, t1) || i >= count)
            break;
        i++;
    }
    if (i == count)
        return 0;
    NM_L(t0, times); t0 = NM_SUB(t0, now);
    if (_mm_comigt_ss(t0, time)) {
        const uint32_t context = NM_U(lp[LP_CAR / 4])[PLC_OF_CAR / 4];
        const float *state = NM_F(context);
        float a, b;
        double r;
        *waypoint = (int32_t)lp[LP_FIRST / 4];
        w0 = NM_DIV(NM_SUB(t0, time), t0);
        w1 = NM_DIV(time, t0);
        NM_ST(&a, w0);
        NM_ST(&b, w1);
        NM_L(u, CPlayerContext_WaypointFractionOf(context));
        NM_L(v, &NM_K(NM_ONE)); v = NM_SUB(v, u);
        NM_ST(fraction, NM_ADD(NM_MUL(v, w1), NM_MUL(u, w0)));
        r = RECOMP_FP_PC(CPlayerContext_GetTrackOffset(context) * a);
        *offset = (float)RECOMP_FP_PC(r + RECOMP_FP_PC((double)b * *NM_F(lp[LP_OFFSETS / 4])));
        r = RECOMP_FP_PC(CPlayerContext_GetForwardSpeed(context) * a);
        *speed = (float)RECOMP_FP_PC(r + RECOMP_FP_PC((double)b * *NM_F(lp[LP_SPEEDS / 4])));
        p = NM_F(lp[LP_DIRS / 4]);
        q = state + PLC_FORWARD / 4;
        NM_L(x, q + 0); x = NM_MUL(x, w0); NM_L(u, p + 0); x = NM_ADD(x, NM_MUL(u, w1));
        NM_L(y, q + 1); y = NM_MUL(y, w0); NM_L(u, p + 1); y = NM_ADD(y, NM_MUL(u, w1));
        NM_L(z, q + 2); z = NM_MUL(z, w0); NM_L(u, p + 2); z = NM_ADD(z, NM_MUL(u, w1));
        NM_ST(dir + 0, x);
        NM_ST(dir + 1, y);
        NM_ST(dir + 2, z);
        return 1;
    }
    n = (int32_t)line_spline(*NM_U(TS_TRACK))[TS_COUNT / 4];
    *waypoint = line_wrap((int32_t)lp[LP_FIRST / 4] + i, n);
    NM_L(t0, times + i); t0 = NM_SUB(t0, now);
    if (_mm_comige_ss(t0, t1) && _mm_comige_ss(t1, t0)) {           /* two points at one time */
        const uint32_t *d = NM_U(lp[LP_DIRS / 4]) + 3 * i;
        *(uint32_t *)fraction = 0;
        *(uint32_t *)offset = NM_U(lp[LP_OFFSETS / 4])[i];
        *(uint32_t *)speed = NM_U(lp[LP_SPEEDS / 4])[i];
        ((uint32_t *)dir)[0] = d[0];
        ((uint32_t *)dir)[1] = d[1];
        ((uint32_t *)dir)[2] = d[2];
        return 1;
    }
    u = NM_SUB(t1, t0);
    w1 = NM_DIV(NM_SUB(time, t0), u);                               /* weight of point i + 1 */
    w0 = NM_DIV(NM_SUB(t1, time), u);                               /* weight of point i */
    NM_ST(fraction, w1);
    p = NM_F(lp[LP_OFFSETS / 4]) + i;
    NM_L(x, p + 1); x = NM_MUL(x, w1); NM_L(v, p + 0); x = NM_ADD(x, NM_MUL(v, w0));
    NM_ST(offset, x);
    p = NM_F(lp[LP_SPEEDS / 4]) + i;
    NM_L(x, p + 1); x = NM_MUL(x, w1); NM_L(v, p + 0); x = NM_ADD(x, NM_MUL(v, w0));
    NM_ST(speed, x);
    p = NM_F(lp[LP_DIRS / 4]) + 3 * i;
    NM_L(x, p + 0); x = NM_MUL(x, w0); NM_L(v, p + 3); x = NM_ADD(x, NM_MUL(v, w1));
    NM_L(y, p + 1); y = NM_MUL(y, w0); NM_L(v, p + 4); y = NM_ADD(y, NM_MUL(v, w1));
    NM_L(z, p + 2); z = NM_MUL(z, w0); NM_L(v, p + 5); z = NM_ADD(z, NM_MUL(v, w1));
    NM_ST(dir + 0, x);
    NM_ST(dir + 1, y);
    NM_ST(dir + 2, z);
    return 1;
}

/* CLinePrediction_GetTimeGapToCar (0x0022ECD0, thiscall: path; car, seconds):
 * the time this path needs to where the other car is now, or, with the other
 * behind, minus the time the other needs to here. 1e4 beyond the end of a
 * path, -1 without a path. */
int CLinePrediction_GetTimeGapToCar(uint32_t self, uint32_t car, float *seconds)
{
    const uint32_t *a = NM_U(self), *b;
    uint32_t other;
    __m128 t = _mm_setzero_ps();
    int32_t n, wa, wb, d;
    if (!((const uint8_t *)a)[LP_VALID]) {
        *(uint32_t *)seconds = nm_bits(&NM_K(NM_NEG1));
        return 0;
    }
    other = NM_U(NM_U(car)[PLC_OF_CAR / 4])[PLC_PREDICTION / 4];
    b = NM_U(other);
    if (!other || !((const uint8_t *)b)[LP_VALID]) {
        *(uint32_t *)seconds = nm_bits(&NM_K(LINE_NO_TIME));
        return 0;
    }
    n = (int32_t)line_spline(*NM_U(TS_TRACK))[TS_COUNT / 4];
    wa = line_wrap((int32_t)a[LP_FIRST / 4] + line_first_ahead(a), n);
    wb = line_wrap((int32_t)b[LP_FIRST / 4] + line_first_ahead(b), n);
    d = wb - wa;
    if (d > n / 2)
        d = wa - wb + n;            /* the title's: positive, although the way is backwards */
    else if (d < -(n / 2))
        d += n;
    if (d >= 0) {
        if (d >= (int32_t)a[LP_COUNT / 4]) {
            *(uint32_t *)seconds = nm_bits(&NM_K(LINE_NO_TIME));
        } else {
            NM_L(t, NM_F(a[LP_TIMES / 4]) + d);
            NM_ST(seconds, NM_SUB(t, NM_M((const float *)a + LP_NOW / 4)));
        }
        return 1;
    }
    if (-d >= (int32_t)b[LP_COUNT / 4]) {
        *(uint32_t *)seconds = nm_bits(&NM_K(LINE_NO_TIME));
    } else {
        NM_L(t, NM_F(b[LP_TIMES / 4]) - d);
        t = NM_SUB(t, NM_M((const float *)b + LP_NOW / 4));
        NM_ST(seconds, NM_SUB(_mm_setzero_ps(), t));
    }
    return 0;
}

/* ---- contact of two paths ----------------------------------------------- */

/* CLinePrediction_GetCarClearanceSq (0x0022E7B0) on its values: each car is a
 * circle at its front and one at its rear, `axle` before and behind the
 * middle. The smallest |distance|^2 - r^2 of the four pairs, 0 as soon as one
 * is negative. The sign of a difference does not matter to its square, so
 * the pairs are taken in the direction that uses each stored value once as a
 * memory operand; which pair comes first does not matter to the smallest. */
#define LINE_CIRCLE_PAIR(p, q)                                                       \
    NM_SLOT_L(x, (p)[0]); x = NM_SUB(x, NM_M(&(q)[0].f)); x = NM_MUL(x, x);          \
    NM_SLOT_L(y, (p)[1]); y = NM_SUB(y, NM_M(&(q)[1].f)); y = NM_MUL(y, y);          \
    x = NM_ADD(x, y);                                                                \
    NM_SLOT_L(z, (p)[2]); z = NM_SUB(z, NM_M(&(q)[2].f)); z = NM_MUL(z, z);          \
    x = NM_ADD(x, z);                                                                \
    x = NM_SUB(x, r2);                                                               \
    if (_mm_comigt_ss(zero, x))                                                      \
        return zero;                                                                 \
    m = _mm_min_ss(x, m)            /* the title's m > x ? x : m, NaN too */
#define LINE_CIRCLES(k, p, dir, front, rear)                                         \
    NM_L(x, (dir) + (k)); x = NM_MUL(x, m);                                          \
    NM_L(y, (p) + (k));   NM_SLOT_ST((rear)[k], NM_SUB(y, x));                       \
    y = NM_LD((p) + (k)); NM_SLOT_ST((front)[k], NM_ADD(y, x))
static __m128 line_clearance_sq(const float *pa, const float *da, const float *axle_a, const float *pb,
                                const float *db, const float *axle_b, __m128 r)
{
    const __m128 zero = _mm_setzero_ps();
    const __m128 r2 = NM_MUL(r, r);
    NmSlot fa[3], ra[3], fb[3], rb[3];
    __m128 m = zero, x = zero, y = zero, z = zero;
    NM_L(m, axle_a);
    LINE_CIRCLES(0, pa, da, fa, ra);
    LINE_CIRCLES(1, pa, da, fa, ra);
    LINE_CIRCLES(2, pa, da, fa, ra);
    NM_L(m, axle_b);
    LINE_CIRCLES(0, pb, db, fb, rb);
    LINE_CIRCLES(1, pb, db, fb, rb);
    LINE_CIRCLES(2, pb, db, fb, rb);
    NM_L(m, &NM_K(LINE_FAR));
    LINE_CIRCLE_PAIR(fa, fb);
    LINE_CIRCLE_PAIR(rb, fa);
    LINE_CIRCLE_PAIR(ra, rb);
    LINE_CIRCLE_PAIR(fb, ra);
    return m;
}

/* One of the two paths while they are walked: its point i lies at waypoint w
 * and is reached at t, the next at t1 (from now). */
typedef struct {
    NmSlot t, t1;
    const float *time, *offset, *dir;
    float now;
    int32_t i, w, last;             /* last: index of the last point */
    const float *lp;
} LinePath;

/* What a prediction gives. Floats as bits: they are copied, not computed. */
typedef struct {
    uint32_t distance, time, offset;
    int32_t waypoint;
    int hit;
    int looked;                     /* margin is to be stored */
    float margin;
} LineContact;

static __forceinline void line_path_open(LinePath *p, const uint32_t *lp)
{
    p->lp = (const float *)lp;
    p->time = NM_F(lp[LP_TIMES / 4]);
    p->offset = NM_F(lp[LP_OFFSETS / 4]);
    p->dir = NM_F(lp[LP_DIRS / 4]);
    *(uint32_t *)&p->now = lp[LP_NOW / 4];
    p->last = (int32_t)lp[LP_COUNT / 4] - 1;
}

/* time of point i of a path, from now */
static __forceinline __m128 line_time(const LinePath *p, int32_t i)
{
    __m128 t = _mm_setzero_ps();
    NM_L(t, p->time + i);
    return NM_SUB(t, NM_LD(&p->now));      /* four bytes: they were stored as four */
}

/* to the next point; the title goes on past the last one while the other path
 * still has points */
static __forceinline void line_path_step(LinePath *p, int32_t n)
{
    __m128 t = _mm_setzero_ps();
    NM_SLOT_L(t, p->t1);
    NM_SLOT_ST(p->t, t);
    p->i++;
    if (++p->w == n)
        p->w = 0;
    NM_SLOT_ST(p->t1, line_time(p, p->i + 1));
}

/* the path whose next point comes first moves on; past the end the time is
 * the look-ahead time, which ends the walk */
#define LINE_STEP() do {                                                             \
    __m128 a_ = zero, b_ = zero;                                                     \
    LinePath *q_;                                                                    \
    NM_SLOT_L(a_, own.t1);                                                           \
    NM_SLOT_L(b_, oth.t1);                                                           \
    q_ = _mm_comigt_ss(b_, a_) ? &own : &oth;                                        \
    if (q_->i >= q_->last)                                                           \
        NM_SLOT_ST(cur, lookahead);                                                  \
    line_path_step(q_, n);                                                           \
} while (0)
#define LINE_AT_END()                                                                \
    (NM_SLOT_L(u, cur), !_mm_comigt_ss(lookahead, u) || (own.i > own.last && oth.i > oth.last))

/* CLinePrediction_PredictCollision without its cache and its outputs: both
 * paths are valid. Walks them in time order. At each step the path whose
 * point is earlier is interpolated to the time of the other's point, and the
 * two cars are compared as circles; every second step the title only moves
 * on. Works on locals and writes nothing to the guest.
 *
 * What is left out against the title, with the same results:
 *   - the directions are made only when the outer circles touch;
 *   - the interpolated and the fixed path take the same code: they enter the
 *     distance as a squared difference, and the clearance the same way;
 *   - a distance of 1e5 (the steps that only move on) is never remembered. */
static void line_contact(const uint32_t *self, const uint32_t *other, __m128 lookahead, LineContact *out)
{
    const __m128 zero = _mm_setzero_ps();
    const uint32_t *s = line_spline(*NM_U(TS_TRACK));
    const int32_t n = (int32_t)s[TS_COUNT / 4], half_lap = n / 2;
    const float *centre[3], *side[3];
    LinePath own, oth;
    NmSlot cur, best, car_radius;
    uint32_t best_time, best_offset;
    int32_t best_waypoint, first_own, first_oth, end_own, end_oth;
    __m128 u = zero, v = zero;

    first_own = (int32_t)self[LP_FIRST / 4];
    first_oth = (int32_t)other[LP_FIRST / 4];
    end_own = first_own + (int32_t)self[LP_COUNT / 4];
    end_oth = first_oth + (int32_t)other[LP_COUNT / 4];
    if (first_oth - first_own > half_lap) {
        first_own += n;
        end_own += n;
    } else if (first_oth - first_own < -half_lap) {
        first_oth += n;
        end_oth += n;
    }
    if (first_own < first_oth ? end_own < first_oth : first_own > end_oth) {
        out->waypoint = first_own % n;          /* the paths have no waypoint in common */
        return;
    }

    line_path_open(&own, self);
    line_path_open(&oth, other);
    own.i = line_first_ahead(self);
    oth.i = line_first_ahead(other);
    u = line_time(&own, own.i);
    v = line_time(&oth, oth.i);
    if (_mm_comigt_ss(u, v)) {                  /* the other path up to this one's time */
        while (_mm_comigt_ss(u, line_time(&oth, oth.i + 1))) {
            oth.i++;
            if (oth.i > oth.last)
                goto nothing;
        }
    } else {
        while (_mm_comigt_ss(v, line_time(&own, own.i + 1))) {
            own.i++;
            if (own.i > own.last)
                goto nothing;
        }
    }
    own.w = line_wrap((int32_t)self[LP_FIRST / 4] + own.i, n);
    oth.w = line_wrap((int32_t)other[LP_FIRST / 4] + oth.i, n);
    u = line_time(&own, own.i);
    v = line_time(&oth, oth.i);
    NM_SLOT_ST(own.t, u);
    NM_SLOT_ST(oth.t, v);
    NM_SLOT_ST(cur, _mm_comigt_ss(u, v) ? v : u);
    NM_SLOT_ST(own.t1, line_time(&own, own.i + 1));
    NM_SLOT_ST(oth.t1, line_time(&oth, oth.i + 1));

    centre[0] = TS_ARRAY(s, TS_X); centre[1] = TS_ARRAY(s, TS_Y); centre[2] = TS_ARRAY(s, TS_Z);
    side[0] = TS_ARRAY(s, TS_SIDE_X); side[1] = TS_ARRAY(s, TS_SIDE_Y); side[2] = TS_ARRAY(s, TS_SIDE_Z);
    NM_L(u, (const float *)other + LP_CAR_RADIUS / 4);
    NM_SLOT_ST(car_radius, NM_ADD(u, NM_M((const float *)self + LP_CAR_RADIUS / 4)));
    NM_L(u, &NM_K(LINE_NO_DISTANCE));
    NM_SLOT_ST(best, u);
    best_waypoint = -1;
    best_time = nm_bits(&NM_K(LINE_NO_TIME));
    best_offset = 0;

    for (;;) {
        const LinePath *move, *stay;            /* the interpolated path, the one at a point */
        __m128 near_by;
        int32_t steps;
        int own_moves;
        if (LINE_AT_END())
            break;
        NM_SLOT_L(u, own.t);
        NM_SLOT_L(v, oth.t);
        own_moves = _mm_comigt_ss(v, u);
        if (own_moves) {
            u = v;
            move = &own;
            stay = &oth;
        } else {
            move = &oth;
            stay = &own;
        }
        NM_SLOT_ST(cur, u);
        steps = oth.w - own.w;
        if (steps > half_lap)
            steps = n - steps;
        else if (steps < -half_lap)
            steps += n;
        else if (steps < 0)
            steps = -steps;
        if (steps > LINE_FAR_STEPS) {
            near_by = _mm_cvtsi32_ss(zero, steps * 2);      /* exact, as (float)steps * 2 */
        } else {
            const int32_t w = move->w, before = w ? w - 1 : n - 1, after = w + 1 == n ? 0 : w + 1;
            const float *offs = move->offset + move->i;
            float pm[4], ps[4], fs, os;
            NmSlot f, g;
            __m128 k = zero, half = zero, o = zero, x = zero, y = zero, z = zero, margin;
            double fd, od;
            int c;

            /* f: the interpolated path's fraction between its points; u is cur */
            NM_SLOT_L(x, move->t);
            NM_SLOT_L(y, move->t1);
            u = NM_DIV(NM_SUB(u, x), NM_SUB(y, x));
            if (_mm_comigt_ss(zero, u)) {
                u = zero;
            } else {
                NM_L(v, &NM_K(NM_ONE));
                if (_mm_comigt_ss(u, v))
                    u = v;
            }
            NM_ST(&fs, u);
            NM_SLOT_ST(f, u);
            NM_L(v, &NM_K(NM_ONE)); v = NM_SUB(v, u);
            NM_SLOT_ST(g, v);
            fd = fs;
            od = RECOMP_FP_PC(1.0 - fd);
            os = (float)RECOMP_FP_PC(RECOMP_FP_PC(fd * offs[1]) + RECOMP_FP_PC(od * offs[0]));

            /* the car that stays at its point */
            NM_L(o, stay->offset + stay->i);
            for (c = 0; c < 3; c++) {
                NM_L(x, side[c] + stay->w); x = NM_MUL(x, o);
                NM_ST(&ps[c], NM_ADD(x, NM_M(centre[c] + stay->w)));
            }
            /* the other one: ((centre + tangent * 2f * 0.5) + side * offset) */
            NM_L(k, &NM_K(NM_TWO)); k = NM_MUL(k, u);
            NM_L(half, &NM_K(NM_HALF));
            o = NM_LD(&os);
            for (c = 0; c < 3; c++) {
                NM_L(x, side[c] + w); x = NM_MUL(x, v);
                NM_L(y, side[c] + after); y = NM_MUL(y, u);
                x = NM_MUL(NM_ADD(x, y), o);
                NM_L(y, centre[c] + after); y = NM_SUB(y, NM_M(centre[c] + before));
                y = NM_MUL(NM_MUL(NM_MUL(y, half), k), half);
                y = NM_ADD(y, NM_M(centre[c] + w));
                NM_ST(&pm[c], NM_ADD(y, x));
            }

            /* the outer circles: r^2 - |difference|^2 */
            out->margin = (float)Float_RangeMap(cur.f, 0.0, ((const float *)self)[LP_MARGIN_TIME / 4], 1.0,
                                                ((const float *)self)[LP_MARGIN_END / 4]);
            out->looked = 1;
            z = NM_LD(&pm[2]); z = NM_SUB(z, NM_M(&ps[2])); z = NM_MUL(z, z);
            y = NM_LD(&pm[1]); y = NM_SUB(y, NM_M(&ps[1])); y = NM_MUL(y, y);
            x = NM_LD(&pm[0]); x = NM_SUB(x, NM_M(&ps[0])); x = NM_MUL(x, x);
            x = NM_ADD(NM_ADD(z, y), x);
            margin = NM_LD(&out->margin);
            NM_SLOT_L(y, car_radius); y = NM_MUL(y, margin); y = NM_MUL(y, y);
            if (_mm_comigt_ss(zero, NM_SUB(y, x))) {
                near_by = NM_SUB(x, y);                     /* the value is remembered without its sign */
            } else {
                const float *d0 = move->dir + 3 * move->i;
                float dm[4];
                NM_SLOT_L(u, f);
                NM_SLOT_L(v, g);
                for (c = 0; c < 3; c++) {
                    NM_L(x, d0 + c); x = NM_MUL(x, v);
                    NM_L(y, d0 + 3 + c); y = NM_MUL(y, u);
                    NM_ST(&dm[c], NM_ADD(x, y));
                }
                NM_L(x, (const float *)other + LP_AXLE_RADIUS / 4);
                x = NM_ADD(x, NM_M((const float *)self + LP_AXLE_RADIUS / 4));
                near_by = line_clearance_sq(pm, dm, move->lp + LP_AXLE / 4, ps, stay->dir + 3 * stay->i,
                                            stay->lp + LP_AXLE / 4, NM_MUL(x, margin));
                if (!_mm_comigt_ss(near_by, zero)) {        /* contact */
                    const float *own_offs = own.offset + own.i;
                    out->hit = 1;
                    out->distance = 0;
                    out->time = nm_bits(&cur.f);
                    out->waypoint = own.w;
                    out->offset = nm_bits(own_offs);
                    if (own_moves) {
                        const float *next = oth.time + oth.i + 1;
                        double q = RECOMP_FP_PC((double)own.t.f - oth.t.f), r;
                        r = RECOMP_FP_PC((double)*next - oth.now);
                        r = RECOMP_FP_PC(r - oth.t.f);
                        q = RECOMP_FP_PC(q / r);
                        r = RECOMP_FP_PC(1.0 - q);
                        r = RECOMP_FP_PC(r * own_offs[0]);
                        q = RECOMP_FP_PC(q * own_offs[1]);
                        *(float *)&out->offset = (float)RECOMP_FP_PC(r + q);
                    }
                    return;
                }
            }
        }
        LINE_STEP();
        NM_SLOT_L(u, best);
        NM_L(v, &NM_K(LINE_NEAR_LIMIT));
        if (_mm_comigt_ss(u, near_by) && _mm_comigt_ss(v, near_by)) {
            NM_SLOT_ST(best, near_by);
            best_offset = nm_bits(own.offset + own.i);
            best_waypoint = own.w;
            best_time = nm_bits(&cur.f);
        }
        if (LINE_AT_END())
            break;
        LINE_STEP();
    }
    /* the title's fsqrt, stored to float at once */
    NM_SLOT_L(u, best);
    NM_ST((float *)&out->distance, _mm_sqrt_ss(u));
    out->time = best_time;
    out->waypoint = best_waypoint;
    out->offset = best_offset;
    return;

nothing:
    out->waypoint = line_wrap((int32_t)self[LP_FIRST / 4] + own.i, n);
}

/* CLinePrediction_CacheCollision (0x0022EC50, thiscall: path; car, lookahead,
 * hit, time, distance, waypoint, offset): the result for one other car. */
static __forceinline void CLinePrediction_CacheCollision(uint32_t self, uint32_t car, const float *lookahead,
                                                         const LineContact *r)
{
    const uint32_t *other = NM_U(car);
    const uint32_t index = other[PLC_CAR_INDEX / 4];
    uint32_t *e = NM_U(self + LP_CACHE + index * LPC_SIZE);
    *NM_U(self + LP_CACHE_OTHER + index * 4) = NM_U(other[PLC_OF_CAR / 4])[PLC_PREDICTION / 4];
    e[LPC_LOOKAHEAD / 4] = nm_bits(lookahead);
    e[LPC_DISTANCE / 4] = r->distance;
    e[LPC_WAYPOINT / 4] = (uint32_t)r->waypoint;
    e[LPC_TIME / 4] = r->time;
    ((uint8_t *)e)[LPC_VALID] = 1;
    ((uint8_t *)e)[LPC_HIT] = (uint8_t)r->hit;
    e[LPC_OFFSET / 4] = r->offset;
}

/* CLinePrediction_PredictCollision, all but what it writes to the guest.
 * 1: the result is new and belongs in the cache. */
static __forceinline int line_predict(uint32_t self, uint32_t other, const float *lookahead, LineContact *r)
{
    const uint32_t *a = NM_U(self), *b = NM_U(other);
    const uint32_t index = NM_U(b[LP_CAR / 4])[PLC_CAR_INDEX / 4];
    r->distance = nm_bits(&NM_K(LINE_NO_TIME));
    r->time = nm_bits(&NM_K(LINE_NO_TIME));
    r->offset = nm_bits(&NM_K(LINE_NO_OFFSET));
    r->waypoint = -1;
    r->hit = 0;
    r->looked = 0;
    if (index == 0xFFFFFFFFu)
        return 0;
    {
        const uint32_t *e = NM_U(self + LP_CACHE + index * LPC_SIZE);
        if (((const uint8_t *)e)[LPC_VALID] && (double)*lookahead == *(const float *)&e[LPC_LOOKAHEAD / 4]) {
            r->distance = e[LPC_TIME / 4];      /* exchanged, as in the title */
            r->time = e[LPC_DISTANCE / 4];
            r->offset = e[LPC_OFFSET / 4];
            r->waypoint = (int32_t)e[LPC_WAYPOINT / 4];
            r->hit = ((const uint8_t *)e)[LPC_HIT];
            return 0;
        }
    }
    if (((const uint8_t *)a)[LP_VALID] && ((const uint8_t *)b)[LP_VALID] && (int32_t)a[LP_COUNT / 4] >= 1
        && (int32_t)b[LP_COUNT / 4] >= 1)
        line_contact(a, b, NM_LD(lookahead), r);
    return 1;
}

static __forceinline void line_predict_store(uint32_t self, uint32_t other, const float *lookahead, const LineContact *r,
                                             int fresh)
{
    if (!fresh)
        return;
    if (r->looked)
        NM_U(self)[LP_MARGIN / 4] = nm_bits(&r->margin);
    CLinePrediction_CacheCollision(self, NM_U(other)[LP_CAR / 4], lookahead, r);
}

int CLinePrediction_PredictCollision(uint32_t self, uint32_t other, __m128 lookahead, float *distance, float *time,
                                     int32_t *waypoint, float *offset)
{
    LineContact r;
    float ahead;
    int fresh;
    NM_ST(&ahead, lookahead);
    fresh = line_predict(self, other, &ahead, &r);
    *(uint32_t *)distance = r.distance;
    *(uint32_t *)time = r.time;
    *waypoint = r.waypoint;
    *(uint32_t *)offset = r.offset;
    line_predict_store(self, other, &ahead, &r, fresh);
    return r.hit;
}

int CLinePrediction_PredictCollisionWithCar(uint32_t self, uint32_t car, __m128 lookahead, float *distance, float *time,
                                            int32_t *waypoint, float *offset)
{
    return CLinePrediction_PredictCollision(self, NM_U(NM_U(car)[PLC_OF_CAR / 4])[PLC_PREDICTION / 4], lookahead,
                                            distance, time, waypoint, offset);
}

/* ---- guest entries ------------------------------------------------------ */

/* A float result on the guest's x87 stack, the return popped with `args`
 * bytes of arguments; with verify the lifted code's result compared. */
static __forceinline void line_return_float(int mode, NmCheck *check, void (*lifted)(void), double v, uint32_t args)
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

static __forceinline void line_return_al(int al, uint32_t args)
{
    g_eax = (g_eax & 0xFFFFFF00u) | (uint8_t)al;
    g_esp += 4 + args;
}

/* The arguments of a guest call as 32-bit words; [0] is the first. */
#define LINE_ARGS()  ((const uint32_t *)NM_U(g_esp + 4))

/* there is a track, with a waypoint count the native code can divide by */
static __forceinline int line_track_ok(uint32_t track)
{
    const uint32_t spline = track ? NM_U(track)[TS_SPLINE / 4] : 0;
    return spline && (int32_t)NM_U(spline)[TS_COUNT / 4] > 0;
}

extern void sub_00075530_gen(void);
void nat_00075530(void)
{
    static NmCheck check = { "PtrArray_GetAt" };
    const int mode = FZ_HOT();
    uint32_t v;
    if (!mode) {
        sub_00075530_gen();
        return;
    }
    v = PtrArray_GetAt(g_ecx, (int32_t)LINE_ARGS()[0]);
    if (mode == 2) {
        sub_00075530_gen();
        nm_check(&check, g_eax == v);
        return;
    }
    g_eax = v;
    g_esp += 8;
}

extern void sub_0004CA70_gen(void);
void nat_0004CA70(void)
{
    static NmCheck check = { "CDriveSpline_GetPoint" };
    const int mode = FZ_HOT();
    uint32_t v;
    if (!mode) {
        sub_0004CA70_gen();
        return;
    }
    v = CDriveSpline_GetPoint(g_ecx, LINE_ARGS()[0]);
    if (mode == 2) {
        sub_0004CA70_gen();
        nm_check(&check, g_eax == v);
        return;
    }
    g_eax = v;
    g_esp += 8;
}

extern void sub_000769C0_gen(void);
void nat_000769C0(void)
{
    static NmCheck check = { "CPlayerContext_GetWaypointFraction" };
    const int mode = FZ_HOT();
    if (!mode) {
        sub_000769C0_gen();
        return;
    }
    line_return_float(mode, &check, sub_000769C0_gen, CPlayerContext_GetWaypointFraction(g_ecx), 0);
}

extern void sub_00076A00_gen(void);
void nat_00076A00(void)
{
    static NmCheck check = { "CPlayerContext_GetLapFraction" };
    const int mode = FZ_HOT();
    if (!mode) {
        sub_00076A00_gen();
        return;
    }
    nm_x87_enter();
    line_return_float(mode, &check, sub_00076A00_gen, CPlayerContext_GetLapFraction(g_ecx), 0);
}

/* The length's NaN may differ in its bits, and then only the x87 result's:
 * six inputs, looked at once. */
extern void sub_00077060_gen(void);
void nat_00077060(void)
{
    static NmCheck check = { "CPlayerContext_GetForwardSpeed" };
    const int mode = FZ_HOT();
    if (!mode || !nm_no_nan(NM_F(g_ecx + PLC_FORWARD), 3)) {
        sub_00077060_gen();
        return;
    }
    nm_x87_enter();
    line_return_float(mode, &check, sub_00077060_gen, CPlayerContext_GetForwardSpeed(g_ecx), 0);
}

extern void sub_0023A2F0_gen(void);
void nat_0023A2F0(void)
{
    static NmCheck check = { "Track_WaypointDifference" };
    const int mode = FZ_HOT();
    const uint32_t *arg = LINE_ARGS();
    if (!mode) {
        sub_0023A2F0_gen();
        return;
    }
    nm_x87_enter();
    line_return_float(mode, &check, sub_0023A2F0_gen,
                      Track_WaypointDifference(g_ecx, (int32_t)arg[0], (const float *)&arg[1], (int32_t)arg[2],
                                               (const float *)&arg[3]), 16);
}

/* The end of the three functions that write a vector and return its address. */
static __forceinline void line_return_vector(int mode, NmCheck *check, void (*lifted)(void), const float *v,
                                             uint32_t out, uint32_t args)
{
    if (mode == 2) {
        lifted();
        nm_check(check, !memcmp(v, NM_F(out), 12));
        return;
    }
    memcpy(NM_F(out), v, 12);
    g_eax = out;
    g_esp += 4 + args;
}

extern void sub_00027FB0_gen(void);
void nat_00027FB0(void)
{
    static NmCheck check = { "TrackSpline_GetTangent" };
    const int mode = FZ_HOT();
    const uint32_t *arg = LINE_ARGS();
    float v[3];
    if (!mode || !line_track_ok(g_ecx)) {
        sub_00027FB0_gen();
        return;
    }
    TrackSpline_GetTangent(g_ecx, v, (int32_t)arg[1]);
    line_return_vector(mode, &check, sub_00027FB0_gen, v, arg[0], 8);
}

/* A NaN in the result means one went in: the lifted code's. */
extern void sub_00032190_gen(void);
void nat_00032190(void)
{
    static NmCheck check = { "TrackSpline_GetPositionLerp" };
    const int mode = FZ_HOT();
    const uint32_t *arg = LINE_ARGS();
    float v[3];
    if (!mode || !line_track_ok(g_ecx)) {
        sub_00032190_gen();
        return;
    }
    TrackSpline_GetPositionLerp(g_ecx, v, (int32_t)arg[1], NM_LD((const float *)&arg[2]));
    if (!nm_no_nan(v, 3)) {
        sub_00032190_gen();
        return;
    }
    line_return_vector(mode, &check, sub_00032190_gen, v, arg[0], 12);
}

extern void sub_000322A0_gen(void);
void nat_000322A0(void)
{
    static NmCheck check = { "TrackSpline_GetSideVectorLerp" };
    const int mode = FZ_HOT();
    const uint32_t *arg = LINE_ARGS();
    float v[3];
    if (!mode || !line_track_ok(g_ecx)) {
        sub_000322A0_gen();
        return;
    }
    TrackSpline_GetSideVectorLerp(g_ecx, v, (int32_t)arg[1], NM_LD((const float *)&arg[2]));
    if (!nm_no_nan(v, 3)) {
        sub_000322A0_gen();
        return;
    }
    line_return_vector(mode, &check, sub_000322A0_gen, v, arg[0], 12);
}

extern void sub_0023A3C0_gen(void);
void nat_0023A3C0(void)
{
    static NmCheck check = { "Track_FindWaypointQuad" };
    const int mode = FZ_HOT();
    const uint32_t *arg = LINE_ARGS();
    int32_t v;
    if (!mode || !line_track_ok(g_ecx)) {
        sub_0023A3C0_gen();
        return;
    }
    v = Track_FindWaypointQuad(g_ecx, NM_F(arg[0]), (int32_t)arg[1], (int32_t)arg[2], (uint8_t)arg[3]);
    if (mode == 2) {
        sub_0023A3C0_gen();
        nm_check(&check, g_eax == (uint32_t)v);
        return;
    }
    g_eax = (uint32_t)v;
    g_esp += 20;
}

extern void sub_0022DC70_gen(void);
void nat_0022DC70(void)
{
    static NmCheck check = { "Quad2D_InverseBilinear" };
    const int mode = FZ_HOT();
    const uint32_t *arg = LINE_ARGS();
    float v[2];
    int al;
    if (!mode) {
        sub_0022DC70_gen();
        return;
    }
    nm_x87_enter();
    v[1] = 0.0f;
    al = Quad2D_InverseBilinear(NM_F(arg[0]), NM_F(arg[1]), NM_F(arg[2]), NM_F(arg[3]), NM_F(arg[4]), &v[0], &v[1]);
    if (!nm_no_nan(v, 2)) {
        sub_0022DC70_gen();
        return;
    }
    if (mode == 2) {
        const uint32_t t = arg[5], o = arg[6];
        sub_0022DC70_gen();
        nm_check(&check, (uint8_t)g_eax == al && !memcmp(&v[0], NM_F(t), 4) && (!al || !memcmp(&v[1], NM_F(o), 4)));
        return;
    }
    memcpy(NM_F(arg[5]), &v[0], 4);
    if (al)
        memcpy(NM_F(arg[6]), &v[1], 4);
    line_return_al(al, 0);
}

extern void sub_0023A930_gen(void);
void nat_0023A930(void)
{
    static NmCheck check = { "Track_GetFractionAndOffsetInQuad" };
    const int mode = FZ_HOT();
    const uint32_t *arg = LINE_ARGS();
    float v[2];
    int al;
    if (!mode || !line_track_ok(g_ecx)) {
        sub_0023A930_gen();
        return;
    }
    nm_x87_enter();
    al = Track_GetFractionAndOffsetInQuad(g_ecx, NM_F(arg[0]), (int32_t)arg[1], &v[0], &v[1]);
    if (!nm_no_nan(v, 2)) {
        sub_0023A930_gen();
        return;
    }
    if (mode == 2) {
        const uint32_t t = arg[3], o = arg[4];
        sub_0023A930_gen();
        nm_check(&check, (uint8_t)g_eax == al && !memcmp(&v[0], NM_F(t), 4) && !memcmp(&v[1], NM_F(o), 4));
        return;
    }
    memcpy(NM_F(arg[3]), &v[0], 4);
    memcpy(NM_F(arg[4]), &v[1], 4);
    line_return_al(al, 20);
}

extern void sub_0022F880_gen(void);
void nat_0022F880(void)
{
    static NmCheck check = { "CLinePrediction_SampleAtTime" };
    const int mode = FZ_HOT();
    const uint32_t *arg = LINE_ARGS();
    float v[6];                         /* fraction, offset, speed, dir */
    int32_t waypoint;
    int al;
    if (!mode || !line_track_ok(*NM_U(TS_TRACK))) {
        sub_0022F880_gen();
        return;
    }
    nm_x87_enter();
    al = CLinePrediction_SampleAtTime(g_ecx, NM_LD((const float *)&arg[0]), &waypoint, &v[0], &v[1], &v[2], &v[3]);
    if (al && !nm_no_nan(v, 6)) {
        sub_0022F880_gen();
        return;
    }
    if (mode == 2) {
        /* the results may share a place: the last one written counts */
        const uint32_t out[5] = { arg[1], arg[2], arg[3], arg[4], arg[5] };
        sub_0022F880_gen();
        nm_check(&check, (uint8_t)g_eax == al
                 && (!al || (!memcmp(&v[2], NM_F(out[3]), 4) && !memcmp(&v[3], NM_F(out[4]), 12)
                             && (out[1] == out[3] || !memcmp(&v[0], NM_F(out[1]), 4)))));
        return;
    }
    if (al) {
        *NM_U(arg[1]) = (uint32_t)waypoint;
        memcpy(NM_F(arg[2]), &v[0], 4);
        memcpy(NM_F(arg[3]), &v[1], 4);
        memcpy(NM_F(arg[4]), &v[2], 4);
        memcpy(NM_F(arg[5]), &v[3], 12);
    }
    line_return_al(al, 24);
}

extern void sub_0022ECD0_gen(void);
void nat_0022ECD0(void)
{
    static NmCheck check = { "CLinePrediction_GetTimeGapToCar" };
    const int mode = FZ_HOT();
    const uint32_t *arg = LINE_ARGS();
    float v;
    int al;
    if (!mode || !line_track_ok(*NM_U(TS_TRACK))) {
        sub_0022ECD0_gen();
        return;
    }
    al = CLinePrediction_GetTimeGapToCar(g_ecx, arg[0], &v);
    if (mode == 2) {
        const uint32_t out = arg[1];
        sub_0022ECD0_gen();
        nm_check(&check, (uint8_t)g_eax == al && !memcmp(&v, NM_F(out), 4));
        return;
    }
    memcpy(NM_F(arg[1]), &v, 4);
    line_return_al(al, 8);
}

/* CLinePrediction_GetCarClearanceSq (0x0022E7B0, thiscall: path; pos, dir,
 * other_pos, other_dir, other path). Never a NaN: the smallest starts at 1e5
 * and a NaN is not smaller. */
extern void sub_0022E7B0_gen(void);
void nat_0022E7B0(void)
{
    static NmCheck check = { "CLinePrediction_GetCarClearanceSq" };
    const int mode = FZ_HOT();
    const uint32_t *arg = LINE_ARGS();
    const float *a = NM_F(g_ecx), *b;
    __m128 r = _mm_setzero_ps();
    float v;
    if (!mode) {
        sub_0022E7B0_gen();
        return;
    }
    b = NM_F(arg[4]);
    NM_L(r, b + LP_AXLE_RADIUS / 4);
    r = NM_ADD(r, NM_M(a + LP_AXLE_RADIUS / 4));
    r = NM_MUL(r, NM_M(a + LP_MARGIN / 4));
    NM_ST(&v, line_clearance_sq(NM_F(arg[0]), NM_F(arg[1]), a + LP_AXLE / 4, NM_F(arg[2]), NM_F(arg[3]),
                                b + LP_AXLE / 4, r));
    line_return_float(mode, &check, sub_0022E7B0_gen, v, 20);
}

/* With verify the lifted code writes the entry, and what the native one would
 * have written is what its arguments say. */
extern void sub_0022EC50_gen(void);
void nat_0022EC50(void)
{
    const int mode = FZ_HOT();
    const uint32_t *arg = LINE_ARGS();
    LineContact r;
    if (mode != 1) {
        sub_0022EC50_gen();
        return;
    }
    r.hit = (uint8_t)arg[2];
    r.time = arg[3];
    r.distance = arg[4];
    r.waypoint = (int32_t)arg[5];
    r.offset = arg[6];
    CLinePrediction_CacheCollision(g_ecx, arg[0], (const float *)&arg[1], &r);
    g_esp += 32;
}

/* The two entries of the prediction. With the guest at 24 bits a product
 * below the float range could round twice in the title: the lifted code's. */
static __forceinline void line_predict_entry(int mode, NmCheck *check, void (*lifted)(void), uint32_t other)
{
    const uint32_t *arg = LINE_ARGS();
    const uint32_t self = g_ecx;
    const uint32_t out[4] = { arg[2], arg[3], arg[4], arg[5] };
    const float ahead = *(const float *)&arg[1];
    LineContact r;
    int fresh;
    nm_x87_enter();
    fresh = line_predict(self, other, (const float *)&arg[1], &r);
    if (mode == 2) {
        lifted();
        nm_check(check, (uint8_t)g_eax == (uint8_t)r.hit && *NM_U(out[0]) == r.distance && *NM_U(out[1]) == r.time
                 && *NM_U(out[2]) == (uint32_t)r.waypoint && *NM_U(out[3]) == r.offset
                 && (!fresh || !r.looked || NM_U(self)[LP_MARGIN / 4] == nm_bits(&r.margin)));
        return;
    }
    *NM_U(out[0]) = r.distance;
    *NM_U(out[1]) = r.time;
    *NM_U(out[2]) = (uint32_t)r.waypoint;
    *NM_U(out[3]) = r.offset;
    line_predict_store(self, other, &ahead, &r, fresh);
    line_return_al(r.hit, 28);
}

static __forceinline int line_predict_ok(int mode)
{
    return mode && (g_fp_control_word & 0x300u) && line_track_ok(*NM_U(TS_TRACK));
}

extern void sub_00230F90_gen(void);
void nat_00230F90(void)
{
    static NmCheck check = { "CLinePrediction_PredictCollision" };
    const int mode = FZ_HOT();
    if (!line_predict_ok(mode)) {
        sub_00230F90_gen();
        return;
    }
    line_predict_entry(mode, &check, sub_00230F90_gen, LINE_ARGS()[0]);
}

extern void sub_00231DB0_gen(void);
void nat_00231DB0(void)
{
    static NmCheck check = { "CLinePrediction_PredictCollisionWithCar" };
    const int mode = FZ_HOT();
    if (!line_predict_ok(mode)) {
        sub_00231DB0_gen();
        return;
    }
    line_predict_entry(mode, &check, sub_00231DB0_gen,
                       NM_U(NM_U(LINE_ARGS()[0])[PLC_OF_CAR / 4])[PLC_PREDICTION / 4]);
}
