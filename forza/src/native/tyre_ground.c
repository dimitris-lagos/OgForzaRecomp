/* Tyres on the ground: which triangle of the track each wheel stands on, how
 * high the suspension is there, the ground's normal with the bumps of its
 * surface, and place and rotation of the wheels.
 *
 * Roots: CCarDynamics_IntersectTyres (0x000E5F50, new contacts, once per car
 * and frame of the physics) and CCarDynamics_KeepTyresOnSurface (0x000E6050,
 * the contacts held, once per substep); CCarDynamics_CollideWithWorld
 * (0x000E5FA0) and Body_CollideWithTrack (0x000FAAC0) above the first.
 * Lifted still: the body against the triangles (0x000FEAD0) and the query for
 * the triangles (0x001011E0), each behind one tyre_ground_call_ function.
 *
 * What is done differently from the original, and gives the same bits:
 *   - the four wheels go over the triangles together. A wheel reads nothing
 *     another one writes, and each still takes the triangles in their order;
 *   - a triangle whose box is out of a wheel's reach is left out before any
 *     exact test (see ground_sweep for the bound);
 *   - the original builds its temporary triangles and vectors with a
 *     constructor that does nothing: they are locals here;
 *   - a value two wheels, two points or two noise samples share is computed
 *     once. */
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
#include "tyre_ground.h"

/* constants of the title, by guest address */
#define GK_SMALL        0x0048B250u     /* 1.0e-4 */
#define GK_UP_LEAST     0x0049A24Cu     /* 0.17: the steepest triangle a tyre stands on */
#define GK_REACH        0x0049A29Cu     /* 0.08: how far above it a tyre may be */
#define GK_DEEPEST      0x0049A344u     /* -0.3: and how far below */
#define GK_BUMP_STEP    0x00488A30u     /* 0.001, to the two points of the slope ... */
#define GK_BUMP_SLOPE   0x0049A284u     /* ... and 1000, its inverse */
#define GK_FLAT_Y       0x0049B9BCu     /* 0.001 */
#define GK_UNPACK_XZ    0x0049B9D0u     /* of the packed normals' 11 bit parts ... */
#define GK_UNPACK_Y     0x0049B9CCu     /* ... and of the 10 bit one */
#define GK_FLOAT_MAX    0x0048BFBCu
#define GK_NO_TURN      0x0049BB48u     /* a double: 1.0e-12 */
/* and those it has in its instructions */
static const float ground_speed_full = 5.29f;       /* 2.3 m/s, squared */
static const float ground_slope_most = 0.6f;
static const float ground_det_least = 1.0e-8f;
static const float ground_arm_least = 1.0e-4f;
static const NmSlot ground_camber_most = { 1.5393804311752319f, 0.0f };     /* bits 3FC50A6B: 88.2 degrees */

#define GM(slot)      NM_M(&(slot).f)                      /* a slot as a second operand */
#define GL(reg, slot) NM_SLOT_L(reg, slot)                 /* ... as a first one */
#define GS(slot, v)   NM_SLOT_ST(slot, v)

/* An operand of comiss: a register, as MSVC makes a movups of one in memory.
 * For numbers that no 32-bit store has just written. */
static __forceinline __m128 ground_load(const float *p)
{
    __m128 v = _mm_setzero_ps();
    NM_L(v, p);
    return v;
}

/* ---- vectors ------------------------------------------------------------ */

/* The title's fsqrt of a float, at the precision nm_x87_enter() set. As sqrt()
 * the compiler calls the C library for it. */
static __forceinline double ground_sqrt(float x)
{
#if defined(_MSC_VER) && defined(_M_IX86)
    double root;
    __asm {
        fld     dword ptr x
        fsqrt
        fstp    qword ptr root
    }
    return root;
#else
    return RECOMP_FP_PC(sqrt((double)x));
#endif
}

/* x*x + y*y + z*z in the order of the title's packed form (mulps, then
 * shufps 0x32 and addps twice). The vector has been written long ago. */
static __forceinline __m128 ground_length2(const float *v)
{
    __m128 x = _mm_setzero_ps(), y = x, z = x;
    NM_L(x, v + 0); x = NM_MUL(x, x);
    NM_L(y, v + 1); y = NM_MUL(y, y);
    NM_L(z, v + 2); z = NM_MUL(z, z);
    return NM_ADD(NM_ADD(x, y), z);
}

/* D3DXVec3Normalize (0x0026DCE6) of three values in registers, into out: as
 * they are if the squared length is within 1.0e-5 of 1, zero if it is at most
 * 1.0e-10, else each times 1 / length. The title forms the difference from 1
 * on the x87, where it is exact: the two bounds are the last floats for which
 * it holds. */
static __forceinline void ground_normalize(float *out, __m128 x, __m128 y, __m128 z)
{
    static const NmSlot least = { 0.9999900460243225f, 0.0f }, most = { 1.0000098943710327f, 0.0f };
    const __m128 len2 = NM_ADD(NM_ADD(NM_MUL(x, x), NM_MUL(y, y)), NM_MUL(z, z));
    if (!(_mm_comige_ss(len2, ground_load(&least.f)) && _mm_comile_ss(len2, ground_load(&most.f)))) {
        float l;
        NM_ST(&l, len2);
        if (_mm_comigt_ss(len2, NM_M(&NM_K(0x004CEAD0)))) {
            __m128 k = _mm_setzero_ps();
            l = (float)ground_sqrt(l);
            NM_L(k, &NM_K(NM_ONE));
            k = NM_DIV(k, NM_M(&l));
            x = NM_MUL(x, k);
            y = NM_MUL(y, k);
            z = NM_MUL(z, k);
        } else {
            x = y = z = _mm_setzero_ps();
        }
    }
    NM_ST(out + 0, x);
    NM_ST(out + 1, y);
    NM_ST(out + 2, z);
}

/* Vec3_MulMat3 (0x000F6030, cdecl: out, m, v): the row vector v times m, the
 * sums in the title's order. v in registers. */
#define GROUND_MUL_MAT3(o0, o1, o2, m, x, y, z, t) do {                              \
    NM_L(o0, (m) + 6); o0 = NM_MUL(o0, z); NM_L(t, (m) + 3); t = NM_MUL(t, y);       \
    o0 = NM_ADD(o0, t);                    NM_L(t, (m) + 0); t = NM_MUL(t, x);       \
    o0 = NM_ADD(o0, t);                                                              \
    NM_L(o1, (m) + 7); o1 = NM_MUL(o1, z); NM_L(t, (m) + 1); t = NM_MUL(t, x);       \
    o1 = NM_ADD(o1, t);                    NM_L(t, (m) + 4); t = NM_MUL(t, y);       \
    o1 = NM_ADD(o1, t);                                                              \
    NM_L(o2, (m) + 8); o2 = NM_MUL(o2, z); NM_L(t, (m) + 2); t = NM_MUL(t, x);       \
    o2 = NM_ADD(o2, t);                    NM_L(t, (m) + 5); t = NM_MUL(t, y);       \
    o2 = NM_ADD(o2, t);                                                              \
} while (0)

/* Two points of the car's frame that differ in y only, in the world: the
 * title's Frame_TransformPoint (0x000F9CF0) for each, the terms of x and z
 * formed once. */
typedef struct { NmSlot x_z, x_x, y_xz, z_xz; } GroundColumn;
static __forceinline void ground_column(GroundColumn *c, const float *frame, const float *x, const float *z)
{
    const float *m = frame + 3;
    __m128 a = _mm_setzero_ps(), b = a, px = a, pz = a;
    NM_L(px, x);
    NM_L(pz, z);
    NM_L(a, m + 6); a = NM_MUL(a, pz); GS(c->x_z, a);
    NM_L(a, m + 0); a = NM_MUL(a, px); GS(c->x_x, a);
    NM_L(a, m + 7); a = NM_MUL(a, pz); NM_L(b, m + 1); b = NM_MUL(b, px); GS(c->y_xz, NM_ADD(a, b));
    NM_L(a, m + 8); a = NM_MUL(a, pz); NM_L(b, m + 2); b = NM_MUL(b, px); GS(c->z_xz, NM_ADD(a, b));
}
static __forceinline void ground_column_point(NmSlot *out, const GroundColumn *c, const float *frame, __m128 y)
{
    const float *m = frame + 3;
    __m128 a = _mm_setzero_ps();
    NM_L(a, m + 3); a = NM_MUL(a, y); a = NM_ADD(a, GM(c->x_z)); a = NM_ADD(a, GM(c->x_x));
    a = NM_ADD(a, NM_M(frame + 0)); GS(out[0], a);
    NM_L(a, m + 4); a = NM_MUL(a, y); a = NM_ADD(a, GM(c->y_xz));
    a = NM_ADD(a, NM_M(frame + 1)); GS(out[1], a);
    NM_L(a, m + 5); a = NM_MUL(a, y); a = NM_ADD(a, GM(c->z_xz));
    a = NM_ADD(a, NM_M(frame + 2)); GS(out[2], a);
}

/* ---- bumps of a surface -------------------------------------------------- */

/* One axis of the noise at one coordinate: the four cells the cubic reads and
 * their weights. The title's cubic (Spline_CatmullRom, 0x000F5B70, cdecl: p0, p1, p2, p3, t) is
 *   ((w1 p1 + w3 p3) + w2 p2) + w0 p0
 * with weights of t alone, so they are the same for every row of the grid. */
typedef struct { double w0, w1, w2, w3; uint32_t cell; } GroundAxis;

/* The cell and its lower edge for a coordinate no 32-bit integer holds: the
 * title's floor and conversion as they are lifted. */
static __declspec(noinline) uint32_t ground_far_cell(float *v)
{
    *v = (float)recomp_leaf_002F95E7(*v);
    return (uint32_t)recomp_leaf_002F8078(*v) & 63u;
}

static __forceinline void ground_axis(GroundAxis *a, __m128 v)
{
    int32_t i = _mm_cvttss_si32(v);
    __m128 whole, t, t2, t3;
    float f, f2, f3a, f3h;
    double half, sq;
    if (i != (int32_t)0x80000000) {
        /* floor: a whole v stays itself (-0 too) */
        whole = _mm_cvtsi32_ss(_mm_setzero_ps(), i);
        if (_mm_comigt_ss(whole, v)) {
            whole = NM_SUB(whole, NM_M(&NM_K(NM_ONE)));
            i--;
        } else if (_mm_comieq_ss(whole, v)) {
            whole = v;
        }
        a->cell = (uint32_t)i & 63u;
    } else {
        NM_ST(&f, v);
        a->cell = ground_far_cell(&f);
        whole = NM_LD(&f);
    }
    t = NM_SUB(v, whole);
    t2 = NM_MUL(t, t);
    t3 = NM_MUL(t2, t);
    NM_ST(&f, t);
    NM_ST(&f2, t2);
    NM_ST(&f3a, NM_MUL(t3, NM_M(&NM_K(0x00486F24))));       /* 1.5 */
    NM_ST(&f3h, NM_MUL(t3, NM_M(&NM_K(NM_HALF))));
    half = RECOMP_FP_PC((double)f * NM_K(NM_HALF));
    sq = RECOMP_FP_PC((double)f2 * NM_K(0x0048C83C));       /* 2.5 */
    sq = RECOMP_FP_PC((double)f3a - sq);
    a->w1 = RECOMP_FP_PC(sq + NM_K(NM_ONE));
    sq = RECOMP_FP_PC((double)f2 * NM_K(NM_HALF));
    a->w3 = RECOMP_FP_PC((double)f3h - sq);
    sq = RECOMP_FP_PC((double)f2 + f2);
    sq = RECOMP_FP_PC(sq - f3a);
    a->w2 = RECOMP_FP_PC(sq + half);
    sq = RECOMP_FP_PC((double)f2 - f3h);
    a->w0 = RECOMP_FP_PC(sq - half);
}

