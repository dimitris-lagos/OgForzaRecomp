/* Tyre grip, suspension and body forces of one car: what one evaluation of
 * the physics step adds up. Offsets of the two structures as this family uses
 * them, three kernels, and the typed roots other families call.
 *
 * Include after native_math.h. */
#ifndef FORZA_TYRE_FORCE_H
#define FORZA_TYRE_FORCE_H

/* ---- the car (CCarDynamics), offsets in bytes ---------------------------- */

#define CF_FRAME            0x04    /* its frame of reference, FR_ offsets */
#define CF_POSITION         0x04    /* three floats */
#define CF_RIGHT            0x10    /* the orientation: three rows of three */
#define CF_UP               0x1C
#define CF_FORWARD          0x28
#define CF_VELOCITY         0x34
#define CF_ANGULAR          0x40
#define CF_MASS             0xA0
#define CF_INV_MASS         0xA4
#define CF_DRIFT_ANGLE      0x2CC
#define CF_DRIVEN_WHEELS    0xAD8   /* 2: all four */
#define CF_DRIVEN_A         0xADC   /* guest addresses of the driven wheels */
#define CF_DRIVEN_B         0xAE0
#define CF_SWAY_BAR_FRONT   0xB58   /* TF_BAR_ offsets */
#define CF_SWAY_BAR_REAR    0xB68
#define CF_FULL_DAMPING     0xC20   /* int, 0: the wheels' own damping scale counts */
#define CF_YAW_TORQUE       0xC28
#define CF_ACCEL_SCALE      0xC60
#define CF_ABS              0xC68
#define CF_LOAD_SPLIT       0xCB0   /* the front axle's share */
#define CF_BRAKE_SCALE      0xCB4
#define CF_YAW_GAIN_WITH    0xCB8   /* tyre torque that turns the car further */
#define CF_YAW_GAIN_AGAINST 0xCBC
#define CF_YAW_LIMIT_WITH   0xCC0
#define CF_YAW_LIMIT_AGAINST 0xCC4
#define CF_SLIDE_GRIP       0xCC8   /* rear side grip: factor while the slip is small */
#define CF_SLIDE_SLIP_LO    0xCCC
#define CF_SLIDE_SLIP_HI    0xCD0
#define CF_SLIDE_ANGLE_LO   0xCD4
#define CF_SLIDE_ANGLE_HI   0xCD8
#define CF_LIMIT_SPIN       0xCE4
#define CF_SPIN_STATE       0xCE8   /* guest address of the step's state, or 0 */
#define CF_AIR_FRONT        0xD20   /* air each part meets (draft, damage) */
#define CF_AIR_BODY         0xD24
#define CF_AIR_REAR         0xD28
#define CF_AIR_LIFT_FRONT   0xD2C
#define CF_AIR_LIFT_REAR    0xD30
#define CF_DRAFT_BODY       0xD40
#define CF_DRAFT_FRONT      0xD48
#define CF_DRAFT_REAR       0xD50
#define CF_NO_REAR_WING     0xD54   /* int */
#define CF_NO_FRONT_WING    0xD58   /* int */
#define CF_PUSH_FORCE       0xD70   /* an outside force in body axes, and where it acts */
#define CF_PUSH_POINT       0xD7C
#define CF_DRAG_FORWARD     0xD88
#define CF_DRAG_UP          0xD8C
#define CF_DRAG_SIDE_FRONT  0xD90
#define CF_DRAG_SIDE_REAR   0xD94
#define CF_LIFT_FRONT       0xD98
#define CF_LIFT_REAR        0xD9C
#define CF_LIFT_COS         0xDA0   /* no lift where the air comes from further aside */
#define CF_FRONT_WING       0xDA8   /* TF_WING_ offsets */
#define CF_REAR_WING        0xDC8
#define CF_AIRBORNE_CHECK   0xE6C   /* byte */
#define CF_AIRBORNE_LO      0xE70   /* spring force over weight */
#define CF_AIRBORNE_HI      0xE74
#define CF_THROTTLE         0xE78   /* the controls: bytes */
#define CF_BRAKE            0xE79
#define CF_STEER            0xE7A   /* signed */
#define CF_BUTTONS          0xE7B   /* bit 0: hand brake */
#define CF_GEAR             0xE80
#define CF_WHEELS           0xE84   /* four, TF_SIZE apart */
#define CF_SIZE             0x19E4  /* as far as this family reads */

