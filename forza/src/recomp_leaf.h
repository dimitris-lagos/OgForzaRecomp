/* Small leaf functions of the title, as inline C at their call sites.
 *
 * Each RECOMP_LEAF line is read by the runtime's tools/recomp/x87_locals.py,
 * which puts the inline function in place of the guest call. They are called
 * thousands of times a frame, and the call (the guest stack, the registers
 * stored and loaded again) cost more than what they do. The arithmetic is the
 * original's, operation by operation. */
#ifndef FORZA_RECOMP_LEAF_H
#define FORZA_RECOMP_LEAF_H

/* RECOMP_LEAF 002F8078 (st0) -> edx:eax */
/* _ftol2: truncate to a 64-bit integer. */
static __forceinline int64_t recomp_leaf_002F8078(double v)
{
#if defined(_M_IX86)
    if (fabs(v) < 2147483647.0) {
        int32_t i;                        /* to nearest, then back toward zero */
        double r;
        __asm {
            fld v
            fistp i
        }
        r = (double)i;
        if (v < 0.0 ? r < v : r > v)
            i += v < 0.0 ? 1 : -1;
        return i;
    }
#endif
    return recomp_fist(v, 0x0C00u, 64);
}

/* RECOMP_LEAF 002F8F46 (stack:double) -> fp */
static __forceinline double recomp_leaf_002F8F46(double v) /* ceil */
{
    return recomp_frndint(v, 0x0800u);
}

/* RECOMP_LEAF 002F95E7 (stack:double) -> fp */
static __forceinline double recomp_leaf_002F95E7(double v) /* floor */
{
    return recomp_frndint(v, 0x0400u);
}

/* RECOMP_LEAF 000F57C0 (stack:float stack:float) -> fp */
static __forceinline double recomp_leaf_000F57C0(float a, float b) /* min */
{
    return b > a ? a : b;
}

/* RECOMP_LEAF 000F57E0 (stack:float stack:float) -> fp */
static __forceinline double recomp_leaf_000F57E0(float a, float b) /* max */
{
    return a > b ? a : b;
}

/* RECOMP_LEAF 000F5800 (stack:float stack:float stack:float) -> fp */
static __forceinline double recomp_leaf_000F5800(float x, float a, float b) /* clamp */
{
    if (a > b) { float t = a; a = b; b = t; }
    return a > x ? a : x > b ? b : x;
}

/* RECOMP_LEAF 000F5890 (stack:float stack:float stack:float) -> fp */
static __forceinline double recomp_leaf_000F5890(float a, float b, float t) /* lerp */
{
    double v = RECOMP_FP_PC((double)b - a);
    v = RECOMP_FP_PC(v * t);
    return RECOMP_FP_PC(v + a);
}

/* RECOMP_LEAF 000F5960 (stack:float stack:float stack:float stack:float stack:float) -> fp */
/* x from [a, b] to [lo, hi], held at the ends. */
static __forceinline double recomp_leaf_000F5960(float x, float a, float b, float lo, float hi)
{
    double v, w;
    if (a > b) { float t = a; a = b; b = t; }
    if (a >= x) return lo;
    if (x >= b) return hi;
    v = RECOMP_FP_PC((double)x - a);
    w = RECOMP_FP_PC((double)b - a);
    v = RECOMP_FP_PC(v / w);
    w = RECOMP_FP_PC((double)hi - lo);
    v = RECOMP_FP_PC(v * w);
    return RECOMP_FP_PC(v + lo);
}

#if defined(RECOMP_HOST_SSE)
/* The functions below use the guest's SSE instructions as the host's
 * (host_sse.py). Each register a caller may read after the call (see
 * workspace/scripts/perf/leaf_liveness.py) is a result or in "sets", with the
 * value the original leaves in it; "dead" names the registers the original
 * changes and no caller reads. The guest stack is not touched: what the
 * original stores there lies below the caller's stack pointer after the
 * return, or in the argument area, which belongs to the callee. */

/* The bits of a float as the x87 stores it (fstp dword). */
static __forceinline uint32_t recomp_leaf_bits(double v)
{
    union { float f; uint32_t u; } b;
    b.f = (float)v;
    return b.u;
}

