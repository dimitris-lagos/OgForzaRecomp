/* The car of the physics as typed C: field offsets, the kernels the car step
 * shares with the other families, and the functions other files may call.
 *
 *   CAR_  the CCarDynamics object (guest address in the lifted code's ecx)
 *   CST_  the integrated state: 37 floats on the stack of a substep
 *   CDV_  its derivatives, in the block ComputeDerivatives fills
 *   CWH_  one of the four wheels inside the car, from CAR_WHEELS on. Only the
 *         fields the car step uses; the rest of the wheel is in the tyre files
 *   CTY_  the thermal and wear parameters of a tyre
 *
 * Include after native_math.h. */
#ifndef FORZA_NATIVE_CAR_H
#define FORZA_NATIVE_CAR_H

/* ---- CCarDynamics ---- */
#define CAR_FRAME            0x004   /* moving frame (FR_): position, rotation, velocities, inertia */
#define CAR_POSITION         0x004
#define CAR_ROTATION         0x010   /* nine floats, rows right, up, forward */
#define CAR_VELOCITY         0x034
#define CAR_ANGULAR          0x040   /* angular velocity */
#define CAR_MOMENTUM         0x04C   /* angular momentum */
#define CAR_WORLD_INERTIA    0x058   /* 3x3 */
#define CAR_WORLD_INV_INERTIA 0x07C  /* 3x3 */
#define CAR_MASS             0x0A0
#define CAR_INV_MASS         0x0A4
#define CAR_STEER            0x2CC   /* rad */
#define CAR_STEER_LAGGED     0x2D0
#define CAR_STEER_MAX        0x2F0
#define CAR_STEER_LAG_RATE   0x2F4   /* the lagged angle follows at most this fast */
#define CAR_ENGINE           0x3D4   /* the engine block, for the torque curve */
#define CAR_ENGINE_SPEED     0x3D4   /* rad/s */
#define CAR_ENGINE_ACCEL     0x3D8
#define CAR_ENGINE_DAMAGE    0x3DC   /* {level, scale} */
#define CAR_ENGINE_DAMAGE_SCALE 0x3E0
#define CAR_NITROUS_ARMED    0x3E4
#define CAR_NITROUS_ON       0x3E8
#define CAR_NITROUS_USED     0x3EC   /* s */
#define CAR_NITROUS_TIME     0x3F0   /* s since it went on */
#define CAR_TURBO_POWER      0x3F4   /* the turbine follows the engine's power */
#define CAR_TURBO_BOOST      0x3F8   /* psi */
#define CAR_TURBO_DUMPED     0x3FC   /* the throttle was closed: no boost */
#define CAR_SUPER_BOOST      0x400   /* psi */
#define CAR_FUEL             0x404
#define CAR_DRY_TIME         0x408   /* s without fuel */
#define CAR_DRY_NEXT         0x40C   /* when the sputter changes next */
#define CAR_DRY_CUT          0x410
#define CAR_ENGINE_TORQUE    0x414
#define CAR_ENGINE_POWER     0x41C
#define CAR_REV_CUT_TIME     0x428
#define CAR_SPUTTER_TIME     0x42C
#define CAR_REV_CUT          0x43C
#define CAR_SPUTTER          0x440
#define CAR_REDLINE          0x448
#define CAR_IDLE_SPEED       0x914
#define CAR_LAUNCH_SPEED0    0x918
#define CAR_LAUNCH_SPEED1    0x91C
#define CAR_REV_LIMIT        0x920
#define CAR_ENGINE_DAMAGE_DEF 0x954  /* {scale at no damage, scale at full damage} */
#define CAR_HAS_NITROUS      0x984
#define CAR_NITROUS_MIN_SPEED 0x988
#define CAR_NITROUS_MAX_SPEED 0x98C
#define CAR_NITROUS_LIMIT    0x998
#define CAR_HAS_TURBO        0x99C
#define CAR_TURBO_LAG        0x9A0
#define CAR_TURBO_POWER0     0x9AC
#define CAR_TURBO_POWER1     0x9B0
#define CAR_TURBO_BOOST0     0x9B4
#define CAR_TURBO_BOOST1     0x9B8
#define CAR_HAS_SUPER        0x9BC
#define CAR_SUPER_CLOSED     0x9C8
#define CAR_SUPER_BOOST0     0x9CC
#define CAR_SUPER_BOOST1     0x9D0
#define CAR_FUEL_RATE0       0x9E0
#define CAR_FUEL_RATE1       0x9E4
#define CAR_CLUTCH           0x9EC   /* 0 engaged .. 1 open */
#define CAR_CLUTCH_SLIPS     0x9F0   /* 0 locked, 1 or 2 slipping */
#define CAR_CLUTCH_MAX       0x9F4
#define CAR_GEAR             0x9F8   /* 0 reverse */
#define CAR_GEAR_NEXT        0x9FC
#define CAR_DRIVE_SPEED      0xA00
#define CAR_AUTO_LAUNCH      0xA0C   /* 1: the gearbox picks the gear by itself */
#define CAR_GEARS            0xA10   /* count, reverse included */
#define CAR_GEAR_TABLE       0xA14   /* 12 bytes a gear: ratio, -, shift-up speed */
#define CAR_FINAL_FRONT      0xA7C
#define CAR_FINAL_REAR       0xA90
#define CAR_FINAL            0xAB8
#define CAR_DRIVE_TIMER      0xAC0
#define CAR_CLUTCH_DIFF      0xAC4   /* engine speed minus gearbox speed */
#define CAR_SHIFT_SCALE      0xACC
#define CAR_DRIVE_TYPE       0xAD8   /* 2: all wheels */
#define CAR_DRIVEN           0xADC   /* guest addresses of the driven wheels: 2 or 4 */
#define CAR_SHIFT_TIME       0xAF8
#define CAR_ACCEL            0xC00
#define CAR_MATCH_THROTTLE   0xC10
#define CAR_THROTTLE_INPUT   0xC14
#define CAR_SIMPLIFIED       0xC20
#define CAR_ORTHO_TIME       0xC24
#define CAR_RING             0xC2C   /* byte 0..3: the slot of this substep in the averages */
#define CAR_ODOMETER_ON      0xC2D
#define CAR_SHIFTING         0xC2E
#define CAR_ODOMETER         0xC30   /* double, m */
#define CAR_ODOMETER_TIME    0xC38   /* double, s */
#define CAR_C40              0xC40   /* bytes C40, C42, C43: anything that keeps the car from standing */
#define CAR_C42              0xC42
#define CAR_C43              0xC43
#define CAR_SINCE_LAUNCH     0xC48
#define CAR_STAND_TIME       0xC4C
#define CAR_C58              0xC58
#define CAR_ACCEL_FRICTION   0xC60
#define CAR_FIXED_FRICTION   0xCA0   /* not 0: tyre friction without temperature, pressure, wear, camber */
#define CAR_DAMAGE_MODE      0xCDC
#define CAR_WEAR_MODE        0xCE0   /* 0 no wear and no fuel use, 1 both */
#define CAR_NO_RANDOM        0xCE4   /* not 0: no wind gusts, no unsteady slides */
#define CAR_STATE_PTR        0xCE8   /* guest address of the substep's CST_ block, else 0 */
#define CAR_GUST             0xD5C   /* s left; length; force x3; offset x3 at +0x20 */
#define CAR_GUST_LENGTH      0xD60
#define CAR_GUST_FORCE       0xD64
#define CAR_GUST_NOW         0xD70
#define CAR_GUST_POINT       0xD7C
#define CAR_GRAVITY          0xDA4
#define CAR_THROTTLE         0xE78   /* byte */
#define CAR_BRAKE            0xE79   /* byte */
#define CAR_HANDBRAKE        0xE7A   /* byte */
#define CAR_INPUT            0xE7B   /* bits: 1 handbrake, 2 nitrous, 4 gear up, 8 gear down, 0x10 .. */
#define CAR_DRIVE_STATE      0xE80   /* CDS_ */
#define CAR_WHEELS           0xE84
#define CAR_ACCEL_CURVE      0x1128  /* in wheel 0 (its CWH_TYRE): the front tyre's data */
#define CAR_RANDOM           0x1AE0
#define CAR_OWNER            0x1AE4  /* guest address of the CCar, or 0 */

