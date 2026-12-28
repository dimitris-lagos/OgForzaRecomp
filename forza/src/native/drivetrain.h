/* Engine, gearbox, brakes and steering of the physics' car: field offsets and
 * the functions other files may call (drivetrain.c).
 *
 *   ENG_   the engine block inside the car, at DT_ENGINE
 *   GEAR_  one gear of the car's table
 *   DT_    every other field used here: of the car (DT_), of one of its wheels
 *          (DT_W_), of the block of derivatives (DT_D_)
 *
 * The car's own family (car.h) has names for some of the same fields; these
 * have a prefix of their own so that the two headers can meet in one file.
 *
 * Include after native_math.h. */
#ifndef FORZA_NATIVE_DRIVETRAIN_H
#define FORZA_NATIVE_DRIVETRAIN_H

/* ---- the engine block ---- */
#define ENG_MAX_SPEED        0x078   /* rad/s at the end of the torque curves */
#define ENG_INV_STEP         0x07C
#define ENG_STEP             0x080
#define ENG_COUNT            0x084
#define ENG_CLOSED           0x088   /* 151 torques (100 N m) with the throttle closed */
#define ENG_OPEN             0x2E4   /* the same with the throttle open */

/* ---- a gear ---- */
#define GEAR_SIZE            0x0C
#define GEAR_RATIO           0x00
#define GEAR_DOWN_SPEED      0x04    /* the automatic box shifts down below this engine speed */
#define GEAR_UP_SPEED        0x08