static __forceinline double ground_cubic(const GroundAxis *a, const float *p0, const float *p1, const float *p2, const float *p3)
{
    double s = RECOMP_FP_PC(a->w1 * *p1), t = RECOMP_FP_PC(a->w3 * *p3);
    s = RECOMP_FP_PC(s + t);
    t = RECOMP_FP_PC(a->w2 * *p2);
    s = RECOMP_FP_PC(s + t);
    t = RECOMP_FP_PC(a->w0 * *p0);
    return RECOMP_FP_PC(s + t);
}

/* The four rows about z, each at x. */
static __declspec(noinline) void ground_rows(float *row, const GroundAxis *x, const GroundAxis *z)
{
    const float *grid = NM_F(BUMP_GRID);
    const uint32_t c0 = (x->cell - 1u) & 63u, c1 = x->cell, c2 = (c1 + 1u) & 63u, c3 = (c1 + 2u) & 63u;
    uint32_t i;
    for (i = 0; i < 4; i++) {
        const float *g = grid + ((z->cell - 1u + i) & 63u) * 64u;
        row[i] = (float)ground_cubic(x, g + c0, g + c1, g + c2, g + c3);
    }
}

/* A coordinate times the frequency: x in SSE, z on the x87, each stored as a
 * float, as the title does it. */
static __forceinline void ground_axis_x(GroundAxis *a, const float *x, const float *frequency)
{
    ground_axis(a, NM_MUL(NM_LD(x), NM_M(frequency)));
}
static __forceinline void ground_axis_z(GroundAxis *a, const float *z, const float *frequency)
{
    float v = (float)RECOMP_FP_PC((double)*frequency * *z);
    ground_axis(a, NM_LD(&v));
}

double SurfaceBump_SampleNoise(const float *point, const float *frequency, const float *height)
{
    GroundAxis x, z;
    float row[4];
    ground_axis_x(&x, point + 0, frequency);
    ground_axis_z(&z, point + 2, frequency);
    ground_rows(row, &x, &z);
    return RECOMP_FP_PC(ground_cubic(&z, row + 0, row + 1, row + 2, row + 3) * *height);
}

/* The bumps under one tyre: the height at the point of contact, and what the
 * two points of the slope can take over from it. */
typedef struct { GroundAxis x, z; float row[4]; } GroundBump;

static __declspec(noinline) double ground_bump_height(GroundBump *b, uint32_t surface, const float *point)
{
    const float *frequency = NM_F(surface + SURF_BUMP_FREQUENCY);
    ground_axis_x(&b->x, point + 0, frequency);
    ground_axis_z(&b->z, point + 2, frequency);
    ground_rows(b->row, &b->x, &b->z);
    return RECOMP_FP_PC(ground_cubic(&b->z, b->row + 0, b->row + 1, b->row + 2, b->row + 3)
                        * *NM_F(surface + SURF_BUMP_HEIGHT));
}

/* The ground's normal turned by the slope of the bumps: the height once more
 * 1 mm along x and 1 mm along z, a rotation vector from the two differences,
 * at most 0.6 long, and the normal times its matrix. The first extra point has
 * the z axis of the contact, the second its x axis, and mostly its rows too. */
static __declspec(noinline) void ground_bump_normal(float *normal, const GroundBump *b, uint32_t surface,
                                                    const float *point, float speed, float height)
{
    const float *frequency = NM_F(surface + SURF_BUMP_FREQUENCY), *amplitude = NM_F(surface + SURF_BUMP_HEIGHT);
    GroundAxis a;
    NmRot rot;
    float row[4], v[3], at, len, other;
    const float *r = b->row;
    double h, k;
    __m128 x, y, z, o0 = _mm_setzero_ps(), o1 = o0, o2 = o0, t = o0;

    NM_ST(&at, NM_ADD(NM_LD(point + 0), NM_M(&NM_K(GK_BUMP_STEP))));
    ground_axis_x(&a, &at, frequency);
    ground_rows(row, &a, &b->z);
    h = RECOMP_FP_PC(ground_cubic(&b->z, row + 0, row + 1, row + 2, row + 3) * *amplitude);
    h = RECOMP_FP_PC(h * speed);
    h = RECOMP_FP_PC(h - height);
    v[2] = (float)RECOMP_FP_PC(h * NM_K(GK_BUMP_SLOPE));

    NM_ST(&at, NM_ADD(NM_LD(point + 2), NM_M(&NM_K(GK_BUMP_STEP))));
    ground_axis_z(&a, &at, frequency);
    if (a.cell != b->z.cell) {
        ground_rows(row, &b->x, &a);
        r = row;
    }
    h = RECOMP_FP_PC(ground_cubic(&a, r + 0, r + 1, r + 2, r + 3) * *amplitude);
    h = RECOMP_FP_PC(h * speed);
    h = RECOMP_FP_PC(h - height);
    v[0] = (float)-RECOMP_FP_PC(h * NM_K(GK_BUMP_SLOPE));
    v[1] = 0.0f;

    /* Vec3_LimitLength (0x000F73E0) to 0.6 */
    x = NM_LD(v + 0); y = NM_LD(v + 1); z = NM_LD(v + 2);
    t = NM_ADD(NM_ADD(NM_MUL(x, x), NM_MUL(y, y)), NM_MUL(z, z));
    o0 = NM_LD(&ground_slope_most);
    if (_mm_comigt_ss(t, NM_MUL(o0, o0))) {
        NM_ST(&len, t);
        k = ground_sqrt(len);
        k = RECOMP_FP_PC(NM_K(NM_ONE) / k);
        k = RECOMP_FP_PC(k * ground_slope_most);
        v[0] = (float)RECOMP_FP_PC(k * v[0]);
        v[1] = (float)RECOMP_FP_PC(k * v[1]);
        v[2] = (float)RECOMP_FP_PC(k * v[2]);
        x = NM_LD(v + 0); y = NM_LD(v + 1); z = NM_LD(v + 2);
        t = NM_ADD(NM_ADD(NM_MUL(x, x), NM_MUL(y, y)), NM_MUL(z, z));
    }

    /* Mat3_FromRotationVector (0x000F63E0, cdecl: out, v) */
    NM_ST(&len, t);
    if (*(const double *)XBOX_PTR(GK_NO_TURN) > (double)len) {
        int i;
        for (i = 0; i < 9; i++)
            GS(rot.m[i], NM_LD(&NM_K(i % 4 ? NM_ZERO : NM_ONE)));
    } else {
        other = (float)ground_sqrt(len);
        t = NM_DIV(NM_LD(&NM_K(NM_ONE)), NM_M(&other));
        NM_ST(v + 0, NM_MUL(x, t));
        NM_ST(v + 1, NM_MUL(y, t));
        NM_ST(v + 2, NM_MUL(z, t));
        {
            float axis[4];                  /* one more: the kernel loads pairs */
            axis[0] = v[0]; axis[1] = v[1]; axis[2] = v[2]; axis[3] = 0.0f;
            Mat3_FromAxisAngle(&rot, axis, other);
        }
    }

    /* normal = normal * rot (Vec3_MulMat3, 0x000F6030) */
    x = NM_LD(normal + 0); y = NM_LD(normal + 1); z = NM_LD(normal + 2);
#define ROT(i) (&rot.m[i].f)
    NM_L(o0, ROT(6)); o0 = NM_MUL(o0, z); NM_L(t, ROT(3)); t = NM_MUL(t, y); o0 = NM_ADD(o0, t);
    NM_L(t, ROT(0)); t = NM_MUL(t, x); o0 = NM_ADD(o0, t);
    NM_L(o1, ROT(7)); o1 = NM_MUL(o1, z); NM_L(t, ROT(1)); t = NM_MUL(t, x); o1 = NM_ADD(o1, t);
    NM_L(t, ROT(4)); t = NM_MUL(t, y); o1 = NM_ADD(o1, t);
    NM_L(o2, ROT(8)); o2 = NM_MUL(o2, z); NM_L(t, ROT(2)); t = NM_MUL(t, x); o2 = NM_ADD(o2, t);
    NM_L(t, ROT(5)); t = NM_MUL(t, y); o2 = NM_ADD(o2, t);
#undef ROT
    NM_ST(normal + 0, o0);
    NM_ST(normal + 1, o1);
    NM_ST(normal + 2, o2);
}

/* How much of the bumps counts (Float_RangeMap, 0x000F5960, of the squared
 * speed from [1, 5.29] onto [0, 1]): 1 at any speed above 2.3 m/s. The last
 * steps of the map, times (1 - 0) and plus 0, change nothing. */
static __forceinline float ground_bump_speed(const float *velocity)
{
    float v;
    double a, b;
    NM_ST(&v, ground_length2(velocity));
    if (1.0f >= v)
        return 0.0f;
    if (v >= ground_speed_full)
        return 1.0f;
    a = RECOMP_FP_PC((double)v - 1.0);
    b = RECOMP_FP_PC((double)ground_speed_full - 1.0);
    return (float)RECOMP_FP_PC(a / b);
}

/* ---- a point and a triangle ---------------------------------------------- */

/* Tri_GetSmoothNormal (0x000F3370, cdecl: out, triangle, point): the normals
 * of the corners blended at the point (brought onto the plane, then by its
 * share of the triangle's area seen from above), of length 1. The triangle's
 * own normal where it stands upright or has no area from above. */