/* The bits of the low float of an SSE register (movss to memory). */
static __forceinline uint32_t recomp_leaf_ss_bits(__m128 v)
{
    union { float f; uint32_t u; } b;
    _mm_store_ss(&b.f, v);
    return b.u;
}

/* Two NaNs in one SSE operation give the first one, quieted. The compiler
 * may swap the operands of an add or a multiply (it takes them as equal), so
 * where two NaNs can meet, the leaves put the first one back. */
static __forceinline __m128 recomp_leaf_nan_first(__m128 a, __m128 b, __m128 r)
{
    static const union { uint32_t u[4]; __m128 v; } quiet = { { 0x400000u, 0x400000u, 0x400000u, 0x400000u } };
    __m128 both = _mm_and_ps(_mm_cmpunord_ps(a, a), _mm_cmpunord_ps(b, b));
    return _mm_or_ps(_mm_and_ps(both, _mm_or_ps(a, quiet.v)), _mm_andnot_ps(both, r));
}
static __forceinline __m128 recomp_leaf_add_ss(__m128 a, __m128 b)
{
    __m128 r = _mm_add_ss(a, b);
    return _mm_move_ss(r, recomp_leaf_nan_first(a, b, r));
}
static __forceinline __m128 recomp_leaf_mul_ss(__m128 a, __m128 b)
{
    __m128 r = _mm_mul_ss(a, b);
    return _mm_move_ss(r, recomp_leaf_nan_first(a, b, r));
}

/* A float from its bits (an immediate the original pushes). */
static __forceinline float recomp_leaf_f32(uint32_t u)
{
    union { uint32_t u; float f; } b;
    b.u = u;
    return b.f;
}

/* fsin and fcos as the lifted code calls them, without the status bit. */
static __forceinline double recomp_leaf_fsin(double v)
{
    return isfinite(v) && fabs(v) >= 0x1p63 ? v : recomp_x87_sin(v);
}

static __forceinline double recomp_leaf_fcos(double v)
{
    return isfinite(v) && fabs(v) >= 0x1p63 ? v : recomp_x87_cos(v);
}

/* RECOMP_LEAF 0026D9ED (stack:u32) -> fp ret 4 sets ecx edx dead xmm0 xmm1 xmm2 */
/* D3DXVec3LengthSq (the XDK's D3DX): x*x + y*y + z*z, in the order of its
 * packed form (lane 0 of mulps, shufps 0x32, addps twice). The result passes
 * through the slot of a push ecx, and pop ecx leaves its bits in ecx. */
static __forceinline double recomp_leaf_0026D9ED(uint32_t *ecx, uint32_t *edx, uint32_t v)
{
    RECOMP_MEMBASE_DECL;
    __m128 x = XMN_LOAD_SS(v), y = XMN_LOAD_SS(v + 4), z = XMN_LOAD_SS(v + 8);
    __m128 xx = _mm_mul_ss(x, x), yy = _mm_mul_ss(y, y), zz = _mm_mul_ss(z, z);
    __m128 s = _mm_add_ss(_mm_add_ss(xx, yy), zz);
    if (_mm_movemask_ps(_mm_cmpunord_ss(s, s)) & 1)
        s = recomp_leaf_add_ss(recomp_leaf_add_ss(xx, yy), zz);
    *edx = v;
    *ecx = recomp_leaf_ss_bits(s);
    return (double)_mm_cvtss_f32(s);
}

/* RECOMP_LEAF 0026D9C9 (stack:u32) -> fp ret 4 sets ecx edx xmm1 xmm2 dead xmm0 */
/* D3DXVec2LengthSq: x*x + y*y. The original loads four floats (movups) and
 * leaves the products and their sums in xmm1 and the four floats in xmm2;
 * ecx as in D3DXVec3LengthSq. */
static __forceinline double recomp_leaf_0026D9C9(uint32_t *ecx, uint32_t *edx, __m128 *xmm1,
                                                 __m128 *xmm2, uint32_t v)
{
    RECOMP_MEMBASE_DECL;
    __m128 a = XMN_LOADU(v);
    __m128 p = _mm_mul_ps(a, a), q = _mm_shuffle_ps(p, p, 1);
    __m128 r = _mm_add_ps(p, q);
    if (_mm_movemask_ps(_mm_cmpunord_ps(r, r)))
        r = recomp_leaf_nan_first(p, q, r);
    p = r;
    *edx = v;
    *ecx = recomp_leaf_ss_bits(p);
    *xmm1 = p;
    *xmm2 = a;
    return (double)_mm_cvtss_f32(p);
}

