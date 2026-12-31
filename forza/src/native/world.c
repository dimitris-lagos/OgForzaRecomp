/* The world of the simulation: from the tick of the race down to a step of the
 * physics, the search for the track's triangles near a car, and the loose
 * objects.
 *
 * Roots: Race_AdvanceTime (0x000B2E00) once a frame, Race_RunTicks (0x000B24A0)
 * the ticks of its time, Race_UpdateSimulation (0x000B1B50) one of them,
 * Physics_Step (0x000B0F60) the bodies in it. In a frame the cars' own step and
 * the tyres are the work of car.c and tyre_ground.c; what is left here is loops
 * over cars, objects and squares of a grid.
 *
 * What is done differently from the original, and gives the same bits:
 *   - the loose objects' spheres are gathered once per step, in the pass that
 *     moves them, and tested four at a time; the original asks each pair of
 *     bodies through two virtual calls. Two objects that rest are never a pair;
 *   - an object that rests costs one look, not four functions;
 *   - the squares of a cell's grid are walked directly, not listed first;
 *   - the calls of the profiler (0x003BE480, 0x00034310) do nothing in this
 *     build of the title: they are left out;
 *   - the answer of __RTDynamicCast is kept per class.
 * Races with a driver on the network, more objects than WORLD_OBJECTS_MOST,
 * races at night (Race_RunTicks alone) and ticks that write telemetry
 * (Race_UpdateDrivers) take the lifted form of the function concerned; it is
 * asked before anything is written. */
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
#include "tyre_ground.h"
#include "ai_predict.h"
#include "world.h"

/* A field of an object at a guest address. */
#define WU(va, off)  (*NM_U((va) + (off)))
#define WF(va, off)  (*NM_F((va) + (off)))
#define WB(va, off)  (*NM_B((va) + (off)))
#define WD(va, off)  (*(double *)XBOX_PTR((va) + (off)))

/* constants of the title used here */
#define K_TICKS_PER_SECOND 0x00496F74u    /* 60 */
#define K_TICK_SLACK       0x00488A30u    /* 0.001 */
#define K_THOUSAND         0x00486E5Cu
#define K_TWO_POW_32       0x00486118u
#define K_REPLAY_TICK      0x004972F0u    /* 0.033 */
#define K_FLOAT_LOWEST     0x0048BFB8u
#define K_FLOAT_MOST       0x0048BFBCu

/* objects of the title at fixed guest addresses */
#define G_COLL_WORLD       0x0059A188u    /* the streamed collision world, 0 without one */
#define G_POLY_ACCESSOR    0x0052203Cu    /* where the triangles come from: the same, through its class */
#define G_NO_LOOSE_CONTACT 0x0058DD0Cu
#define G_GHOST_DRIVER_ON  0x0058DD0Cu    /* the same object's fields, as Race_UpdateDriver asks them */
#define G_GHOST_DRIVER     0x0058DD08u
#define G_NIGHT            0x005D586Du    /* byte */
#define G_RECORDER         0x00592F8Cu    /* byte +0xC: telemetry is written */
#define G_LINE_QUEUE       0x0056B5C4u
#define G_WORLD_MATRIX     0x005DDA10u
#define G_PASS_SHADERS     0x005D9A94u
#define G_CUR_GAME         0x00592D6Cu
#define G_REPLAY_MANAGER   0x00592984u
#define G_REPLAY_DRY       0x00592D80u    /* ticks in a row the replay had nothing for, ... */
#define G_REPLAY_WET       0x00592D84u    /* ... and those it had something for */
#define G_REPLAY_OBJECT    0x00592F90u    /* the manager of replays, 0 until the first use */
#define G_LINE_BUDGET      0x005E1438u
#define G_FEEDBACK         0x0051A820u    /* records of 0x78 bytes */
#define G_PLAYERS          0x0051BB34u    /* records of 12 bytes */
#define G_SCREEN_FADE      0x0051BFA8u
#define G_SOUND_WORLD      0x00575418u
#define G_FADE_VALUE       0x00595290u
#define G_FPU_CHECK        0x0058851Eu    /* byte: a debug switch, with the next one below it */
#define G_FPU_CHECK_OFF    0x0058851Du

/* functions of the title that are compared with, not called */
#define F_NEVER_RESTS      0x000A2D20u    /* slot 1 of a car's class: return 0 */
#define F_MAY_REST         0x000F3740u    /* ... of a loose object's: return its mark */
#define F_CAR_TRACK        0x000E5FA0u    /* slot 8: CCarDynamics_CollideWithWorld */
#define F_BODY_TRACK       0x000FAAC0u    /* slot 7: Body_CollideWithTrack */
#define F_STREAM_QUERY     0x001017B0u    /* slot 1 of the collision world */
#define F_OBJECT_DRAW      0x00102D50u    /* slot 11: CWorldCollObj_Draw */

/* ---- calls that leave this file ------------------------------------------ */

/* thiscall and stdcall: the callee pops its arguments. An argument that is a
 * float goes as its bits. Every one of these is a call of the title, by the
 * name it has in the knowledge files. */
#define W_PUSH(v)  (g_esp -= 4, MEM32(g_esp) = (uint32_t)(v))
#define W_GUEST(fn)  extern void fn(void)

static __forceinline uint32_t world_call0(void (*fn)(void), uint32_t self)
{
    W_PUSH(0);
    g_ecx = self;
    fn();
    return g_eax;
}
static __forceinline uint32_t world_call1(void (*fn)(void), uint32_t self, uint32_t a)
{
    W_PUSH(a);
    return world_call0(fn, self);
}
static __forceinline uint32_t world_call2(void (*fn)(void), uint32_t self, uint32_t a, uint32_t b)
{
    W_PUSH(b);
    return world_call1(fn, self, a);
}

/* A virtual call: n arguments are on the guest's stack already. `back` is the
 * return address the original leaves there. */
static __declspec(noinline) uint32_t world_call_slot(uint32_t self, uint32_t slot, uint32_t n, uint32_t back)
{
    const uint32_t sp = g_esp + 4 * n;
    const uint32_t target = WU(WU(self, 0), slot * 4);
    W_PUSH(back);
    g_ecx = self;
    RECOMP_ICALL_SAFE_AT(target, sp, back - 3);
    return g_eax;
}

W_GUEST(sub_000E9590);
static void world_call_StepCar(uint32_t car, uint32_t dt)       /* Car_StepPhysics */
{
    world_call2(sub_000E9590, car, dt, 0x3F800000u);
}
W_GUEST(sub_000F4300);
static void world_call_IntegrateObject(uint32_t object, uint32_t dt)
{
    world_call1(sub_000F4300, object, dt);
}
W_GUEST(sub_000FF4F0);
static uint32_t world_call_CollideBodies(uint32_t a, uint32_t b, uint32_t dt, uint32_t tick)    /* cdecl */
{
    W_PUSH(tick);
    W_PUSH(dt);
    W_PUSH(b);
    W_PUSH(a);
    W_PUSH(0);
    sub_000FF4F0();
    g_esp += 16;
    return g_eax;
}
W_GUEST(sub_000E5FA0);
static void world_call_CollideCarWithTrack(uint32_t car, uint32_t polys, uint32_t count, uint32_t dt)
{
    W_PUSH(dt);
    world_call2(sub_000E5FA0, car, polys, count);
}
W_GUEST(sub_000E1E80);
static void world_call_UpdateGroundPlane(uint32_t car, uint32_t polys, uint32_t count)
{
    world_call2(sub_000E1E80, car, polys, count);
}
W_GUEST(sub_000FAAC0);
static void world_call_CollideObjectWithTrack(uint32_t object, uint32_t dt)
{
    world_call1(sub_000FAAC0, object, dt);
}

W_GUEST(sub_002F881D);                      /* __RTDynamicCast, cdecl */
static uint32_t world_call_DynamicCast(uint32_t object, uint32_t source, uint32_t target)
{
    W_PUSH(0);
    W_PUSH(target);
    W_PUSH(source);
    W_PUSH(0);
    W_PUSH(object);
    W_PUSH(0);
    sub_002F881D();
    g_esp += 20;
    return g_eax;
}

/* ---- the class of an object ----------------------------------------------- */

/* The title asks the same few questions about its controllers for every car and
 * tick, and about every loose object each frame; the lifted cast compares class
 * names. Without virtual bases the answer depends on the class alone, which is
 * the vtable: it is kept, as sub_002F881D of recomp_manual.c does. */
#define CLASS_CONTROLLER      0x0051684Cu
#define CLASS_SECOND          0x0051B6C8u     /* of a second controller */
#define CLASS_SECOND_REPLAY   0x0051B6ACu
#define CLASS_REMOTE          0x00518560u
#define CLASS_LOOSE           0x0051E778u
#define CLASS_LOOSE_LAST      0x005209C4u     /* drawn after the others */

typedef struct { uint32_t vtable, target; int32_t delta; int known; } WorldCast;
static WorldCast world_casts[32];

static __declspec(noinline) uint32_t world_cast_ask(WorldCast *c, uint32_t object, uint32_t source, uint32_t target)
{
    const uint32_t vtable = WU(object, 0), locator = WU(vtable, 0u - 4u);
    const uint32_t r = world_call_DynamicCast(object, source, target);
    if (WU(locator, 8) == 0 && !(WU(WU(locator, 16), 4) & 2u)) {
        c->vtable = vtable;
        c->target = target;
        c->delta = (int32_t)(r - object);
        c->known = r ? 1 : 2;
    }
    return r;
}

