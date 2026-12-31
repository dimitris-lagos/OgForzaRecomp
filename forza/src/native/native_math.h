/* Kernels of the title's simulation as typed C, for the native rewrite.
 *
 * Each kernel is the arithmetic of one small function of the title, operation
 * by operation and in the title's order, so a result has the bits the lifted
 * code gives. They take host pointers and C arguments: native code calls them
 * directly and the compiler puts them inline, with no guest stack, no register
 * globals and no x87 values in memory around the call.
 *
 * How the arithmetic is written, for the Athlon XP and MSVC 14.29:
 *   - an SSE operation of the title is the same scalar intrinsic. Its first
 *     operand is loaded with NM_L (movlps) or comes from a register, its
 *     second is a memory operand (NM_M): MSVC 14.29 with /arch:SSE turns
 *     _mm_load_ss into xorps, movss, movss, and gives no load-execute form
 *     for it; these two it keeps as one DirectPath instruction each;
 *   - an x87 operation of the title is a `double` expression in RECOMP_FP_PC:
 *     with RECOMP_X87_LOCALS on a 32-bit /arch:SSE build that is the host's
 *     x87 at the guest's precision (53 bits in the race), and no operation
 *     has to round;
 *   - plain `float` arithmetic is not used: the compiler picks the x87 for it
 *     and rounds through memory.
 *
 * NaN: a commutative SSE operation of two different NaNs gives the first
 * operand's, and the compiler may swap operands. A kernel is therefore exact
 * for inputs without NaN; the guest entry of each (and later the root of the
 * native tree) sends a NaN input to the lifted code.
 *
 * Include after recomp_types.h (with RECOMP_X87_LOCALS defined before it),
 * recomp_manual_memory.h and recomp_leaf.h. */
#ifndef FORZA_NATIVE_MATH_H
#define FORZA_NATIVE_MATH_H

#ifndef RECOMP_X87_LOCALS
#error "define RECOMP_X87_LOCALS before recomp_types.h: see the comment at RECOMP_FP_PC"
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <xmmintrin.h>

/* ---- guest memory as host pointers ------------------------------------- */

/* A guest address as a host pointer, not volatile: one translation at the top
 * of a function, then ordinary [reg + offset] accesses the compiler may keep
 * in registers. On the XP build the base is a constant (RECOMP_FIXED_BASE). */
#define NM_F(addr)   ((float *)XBOX_PTR(addr))
#define NM_U(addr)   ((uint32_t *)XBOX_PTR(addr))
#define NM_B(addr)   ((uint8_t *)XBOX_PTR(addr))
/* A float constant of the title at a fixed guest address, read where it is
 * used: on the XP build the address is part of the instruction. */
#define NM_K(addr)   (*(const float *)XBOX_PTR(addr))

/* Offsets of the structures this file owns, in bytes. Other families include
 * this header for them and add a missing field here.
 *   FR_   a moving frame of reference (a body of the physics)
 *   FT_   a table of floats at even steps (FloatTable)
 *   TFC_  a tyre's friction curve
 *   SURF_ the surface types of the track */
#define FR_VELOCITY       0x30      /* three floats */
#define FR_ANGULAR        0x3C      /* three floats */
#define FT_COUNT          0x00      /* uint32 */
#define FT_FIRST          0x04      /* x of the first value */
#define FT_LAST           0x08      /* x of the last value */
#define FT_INV_STEP       0x0C
#define FT_STEP           0x10
#define FT_VALUES         0x14      /* count floats */
#define TFC_LOAD_MIN      0x00
#define TFC_LOAD_MAX      0x04
#define TFC_SLIP_AT_MIN   0x30
#define TFC_FRICTION_AT_MIN 0x34
#define TFC_SLIP_AT_MAX   0x1C8
#define TFC_FRICTION_AT_MAX 0x1CC
#define SURF_FORCED       0x00599534u   /* guest address: a byte, non-zero puts every lookup on one type */
#define SURF_FORCED_INDEX 0x00599538u   /* guest address: that type's index */
#define SURF_TABLE        0x00520D48u   /* guest address of the first record */
#define SURF_SIZE         0xA4u

#define NM_ZERO   0x00486E50u   /* the float the title compares signs against */
#define NM_ONE    0x00486E7Cu
#define NM_NEG1   0x00486F60u
#define NM_TWO    0x00486E80u
#define NM_HALF   0x00487264u

