/* The world of the simulation: a tick of the race and a step of its physics,
 * the grid of the track's triangles, the loose objects (world.c).
 *
 * Offsets of the structures this family owns, in bytes; other files include
 * this header for them and add a missing field here.
 *   RACE_  the race (CGame)
 *   DRV_   a driver of the race, with his car, his controllers and his part of
 *          a race over the network
 *   GCAR_  the car of the game; the body of the physics (CCarDynamics) is in it
 *   BODY_  a body of the physics, car or loose object
 *   OBJ_   a loose object, a BODY_ with more behind it
 *   CELL_  a loaded cell of the collision world: its triangles and a finer grid
 *   GRID_  a grid over the ground: of the world's cells, or inside one
 *   SCW_   the collision world, whose cells come from the disc as cars move
 *   SCE_   an entry of its table, SCU_ who uses it
 *   WCU_   what a car keeps about the cells around it
 *
 * The typed functions take guest addresses for the title's objects. */
#ifndef FORZA_WORLD_H
#define FORZA_WORLD_H

#include "native_math.h"
#include "tyre_ground.h"

/* the title's array of pointers: items at +4, how many at +0x10 */
#define RACE_CARS         0x40
#define RACE_CAR_ITEMS    0x44
#define RACE_CAR_COUNT    0x50
#define RACE_COLLISIONS   0x7E      /* byte: bodies collide */
#define RACE_TICK_COUNT   0x80
#define RACE_TICK_TIME    0x84      /* float */
#define RACE_TIME         0xA8      /* doubles: of the game, ... */
#define RACE_SIM_TIME     0xB0      /* ... of the simulation, ... */
#define RACE_POSE_TIME0   0xB8      /* ... of the replay's last two ticks */
#define RACE_POSE_TIME1   0xC0
#define RACE_THINK_NEXT   0xE4      /* whose controllers rest next, and how many do not */
#define RACE_THINK_MOST   0xE8

#define DRV_KIND          0x14      /* 0 player, 1 .. 2 computer, above 2 on the network */
#define DRV_INDEX         0x18
#define DRV_CONTROLLER    0x40
#define DRV_CONTROLLER2   0x44
#define DRV_CAR           0xA0      /* a GCAR_ */
#define DRV_SLOT          0xB8
#define DRV_CONTEXT       0x1C4
#define DRV_LINE          0x1CC     /* byte: his line prediction is on */
#define DRV_PLAYER        0x314     /* whose pad, -1 without */
#define DRV_KIND_LAST_HERE 2        /* the last kind that is simulated on this console */
#define DRV_SLOTS         9

#define INPUT_PAD         0x20      /* what a controller reads the pads through */
#define INPUT_PLAYER      0x24
#define INPUT_FEEDBACK    0x28
#define CTL_THINKS        0x14      /* byte of a controller */
#define CTX_LAST_TOUCH    0x9C      /* floats, by DRV_INDEX */

#define GCAR_MODEL        0x08
#define GCAR_BODY         0x10
#define GCAR_CELLS        0x2EEC    /* a WCU_ */
#define GCAR_POSE_TIME0   0x3290
#define GCAR_POSE_TIME1   0x3294
#define GCAR_POSE0        0x3298
#define GCAR_POSE1        0x3488
#define GCAR_POSE_SIZE    0x1F0
#define GCAR_TOUCHED      0x36E0
#define GCAR_NO_CONTACT   0xC6C     /* non-zero: passes through the others */

#define MODEL_LIGHTS      0x104     /* 0 off, 3 full */
#define MODEL_LIGHT_COLOR 0x178     /* four floats */
#define MODEL_FORWARD     0xD50
#define MODEL_PLACE       0xD60

