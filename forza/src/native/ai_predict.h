/* The AI's view of the next seconds: the path ahead of a car (the line
 * prediction), the speeds a bend and the road allow, and what the car's tyres
 * can take. Offsets of the structures ai_predict.c reads, in bytes, and the
 * typed functions other families may call. Include after native_math.h.
 *   AP_   a car's line prediction, the fields its update reads and writes
 *   RL_   racing line, the race coordinator's window of it, the track's arrays
 *   SC_   speed computer
 *   CL_   limits of a car: the parts of CCarDynamics that decide them */
#ifndef FORZA_NATIVE_AI_PREDICT_H
#define FORZA_NATIVE_AI_PREDICT_H

/* ---- line prediction ----------------------------------------------------- */
#define AP_NEXT_WAYPOINT  0x00
#define AP_COUNT          0x08      /* points in use; two more behind them are filled in */
#define AP_CAPACITY       0x0C
#define AP_TIME           0x10      /* array: seconds from now */
#define AP_OFFSET         0x14      /* array: place across the track, -1 to 1 */
#define AP_SPEED          0x18      /* array */
#define AP_DIRECTION      0x1C      /* array of three floats */
#define AP_CAR            0x20
#define AP_VALID          0x24      /* byte */
#define AP_AGE            0x2C      /* seconds since the last full update */
#define AP_COMPUTER       0x34      /* the speed computer */
#define AP_ACCEL          0x38      /* the last five accelerations, three floats each */
#define AP_ACCEL_NEXT     0x74      /* which is written next; below 0: not five yet */
#define AP_STATUS         0x78      /* how the last update ended */
#define AP_COLLISION      0x94      /* per car: a byte, the kept result is good */
#define AP_COLLISION_STEP 0x1C
#define AP_OTHERS         0x15C     /* eight guest addresses: the other cars' predictions */
#define AP_HAS_PLAN       0x194     /* byte */
#define AP_CARS           8u

/* ---- car and player ------------------------------------------------------ */
#define AP_CAR_INDEX      0x18
#define AP_CAR_DYNAMICS   0xA0      /* the body object; CCarDynamics is 0x10 behind its start */
#define AP_CAR_PLAYER     0x1C4
#define AP_DYNAMICS       0x10
#define AP_DYNAMICS_ACCEL 0xC10     /* from the body object: acceleration, three floats */
#define AP_PL_WAYPOINT    0x3C
#define AP_PL_POSITION    0x4C
#define AP_PL_VELOCITY    0x58
#define AP_PL_FORWARD     0x64
#define AP_PL_ON_TRACK    0x70      /* 0, or where the car is on the track */
#define AP_PL_RACE        0x74
#define AP_PL_PREDICTION  0x19C
#define AP_PL_COUNTDOWN   0x1A0     /* steps to the next full update */
#define AP_PL_DRIVER      0x1A4     /* the AI that drives it, or 0 */
#define AP_PL_REMOVED     0x1B0     /* byte: the title reports any use of the player */
#define AP_ON_OFFSET      0x2C
#define AP_ON_FRACTION    0x30
#define AP_RACE_KIND      0x14
#define AP_DRV_SIDE       0x84      /* share of the sideways grip this driver uses */
#define AP_DRV_BRAKE      0x8C
#define AP_DRV_TOP_SPEED  0x98
#define AP_DRV_LINE       0x2E8

/* ---- racing line, its window and the track ------------------------------- */
#define RL_CLASS          0x004C8D58u   /* guest address: the table of the one class of line */
#define RL_LAP            0x04
#define RL_RACE           0x08
#define RL_RACE_TRACK     0x00
#define RL_RACE_LAP       0x10
#define RL_RACE_WAYPOINT  0x24      /* the car's */
#define RL_RACE_FIRST     0x30      /* slot of the first waypoint in the ring */
#define RL_RACE_READER    0x4C
#define RL_RACE_SPEED     0x5C      /* ring: percent of the ideal speed */
#define RL_RACE_CHI       0x70      /* ring: place across the track, -1 to 1 */
#define RL_RACE_RING      0x98      /* slots */
#define RL_RACE_IN_USE    0xBC
#define RL_RACE_BEHIND    0xC0      /* waypoints kept behind the car */
#define RL_READER_TABLE   0x28
#define RL_TABLE_KIND     0x08      /* 1: learned from a player, with speeds */
#define RL_TR_LAP         0x08
#define RL_TR_X           0x30
#define RL_TR_Z           0x44
#define RL_TR_Y           0x58
#define RL_TR_SIDE_X      0x6C      /* from the middle to the edge */
#define RL_TR_SIDE_Z      0x80
#define RL_TR_SIDE_Y      0x94
#define RL_TR_IDEAL       0xF8      /* the ideal line's place across the track */
#define RL_TRACK_MATRIX   0x005E1450u   /* guest address of the track matrix's address; +4 in it: the track */
#define RL_MATRIX_TRACK   0x04