enum { CDS_IDLE, CDS_LAUNCH, CDS_ENGAGED, CDS_CLUTCH_IN, CDS_SHIFTING, CDS_REV_MATCH, CDS_CLUTCH_OUT, CDS_HANDBRAKE, CDS_LOCKED };

/* the owning CCar */
#define CCAR_DRIVER          0x3260  /* guest address, or 0 */
#define CCAR_REMOTE          0x31E0
#define CDRV_KIND            0x14
#define CDRV_MODE            0x1F4

/* ---- wheel ---- */
#define CWH_SIZE             0x2D8
#define CWH_HEIGHT           0x000   /* suspension height */
#define CWH_ANGLE            0x004   /* spin angle */
#define CWH_SPEED            0x008   /* rad/s */
#define CWH_STEER            0x00C
#define CWH_STEER_LAGGED     0x010
#define CWH_BRAKE_TORQUE     0x018
#define CWH_SLIP_SMOOTH      0x01C
#define CWH_BRAKE_HEAT       0x020
#define CWH_TEMP             0x02C   /* three tread zones, degrees F */
#define CWH_TEMP_CORE        0x038
#define CWH_PRESSURE         0x03C   /* psi */
#define CWH_WEAR             0x040
#define CWH_FRICTION_LAT     0x048
#define CWH_FRICTION_LONG    0x04C
#define CWH_LINE_FRICTION    0x054
#define CWH_BRAKE            0x058
#define CWH_SLIDE_LEVEL      0x05C
#define CWH_SLIDE_SCALE      0x060
#define CWH_SLIDE_TIME       0x064
#define CWH_SLIDE_PERIOD     0x068
#define CWH_UP               0x06C   /* unit vector */
#define CWH_POINT            0x078   /* world position */
#define CWH_NORMAL           0x090   /* unit vector */
#define CWH_SURFACE          0x0D9   /* byte: surface type of the contact */
#define CWH_FORCES           0x138
#define CWH_LONG_SLIP_MEAN   0x174
#define CWH_CAMBER           0x18C
#define CWH_SLIP             0x1A4   /* mean slip */
#define CWH_LONG_SLIP_LAST   0x1B8
#define CWH_LONG_SLIP_RATE   0x1BC
#define CWH_LOAD             0x1C0
#define CWH_LOAD_AERO        0x1C4
#define CWH_SLIDE_LONG       0x1C8
#define CWH_SLIDE_LAT        0x1D0
#define CWH_ON_GROUND        0x1FC
#define CWH_STEERS           0x204
#define CWH_RADIUS           0x20C
#define CWH_HEIGHT_MIN       0x23C
#define CWH_HEIGHT_MAX       0x240
#define CWH_HEAT_RATE        0x24C
#define CWH_COLD_TEMP        0x254
#define CWH_COLD_PRESSURE    0x258
#define CWH_FRICTION         0x278
#define CWH_SIDE             0x298   /* offset to the side, + right */
#define CWH_ALONG            0x2A0   /* offset along the car */
#define CWH_TYRE             0x2A4   /* guest address of the tyre data */