/* RECOMP_LEAF 0026DB9F (stack:float stack:float) -> eax ret 8 */
/* D3DX's float compare with a tolerance: 1 when lo <= a - b <= hi, the
 * difference at the x87's precision, lo and hi the floats at 0x4CEAC0 and
 * 0x48BCF8. A NaN gives 0. */
static __forceinline uint32_t recomp_leaf_0026DB9F(float a, float b)
{
    RECOMP_MEMBASE_DECL;
    double d = RECOMP_FP_PC((double)a - b);
    return MEMF(0x4CEAC0) <= d && d <= MEMF(0x48BCF8) ? 1u : 0u;
}

/* RECOMP_LEAF 0026DCE6 (stack:u32 stack:u32) -> eax ret 8 sets ecx edx dead xmm0 xmm1 xmm2 xmm3 */
/* D3DXVec3Normalize(out, v): a length within D3DX's tolerance of 1 copies v,
 * a squared length at or below the float at 0x4CEAD0 (or a NaN) gives zero,
 * anything else is v times (the float at 0x486E7C) / length, SSE single
 * precision, through D3DXVECTOR3::operator/ (0x25AC0). Returns out. */
static __forceinline uint32_t recomp_leaf_0026DCE6(uint32_t *ecx, uint32_t *edx,
                                                   uint32_t out, uint32_t v)
{
    RECOMP_MEMBASE_DECL;
    float len2 = (float)recomp_leaf_0026D9ED(ecx, edx, v);
    if (recomp_leaf_0026DB9F(len2, 1.0f)) {
        if (out != v) {
            MEM32(out) = MEM32(v);
            MEM32(out + 4) = MEM32(v + 4);
            MEM32(out + 8) = MEM32(v + 8);
        }
    } else if (!((double)len2 > MEMF(0x4CEAD0))) {
        MEMF(out) = 0.0f;
        MEMF(out + 4) = 0.0f;
        MEMF(out + 8) = 0.0f;
    } else {
        __m128 z = XMN_LOAD_SS(v + 8), y = XMN_LOAD_SS(v + 4), x = XMN_LOAD_SS(v);
        __m128 len = _mm_set_ss((float)RECOMP_FP_PC(sqrt((double)len2)));
        __m128 k = _mm_div_ss(XMN_LOAD_SS(0x486E7C), len);
        z = _mm_mul_ss(z, k);
        y = _mm_mul_ss(y, k);
        x = _mm_mul_ss(x, k);
        XMN_STORE_SS(out, x);
        XMN_STORE_SS(out + 4, y);
        XMN_STORE_SS(out + 8, z);
        *ecx = v;
    }
    return out;
}

/* RECOMP_LEAF 0026DBCF (stack:u32 stack:u32) -> eax ret 8 sets ecx edx xmm1 xmm2 dead xmm0 */
/* D3DXVec2Normalize(out, v): as D3DXVec3Normalize, the scale on the x87
 * (fsqrt, fdivr). ecx holds the last word written, if any. Returns out. */
static __forceinline uint32_t recomp_leaf_0026DBCF(uint32_t *ecx, uint32_t *edx, __m128 *xmm1,
                                                   __m128 *xmm2, uint32_t out, uint32_t v)
{
    RECOMP_MEMBASE_DECL;
    float len2 = (float)recomp_leaf_0026D9C9(ecx, edx, xmm1, xmm2, v);
    if (recomp_leaf_0026DB9F(len2, 1.0f)) {
        if (out != v) {
            uint32_t w = MEM32(v);
            MEM32(out) = w;
            w = MEM32(v + 4);
            MEM32(out + 4) = w;
            *ecx = w;
        }
    } else if (!((double)len2 > MEMF(0x4CEAD0))) {
        MEMF(out) = 0.0f;
        MEMF(out + 4) = 0.0f;
    } else {
        double k = RECOMP_FP_PC(sqrt((double)len2));
        uint32_t w;
        k = RECOMP_FP_PC(MEMF(0x486E7C) / k);
        w = recomp_leaf_bits(RECOMP_FP_PC(k * MEMF(v)));
        k = RECOMP_FP_PC(k * MEMF(v + 4));
        MEM32(out) = w;
        w = recomp_leaf_bits(k);
        MEM32(out + 4) = w;
        *ecx = w;
    }
    return out;
}