static __declspec(noinline) void Tri_GetSmoothNormal(float *out, const float *tri, const float *point)
{
    const uint32_t *corner = (const uint32_t *)tri + TRI_CORNERS / 4;
    const float *n = tri + TRI_NORMAL / 4;
    const float *a = NM_F(corner[0]), *b = NM_F(corner[1]), *c = NM_F(corner[2]);
    __m128 x = _mm_setzero_ps(), y = x, z = x, t = x, ax = x, az = x, bx = x, bz = x, cx = x, cz = x, d, px, pz, qx, qz, k;
    NmSlot azs, qxs, qzs, bz_ax, cz_ax, qz_ax, inv;
    float f;

    if ((double)NM_K(GK_FLAT_Y) > fabs((double)n[1]))
        goto flat;
    /* the point on the plane: point + n * -(n . (point - a)) */
    px = NM_LD(point + 0); pz = NM_LD(point + 2);
    NM_L(ax, a + 0); NM_L(az, a + 2);
    NM_L(x, n + 0); NM_L(z, n + 2);
    d = NM_MUL(NM_SUB(pz, az), z);
    y = NM_SUB(NM_LD(point + 1), NM_M(a + 1)); y = NM_MUL(y, NM_M(n + 1)); d = NM_ADD(d, y);
    y = NM_MUL(NM_SUB(px, ax), x); d = NM_ADD(d, y);
    d = NM_SUB(_mm_setzero_ps(), d);
    x = NM_ADD(NM_MUL(x, d), px); GS(qxs, x);
    z = NM_ADD(NM_MUL(z, d), pz); GS(qzs, z);
    /* twice the area from above */
    GS(azs, az);
    NM_L(bx, b + 0); NM_L(bz, b + 2); NM_L(cx, c + 0); NM_L(cz, c + 2);
    x = NM_MUL(NM_SUB(cx, bx), az);
    t = NM_MUL(bz, ax); GS(bz_ax, t); x = NM_ADD(x, t);
    x = NM_SUB(x, NM_MUL(cx, bz));
    t = NM_MUL(cz, ax); GS(cz_ax, t); x = NM_SUB(x, t);
    x = NM_ADD(x, NM_MUL(cz, bx));
    NM_ST(&f, x);
    if ((double)NM_K(GK_SMALL) > fabs((double)f))
        goto flat;
    k = NM_DIV(ground_load(&NM_K(NM_ONE)), x);
    GS(inv, k);
    /* share of b in x, of c in y, of a in z */
    qx = qz = _mm_setzero_ps();
    GL(qx, qxs); GL(qz, qzs);
    x = NM_MUL(cx, GM(azs)); x = NM_SUB(x, GM(cz_ax));
    GL(t, azs); t = NM_MUL(t, qx); x = NM_SUB(x, t);
    x = NM_ADD(x, NM_MUL(cz, qx));
    t = NM_MUL(ax, qz); GS(qz_ax, t); x = NM_ADD(x, t);
    x = NM_SUB(x, NM_MUL(cx, qz));
    x = NM_MUL(x, k);
    y = NM_SUB(qx, bx); GL(t, azs); y = NM_MUL(y, t); GL(t, bz_ax); y = NM_ADD(y, t);
    y = NM_SUB(y, NM_MUL(bz, qx));
    GL(t, qz_ax); y = NM_SUB(y, t);
    y = NM_ADD(y, NM_MUL(bx, qz));
    GL(t, inv); y = NM_MUL(y, t);
    z = NM_SUB(ground_load(&NM_K(NM_ONE)), x); z = NM_SUB(z, y);
    {
        const int32_t pa = ((const int32_t *)a)[VTX_NORMAL / 4], pb = ((const int32_t *)b)[VTX_NORMAL / 4];
        const int32_t pc = ((const int32_t *)c)[VTX_NORMAL / 4];
        const __m128 zero = _mm_setzero_ps();
        const __m128 to_xz = ground_load(&NM_K(GK_UNPACK_XZ)), to_y = ground_load(&NM_K(GK_UNPACK_Y));
        __m128 nx, ny, nz;
#define PART(i, k, share) NM_MUL(NM_MUL(_mm_cvtsi32_ss(zero, (i)), k), share)
        nx = NM_ADD(NM_ADD(PART(pa << 21 >> 21, to_xz, z), PART(pb << 21 >> 21, to_xz, x)),
                    PART(pc << 21 >> 21, to_xz, y));
        nz = NM_ADD(NM_ADD(PART(pa << 10 >> 21, to_xz, z), PART(pb << 10 >> 21, to_xz, x)),
                    PART(pc << 10 >> 21, to_xz, y));
        ny = NM_ADD(NM_ADD(PART(pa >> 22, to_y, z), PART(pb >> 22, to_y, x)),
                    PART(pc >> 22, to_y, y));
#undef PART
        ground_normalize(out, nx, ny, nz);
    }
    return;
flat:
    memcpy(out, n, 12);
}

/* Tri_TouchesSphere (0x000F20C0, cdecl: triangle, point, radius): is the
 * point, brought onto the triangle's plane, nearer to the triangle than the
 * radius? r2 is the radius squared on the x87. The distance is that of
 * Tri_PointDistSq (0x000F1BD0): by the region of the plane the point lies in,
 * with a = e0.e0, b = e0.e1, c = e1.e1, d = e0.D, e = e1.D, f = D.D for the
 * edges e0, e1 from the first corner and D from the point to it. */
static __declspec(noinline) int ground_touches(const float *tri, const NmSlot *point, double r2)
{
    const uint32_t *corner = (const uint32_t *)tri + TRI_CORNERS / 4;
    const float *n = tri + TRI_NORMAL / 4;
    const float *v0 = NM_F(corner[0]), *v1 = NM_F(corner[1]), *v2 = NM_F(corner[2]);
    __m128 x = _mm_setzero_ps(), y = x, z = x, t = x, u = x, w = x, m, S = x, T = x;
    const __m128 zero = x;
    NmSlot e0x, e0y, e0z, e1x, e1y, e1z, a, b, c, d, e, f;
    float dist, fa, fb, fc;
    double k, l;

    /* onto the plane, and from there to the first corner */
    GL(x, point[0]); GL(y, point[1]); GL(z, point[2]);
    NM_L(S, n + 0); NM_L(T, n + 1); NM_L(w, n + 2);
    t = NM_SUB(z, ground_load(v0 + 2)); t = NM_MUL(t, w);
    u = NM_SUB(y, ground_load(v0 + 1)); u = NM_MUL(u, T); t = NM_ADD(t, u);
    u = NM_SUB(x, ground_load(v0 + 0)); u = NM_MUL(u, S); t = NM_ADD(t, u);
    x = NM_SUB(x, NM_MUL(S, t));
    y = NM_SUB(y, NM_MUL(T, t));
    z = NM_SUB(z, NM_MUL(w, t));
    NM_L(u, v0 + 0); x = NM_SUB(u, x);
    NM_L(u, v0 + 1); y = NM_SUB(u, y);
    NM_L(u, v0 + 2); z = NM_SUB(u, z);
    /* the edges, d, e and f */
    NM_L(t, v1 + 0); t = NM_SUB(t, NM_M(v0 + 0)); GS(e0x, t);
    NM_L(u, v1 + 1); u = NM_SUB(u, NM_M(v0 + 1)); GS(e0y, u);
    NM_L(w, v1 + 2); w = NM_SUB(w, NM_M(v0 + 2)); GS(e0z, w);
    w = NM_MUL(w, z); u = NM_MUL(u, y); w = NM_ADD(w, u); t = NM_MUL(t, x); w = NM_ADD(w, t); GS(d, w);
    NM_L(t, v2 + 0); t = NM_SUB(t, NM_M(v0 + 0)); GS(e1x, t);
    NM_L(u, v2 + 1); u = NM_SUB(u, NM_M(v0 + 1)); GS(e1y, u);
    NM_L(w, v2 + 2); w = NM_SUB(w, NM_M(v0 + 2)); GS(e1z, w);
    w = NM_MUL(w, z); u = NM_MUL(u, y); w = NM_ADD(w, u); t = NM_MUL(t, x); w = NM_ADD(w, t); GS(e, w);
    x = NM_MUL(x, x); y = NM_MUL(y, y); x = NM_ADD(x, y); z = NM_MUL(z, z); x = NM_ADD(x, z); GS(f, x);
    /* b, c, a */
    GL(x, e1x); GL(y, e1y); GL(z, e1z);
    t = NM_MUL(z, GM(e0z)); u = NM_MUL(y, GM(e0y)); t = NM_ADD(t, u); u = NM_MUL(x, GM(e0x)); t = NM_ADD(t, u); GS(b, t);
    x = NM_MUL(x, x); y = NM_MUL(y, y); x = NM_ADD(x, y); z = NM_MUL(z, z); x = NM_ADD(x, z); GS(c, x);
    GL(u, e0x); GL(y, e0y); GL(z, e0z);
    u = NM_MUL(u, u); y = NM_MUL(y, y); u = NM_ADD(u, y); z = NM_MUL(z, z); u = NM_ADD(u, z); GS(a, u);
    /* the determinant on the x87, at least 1.0e-8 */
    NM_ST(&fa, u); NM_ST(&fb, t); NM_ST(&fc, x);
    k = RECOMP_FP_PC((double)fc * fa);
    l = RECOMP_FP_PC((double)fb * fb);
    fa = (float)fabs(RECOMP_FP_PC(k - l));
    m = NM_LD(ground_det_least > fa ? &ground_det_least : &fa);
    /* where the point lies: S and T times the determinant */
    GL(y, e); S = NM_MUL(y, GM(b)); T = NM_MUL(y, u);
    GL(z, d); T = NM_SUB(NM_MUL(z, GM(b)), T); S = NM_SUB(S, NM_MUL(z, x));
    /* now u = a, t = b, x = c, z = d, y = e */
    if (_mm_comige_ss(m, NM_ADD(S, T))) {
        if (_mm_comigt_ss(zero, S)) {
            if (_mm_comigt_ss(zero, T) && _mm_comigt_ss(zero, z))
                goto on_e0;
            if (_mm_comige_ss(y, zero))
                goto at_v0;
            if (_mm_comige_ss(NM_SUB(zero, y), x))
                goto at_v2;
            goto on_e1;
        }
        if (_mm_comigt_ss(zero, T)) {
            if (_mm_comige_ss(z, zero))
                goto at_v0;
            goto on_e0;
        }
        NM_L(w, &NM_K(NM_ONE)); w = NM_DIV(w, m);
        T = NM_MUL(T, w);
        S = NM_MUL(S, w);
        goto inside;
    }
    if (_mm_comigt_ss(zero, S)) {
        m = NM_ADD(z, t);
        w = NM_ADD(x, y);
        if (_mm_comigt_ss(w, m)) {
            w = NM_SUB(w, m);
            goto on_far_edge;
        }
        if (_mm_comige_ss(zero, w))
            goto at_v2;
        if (_mm_comige_ss(y, zero))
            goto at_v0;
        goto on_e1;
    }
    if (_mm_comigt_ss(zero, T)) {
        m = NM_ADD(y, t);
        w = NM_ADD(u, z);
        if (_mm_comigt_ss(w, m)) {
            w = NM_SUB(w, m);
            m = NM_SUB(u, NM_MUL(t, NM_M(&NM_K(NM_TWO)))); m = NM_ADD(m, x);
            if (_mm_comige_ss(w, m))
                goto at_v2;
            T = NM_DIV(w, m);
            NM_L(S, &NM_K(NM_ONE)); S = NM_SUB(S, T);
            goto inside;
        }
        if (_mm_comige_ss(zero, w))
            goto at_v1;
        if (_mm_comige_ss(z, zero))
            goto at_v0;
        goto on_e0;
    }
    w = NM_SUB(NM_SUB(NM_ADD(x, y), t), z);
    if (_mm_comige_ss(zero, w))
        goto at_v2;
on_far_edge:
    m = NM_SUB(u, NM_MUL(t, NM_M(&NM_K(NM_TWO)))); m = NM_ADD(m, x);
    if (_mm_comige_ss(w, m))
        goto at_v1;
    S = NM_DIV(w, m);
    NM_L(T, &NM_K(NM_ONE)); T = NM_SUB(T, S);
inside: /* S (a S + b T + 2 d) + T (b S + c T + 2 e) + f */
    x = NM_MUL(x, T); w = NM_MUL(t, S); x = NM_ADD(x, w);
    y = NM_MUL(y, NM_M(&NM_K(NM_TWO))); x = NM_ADD(x, y); x = NM_MUL(x, T);
    u = NM_MUL(u, S); t = NM_MUL(t, T); u = NM_ADD(u, t);
    z = NM_MUL(z, NM_M(&NM_K(NM_TWO))); u = NM_ADD(u, z); u = NM_MUL(u, S);
    x = NM_ADD(x, u);
    x = NM_ADD(x, GM(f));
    goto done;
at_v1:
    x = NM_MUL(z, NM_M(&NM_K(NM_TWO))); x = NM_ADD(x, GM(f)); x = NM_ADD(x, u);
    goto done;
at_v2:
    y = NM_MUL(y, NM_M(&NM_K(NM_TWO))); y = NM_ADD(y, GM(f)); x = NM_ADD(y, x);
    goto done;
on_e0:
    NM_L(w, &NM_K(NM_NEG1)); w = NM_DIV(w, u); w = NM_MUL(w, z); w = NM_MUL(w, z); x = NM_ADD(w, GM(f));
    goto done;
on_e1:
    NM_L(w, &NM_K(NM_NEG1)); w = NM_DIV(w, x); w = NM_MUL(w, y); w = NM_MUL(w, y); x = NM_ADD(w, GM(f));
    goto done;
at_v0:
    GL(x, f);
done:
    NM_ST(&dist, x);
    return r2 > fabs((double)dist);
}