/* ---- tyre data: tables (FT_) and thermal parameters ---- */
#define CTY_CURVE            0x018   /* friction curve (TFC_) */
#define CTY_BY_TEMP          0x6E0
#define CTY_WEAR_BY_TEMP     0x748
#define CTY_BY_PRESSURE      0x7B0
#define CTY_WEAR_BY_PRESSURE 0x818
#define CTY_LAT_BY_CAMBER    0x880
#define CTY_LONG_BY_CAMBER   0x8E8
#define CTY_BY_WEAR          0x950
#define CTY_BY_SPEED         0x9B8
#define CTY_COOL             0xA34
#define CTY_COOL_HOT         0xA38
#define CTY_HOT              0xA3C
#define CTY_COOL_SPEED       0xA40
#define CTY_HEAT_ROLL        0xA44
#define CTY_HEAT_SLIDE       0xA48
#define CTY_WEAR_RATE        0xA4C
#define CTY_HEAT_BY_SLIDE    0xA50
#define CTY_HEAT_BY_LOAD     0xA54
#define CTY_SLIP0            0xA58
#define CTY_SHARE0           0xA5C
#define CTY_SLIP1            0xA60
#define CTY_SHARE1           0xA64
#define CTY_SLIP2            0xA68
#define CTY_SHARE2           0xA6C
#define CTY_PRESSURE_RATE    0xA70
#define CTY_CORE_HEAT        0xA74
#define CTY_CORE_COOL        0xA78
#define CTY_CORE_HOT         0xA7C
#define CTY_CORE_COOL_HOT    0xA80
#define CTY_CORE_SLIP0       0xA84
#define CTY_CORE_SHARE0      0xA88
#define CTY_CORE_SLIP1       0xA8C
#define CTY_CORE_SHARE1      0xA90
#define CTY_CORE_FLOW        0xA94
#define CTY_CORE_FLOW_MAX    0xA98
#define CTY_CAMBER_FULL      0xA9C
#define CTY_CAMBER_SHARE     0xAA0