/* a wing: its place in body axes, then its coefficients */
#define TF_WING_ARM         0x00
#define TF_WING_DRAG        0x0C
#define TF_WING_SIDE        0x10
#define TF_WING_LIFT        0x14
#define TF_WING_COS         0x18
#define TF_WING_SHARE       0x1C

/* a sway bar */
#define TF_BAR_WHEEL_A      0x00    /* guest address */
#define TF_BAR_WHEEL_B      0x04
#define TF_BAR_STIFFNESS    0x08
#define TF_BAR_DAMPER       0x0C

/* ---- a wheel ------------------------------------------------------------- */

#define TF_SIZE             0x2D8
#define TF_TRAVEL           0x00
#define TF_SPIN             0x08
#define TF_GRIP             0x44
#define TF_GRIP_LAT         0x48
#define TF_GRIP_LONG        0x4C
#define TF_GRIP_PEDAL       0x50    /* the brake's or the engine's friction scale */
#define TF_GRIP_WEAR        0x54
#define TF_LOAD_SCALE       0x60
#define TF_NORMAL           0x6C    /* of the ground */
#define TF_HUB              0x78
#define TF_AXLE             0x90
#define TF_STRUT            0x9C
#define TF_SURFACE          0xD9    /* byte: surface type */
#define TF_DAMPING_SCALE    0x130
#define TF_HAS_FORCES       0x134   /* byte */
#define TF_LIMIT_LONG       0x138   /* the largest force the tyre can give */
#define TF_LIMIT_LAT        0x13C
#define TF_FORCE_LONG       0x140
#define TF_FORCE_LAT        0x158
#define TF_SLIP_LONG        0x170
#define TF_SLIP_LAT         0x188
#define TF_SLIP_LENGTH      0x1A0
#define TF_LOAD             0x1C0
#define TF_LOAD_AIR         0x1C4
#define TF_SPEED_LAT        0x1C8
#define TF_SPEED_LONG       0x1CC
#define TF_SPEED_SLIP       0x1D0
#define TF_BAR_FORCE        0x1D4
#define TF_BAR_DAMPING      0x1D8
#define TF_BUMP             0x1DC
#define TF_SPRING_FORCE     0x1E0
#define TF_DIR_LAT          0x1E4
#define TF_DIR_LONG         0x1F0
#define TF_CONTACT          0x1FC   /* byte */
#define TF_INDEX            0x200   /* 0, 1 front, 2, 3 rear */
#define TF_RADIUS           0x20C
#define TF_SPIN_SHARE       0x210
#define TF_SPRING           0x218
#define TF_DAMPER_IN        0x21C
#define TF_DAMPING_MAX      0x220
#define TF_DAMPER_OUT       0x224
#define TF_DAMPING_MIN      0x228   /* the bound is 0 minus this */
#define TF_DAMPER_IN_TILTED 0x22C
#define TF_BUMP_SPRING      0x230
#define TF_BUMP_DAMPER      0x234
#define TF_TRAVEL_REST      0x238
#define TF_TYRE             0x2A4   /* guest address of the tyre's data */

/* ---- a tyre's data ------------------------------------------------------- */

#define TF_TYRE_LATERAL     0x00
#define TF_TYRE_BRAKE       0x04
#define TF_TYRE_CURVE_LAT   0x18    /* TF_CURVE_ offsets */
#define TF_TYRE_CURVE_LONG  0x378
#define TF_TYRE_TEST_FORCE  0x6D8   /* used while the global test flag is on */
#define TF_TYRE_TEST_SLIP   0x6DC

/* friction over load and slip: rows at even loads, columns at even slips */
#define TF_CURVE_LOAD       0x00    /* first load; +0x0C last, +0x10 step, +0x14 1 / step, +0x18 rows */
#define TF_CURVE_SLIP       0x1C    /* first slip; +0x04 last, +0x08 step, +0x0C 1 / step, +0x10 columns */
#define TF_CURVE_ROW        0x30    /* the first row: slip at the peak, friction there, 100 values */
#define TF_CURVE_ROW_SIZE   0x198

/* ---- kernels ------------------------------------------------------------- */

/* Vec3_GetLengthSquared (0x00018A70, cdecl: v): (x * x + y * y) + z * z. The
 * original squares three lanes at once; the lanes are these operations. */