/* ---- the four wheels over the triangles ---------------------------------- */

/* What one wheel looks for: its tyre's centre with the suspension as it was
 * and as it is, and the best contact on the way from the first to the second. */
typedef struct {
    double radius2;                 /* on the x87 */
    NmSlot before[3], now[3], way[3];
    NmSlot reach;                   /* GK_REACH - bump */
    NmSlot best;                    /* share of the way at the contact; 2 as long as there is none */
    NmSlot at[3];                   /* the tyre's centre there */
    NmSlot d_now, d_before;         /* distances from the plane there */
    float radius, bump;
    uint32_t tri;                   /* guest address, 0: none */
} GroundTyre;

/* The boxes the triangles are held against, one lane a wheel. */
typedef __declspec(align(16)) struct { float lo_x[4], hi_x[4], lo_z[4], hi_z[4]; } GroundReach;

static __forceinline void ground_tyre_start(GroundTyre *q, GroundReach *box, int lane, const float *frame, const float *w)
{
    GroundColumn c;
    const __m128 radius = NM_LD(w + WH_RADIUS / 4);
    __m128 y0 = _mm_setzero_ps(), y1, d, e, drop;
    const float bump = w[WH_BUMP / 4];
    int i;

    ground_column(&c, frame, w + WH_X / 4, w + WH_Z / 4);
    NM_L(y0, w + WH_HEIGHT_BEFORE / 4);
    drop = ground_load(w + WH_HUB_DROP / 4);
    y0 = NM_ADD(NM_SUB(y0, drop), radius);
    y1 = NM_ADD(NM_SUB(NM_LD(w + WH_HEIGHT / 4), drop), radius);
    ground_column_point(q->before, &c, frame, y0);
    ground_column_point(q->now, &c, frame, y1);
    for (i = 0; i < 3; i++) {
        d = _mm_setzero_ps();
        GL(d, q->now[i]);
        GS(q->way[i], NM_SUB(d, GM(q->before[i])));
    }
    NM_ST(&q->radius, radius);
    q->bump = bump;
    q->radius2 = RECOMP_FP_PC((double)q->radius * q->radius);
    GS(q->reach, NM_SUB(NM_LD(&NM_K(GK_REACH)), NM_M(&q->bump)));
    GS(q->best, NM_LD(&NM_K(NM_TWO)));
    q->tri = 0;

    /* How far from the tyre's centre the box of a triangle it can touch may
     * be; see ground_sweep. Not the title's arithmetic. */
    d = NM_SUB(y1, y0); d = _mm_max_ss(d, NM_SUB(_mm_setzero_ps(), d));
    e = NM_LD(&q->bump); e = _mm_max_ss(e, NM_SUB(_mm_setzero_ps(), e));
    d = NM_ADD(d, NM_ADD(NM_ADD(e, e), NM_ADD(radius, radius)));
    {
        static const float rest = 0.45f;
        d = NM_ADD(d, NM_M(&rest));
    }
    e = _mm_setzero_ps();
    GL(e, q->now[0]);
    NM_ST(&box->lo_x[lane], NM_SUB(e, d));
    NM_ST(&box->hi_x[lane], NM_ADD(e, d));
    GL(e, q->now[2]);
    NM_ST(&box->lo_z[lane], NM_SUB(e, d));
    NM_ST(&box->hi_z[lane], NM_ADD(e, d));
}

/* One triangle and one wheel: CCarDynamics_IntersectTyre's tests, from the
 * plane on. */
static __forceinline void ground_tyre_try(GroundTyre *q, uint32_t guest, const float *tri, const float *v0)
{
    const float *n = tri + TRI_NORMAL / 4;
    const __m128 zero = _mm_setzero_ps();
    __m128 now = zero, before = zero, t = zero, share, m = zero, nx = zero, ny = zero, nz = zero, vx = zero, vy = zero;
    NmSlot at[3], d_now, d_before, best;

    /* used for both ends of the way: in registers */
    NM_L(nx, n + 0); NM_L(ny, n + 1); NM_L(nz, n + 2);
    NM_L(vx, v0 + 0); NM_L(vy, v0 + 1);
    GL(now, q->now[2]); now = NM_SUB(now, NM_M(v0 + 2)); now = NM_MUL(now, nz);
    GL(t, q->now[1]); t = NM_SUB(t, vy); t = NM_MUL(t, ny); now = NM_ADD(now, t);
    GL(t, q->now[0]); t = NM_SUB(t, vx); t = NM_MUL(t, nx); now = NM_ADD(now, t);
    now = NM_SUB(now, NM_M(&q->radius)); now = NM_SUB(now, NM_M(&q->bump));
    GL(t, q->reach);
    if (!_mm_comigt_ss(t, now))
        return;
    GS(d_now, now);
    GL(t, q->before[1]); t = NM_SUB(t, vy); t = NM_MUL(t, ny);
    GL(before, q->before[0]); before = NM_SUB(before, vx); before = NM_MUL(before, nx);
    NM_L(vx, v0 + 2); GL(vy, q->before[2]); vy = NM_SUB(vy, vx); vy = NM_MUL(vy, nz);
    t = NM_ADD(vy, t); before = NM_ADD(t, before);
    before = NM_SUB(before, ground_load(&q->radius)); before = NM_SUB(before, ground_load(&q->bump));
    if (!_mm_comige_ss(before, ground_load(&NM_K(GK_DEEPEST))))
        return;
    share = zero;
    if (_mm_comigt_ss(before, zero)) {
        t = NM_SUB(before, now);
        if (_mm_comigt_ss(t, zero))
            share = NM_DIV(before, t);
    }
    GL(m, q->best);
    if (!_mm_comigt_ss(m, share))
        return;
    /* Vec3_Lerp (0x00039540): way * share + before */
    GL(t, q->way[0]); t = NM_MUL(t, share); GS(at[0], NM_ADD(t, GM(q->before[0])));
    GL(t, q->way[1]); t = NM_MUL(t, share); GS(at[1], NM_ADD(t, GM(q->before[1])));
    GL(t, q->way[2]); t = NM_MUL(t, share); GS(at[2], NM_ADD(t, GM(q->before[2])));
    GS(d_before, before); GS(best, share);
    if (!ground_touches(tri, at, q->radius2))
        return;
    q->best = best;
    q->d_now = d_now;
    q->d_before = d_before;
    q->at[0] = at[0]; q->at[1] = at[1]; q->at[2] = at[2];
    q->tri = guest;
}

/* The triangles in their order, each against the wheels it can matter to.
 *
 * Left out before the title's tests, with the same outcome:
 *   - the triangle's slope against the car's up, the first test of every
 *     wheel, depends on no wheel: once per triangle;
 *   - a wheel with a contact at share 0 is done: no share is below 0, and only
 *     a smaller one replaces it;
 *   - a triangle whose box, seen from above, is further than the reach from
 *     the tyre's centre. The point given to Tri_TouchesSphere is the centre,
 *     moved by at most one more |way| (the share is below 2) and then onto the
 *     plane, by |distance| <= radius + 0.3 + 0.08 + 2 |bump| (from the two
 *     tests of the plane; the normal has length 1). So with a gap to the box
 *     above that sum plus the radius the triangle is not touched. What the
 *     title computes for the squared distance is the distance to some point of
 *     the triangle, wrong by rounding only: by less than 1e-6 (2 L + distance)^2
 *     with L the longest edge. L / 256 more of a gap is above that for any L,
 *     and the 0.45 of ground_tyre_start holds 0.07 for the coordinates. */
static __declspec(noinline) void ground_sweep(GroundTyre *q, const GroundReach *box, const float *up,
                                              const uint32_t *list, uint32_t count, int alive)
{
    static const float part = 1.0f / 256.0f;
    uint32_t i;
    for (i = 0; i < count; i++) {
        const float *tri = NM_F(list[i]);
        const uint32_t *corner = (const uint32_t *)tri + TRI_CORNERS / 4;
        const float *v0, *v1, *v2;
        __m128 a = _mm_setzero_ps(), b = a, c = a, d = a, e = a, f = a;
        int k, mask;
        NM_L(a, up + 2); a = NM_MUL(a, NM_M(tri + TRI_NORMAL / 4 + 2));
        NM_L(b, up + 0); b = NM_MUL(b, NM_M(tri + TRI_NORMAL / 4 + 0)); a = NM_ADD(a, b);
        NM_L(b, up + 1); b = NM_MUL(b, NM_M(tri + TRI_NORMAL / 4 + 1)); a = NM_ADD(a, b);
        NM_L(c, &NM_K(GK_UP_LEAST));
        if (_mm_comigt_ss(c, a))
            continue;
        v0 = NM_F(corner[0]); v1 = NM_F(corner[1]); v2 = NM_F(corner[2]);
        NM_L(a, v0 + 0); a = _mm_min_ss(a, NM_M(v1 + 0)); a = _mm_min_ss(a, NM_M(v2 + 0));
        NM_L(b, v0 + 0); b = _mm_max_ss(b, NM_M(v1 + 0)); b = _mm_max_ss(b, NM_M(v2 + 0));
        NM_L(c, v0 + 2); c = _mm_min_ss(c, NM_M(v1 + 2)); c = _mm_min_ss(c, NM_M(v2 + 2));
        NM_L(d, v0 + 2); d = _mm_max_ss(d, NM_M(v1 + 2)); d = _mm_max_ss(d, NM_M(v2 + 2));
        NM_L(e, v0 + 1); e = _mm_max_ss(e, NM_M(v1 + 1)); e = _mm_max_ss(e, NM_M(v2 + 1));
        NM_L(f, v0 + 1); f = _mm_min_ss(f, NM_M(v1 + 1)); f = _mm_min_ss(f, NM_M(v2 + 1));
        e = NM_SUB(e, f);
        e = NM_ADD(e, b); e = NM_SUB(e, a);
        e = NM_ADD(e, d); e = NM_SUB(e, c);
        e = NM_MUL(e, NM_M(&part));
        a = NM_SUB(a, e); b = NM_ADD(b, e);
        c = NM_SUB(c, e); d = NM_ADD(d, e);
        /* a wheel is out of reach where its box ends before the triangle's
         * begins, or begins after it ends */
        a = _mm_cmpnle_ps(_mm_shuffle_ps(a, a, 0), _mm_load_ps(box->hi_x));
        b = _mm_cmplt_ps(_mm_shuffle_ps(b, b, 0), _mm_load_ps(box->lo_x));
        c = _mm_cmpnle_ps(_mm_shuffle_ps(c, c, 0), _mm_load_ps(box->hi_z));
        d = _mm_cmplt_ps(_mm_shuffle_ps(d, d, 0), _mm_load_ps(box->lo_z));
        a = _mm_or_ps(_mm_or_ps(a, b), _mm_or_ps(c, d));
        mask = ~_mm_movemask_ps(a) & alive;
        for (k = 0; mask; k++, mask >>= 1) {
            if (!(mask & 1))
                continue;
            ground_tyre_try(q + k, list[i], tri, v0);
            if (q[k].best.f == 0.0f) {
                alive &= ~(1 << k);
                if (!alive)
                    return;
            }
        }
    }
}