/* source is fixed by the target in every use here, so it is no part of the key */
static __forceinline uint32_t world_cast(uint32_t object, uint32_t source, uint32_t target)
{
    WorldCast *c;
    uint32_t vtable;
    if (!object)
        return 0;
    vtable = WU(object, 0);
    c = &world_casts[((vtable >> 2) ^ (vtable >> 7) ^ (target >> 3)) & 31u];
    if (c->known && c->vtable == vtable && c->target == target)
        return c->known == 2 ? 0 : object + (uint32_t)c->delta;
    return world_cast_ask(c, object, source, target);
}

/* ---- the track's triangles in a box ---------------------------------------- */

/* GridCellAt and its kin turn a place into a square: (x - first) * inverse
 * step, cut off, and held in the grid (signed). */
static __forceinline int32_t grid_hold(int32_t i, int32_t n)
{
    if (i < 0)
        i = 0;
    return i > n - 1 ? n - 1 : i;
}
static __forceinline int32_t grid_square(__m128 at, const float *first, const float *inverse)
{
    return _mm_cvttss_si32(NM_MUL(NM_SUB(at, NM_M(first)), NM_M(inverse)));
}

/* A box: x, y, z in the lower lanes. The box has often just been stored float by
 * float, so it is put together from 4-byte loads. */
typedef struct { __m128 lo, hi; } WorldBox;

/* A corner: x, y, z and 0. z by itself: what follows it in memory is the packed
 * normal, often a NaN as a float (and movlps with movhps becomes movsd, which
 * is SSE2). */
static __forceinline __m128 corner_load(const uint32_t *corner)
{
    const float *p = NM_F(*corner);
#if defined(_M_IX86)
    __m128 v = _mm_setzero_ps();
    NM_L(v, p);                              /* x and y */
    return _mm_movelh_ps(v, _mm_load_ss(p + 2));
#else
    return _mm_movelh_ps(_mm_unpacklo_ps(_mm_load_ss(p), _mm_load_ss(p + 1)), _mm_load_ss(p + 2));
#endif
}

/* Does the triangle's own box meet this one? On each axis some corner has to be
 * at or below the box's end and some corner at or above its start. The original
 * asks one after the other and leaves at the first no, a branch the processor
 * cannot foresee; here the nine floats are compared at once. The compares are
 * the original's: a NaN never counts. */
static __forceinline int tri_meets_box(const uint8_t *tri, const __m128 lo, const __m128 hi)
{
    const uint32_t *corner = (const uint32_t *)(tri + TRI_CORNERS);
    const __m128 a = corner_load(corner), b = corner_load(corner + 1), c = corner_load(corner + 2);
    const __m128 above = _mm_or_ps(_mm_or_ps(_mm_cmple_ps(lo, a), _mm_cmple_ps(lo, b)), _mm_cmple_ps(lo, c));
    const __m128 below = _mm_or_ps(_mm_or_ps(_mm_cmple_ps(a, hi), _mm_cmple_ps(b, hi)), _mm_cmple_ps(c, hi));
    return (_mm_movemask_ps(_mm_and_ps(above, below)) & 7) == 7;
}

/* The original lists the squares the box touches (WorldCollCell_GridCellsInBox,
 * 0x00101230) and then goes through their triangles. One square: its triangles
 * that meet the box. More: all of the first square's, whether they meet it or
 * not, then those of the others that do and are not in the answer yet; a mark
 * in the triangle says so, and is taken off at the end. */
typedef struct { int32_t x0, z0, x1, z1; } WorldSquares;

static __forceinline void cell_squares(WorldSquares *s, const float *grid, const float *box)
{
    const int32_t nx = ((const int32_t *)grid)[GRID_NX / 4], nz = ((const int32_t *)grid)[GRID_NZ / 4];
    __m128 x = _mm_setzero_ps(), z = x, to_x = x, to_z = x;
    NM_L(x, grid + GRID_X0 / 4);
    NM_L(z, grid + GRID_Z0 / 4);
    NM_L(to_x, grid + GRID_INV_X / 4);
    NM_L(to_z, grid + GRID_INV_Z / 4);
    s->x0 = grid_hold(_mm_cvttss_si32(NM_MUL(NM_SUB(NM_LD(box + 0), x), to_x)), nx);
    s->x1 = grid_hold(_mm_cvttss_si32(NM_MUL(NM_SUB(NM_LD(box + 3), x), to_x)), nx);
    s->z0 = grid_hold(_mm_cvttss_si32(NM_MUL(NM_SUB(NM_LD(box + 2), z), to_z)), nz);
    s->z1 = grid_hold(_mm_cvttss_si32(NM_MUL(NM_SUB(NM_LD(box + 5), z), to_z)), nz);
}

static __forceinline void world_box_load(WorldBox *b, const float *box)
{
    b->lo = _mm_movelh_ps(_mm_unpacklo_ps(NM_LD(box + 0), NM_LD(box + 1)), NM_LD(box + 2));
    b->hi = _mm_movelh_ps(_mm_unpacklo_ps(NM_LD(box + 3), NM_LD(box + 4)), NM_LD(box + 5));
}

/* The record of a triangle a few further on is fetched while this one is tested:
 * a list goes over the cell's records in rising order, some way apart. */
#define CELL_AHEAD 3
static __forceinline void cell_fetch_ahead(const uint8_t *tris, const uint16_t *list, uint32_t i, uint32_t n)
{
    const uint32_t k = i + CELL_AHEAD < n ? i + CELL_AHEAD : n - 1;     /* what lies behind the list is not read */
    _mm_prefetch((const char *)tris + list[k] * CTRI_SIZE, _MM_HINT_T0);
}

/* WorldCollCell_QueryBox (0x00101450, thiscall: cell; box, most, out). `most`
 * is not looked at by the original either. */
static uint32_t cell_query_box(uint32_t cell, const float *box_at, uint32_t out_va)
{
    const uint32_t tris_va = WU(cell, CELL_TRIANGLES), nx = WU(cell, CELL_GRID + GRID_NX);
    uint8_t *tris = NM_B(tris_va);
    const uint32_t *lists = NM_U(WU(cell, CELL_LISTS));     /* its index is signed: a grid without squares makes it -1 */
    uint32_t *out = NM_U(out_va), found = 0, i, n;
    const uint16_t *list;
    WorldSquares s;
    WorldBox box;
    int32_t x, z;

    cell_squares(&s, NM_F(cell + CELL_GRID), box_at);
    if (s.x0 > s.x1 || s.z0 > s.z1)
        return 0;
    world_box_load(&box, box_at);
    if (s.x0 == s.x1 && s.z0 == s.z1) {
        const uint32_t at = lists[(int32_t)(nx * (uint32_t)s.z0 + (uint32_t)s.x0)];
        if (!at)
            return 0;
        list = (const uint16_t *)NM_B(at);
        n = *list++;
        for (i = 0; i < n; i++) {
            const uint32_t offset = list[i] * CTRI_SIZE;
            cell_fetch_ahead(tris, list, i, n);
            if (tri_meets_box(tris + offset, box.lo, box.hi))
                out[found++] = tris_va + offset;
        }
        return found;
    }

    for (z = s.z0; z <= s.z1; z++) {
        const uint32_t *row = lists + (int32_t)(nx * (uint32_t)z);
        for (x = s.x0; x <= s.x1; x++) {
            if (!row[x])
                continue;
            list = (const uint16_t *)NM_B(row[x]);
            n = *list++;
            if (z == s.z0 && x == s.x0) {
                for (i = 0; i < n; i++) {
                    const uint32_t offset = list[i] * CTRI_SIZE;
                    tris[offset + CTRI_MARK] |= 1;
                    out[found++] = tris_va + offset;
                }
                continue;
            }
            for (i = 0; i < n; i++) {
                const uint32_t offset = list[i] * CTRI_SIZE;
                uint8_t *tri = tris + offset;
                cell_fetch_ahead(tris, list, i, n);
                if (!(tri[CTRI_MARK] & 1) && tri_meets_box(tri, box.lo, box.hi)) {
                    tri[CTRI_MARK] |= 1;
                    out[found++] = tris_va + offset;
                }
            }
        }
    }
    for (i = 0; i < found; i++)
        tris[out[i] - tris_va + CTRI_MARK] &= 0xFE;
    return found;
}

/* WorldCollCell_GridCellsInBox (0x00101230, thiscall: grid; box, most, out):
 * the squares' numbers, row by row; how many. */
static uint32_t grid_cells_in_box(uint32_t grid, const float *box, uint32_t *out)
{
    const uint32_t nx = WU(grid, GRID_NX);
    uint32_t found = 0;
    WorldSquares s;
    int32_t x, z;
    cell_squares(&s, NM_F(grid), box);
    for (z = s.z0; z <= s.z1; z++)
        for (x = s.x0; x <= s.x1; x++)
            out[found++] = nx * (uint32_t)z + (uint32_t)x;
    return found;
}

/* AABB_Contains (0x000F1B20, cdecl: outer, inner). */
static __forceinline int AABB_Contains(const float *outer, const float *inner)
{
    return _mm_comige_ss(NM_LD(inner + 0), NM_LD(outer + 0)) && _mm_comige_ss(NM_LD(inner + 1), NM_LD(outer + 1))
        && _mm_comige_ss(NM_LD(inner + 2), NM_LD(outer + 2)) && _mm_comige_ss(NM_LD(outer + 3), NM_LD(inner + 3))
        && _mm_comige_ss(NM_LD(outer + 4), NM_LD(inner + 4)) && _mm_comige_ss(NM_LD(outer + 5), NM_LD(inner + 5));
}