/* ---- integrated state and derivatives ---- */
#define CST_POSITION         0x00
#define CST_ROTATION         0x0C
#define CST_VELOCITY         0x30
#define CST_MOMENTUM         0x3C
#define CST_ANGULAR          0x48
#define CST_STEER            0x54
#define CST_STEER_LAGGED     0x58
#define CST_ENGINE_SPEED     0x5C
#define CST_CLUTCH           0x60
#define CST_WHEELS           0x64    /* 12 bytes a wheel: height, speed, angle */
#define CST_SIZE             0x94
#define CDV_FORCE            0x00
#define CDV_TORQUE           0x0C
#define CDV_ENGINE_ACCEL     0x18
#define CDV_STEER_RATE       0x1C
#define CDV_CLUTCH_RATE      0x20
#define CDV_WHEELS           0x24    /* 0x34 bytes a wheel: height rate, spin acceleration, 11 results */
#define CDV_WHEEL_SIZE       0x34
#define CDV_SIZE             0xF4

/* ---- kernels ------------------------------------------------------------ */

/* Random_NextFloat (0x0007A130, thiscall: generator), result on the x87: the
 * title's rand, 15 bits as 0..1. */
static __forceinline double Random_NextFloat(uint32_t *state)
{
    const uint32_t s = *state * 0x41C64E6Du + 0x3039u;
    *state = s;
    return RECOMP_FP_PC((double)(int32_t)((s >> 16) & 0x7FFFu) * NM_K(0x0048B36Cu));
}

/* Random_NextInRange (0x0007A160, thiscall: generator; lo, hi), result on the
 * x87: a random value between two. The share is rounded to float first. */
static __forceinline double Random_NextInRange(uint32_t *state, double lo, double hi)
{
    const float share = (float)Random_NextFloat(state);
    return Float_Lerp(lo, hi, share);
}

/* Angle_Wrap (0x000F54D0, cdecl: angle in place) for a value in a register:
 * whole turns added or taken away until it lies in [-pi, pi]. */
static __forceinline __m128 Angle_Wrap(__m128 a)
{
    __m128 turn = _mm_setzero_ps(), end = turn;
    if (_mm_comigt_ss(a, NM_M(&NM_K(0x00489B70u)))) {
        NM_L(turn, &NM_K(0x00489B6Cu));
        NM_L(end, &NM_K(0x00489B70u));
        do
            a = NM_SUB(a, turn);
        while (_mm_comigt_ss(a, end));
    }
    NM_L(end, &NM_K(0x0048C300u));          /* the first operand of its comiss: a register */
    if (_mm_comigt_ss(end, a)) {
        NM_L(turn, &NM_K(0x00489B6Cu));
        do
            a = NM_ADD(a, turn);
        while (_mm_comigt_ss(end, a));
    }
    return a;
}

/* Vec3_MulMat3 (0x000F6030, cdecl: out, m, v): out = v * m (row vector), each
 * sum in the title's order. v is read before out is written: out may be v.
 * v goes through the merging load: the callers have just stored it. */