/* ---- what a contact does to the wheel ------------------------------------ */

/* The ground's normal at the contact: blended over the triangle or its own,
 * then turned by the bumps. */
static __forceinline void ground_set_normal(float *w, const float *tri, const float *at, const GroundBump *b,
                                            int bumps, uint32_t surface, float speed, float height)
{
    float *normal = w + WH_NORMAL / 4;
    if (*NM_U(GROUND_SMOOTH))
        Tri_GetSmoothNormal(normal, tri, at);
    else
        memcpy(normal, tri + TRI_NORMAL / 4, 12);
    if (bumps)
        ground_bump_normal(normal, b, surface, at, speed, height);
}

/* The suspension at `share` of the way from its height before to the present
 * one, the bump and the depth (0 - distance, not below 0). */
static __forceinline void ground_set_height(float *w, float share, float height, const NmSlot *distance)
{
    __m128 d;
    w[WH_HEIGHT / 4] = (float)Float_Lerp(w[WH_HEIGHT_BEFORE / 4], w[WH_HEIGHT / 4], share);
    w[WH_BUMP / 4] = height;
    d = NM_SUB(_mm_setzero_ps(), GM(*distance));
    if (_mm_comigt_ss(_mm_setzero_ps(), d))
        d = _mm_setzero_ps();
    NM_ST(w + WH_DEPTH / 4, d);
}

/* The rest of CCarDynamics_IntersectTyre (0x000E1810) once the best triangle
 * is known. */
static __declspec(noinline) void ground_tyre_land(uint32_t wheel, const GroundTyre *q, float speed, int force)
{
    float *w = NM_F(wheel);
    const float *tri = NM_F(q->tri);
    const uint32_t surface = SurfaceType_Get(((const uint8_t *)tri)[TRI_SURFACE]);
    const int bumps = SurfaceType_HasBumps(surface);
    const __m128 zero = _mm_setzero_ps();
    GroundBump b;
    NmSlot distance = q->d_before;
    float at[3], share = q->best.f, height = 0.0f;
    double h = 0.0;

    at[0] = q->at[0].f; at[1] = q->at[1].f; at[2] = q->at[2].f;
    if (bumps) {
        h = RECOMP_FP_PC(ground_bump_height(&b, surface, at) * speed);
        height = (float)h;
    }
    if (!((double)q->bump == h)) {
        /* another height of the bumps: the distances move by the difference */
        const __m128 step = NM_SUB(NM_LD(&height), NM_M(&q->bump));
        const __m128 now = NM_ADD(step, GM(q->d_now)), before = NM_ADD(step, GM(q->d_before));
        if (!(_mm_comigt_ss(zero, now) && _mm_comige_ss(before, ground_load(&NM_K(GK_DEEPEST)))) && !force)
            return;
        GS(distance, before);
        share = 0.0f;
        if (_mm_comigt_ss(before, zero)) {
            const __m128 way = NM_SUB(before, now);
            float f;
            NM_ST(&f, way);
            if (fabs((double)f) > NM_K(GK_SMALL))
                NM_ST(&share, NM_DIV(before, way));
        }
    } else if (share > 1.0f && !force) {
        return;
    }
    NM_B(wheel)[WH_ON_GROUND] = 1;
    TrackPoly_Copy(wheel + WH_CONTACT, q->tri);
    if (force) {
        if (!(share > 0.0f))
            share = 0.0f;
        else if (!(1.0f > share))
            share = 1.0f;
    }
    ground_set_height(w, share, height, &distance);
    ground_set_normal(w, tri, at, &b, bumps, surface, speed, height);
}

/* CCarDynamics_KeepTyreOnSurface (0x000E24A0, thiscall: car; index): the tyre
 * on the plane of the contact it has, or off the ground when that is out of
 * reach. The original copies the contact onto itself at the end: nothing. */
static __forceinline void ground_keep_tyre(uint32_t wheel, const float *frame, float speed)
{
    float *w = NM_F(wheel);
    uint8_t *on = NM_B(wheel) + WH_ON_GROUND;
    const float *tri = w + WH_CONTACT / 4, *n = tri + TRI_NORMAL / 4, *up = frame + (CAR_UP - CAR_FRAME) / 4, *v0;
    const __m128 zero = _mm_setzero_ps();
    __m128 x = zero, t = zero, u = zero, now, before, radius, limit, nx = zero, ny = zero, nz = zero;
    GroundColumn c;
    GroundBump b;
    NmSlot p0[3], p1[3], d_now, distance, radii;
    float at[3], share, height = 0.0f;
    NmSlot bump;
    uint32_t surface;
    double h = 0.0;
    int bumps, i;

    if (!*on)
        return;
    NM_L(x, up + 1); x = NM_MUL(x, NM_M(n + 1));
    NM_L(t, up + 2); t = NM_MUL(t, NM_M(n + 2)); x = NM_ADD(x, t);
    NM_L(t, up + 0); t = NM_MUL(t, NM_M(n + 0)); x = NM_ADD(x, t);
    if (!_mm_comige_ss(x, ground_load(&NM_K(GK_UP_LEAST))))
        goto off;
    v0 = NM_F(((const uint32_t *)tri)[TRI_CORNERS / 4]);
    ground_column(&c, frame, w + WH_X / 4, w + WH_Z / 4);
    radius = NM_LD(w + WH_RADIUS / 4);
    ground_column_point(p1, &c, frame, NM_ADD(NM_SUB(NM_LD(w + WH_HEIGHT / 4), NM_M(w + WH_HUB_DROP / 4)), radius));
    NM_L(u, w + WH_BUMP / 4);
    GS(bump, u);
    GS(radii, radius);
    now = zero;
    NM_L(nx, n + 0); NM_L(ny, n + 1); NM_L(nz, n + 2);
    NM_L(x, v0 + 0); GL(now, p1[0]); now = NM_SUB(now, x); now = NM_MUL(now, nx);
    NM_L(x, v0 + 2); GL(t, p1[2]); t = NM_SUB(t, x); t = NM_MUL(t, nz); now = NM_ADD(now, t);
    NM_L(x, v0 + 1); GL(t, p1[1]); t = NM_SUB(t, x); t = NM_MUL(t, ny); now = NM_ADD(now, t);
    now = NM_SUB(NM_SUB(now, radius), u);
    limit = NM_SUB(ground_load(&NM_K(GK_REACH)), u);
    if (!_mm_comigt_ss(limit, now))
        goto off;
    GS(d_now, now);
    NM_L(u, w + WH_HEIGHT_BEFORE / 4);
    ground_column_point(p0, &c, frame, NM_ADD(NM_SUB(u, NM_M(w + WH_HUB_DROP / 4)), GM(radii)));
    before = zero;
    NM_L(nx, n + 0); NM_L(ny, n + 1); NM_L(nz, n + 2);
    NM_L(x, v0 + 0); GL(before, p0[0]); before = NM_SUB(before, x); before = NM_MUL(before, nx);
    NM_L(x, v0 + 2); GL(t, p0[2]); t = NM_SUB(t, x); t = NM_MUL(t, nz); before = NM_ADD(before, t);
    NM_L(x, v0 + 1); GL(t, p0[1]); t = NM_SUB(t, x); t = NM_MUL(t, ny); before = NM_ADD(before, t);
    GL(t, radii); before = NM_SUB(before, t);
    GL(t, bump); before = NM_SUB(before, t);
    if (!_mm_comige_ss(before, ground_load(&NM_K(GK_DEEPEST))))
        goto off;
    GS(distance, before);
    t = zero;
    if (_mm_comigt_ss(before, zero)) {
        GL(x, d_now);
        x = NM_SUB(before, x);
        if (_mm_comigt_ss(x, zero))
            t = NM_DIV(before, x);
    }
    NM_ST(&share, t);
    for (i = 0; i < 3; i++) {               /* Vec3_Lerp (0x00039540) */
        GL(x, p0[i]);
        GL(u, p1[i]); u = NM_SUB(u, x); u = NM_MUL(u, t);
        NM_ST(&at[i], NM_ADD(u, x));
    }
    surface = SurfaceType_Get(((const uint8_t *)tri)[TRI_SURFACE]);
    bumps = SurfaceType_HasBumps(surface);
    if (bumps) {
        h = RECOMP_FP_PC(ground_bump_height(&b, surface, at) * speed);
        height = (float)h;
    }
    GL(x, bump);
    u = NM_SUB(NM_LD(&height), x);
    if (!((double)bump.f == h)) {
        GL(now, d_now);
        now = NM_ADD(now, u);
        before = NM_ADD(u, GM(distance));
        GS(distance, before);
        if (!_mm_comigt_ss(zero, now) || !_mm_comige_ss(before, ground_load(&NM_K(GK_DEEPEST))))
            goto off;
        share = 0.0f;
        if (_mm_comigt_ss(before, zero))
            NM_ST(&share, NM_DIV(before, NM_SUB(before, now)));
    } else if (share > 1.0f) {
        goto off;
    }
    NM_ST(w + WH_BUMP_STEP / 4, u);
    ground_set_height(w, share, height, &distance);
    ground_set_normal(w, tri, at, &b, bumps, surface, speed, height);
    *on = 1;
    TrackPoly_Copy(wheel + WH_CONTACT, wheel + WH_CONTACT);
    return;
off:
    *on = 0;
}

/* ---- place and rotation of a wheel --------------------------------------- */

/* out = src * rotation(axis, angle), as Mat3_RotateAroundAxisTo, into slots:
 * the result is read again at once. */
static __forceinline void ground_rotate_to_slots(NmRot *out, const float *src, const float *axis, float angle)
{
    NmRot rot;
    NM_MAT3_VARS;
    int i;
    Mat3_FromAxisAngle(&rot, axis, angle);
    for (i = 0; i < 9; i += 3) {
        NM_L(nm_s0, src + i + 0);
        NM_L(nm_s1, src + i + 1);
        NM_L(nm_s2, src + i + 2);
        NM_MAT3_TERM(nm_a, &rot, 0);
        NM_MAT3_TERM(nm_b, &rot, 1);
        NM_MAT3_TERM(nm_c, &rot, 2);
        GS(out->m[i + 0], nm_a);
        GS(out->m[i + 1], nm_b);
        GS(out->m[i + 2], nm_c);
    }
}