/* The same against a cell, whose box has no end upwards and downwards: the
 * lowest and the highest float there, so only an infinity or a NaN in y says
 * no. That is asked of the bits. */
static __forceinline int cell_contains(const float *grid, const float *box)
{
    __m128 t = _mm_setzero_ps();
    if ((nm_bits(box + 1) << 1) >= 0xFF000000u || (nm_bits(box + 4) << 1) >= 0xFF000000u) {
        if (!_mm_comige_ss(NM_LD(box + 1), NM_LD(&NM_K(K_FLOAT_LOWEST)))
            || !_mm_comige_ss(NM_LD(&NM_K(K_FLOAT_MOST)), NM_LD(box + 4)))
            return 0;
    }
    NM_L(t, grid + GRID_X0 / 4);
    if (!_mm_comige_ss(NM_LD(box + 0), t))
        return 0;
    NM_L(t, grid + GRID_Z0 / 4);
    if (!_mm_comige_ss(NM_LD(box + 2), t))
        return 0;
    NM_L(t, grid + GRID_X1 / 4);
    if (!_mm_comige_ss(t, NM_LD(box + 3)))
        return 0;
    NM_L(t, grid + GRID_Z1 / 4);
    return _mm_comige_ss(t, NM_LD(box + 5));
}

/* CWCStreamWorldGame_FindCell (0x00101150, thiscall: grid; id): the entry of a
 * square, by halves over the table's rising ids; 0 without one. */
static uint32_t stream_find_cell(uint32_t world, uint32_t id)
{
    const uint32_t entries = WU(world, SCW_ENTRIES);
    int32_t lo = 0, hi = (int32_t)WU(world, SCW_ENTRY_COUNT) - 1;
    if (hi < 0)
        return 0;
    do {
        const int32_t mid = (lo + hi) >> 1;
        const uint32_t entry = entries + (uint32_t)mid * SCE_SIZE, at = WU(entry, SCE_ID);
        if (at < id)
            lo = mid + 1;
        else if (at == id)
            return entry;
        else
            hi = mid - 1;
    } while (lo <= hi);
    return 0;
}

uint32_t CWCStreamWorldGame_QueryBox(uint32_t world, const float *box, uint32_t out)
{
    const uint32_t current = WU(world, SCW_CURRENT);
    const uint32_t cell = current && WU(WU(current, SCE_USERS), SCU_STATE) == SCU_LOADED ? WU(current, SCE_CELL) : 0;
    const int forced = WB(world, SCW_FORCED) != 0;

    if (cell) {
        if (cell_contains(NM_F(cell + CELL_GRID), box))
            return cell_query_box(cell, box, out);
        if (forced) {
            /* a message to the title's log, and the answer as far as the cell goes */
            W_PUSH(0x0049CEECu);
            world_call_slot(0x0056F694u, 0x34 / 4, 1, 0x00101915u);
            return cell_query_box(cell, box, out);
        }
    } else if (forced) {
        return 0;
    }
    /* the square under the middle of the box */
    {
        const float *grid = NM_F(world + SCW_GRID);
        const __m128 half = NM_LD(&NM_K(NM_HALF));
        const __m128 mx = NM_MUL(NM_ADD(NM_LD(box + 0), NM_M(box + 3)), half);
        const __m128 mz = NM_MUL(NM_ADD(NM_LD(box + 5), NM_M(box + 2)), half);
        const int32_t nx = ((const int32_t *)grid)[GRID_NX / 4];
        const int32_t x = grid_hold(grid_square(mx, grid + GRID_X0 / 4, grid + GRID_INV_X / 4), nx);
        const int32_t z = grid_hold(grid_square(mz, grid + GRID_Z0 / 4, grid + GRID_INV_Z / 4),
                                    ((const int32_t *)grid)[GRID_NZ / 4]);
        const uint32_t entry = stream_find_cell(world, (uint32_t)(nx * z + x));
        if (!entry || WU(WU(entry, SCE_USERS), SCU_STATE) != SCU_LOADED || !WU(entry, SCE_CELL))
            return 0;
        WU(world, SCW_CURRENT) = entry;
        return cell_query_box(WU(entry, SCE_CELL), box, out);
    }
}

#define WORLD_POLYS_MOST 10000              /* what the title says the list holds */

uint32_t World_QueryBox(const float *box, uint32_t out)
{
    const uint32_t accessor = WU(G_POLY_ACCESSOR, 0);
    if (WU(WU(accessor, 0), 4) == F_STREAM_QUERY)
        return CWCStreamWorldGame_QueryBox(accessor, box, out);
    {
        uint32_t box_va, count;
        g_esp -= 0x18;
        box_va = g_esp;
        memcpy(NM_F(box_va), box, 0x18);
        W_PUSH(out);
        W_PUSH(WORLD_POLYS_MOST);
        W_PUSH(box_va);
        count = world_call_slot(accessor, 1, 3, 0x000B15C5u);
        g_esp = box_va + 0x18;
        return count;
    }
}

/* While a car is worked on, the world answers from the cell the car is in
 * (0x00101190, thiscall: world; forced, entry). */
static __forceinline void world_force_cell(uint32_t world, uint32_t forced, uint32_t entry)
{
    WB(world, SCW_FORCED) = (uint8_t)forced;
    WU(world, SCW_CURRENT) = entry;
}

/* ---- the cells around a car, and their loading ----------------------------- */

W_GUEST(sub_000431D0_gen);

/* WorldCollUser_UpdateCells (0x000431D0, thiscall: a car's WCU_). A car that
 * stays over its square is done: that is nearly every call. A new square is the
 * lifted code's: it says which cells to load and which to let go. */
static __forceinline int world_user_stays(uint32_t user)
{
    const uint32_t world = WU(G_COLL_WORLD, 0);
    const float *grid, *at;
    __m128 px = _mm_setzero_ps(), pz = px;
    int32_t x, z, nx;
    if (!world)
        return 1;
    grid = NM_F(world + SCW_GRID);
    at = NM_F(WU(user, WCU_CAR) + GCAR_BODY + CAR_FRAME);
    NM_L(px, at + 0);
    NM_L(pz, at + 2);
    nx = ((const int32_t *)grid)[GRID_NX / 4];
    x = grid_hold(grid_square(px, grid + GRID_X0 / 4, grid + GRID_INV_X / 4), nx);
    z = grid_hold(grid_square(pz, grid + GRID_Z0 / 4, grid + GRID_INV_Z / 4), ((const int32_t *)grid)[GRID_NZ / 4]);
    return (uint32_t)(nx * z + x) == WU(user, WCU_ID);
}

static __forceinline void WorldCollUser_UpdateCells(uint32_t user)
{
    if (!world_user_stays(user))
        world_call0(sub_000431D0_gen, user);
}

W_GUEST(sub_00101D50);
static void world_call_FreeCell(uint32_t world, uint32_t entry)
{
    world_call1(sub_00101D50, world, entry);
}
W_GUEST(sub_00101E60);
static void world_call_BeginLoadCell(uint32_t world, uint32_t entry)
{
    world_call1(sub_00101E60, world, entry);
}

/* CWCStreamWorldGame_Update (0x00101F60, thiscall: world): entries whose users
 * changed: without a user the cell goes, with one it is loaded. The second
 * pass, for the loading, only if the first saw an entry for it. */
static void stream_update(uint32_t world)
{
    uint32_t i, load = 0;
    for (i = 0; i < WU(world, SCW_ENTRY_COUNT); i++) {
        const uint32_t entry = WU(world, SCW_ENTRIES) + i * SCE_SIZE, users = WU(entry, SCE_USERS);
        if (!WB(users, SCU_CHANGED))
            continue;
        if (WU(users, SCU_COUNT)) {
            load = 1;
            continue;
        }
        WB(users, SCU_CHANGED) = 0;
        if (WU(users, SCU_STATE) == SCU_LOADED) {
            world_call_FreeCell(world, entry);
            load = 1;                       /* guest code ran: look again */
        }
    }
    if (!load)
        return;
    for (i = 0; i < WU(world, SCW_ENTRY_COUNT); i++) {
        const uint32_t entry = WU(world, SCW_ENTRIES) + i * SCE_SIZE, users = WU(entry, SCE_USERS);
        if (!WB(users, SCU_CHANGED))
            continue;
        WB(users, SCU_CHANGED) = 0;
        if (WU(users, SCU_COUNT) && WU(users, SCU_STATE) == 0)
            world_call_BeginLoadCell(world, entry);
    }
}

/* ---- spheres about bodies --------------------------------------------------- */

#define WORLD_OBJECTS_MOST 512
#define WORLD_CARS_MOST    16

/* Bodies side by side, to test one against four at a time. The original asks
 * both bodies of a pair whether they rest (slot 1 of their class), then
 * compares the spheres about them (0x000FB930); nearly every pair ends there.
 * A body of another class than these two gets a sphere without end and counts as
 * awake: its pairs all go to Bodies_Collide. */
typedef struct {
    uint32_t n, awake;                      /* bodies, and how many of them do not rest */
    uint32_t body[WORLD_OBJECTS_MOST];
    uint8_t up[WORLD_OBJECTS_MOST];         /* 1: does not rest */
    __m128 x[WORLD_OBJECTS_MOST / 4], y[WORLD_OBJECTS_MOST / 4], z[WORLD_OBJECTS_MOST / 4], r[WORLD_OBJECTS_MOST / 4];
} WorldSpheres;

static WorldSpheres world_objects, world_cars;

