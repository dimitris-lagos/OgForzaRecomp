/* The AI's driver: from the car's state and the racing line to steering,
 * throttle and brake (src/native/ai_driver.c). Offsets of the structures it
 * reads, in bytes, and the typed functions other families may call. Include
 * after native_math.h, ai_line.h and ai_predict.h.
 *   PC_   the controller of one car (thiscall object of 0x00250550 and below)
 *   AD_   everything else: the drivers above it, the car, its controls
 * The car's dynamics are the CCarDynamics of the CL_ offsets; the player and
 * the racing line are ai_predict.h's (AP_PL_, RL_). */
#ifndef FORZA_NATIVE_AI_DRIVER_H
#define FORZA_NATIVE_AI_DRIVER_H

/* ---- the controller ------------------------------------------------------- */
/* what it read of the car this step */
#define PC_FORWARD          0x00    /* three floats */
#define PC_VELOCITY         0x0C    /* three floats */
#define PC_POSITION         0x18    /* three floats */
#define PC_AIM_SHARE        0x24    /* of the way ahead against the point ahead, 0 to 1 */
#define PC_LOOK_TIME        0x28    /* seconds the steering looks ahead */
#define PC_LOOK_TIME_MAX    0x2C
#define PC_STEER_RATIO      0x34    /* sine of the turn per steering, at this speed */
#define PC_RATIO_SUM        0x38    /* two tables by speed, learned while driving: */
#define PC_RATIO_WEIGHT     0x4C    /*   their quotient is that ratio */
#define PC_BRAKE_ACCEL      0x64
#define PC_MEAN_OFF_LINE    0x68
#define PC_OFFSET           0x6C    /* place across the track, -1 to 1 */
#define PC_OFF_LINE         0x70    /* the same less the line's place */
#define PC_OFF_LINE_M       0x74    /* in metres */
#define PC_ALONG_TRACK      0x78    /* cosine of the car's direction and the track's */
#define PC_ALONG_LINE       0x7C    /* and the line's */
#define PC_SIDE_ACCEL       0x80
#define PC_SIDE_SCALE       0x84
#define PC_SIDE_SHARE       0x88
#define PC_BRAKE_SCALE      0x8C
#define PC_BRAKE_SHARE      0x90
#define PC_SPEED            0x94
#define PC_TOP_SPEED        0x98
#define PC_PEAK_STEER       0x9C
#define PC_ROAD_ACCEL       0xA0    /* gravity along the road */
#define PC_SLIP             0xA4    /* mean of the wheels */
#define PC_AIM_POINT        0xAC    /* three floats */
#define PC_AIM_FROM         0xB8    /* three floats */
#define PC_LEARNS           0xC4    /* byte */
#define PC_HAS_LAST         0xC6    /* byte: the controls of the last step are good */
#define PC_MEAN_COUNT       0xC8
#define PC_LAST_FORWARD     0xD8    /* two floats: in the ground plane */
#define PC_LAST_STEER       0xE8
#define PC_LAST_THROTTLE    0xEC
#define PC_LAST_BRAKE       0xF0
#define PC_LAST_SPEED       0xF4
#define PC_DAMPING          0xFC
#define PC_GRIP_FAR         0x100   /* metres off the line for all and for none of the extra grip */
#define PC_GRIP_NEAR        0x104
#define PC_GRIP_FRONT       0x108
#define PC_GRIP_REAR        0x10C
#define PC_TARGET_SPEED     0x110
#define PC_TARGET_WAYPOINT  0x114
#define PC_SPEED_STEP       0x11C   /* of the braking table */
#define PC_LEARN_SLIP       0x120
#define PC_LOOK_WAYPOINT    0x124
#define PC_LEARN_WEIGHT     0x128
#define PC_LEARN_SUM        0x12C
#define PC_LEARN_RATIO      0x130
#define PC_LEARN_GAIN       0x134
#define PC_CURVE_AT         0x138   /* how far along the curve to the point the aim is */
#define PC_LOOK_TIME_SCALE  0x13C
#define PC_LOOK_MIN         0x140   /* metres */
#define PC_LOOK_MAX         0x148
#define PC_HOLD_THROTTLE    0x14C   /* that neither drives nor brakes the wheels */
#define PC_THROTTLE_MIN     0x150
#define PC_THROTTLE_MAX     0x154
#define PC_THROTTLE_ACROSS  0x158
#define PC_SPEED_LIMIT      0x15C
#define PC_EDGE_SPEED       0x164
#define PC_LOOK_EXTRA       0x168   /* int32 */
#define PC_LOOK_EXTRA_SCALE 0x16C
#define PC_LIMITS_STEER     0x174   /* byte */
#define PC_LIMITS_TURN      0x175   /* byte */
#define PC_TURN_SHARE       0x178
#define PC_COMPUTER         0x17C   /* the speed computer (SC_); its first word 0: not set up */
#define PC_STANDING         0x210   /* byte */
#define PC_STEER_SCALE      0x214
#define PC_SIDE_TABLE       0x220
#define PC_BRAKE_TABLE      0x234
#define PC_SIDE_LEARNED     0x240
#define PC_BRAKE_LEARNED    0x244
#define PC_GRIP_BASE        0x248
#define PC_BRAKE_HELP       0x24C   /* byte */
#define PC_BRAKE_GRIP       0x250
#define PC_TURN_HELP        0x254   /* byte */
#define PC_TURN_GRIP        0x258
#define PC_BRAKE_GRIP_MAX   0x25C
#define PC_TURN_GRIP_MAX    0x260
#define PC_HOLD_GRIP        0x264
#define PC_LIMITS_SLIP      0x26C   /* byte */
#define PC_SLIP_AT          0x270
#define PC_SLIP_GAIN        0x274
#define PC_SLIP_MARGIN      0x278
#define PC_BOOST            0x280   /* int32 */
#define PC_BOOST_GRIP       0x284
#define PC_HOLDS_CAMBER     0x288   /* byte */
#define PC_CAMBER           0x28C
#define PC_LEAVES_LINE      0x290   /* byte */
#define PC_RETURN_LENGTH    0x294
#define PC_AT_EDGE          0x298   /* byte */
#define PC_STEER_GAIN       0x29C
#define PC_FOLLOWED         0x2A0   /* the car to follow, or 0 */
#define PC_FOLLOW_GAP       0x2A4
#define PC_HOLDS            0x2A8   /* byte */
#define PC_OFF_ROAD         0x2A9   /* byte */
#define PC_OFF_GAIN         0x2AC
#define PC_OFF_LAST         0x2B0
#define PC_DYNAMICS         0x2B4
#define PC_STARTING         0x2B8   /* byte */
#define PC_LAP              0x2CC
#define PC_WAYPOINT         0x2D4
#define PC_HALF_WIDTH       0x2DC
#define PC_CAR              0x2E0
#define PC_LINE             0x2E8
#define PC_SPEED_CAP        0x2F4
#define PC_MODE             0x2FC

