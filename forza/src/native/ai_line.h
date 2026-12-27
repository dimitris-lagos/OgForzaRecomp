/* The AI's line prediction and the search for a car's place on the track:
 * structures and typed functions (src/native/ai_line.c).
 *
 * Objects are guest addresses (uint32_t); results go to host pointers, so a
 * native caller can pass its locals. A float argument is an __m128 (its low
 * lane), a float result is a double on the x87 or an __m128, as the title has
 * the value. No function here looks for NaN: the guest entries do, where two
 * different NaNs could meet in a commutative SSE operation.
 *
 * The small functions are inline here, the large ones are in ai_line.c.
 * Include after native_math.h. */
#ifndef FORZA_NATIVE_AI_LINE_H
#define FORZA_NATIVE_AI_LINE_H

/* Offsets in bytes.
 *   LP_   CLinePrediction: the path ahead of one car, as points in time
 *   LPC_  one entry of its cache of collision results, 8 cars
 *   WPT_  a car's place in a quad of the track
 *   TS_   the track (g_TrackGeometry) and its spline: arrays with one float
 *         per waypoint
 *   PLC_  CPlayerContext, and the two fields of CCar that lead to it */
#define LP_FIRST          0x00      /* int32: waypoint of the first point */
#define LP_COUNT          0x08      /* int32: points */
#define LP_TIMES          0x10      /* -> float per point: absolute time */
#define LP_OFFSETS        0x14      /* -> float per point: sideways position */
#define LP_SPEEDS         0x18      /* -> float per point */
#define LP_DIRS           0x1C      /* -> three floats per point */
#define LP_CAR            0x20      /* -> CCar */
#define LP_VALID          0x24      /* uint8 */
#define LP_NOW            0x2C      /* float: the time the path is seen from */
#define LP_CACHE          0x7C      /* LPC_ entries, by the other car's index */
#define LP_CACHE_OTHER    0x15C     /* -> the other car's CLinePrediction, by index */
#define LP_AXLE           0x17C     /* float: from the middle to the front and rear circle */
#define LP_AXLE_RADIUS    0x180     /* float: radius of those circles */
#define LP_CAR_RADIUS     0x184     /* float: radius of the circle around the car */
#define LP_MARGIN         0x188     /* float: factor on the radii at the time last looked at */
#define LP_MARGIN_END     0x18C     /* float: that factor from LP_MARGIN_TIME on (1 at time 0) */
#define LP_MARGIN_TIME    0x190     /* float */
#define LPC_SIZE          0x1C
#define LPC_HIT           0x00      /* uint8 */
#define LPC_TIME          0x04
#define LPC_DISTANCE      0x08
#define LPC_OFFSET        0x0C
#define LPC_WAYPOINT      0x10      /* int32 */
#define LPC_LOOKAHEAD     0x14
#define LPC_VALID         0x18      /* uint8 */
#define WPT_OFFSET        0x2C      /* float: -1 to 1 of the track's width */
#define WPT_FRACTION      0x30      /* float: 0 to 1 from this waypoint to the next */
#define TS_TRACK          0x005E1450u   /* guest address: -> the track */
#define TS_SPLINE         0x04      /* of the track: -> the spline */
#define TS_SEARCH_START   0x0C      /* of the track: int32, where a search without a start begins */
#define TS_COUNT          0x08      /* int32: waypoints */
#define TS_X              0x30
#define TS_Z              0x44
#define TS_Y              0x58
#define TS_SIDE_X         0x6C      /* the direction across the track */
#define TS_SIDE_Z         0x80
#define TS_SIDE_Y         0x94
#define TS_OFFSET_MAX     0xA8      /* the track's edges, along that direction */
#define TS_OFFSET_MIN     0xBC
#define PLC_CAR_INDEX     0x18      /* of CCar: int32, -1 for none */
#define PLC_OF_CAR        0x1C4     /* of CCar: -> CPlayerContext */
#define PLC_WAYPOINT      0x3C      /* int32 */
#define PLC_VELOCITY      0x58      /* three floats */
#define PLC_FORWARD       0x64      /* three floats */
#define PLC_PLACE         0x70      /* -> WPT_, or 0 */
#define PLC_PREDICTION    0x19C     /* -> CLinePrediction */
#define PLC_NO_PLACE      0x1B0     /* uint8: the track position system is off */

/* x modulo n as the title's idiv leaves it, for n > 0: the usual x is in
 * [0, 2n), and idiv costs 41 cycles on the Athlon. */
static __forceinline int32_t line_wrap(int32_t x, int32_t n)
{
    if ((uint32_t)x < (uint32_t)n)
        return x;
    x -= n;
    if ((uint32_t)x < (uint32_t)n)
        return x;
    return (int32_t)((uint32_t)x + (uint32_t)n) % n;
}

/* the spline of a track, and one of its arrays */
static __forceinline const uint32_t *line_spline(uint32_t track)
{
    return NM_U(NM_U(track)[TS_SPLINE / 4]);
}
#define TS_ARRAY(spline, field)  ((const float *)NM_F((spline)[(field) / 4]))