static __forceinline void sphere_set(WorldSpheres *s, uint32_t i, uint32_t body)
{
    const uint32_t *b = NM_U(body);
    const uint32_t *slots = NM_U(b[0]);
    const uint32_t rests = slots[1];
    const uint32_t up = rests != F_MAY_REST || !b[BODY_ASLEEP / 4];
    s->body[i] = body;
    ((uint32_t *)s->x)[i] = b[CAR_FRAME / 4 + 0];
    ((uint32_t *)s->y)[i] = b[CAR_FRAME / 4 + 1];
    ((uint32_t *)s->z)[i] = b[CAR_FRAME / 4 + 2];
    ((uint32_t *)s->r)[i] = rests == F_MAY_REST || rests == F_NEVER_RESTS ? b[CAR_RADIUS / 4] : 0x7F800000u;
    s->up[i] = (uint8_t)up;
    s->awake += up | (slots[7] != F_BODY_TRACK);        /* its own way against the track: always asked */
}

/* The lanes behind the last body: zeros, not what was there before. */
static __forceinline void spheres_end(WorldSpheres *s, uint32_t n)
{
    uint32_t i;
    s->n = n;
    for (i = n; i & 3; i++)
        ((uint32_t *)s->x)[i] = ((uint32_t *)s->y)[i] = ((uint32_t *)s->z)[i] = ((uint32_t *)s->r)[i] = 0;
}

/* The first body from i on whose sphere touches sphere a, or the count. The
 * arithmetic is 0x000FB930's, in every lane: (x x + y y) + z z against the
 * square of the sum of the radii; a NaN does not touch. */
static uint32_t spheres_next(const WorldSpheres *s, uint32_t i, const __m128 a[4])
{
    uint32_t k = i / 4;
    int skip = (0xF << (i & 3)) & 0xF;
    const __m128 ax = a[0], ay = a[1], az = a[2], ar = a[3];
    for (; k * 4 < s->n; k++, skip = 0xF) {
        const __m128 x = _mm_sub_ps(ax, s->x[k]), y = _mm_sub_ps(ay, s->y[k]), z = _mm_sub_ps(az, s->z[k]);
        const __m128 r = _mm_add_ps(ar, s->r[k]);
        const __m128 d = _mm_add_ps(_mm_add_ps(_mm_mul_ps(x, x), _mm_mul_ps(y, y)), _mm_mul_ps(z, z));
        int m = _mm_movemask_ps(_mm_cmple_ps(d, _mm_mul_ps(r, r))) & skip;
        if (m) {
            uint32_t j = k * 4;
            for (; !(m & 1); m >>= 1)
                j++;
            return j < s->n ? j : s->n;
        }
    }
    return s->n;
}

static __forceinline void sphere_get(__m128 a[4], const WorldSpheres *s, uint32_t i)
{
    a[0] = _mm_load_ps1((const float *)s->x + i);
    a[1] = _mm_load_ps1((const float *)s->y + i);
    a[2] = _mm_load_ps1((const float *)s->z + i);
    a[3] = _mm_load_ps1((const float *)s->r + i);
}

static void world_objects_gather(void)
{
    const uint32_t n = WU(OBJLIST, OBJLIST_COUNT), *items = NM_U(WU(OBJLIST, OBJLIST_ITEMS));
    uint32_t i;
    world_objects.awake = 0;
    for (i = 0; (int32_t)i < (int32_t)n; i++)
        sphere_set(&world_objects, i, items[i]);
    spheres_end(&world_objects, i);
}

static void world_cars_gather(uint32_t race)
{
    const uint32_t n = WU(race, RACE_CAR_COUNT), *items = NM_U(WU(race, RACE_CAR_ITEMS));
    uint32_t i;
    world_cars.awake = 0;
    for (i = 0; i < n; i++)
        sphere_set(&world_cars, i, WU(items[i], DRV_CAR) + GCAR_BODY);
    spheres_end(&world_cars, n);
}

/* ---- the loose objects ------------------------------------------------------ */

/* CCollObj_Integrate (0x000F4300) finds nothing to do: the object rests, no
 * timer of it runs and it has nothing to give up. */
static __forceinline int object_idle(const uint32_t *o)
{
    return o[BODY_ASLEEP / 4] && !o[OBJ_TIMER_KIND / 4] && !o[OBJ_TIMER_ON / 4] && !o[OBJ_TO_GIVE_UP / 4]
        && NM_U(o[0])[1] == F_MAY_REST;
}

/* The five lines of an object that are read of one that rests. */
static __forceinline void object_prefetch(uint32_t object)
{
    const char *o = (const char *)NM_B(object);
    _mm_prefetch(o, _MM_HINT_T0);
    _mm_prefetch(o + CAR_RADIUS, _MM_HINT_T0);
    _mm_prefetch(o + BODY_ASLEEP, _MM_HINT_T0);
    _mm_prefetch(o + OBJ_TIMER_KIND, _MM_HINT_T0);
    _mm_prefetch(o + OBJ_TO_GIVE_UP, _MM_HINT_T0);
}

void CCollObjList_Integrate(uint32_t list, const float *dt)
{
    const uint32_t step = nm_bits(dt);
    uint32_t i;
    for (i = 0; (int32_t)i < (int32_t)WU(list, OBJLIST_COUNT); i++) {
        const uint32_t *items = NM_U(WU(list, OBJLIST_ITEMS));
        if (!object_idle(NM_U(items[i])))
            world_call_IntegrateObject(items[i], step);
    }
}

/* CCollObjList_Integrate of the list there is, with the spheres gathered on the
 * way. If an object had something to do, they are gathered once it is done. */
static void world_objects_step(uint32_t dt)
{
    uint32_t i, busy = 0;
    world_objects.awake = 0;
    for (i = 0; (int32_t)i < (int32_t)WU(OBJLIST, OBJLIST_COUNT); i++) {
        const uint32_t *items = NM_U(WU(OBJLIST, OBJLIST_ITEMS));
        const uint32_t object = items[i];
        if ((int32_t)(i + 2) < (int32_t)WU(OBJLIST, OBJLIST_COUNT))
            object_prefetch(items[i + 2]);
        if (object_idle(NM_U(object))) {
            sphere_set(&world_objects, i, object);
        } else {
            busy = 1;
            world_call_IntegrateObject(object, dt);
        }
    }
    spheres_end(&world_objects, i);
    if (busy)
        world_objects_gather();
}

/* ---- the step of the physics -------------------------------------------------- */

/* CPlayerContext +0x9C: the time since a driver last touched each other one,
 * 2 seconds more (0x00076A70, thiscall: context; the other driver). */
static __forceinline void world_note_touch(uint32_t driver, uint32_t other)
{
    float *t = NM_F(WU(driver, DRV_CONTEXT) + CTX_LAST_TOUCH) + WU(other, DRV_INDEX);
    NM_ST(t, NM_ADD(NM_LD(t), NM_M(&NM_K(NM_TWO))));
}

/* Cars against cars. A pair apart ends in Bodies_Collide without a trace, so
 * only the others get there; after a contact the places are read again. */
static void world_cars_collide(uint32_t race, uint32_t dt, uint32_t tick)
{
    const uint32_t *items = NM_U(WU(race, RACE_CAR_ITEMS));
    const uint32_t n = WU(race, RACE_CAR_COUNT);
    __m128 a[4];
    uint32_t i, j;
    world_cars_gather(race);
    for (i = 0; i + 1 < n; i++) {
        sphere_get(a, &world_cars, i);
        for (j = spheres_next(&world_cars, i + 1, a); j < n; j = spheres_next(&world_cars, j + 1, a)) {
            const uint32_t ca = WU(items[i], DRV_CAR), cb = WU(items[j], DRV_CAR);
            if (WU(ca, GCAR_NO_CONTACT) || WU(cb, GCAR_NO_CONTACT))
                continue;
            if (!world_call_CollideBodies(ca + GCAR_BODY, cb + GCAR_BODY, dt, tick))
                continue;                   /* it moves nothing then */
            WU(ca, GCAR_TOUCHED) = 1;
            WU(cb, GCAR_TOUCHED) = 1;
            world_note_touch(items[j], items[i]);
            world_note_touch(items[i], items[j]);
            world_cars_gather(race);
            sphere_get(a, &world_cars, i);
        }
    }
}

/* Each car against the loose objects, then these against each other. */
static void world_objects_collide(uint32_t race, uint32_t dt, uint32_t tick)
{
    const uint32_t *items = NM_U(WU(race, RACE_CAR_ITEMS));
    const uint32_t n = WU(race, RACE_CAR_COUNT);
    WorldSpheres *s = &world_objects;
    __m128 a[4];
    uint32_t i, j;

    world_cars_gather(race);
    for (i = 0; i < n; i++) {
        const uint32_t body = world_cars.body[i];
        uint8_t before;
        sphere_get(a, &world_cars, i);
        j = spheres_next(s, 0, a);
        if (j >= s->n)
            continue;
        before = WB(body, BODY_BY_OBJECTS);
        WB(body, BODY_BY_OBJECTS) = 1;
        for (; j < s->n; j = spheres_next(s, j + 1, a)) {
            if (world_call_CollideBodies(body, s->body[j], dt, tick)) {
                world_objects_gather();     /* pushed apart: both moved */
                world_cars_gather(race);
                sphere_get(a, &world_cars, i);
            }
        }
        WB(body, BODY_BY_OBJECTS) = before;
    }

    for (i = 0; s->awake && i + 1 < s->n; i++) {
        sphere_get(a, s, i);
        for (j = spheres_next(s, i + 1, a); j < s->n; j = spheres_next(s, j + 1, a)) {
            if (!s->up[i] && !s->up[j])
                continue;
            if (world_call_CollideBodies(s->body[i], s->body[j], dt, tick)) {
                world_objects_gather();
                sphere_get(a, s, i);
            }
        }
    }
}

