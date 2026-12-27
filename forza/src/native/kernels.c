/* Guest entries of the simulation's kernels (native_math.h): what the lifted
 * code reaches while its callers are still lifted. Each one
 *   - unpacks the guest's registers and stack,
 *   - honours FZ_NATIVE_HOT (0 lifted, 1 native, verify: both, compared),
 *   - sends to the lifted body (sub_X_gen) whatever the native form is not
 *     proven for: a NaN, an output that overlaps an input in a way the
 *     typed form does not keep.
 * recomp_manual.c holds one line per function, `void sub_X(void) { nat_X(); }`,
 * because the lifter reads wrappers only from there.
 *
 * A native caller does not come through here: it calls the typed function.
 * The entry goes away when the last lifted caller does. */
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

/* (float)i for 0 <= i < 64, one 8-byte slot each */
#define I4(n) { (float)(n), 0.0f }, { (float)((n) + 1), 0.0f }, { (float)((n) + 2), 0.0f }, { (float)((n) + 3), 0.0f }
#define I16(n) I4(n), I4((n) + 4), I4((n) + 8), I4((n) + 12)
const NmSlot nm_itof_table[NM_ITOF_N] = { I16(0), I16(16), I16(32), I16(48) };
#undef I16
#undef I4

/* A float result as the guest's caller finds it: on the guest's x87 stack. */
static __forceinline void nat_push_x87(double v)
{
    g_fp_top = (g_fp_top + 7u) & 7u;
    g_fp_stack[g_fp_top] = v;
}

/* The end of a float function: the value on the x87 stack and the return
 * popped with `args` bytes of arguments, or with verify the lifted code's own
 * result compared with it. */
static __forceinline void nat_return_float(int mode, NmCheck *check, void (*lifted)(void), double v, uint32_t args)
{
    if (mode == 2) {
        lifted();
        nm_check(check, !memcmp(&g_fp_stack[g_fp_top], &v, sizeof v));
        return;
    }
    nat_push_x87(v);
    g_esp += 4 + args;
}

/* a and b, n bytes each, overlap without being the same place */
static __forceinline int nat_partly_over(uint32_t a, uint32_t b, uint32_t n)
{
    return a != b && a - b + n - 1u < 2u * n - 1u;
}

/* [a, a + na) and [b, b + nb) overlap */
static __forceinline int nat_over(uint32_t a, uint32_t na, uint32_t b, uint32_t nb)
{
    return a - b + na - 1u < na + nb - 1u;
}

/* TyreFrictionCurve_GetPeakFriction (0x000804B0, thiscall: curve; load).
 * 12 million calls: the AI asks it for every point of its line. */
extern void sub_000804B0_gen(void);
void nat_000804B0(void)
{
    static NmCheck check = { "TyreFrictionCurve_GetPeakFriction" };
    const int mode = FZ_HOT();
    if (!mode) {
        sub_000804B0_gen();
        return;
    }
    nm_x87_enter();
    nat_return_float(mode, &check, sub_000804B0_gen,
                     TyreFrictionCurve_GetPeakFriction(NM_F(g_ecx), NM_F(g_esp + 4)), 4);
}

/* TyreFrictionCurve_GetPeakSlip (0x000804E0, thiscall: curve; load). */
extern void sub_000804E0_gen(void);
void nat_000804E0(void)
{
    static NmCheck check = { "TyreFrictionCurve_GetPeakSlip" };
    const int mode = FZ_HOT();
    if (!mode) {
        sub_000804E0_gen();
        return;
    }
    nm_x87_enter();
    nat_return_float(mode, &check, sub_000804E0_gen,
                     TyreFrictionCurve_GetPeakSlip(NM_F(g_ecx), NM_F(g_esp + 4)), 4);
}

/* FloatTable_Interpolate (0x00057E90, thiscall: table; x). A NaN x goes to
 * the lifted code: with it two NaNs could meet in one SSE multiply. */
extern void sub_00057E90_gen(void);
void nat_00057E90(void)
{
    static NmCheck check = { "FloatTable_Interpolate" };
    const int mode = FZ_HOT();
    const float *x = NM_F(g_esp + 4);
    if (!mode || !nm_no_nan(x, 1)) {
        sub_00057E90_gen();
        return;
    }
    nm_x87_enter();
    nat_return_float(mode, &check, sub_00057E90_gen, FloatTable_Interpolate(NM_U(g_ecx), NM_LD(x)), 4);
}

/* Frame_GetVelocityAtOffset (0x000F9DB0, thiscall: frame; out, r). The three
 * results stay in registers until they are known to be finite: a NaN in one
 * means a NaN went in, and then the lifted code decides, with its inputs
 * untouched (out may be r). out inside the frame's velocities is the lifted
 * code's too: the original reads them after it has written out. The original
 * leaves out in eax and edx. */