/* Mat3_RotateAroundAxisTo (0x000F6A70) from slots; with a place also the rest
 * of Frame_RotateAroundPoint (0x000F6C60), whose p - pivot the caller has:
 *   out_p = p + ((p - pivot) * R - (p - pivot)) */
static __declspec(noinline) void ground_turn(float *out_m, float *out_p, const NmRot *src, const NmSlot *p,
                                             const NmSlot *from_pivot, const float *axis, float angle)
{
    NmRot rot;
    NM_MAT3_VARS;
    int i;
    Mat3_FromAxisAngle(&rot, axis, angle);
    for (i = 0; i < 9; i += 3) {
        GL(nm_s0, src->m[i + 0]);
        GL(nm_s1, src->m[i + 1]);
        GL(nm_s2, src->m[i + 2]);
        NM_MAT3_TERM(nm_a, &rot, 0);
        NM_MAT3_TERM(nm_b, &rot, 1);
        NM_MAT3_TERM(nm_c, &rot, 2);
        NM_ST(out_m + i + 0, nm_a);
        NM_ST(out_m + i + 1, nm_b);
        NM_ST(out_m + i + 2, nm_c);
    }
    if (!p)
        return;
    GL(nm_s0, from_pivot[0]);
    GL(nm_s1, from_pivot[1]);
    GL(nm_s2, from_pivot[2]);
    NM_MAT3_TERM(nm_a, &rot, 0);
    NM_MAT3_TERM(nm_b, &rot, 1);
    NM_MAT3_TERM(nm_c, &rot, 2);
    NM_ST(out_p + 0, NM_ADD(NM_SUB(nm_a, nm_s0), GM(p[0])));
    NM_ST(out_p + 1, NM_ADD(NM_SUB(nm_b, nm_s1), GM(p[1])));
    NM_ST(out_p + 2, NM_ADD(NM_SUB(nm_c, nm_s2), GM(p[2])));
}

/* CCarDynamics_UpdateWheelTransform (0x000E1570, thiscall: car; index). The
 * arm swings with the suspension's height: its x from the height and its
 * length, its angle (camber) turns the car's rotation about the forward axis.
 * A steered wheel is then turned about its king pin, once for the steering
 * angle and once for the one that lags behind; mostly the two are equal, and
 * the second result is a copy. Another wheel is turned by its toe. */
static __declspec(noinline) void ground_wheel_transform(uint32_t car, uint32_t wheel)
{
    const float *frame = NM_F(car + CAR_FRAME), *m = frame + 3;
    float *w = NM_F(wheel);
    __m128 x = _mm_setzero_ps(), y, z = x, t = x, o0 = x, o1 = x, o2 = x, rise;
    NmRot turned;
    NmSlot place[3], from_pivot[3];
    float axis[4], arm, square, angle, lag;
    double s, a;
    int i;

    /* the arm */
    y = NM_LD(w + WH_HEIGHT / 4);
    rise = NM_SUB(y, NM_M(w + WH_ARM_Y / 4));
    NM_L(x, w + WH_ARM_LENGTH / 4);
    x = NM_SUB(NM_MUL(x, x), NM_MUL(rise, rise));
    NM_ST(&square, _mm_max_ss(x, NM_M(&ground_arm_least)));
    s = ground_sqrt(square);
    if (!(w[WH_X / 4] >= 0.0f))
        s = -s;                             /* the title multiplies by 1 or -1 */
    arm = (float)s;
    s = RECOMP_FP_PC(s + w[WH_ARM_X / 4]);
    s = RECOMP_FP_PC(s - w[WH_ARM_INNER / 4]);
    axis[0] = (float)s;
    /* the wheel's place: Frame_TransformPoint (0x000F9CF0) */
    x = NM_LD(&axis[0]);
    NM_L(z, w + WH_Z / 4);
    GROUND_MUL_MAT3(o0, o1, o2, m, x, y, z, t);
    GS(place[0], NM_ADD(o0, NM_M(frame + 0)));
    GS(place[1], NM_ADD(o1, NM_M(frame + 1)));
    GS(place[2], NM_ADD(o2, NM_M(frame + 2)));
    /* its rotation with the camber */
    x = _mm_setzero_ps();
    GL(x, ground_camber_most);
    x = Float_ClampAbs(NM_DIV(rise, NM_M(&arm)), x);
    NM_ST(&angle, x);
    a = RECOMP_FP_PC((double)angle * w[WH_CAMBER_GAIN / 4]);
    a = RECOMP_FP_PC(a + w[WH_CAMBER / 4]);
    ground_rotate_to_slots(&turned, m, NM_F(car + CAR_FORWARD), (float)a);

    axis[3] = 0.0f;                         /* the kernel loads pairs */
    if (((const uint32_t *)w)[WH_STEERED / 4]) {
        x = _mm_setzero_ps(); t = x;
        NM_L(x, w + WH_TOE / 4); x = NM_ADD(x, NM_M(NM_F(car + CAR_WHEEL_STEER)));
        NM_L(t, w + WH_STEER / 4); NM_ST(&angle, NM_ADD(t, x));
        NM_L(t, w + WH_STEER_LAG / 4); NM_ST(&lag, NM_ADD(t, x));
#define TURNED(o, j) do {                                                            \
        GL(o, turned.m[6 + (j)]); o = NM_MUL(o, z);                                  \
        GL(t, turned.m[3 + (j)]); t = NM_MUL(t, y); o = NM_ADD(o, t);                \
        GL(t, turned.m[0 + (j)]); t = NM_MUL(t, x); o = NM_ADD(o, t);                \
} while (0)
/* the title adds x before y in the second and third sum of a product */
#define TURNED_X_FIRST(o, j) do {                                                    \
        GL(o, turned.m[6 + (j)]); o = NM_MUL(o, z);                                  \
        GL(t, turned.m[0 + (j)]); t = NM_MUL(t, x); o = NM_ADD(o, t);                \
        GL(t, turned.m[3 + (j)]); t = NM_MUL(t, y); o = NM_ADD(o, t);                \
} while (0)
        y = z = x;
        NM_L(x, w + WH_PIN_AXIS / 4 + 0); NM_L(y, w + WH_PIN_AXIS / 4 + 1); NM_L(z, w + WH_PIN_AXIS / 4 + 2);
        TURNED(o0, 0); NM_ST(axis + 0, o0);
        TURNED_X_FIRST(o0, 1); NM_ST(axis + 1, o0);
        TURNED_X_FIRST(o0, 2); NM_ST(axis + 2, o0);
        NM_L(x, w + WH_PIN_POINT / 4 + 0); NM_L(y, w + WH_PIN_POINT / 4 + 1); NM_L(z, w + WH_PIN_POINT / 4 + 2);
        /* the pin's point in the world, and from there to the wheel's place */
        TURNED(o0, 0); GL(t, place[0]); o0 = NM_ADD(o0, t); GS(from_pivot[0], NM_SUB(t, o0));
        TURNED_X_FIRST(o0, 1); GL(t, place[1]); o0 = NM_ADD(o0, t); GS(from_pivot[1], NM_SUB(t, o0));
        TURNED_X_FIRST(o0, 2); GL(t, place[2]); o0 = NM_ADD(o0, t); GS(from_pivot[2], NM_SUB(t, o0));
#undef TURNED
#undef TURNED_X_FIRST
        ground_turn(w + WH_ROTATION / 4, w + WH_POINT / 4, &turned, place, from_pivot, axis, angle);
        if (nm_bits(&angle) != nm_bits(&lag)) {
            ground_turn(w + WH_ROTATION_LAG / 4, w + WH_POINT_LAG / 4, &turned, place, from_pivot, axis, lag);
            return;
        }
        for (i = 0; i < 3; i++)
            ((uint32_t *)w)[WH_POINT_LAG / 4 + i] = nm_bits(w + WH_POINT / 4 + i);
    } else {
        for (i = 0; i < 3; i++) {
            const uint32_t v = nm_bits(&place[i].f);
            ((uint32_t *)w)[WH_POINT / 4 + i] = v;
            ((uint32_t *)w)[WH_POINT_LAG / 4 + i] = v;
            ((uint32_t *)axis)[i] = nm_bits(&turned.m[3 + i].f);
        }
        ground_turn(w + WH_ROTATION / 4, NULL, &turned, NULL, NULL, axis, w[WH_TOE / 4]);
    }
    Mat3_Copy(w + WH_ROTATION_LAG / 4, w + WH_ROTATION / 4);
}

void CCarDynamics_UpdateWheelTransform(uint32_t car, uint32_t index)
{
    ground_wheel_transform(car, car + CAR_WHEELS + index * WH_SIZE);
}

/* ---- the roots ------------------------------------------------------------ */

/* The wheels in `which`, a bit each: CCarDynamics_IntersectTyre (0x000E1810,
 * thiscall: car; triangles, count, index, force) for each of them. */
static void ground_intersect(uint32_t car, uint32_t polys, uint32_t count, int which, int force)
{
    const float *frame = NM_F(car + CAR_FRAME);
    GroundTyre q[4];
    GroundReach box;
    float speed;
    int k;

    memset(&box, 0, sizeof box);
    for (k = 0; k < 4; k++) {
        const uint32_t wheel = car + CAR_WHEELS + k * WH_SIZE;
        if (!(which >> k & 1))
            continue;
        ground_tyre_start(&q[k], &box, k, frame, NM_F(wheel));
        NM_B(wheel)[WH_ON_GROUND] = 0;
    }
    ground_sweep(q, &box, NM_F(car + CAR_UP), NM_U(polys), count, which);
    speed = ground_bump_speed(NM_F(car + CAR_VELOCITY));
    for (k = 0; k < 4; k++)
        if ((which >> k & 1) && q[k].tri)
            ground_tyre_land(car + CAR_WHEELS + k * WH_SIZE, &q[k], speed, force);
}

/* The original goes wheel by wheel, contact and then place; the place of one
 * is no input of the next one's contact. */
void CCarDynamics_IntersectTyres(uint32_t car, uint32_t polys, uint32_t count, int force)
{
    uint32_t k;
    ground_intersect(car, polys, count, 0xF, force);
    for (k = 0; k < 4; k++)
        CCarDynamics_UpdateWheelTransform(car, k);
}

void CCarDynamics_KeepTyresOnSurface(uint32_t car)
{
    const float *frame = NM_F(car + CAR_FRAME);
    const float speed = ground_bump_speed(NM_F(car + CAR_VELOCITY));
    uint32_t k;
    for (k = 0; k < 4; k++) {
        const uint32_t wheel = car + CAR_WHEELS + k * WH_SIZE;
        ground_keep_tyre(wheel, frame, speed);
        ground_wheel_transform(car, wheel);
    }
}