static __forceinline void car_mul_mat3(float *out, const float *m, const float *v)
{
    __m128 a = _mm_setzero_ps(), b = a, c = a, t = a;
    const __m128 v0 = NM_LD(v + 0), v1 = NM_LD(v + 1), v2 = NM_LD(v + 2);
    NM_L(a, m + 6); a = NM_MUL(a, v2);
    NM_L(t, m + 3); t = NM_MUL(t, v1); a = NM_ADD(a, t);
    NM_L(t, m + 0); t = NM_MUL(t, v0); a = NM_ADD(a, t);
    NM_L(b, m + 7); b = NM_MUL(b, v2);
    NM_L(t, m + 1); t = NM_MUL(t, v0); b = NM_ADD(b, t);
    NM_L(t, m + 4); t = NM_MUL(t, v1); b = NM_ADD(b, t);
    c = NM_MUL(v2, NM_M(m + 8));                   /* m[9] may lie outside: not movlps */
    NM_L(t, m + 2); t = NM_MUL(t, v0); c = NM_ADD(c, t);
    NM_L(t, m + 5); t = NM_MUL(t, v1); c = NM_ADD(c, t);
    NM_ST(out + 0, a);
    NM_ST(out + 1, b);
    NM_ST(out + 2, c);
}

/* Mat3_FromRotationVector (0x000F63E0, cdecl: out, v): the rotation by |v|
 * about v; no rotation when |v|^2 is under 1e-12. The title takes the root on
 * the x87 and stores it as a float at once: sqrtss of the same float gives the
 * same bits, whatever the precision (one operation, 53 >= 2 * 24 + 2 bits). */
static __forceinline void Mat3_FromRotationVector(NmRot *out, __m128 v0, __m128 v1, __m128 v2)
{
    __m128 one = _mm_setzero_ps(), len2, len, inv;
    float square, angle, axis[4];
    len2 = NM_ADD(NM_ADD(NM_MUL(v0, v0), NM_MUL(v1, v1)), NM_MUL(v2, v2));
    NM_ST(&square, len2);
    NM_L(one, &NM_K(NM_ONE));
    if (*(const double *)XBOX_PTR(0x0049BB48u) > (double)square) {
        const __m128 zero = _mm_setzero_ps();
        int i;
        for (i = 0; i < 9; i++)
            NM_SLOT_ST(out->m[i], zero);
        NM_SLOT_ST(out->m[0], one);
        NM_SLOT_ST(out->m[4], one);
        NM_SLOT_ST(out->m[8], one);
        return;
    }
    len = _mm_sqrt_ss(len2);
    NM_ST(&angle, len);
    inv = NM_DIV(one, len);
    NM_ST(axis + 0, NM_MUL(v0, inv));
    NM_ST(axis + 1, NM_MUL(v1, inv));
    NM_ST(axis + 2, NM_MUL(v2, inv));
    axis[3] = 0.0f;
    Mat3_FromAxisAngle(out, axis, angle);
}

/* One row of a product into memory and into slots for the next product. */
#define CAR_MAT3_ROW(out, src, rot, kept) do {                      \
    NM_MAT3_ROW(out, src, rot);                                     \
    NM_SLOT_ST((kept)[0], nm_a);                                    \
    NM_SLOT_ST((kept)[1], nm_b);                                    \
    NM_SLOT_ST((kept)[2], nm_c);                                    \
} while (0)

/* Mat3_RotateByVectorTo (0x000F66B0, cdecl: out, src, v): out = src *
 * rotation(v). out may be src. The result also goes into `kept`: who needs it
 * next loads 8 bytes, which do not forward from out's 4-byte stores. */
static __forceinline void Mat3_RotateByVectorTo(float *out, NmRot *kept, const float *src, __m128 v0, __m128 v1, __m128 v2)
{
    NmRot rot;
    NM_MAT3_VARS;
    Mat3_FromRotationVector(&rot, v0, v1, v2);
    CAR_MAT3_ROW(out + 0, src + 0, &rot, kept->m + 0);
    CAR_MAT3_ROW(out + 3, src + 3, &rot, kept->m + 3);
    CAR_MAT3_ROW(out + 6, src + 6, &rot, kept->m + 6);
}

/* Nine floats into slots. */
static __forceinline void car_keep_rotation(NmRot *kept, const float *m)
{
    int i;
    for (i = 0; i < 9; i++)
        NM_SLOT_ST(kept->m[i], NM_LD(m + i));
}

