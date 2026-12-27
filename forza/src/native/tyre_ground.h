/* Tyres on the ground: the contact of each wheel with the track's triangles,
 * the place of the wheels, the plane under the car (tyre_ground.c).
 *
 * Offsets of the structures this family owns, in bytes; other files include
 * this header for them and add a missing field here.
 *   WH_   a wheel of CCarDynamics (four of them at CAR_WHEELS)
 *   TRI_  a triangle of the track with pointers to its corners
 *   POLY_ a triangle of the track that carries its corners with it
 *   VTX_  a corner
 *
 * The typed functions take guest addresses for the title's objects. They want
 * numbers without NaN: the guest entries look for one, and later the root of
 * the native tree does. Those with x87 work want nm_x87_enter() called before,
 * once, by the root. */
#ifndef FORZA_TYRE_GROUND_H
#define FORZA_TYRE_GROUND_H

#include "native_math.h"

/* CCarDynamics, as far as this family reads it */
#define CAR_FRAME         0x004     /* place (three floats), then the rotation */
#define CAR_ROTATION      0x010     /* nine floats, rows: right, up, forward */
#define CAR_UP            0x01C
#define CAR_FORWARD       0x028
#define CAR_VELOCITY      0x034     /* three floats */
#define CAR_RADIUS        0x100     /* of the sphere about the body */
#define CAR_WHEEL_STEER         0x2E4     /* float: the steering's part of a wheel's angle */
#define CAR_WHEELS        0xE84
#define CAR_GROUND_POINT  0x1AE8    /* three floats: the plane under the car */
#define CAR_GROUND_NORMAL 0x1AF4    /* three floats */
#define CAR_GROUND_DIST   0x1B00
#define CAR_SIZE          0x1B04    /* up to the last field used here */
#define BODY_ASLEEP       0x2D0     /* of a loose object: non-zero, it rests */

#define WH_SIZE           0x2D8
#define WH_HEIGHT         0x000     /* of the suspension */
#define WH_STEER          0x00C     /* angle, and the one that lags behind it */
#define WH_STEER_LAG      0x010
#define WH_BUMP           0x024     /* height of the surface's bumps under the tyre */
#define WH_BUMP_STEP      0x028     /* what it changed by */
#define WH_NORMAL         0x06C     /* of the ground, three floats */
#define WH_POINT          0x078     /* place and rotation for WH_STEER */
#define WH_POINT_LAG      0x084     /* ... and for WH_STEER_LAG */
#define WH_ROTATION       0x090
#define WH_ROTATION_LAG   0x0B4
#define WH_CONTACT        0x0D8     /* a POLY_ */
#define WH_DEPTH          0x1DC     /* of the tyre in the ground, 0 or more */
#define WH_ON_GROUND      0x1FC     /* byte */
#define WH_STEERED        0x204     /* non-zero: the wheel turns about a king pin */
#define WH_HUB_DROP       0x20C
#define WH_RADIUS         0x214
#define WH_HEIGHT_MIN     0x23C
#define WH_HEIGHT_BEFORE  0x240
#define WH_DROP_SPEED     0x244     /* the fastest the suspension extends */
#define WH_ARM_X          0x25C
#define WH_ARM_Y          0x260
#define WH_ARM_INNER      0x264
#define WH_ARM_LENGTH     0x268
#define WH_CAMBER_GAIN    0x26C
#define WH_TOE            0x270
#define WH_CAMBER         0x274
#define WH_PIN_AXIS       0x280     /* three floats, in the car's frame */
#define WH_PIN_POINT      0x28C
#define WH_X              0x298     /* where the wheel is fixed to the car */
#define WH_Z              0x2A0

#define TRI_SURFACE       0x01      /* byte: index of the surface type */
#define TRI_CORNERS       0x04      /* three guest addresses */
#define TRI_NORMAL        0x10      /* three floats, of length 1 */
#define POLY_CORNERS      0x1C      /* its own three corners, VTX_SIZE each */
#define POLY_SIZE         0x4C
#define VTX_NORMAL        0x0C      /* packed, signed: x in 11 bits, z in 11, y in the upper 10 */
#define VTX_SIZE          0x10

#define SURF_BUMP_HEIGHT    0x7C
#define SURF_BUMP_FREQUENCY 0x80
#define BUMP_GRID         0x00595530u   /* guest address: 64 x 64 floats */
#define GROUND_SMOOTH     0x00595364u   /* guest address: non-zero, normals are blended over a triangle */

/* ---- what the car's step calls ------------------------------------------ */

/* 0x000E5F50: new contacts of the four tyres with these triangles, and the
 * wheels' places. force: a tyre keeps the triangle it is over at any height. */
void CCarDynamics_IntersectTyres(uint32_t car, uint32_t polys, uint32_t count, int force);
/* 0x000E6050: the four tyres on the planes of the contacts they have. */
void CCarDynamics_KeepTyresOnSurface(uint32_t car);

/* No NaN in the frame and wheels of a car: what the functions here ask for at
 * a guest entry, and a native caller before it calls them. */
int ground_car_ok(uint32_t car);
/* 0x000E5FA0: body, suspension and tyres against these triangles; 1 if the
 * body touched one. The body's part (0x000FEAD0) is a call of guest code. */
uint32_t CCarDynamics_CollideWithWorld(uint32_t car, uint32_t polys, uint32_t count, const float *dt);
/* 0x000E1E80: the plane under the car. */
void CCarDynamics_UpdateGroundPlane(uint32_t car, uint32_t polys, uint32_t count);
/* 0x000E1570: place and rotation of one wheel. */
void CCarDynamics_UpdateWheelTransform(uint32_t car, uint32_t index);