/* ---- scalar SSE, in the title's operand order --------------------------- */

/* Three ways to bring a float into scalar SSE; what MSVC 14.29 emits:
 *   NM_L(reg, p)  movlps reg, [p]: one DirectPath instruction. It reads 8
 *                 bytes: p[1] must be readable (it is not used), and p[0]
 *                 must not have been written by a 32-bit store in the last
 *                 few dozen instructions, or the load waits for that store
 *                 to retire (no forwarding from a narrower store).
 *   NM_M(p)       a memory operand, only as the SECOND operand of a scalar
 *                 operation: `mulss reg, [p]`, a 4-byte load that forwards
 *                 from any 32-bit store. Anywhere else it is a movups.
 *   NM_LD(p)      _mm_load_ss: xorps, movss, movss. Where neither fits.
 * A float kept in memory to be a first operand later goes into an NmSlot:
 * stored and loaded as 8 bytes, so the load forwards.
 * On x64 all three are a 4-byte load, and a slot is written as one: movss is one
 * operation there, a memory operand becomes `mulss reg, [p]` by itself, and
 * nothing is read beyond the float. */
#if defined(_M_IX86)
#define NM_L(reg, p)    ((reg) = _mm_loadl_pi((reg), (const __m64 *)(p)))
#define NM_M(p)         _mm_loadu_ps(p)
#else
#define NM_L(reg, p)    ((reg) = _mm_load_ss((const float *)(p)))
#define NM_M(p)         _mm_load_ss(p)
#endif
#define NM_LD(p)        _mm_load_ss(p)
#define NM_ST(p, v)     _mm_store_ss((p), (v))
#define NM_ADD(a, b)    _mm_add_ss((a), (b))
#define NM_SUB(a, b)    _mm_sub_ss((a), (b))
#define NM_MUL(a, b)    _mm_mul_ss((a), (b))
#define NM_DIV(a, b)    _mm_div_ss((a), (b))

typedef __declspec(align(8)) struct { float f, unused; } NmSlot;
#if defined(_M_IX86)
#define NM_SLOT_ST(slot, v)  _mm_storel_pi((__m64 *)&(slot), (v))
#else
#define NM_SLOT_ST(slot, v)  _mm_store_ss(&(slot).f, (v))
#endif
#define NM_SLOT_L(reg, slot) NM_L(reg, &(slot).f)

/* The bits of a float, and a float from its bits: integer moves, for copies
 * the title makes through integer registers and for NaN tests. */
static __forceinline uint32_t nm_bits(const float *p)
{
    return *(const uint32_t *)p;
}

/* No NaN among n floats: integer tests, nothing on the FPU. */
static __forceinline int nm_no_nan(const float *p, int n)
{
    int i;
    for (i = 0; i < n; i++)
        if ((nm_bits(p + i) << 1) > 0xFF000000u)
            return 0;
    return 1;
}

/* A NaN or an infinity among three values in registers: x - x is 0 for every
 * finite x, so one compare of the sum answers for all three. */
static __forceinline int nm_not_finite3(__m128 a, __m128 b, __m128 c)
{
    const __m128 s = _mm_add_ss(_mm_add_ss(_mm_sub_ss(a, a), _mm_sub_ss(b, b)), _mm_sub_ss(c, c));
    return !_mm_comieq_ss(s, s);
}

/* ---- the switch, and the count of verify ------------------------------- */

/* FZ_NATIVE_HOT: 0 lifted, 1 native, verify both compared. recomp_manual.c
 * has the same switch for its own functions; a test may define FZ_HOT(). */
#ifndef FZ_HOT
static int nm_hot = -1;
static __declspec(noinline) int nm_hot_get(void)
{
    const char *e = getenv("FZ_NATIVE_HOT");
    nm_hot = e && *e == '0' ? 0 : e && *e == 'v' ? 2 : 1;
    return nm_hot;
}
#define FZ_HOT() (nm_hot < 0 ? nm_hot_get() : nm_hot)
#endif

/* One line in the run log per 2^18 comparisons of a function, and one for
 * each of the first eight that differ. */