/* Column k of the rotation times one row of the body tensor:
 * (r[6+k] * b2 + r[3+k] * b1) + r[k] * b0. */
#define CAR_INERTIA_SUM(acc, tmp, r, k, b0, b1, b2)                 \
    NM_SLOT_L(acc, (r)[6 + (k)]); acc = NM_MUL(acc, b2);            \
    NM_SLOT_L(tmp, (r)[3 + (k)]); tmp = NM_MUL(tmp, b1); acc = NM_ADD(acc, tmp); \
    NM_SLOT_L(tmp, (r)[0 + (k)]); tmp = NM_MUL(tmp, b0); acc = NM_ADD(acc, tmp)

/* The six different sums of out; COLUMN(k) sets s0, s1, s2 for a column. */
#define CAR_INERTIA_ROWS(out, r, COLUMN) do {                                       \
    COLUMN(0);                                                                      \
    CAR_INERTIA_SUM(a, t, r, 0, s0, s1, s2); NM_ST((out) + 0, a);                   \
    CAR_INERTIA_SUM(a, t, r, 1, s0, s1, s2); NM_ST((out) + 1, a); NM_ST((out) + 3, a); \
    CAR_INERTIA_SUM(a, t, r, 2, s0, s1, s2); NM_ST((out) + 2, a); NM_ST((out) + 6, a); \
    COLUMN(1);                                                                      \
    CAR_INERTIA_SUM(a, t, r, 1, s0, s1, s2); NM_ST((out) + 4, a);                   \
    CAR_INERTIA_SUM(a, t, r, 2, s0, s1, s2); NM_ST((out) + 5, a); NM_ST((out) + 7, a); \
    COLUMN(2);                                                                      \
    CAR_INERTIA_SUM(a, t, r, 2, s0, s1, s2); NM_ST((out) + 8, a);                   \
} while (0)

/* Frame_RotateInertia (0x000F9900, thiscall: frame; out, body): the symmetric
 * body tensor b turned into the world, out = R^T b R for rotation rows R (r).
 * Each sum in the title's order. */
static __inline void car_rotate_inertia(float *out, const NmSlot *r, const float *b)
{
    __m128 s0 = _mm_setzero_ps(), s1 = s0, s2 = s0, a = s0, t = s0;
#define CAR_COLUMN(k)                                                               \
    CAR_INERTIA_SUM(s0, t, r, k, NM_LD(b + 0), NM_LD(b + 1), NM_LD(b + 2));         \
    CAR_INERTIA_SUM(s1, t, r, k, NM_LD(b + 1), NM_LD(b + 4), NM_LD(b + 5));         \
    CAR_INERTIA_SUM(s2, t, r, k, NM_LD(b + 2), NM_LD(b + 5), NM_LD(b + 8))
    CAR_INERTIA_ROWS(out, r, CAR_COLUMN);
#undef CAR_COLUMN
}

/* The same for a tensor with b[1] = b[2] = b[5] = 0 (a body whose axes are its
 * principal axes) and no element of r near 0: the products left out are zeros,
 * and a zero added to a product that is not one changes no bit. */
static __inline void car_rotate_inertia_diagonal(float *out, const NmSlot *r, const float *b)
{
    __m128 s0 = _mm_setzero_ps(), s1 = s0, s2 = s0, a = s0, t = s0, b0 = s0, b1 = s0, b2 = s0;
    NM_L(b0, b + 0);
    NM_L(b1, b + 4);
    NM_L(b2, b + 8);
#define CAR_COLUMN(k)                                \
    NM_SLOT_L(s0, r[0 + (k)]); s0 = NM_MUL(s0, b0);  \
    NM_SLOT_L(s1, r[3 + (k)]); s1 = NM_MUL(s1, b1);  \
    NM_SLOT_L(s2, r[6 + (k)]); s2 = NM_MUL(s2, b2)
    CAR_INERTIA_ROWS(out, r, CAR_COLUMN);
#undef CAR_COLUMN
}