/* RECOMP_LEAF 000F62B0 (stack:u32 stack:u32 stack:float) -> none dead eax xmm0 xmm1 xmm2 xmm3 xmm4 xmm5 xmm6 xmm7 */
/* Mat3_FromAxisAngle(out, axis, angle): the rotation by angle about the
 * axis as a 3x3 matrix of floats (rows of three, 0x24 bytes): the quaternion
 * (axis * sin(angle/2), cos(angle/2)) expanded with x2 = 2x and so on. The
 * floats at 0x487264, 0x486E80 and 0x486E7C are the 1/2, 2 and 1 it uses.
 * The axis is read before anything is written. */
#define RECOMP_LEAF_000F62B0_BODY(MUL, ADD)                                     \
    x = MUL(x, s);                                                              \
    z = MUL(z, s);                                                              \
    y = MUL(y, s);                                                              \
    x2 = MUL(x, two);                                                           \
    z2 = MUL(z, two);                                                           \
    zz = MUL(z2, z);                                                            \
    y2 = MUL(y, two);                                                           \
    yy = MUL(y2, y);                                                            \
    xx = MUL(x2, x);                                                            \
    t = _mm_sub_ss(_mm_sub_ss(one, yy), zz);                                    \
    XMN_STORE_SS(out, t);                                                       \
    u = _mm_sub_ss(one, xx);                                                    \
    XMN_STORE_SS(out + 0x10, _mm_sub_ss(u, zz));                                \
    XMN_STORE_SS(out + 0x20, _mm_sub_ss(u, yy));                                \
    t = MUL(x2, y);                                                             \
    z2 = MUL(z2, w);                                                            \
    u = ADD(z2, t);                                                             \
    XMN_STORE_SS(out + 0xC, _mm_sub_ss(t, z2));                                 \
    t = MUL(x2, z);                                                             \
    XMN_STORE_SS(out + 4, u);                                                   \
    u = MUL(y2, w);                                                             \
    y2 = MUL(y2, z);                                                            \
    x2 = MUL(x2, w);                                                            \
    XMN_STORE_SS(out + 0x18, ADD(u, t));                                        \
    XMN_STORE_SS(out + 8, _mm_sub_ss(t, u));                                    \
    XMN_STORE_SS(out + 0x14, ADD(x2, y2));                                      \
    XMN_STORE_SS(out + 0x1C, _mm_sub_ss(y2, x2))

/* With a NaN among the inputs: every add and multiply in the hardware's order. */
static __declspec(noinline) void recomp_leaf_000F62B0_nan(uint32_t out, __m128 x, __m128 y, __m128 z,
                                                          __m128 s, __m128 w, __m128 two, __m128 one)
{
    __m128 x2, y2, z2, zz, yy, xx, t, u;
    RECOMP_MEMBASE_DECL;
    RECOMP_LEAF_000F62B0_BODY(recomp_leaf_mul_ss, recomp_leaf_add_ss);
}

static __forceinline void recomp_leaf_000F62B0(uint32_t out, uint32_t axis, float angle)
{
    RECOMP_MEMBASE_DECL;
    double h = RECOMP_FP_PC((double)angle * MEMF(0x487264));
    __m128 z = XMN_LOAD_SS(axis + 8), x = XMN_LOAD_SS(axis), y = XMN_LOAD_SS(axis + 4);
    __m128 two = XMN_LOAD_SS(0x486E80), one = XMN_LOAD_SS(0x486E7C);
    __m128 s = _mm_set_ss((float)recomp_leaf_fsin(h));
    __m128 w = _mm_set_ss((float)recomp_leaf_fcos(h));
    __m128 x2, y2, z2, zz, yy, xx, t, u;
    /* a NaN cos comes with a NaN sin */
    if (_mm_movemask_ps(_mm_or_ps(_mm_or_ps(_mm_cmpunord_ss(x, y), _mm_cmpunord_ss(z, s)),
                                  _mm_cmpunord_ss(two, one))) & 1) {
        recomp_leaf_000F62B0_nan(out, x, y, z, s, w, two, one);
        return;
    }
    RECOMP_LEAF_000F62B0_BODY(_mm_mul_ss, _mm_add_ss);
}