/* No NaN in what tyre_ground.c reads of a car, the fields its own entries ask
 * (ground_car_ok there); with one the call goes through such an entry. `all` 0
 * leaves out what is no state but the car's build: nothing writes that between
 * the two times it is asked here. */
static int world_car_plain(uint32_t body, int all)
{
    int k;
    if (!nm_no_nan(NM_F(body + CAR_FRAME), 15) || !nm_no_nan(NM_F(body + CAR_WHEEL_STEER), 1))
        return 0;
    for (k = 0; k < 4; k++) {
        const float *w = NM_F(body + CAR_WHEELS + k * WH_SIZE);
        if (!nm_no_nan(w + WH_HEIGHT / 4, 1) || !nm_no_nan(w + WH_STEER / 4, 2) || !nm_no_nan(w + WH_BUMP / 4, 1)
            || !nm_no_nan(w + WH_HEIGHT_MIN / 4, 3))
            return 0;
        if (all && (!nm_no_nan(w + WH_HUB_DROP / 4, 1) || !nm_no_nan(w + WH_RADIUS / 4, 1)
                    || !nm_no_nan(w + WH_ARM_X / 4, 7) || !nm_no_nan(w + WH_PIN_AXIS / 4, 9)))
            return 0;
    }
    return 1;
}

/* A car against the track: the triangles about it, once for the body, the
 * tyres and the plane under the car. polys: guest memory for the list. */
static __forceinline void world_car_on_track(uint32_t body, const float *dt, uint32_t ground_plane, uint32_t polys)
{
    __declspec(align(8)) float box[8];
    uint32_t count, slots;
    int asked = 0;
    Body_GetAabb(body, box);
    count = World_QueryBox(box, polys);
    slots = WU(body, BODY_VTABLE);
    if (WU(slots, 8 * 4) != F_CAR_TRACK) {
        W_PUSH(nm_bits(dt));
        W_PUSH(count);
        W_PUSH(polys);
        world_call_slot(body, 8, 3, 0x000B15E1u);
    } else if (world_car_plain(body, 1)) {
        asked = 1;
        nm_x87_enter();                     /* guest code may have run */
        CCarDynamics_CollideWithWorld(body, polys, count, dt);
    } else {
        world_call_CollideCarWithTrack(body, polys, count, nm_bits(dt));
    }
    if (ground_plane & 0xFF) {
        if (world_car_plain(body, !asked)) {
            nm_x87_enter();                 /* guest code ran */
            CCarDynamics_UpdateGroundPlane(body, polys, count);
        } else {
            world_call_UpdateGroundPlane(body, polys, count);
        }
    }
}

int World_CanStep(uint32_t race)
{
    const uint32_t *items = NM_U(WU(race, RACE_CAR_ITEMS));
    const uint32_t n = WU(race, RACE_CAR_COUNT);
    uint32_t i;
    if (n > WORLD_CARS_MOST || WU(OBJLIST, OBJLIST_COUNT) > WORLD_OBJECTS_MOST)
        return 0;
    for (i = 0; i < n; i++)
        if ((int32_t)WU(items[i], DRV_KIND) > DRV_KIND_LAST_HERE || !WU(items[i], DRV_CAR))
            return 0;
    return 1;
}

/* The cars by themselves, the objects by themselves, contacts between bodies,
 * then each against the track. */
void Physics_Step(uint32_t race, const float *dt, uint32_t ground_plane, uint32_t tick)
{
    const uint32_t *items = NM_U(WU(race, RACE_CAR_ITEMS));
    const uint32_t n = WU(race, RACE_CAR_COUNT), step = nm_bits(dt), sp = g_esp;
    const uint32_t collide = WB(race, RACE_COLLISIONS);
    uint32_t i;

    for (i = 0; i < n; i++) {
        const uint32_t car = WU(items[i], DRV_CAR), cells = WU(car, GCAR_CELLS), world = WU(G_COLL_WORLD, 0);
        if (cells && world)
            world_force_cell(world, 1, WU(cells, WCU_ENTRY));
        world_call_StepCar(car + GCAR_BODY, step);
        if (world)
            world_force_cell(world, 0, 0);
    }
    world_objects_step(step);
    if (!collide)
        return;

    world_cars_collide(race, step, tick);
    if (!WU(G_NO_LOOSE_CONTACT, 0))
        world_objects_collide(race, step, tick);

    g_esp = sp - (WORLD_POLYS_MOST * 4 + 0x20);     /* the list is for guest code too */
    for (i = 0; i < n; i++) {
        const uint32_t car = WU(items[i], DRV_CAR), cells = WU(car, GCAR_CELLS), world = WU(G_COLL_WORLD, 0);
        if (cells && world)
            world_force_cell(world, 1, WU(cells, WCU_ENTRY));
        world_car_on_track(car + GCAR_BODY, dt, ground_plane, g_esp + 0x10);
        if (cells && world)
            world_force_cell(world, 0, 0);
    }
    g_esp = sp;
    for (i = 0; world_objects.awake && (int32_t)i < (int32_t)WU(OBJLIST, OBJLIST_COUNT); i++) {
        const uint32_t object = NM_U(WU(OBJLIST, OBJLIST_ITEMS))[i], *slots = NM_U(WU(object, BODY_VTABLE));
        if (slots[7] != F_BODY_TRACK) {
            W_PUSH(step);
            world_call_slot(object, 7, 1, 0x000B1666u);
        } else if (slots[1] != F_MAY_REST || !WU(object, BODY_ASLEEP)) {
            world_call_CollideObjectWithTrack(object, step);
        }
    }
}

/* ---- a tick of the race ------------------------------------------------------- */

W_GUEST(sub_000771A0);
static void world_call_UpdateContext(uint32_t context, uint32_t driver, uint32_t dt)
{
    world_call2(sub_000771A0, context, driver, dt);
}
W_GUEST(sub_000DCA20);
static void world_call_ProcessInputs(uint32_t body, uint32_t dt)
{
    world_call1(sub_000DCA20, body, dt);
}
W_GUEST(sub_00073780);
static void world_call_ReadPad(uint32_t driver, uint32_t input)
{
    world_call1(sub_00073780, driver, input);
}
W_GUEST(sub_002278F0);
static void world_call_LineQueueAdd(uint32_t queue, uint32_t what)
{
    world_call1(sub_002278F0, queue, what);
}
W_GUEST(sub_00227590);
static uint32_t world_call_LineQueueTakeNext(uint32_t queue)
{
    return world_call0(sub_00227590, queue);
}

/* ReplayManager_Get (0x000BF650, cdecl): the one there is; made at the first
 * call, which is the lifted code's. */
W_GUEST(sub_000BF650);
static __forceinline uint32_t world_replay_manager(void)
{
    const uint32_t m = WU(G_REPLAY_OBJECT, 0);
    return m ? m : world_call0(sub_000BF650, 0);
}
W_GUEST(sub_000AF490);
static void world_call_UpdateReplay(uint32_t race, uint32_t a, uint32_t now, uint32_t dt, uint32_t time, uint32_t first, uint32_t tick)
{
    W_PUSH(tick);
    W_PUSH(first);
    W_PUSH(time);
    W_PUSH(dt);
    world_call2(sub_000AF490, race, a, now);
}
W_GUEST(sub_00040D60);
static void world_call_UpdateAfterStep(uint32_t car, uint32_t dt)
{
    world_call1(sub_00040D60, car, dt);
}

/* Is this the driver whose place a ghost takes (0x000684C0)? */
static __forceinline int driver_is_ghost(uint32_t driver)
{
    return WU(G_GHOST_DRIVER_ON, 0) && WU(G_GHOST_DRIVER, 0) == driver;
}

/* CCar_IsHumanDriven (0x00072660, thiscall: driver). */
static int driver_is_human(uint32_t driver)
{
    const uint32_t kind = WU(driver, DRV_KIND), second = WU(driver, DRV_CONTROLLER2);
    uint32_t replay;
    if (kind == 1)
        return 1;
    if (kind == 2 || kind == 3 || kind == 4)
        return 0;
    if (!second)
        return !world_cast(WU(driver, DRV_CONTROLLER), CLASS_CONTROLLER, CLASS_SECOND);
    replay = world_cast(second, CLASS_SECOND, CLASS_SECOND_REPLAY);
    if (replay && WB(replay, 0x30))
        return 1;
    return !WB(WU(driver, DRV_CONTROLLER2), 0x2C);
}

/* The pad a controller reads through the input object, and that player's record
 * of force feedback (0x00065550, thiscall: input; pad, player). */
static __forceinline void input_set_pad(uint32_t input, uint32_t pad, uint32_t player)
{
    WU(input, INPUT_PAD) = pad;
    WU(input, INPUT_PLAYER) = player;
    WU(input, INPUT_FEEDBACK) = player && pad != 0xFFFFFFFFu ? WU(player, 4) * 0x78 + G_FEEDBACK : 0;
}

/* Race_UpdateDriver (0x000B0610, thiscall, ecx
 * not used: driver, input, dt, time, first): the driver's controllers, which set
 * what the car's step takes as input. One with a person at the pad takes his
 * once, in the first tick, for the time of all. */