/* ---- speed computer: tables of SC_KEEP waypoints each --------------------- */
#define SC_TRACK          0x00
#define SC_LINE           0x04      /* 0: the track's ideal line */
#define SC_POINTS         0x10      /* waypoints of a lap */
#define SC_KEEP           0x18
#define SC_SPEED          0x24
#define SC_SLOPE          0x38      /* acceleration along the road */
#define SC_WHICH          0x4C      /* the waypoint SC_SPEED is for */
#define SC_BRAKE_FOR      0x60      /* the braking SC_BRAKE_SPEED is for */
#define SC_BRAKE_SPEED    0x74
#define SC_BRAKE_WHICH    0x88

/* ---- car limits ----------------------------------------------------------- */
#define CL_MASS           0xA0
#define CL_INV_MASS       0xA4
#define CL_POWER          0x93C
#define CL_DRIVE          0xAD8     /* 0 front, 1 rear, 2 all wheels */
#define CL_ABS            0xC68
#define CL_TRACK_FRONT    0xCA4     /* width between the wheels */
#define CL_TRACK_REAR     0xCA8
#define CL_FRONT_SHARE    0xCB0     /* of the weight */
#define CL_BRAKE_SCALE    0xCB4
#define CL_LIFT_FRONT     0xD98     /* loads per speed squared: the body's front and rear, */
#define CL_LIFT_REAR      0xD9C
#define CL_WING_FRONT     0xDBC     /* the front wing's and where it acts, the rear wing's */
#define CL_WING_FRONT_AT  0xDC4
#define CL_WING_REAR      0xDDC
#define CL_WING_REAR_AT   0xDE4
/* wheels: front left, front right, rear left, rear right, CL_WHEEL_STEP apart */
#define CL_WHEEL_STEP     0x2D8
#define CL_WH_HEIGHT      0x1090
#define CL_WH_GRIP        0x10FC
#define CL_WH_RADIUS      0x1120
#define CL_WH_X           0x1124    /* along the car */
#define CL_WH_TYRE        0x1128    /* guest address of the tyre's data */
#define CL_TY_SIDE_SCALE  0x00
#define CL_TY_BRAKE_SCALE 0x04
#define CL_TY_SIDE_CURVE  0x18      /* TFC_ */
#define CL_TY_BRAKE_CURVE 0x378     /* TFC_ */

/* ---- typed functions for other families ----------------------------------- */
/* Addresses are the guest's. Those that return int do nothing and return 0
 * when the state is one only the lifted code handles (a report by the title,
 * a class of line that does not exist in the race, a NaN); the caller then
 * runs the lifted function. The host's x87 must be set (nm_x87_enter). */
int CLinePrediction_Update(uint32_t prediction, uint32_t extrapolate, const float *dt);
void CPlayerContext_UpdateLinePrediction(uint32_t player, const float *dt);
int CCarDynamics_GetMaxLateralAccel(uint32_t dynamics, const float *speed, double *accel);
int CCarDynamics_GetMaxBrakeAccel(uint32_t dynamics, const float *speed, float *front, float *rear, double *accel);
int CCarDynamics_GetMaxAccelAtSpeed(uint32_t dynamics, const float *speed, double *accel);
int CSpeedComputer_GetBrakeAdjustedOptimalSpeed(uint32_t computer, uint32_t waypoint, const float *top_speed,
                                                const float *side, const float *braking, double *speed);

#endif