/* CCarDynamics_CountWheelsOnGround (0x000E4520, thiscall). */
static __forceinline uint32_t CCarDynamics_CountWheelsOnGround(uint32_t car)
{
    const uint8_t *w = NM_B(car + CAR_WHEELS + WH_ON_GROUND);
    return (uint32_t)(w[0] != 0) + (w[WH_SIZE] != 0) + (w[2 * WH_SIZE] != 0) + (w[3 * WH_SIZE] != 0);
}

/* CCarDynamics_GetWheelContact (0x000DE8D0, thiscall: wheel): the guest
 * address of the triangle the wheel stands on, 0 in the air. */
static __forceinline uint32_t CCarDynamics_GetWheelContact(uint32_t wheel)
{
    return *NM_B(wheel + WH_ON_GROUND) ? wheel + WH_CONTACT : 0;
}

/* CCarDynamics_GetWheelSurface (0x000DE980, thiscall: wheel): the record of
 * the surface type under the wheel, 0 in the air. */
static __forceinline uint32_t CCarDynamics_GetWheelSurface(uint32_t wheel)
{
    return *NM_B(wheel + WH_ON_GROUND) ? SurfaceType_Get(*NM_B(wheel + WH_CONTACT + TRI_SURFACE)) : 0;
}

/* Body_GetAabb (0x000FAA10, thiscall: body; out): the box about the body's
 * sphere, minimum then maximum. */
static __forceinline void Body_GetAabb(uint32_t body, float *out)
{
    const float *p = NM_F(body + CAR_FRAME), *radius = NM_F(body + CAR_RADIUS);
    __m128 x = _mm_setzero_ps(), y = x, z = x;
    NM_L(x, p + 0); NM_L(y, p + 1); NM_L(z, p + 2);
    NM_ST(out + 0, NM_SUB(x, NM_M(radius)));
    NM_ST(out + 1, NM_SUB(y, NM_M(radius)));
    NM_ST(out + 2, NM_SUB(z, NM_M(radius)));
    NM_ST(out + 3, NM_ADD(x, NM_M(radius)));
    NM_ST(out + 4, NM_ADD(y, NM_M(radius)));
    NM_ST(out + 5, NM_ADD(z, NM_M(radius)));
}

/* ---- kernels ------------------------------------------------------------- */

/* Mat3_Copy (cdecl: out, src): nine floats, as integers. */
static __forceinline void Mat3_Copy(float *out, const float *src)
{
    const uint32_t *s = (const uint32_t *)src;      /* memcpy would be a rep movsd */
    uint32_t *o = (uint32_t *)out;
    o[0] = s[0]; o[1] = s[1]; o[2] = s[2];
    o[3] = s[3]; o[4] = s[4]; o[5] = s[5];
    o[6] = s[6]; o[7] = s[7]; o[8] = s[8];
}

/* TrackPoly_Copy (0x00100FC0, thiscall: out; src): a triangle with its corners
 * put into the copy. A copy onto itself changes nothing once its corners are
 * its own, as they are after any copy. */
static __forceinline void TrackPoly_Copy(uint32_t out, uint32_t src)
{
    uint32_t *o = NM_U(out);
    const uint32_t *s = NM_U(src);
    int i, k;
    if (out == src && s[1] == src + POLY_CORNERS && s[2] == src + POLY_CORNERS + VTX_SIZE
        && s[3] == src + POLY_CORNERS + 2 * VTX_SIZE)
        return;
    ((uint8_t *)o)[0] = ((const uint8_t *)s)[0];
    ((uint8_t *)o)[1] = ((const uint8_t *)s)[1];
    o[4] = s[4];
    o[5] = s[5];
    o[6] = s[6];
    for (i = 0; i < 3; i++) {
        const uint32_t *v = NM_U(s[1 + i]);
        uint32_t *to = o + POLY_CORNERS / 4 + i * (VTX_SIZE / 4);
        for (k = 0; k < 4; k++)
            to[k] = v[k];
        o[1 + i] = out + POLY_CORNERS + i * VTX_SIZE;
    }
}

/* SurfaceType_HasBumps (0x001007F0, thiscall): both the height and the
 * frequency of the bumps are above 1.0e-4. */
static __forceinline int SurfaceType_HasBumps(uint32_t surface)
{
    const float *s = NM_F(surface);
    __m128 least = _mm_setzero_ps(), v = least;
    NM_L(least, &NM_K(0x0048B250));
    NM_L(v, s + SURF_BUMP_HEIGHT / 4);
    if (!_mm_comigt_ss(v, least))
        return 0;
    NM_L(v, s + SURF_BUMP_FREQUENCY / 4);
    return _mm_comigt_ss(v, least);
}

/* SurfaceBump_SampleNoise (0x001005A0, cdecl: point, frequency, height),
 * result on the x87: cubic interpolation both ways in a grid of 64 x 64
 * numbers that repeats; x and z of the point count. */
double SurfaceBump_SampleNoise(const float *point, const float *frequency, const float *height);

/* SurfaceType_GetBumpHeight (0x00100820, thiscall: surface; point). */
static __forceinline double SurfaceType_GetBumpHeight(uint32_t surface, const float *point)
{
    if (!SurfaceType_HasBumps(surface))
        return NM_K(NM_ZERO);
    return SurfaceBump_SampleNoise(point, NM_F(surface + SURF_BUMP_FREQUENCY), NM_F(surface + SURF_BUMP_HEIGHT));
}

#endif /* FORZA_TYRE_GROUND_H */