static void Race_UpdateDriver(uint32_t driver, uint32_t input, uint32_t dt, uint32_t time, uint32_t first)
{
    const uint32_t controller = WU(driver, DRV_CONTROLLER), second = WU(driver, DRV_CONTROLLER2);
    if (controller && !driver_is_ghost(driver)) {
        uint32_t body;
        if ((first & 0xFF) || !world_cast(controller, CLASS_CONTROLLER, CLASS_REMOTE)) {
            const uint32_t pad = WU(input, INPUT_PAD);
            uint32_t kind = WU(driver, DRV_KIND);
            if (kind == 0 || kind == 3) {
                const uint32_t player = WU(driver, DRV_PLAYER);
                input_set_pad(input, player, player == 0xFFFFFFFFu ? 0 : player * 12 + G_PLAYERS);
            }
            W_PUSH(input);
            world_call_slot(controller, 3, 1, 0x000B06AEu);
            kind = WU(driver, DRV_KIND);
            if (kind == 0 || kind == 3) {
                world_call_ReadPad(driver, input);
                input_set_pad(input, pad, 0);
            }
        }
        if (second) {
            W_PUSH(input);
            world_call_slot(second, 3, 1, 0x000B06DCu);
        }
        body = WU(driver, DRV_CAR) + GCAR_BODY;
        if (!driver_is_human(driver) && WU(driver, DRV_KIND) != 1)
            world_call_ProcessInputs(body, dt);
        else if (first & 0xFF)
            world_call_ProcessInputs(body, time);
    }
    WB(WU(driver, DRV_CONTEXT), 1) = 0;
}

/* The lifted form takes the ticks that write telemetry, and a driver outside
 * the nine places. */
static int drivers_can_update(uint32_t race)
{
    const uint32_t *items = NM_U(WU(race, RACE_CAR_ITEMS));
    const uint32_t n = WU(race, RACE_CAR_COUNT);
    uint32_t i;
    if (WB(WU(G_RECORDER, 0), 0xC))
        return 0;
    for (i = 0; i < n; i++)
        if (WU(items[i], DRV_SLOT) >= DRV_SLOTS)
            return 0;
    return 1;
}

static __forceinline void driver_let_think(uint32_t driver, uint8_t on)
{
    const uint32_t controller = WU(driver, DRV_CONTROLLER), second = WU(driver, DRV_CONTROLLER2);
    if (controller)
        WB(controller, CTL_THINKS) = on;
    if (second)
        WB(second, CTL_THINKS) = on;
}

/* Race_UpdateDrivers (0x000B0730, thiscall: race; input, dt, time, first): their
 * contexts and predictions, then the drivers: first those whose controllers
 * think in this tick, then whom the racing line's queue names, then the rest.
 * All but RACE_THINK_MOST rest, by turns. */
static void Race_UpdateDrivers(uint32_t race, uint32_t input, const float *dt_at, uint32_t time, uint32_t first)
{
    const uint32_t dt = nm_bits(dt_at);
    uint8_t done[DRV_SLOTS] = { 0 };
    uint32_t i, n, driver;
#define DRIVERS    WU(race, RACE_CAR_COUNT)
#define DRIVER(i)  NM_U(WU(race, RACE_CAR_ITEMS))[i]

    world_replay_manager();
    for (i = 0; i < DRIVERS; i++) {
        driver = DRIVER(i);
        world_call_UpdateContext(WU(driver, DRV_CONTEXT), driver, dt);
    }
    if (DRIVERS > 1) {
        nm_x87_enter();
        for (i = 0; i < DRIVERS; i++) {
            driver = DRIVER(i);
            if (WB(driver, DRV_LINE))
                CPlayerContext_UpdateLinePrediction(WU(driver, DRV_CONTEXT), dt_at);
        }
    }
    n = DRIVERS;
    for (i = 0; i < n; i++)
        driver_let_think(DRIVER(i), 1);
    if ((int32_t)n > (int32_t)WU(race, RACE_THINK_MOST)) {
        const uint32_t rest = n - WU(race, RACE_THINK_MOST), next = WU(race, RACE_THINK_NEXT);
        for (i = 0; (int32_t)i < (int32_t)rest; i++)
            driver_let_think(DRIVER((next + i) % n), 0);
        WU(race, RACE_THINK_NEXT) = (uint32_t)((int32_t)(next + rest) % (int32_t)n);
    }

    WU(G_LINE_BUDGET, 0) = 0;               /* 0x00225A60 */
    world_call_LineQueueAdd(G_LINE_QUEUE, 0);
    for (i = 0; i < DRIVERS; i++) {
        driver = DRIVER(i);
        if (!done[WU(driver, DRV_SLOT)] && WU(driver, DRV_CONTROLLER) && WB(WU(driver, DRV_CONTROLLER), CTL_THINKS)) {
            Race_UpdateDriver(driver, input, dt, time, first);
            done[WU(driver, DRV_SLOT)] = 1;
        }
    }
    while ((driver = world_call_LineQueueTakeNext(G_LINE_QUEUE)) != 0) {
        if (!done[WU(driver, DRV_SLOT)]) {
            Race_UpdateDriver(driver, input, dt, time, first);
            done[WU(driver, DRV_SLOT)] = 1;
        }
    }
    for (i = 0; i < DRIVERS; i++) {
        driver = DRIVER(i);
        if (!done[WU(driver, DRV_SLOT)])
            Race_UpdateDriver(driver, input, dt, time, first);
    }
}

W_GUEST(sub_000B0730_gen);
static void world_lifted_UpdateDrivers(uint32_t race, uint32_t input, uint32_t dt, uint32_t time, uint32_t first)
{
    W_PUSH(first);
    W_PUSH(time);
    world_call2(sub_000B0730_gen, race, input, dt);
}
W_GUEST(sub_000B0F60_gen);
static void world_lifted_Step(uint32_t race, uint32_t now, uint32_t dt, uint32_t ground_plane, uint32_t tick)
{
    W_PUSH(tick);
    W_PUSH(ground_plane);
    world_call2(sub_000B0F60_gen, race, now, dt);
}

void Race_UpdateSimulation(uint32_t race, uint32_t input, uint32_t now, const float *dt_at, uint32_t time,
                           uint32_t first, uint32_t last, uint32_t tick)
{
    const uint32_t dt = nm_bits(dt_at);
    uint32_t i;
    for (i = 0; i < DRIVERS; i++) {
        const uint32_t cells = WU(WU(DRIVER(i), DRV_CAR), GCAR_CELLS);
        if (cells)
            WorldCollUser_UpdateCells(cells);
    }
    if (drivers_can_update(race))
        Race_UpdateDrivers(race, input, dt_at, time, first);
    else
        world_lifted_UpdateDrivers(race, input, dt, time, first);
    world_call_UpdateReplay(race, input, now, dt, time, first, tick);
    if (World_CanStep(race) && nm_no_nan(dt_at, 1))
        Physics_Step(race, dt_at, last, tick);
    else
        world_lifted_Step(race, now, dt, last, tick);
    for (i = 0; i < DRIVERS; i++)
        world_call_UpdateAfterStep(WU(DRIVER(i), DRV_CAR), dt);
}

W_GUEST(sub_0003FF60);
static void world_call_UpdatePerFrame(uint32_t car, uint32_t time)
{
    world_call1(sub_0003FF60, car, time);
}
W_GUEST(sub_000E5790);
static void world_call_UpdateDrafting(uint32_t race)    /* cdecl */
{
    W_PUSH(race);
    world_call0(sub_000E5790, g_ecx);
    g_esp += 4;
}

/* An unsigned 32-bit integer on the x87: loaded as signed, then 2^32 more. */
static __forceinline double world_from_uint(uint32_t v)
{
    const double d = (double)(int32_t)v;
    return (int32_t)v < 0 ? RECOMP_FP_PC(d + (double)NM_K(K_TWO_POW_32)) : d;
}

/* The race's own calls before and after its ticks: slots 27 and 28. */
static __forceinline void race_call_around(uint32_t race, uint32_t slot, uint32_t input, uint32_t now, uint32_t time, uint32_t back)
{
    W_PUSH(time);
    W_PUSH(now);
    W_PUSH(input);
    world_call_slot(race, slot, 3, back);
}