typedef struct { const char *name; uint32_t n, wrong; } NmCheck;
static __declspec(noinline) void nm_check(NmCheck *c, int same)
{
    c->wrong += !same;
    if (!(++c->n & 0x3FFFFu) || (!same && c->wrong < 8))
        fprintf(stderr, "[FZ-NATIVE] %s %u, wrong %u\n", c->name, c->n, c->wrong);
}

/* The x87 a kernel computes on: the host's, with the guest's precision
 * control (recomp_types.h: 24 bits stay 24, anything else is 53, as in the
 * lifted code). In the race the guest's control word is 0x023F, 53 bits: the
 * six captures of tests/tree_replay all have it. So an x87 operation here is
 * written exactly as the title has it, a `double` per operation with the
 * title's stores to float in between, and is right at either precision.
 * Nothing in this file may assume 24 bits. Call once in a guest entry or at
 * the root of a native tree: it is a function call. */
static __forceinline void nm_x87_enter(void)
{
    RECOMP_X87_CONTROL();
}

/* ---- integer leaves ----------------------------------------------------- */

/* Uint_Min (0x000F5780, cdecl: a, b): the smaller, unsigned. */
static __forceinline uint32_t Uint_Min(uint32_t a, uint32_t b)
{
    return a < b ? a : b;
}

/* Uint_Clamp (0x000F57A0, cdecl: x, lo, hi): x held in [lo, hi], unsigned;
 * below lo wins over above hi. */
static __forceinline uint32_t Uint_Clamp(uint32_t x, uint32_t lo, uint32_t hi)
{
    return x < lo ? lo : x > hi ? hi : x;
}

/* SurfaceType_Get (0x00100580, cdecl: index): the guest address of a surface
 * type's record. */
static __forceinline uint32_t SurfaceType_Get(uint32_t index)
{
    if (*NM_B(SURF_FORCED))
        index = *NM_U(SURF_FORCED_INDEX);
    return index * SURF_SIZE + SURF_TABLE;
}

/* ---- float leaves ------------------------------------------------------- */

/* Float_Sign (0x000F5C90, cdecl: x): 1 for x >= 0, else -1 (a NaN gives -1).
 * Returns where the answer lies in the title's data, so a caller on the x87
 * loads it from there; the three floats are read as the original reads them. */
static __forceinline const float *Float_SignOf(const float *x)
{
    __m128 v = _mm_setzero_ps();
    NM_L(v, x);
    return _mm_comige_ss(v, NM_M(&NM_K(NM_ZERO))) ? &NM_K(NM_ONE) : &NM_K(NM_NEG1);
}

/* Float_ClampAbs (0x000F5850, cdecl: x, m): x held in [0 - m, m], for values
 * in registers. The lower bound is a subtraction from +0, so m = +0 gives
 * +0, not -0. A NaN x comes back as it is. */
static __forceinline __m128 Float_ClampAbs(__m128 x, __m128 m)
{
    const __m128 neg = NM_SUB(_mm_setzero_ps(), m);
    if (_mm_comigt_ss(neg, x))
        return neg;
    if (_mm_comigt_ss(x, m))
        return m;
    return x;
}

/* The title's three x87 leaves, with the values on the x87 stack from the
 * start (the forms in recomp_leaf.h take floats by value, which the compiler
 * copies through memory). a float loaded into a double is exact, so the
 * compares and the operations are those of the leaves.
 *
 * Float_Clamp (0x000F5800, cdecl: x, a, b): x held between a and b, whichever
 * of the two is larger. */
static __forceinline double Float_Clamp(double x, double a, double b)
{
    if (a > b) { const double t = a; a = b; b = t; }
    return a > x ? a : x > b ? b : x;
}

/* Float_Lerp (0x000F5890, cdecl: a, b, t): a + (b - a) * t, three x87
 * operations in that order. */
static __forceinline double Float_Lerp(double a, double b, double t)
{
    double v = RECOMP_FP_PC(b - a);
    v = RECOMP_FP_PC(v * t);
    return RECOMP_FP_PC(v + a);
}

/* Float_RangeMap (0x000F5960, cdecl: x, a, b, lo, hi): x from [a, b] onto
 * [lo, hi], held at the ends. One x87 division: 20 cycles at 53-bit
 * precision on the Athlon. */