/* ---- the car ---- */
#define DT_FORWARD           0x028   /* unit vector */
#define DT_VELOCITY          0x034
#define DT_MASS              0x0A0
/* steering: a block of its own, at DT_STEER */
#define DT_STEER             0x2CC   /* rad */
#define DT_STEER_RATE        0x2D4
#define DT_STEER_HOLD_TIME   0x2D8   /* s with the stick at its end and the angle at its limit */
#define DT_STEER_EXTRA       0x2DC   /* angle gained that way */
#define DT_STEER_TARGET      0x2EC
#define DT_STEER_MAX         0x2F0
#define DT_STEER_TURN_RATE   0x2F4
#define DT_STEER_BACK_RATE   0x2F8
#define DT_STEER_SLIDE_RATE  0x2FC
#define DT_STEER_EXTRA_RATE  0x300
#define DT_STEER_RISE_TIME   0x304   /* s to the full rate */
#define DT_STEER_LEAST       0x30C
#define DT_STEER_SPEED0      0x310
#define DT_STEER_SPEED1      0x314
#define DT_STEER_RATE_AT_1   0x318
#define DT_STEER_CURVE       0x348   /* DT_C_: largest useful angle by speed */
/* engine and what drives or cuts it */
#define DT_ENGINE            0x3D4
#define DT_ENGINE_SPEED      0x3D4   /* rad/s */
#define DT_ENGINE_ACCEL      0x3D8
#define DT_ENGINE_DAMAGE_SCALE 0x3E0
#define DT_NITROUS_ON        0x3E8
#define DT_NITROUS_TIME      0x3F0
#define DT_TURBO_BOOST       0x3F8
#define DT_SUPER_BOOST       0x400
#define DT_SPUTTERS          0x410   /* the tank is dry: a fifth of the torque */
#define DT_TORQUE            0x414
#define DT_TORQUE_SHOWN      0x418   /* torque and power as shares of the largest, -1..1 */
#define DT_POWER             0x41C
#define DT_POWER_SHOWN       0x420
#define DT_TORQUE_OUT        0x424   /* torque less what the engine's own inertia takes */
#define DT_TORQUE_SCALE      0x434
#define DT_ENGINE_INERTIA    0x444
#define DT_REDLINE           0x448
#define DT_LAUNCH_SPEED0     0x918
#define DT_LAUNCH_SPEED1     0x91C
#define DT_LAUNCH_HELD_SPEED 0x928
#define DT_TORQUE_SHARE      0x930   /* 1 / largest torque; the braking side at +8 */
#define DT_TORQUE_SHARE_NEG  0x938
#define DT_POWER_SHARE       0x940
#define DT_POWER_SHARE_NEG   0x948
#define DT_NITROUS_SCALE     0x990
#define DT_NITROUS_RISE      0x994   /* s to the full effect */
#define DT_HAS_TURBO         0x99C
#define DT_TURBO_SCALE0      0x9A4
#define DT_TURBO_SCALE1      0x9A8
#define DT_TURBO_BOOST0      0x9B4
#define DT_TURBO_BOOST1      0x9B8
#define DT_HAS_SUPER         0x9BC
#define DT_SUPER_SCALE0      0x9C0
#define DT_SUPER_SCALE1      0x9C4
#define DT_SUPER_BOOST0      0x9C8
#define DT_SUPER_BOOST1      0x9D0
#define DT_CAM               0x9D4   /* torque scale of the cam at the redline; 1: none fitted */
#define DT_IGNITION          0x9D8   /* the same for the ignition */
/* clutch and gearbox */
#define DT_CLUTCH            0x9EC   /* 0 engaged .. 1 open */
#define DT_CLUTCH_SLIPS      0x9F0   /* 0: engine and gearbox turn together */
#define DT_CLUTCH_MAX        0x9F4
#define DT_GEAR              0x9F8   /* 0 reverse */
#define DT_GEAR_NEXT         0x9FC
#define DT_DRIVE_SPEED       0xA00   /* driven wheels' speed at the gearbox's end */
#define DT_REVERSE_TIME      0xA04   /* s the wish for the other direction has lasted */
#define DT_REVERSE_ARMED     0xA08   /* byte */
#define DT_AUTOMATIC         0xA0C   /* 1 */
#define DT_GEARS             0xA10
#define DT_GEAR_TABLE        0xA14   /* GEAR_ */
#define DT_INERTIA_ENGINE    0xA74   /* inertias of the shafts, before DT_INERTIA_SCALE */
#define DT_INERTIA_SHAFT     0xA78
#define DT_DIFF_FRONT        0xA7C   /* DIFF: final ratio, torques at full and no load, range, load */
#define DT_DIFF_REAR         0xA90
#define DT_DIFF_CENTRE       0xAA4
#define DT_FINAL             0xAB8
#define DT_INERTIA_SCALE     0xAD4
#define DT_DRIVE_TYPE        0xAD8   /* 0, 1: one axle; 2: all wheels */
#define DT_DRIVEN            0xADC   /* guest addresses of four wheels, the driven ones first */
#define DT_DIFF_DRIVEN       0xAEC   /* guest address of the driven axle's differential */
#define DT_CLUTCH_IN_RATE    0xAF0
#define DT_CLUTCH_OUT_RATE   0xAF4
#define DT_EFFICIENCY        0xB54
/* a differential */
#define DT_DIFF_RATIO        0x00
#define DT_DIFF_LOCK1        0x04    /* locking torque at DT_DIFF_LOAD */
#define DT_DIFF_LOCK0        0x08    /* and with no load */
#define DT_DIFF_RANGE        0x0C    /* difference of speeds that brings all of it */
#define DT_DIFF_LOAD         0x10
/* the driver's aids and controls */
#define DT_THROTTLE_CUT      0xC0C   /* traction control, 0..1 */
#define DT_THROTTLE_INPUT    0xC14
#define DT_STABILITY_ACTS    0xC18
#define DT_ABS_ACTS          0xC1C
#define DT_SIMPLIFIED        0xC20
#define DT_CONTROLS          0xC40   /* DT_THROTTLE .. +7 as they came */
#define DT_SINCE_LAUNCH      0xC48
#define DT_THROTTLE_NOW      0xC50   /* the pedals behind their delays, 0..255; the handbrake 0..1 */
#define DT_BRAKE_NOW         0xC54
#define DT_HANDBRAKE_NOW     0xC58
#define DT_ABS_ON            0xC68
#define DT_ABS_SLIP          0xC6C   /* release slip of a simplified car */
#define DT_ABS_FRONT0        0xC70   /* release slip straight on and with full steering */
#define DT_ABS_FRONT1        0xC74
#define DT_ABS_REAR0         0xC78
#define DT_ABS_REAR1         0xC7C
#define DT_ABS_TIME          0xC80   /* s a wheel stays released */
#define DT_TCS_ON            0xC84
#define DT_TCS_SLIP          0xC88
#define DT_TCS_SLIP_FAST     0xC8C
#define DT_STABILITY_ON      0xC90
#define DT_STABILITY_SLIP0   0xC94
#define DT_STABILITY_SLIP1   0xC98
#define DT_NO_AIDS           0xCE4   /* not 0: no traction control, a launch at fixed engine speeds */
#define DT_BRAKE_CURVE       0xCEC   /* DT_C_: brake by speed */
#define DT_PEDALS            0xE78   /* throttle, brake, steering (signed), flags */
#define DT_THROTTLE          0xE78   /* byte */
#define DT_BRAKE             0xE79   /* byte */
#define DT_STICK             0xE7A   /* signed byte */
#define DT_FLAGS             0xE7B   /* DT_F_ */
#define DT_ANALOG            0xE7C   /* float: steering of a computer's car */
#define DT_DRIVE_STATE       0xE80
#define DT_WHEELS            0xE84