/* The hub of a wheel in the world, with the suspension at *height. */
static __declspec(noinline) void ground_hub(NmSlot *out, const float *frame, const float *w, const float *height)
{
    GroundColumn c;
    ground_column(&c, frame, w + WH_X / 4, w + WH_Z / 4);
    ground_column_point(out, &c, frame, NM_SUB(NM_LD(height), NM_M(w + WH_HUB_DROP / 4)));
}

/* CCarDynamics_UpdateGroundPlane (0x000E1E80, thiscall: triangles, count).
 * Four points, 1 m above the wheels' hubs with the suspension as it was; under
 * each the triangle nearest below, seen from above; the plane through the four
 * points of the ground, by the cross of the two diagonals and the middle.
 *
 * The four points go over a triangle in four lanes, each with the title's
 * operations; the division and the height wait for a triangle that has a
 * point over it (one or two of a hundred). Which triangle comes first does not
 * matter: a height replaces a larger or an equal one. */
void CCarDynamics_UpdateGroundPlane(uint32_t car, uint32_t polys, uint32_t count)
{
    typedef __declspec(align(16)) struct { float x[4], z[4]; } Lanes;
    const float *frame = NM_F(car + CAR_FRAME);
    const uint32_t *list = NM_U(polys);
    float *out = NM_F(car + CAR_GROUND_POINT);
    const __m128 zero = _mm_setzero_ps();
    Lanes at;
    NmSlot p[4][3], h[4];
    uint32_t i;
    int k;

    for (k = 0; k < 4; k++) {
        const float *w = NM_F(car + CAR_WHEELS + k * WH_SIZE);
        __m128 y = zero;
        ground_hub(p[k], frame, w, w + WH_HEIGHT_BEFORE / 4);
        GL(y, p[k][1]); GS(p[k][1], NM_ADD(y, NM_M(&NM_K(NM_ONE))));
        at.x[k] = p[k][0].f;
        at.z[k] = p[k][2].f;
        h[k].f = NM_K(GK_FLOAT_MAX);
        h[k].unused = 0.0f;
    }
    for (i = 0; i < count; i++) {
        const float *tri = NM_F(list[i]), *n = tri + TRI_NORMAL / 4;
        const uint32_t *corner = (const uint32_t *)tri + TRI_CORNERS / 4;
        const float *v0, *v1, *v2;
        __m128 e0x = zero, e0z = zero, e1x = zero, e1z = zero, det, vx, vz, qx, qz, s, u, t = zero, inv, nx, nz, vy;
        int mask;
        if (_mm_comige_ss(zero, ground_load(n + 1)))
            continue;
        v0 = NM_F(corner[0]); v1 = NM_F(corner[1]); v2 = NM_F(corner[2]);
        vx = ground_load(v0 + 0); vz = ground_load(v0 + 2);
        NM_L(e0x, v1 + 0); e0x = NM_SUB(e0x, vx);
        NM_L(e0z, v1 + 2); e0z = NM_SUB(e0z, vz);
        NM_L(e1x, v2 + 0); e1x = NM_SUB(e1x, vx);
        NM_L(e1z, v2 + 2); e1z = NM_SUB(e1z, vz);
        det = NM_SUB(NM_MUL(e1x, e0z), NM_MUL(e1z, e0x));
        qx = _mm_sub_ps(_mm_load_ps(at.x), _mm_shuffle_ps(vx, vx, 0));
        qz = _mm_sub_ps(_mm_load_ps(at.z), _mm_shuffle_ps(vz, vz, 0));
        s = _mm_sub_ps(_mm_mul_ps(_mm_shuffle_ps(e0z, e0z, 0), qx), _mm_mul_ps(_mm_shuffle_ps(e0x, e0x, 0), qz));
        u = _mm_sub_ps(_mm_mul_ps(_mm_shuffle_ps(e1x, e1x, 0), qz), _mm_mul_ps(_mm_shuffle_ps(e1z, e1z, 0), qx));
        /* over the triangle: s > 0, u > 0, u + s < det; no number here is a NaN */
        det = _mm_cmplt_ps(_mm_add_ps(u, s), _mm_shuffle_ps(det, det, 0));
        s = _mm_and_ps(_mm_cmpgt_ps(s, zero), _mm_cmpgt_ps(u, zero));
        mask = _mm_movemask_ps(_mm_and_ps(s, det));
        if (!mask)
            continue;
        inv = NM_DIV(ground_load(&NM_K(NM_ONE)), NM_M(n + 1));
        nx = ground_load(n + 0); nz = ground_load(n + 2); vy = ground_load(v0 + 1);
        for (k = 0; mask; k++, mask >>= 1) {
            __m128 d = zero;
            if (!(mask & 1))
                continue;
            GL(d, p[k][2]); d = NM_SUB(d, vz); d = NM_MUL(d, nz);
            GL(t, p[k][0]); t = NM_SUB(t, vx); t = NM_MUL(t, nx);
            d = NM_ADD(d, t);
            d = NM_MUL(d, inv);
            GL(t, p[k][1]); t = NM_SUB(t, vy);
            d = NM_ADD(d, t);
            if (_mm_comige_ss(zero, d) || _mm_comigt_ss(d, ground_load(&h[k].f)))
                continue;
            GS(h[k], d);
        }
    }
    for (k = 0; k < 4; k++) {
        __m128 y = zero;
        if (h[k].f != NM_K(GK_FLOAT_MAX)) {
            GL(y, p[k][1]); GS(p[k][1], NM_SUB(y, GM(h[k])));
        } else {                            /* no ground: the hub itself */
            const float *w = NM_F(car + CAR_WHEELS + k * WH_SIZE);
            ground_hub(p[k], frame, w, w + WH_HEIGHT / 4);
        }
    }
    {
        __m128 x = zero, y = zero, z = zero, t = zero;
        NmSlot a[3], b[3];                  /* wheel 2 - wheel 0, wheel 3 - wheel 1 */
        for (k = 0; k < 3; k++) {
            GL(t, p[2][k]); GS(a[k], NM_SUB(t, GM(p[0][k])));
            GL(t, p[3][k]); GS(b[k], NM_SUB(t, GM(p[1][k])));
        }
        GL(x, b[2]); x = NM_MUL(x, GM(a[1])); GL(t, b[1]); t = NM_MUL(t, GM(a[2])); x = NM_SUB(x, t);
        GL(y, a[2]); y = NM_MUL(y, GM(b[0])); GL(t, b[2]); t = NM_MUL(t, GM(a[0])); y = NM_SUB(y, t);
        GL(z, b[1]); z = NM_MUL(z, GM(a[0])); GL(t, a[1]); t = NM_MUL(t, GM(b[0])); z = NM_SUB(z, t);
        ground_normalize(out + 3, x, y, z);
        t = ground_load(&NM_K(NM_HALF));
        for (k = 0; k < 3; k++) {
            GL(x, b[k]); x = NM_ADD(x, GM(a[k])); x = NM_MUL(x, t);
            GL(y, p[1][k]); y = NM_ADD(y, GM(p[0][k])); y = NM_ADD(y, x);
            NM_ST(out + k, NM_MUL(y, t));
        }
        x = NM_MUL(NM_LD(out + 2), NM_M(out + 5));
        y = NM_MUL(NM_LD(out + 1), NM_M(out + 4)); x = NM_ADD(x, y);
        z = NM_MUL(NM_LD(out + 0), NM_M(out + 3)); x = NM_ADD(x, z);
        NM_ST(out + 6, x);
    }
}

/* ---- calls out of the family ---------------------------------------------- */

/* Body_CollideWithPolys (0x000FEAD0, thiscall: triangles, count, time step),
 * in recomp_manual.c: 1 if a sphere of the body touched a triangle. */
extern void sub_000FEAD0(void);
static uint32_t tyre_ground_call_CollideWithPolys(uint32_t body, uint32_t polys, uint32_t count, uint32_t dt)
{
    g_esp -= 16;
    MEM32(g_esp + 12) = dt;
    MEM32(g_esp + 8) = count;
    MEM32(g_esp + 4) = polys;
    MEM32(g_esp) = 0x000E5FBDu;
    g_ecx = body;
    sub_000FEAD0();
    return g_eax & 0xFFu;
}

/* CPolyAccessorMan_QueryBox (0x001011E0, thiscall: box, most, out): the
 * triangles in a box, as pointers; how many. */
extern void sub_001011E0(void);
static uint32_t tyre_ground_call_QueryBox(uint32_t box, uint32_t most, uint32_t out)
{
    g_esp -= 16;
    MEM32(g_esp + 12) = out;
    MEM32(g_esp + 8) = most;
    MEM32(g_esp + 4) = box;
    MEM32(g_esp) = 0x000FAB03u;
    g_ecx = 0x00522038u;
    sub_001011E0();
    return g_eax;
}

uint32_t CCarDynamics_CollideWithWorld(uint32_t car, uint32_t polys, uint32_t count, const float *dt)
{
    const __m128 step = NM_LD(dt);
    NmSlot s;
    uint32_t touched;
    int k;

    GS(s, step);
    touched = tyre_ground_call_CollideWithPolys(car, polys, count, nm_bits(&s.f));
    for (k = 0; k < 4; k++) {
        float *w = NM_F(car + CAR_WHEELS + k * WH_SIZE);
        __m128 h, d = _mm_setzero_ps();
        if (!NM_B(car + CAR_WHEELS + k * WH_SIZE)[WH_ON_GROUND])
            continue;
        GL(d, s); d = NM_MUL(d, NM_M(w + WH_DROP_SPEED / 4));
        h = NM_SUB(NM_LD(w + WH_HEIGHT / 4), d);
        NM_ST(w + WH_HEIGHT / 4, _mm_max_ss(h, NM_M(w + WH_HEIGHT_MIN / 4)));     /* h > least ? h : least */
    }
    nm_x87_enter();                         /* guest code ran */
    CCarDynamics_IntersectTyres(car, polys, count, 0);
    return touched;
}

/* Body_CollideWithTrack (0x000FAAC0, thiscall: body; time step), slot 7 of the
 * bodies' vtables: nothing for a body that rests; else the triangles in the
 * box of its sphere go to slot 8. Both ways to ask a body whether it rests
 * (slot 1) are known; -1 for one that is not, or for a slot 8 that is not. */
#define GROUND_NEVER_RESTS 0x000A2D20u
#define GROUND_MAY_REST    0x000F3740u  /* returns BODY_ASLEEP */
#define GROUND_CAR_POLYS   0x000E5FA0u  /* CCarDynamics_CollideWithWorld */
#define GROUND_BODY_POLYS  0x000FEAD0u  /* Body_CollideWithPolys */
static int ground_collide_with_track(uint32_t body, const float *dt)
{
    enum { MOST = 10000, FRAME = 0x18 + MOST * 4 };
    const uint32_t *slots = NM_U(*NM_U(body));
    const uint32_t rests = slots[1], collide = slots[8];
    uint32_t box, count, touched;
    if (rests == GROUND_MAY_REST) {
        if (*NM_U(body + BODY_ASLEEP))
            return 0;
    } else if (rests != GROUND_NEVER_RESTS) {
        return -1;
    }
    if (collide != GROUND_CAR_POLYS && collide != GROUND_BODY_POLYS)
        return -1;
    g_esp -= FRAME;                         /* the list is for guest code: on the guest's stack */
    box = g_esp;
    Body_GetAabb(body, NM_F(box));
    count = tyre_ground_call_QueryBox(box, MOST, box + 0x18);
    if (collide == GROUND_CAR_POLYS)
        touched = CCarDynamics_CollideWithWorld(body, box + 0x18, count, dt);
    else
        touched = tyre_ground_call_CollideWithPolys(body, box + 0x18, count, nm_bits(dt));
    g_esp = box + FRAME;
    return (int)touched;
}