static __forceinline double Float_RangeMap(double x, double a, double b, double lo, double hi)
{
    double v, w;
    if (a > b) { const double t = a; a = b; b = t; }
    if (a >= x) return lo;
    if (x >= b) return hi;
    v = RECOMP_FP_PC(x - a);
    w = RECOMP_FP_PC(b - a);
    v = RECOMP_FP_PC(v / w);
    w = RECOMP_FP_PC(hi - lo);
    v = RECOMP_FP_PC(v * w);
    return RECOMP_FP_PC(v + lo);
}

/* The title's _ftol2 (0x002F8078: toward zero) of a product it forms on the
 * x87, as int32. The product is the x87's, at the guest's precision: at 53
 * bits it is exact for two floats, and a float product (mulss, then
 * cvttss2si) rounds it first and can land on the next integer. So this stays
 * on the x87. With the guest at 24 bits the short form would be right
 * (at 24 bits both forms round once). */
static __forceinline uint32_t nm_ftol_product(const float *a, const float *b)
{
    return (uint32_t)recomp_leaf_002F8078(RECOMP_FP_PC((double)*a * *b));
}

/* (float)i for a small index, from a table: cvtsi2ss is a VectorPath
 * instruction of some ten cycles on the Athlon, a load is one. Exact.
 * Each entry is 8 bytes, so NM_L may read it. */
#define NM_ITOF_N 64
extern const NmSlot nm_itof_table[NM_ITOF_N];

/* FloatTable_Interpolate (0x00057E90, thiscall: table; x), result on the x87:
 * a table of values at even steps, read with linear interpolation.
 * x is held in [first, last] (Float_Clamp, 0x000F5800: compares only, so it
 * is done here in SSE on the value in a register); the cell is
 * trunc((x - first) / step), at most count - 2; the fraction is
 * ((x - first) - cell * step) / step; the two values meet in Float_Lerp. */
static __forceinline double FloatTable_Interpolate(const void *table, __m128 x)
{
    const float *t = (const float *)table;
    const uint32_t count = *(const uint32_t *)table;       /* FT_COUNT */
    __m128 lo = _mm_setzero_ps(), hi = lo, k = lo, d;
    float off, frac;
    uint32_t cell;
    NM_L(lo, &t[FT_FIRST / 4]);
    NM_L(hi, &t[FT_LAST / 4]);
    if (_mm_comigt_ss(lo, hi)) { const __m128 s = lo; lo = hi; hi = s; }
    d = _mm_comigt_ss(lo, x) ? lo : _mm_comigt_ss(x, hi) ? hi : x;
    d = NM_SUB(d, NM_M(&t[FT_FIRST / 4]));
    NM_ST(&off, d);                         /* to the x87 through memory, as in the original */
    cell = Uint_Clamp(nm_ftol_product(&off, &t[FT_INV_STEP / 4]), 0, count - 2);
    if (cell < NM_ITOF_N)
        NM_L(k, &nm_itof_table[cell].f);
    else
        k = _mm_cvtsi32_ss(k, (int32_t)cell);
    NM_ST(&frac, NM_MUL(NM_SUB(d, NM_MUL(k, NM_M(&t[FT_STEP / 4]))), NM_M(&t[FT_INV_STEP / 4])));
    return Float_Lerp(t[FT_VALUES / 4 + cell], t[FT_VALUES / 4 + 1 + cell], frac);
}

/* TyreFrictionCurve_GetPeakFriction (0x000804B0) and ..GetPeakSlip
 * (0x000804E0), thiscall: curve; load. Result on the x87: the load, from the
 * curve's range of loads mapped onto its range of friction (or of slip) and
 * held at the ends. */
static __forceinline double TyreFrictionCurve_GetPeakFriction(const float *curve, const float *load)
{
    return Float_RangeMap(*load, curve[TFC_LOAD_MIN / 4], curve[TFC_LOAD_MAX / 4],
                          curve[TFC_FRICTION_AT_MIN / 4], curve[TFC_FRICTION_AT_MAX / 4]);
}

static __forceinline double TyreFrictionCurve_GetPeakSlip(const float *curve, const float *load)
{
    return Float_RangeMap(*load, curve[TFC_LOAD_MIN / 4], curve[TFC_LOAD_MAX / 4],
                          curve[TFC_SLIP_AT_MIN / 4], curve[TFC_SLIP_AT_MAX / 4]);
}

/* ---- vectors and 3x3 matrices ------------------------------------------- */