/* PtrArray_GetAt (0x00075530, thiscall: array; index): an element, 0 for an
 * index at or past the count. */
static __forceinline uint32_t PtrArray_GetAt(uint32_t array, int32_t index)
{
    const uint32_t *a = NM_U(array);
    return index < (int32_t)a[4] ? *NM_U(a[1] + (uint32_t)index * 4) : 0;
}

/* CDriveSpline_GetPoint (0x0004CA70, thiscall: spline; index): the guest
 * address of a point of 12 bytes. */
static __forceinline uint32_t CDriveSpline_GetPoint(uint32_t spline, uint32_t index)
{
    return index * 12 + NM_U(spline)[2];
}

/* CPlayerContext_GetWaypointFraction (0x000769C0, thiscall: context): place
 * between the current waypoint and the next, 0 to 1; 0 without a place. */
static __forceinline const float *CPlayerContext_WaypointFractionOf(uint32_t context)
{
    const uint32_t place = NM_U(context)[PLC_PLACE / 4];
    return place ? NM_F(place) + WPT_FRACTION / 4 : &NM_K(NM_ZERO);
}
static __forceinline double CPlayerContext_GetWaypointFraction(uint32_t context)
{
    return *CPlayerContext_WaypointFractionOf(context);
}

/* CPlayerContext_GetTrackOffset (0x000769E0), as the one above: the sideways
 * position. */
static __forceinline double CPlayerContext_GetTrackOffset(uint32_t context)
{
    const uint32_t place = NM_U(context)[PLC_PLACE / 4];
    return place ? NM_F(place)[WPT_OFFSET / 4] : NM_K(NM_ZERO);
}

/* CPlayerContext_GetLapFraction (0x00076A00, thiscall: context): (waypoint +
 * fraction) / waypoints, or -1 with the track position system off. */
static __forceinline double CPlayerContext_GetLapFraction(uint32_t context)
{
    const int32_t waypoint = (int32_t)NM_U(context)[PLC_WAYPOINT / 4];
    double v;
    if (NM_B(context)[PLC_NO_PLACE] || waypoint < 0)
        return NM_K(NM_NEG1);
    v = RECOMP_FP_PC((double)waypoint + *CPlayerContext_WaypointFractionOf(context));
    return RECOMP_FP_PC(v / (double)(int32_t)line_spline(*NM_U(TS_TRACK))[TS_COUNT / 4]);
}

/* CPlayerContext_GetForwardSpeed (0x00077060, thiscall: context):
 * (velocity . forward) / |forward|. The length is SSE, rounded to float; the
 * product and the division are x87. */
static __forceinline double CPlayerContext_GetForwardSpeed(uint32_t context)
{
    const float *v = NM_F(context) + PLC_VELOCITY / 4, *d = NM_F(context) + PLC_FORWARD / 4;
    __m128 x = _mm_setzero_ps(), y = x, z = x;
    float length;
    double s, t;
    NM_L(x, d + 0); x = NM_MUL(x, x);
    NM_L(y, d + 1); y = NM_MUL(y, y);
    NM_L(z, d + 2); z = NM_MUL(z, z);
    x = NM_ADD(x, y);
    x = NM_ADD(x, z);
    NM_ST(&length, _mm_sqrt_ss(x));
    s = RECOMP_FP_PC((double)v[2] * d[2]);
    t = RECOMP_FP_PC((double)v[1] * d[1]);
    s = RECOMP_FP_PC(s + t);
    t = RECOMP_FP_PC((double)v[0] * d[0]);
    s = RECOMP_FP_PC(s + t);
    return RECOMP_FP_PC(s / length);
}

/* The way from waypoint b to waypoint a on a lap of n, the short way round. */
static __forceinline int32_t line_waypoint_steps(int32_t a, int32_t b, int32_t n)
{
    int32_t d = a - b;
    if (d > n / 2)
        d -= n;
    if (d < -(n / 2))
        d += n;
    return d;
}

/* Track_WaypointDifference (0x0023A2F0, thiscall: track; a, fraction_a, b,
 * fraction_b): the signed number of waypoints from b to a, with fraction. */
static __forceinline double Track_WaypointDifference(uint32_t track, int32_t a, const float *fraction_a, int32_t b,
                                                     const float *fraction_b)
{
    const double d = (double)line_waypoint_steps(a, b, (int32_t)line_spline(track)[TS_COUNT / 4]);
    return RECOMP_FP_PC(RECOMP_FP_PC(d + *fraction_a) - *fraction_b);
}

/* TrackSpline_GetTangent (0x00027FB0, thiscall: track; out, index): half the
 * way from the waypoint before to the one after, x y z. */