/* ---- guest entries ------------------------------------------------------- */

/* No NaN in what this family reads of a car: its frame, and each wheel's
 * measures. The triangles are the track's file and hold none. */
int ground_car_ok(uint32_t car)
{
    int k;
    if (!nm_no_nan(NM_F(car + CAR_FRAME), 15) || !nm_no_nan(NM_F(car + CAR_WHEEL_STEER), 1))
        return 0;
    for (k = 0; k < 4; k++) {
        const float *w = NM_F(car + CAR_WHEELS + k * WH_SIZE);
        if (!nm_no_nan(w + WH_HEIGHT / 4, 1) || !nm_no_nan(w + WH_STEER / 4, 2) || !nm_no_nan(w + WH_BUMP / 4, 1)
            || !nm_no_nan(w + WH_HUB_DROP / 4, 1) || !nm_no_nan(w + WH_RADIUS / 4, 1)
            || !nm_no_nan(w + WH_HEIGHT_MIN / 4, 3) || !nm_no_nan(w + WH_ARM_X / 4, 7)
            || !nm_no_nan(w + WH_PIN_AXIS / 4, 9))
            return 0;
    }
    return 1;
}

/* Verify: both forms, one after the other from the same memory, and the bytes
 * [at, at + size) they leave compared. The lifted form may come back here for
 * a function it calls: the copies are on the stack. */
static __declspec(noinline) void ground_verify(NmCheck *check, uint32_t at, uint32_t size, void (*run)(void), void (*lifted)(void))
{
    uint8_t before[CAR_SIZE], after[CAR_SIZE];
    const uint32_t ecx = g_ecx, esp = g_esp;
    void *const p = (void *)XBOX_PTR(at);
    memcpy(before, p, size);
    run();
    memcpy(after, p, size);
    memcpy(p, before, size);
    g_ecx = ecx;
    g_esp = esp;
    lifted();
    nm_check(check, !memcmp(after, p, size));
}

/* The end of an entry: `run`, the native form as a guest function, or the
 * lifted one. */
static __forceinline void ground_entry(NmCheck *check, int ok, uint32_t at, uint32_t size, void (*run)(void), void (*lifted)(void))
{
    const int mode = FZ_HOT();
    if (!mode || !ok) {
        lifted();
        return;
    }
    nm_x87_enter();
    if (mode == 2)
        ground_verify(check, at, size, run, lifted);
    else
        run();
}
#define ARG(n) MEM32(g_esp + 4 * (n))

extern void sub_000E1810_gen(void);
static __declspec(noinline) void ground_run_000E1810(void)
{
    ground_intersect(g_ecx, ARG(1), ARG(2), 1 << ARG(3), (int)ARG(4));
    g_esp += 20;
}
void nat_000E1810(void)
{
    static NmCheck check = { "CCarDynamics_IntersectTyre" };
    ground_entry(&check, ARG(3) < 4 && ground_car_ok(g_ecx), g_ecx, CAR_SIZE, ground_run_000E1810, sub_000E1810_gen);
}

extern void sub_000E24A0_gen(void);
static __declspec(noinline) void ground_run_000E24A0(void)
{
    ground_keep_tyre(g_ecx + CAR_WHEELS + ARG(1) * WH_SIZE, NM_F(g_ecx + CAR_FRAME),
                     ground_bump_speed(NM_F(g_ecx + CAR_VELOCITY)));
    g_esp += 8;
}
void nat_000E24A0(void)
{
    static NmCheck check = { "CCarDynamics_KeepTyreOnSurface" };
    ground_entry(&check, ARG(1) < 4 && ground_car_ok(g_ecx), g_ecx, CAR_SIZE, ground_run_000E24A0, sub_000E24A0_gen);
}

extern void sub_000E1570_gen(void);
static __declspec(noinline) void ground_run_000E1570(void)
{
    CCarDynamics_UpdateWheelTransform(g_ecx, ARG(1));
    g_esp += 8;
}
void nat_000E1570(void)
{
    static NmCheck check = { "CCarDynamics_UpdateWheelTransform" };
    ground_entry(&check, ARG(1) < 4 && ground_car_ok(g_ecx), g_ecx, CAR_SIZE, ground_run_000E1570, sub_000E1570_gen);
}

extern void sub_000E1E80_gen(void);
static __declspec(noinline) void ground_run_000E1E80(void)
{
    CCarDynamics_UpdateGroundPlane(g_ecx, ARG(1), ARG(2));
    g_esp += 12;
}
void nat_000E1E80(void)
{
    static NmCheck check = { "CCarDynamics_UpdateGroundPlane" };
    ground_entry(&check, ground_car_ok(g_ecx), g_ecx, CAR_SIZE, ground_run_000E1E80, sub_000E1E80_gen);
}

extern void sub_000E5F50_gen(void);
static __declspec(noinline) void ground_run_000E5F50(void)
{
    CCarDynamics_IntersectTyres(g_ecx, ARG(1), ARG(2), (int)ARG(3));
    g_esp += 16;
}
void nat_000E5F50(void)
{
    static NmCheck check = { "CCarDynamics_IntersectTyres" };
    ground_entry(&check, ground_car_ok(g_ecx), g_ecx, CAR_SIZE, ground_run_000E5F50, sub_000E5F50_gen);
}

extern void sub_000E6050_gen(void);
static __declspec(noinline) void ground_run_000E6050(void)
{
    CCarDynamics_KeepTyresOnSurface(g_ecx);
    g_esp += 4;
}
void nat_000E6050(void)
{
    static NmCheck check = { "CCarDynamics_KeepTyresOnSurface" };
    ground_entry(&check, ground_car_ok(g_ecx), g_ecx, CAR_SIZE, ground_run_000E6050, sub_000E6050_gen);
}

/* The two below run guest code that reaches other objects: with verify the
 * lifted form runs alone, over entries that are compared. A car whose frame or
 * wheels hold a NaN stays lifted; the body's part does not make one from
 * numbers. */
extern void sub_000E5FA0_gen(void);
void nat_000E5FA0(void)
{
    const uint32_t sp = g_esp;
    if (FZ_HOT() != 1 || !ground_car_ok(g_ecx) || !nm_no_nan(NM_F(sp + 12), 1)) {
        sub_000E5FA0_gen();
        return;
    }
    nm_x87_enter();
    g_eax = CCarDynamics_CollideWithWorld(g_ecx, MEM32(sp + 4), MEM32(sp + 8), NM_F(sp + 12));
    g_esp = sp + 16;
}

extern void sub_000FAAC0_gen(void);
void nat_000FAAC0(void)
{
    const uint32_t body = g_ecx, sp = g_esp;
    int touched = -1;
    if (FZ_HOT() == 1 && nm_no_nan(NM_F(sp + 4), 1)
        && (NM_U(*NM_U(body))[8] != GROUND_CAR_POLYS || ground_car_ok(body))) {
        nm_x87_enter();
        touched = ground_collide_with_track(body, NM_F(sp + 4));
    }
    if (touched < 0) {
        sub_000FAAC0_gen();
        return;
    }
    g_eax = (uint32_t)touched;
    g_esp = sp + 8;
}

/* Tri_GetSmoothNormal: the original leaves nothing in a register a caller
 * reads. */
extern void sub_000F3370_gen(void);
void nat_000F3370(void)
{
    static NmCheck check = { "Tri_GetSmoothNormal" };
    const int mode = FZ_HOT();
    const uint32_t out = ARG(1), tri = ARG(2), point = ARG(3);
    float n[3];
    if (!mode || !nm_no_nan(NM_F(point), 3)) {
        sub_000F3370_gen();
        return;
    }
    nm_x87_enter();
    Tri_GetSmoothNormal(n, NM_F(tri), NM_F(point));
    if (mode == 2) {
        sub_000F3370_gen();
        nm_check(&check, !memcmp(n, NM_F(out), sizeof n));
        return;
    }
    memcpy(NM_F(out), n, sizeof n);
    g_esp += 4;
}

/* Array_ConstructElements (0x000120A0, stdcall: array, size, count,
 * constructor): nothing to do for the constructor of a vector (0x0004D180),
 * which returns its argument. Any other is the lifted code's. */
extern void sub_000120A0_gen(void);
void nat_000120A0(void)
{
    if (!FZ_HOT() || ARG(4) != 0x0004D180u) {
        sub_000120A0_gen();
        return;
    }
    g_esp += 20;
}

extern void sub_000E4520_gen(void);
void nat_000E4520(void)
{
    if (!FZ_HOT()) {
        sub_000E4520_gen();
        return;
    }
    g_eax = CCarDynamics_CountWheelsOnGround(g_ecx);
    g_esp += 4;
}

extern void sub_000DE980_gen(void);
void nat_000DE980(void)
{
    if (!FZ_HOT()) {
        sub_000DE980_gen();
        return;
    }
    g_eax = CCarDynamics_GetWheelSurface(g_ecx);
    g_esp += 4;
}

extern void sub_000DE8D0_gen(void);
void nat_000DE8D0(void)
{
    if (!FZ_HOT()) {
        sub_000DE8D0_gen();
        return;
    }
    g_eax = CCarDynamics_GetWheelContact(g_ecx);
    g_esp += 4;
}

extern void sub_000FAA10_gen(void);
void nat_000FAA10(void)
{
    const uint32_t out = ARG(1);
    if (!FZ_HOT() || out - g_ecx + 23u < 0x104u + 23u) {        /* the box over what it is made from */
        sub_000FAA10_gen();
        return;
    }
    Body_GetAabb(g_ecx, NM_F(out));
    g_esp += 8;
}

/* the kernels of this family, for callers that are lifted */

extern void sub_00100FC0_gen(void);
void nat_00100FC0(void)
{
    if (!FZ_HOT()) {
        sub_00100FC0_gen();
        return;
    }
    TrackPoly_Copy(g_ecx, ARG(1));
    g_esp += 8;
}

extern void sub_001007F0_gen(void);
void nat_001007F0(void)
{
    if (!FZ_HOT()) {
        sub_001007F0_gen();
        return;
    }
    g_eax = (uint32_t)SurfaceType_HasBumps(g_ecx);
    g_esp += 4;
}

/* A float result as the guest's caller finds it: on the guest's x87 stack. */
static void ground_return_x87(double v, uint32_t pop)
{
    g_fp_top = (g_fp_top + 7u) & 7u;
    g_fp_stack[g_fp_top] = v;
    g_esp += pop;
}

extern void sub_00100820_gen(void);
void nat_00100820(void)
{
    if (FZ_HOT() != 1 || !nm_no_nan(NM_F(ARG(1)), 3)) {
        sub_00100820_gen();
        return;
    }
    nm_x87_enter();
    ground_return_x87(SurfaceType_GetBumpHeight(g_ecx, NM_F(ARG(1))), 8);
}