/* Frame_GetVelocityAtOffset (0x000F9DB0, thiscall: frame; out, r): the
 * velocity of the point at offset r of a moving frame,
 *   out = v + r x w      v the frame's velocity, w its angular velocity.
 * Everything is read before out is written: out may be r.
 * The frame's floats are the first operands (movlps: they were written long
 * ago), r the memory operands: a caller has often just stored r. In the
 * original r is the first operand of four of the six products; with a NaN on
 * both sides of one of them the answer could differ, which is why the guest
 * entry looks for NaN. */
static __forceinline void Frame_VelocityAtOffset3(const float *frame, const float *r, __m128 *o0, __m128 *o1, __m128 *o2)
{
    const float *v = frame + FR_VELOCITY / 4, *w = frame + FR_ANGULAR / 4;
    __m128 a = _mm_setzero_ps(), b = a, c = a, t = a, u = a;
    NM_L(a, w + 1); a = NM_MUL(a, NM_M(r + 2));
    NM_L(t, w + 2); t = NM_MUL(t, NM_M(r + 1));
    a = NM_SUB(a, t);
    NM_L(b, w + 2); b = NM_MUL(b, NM_M(r + 0));
    NM_L(t, w + 0); t = NM_MUL(t, NM_M(r + 2));
    b = NM_SUB(b, t);
    NM_L(c, w + 0); c = NM_MUL(c, NM_M(r + 1));
    NM_L(t, w + 1); t = NM_MUL(t, NM_M(r + 0));
    c = NM_SUB(c, t);
    NM_L(t, v + 0); t = NM_ADD(t, a); *o0 = t;
    NM_L(u, v + 1); u = NM_ADD(u, b); *o1 = u;
    NM_L(a, v + 2); a = NM_ADD(a, c); *o2 = a;
}

static __forceinline void Frame_GetVelocityAtOffset(const float *frame, float *out, const float *r)
{
    __m128 a, b, c;
    Frame_VelocityAtOffset3(frame, r, &a, &b, &c);
    NM_ST(out + 0, a);
    NM_ST(out + 1, b);
    NM_ST(out + 2, c);
}

/* fsin and fcos as the title's code has them. recomp_leaf_fsin asks first
 * whether the operand is finite and below 2^63 (isfinite is a CRT call that
 * sends every live x87 value to memory); on a host whose x87 is the guest's
 * the instruction answers that itself: it leaves such an operand as it is. */
#if defined(_MSC_VER) && defined(_M_IX86) && _M_IX86_FP < 2 && !defined(RECOMP_PORTABLE_MATH)
#define nm_fsin(v) recomp_x87_sin(v)
#define nm_fcos(v) recomp_x87_cos(v)
#else
#define nm_fsin(v) recomp_leaf_fsin(v)
#define nm_fcos(v) recomp_leaf_fcos(v)
#endif

/* A rotation as nine slots: each is stored and loaded as 8 bytes, so it can
 * be the first operand of the products below without a merge. */
typedef struct { NmSlot m[9]; } NmRot;

/* Mat3_FromAxisAngle (0x000F62B0, cdecl: out, axis, angle): the rotation by
 * angle about a unit axis, nine floats in rows of three. The quaternion
 * (axis * sin(angle/2), cos(angle/2)) expanded; sine and cosine on the x87,
 * the rest in SSE. The sequence is the one of recomp_leaf_000F62B0, which
 * was compared with the original's bytes. */