/* RECOMP_LEAF 000F1BD0 (esp stack:u32 stack:u32 stack:u32 stack:u32) -> fp sets edx dead eax ecx xmm0 xmm1 xmm2 xmm3 xmm4 xmm5 xmm6 xmm7 */
/* Tri_PointDistSq(p, v0, v1, v2): the squared distance from point p to the
 * triangle v0 v1 v2, by the regions of the triangle's plane (s, t the
 * barycentric parameters of the closest point; the classic algorithm with
 * e0 = v1 - v0, e1 = v2 - v0, d = v0 - p, a = e0.e0, b = e0.e1, c = e1.e1,
 * d = e0.d, e = e1.d, f = d.d). The determinant is |a*c - b*b| on the x87, at
 * least 1.0e-8 (Float_Max, 0xF57E0). The result is fabs of the float.
 * Floats used: 2 at 0x486E80, 1 at 0x486E7C, -1 at 0x486F60.
 * edx is left at an address in the original's frame: esp - 0x10. */
#ifndef RECOMP_LEAF_COVER
#define RECOMP_LEAF_COVER(n) ((void)0)
#endif
#define RECOMP_LEAF_000F1BD0_BODY(ADD, MUL)                                          \
    __m128 ax = XMN_LOAD_SS(v0), ay = XMN_LOAD_SS(v0 + 4), az = XMN_LOAD_SS(v0 + 8);  \
    __m128 e0x = _mm_sub_ss(XMN_LOAD_SS(v1), ax);                                    \
    __m128 e0y = _mm_sub_ss(XMN_LOAD_SS(v1 + 4), ay);                                \
    __m128 e0z = _mm_sub_ss(XMN_LOAD_SS(v1 + 8), az);                                \
    __m128 e1x = _mm_sub_ss(XMN_LOAD_SS(v2), ax);                                    \
    __m128 e1y = _mm_sub_ss(XMN_LOAD_SS(v2 + 4), ay);                                \
    __m128 e1z = _mm_sub_ss(XMN_LOAD_SS(v2 + 8), az);                                \
    __m128 dx = _mm_sub_ss(ax, XMN_LOAD_SS(p));                                      \
    __m128 dy = _mm_sub_ss(ay, XMN_LOAD_SS(p + 4));                                  \
    __m128 dz = _mm_sub_ss(az, XMN_LOAD_SS(p + 8));                                  \
    __m128 a = ADD(ADD(MUL(e0x, e0x), MUL(e0y, e0y)), MUL(e0z, e0z));                \
    __m128 b = ADD(ADD(MUL(e1z, e0z), MUL(e1y, e0y)), MUL(e1x, e0x));                \
    __m128 c = ADD(ADD(MUL(e1x, e1x), MUL(e1y, e1y)), MUL(e1z, e1z));                \
    __m128 d = ADD(ADD(MUL(dz, e0z), MUL(dy, e0y)), MUL(dx, e0x));                   \
    __m128 e = ADD(ADD(MUL(dz, e1z), MUL(dy, e1y)), MUL(dx, e1x));                   \
    __m128 f = ADD(ADD(MUL(dx, dx), MUL(dy, dy)), MUL(dz, dz));                      \
    __m128 two = XMN_LOAD_SS(0x486E80), zero = _mm_setzero_ps();                     \
    __m128 s, t, det, n, m, S, T, r;                                                 \
    double k = RECOMP_FP_PC((double)_mm_cvtss_f32(c) * _mm_cvtss_f32(a));            \
    k = fabs(RECOMP_FP_PC(k - RECOMP_FP_PC((double)_mm_cvtss_f32(b) * _mm_cvtss_f32(b)))); \
    det = _mm_set_ss((float)recomp_leaf_000F57E0(recomp_leaf_f32(0x322BCC77u), (float)k)); \
    s = _mm_sub_ss(MUL(e, b), MUL(c, d));                                            \
    t = _mm_sub_ss(MUL(d, b), MUL(a, e));                                            \
    if (!(_mm_cvtss_f32(det) >= _mm_cvtss_f32(ADD(t, s)))) goto outside;             \
    if (!(0.0f > _mm_cvtss_f32(s))) goto s_ge0;                                      \
    if (!(0.0f > _mm_cvtss_f32(t))) goto r3;                                         \
    if (!(0.0f > _mm_cvtss_f32(d))) goto r4_e;                                       \