extern void sub_000F9DB0_gen(void);
void nat_000F9DB0(void)
{
    static NmCheck check = { "Frame_GetVelocityAtOffset" };
    const int mode = FZ_HOT();
    const uint32_t frame = g_ecx, out = MEM32(g_esp + 4), r = MEM32(g_esp + 8);
    __m128 a, b, c;
    if (!mode || nat_over(out, 12, frame + 0x30, 0x18)) {
        sub_000F9DB0_gen();
        return;
    }
    Frame_VelocityAtOffset3(NM_F(frame), NM_F(r), &a, &b, &c);
    if (nm_not_finite3(a, b, c)) {
        sub_000F9DB0_gen();
        return;
    }
    if (mode == 2) {
        float v[3];
        NM_ST(v + 0, a);
        NM_ST(v + 1, b);
        NM_ST(v + 2, c);
        sub_000F9DB0_gen();
        nm_check(&check, !memcmp(v, NM_F(out), sizeof v));
        return;
    }
    NM_ST(NM_F(out) + 0, a);
    NM_ST(NM_F(out) + 1, b);
    NM_ST(NM_F(out) + 2, c);
    g_eax = out;
    g_edx = out;
    g_esp += 12;
}

/* Mat3_RotateAroundAxisTo (0x000F6A70, cdecl: out, src, axis, angle). The
 * original leaves src in eax and out in ecx. */
extern void sub_000F6A70_gen(void);
void nat_000F6A70(void)
{
    static NmCheck check = { "Mat3_RotateAroundAxisTo" };
    const int mode = FZ_HOT();
    const uint32_t out = MEM32(g_esp + 4), src = MEM32(g_esp + 8), axis = MEM32(g_esp + 0xC);
    float m[9];
    if (!mode || nat_partly_over(out, src, 36)) {
        sub_000F6A70_gen();
        return;
    }
    nm_x87_enter();
    Mat3_RotateAroundAxisTo(m, NM_F(src), NM_F(axis), *NM_F(g_esp + 0x10));
    /* the first column depends on every input */
    if (!nm_no_nan(m, 1) || !nm_no_nan(m + 3, 1) || !nm_no_nan(m + 6, 1)) {
        sub_000F6A70_gen();
        return;
    }
    if (mode == 2) {
        sub_000F6A70_gen();
        nm_check(&check, !memcmp(m, NM_F(out), sizeof m));
        return;
    }
    memcpy(NM_F(out), m, sizeof m);
    g_eax = src;
    g_ecx = out;
    g_esp += 4;
}

/* Frame_RotateAroundPoint (0x000F6C60, cdecl: out_m, out_p, src_m, p, pivot,
 * axis, angle). The original writes the matrix before it reads p and pivot:
 * a matrix that lies over one of them is the lifted code's. It leaves out_p
 * in eax. */
extern void sub_000F6C60_gen(void);
void nat_000F6C60(void)
{
    static NmCheck check = { "Frame_RotateAroundPoint" };
    const int mode = FZ_HOT();
    const uint32_t sp = g_esp;
    const uint32_t out_m = MEM32(sp + 4), out_p = MEM32(sp + 8), src_m = MEM32(sp + 0xC), p = MEM32(sp + 0x10);
    const uint32_t pivot = MEM32(sp + 0x14), axis = MEM32(sp + 0x18);
    float m[9], q[3];
    if (!mode || nat_partly_over(out_m, src_m, 36) || nat_over(out_m, 36, p, 12) || nat_over(out_m, 36, pivot, 12)
        || nat_over(out_m, 36, out_p, 12)) {
        sub_000F6C60_gen();
        return;
    }
    nm_x87_enter();
    Frame_RotateAroundPoint(m, q, NM_F(src_m), NM_F(p), NM_F(pivot), NM_F(axis), *NM_F(sp + 0x1C));
    /* the matrix's first column and the point depend on every input */
    if (!nm_no_nan(m, 1) || !nm_no_nan(m + 3, 1) || !nm_no_nan(m + 6, 1) || !nm_no_nan(q, 3)) {
        sub_000F6C60_gen();
        return;
    }
    if (mode == 2) {
        sub_000F6C60_gen();
        nm_check(&check, !memcmp(m, NM_F(out_m), sizeof m) && !memcmp(q, NM_F(out_p), sizeof q));
        return;
    }
    memcpy(NM_F(out_m), m, sizeof m);
    memcpy(NM_F(out_p), q, sizeof q);
    g_eax = out_p;
    g_esp += 4;
}