static __forceinline void Mat3_FromAxisAngle(NmRot *out, const float *axis, float angle)
{
    const double h = RECOMP_FP_PC((double)angle * NM_K(NM_HALF));
    const __m128 s = _mm_set_ss((float)nm_fsin(h));
    const __m128 w = _mm_set_ss((float)nm_fcos(h));
    __m128 x = _mm_setzero_ps(), y = x, z = x, one = x, two = x;
    __m128 x2, y2, z2, xx, yy, zz, t, u;
    NM_L(x, axis + 0); x = NM_MUL(x, s);
    NM_L(z, axis + 2); z = NM_MUL(z, s);
    NM_L(y, axis + 1); y = NM_MUL(y, s);
    NM_L(one, &NM_K(NM_ONE));
    NM_L(two, &NM_K(NM_TWO));          /* used three times: a register, not NM_M */
    x2 = NM_MUL(x, two);
    z2 = NM_MUL(z, two);
    zz = NM_MUL(z2, z);
    y2 = NM_MUL(y, two);
    yy = NM_MUL(y2, y);
    xx = NM_MUL(x2, x);
    NM_SLOT_ST(out->m[0], NM_SUB(NM_SUB(one, yy), zz));
    u = NM_SUB(one, xx);
    NM_SLOT_ST(out->m[4], NM_SUB(u, zz));
    NM_SLOT_ST(out->m[8], NM_SUB(u, yy));
    t = NM_MUL(x2, y);
    z2 = NM_MUL(z2, w);
    NM_SLOT_ST(out->m[1], NM_ADD(z2, t));
    NM_SLOT_ST(out->m[3], NM_SUB(t, z2));
    t = NM_MUL(x2, z);
    u = NM_MUL(y2, w);
    y2 = NM_MUL(y2, z);
    x2 = NM_MUL(x2, w);
    NM_SLOT_ST(out->m[6], NM_ADD(u, t));
    NM_SLOT_ST(out->m[2], NM_SUB(t, u));
    NM_SLOT_ST(out->m[5], NM_ADD(x2, y2));
    NM_SLOT_ST(out->m[7], NM_SUB(y2, x2));
}

/* One row of out = src * rot (row vectors): each of the three results is
 *   (rot[6+j] * s[2] + rot[3+j] * s[1]) + rot[j] * s[0]
 * the title's order in 0x000F6A70 and 0x000F6C60, rot the first operand of
 * each product as there. The row of src goes into three registers first (it
 * is used three times: as a memory operand it would become a movups), and
 * the three results are complete before the first is stored, so out may be
 * src. Twelve movlps, nine mulss, six addss, three stores: 30 DirectPath
 * instructions a row. The registers are the caller's (NM_MAT3_VARS), so the
 * three rows share them.
 * src is loaded with movlps: a caller that has just written it is covered by
 * the sine and cosine in front, which take longer than any store to retire. */
#define NM_MAT3_VARS  __m128 nm_a = _mm_setzero_ps(), nm_b = nm_a, nm_c = nm_a, nm_t = nm_a, \
                             nm_s0 = nm_a, nm_s1 = nm_a, nm_s2 = nm_a
#if !defined(NM_MAT3_PACKED)
#define NM_MAT3_TERM(acc, rot, j)                                                    \
    NM_SLOT_L(acc, (rot)->m[6 + (j)]); acc = NM_MUL(acc, nm_s2);                     \
    NM_SLOT_L(nm_t, (rot)->m[3 + (j)]); nm_t = NM_MUL(nm_t, nm_s1);                  \
    acc = NM_ADD(acc, nm_t);                                                         \
    NM_SLOT_L(nm_t, (rot)->m[0 + (j)]); nm_t = NM_MUL(nm_t, nm_s0);                  \
    acc = NM_ADD(acc, nm_t)
#define NM_MAT3_ROW(out, src, rot) do {                                              \
    NM_L(nm_s0, (src) + 0);                                                          \
    NM_L(nm_s1, (src) + 1);                                                          \
    NM_L(nm_s2, (src) + 2);                                                          \
    NM_MAT3_TERM(nm_a, rot, 0);                                                      \
    NM_MAT3_TERM(nm_b, rot, 1);                                                      \
    NM_MAT3_TERM(nm_c, rot, 2);                                                      \
    NM_ST((out) + 0, nm_a);                                                          \
    NM_ST((out) + 1, nm_b);                                                          \
    NM_ST((out) + 2, nm_c);                                                          \
} while (0)
#else
/* The packed form, for the bench on the Athlon. It is not the default: a row
 * needs three broadcasts, each a movss and a shufps, VectorPath and on the
 * multiplier's pipe. Lane j does the scalar form's operations in its order:
 * the same bits. The fourth lane is 0 throughout. */