r4_d: /* also from region 5 */                                                       \
    n = _mm_sub_ss(zero, d);                                                         \
    if (!(_mm_cvtss_f32(n) >= _mm_cvtss_f32(a))) goto end_d;                         \
    goto end_a;                                                                      \
r4_e:                                                                                \
    if (_mm_cvtss_f32(e) >= 0.0f) goto end_f;                                        \
    n = _mm_sub_ss(zero, e);                                                         \
    if (!(_mm_cvtss_f32(n) >= _mm_cvtss_f32(c))) goto end_e;                         \
    goto end_c;                                                                      \
r3:                                                                                  \
    if (_mm_cvtss_f32(e) >= 0.0f) goto end_f;                                        \
    n = _mm_sub_ss(zero, e);                                                         \
    if (_mm_cvtss_f32(n) >= _mm_cvtss_f32(c)) goto end_c;                            \
    goto end_e;                                                                      \
s_ge0:                                                                               \
    if (!(0.0f > _mm_cvtss_f32(t))) goto r0;                                         \
    if (!(_mm_cvtss_f32(d) >= 0.0f)) goto r4_d;                                      \
    goto end_f;                                                                      \
r0:                                                                                  \
    m = _mm_div_ss(XMN_LOAD_SS(0x486E7C), det);                                      \
    T = MUL(m, t);                                                                   \
    S = MUL(m, s);                                                                   \
    RECOMP_LEAF_COVER(0);                                                            \
    goto end_st;                                                                     \
outside:                                                                             \
    if (!(0.0f > _mm_cvtss_f32(s))) goto s_ge0_out;                                  \
    /* region 2 */                                                                   \
    m = ADD(d, b);                                                                   \
    n = ADD(c, e);                                                                   \
    if (!(_mm_cvtss_f32(n) > _mm_cvtss_f32(m))) goto r2_edge;                        \
    n = _mm_sub_ss(n, m);                                                            \
    m = ADD(_mm_sub_ss(a, MUL(b, two)), c);                                          \
    if (_mm_cvtss_f32(n) >= _mm_cvtss_f32(m)) goto end_a;                            \
    S = _mm_div_ss(n, m);                                                            \
    T = _mm_sub_ss(XMN_LOAD_SS(0x486E7C), S);                                        \
    RECOMP_LEAF_COVER(1);                                                            \
    goto end_st;                                                                     \
r2_edge:                                                                             \
    if (0.0f >= _mm_cvtss_f32(n)) goto end_c;                                        \
    if (!(_mm_cvtss_f32(e) >= 0.0f)) goto end_e;                                     \
    goto end_f;                                                                      \
s_ge0_out:                                                                           \
    if (!(0.0f > _mm_cvtss_f32(t))) goto r1;                                         \
    /* region 6 */                                                                   \
    m = ADD(e, b);                                                                   \
    n = ADD(a, d);                                                                   \
    if (!(_mm_cvtss_f32(n) > _mm_cvtss_f32(m))) goto r6_edge;                        \
    n = _mm_sub_ss(n, m);                                                            \
    m = ADD(_mm_sub_ss(a, MUL(b, two)), c);                                          \
    if (_mm_cvtss_f32(n) >= _mm_cvtss_f32(m)) goto end_c;                            \
    T = _mm_div_ss(n, m);                                                            \
    S = _mm_sub_ss(XMN_LOAD_SS(0x486E7C), T);                                        \
    RECOMP_LEAF_COVER(2);                                                            \
    goto end_st;                                                                     \