static __forceinline void TrackSpline_GetTangent(uint32_t track, float *out, int32_t index)
{
    const uint32_t *s = line_spline(track);
    const int32_t n = (int32_t)s[TS_COUNT / 4], before = index ? index - 1 : n - 1, after = line_wrap(index + 1, n);
    const float *px = TS_ARRAY(s, TS_X), *py = TS_ARRAY(s, TS_Y), *pz = TS_ARRAY(s, TS_Z);
    __m128 x = _mm_setzero_ps(), y = x, z = x, half = x;
    NM_L(half, &NM_K(NM_HALF));
    NM_L(x, px + after); x = NM_MUL(NM_SUB(x, NM_M(px + before)), half);
    NM_L(y, py + after); y = NM_MUL(NM_SUB(y, NM_M(py + before)), half);
    NM_L(z, pz + after); z = NM_MUL(NM_SUB(z, NM_M(pz + before)), half);
    NM_ST(out + 0, x);
    NM_ST(out + 1, y);
    NM_ST(out + 2, z);
}

/* A vector of the spline between waypoint index and the next:
 * v[index] * (1 - t) + v[index + 1] * t, from three arrays. */
static __forceinline void line_spline_lerp(const float *ax, const float *ay, const float *az, int32_t n, float *out,
                                           int32_t index, __m128 t)
{
    const int32_t next = line_wrap(index + 1, n);
    __m128 r = _mm_setzero_ps(), x = r, y = r, z = r, u = r;
    NM_L(r, &NM_K(NM_ONE)); r = NM_SUB(r, t);
    NM_L(x, ax + index); x = NM_MUL(x, r);
    NM_L(y, ay + index); y = NM_MUL(y, r);
    NM_L(z, az + index); z = NM_MUL(z, r);
    NM_L(u, ax + next); x = NM_ADD(x, NM_MUL(u, t));
    NM_L(u, ay + next); y = NM_ADD(y, NM_MUL(u, t));
    NM_L(u, az + next); z = NM_ADD(z, NM_MUL(u, t));
    NM_ST(out + 0, x);
    NM_ST(out + 1, y);
    NM_ST(out + 2, z);
}

/* TrackSpline_GetPositionLerp (0x00032190, thiscall: track; out, index, t). */
static __forceinline void TrackSpline_GetPositionLerp(uint32_t track, float *out, int32_t index, __m128 t)
{
    const uint32_t *s = line_spline(track);
    line_spline_lerp(TS_ARRAY(s, TS_X), TS_ARRAY(s, TS_Y), TS_ARRAY(s, TS_Z), (int32_t)s[TS_COUNT / 4], out, index, t);
}

/* TrackSpline_GetSideVectorLerp (0x000322A0, thiscall: track; out, index, t). */
static __forceinline void TrackSpline_GetSideVectorLerp(uint32_t track, float *out, int32_t index, __m128 t)
{
    const uint32_t *s = line_spline(track);
    line_spline_lerp(TS_ARRAY(s, TS_SIDE_X), TS_ARRAY(s, TS_SIDE_Y), TS_ARRAY(s, TS_SIDE_Z), (int32_t)s[TS_COUNT / 4],
                     out, index, t);
}

/* ---- in ai_line.c ------------------------------------------------------- */

/* Track_FindWaypointQuad (0x0023A3C0): the piece of track that holds a point,
 * -1 for none. No floating point state needed, no NaN case. */
int32_t Track_FindWaypointQuad(uint32_t track, const float *point, int32_t start, int32_t count, int exact);

/* Track_GetFractionAndOffsetInQuad (0x0023A930): the title's third argument
 * is never read and is left out. Needs nm_x87_enter() at the root. */
int Track_GetFractionAndOffsetInQuad(uint32_t track, const float *point, int32_t index, float *fraction, float *offset);

/* Quad2D_InverseBilinear (0x0022DC70): points and directions are two floats.
 * fraction is always written, offset only with the result 1. Needs
 * nm_x87_enter() at the root. */
int Quad2D_InverseBilinear(const float *point, const float *p0, const float *side0, const float *p1, const float *side1,
                           float *fraction, float *offset);

/* CLinePrediction_SampleAtTime (0x0022F880): 0 for a time outside the path,
 * and then nothing is written. Callers pass one place for several results:
 * they are written in the order of the arguments. Needs nm_x87_enter(). */
int CLinePrediction_SampleAtTime(uint32_t self, __m128 time, int32_t *waypoint, float *fraction, float *offset,
                                 float *speed, float *dir);

/* CLinePrediction_GetTimeGapToCar (0x0022ECD0): seconds until this car is
 * where the other one is; 1 when the other is ahead (or level). */
int CLinePrediction_GetTimeGapToCar(uint32_t self, uint32_t car, float *seconds);

/* CLinePrediction_PredictCollision (0x00230F90) and ..WithCar (0x00231DB0):
 * the first contact of two paths within the look-ahead time. A result from
 * the cache comes back with distance and time exchanged, as in the title:
 * it stores them in one order and reads them in the other. The title's last
 * argument is never read and is left out. Needs nm_x87_enter() at the root and
 * the guest at 53 bits (the race: 0x023F). */
int CLinePrediction_PredictCollision(uint32_t self, uint32_t other, __m128 lookahead, float *distance, float *time,
                                     int32_t *waypoint, float *offset);
int CLinePrediction_PredictCollisionWithCar(uint32_t self, uint32_t car, __m128 lookahead, float *distance, float *time,
                                            int32_t *waypoint, float *offset);

#endif /* FORZA_NATIVE_AI_LINE_H */
