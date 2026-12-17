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

#endif