r6_edge:                                                                             \
    if (0.0f >= _mm_cvtss_f32(n)) goto end_a;                                        \
    if (!(_mm_cvtss_f32(d) >= 0.0f)) goto end_d;                                     \
    goto end_f;                                                                      \
r1:                                                                                  \
    n = _mm_sub_ss(_mm_sub_ss(ADD(c, e), b), d);                                     \
    if (0.0f >= _mm_cvtss_f32(n)) goto end_c;                                        \
    m = ADD(_mm_sub_ss(a, MUL(b, two)), c);                                          \
    if (_mm_cvtss_f32(n) >= _mm_cvtss_f32(m)) goto end_a;                            \
    S = _mm_div_ss(n, m);                                                            \
    T = _mm_sub_ss(XMN_LOAD_SS(0x486E7C), S);                                        \
    RECOMP_LEAF_COVER(3);                                                            \
end_st: /* s (a*s + b*t + 2d) + t (b*s + c*t + 2e) + f */                           \
    m = ADD(ADD(MUL(c, T), MUL(S, b)), MUL(e, two));                                 \
    n = ADD(ADD(MUL(a, S), MUL(T, b)), MUL(d, two));                                 \
    r = ADD(ADD(MUL(m, T), MUL(n, S)), f);                                           \
    goto done;                                                                       \
end_a: /* s = 1, t = 0 */                                                            \
    r = ADD(ADD(MUL(d, two), f), a);                                                 \
    RECOMP_LEAF_COVER(4);                                                            \
    goto done;                                                                       \
end_c: /* s = 0, t = 1 */                                                            \
    r = ADD(ADD(MUL(e, two), f), c);                                                 \
    RECOMP_LEAF_COVER(5);                                                            \
    goto done;                                                                       \
end_d: /* s = -d / a, t = 0 */                                                       \
    r = ADD(MUL(MUL(_mm_div_ss(XMN_LOAD_SS(0x486F60), a), d), d), f);               \
    RECOMP_LEAF_COVER(6);                                                            \
    goto done;                                                                       \
end_e: /* s = 0, t = -e / c */                                                       \
    r = ADD(MUL(MUL(_mm_div_ss(XMN_LOAD_SS(0x486F60), c), e), e), f);               \
    RECOMP_LEAF_COVER(7);                                                            \
    goto done;                                                                       \
end_f: /* the vertex v0 */                                                           \
    r = f;                                                                           \
    RECOMP_LEAF_COVER(8);                                                            \
done:

/* With a NaN result: every add and multiply again in the hardware's order. */
static __declspec(noinline) double recomp_leaf_000F1BD0_nan(uint32_t p, uint32_t v0, uint32_t v1,
                                                            uint32_t v2)
{
    RECOMP_MEMBASE_DECL;
    RECOMP_LEAF_000F1BD0_BODY(recomp_leaf_add_ss, recomp_leaf_mul_ss);
    return fabs((double)_mm_cvtss_f32(r));
}

static __forceinline double recomp_leaf_000F1BD0(uint32_t *edx, uint32_t esp, uint32_t p,
                                                 uint32_t v0, uint32_t v1, uint32_t v2)
{
    RECOMP_MEMBASE_DECL;
    *edx = esp - 0x10u;
    {
        RECOMP_LEAF_000F1BD0_BODY(_mm_add_ss, _mm_mul_ss);
        if (_mm_movemask_ps(_mm_cmpunord_ss(r, r)) & 1)
            return recomp_leaf_000F1BD0_nan(p, v0, v1, v2);
        return fabs((double)_mm_cvtss_f32(r));
    }
}

/* RECOMP_LEAF 000F6030 (stack:u32 stack:u32 stack:u32) -> none sets eax ecx edx xmm1 dead xmm0 */
/* Vec3_MulMat3(out, m, v): the row vector v times the 3x3 matrix m (rows of
 * three floats): out.x = m[6] v.z + m[3] v.y + m[0] v.x, and so on, in the
 * original's order. Every read comes before the first write. Leaves out in
 * eax, the bits of out.y in edx and of out.z in ecx, m[5] * v.y in xmm1. */