#define NM_MAT3_ROW(out, src, rot) do {                                              \
    const __m128 r0_ = _mm_movelh_ps(_mm_unpacklo_ps(NM_LD(&(rot)->m[0].f), NM_LD(&(rot)->m[1].f)), NM_LD(&(rot)->m[2].f)); \
    const __m128 r1_ = _mm_movelh_ps(_mm_unpacklo_ps(NM_LD(&(rot)->m[3].f), NM_LD(&(rot)->m[4].f)), NM_LD(&(rot)->m[5].f)); \
    const __m128 r2_ = _mm_movelh_ps(_mm_unpacklo_ps(NM_LD(&(rot)->m[6].f), NM_LD(&(rot)->m[7].f)), NM_LD(&(rot)->m[8].f)); \
    const __m128 s0_ = _mm_load_ps1((src) + 0), s1_ = _mm_load_ps1((src) + 1), s2_ = _mm_load_ps1((src) + 2); \
    const __m128 o_ = _mm_add_ps(_mm_add_ps(_mm_mul_ps(r2_, s2_), _mm_mul_ps(r1_, s1_)), _mm_mul_ps(r0_, s0_)); \
    _mm_storel_pi((__m64 *)(out), o_);                                               \
    NM_ST((out) + 2, _mm_movehl_ps(o_, o_));                                         \
} while (0)
#endif

/* Mat3_RotateAroundAxisTo (0x000F6A70, cdecl: out, src, axis, angle):
 * out = src * rotation(axis, angle). out may be src. */
static __forceinline void Mat3_RotateAroundAxisTo(float *out, const float *src, const float *axis, float angle)
{
    NmRot rot;
    NM_MAT3_VARS;
    Mat3_FromAxisAngle(&rot, axis, angle);
    NM_MAT3_ROW(out + 0, src + 0, &rot);
    NM_MAT3_ROW(out + 3, src + 3, &rot);
    NM_MAT3_ROW(out + 6, src + 6, &rot);
}

/* Frame_RotateAroundPoint (0x000F6C60, cdecl: out_m, out_p, src_m, p, pivot,
 * axis, angle): turns an orientation and a position about a pivot.
 *   out_m = src_m * R                       R = rotation(axis, angle)
 *   out_p = p + ((p - pivot) * R - (p - pivot))
 * The matrix is written first, then p and pivot are read, as in the original.
 * out_m may be src_m and out_p may be p. */
static __forceinline void Frame_RotateAroundPoint(float *out_m, float *out_p, const float *src_m, const float *p,
                                                  const float *pivot, const float *axis, float angle)
{
    NmRot rot;
    NM_MAT3_VARS;
    __m128 d0 = nm_a, d1 = nm_a, d2 = nm_a, t0, t1, t2, u;
    Mat3_FromAxisAngle(&rot, axis, angle);
    NM_MAT3_ROW(out_m + 0, src_m + 0, &rot);
    NM_MAT3_ROW(out_m + 3, src_m + 3, &rot);
    NM_MAT3_ROW(out_m + 6, src_m + 6, &rot);
    NM_L(d0, p + 0); d0 = NM_SUB(d0, NM_M(pivot + 0));
    NM_L(d1, p + 1); d1 = NM_SUB(d1, NM_M(pivot + 1));
    NM_L(d2, p + 2); d2 = NM_SUB(d2, NM_M(pivot + 2));
    t0 = NM_MUL(d2, NM_M(&rot.m[6].f)); u = NM_MUL(d1, NM_M(&rot.m[3].f)); t0 = NM_ADD(t0, u);
    u = NM_MUL(d0, NM_M(&rot.m[0].f)); t0 = NM_ADD(t0, u);
    t1 = NM_MUL(d2, NM_M(&rot.m[7].f)); u = NM_MUL(d1, NM_M(&rot.m[4].f)); t1 = NM_ADD(t1, u);
    u = NM_MUL(d0, NM_M(&rot.m[1].f)); t1 = NM_ADD(t1, u);
    t2 = NM_MUL(d2, NM_M(&rot.m[8].f)); u = NM_MUL(d1, NM_M(&rot.m[5].f)); t2 = NM_ADD(t2, u);
    u = NM_MUL(d0, NM_M(&rot.m[2].f)); t2 = NM_ADD(t2, u);
    t0 = NM_SUB(t0, d0);
    t1 = NM_SUB(t1, d1);
    t2 = NM_SUB(t2, d2);
    NM_L(u, p + 0); NM_ST(out_p + 0, NM_ADD(u, t0));
    NM_ST(out_p + 1, NM_ADD(t1, NM_M(p + 1)));
    NM_L(u, p + 2); NM_ST(out_p + 2, NM_ADD(u, t2));
}

#endif /* FORZA_NATIVE_MATH_H */