void Race_RunTicks(uint32_t race)
{
    /* the original's frame, for whoever looks from below: four registers, 0x40
     * bytes, the return address, then the arguments */
    enum { FRAME = 0x50, S_TICKS = 0x18, S_TICK = 0x13, S_INPUT = 0x54, S_NOW = 0x58, S_TIME = 0x5C };
    const uint32_t entry = g_esp;
    uint32_t sp, i, ticks, input, now, time;
    const float *time_at;
    float dt, base;
    uint32_t start;
    double v;

    nm_x87_enter();
    g_esp = sp = entry - FRAME;
    WU(sp, 0) = g_edi;
    WU(sp, 4) = g_esi;
    WU(sp, 8) = g_ebp;
    WU(sp, 12) = g_ebx;
    input = WU(sp, S_INPUT);
    now = WU(sp, S_NOW);
    time = WU(sp, S_TIME);
    time_at = NM_F(sp + S_TIME);

    WD(race, RACE_SIM_TIME) = RECOMP_FP_PC((double)*time_at + WD(race, RACE_SIM_TIME));
    WU(race, RACE_TICK_COUNT) += 1;
    v = RECOMP_FP_PC((double)*time_at * (double)NM_K(K_TICKS_PER_SECOND));
    v = recomp_leaf_002F8F46(RECOMP_FP_PC(v - (double)NM_K(K_TICK_SLACK)));
    ticks = (uint32_t)recomp_leaf_002F8078(v);
    WU(sp, S_TICKS) = ticks;
    dt = (float)RECOMP_FP_PC((double)*time_at / world_from_uint(ticks));
    WF(race, RACE_TICK_TIME) = dt;
    race_call_around(race, 0x6C / 4, input, now, time, 0x000B2523u);

    for (i = 0; i < DRIVERS; i++)
        world_call_UpdatePerFrame(WU(DRIVER(i), DRV_CAR), time);
    world_call_UpdateDrafting(race);

    /* the clock at the start of the first tick, in ms, and at the end of each */
    nm_x87_enter();                         /* guest code ran */
    v = RECOMP_FP_PC((double)*time_at * (double)NM_K(K_THOUSAND));
    v = RECOMP_FP_PC(world_from_uint(now) - v);
    start = (uint32_t)recomp_leaf_002F8078(v);
    base = (float)world_from_uint(start);
    for (i = 0; i < ticks; i++) {
        const uint32_t last = i == ticks - 1;     /* the title passes both flags as a byte in an old word */
        uint32_t at = now;
        if (!last) {
            v = RECOMP_FP_PC(world_from_uint(i) + (double)NM_K(NM_ONE));
            v = RECOMP_FP_PC(v * (double)dt);
            v = RECOMP_FP_PC(v * (double)NM_K(K_THOUSAND));
            v = RECOMP_FP_PC(v + (double)base);
            at = (uint32_t)recomp_leaf_002F8078(v);
        }
        WB(sp, S_TICK) = (uint8_t)i;
        Race_UpdateSimulation(race, input, at, &dt, time, (start & ~0xFFu) | (i == 0), (ticks & ~0xFFu) | last, sp + S_TICK);
        nm_x87_enter();
        RECOMP_BACK_EDGE(0x000B27B4u);
    }
    race_call_around(race, 0x70 / 4, input, now, time, 0x000B27CCu);
    g_esp = entry;
}

/* ---- the time of a frame -------------------------------------------------------- */

W_GUEST(sub_000521F0);
static void world_call_FpuFaultsOn(void)
{
    world_call0(sub_000521F0, g_ecx);
}
W_GUEST(sub_00052240);
static void world_call_FpuFaultsOff(void)
{
    world_call0(sub_00052240, g_ecx);
}
W_GUEST(sub_000BE250);
static void world_call_ReplayBeginTick(uint32_t manager, uint32_t time)
{
    world_call1(sub_000BE250, manager, time);
}
W_GUEST(sub_000BE2C0);
static uint32_t world_call_ReplayEndTick(uint32_t manager)
{
    return world_call0(sub_000BE2C0, manager) & 0xFFu;
}
W_GUEST(sub_000C2050);
static double world_call_ReplayTickDuration(uint32_t playback)      /* on the x87 stack */
{
    double v;
    world_call0(sub_000C2050, playback);
    v = g_fp_stack[g_fp_top];
    g_fp_top = (g_fp_top + 1) & 7;
    return v;
}
W_GUEST(sub_00040EB0);
static void world_call_ApplyPoseAtTime(uint32_t car, uint32_t part)
{
    world_call1(sub_00040EB0, car, part);
}
W_GUEST(sub_0003A320);
static void world_call_CapturePose(uint32_t car, uint32_t pose)
{
    world_call1(sub_0003A320, car, pose);
}
W_GUEST(sub_000B2CD0);
static void world_call_AdvanceGhostCars(uint32_t race, uint32_t time)
{
    world_call1(sub_000B2CD0, race, time);
}
W_GUEST(sub_00019F60);
static void world_call_StartAllSounds(uint32_t sounds)
{
    world_call0(sub_00019F60, sounds);
}
W_GUEST(sub_000BD9C0);
static void world_call_ReplaySetState(uint32_t manager, uint32_t state)
{
    world_call1(sub_000BD9C0, manager, state);
}
W_GUEST(sub_000BF540);
static void world_call_ReplayStop(uint32_t manager)
{
    world_call0(sub_000BF540, manager);
}

/* ReplayManager_GetFirstPlayback (0x000BDA30, thiscall). */
static uint32_t replay_first_playback(uint32_t manager)
{
    uint32_t i;
    for (i = 0; i < 6; i++) {
        const uint32_t p = WU(manager, 0x38C + 4 * i);
        if (p && WU(p, 0x44))
            return p;
    }
    return 0;
}

W_GUEST(sub_000B24A0_gen);
static __forceinline uint32_t race_ticks(uint32_t race, uint32_t input, uint32_t now, uint32_t time)
{
    W_PUSH(time);
    W_PUSH(now);
    W_PUSH(input);
    W_PUSH(0);
    if (WB(G_NIGHT, 0)) {
        g_ecx = race;
        sub_000B24A0_gen();
        return g_eax;
    }
    Race_RunTicks(race);
    g_esp += 16;
    return 0;
}

/* The end of a replay: the screen goes black, and the race drives on by itself. */
static void race_replay_ended(void)
{
    uint32_t game, i;
    WF(G_SCREEN_FADE, 0) = 1.0f;            /* ScreenFade_SetBlack, 0x0007C160 */
    world_call_StartAllSounds(G_SOUND_WORLD);
    world_call_ReplaySetState(world_replay_manager(), 1);
    WF(G_FADE_VALUE, 0) = 1.0f;
    W_PUSH(0);
    W_PUSH(1);
    if (!(world_call_slot(WU(G_CUR_GAME, 0), 0x20 / 4, 2, 0x000B30F2u) & 0xFF))
        return;
    if (WB(world_replay_manager(), 0x10 + 0x270)) {
        game = WU(G_CUR_GAME, 0);
        if (WB(game, 0x7F) != 1) {
            WB(game, 0x7F) = 1;
            for (i = 0; i < WU(game, 0x18 + 0x10); i++)     /* CCarDynamics_LockDrive, 0x000DBCB0 */
                WU(WU(NM_U(WU(game, 0x18 + 4))[i], DRV_CAR), GCAR_BODY + CAR_DRIVE_LOCK) = 8;
        }
    }
    world_call_ReplayStop(world_replay_manager());
    world_call_ReplaySetState(world_replay_manager(), 2);
}

/* Race_AdvanceTime (0x000B2E00, thiscall: race; input, now, time): the ticks of
 * a frame. While a replay plays (state 2 of its manager) the ticks are as long
 * as they were recorded, as many as the time holds, and the cars are drawn
 * between the last two. */
static void Race_AdvanceTime(uint32_t race, uint32_t input, uint32_t now, const float *time_at)
{
    const uint32_t time = nm_bits(time_at);
    const int faults = WB(G_FPU_CHECK, 0) && !WB(G_FPU_CHECK_OFF, 0);
    uint32_t manager, i;
    int ended = 0;

    if (faults)
        world_call_FpuFaultsOn();
    manager = world_replay_manager();
    nm_x87_enter();
    WD(race, RACE_TIME) = RECOMP_FP_PC((double)*time_at + WD(race, RACE_TIME));
    if (WU(manager, 0x3AC) != 2) {
        world_call_ReplayBeginTick(manager, time);
        race_ticks(race, input, now, time);
        world_call_ReplayEndTick(manager);
    } else {
        float part;
        if (!(WD(race, RACE_POSE_TIME1) == 0.0))
            for (i = 0; i < DRIVERS; i++)
                world_call_ApplyPoseAtTime(WU(DRIVER(i), DRV_CAR), 0x3F800000u);
        while (WD(race, RACE_TIME) > WD(race, RACE_POSE_TIME1)) {
            double v;
            float length;
            WD(race, RACE_POSE_TIME0) = WD(race, RACE_POSE_TIME1);
            v = world_call_ReplayTickDuration(replay_first_playback(manager));
            nm_x87_enter();
            length = v == 0.0 ? NM_K(K_REPLAY_TICK) : (float)v;
            WD(race, RACE_POSE_TIME1) = RECOMP_FP_PC((double)length + WD(race, RACE_POSE_TIME1));
            race_ticks(race, input, now, nm_bits(&length));
            if (!world_call_ReplayEndTick(manager)) {
                if (!WU(G_REPLAY_WET, 0) && WU(G_REPLAY_DRY, 0) > 1) {
                    const uint32_t all = WU(G_REPLAY_MANAGER, 0);
                    WU(G_REPLAY_DRY, 0) = 0;
                    WU(G_REPLAY_WET, 0) = 0;
                    if (all && WU(all, 0x38C))
                        world_call_slot(WU(all, 0x38C), 0x80 / 4, 0, 0x000B319Du);
                    return;
                }
                ended = 1;
                WU(G_REPLAY_WET, 0) = 0;
                WU(G_REPLAY_DRY, 0) += 1;
            } else {
                WU(G_REPLAY_WET, 0) += 1;
                WU(G_REPLAY_DRY, 0) = 0;
            }
            nm_x87_enter();                 /* guest code ran */
            for (i = 0; i < DRIVERS; i++) {
                const uint32_t car = WU(DRIVER(i), DRV_CAR);
                WF(car, GCAR_POSE_TIME0) = (float)WD(race, RACE_POSE_TIME0);
                WF(car, GCAR_POSE_TIME1) = (float)WD(race, RACE_POSE_TIME1);
                memcpy(NM_B(car + GCAR_POSE0), NM_B(car + GCAR_POSE1), GCAR_POSE_SIZE);
                world_call_CapturePose(car, car + GCAR_POSE1);
                nm_x87_enter();
            }
            RECOMP_BACK_EDGE(0x000B3015u);
        }
        {
            const float at = (float)WD(race, RACE_TIME), from = (float)WD(race, RACE_POSE_TIME0);
            const float to = (float)WD(race, RACE_POSE_TIME1);
            part = (float)Float_RangeMap(at, from, to, 0.0, 1.0);
        }
        for (i = 0; i < DRIVERS; i++)
            world_call_ApplyPoseAtTime(WU(DRIVER(i), DRV_CAR), nm_bits(&part));
    }
    world_call_AdvanceGhostCars(race, time);
    if (WB(G_FPU_CHECK, 0) && !WB(G_FPU_CHECK_OFF, 0))
        world_call_FpuFaultsOff();
    if (ended)
        race_replay_ended();
}