static __forceinline __m128 Vec3_GetLengthSquared(const float *v)
{
    __m128 x = _mm_setzero_ps(), y = x, z = x;
    NM_L(x, v + 0); x = NM_MUL(x, x);
    NM_L(y, v + 1); y = NM_MUL(y, y);
    NM_L(z, v + 2); z = NM_MUL(z, z);
    return NM_ADD(NM_ADD(x, y), z);
}

/* Frame_RotateVector (0x000F9BE0, thiscall: frame; out, v): a vector from body
 * axes to the world's. Each component adds its products in an order of its
 * own, as in the original. Everything is read before out is written. v is
 * loaded with movlps: not for one that was stored a moment ago. */
static __forceinline void Frame_RotateVector(const float *frame, float *out, const float *v)
{
    const float *m = frame + 0x0C / 4;
    __m128 a = _mm_setzero_ps(), b = a, c = a, t = a;
    NM_L(a, v + 2); a = NM_MUL(a, NM_M(m + 6));
    NM_L(t, v + 1); t = NM_MUL(t, NM_M(m + 3)); a = NM_ADD(a, t);
    NM_L(t, v + 0); t = NM_MUL(t, NM_M(m + 0)); a = NM_ADD(a, t);
    NM_L(b, v + 2); b = NM_MUL(b, NM_M(m + 7));
    NM_L(t, v + 0); t = NM_MUL(t, NM_M(m + 1)); b = NM_ADD(b, t);
    NM_L(t, v + 1); t = NM_MUL(t, NM_M(m + 4)); b = NM_ADD(b, t);
    NM_L(c, v + 2); c = NM_MUL(c, NM_M(m + 8));
    NM_L(t, v + 0); t = NM_MUL(t, NM_M(m + 2)); c = NM_ADD(c, t);
    NM_L(t, v + 1); t = NM_MUL(t, NM_M(m + 5)); c = NM_ADD(c, t);
    NM_ST(out + 0, a);
    NM_ST(out + 1, b);
    NM_ST(out + 2, c);
}

/* Frame_InverseTransformPoint (0x000F9D40, thiscall: frame; out, p): a point of
 * the world in body axes, (p - position) times each row. out may be p. */
static __forceinline void Frame_InverseTransformPoint(const float *frame, float *out, const float *p)
{
    const float *m = frame + 0x0C / 4;
    __m128 x = _mm_setzero_ps(), y = x, z = x, a = x, t = x;
    float r[3];
    NM_L(x, p + 0); x = NM_SUB(x, NM_M(frame + 0));
    NM_L(y, p + 1); y = NM_SUB(y, NM_M(frame + 1));
    NM_L(z, p + 2); z = NM_SUB(z, NM_M(frame + 2));
    NM_L(a, m + 1); a = NM_MUL(a, y);
    NM_L(t, m + 2); t = NM_MUL(t, z); a = NM_ADD(a, t);
    NM_L(t, m + 0); t = NM_MUL(t, x); a = NM_ADD(a, t); NM_ST(r + 0, a);
    NM_L(a, m + 4); a = NM_MUL(a, y);
    NM_L(t, m + 3); t = NM_MUL(t, x); a = NM_ADD(a, t);
    NM_L(t, m + 5); t = NM_MUL(t, z); a = NM_ADD(a, t); NM_ST(r + 1, a);
    NM_L(a, m + 7); a = NM_MUL(a, y);
    NM_L(t, m + 6); t = NM_MUL(t, x); a = NM_ADD(a, t);
    NM_L(t, m + 8); t = NM_MUL(t, z); a = NM_ADD(a, t);
    NM_ST(out + 2, a);
    *(uint32_t *)(out + 0) = nm_bits(r + 0);
    *(uint32_t *)(out + 1) = nm_bits(r + 1);
}

/* ---- typed roots: guest addresses; dt is passed as its bits --------------- */

/* CCarDynamics_ComputeForces (0x000E8C90, thiscall: car; force, torque, dt):
 * the sum over the body and the four wheels, three floats each. */
void CCarDynamics_ComputeForces(uint32_t car, uint32_t force, uint32_t torque, uint32_t dt);

/* CCarDynamics_ComputeDerivatives (0x000E9080, thiscall: car; out, dt): the
 * forces, the steering, the drivetrain, and the wheels' rates in out. */
void CCarDynamics_ComputeDerivatives(uint32_t car, uint32_t out, uint32_t dt);

#endif /* FORZA_TYRE_FORCE_H */