enum { DT_F_HANDBRAKE = 1, DT_F_GEAR_UP = 4, DT_F_GEAR_DOWN = 8, DT_F_REVERSE = 0x10, DT_F_STEER_SHIFT = 5 };
enum { DT_IDLE, DT_LAUNCH, DT_ENGAGED, DT_CLUTCH_IN, DT_CLUTCH_OUT = 6, DT_LOCKED = 8 };

/* ---- a curve read with Catmull-Rom ---- */
#define DT_C_MAX             0x00
#define DT_C_INV_STEP        0x04
#define DT_C_COUNT           0x08
#define DT_C_VALUES          0x0C

/* ---- a wheel ---- */
#define DT_W_SIZE            0x2D8
#define DT_W_SPEED           0x008   /* rad/s */
#define DT_W_ABS_AGE         0x014   /* s since the ABS let go */
#define DT_W_BRAKE           0x018   /* 0..1 */
#define DT_W_BRAKE_COEFF     0x058   /* brake coefficient this step */
#define DT_W_CONTACT         0x0D8   /* the contact, inside the wheel */
#define DT_W_BRAKE_DAMAGE    0x128
#define DT_W_FORCE_LONG      0x140
#define DT_W_SLIP_LONG       0x174
#define DT_W_SLIP_LAT        0x18C   /* mean lateral slip, 1 at the peak */
#define DT_W_LOAD            0x1C0
#define DT_W_LOAD_AERO       0x1C4
#define DT_W_SLIDE_LONG      0x1CC
#define DT_W_SLIDE_LAT       0x1D0
#define DT_W_ON_GROUND       0x1FC   /* byte */
#define DT_W_RADIUS          0x20C
#define DT_W_INV_RADIUS      0x210
#define DT_W_INERTIA         0x248
#define DT_W_BRAKE_MAX       0x24C
#define DT_W_HANDBRAKE_MAX   0x250
#define DT_W_TYRE            0x2A4   /* guest address of the tyre's data */
#define DT_TYRE_CURVE        0x018   /* TFC_ */
#define DT_TYRE_INERTIA      0xA20

/* ---- derivatives of a substep ---- */
#define DT_D_ENGINE_ACCEL    0x18
#define DT_D_STEER_RATE      0x1C
#define DT_D_CLUTCH_RATE     0x20
#define DT_D_WHEEL_ACCEL     0x28
#define DT_D_WHEEL_SIZE      0x34

/* ---- functions ---- (guest addresses; times and pedals as host floats) */

/* Engine_EvalTorqueCurve (0x000DB600). engine: car + DT_ENGINE. Both numbers
 * must be floats' values: the original takes floats. */
double Engine_EvalTorqueCurve(uint32_t engine, double throttle, double speed);
/* CCarDynamics_PickGearForSpeed (0x000DC250). */
uint32_t CCarDynamics_PickGearForSpeed(uint32_t car);
/* CCarDynamics_ProcessInputs (0x000DCA20). */
void CCarDynamics_ProcessInputs(uint32_t car, const float *dt);
/* CCarDynamics_UpdateBrakesAndTraction (0x000E8450), with the stability control. */
void CCarDynamics_UpdateBrakesAndTraction(uint32_t car, const float *dt);
/* CCarDynamics_UpdateSteering (0x000E44C0). out: the derivatives, on the guest's
 * side (two of the four modes are still the lifted code's). */
void CCarDynamics_UpdateSteering(uint32_t car, uint32_t out, const float *dt);
/* CCarDynamics_SolveDrivetrain2WD (0x000E6FD0) and ..AWD (0x000E75C0): the
 * caller chooses by DT_DRIVE_TYPE. out: the derivatives. */
void CCarDynamics_SolveDrivetrain2WD(uint32_t car, uint32_t out);
void CCarDynamics_SolveDrivetrainAWD(uint32_t car, uint32_t out);
/* The same with the check for a NaN: 0, with nothing written, where the lifted
 * code has to be asked. */
int CCarDynamics_TryUpdateBrakesAndTraction(uint32_t car, const float *dt);
int CCarDynamics_TryUpdateSteering(uint32_t car, uint32_t out, const float *dt);
int CCarDynamics_TrySolveDrivetrain(uint32_t car, uint32_t out, int awd);
/* CCarDynamics_GetPeakSteerAngle (0x000E4EF0). */
double CCarDynamics_GetPeakSteerAngle(uint32_t car, int right);

#endif /* FORZA_NATIVE_DRIVETRAIN_H */