/* ---- the loose objects on the screen ------------------------------------------------ */

void Frame_GetWorldMatrix(const float *frame, float *out)
{
    const uint32_t *turn = (const uint32_t *)frame + 3;
    const float *m = frame + 3, *r = frame + BODY_OFF_CENTRE / 4 - 1;
    uint32_t *o = (uint32_t *)out;
    __m128 a = _mm_setzero_ps(), b = a, x = a, y = a, z = a, vx, vy, vz;
    NM_L(x, r + 0); NM_L(y, r + 1); NM_L(z, r + 2);
    /* Vec3_MulMat3 (0x000F6030): each sum in the original's order */
    NM_L(a, m + 6); a = NM_MUL(a, z); NM_L(b, m + 3); b = NM_MUL(b, y); a = NM_ADD(a, b);
    NM_L(b, m + 0); vx = NM_ADD(a, NM_MUL(b, x));
    NM_L(a, m + 7); a = NM_MUL(a, z); NM_L(b, m + 1); b = NM_MUL(b, x); a = NM_ADD(a, b);
    NM_L(b, m + 4); vy = NM_ADD(a, NM_MUL(b, y));
    NM_L(a, m + 8); a = NM_MUL(a, z); NM_L(b, m + 2); b = NM_MUL(b, x); a = NM_ADD(a, b);
    NM_L(b, m + 5); vz = NM_ADD(a, NM_MUL(b, y));
    vx = NM_ADD(vx, NM_M(frame + 0));
    vy = NM_ADD(vy, NM_M(frame + 1));
    vz = NM_ADD(vz, NM_M(frame + 2));
    /* Matrix_FromMat3Pos (0x000F5530) */
    o[0] = turn[0]; o[1] = turn[1]; o[2] = turn[2]; o[3] = 0;
    o[4] = turn[3]; o[5] = turn[4]; o[6] = turn[5]; o[7] = 0;
    o[8] = turn[6]; o[9] = turn[7]; o[10] = turn[8]; o[11] = 0;
    NM_ST(out + 12, vx);
    NM_ST(out + 13, vy);
    NM_ST(out + 14, vz);
    o[15] = 0x3F800000u;
}

/* CCollObjList_Draw: every object through its class, those of CLASS_LOOSE_LAST
 * after the others; then the world matrix is what it was. The original asks for
 * the class in both passes; the second is run only if the first saw one. */
W_GUEST(sub_001D2270);
static void world_call_BeginPassShader(uint32_t shaders, uint32_t what, uint32_t pass)
{
    world_call2(sub_001D2270, shaders, what, pass);
}
W_GUEST(sub_001D22B0);
static void world_call_EndPassShader(uint32_t shaders, uint32_t what, uint32_t pass)
{
    world_call2(sub_001D22B0, shaders, what, pass);
}
W_GUEST(sub_001D9EF0);
static void world_call_SetWorldMatrix(uint32_t matrix)          /* cdecl */
{
    world_call1(sub_001D9EF0, g_ecx, matrix);
    g_esp += 4;
}

static void object_draw(uint32_t object, uint32_t matrix)
{
    /* CWorldCollObj_Draw outside the passes: an object with a mesh is not drawn */
    if (NM_U(WU(object, 0))[11] == F_OBJECT_DRAW && WU(object, OBJ_MESH) && !WU(G_PASS_SHADERS, 0))
        return;
    Frame_GetWorldMatrix(NM_F(object + CAR_FRAME), NM_F(matrix));
    W_PUSH(matrix);
    world_call_slot(object, 11, 1, 0x000F4974u);
}

void CCollObjList_Draw(uint32_t list)
{
    const uint32_t sp = g_esp;
    const uint32_t drawing = ((sp - 4) & ~15u) - 0x80;      /* two matrices, on 16 bytes as in the original */
    const uint32_t before = drawing + 0x40;
    uint32_t i, late = 0;
    g_esp = drawing - 0x10;
    if (WU(G_PASS_SHADERS, 0))
        world_call_BeginPassShader(WU(G_PASS_SHADERS, 0), 7, 0x13);
    else
        memcpy(NM_B(before), NM_B(G_WORLD_MATRIX), 0x40);   /* RenderDevice_GetWorldMatrix, 0x001D8E20 */
    for (i = 0; (int32_t)i < (int32_t)WU(list, OBJLIST_COUNT); i++) {
        const uint32_t object = NM_U(WU(list, OBJLIST_ITEMS))[i];
        if (world_cast(object, CLASS_LOOSE, CLASS_LOOSE_LAST))
            late++;
        else
            object_draw(object, drawing);
    }
    for (i = 0; late && (int32_t)i < (int32_t)WU(list, OBJLIST_COUNT); i++) {
        const uint32_t object = NM_U(WU(list, OBJLIST_ITEMS))[i];
        if (world_cast(object, CLASS_LOOSE, CLASS_LOOSE_LAST))
            object_draw(object, drawing);
    }
    if (WU(G_PASS_SHADERS, 0))
        world_call_EndPassShader(WU(G_PASS_SHADERS, 0), 7, 0x13);
    else
        world_call_SetWorldMatrix(before);
    g_esp = sp;
}

/* ---- guest entries --------------------------------------------------------- */

/* thiscall and stdcall pop their arguments; cdecl leaves them (args 0). The
 * native form runs unless FZ_NATIVE_HOT turns it off, and only where `ok`. */
#define ARG(n) MEM32(g_esp + 4 * (n))
#define WORLD_ENTRY(entry, lifted, args, ok, ...)                                    \
    extern void lifted(void);                                                        \
    void entry(void)                                                                 \
    {                                                                                \
        if (FZ_HOT() != 1 || !(ok)) {                                                \
            lifted();                                                                \
            return;                                                                  \
        }                                                                            \
        __VA_ARGS__                                                                  \
        g_esp += 4 + (args);                                                         \
    }

/* These compare and count: any float will do. */
WORLD_ENTRY(nat_00101450, sub_00101450_gen, 12, 1, { g_eax = cell_query_box(g_ecx, NM_F(ARG(1)), ARG(3)); })
WORLD_ENTRY(nat_00101230, sub_00101230_gen, 12, 1, { g_eax = grid_cells_in_box(g_ecx, NM_F(ARG(1)), NM_U(ARG(3))); })
WORLD_ENTRY(nat_001017B0, sub_001017B0_gen, 12, 1, { g_eax = CWCStreamWorldGame_QueryBox(g_ecx, NM_F(ARG(1)), ARG(3)); })
WORLD_ENTRY(nat_000F1B20, sub_000F1B20_gen, 0, 1, { g_eax = (uint32_t)AABB_Contains(NM_F(ARG(1)), NM_F(ARG(2))); })
WORLD_ENTRY(nat_000431D0, sub_000431D0_gen, 0, world_user_stays(g_ecx), { ; })
WORLD_ENTRY(nat_00101F60, sub_00101F60_gen, 0, 1, { stream_update(g_ecx); })
WORLD_ENTRY(nat_000F48C0, sub_000F48C0_gen, 4, 1, { CCollObjList_Integrate(g_ecx, NM_F(g_esp + 4)); })
WORLD_ENTRY(nat_000B0F60, sub_000B0F60_gen, 16, World_CanStep(g_ecx) && nm_no_nan(NM_F(g_esp + 8), 1),
            { Physics_Step(g_ecx, NM_F(g_esp + 8), ARG(3), ARG(4)); })

/* Race_RunTicks at night also gathers the cars' lights: lifted, with the ticks
 * in it native again through the entries above. */
WORLD_ENTRY(nat_000B24A0, sub_000B24A0_gen, 12, !WB(G_NIGHT, 0), { Race_RunTicks(g_ecx); })
WORLD_ENTRY(nat_000B2E00, sub_000B2E00_gen, 12, nm_no_nan(NM_F(g_esp + 12), 1), { Race_AdvanceTime(g_ecx, ARG(1), ARG(2), NM_F(g_esp + 12)); })
WORLD_ENTRY(nat_000B1B50, sub_000B1B50_gen, 28, 1,
            { Race_UpdateSimulation(g_ecx, ARG(1), ARG(2), NM_F(g_esp + 12), ARG(4), ARG(5), ARG(6), ARG(7)); })
WORLD_ENTRY(nat_000B0730, sub_000B0730_gen, 16, drivers_can_update(g_ecx), { Race_UpdateDrivers(g_ecx, ARG(1), NM_F(g_esp + 8), ARG(3), ARG(4)); })
WORLD_ENTRY(nat_000B0610, sub_000B0610_gen, 20, 1, { Race_UpdateDriver(ARG(1), ARG(2), ARG(3), ARG(4), ARG(5)); })
WORLD_ENTRY(nat_000FA000, sub_000FA000_gen, 4, nm_no_nan(NM_F(g_ecx), 12) && nm_no_nan(NM_F(g_ecx + BODY_OFF_CENTRE - 4), 3),
            { Frame_GetWorldMatrix(NM_F(g_ecx), NM_F(ARG(1))); g_eax = ARG(1); })
WORLD_ENTRY(nat_000F48F0, sub_000F48F0_gen, 0, 1, { CCollObjList_Draw(g_ecx); })