/* ---- the drivers above it --------------------------------------------------- */
#define AD_DRV_KIND         0x04
#define AD_META_COUNT       0x08    /* steps */
#define AD_DRV_LEARNS       0x14    /* byte */
#define AD_DRV_CAR          0x18
#define AD_DRV_REPLAYS      0x30    /* byte: the base driver keeps the controls as they were; */
#define AD_META_CHANGED     0x30    /* byte: in the meta driver, the drivers have to be chosen again */
#define AD_DRV_CHILD        0x34
#define AD_DRV_CONTROLLER   0x40
#define AD_DRV_RACE         0x4C    /* the base driver's coordinator */
#define AD_META_ACTIVE      0x4C    /* the meta driver's controller */
#define AD_DRV_DRIVES       0x51    /* byte */
#define AD_META_STEP        0x54
#define AD_META_DISTANCE    0x6C

/* ---- car, dynamics, controls -------------------------------------------------- */
#define AD_CAR_KIND         0x14
#define AD_CAR_TICKS        0xB8    /* uint32 */
#define AD_BODY_CONTROLS    0xE88   /* from the body object */
#define AD_BODY_FLAGS       0xC50   /* two bytes */
#define AD_DYN_BASIS        0x10    /* world to car: nine floats */
#define AD_DYN_LENGTH       0x2B4   /* from the middle to the end of the car */
#define AD_DYN_STEER_LOCK   0x2F0
#define AD_DYN_GEAR         0x9F8
#define AD_DYN_ACCEL        0xC00
#define AD_DYN_WHEEL_SLIP   0x1028  /* CL_WHEEL_STEP apart */
#define AD_DYN_WHEEL_GRIP   0xEC8   /* likewise */
#define AD_PL_LAP           0x48
#define AD_PL_AIM           0x0C    /* the point it steers to, three times */
#define AD_PL_AIM_AGE       0x1A8
#define AD_CTL_THROTTLE     0x00    /* byte */
#define AD_CTL_BRAKE        0x01    /* byte */
#define AD_CTL_FLAGS        0x03    /* byte: bits 5 and 6 say who drives, 3 the AI */
#define AD_CTL_STEER        0x04    /* float */

/* ---- typed functions for other families ------------------------------------------ */
/* CPredictiveController_ComputeCarControls (0x00250550): a car's controls for
 * this step, written at the guest address `controls`. 0, with nothing written,
 * for a state only the lifted code handles: a start, a player the title reports,
 * a line of another class, a NaN. Needs nm_x87_enter() at the root. */
int CPredictiveController_ComputeCarControls(uint32_t controller, uint32_t controls);

/* RatioTable_Interpolate (0x0024E140): sum over weight at x, between entries. */
double RatioTable_Interpolate(uint32_t sum, uint32_t weight, const float *x);

#endif