#define RECOMP_LEAF_000F6030_BODY(ADD, MUL)                                          \
    __m128 v0 = XMN_LOAD_SS(v), v1 = XMN_LOAD_SS(v + 4), v2 = XMN_LOAD_SS(v + 8);    \
    __m128 x = ADD(ADD(MUL(XMN_LOAD_SS(m + 0x18), v2), MUL(XMN_LOAD_SS(m + 0xC), v1)), \
                   MUL(XMN_LOAD_SS(m), v0));                                          \
    __m128 y = ADD(ADD(MUL(XMN_LOAD_SS(m + 0x1C), v2), MUL(XMN_LOAD_SS(m + 4), v0)),  \
                   MUL(XMN_LOAD_SS(m + 0x10), v1));                                   \
    __m128 p = MUL(XMN_LOAD_SS(m + 0x14), v1);                                       \
    __m128 z = ADD(ADD(MUL(XMN_LOAD_SS(m + 0x20), v2), MUL(XMN_LOAD_SS(m + 8), v0)), p);

/* With a NaN in a result: every add and multiply again in the hardware's order. */
static __declspec(noinline) void recomp_leaf_000F6030_nan(__m128 *out3, uint32_t m, uint32_t v)
{
    RECOMP_MEMBASE_DECL;
    RECOMP_LEAF_000F6030_BODY(recomp_leaf_add_ss, recomp_leaf_mul_ss);
    out3[0] = x;
    out3[1] = y;
    out3[2] = z;
    out3[3] = p;
}

static __forceinline void recomp_leaf_000F6030(uint32_t *eax, uint32_t *ecx, uint32_t *edx, __m128 *xmm1,
                                               uint32_t out, uint32_t m, uint32_t v)
{
    RECOMP_MEMBASE_DECL;
    RECOMP_LEAF_000F6030_BODY(_mm_add_ss, _mm_mul_ss);
    if (_mm_movemask_ps(_mm_cmpunord_ss(_mm_add_ss(_mm_add_ss(x, y), z), p)) & 1) {
        __m128 r[4];
        recomp_leaf_000F6030_nan(r, m, v);
        x = r[0];
        y = r[1];
        z = r[2];
        p = r[3];
    }
    XMN_STORE_SS(out, x);
    XMN_STORE_SS(out + 4, y);
    XMN_STORE_SS(out + 8, z);
    *eax = out;
    *edx = recomp_leaf_ss_bits(y);
    *ecx = recomp_leaf_ss_bits(z);
    *xmm1 = p;
}

/* RECOMP_LEAF 000F9CF0 (stack:u32 stack:u32) -> none ret 8 sets eax ecx edx dead xmm0 xmm1 reads ecx */
/* Frame_TransformPoint(this in ecx, out, v): out = v * R + T for a frame of a
 * translation T (this + 0) and a 3x3 rotation R (this + 0xC), through
 * Vec3_MulMat3; the adds in the original's operand order. Leaves eax, ecx and
 * edx as Vec3_MulMat3 does. */
static __forceinline __m128 recomp_leaf_add_ss_nan(__m128 a, __m128 b)
{
    __m128 r = _mm_add_ss(a, b);
    if (_mm_movemask_ps(_mm_cmpunord_ss(r, r)) & 1)
        r = recomp_leaf_add_ss(a, b);
    return r;
}

static __forceinline void recomp_leaf_000F9CF0(uint32_t *eax, uint32_t *ecx, uint32_t *edx,
                                               uint32_t out, uint32_t v)
{
    RECOMP_MEMBASE_DECL;
    uint32_t t = *ecx;
    __m128 p;
    recomp_leaf_000F6030(eax, ecx, edx, &p, out, t + 0xCu, v);
    XMN_STORE_SS(out, recomp_leaf_add_ss_nan(XMN_LOAD_SS(out), XMN_LOAD_SS(t)));
    {
        __m128 a = XMN_LOAD_SS(t + 4);
        XMN_STORE_SS(out + 4, recomp_leaf_add_ss_nan(a, XMN_LOAD_SS(out + 4)));
    }
    {
        __m128 a = XMN_LOAD_SS(t + 8);
        XMN_STORE_SS(out + 8, recomp_leaf_add_ss_nan(a, XMN_LOAD_SS(out + 8)));
    }
}
#endif

#endif