/* Frame_UpdateWorldInertia (0x000F9BB0, thiscall: frame): the inertia tensor
 * and its inverse in world axes, from the body tensors and the rotation, which
 * the caller also has in slots. */
static __forceinline void Frame_UpdateWorldInertia(float *frame, const NmRot *rotation)
{
    const uint32_t *r = (const uint32_t *)frame + 0x0C / 4;
    const uint32_t *b = (const uint32_t *)frame + 0xA4 / 4;
    int i, plain = !(b[1] | b[2] | b[5] | b[9 + 1] | b[9 + 2] | b[9 + 5]);
    for (i = 0; plain && i < 9; i++)
        plain = (r[i] & 0x7F800000u) > 0x20000000u;     /* |r| >= 2^-62: no product is 0 or denormal */
    if (plain) {
        car_rotate_inertia_diagonal(frame + 0x54 / 4, rotation->m, frame + 0xA4 / 4);
        car_rotate_inertia_diagonal(frame + 0x78 / 4, rotation->m, frame + 0xC8 / 4);
    } else {
        car_rotate_inertia(frame + 0x54 / 4, rotation->m, frame + 0xA4 / 4);
        car_rotate_inertia(frame + 0x78 / 4, rotation->m, frame + 0xC8 / 4);
    }
}

/* XGVec3Normalize (0x0026DCE6, stdcall: out, v), in place: a vector whose
 * squared length is within 1e-5 of 1 stays as it is, one under 1e-10 becomes 0. */
static __inline void car_normalize(float *v)
{
    const __m128 x = NM_LD(v + 0), y = NM_LD(v + 1), z = NM_LD(v + 2);
    const __m128 len2 = NM_ADD(NM_ADD(NM_MUL(x, x), NM_MUL(y, y)), NM_MUL(z, z));
    float square;
    double d;
    NM_ST(&square, len2);
    d = RECOMP_FP_PC((double)square - 1.0);
    if (d >= NM_K(0x004CEAC0u) && d <= NM_K(0x0048BCF8u))
        return;
    if (square > NM_K(0x004CEAD0u)) {
        const __m128 inv = NM_DIV(NM_LD(&NM_K(NM_ONE)), _mm_sqrt_ss(len2));
        NM_ST(v + 0, NM_MUL(x, inv));
        NM_ST(v + 1, NM_MUL(y, inv));
        NM_ST(v + 2, NM_MUL(z, inv));
        return;
    }
    v[0] = v[1] = v[2] = 0.0f;
}

/* a * b - c * d for floats in memory */
static __forceinline __m128 car_cross_term(const float *a, const float *b, const float *c, const float *d)
{
    return NM_SUB(NM_MUL(NM_LD(a), NM_LD(b)), NM_MUL(NM_LD(c), NM_LD(d)));
}

/* Mat3_Orthonormalize (0x000F72C0, cdecl: m in place): the first row
 * normalised, the third the normalised cross of the first two, the second the
 * cross of third and first. */
static __inline void Mat3_Orthonormalize(float *m)
{
    float r[3];
    __m128 a, b, c;
    car_normalize(m);
    NM_ST(r + 0, car_cross_term(m + 1, m + 5, m + 2, m + 4));
    NM_ST(r + 1, car_cross_term(m + 3, m + 2, m + 5, m + 0));
    NM_ST(r + 2, car_cross_term(m + 0, m + 4, m + 3, m + 1));
    car_normalize(r);
    memcpy(m + 6, r, sizeof r);
    a = car_cross_term(m + 7, m + 2, m + 1, m + 8);
    b = car_cross_term(m + 8, m + 0, m + 6, m + 2);
    c = car_cross_term(m + 6, m + 1, m + 7, m + 0);
    NM_ST(m + 3, a);
    NM_ST(m + 4, b);
    NM_ST(m + 5, c);
}

/* For callers outside car.c. The caller has set the x87 (nm_x87_enter) and
 * asked what the guest entry nat_000E9590 asks (car_go_lifted): the typed form
 * has no way back to the lifted code. g_esp must be the guest's stack pointer:
 * what the step still calls through the guest uses the stack below it. */
void Car_StepPhysics(uint32_t car, float dt, float factor);

#endif /* FORZA_NATIVE_CAR_H */