#define CAR_DRIVE_LOCK    0xE80     /* of a car's body; 8 holds it */
#define BODY_VTABLE       0x000
#define BODY_OFF_CENTRE   0x0F0     /* three floats: the model's origin, in the body's frame */
#define BODY_BY_OBJECTS   0x2C4     /* byte: set while the car is held against the loose objects */
#define OBJ_TIMER_KIND    0x304
#define OBJ_TIMER_ON      0x308
#define OBJ_TO_GIVE_UP    0x38C
#define OBJ_MESH          0x394
#define OBJ_LIGHT_B       0x39C     /* the track's light where it stands */
#define OBJ_LIGHT_G       0x3A0
#define OBJ_LIGHT_R       0x3A4

#define GRID_NX           0x00
#define GRID_NZ           0x04
#define GRID_X0           0x08      /* minimum x, minimum z, maximum x, maximum z */
#define GRID_Z0           0x0C
#define GRID_X1           0x10
#define GRID_Z1           0x14
#define GRID_INV_X        0x20
#define GRID_INV_Z        0x24

#define CELL_TRIANGLES    0x0C      /* CTRI_SIZE each, a TRI_ */
#define CELL_GRID         0x10
#define CELL_LISTS        0x38      /* one list per square: how many, then indices, uint16 */
#define CTRI_SIZE         0x1C
#define CTRI_MARK         0x00      /* byte, bit 0: in the answer already */

#define SCW_GRID          0x04      /* its fields after GRID_INV_Z: the table of entries */
#define SCW_ENTRY_COUNT   0x50
#define SCW_ENTRIES       0x54
#define SCW_FORCED        0x59      /* byte: SCW_CURRENT is the one to ask */
#define SCW_CURRENT       0x60
#define SCE_CELL          0x00
#define SCE_ID            0x08
#define SCE_USERS         0x14
#define SCE_SIZE          0x18
#define SCU_COUNT         0x00
#define SCU_CHANGED       0x04      /* byte */
#define SCU_STATE         0x08      /* 0 absent, 3 loaded */
#define SCU_LOADED        3

#define WCU_ID            0x00      /* the square the car is over */
#define WCU_ENTRY         0x04
#define WCU_CAR           0x08

/* CCollObjList: items at +4, how many at +0xC */
#define OBJLIST           0x005209B4u   /* guest address of the one there is */
#define OBJLIST_ITEMS     0x04
#define OBJLIST_COUNT     0x0C

/* 0x000B24A0, thiscall (race; input, now in ms, time): the ticks that fit in the
 * time, with the guest's stack as at the call: the capture of a replay image
 * reads it. The callee pops. */
void Race_RunTicks(uint32_t race);

/* 0x000B1B50: one tick, dt long. time is that of all the ticks, as bits; of first
 * and last only the low byte counts; tick is the guest address of a byte. */
void Race_UpdateSimulation(uint32_t race, uint32_t input, uint32_t now, const float *dt, uint32_t time,
                           uint32_t first, uint32_t last, uint32_t tick);

/* 0x000B0F60: the bodies one step on, then against each other and the track.
 * World_CanStep says whether the native form covers this race. */
int World_CanStep(uint32_t race);
void Physics_Step(uint32_t race, const float *dt, uint32_t ground_plane, uint32_t tick);

/* 0x000F48C0, thiscall (list; dt). */
void CCollObjList_Integrate(uint32_t list, const float *dt);
/* 0x000F48F0, thiscall (list). */
void CCollObjList_Draw(uint32_t list);

/* 0x001017B0, thiscall (world; box, most, out): the triangles whose own box
 * meets this one, as guest pointers at out; how many. */
uint32_t CWCStreamWorldGame_QueryBox(uint32_t world, const float *box, uint32_t out);
/* CPolyAccessorMan_QueryBox (0x001011E0): the same of the world in use. */
uint32_t World_QueryBox(const float *box, uint32_t out);

/* Frame_GetWorldMatrix (0x000FA000, thiscall: frame; out): four rows of four,
 * the rotation, then the place of the model's origin. */
void Frame_GetWorldMatrix(const float *frame, float *out);

#endif /* FORZA_WORLD_H */
