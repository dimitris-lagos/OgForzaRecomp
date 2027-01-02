/*
 * gt4_cars.c - cars drawn the way Gran Turismo 4 draws them.
 *
 * A car of Gran Turismo 4 is a list of pieces, each with its own state: does
 * its alpha cut holes, is it laid over what is there, does it mirror the
 * surroundings. The title has materials instead, and a converted car is cut
 * up to fit them. A car file may hold both:
 *
 *   - the converted pieces in the title's materials. The 16 spare bytes of
 *     such a sub-part begin with GT4_OTHER;
 *   - the pieces of Gran Turismo 4, in material 24 and level 1. Their spare
 *     bytes are GT4_MARK, the state (the STATE_ bits), the place in the order.
 *
 * The title reads the spare bytes only for a debug view and never draws
 * material 24, so without this file the converted car is what shows.
 *
 * FZ_GT4_CARS (launcher "Gran Turismo 4 race cars"): gt4 or unset = the pieces of
 * Gran Turismo 4, and the converted ones of that car are left out; forza = the
 * converted ones. A car without the marks is not touched in either.
 *
 * The pieces use the title's own materials, with their light, fog, sun and
 * surroundings. Solid ones are Body. Its register combiners take the picture's
 * alpha for the paint mask; the copies made here take it for the piece's own
 * alpha. What is laid over something is Badge, which has that alpha already and
 * mirrors as little as a pane does: as Body a window turned milky. Lamps are the
 * title's lamps, so that they light up with the brake.
 *
 * Body lights a face by where it looks: the sky from above, the ground from
 * below, and in the showroom the ground is black. What mirrors is helped by its
 * mirror; what does not turned black on every wall. Gran Turismo 4 has one light
 * of the sky for all ways, so the pieces that mirror nothing get that.
 *
 * The alpha of the frame is the title's measure of what glows. Body writes the
 * sun's glare there; a piece that puts out its picture's alpha must not write it.
 *
 * The addresses are those of the v1.0 executable.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "recomp_types.h"
#include "recomp_manual_memory.h"
#include "gt4_cars.h"

/* ── The title's functions ─────────────────────────────────── */

extern void sub_00215140(void);   /* car: begin a material (material, pass) */
extern void sub_00215560(void);   /* car: end a material (material, pass) */
extern void sub_00216840(void);   /* car: lists of its pieces by material, when they have changed */
extern void sub_002188A0(void);   /* car: bind its picture (stage) */
extern void sub_001F5C30(void);   /* car: matrix of a piece that moves (matrix) */
extern void sub_001F5C70(void);   /* car: its own matrix */
extern void sub_003BB5D0(void);   /* stdcall (stream, vertex buffer, stride) */
extern void sub_003BAA40(void);   /* stdcall (primitive, indices, their address) */
extern void sub_001DA100(void);   /* cdecl (vertex constant, values, how many) */
extern void sub_001DAB10(void);   /* constants that wait are sent */
extern void sub_00025800(void);   /* cdecl (render state, value) */
extern void sub_00088BC0(void);   /* render device: which channels are written (0 all, 1 no alpha) */
extern void sub_003B78D0(void);   /* stdcall (cull mode) */
extern void sub_001D8EA0(void);   /* cdecl (definition, where the handle goes): make a pixel shader */
extern void sub_001D8E80(void);   /* cdecl (handle): select a pixel shader */
extern void sub_000594D0(void);   /* cdecl (size): allocate on the title's heap, 0 on failure */

/* ── The title's data ──────────────────────────────────────── */

#define CAR_GHOST         0x14Au        /* byte */
#define CAR_OPTIONS       0x150u        /* in use; the sections' own follow */
#define CAR_SECTION       0x154u
#define CAR_LEVEL         0x858u
#define CAR_LISTS_OLD     0x97Cu        /* byte: the lists are to be made again */
#define CAR_LIST          0x984u        /* 16 bytes a material: +0 first, +8 pieces */
#define CAR_LIST_COUNT    0x98Cu

#define PIECE_LEVEL       0x00u
#define PIECE_COUNT       0x10u         /* indices */
#define PIECE_INDICES     0x14u
#define PIECE_PRIMITIVE   0x18u
#define PIECE_SPARE       0x1Cu
#define PIECE_PART        0x2Cu

#define PART_GONE         0x00u
#define PART_KIND         0x04u         /* 1, 3: has a matrix; 2: not drawn here */
#define PART_HIDDEN       0x1Cu
#define PART_VERTICES     0x28u
#define PART_BUFFER       0x2Cu         /* 0: no vertices */
#define PART_MATRIX       0x100u
#define VERTEX_SIZE       0x14u

#define PASS_KIND         0xFF000000u
#define PASS_DEPTH        0x01000000u

#define BODY              1u
#define BADGE             25u
#define LITERAL           24u
#define LAST_MATERIAL     0x23u         /* the last one of a pass over the solid pieces */
#define TRANSPARENT_LAST  0x19u         /* the last one of CarRender_DrawTransparent */

#define RENDER_DEVICE     0x005D9D38u
#define CONSTANTS         0x005DE190u   /* vertex constants as the title sent them, 16 bytes each */
#define CONSTANTS_KEPT    0x00554904u   /* byte: it does keep them */
#define LIGHT_SKY         12u           /* of the body shaders by day: light from above */
#define LIGHT_GROUND      13u           /* and from below */
#define STATE_DEFAULT     0x005DA47Cu   /* what each render state goes back to */
#define CULL_NOW          0x003C89FCu   /* as the title's D3D remembers it */
#define SHADER_NOW        0x005DA1E8u   /* pixel shader: handle in use */
#define SHADERS           0x005D6560u   /* pixel shaders: handles by number */
#define DECAL_BIAS        0x0056B12Cu   /* floats: how far the title lifts its stickers */
#define DECAL_SCALE       0x0056B128u

#define RS_ALPHAFUNC      0x3Au
#define RS_BLEND          0x3Bu
#define RS_TEST           0x3Cu
#define RS_ALPHAREF       0x3Du
#define RS_SRCBLEND       0x3Eu
#define RS_DESTBLEND      0x3Fu
#define RS_ZWRITE         0x40u
#define RS_OFFSET_SCALE   0x4Du
#define RS_OFFSET_BIAS    0x4Eu
#define RS_OFFSET         0x51u
#define CMP_LEQUAL        0x203u
#define CMP_GREATER       0x204u
#define BLEND_SRCALPHA    0x302u
#define BLEND_INVSRCALPHA 0x303u

/* ── What the converter writes into the spare bytes ────────── */

#define GT4_MARK          0x4C345447u   /* "GT4L" */
#define GT4_OTHER         0x46345447u   /* "GT4F": the same car in the title's materials */
#define STATE_REF         0xFFu         /* limit of the alpha test */
#define STATE_TEST        (1u << 8)
#define STATE_BLEND       (1u << 9)
#define STATE_NO_DEPTH    (1u << 10)    /* writes no depth */
#define STATE_BOTH_SIDES  (1u << 11)
#define STATE_OFFSET      (1u << 12)    /* lies on what is below */
#define STATE_MIRROR(s)   ((s) >> 13 & 3u)  /* GT4_DULL, GT4_SCALED, GT4_FULL */
#define STATE_BELOW       (1u << 16)    /* the test passes up to the limit, not above it */
#define STATE_LATE        (1u << 18)    /* solid, but after a pane that hides it: drawn with the blended ones */
#define STATE_LAMP(s)     ((s) >> 19 & 7u)  /* solid: the title's material of this lamp (3 tail, 4 head, 5 reverse), or 0 */

#define MOST_PIECES       512u
#define LEVEL_ASIDE       0x100u        /* no level of a car: the title passes the piece over */

int gt4_cars_read = -1;
static int gt4_on;

/* ── Calls into the title ──────────────────────────────────── */

/* ebx, esi and edi are kept by every callee; esp and the two copies of ebp
 * are put back. */
static uint32_t guest_call(void (*fn)(void), uint32_t self, const uint32_t *a, uint32_t n)
{
    const uint32_t sp = g_esp, bp = g_ebp, seh_bp = g_seh_ebp;
    uint32_t i;
    for (i = n; i-- > 0; )
        PUSH32(g_esp, a[i]);
    PUSH32(g_esp, 0u);                  /* return address slot */
    g_ecx = self;
    fn();
    g_esp = sp;
    g_ebp = bp;
    g_seh_ebp = seh_bp;
    return g_eax;
}

static uint32_t call0(void (*fn)(void), uint32_t self) { return guest_call(fn, self, NULL, 0u); }
static uint32_t call1(void (*fn)(void), uint32_t self, uint32_t a) { return guest_call(fn, self, &a, 1u); }
static uint32_t call2(void (*fn)(void), uint32_t self, uint32_t a, uint32_t b)
{
    const uint32_t v[2] = { a, b };
    return guest_call(fn, self, v, 2u);
}
static uint32_t call3(void (*fn)(void), uint32_t self, uint32_t a, uint32_t b, uint32_t c)
{
    const uint32_t v[3] = { a, b, c };
    return guest_call(fn, self, v, 3u);
}

static void render_state(uint32_t state, uint32_t value) { call2(sub_00025800, 0u, state, value); }
static void render_state_back(uint32_t state) { render_state(state, MEM32(STATE_DEFAULT + 4u * state)); }

/* ── The body shaders, changed ─────────────────────────────── */

/* A definition: 0-7 inputs for alpha, 8-9 the final combiner, 26-33 outputs
 * for alpha, 34-41 inputs for colour. An input is a byte: register (8 = the
 * picture), 0x10 = its alpha, the top three bits how it is read. */
static const struct { uint32_t number, def; } shaders[GT4_SHADERS] = {
    { 0x53u, 0x0054BD30u }, { 0x74u, 0x0054DC20u }, { 0xB5u, 0x00551910u } };

int gt4_cars_combiners(uint32_t *d, int shader, uint32_t kind)
{
    const uint32_t mirror = kind & 3u;
    if (d[9] != 0x00201C80u && d[9] != 0x00001C80u)
        return 0;
    if (shader < 2) {
        /* stage 5: r0 = r0 (1 - t0.a) + v0.a t3, the surroundings;
         * stage 6: v1 = t0 v0 + (1 - t0.a)(paint); the sum v1 + r0 goes out */
        if (d[8] != 0x13030E0Du || d[39] != 0xCC38D4CBu || d[40] != 0xC8C438E4u || d[6] || d[32])
            return 0;
        d[39] = 0xCC00D4CBu;
        d[40] = mirror == GT4_SCALED ? 0xC8C4CCD8u : mirror == GT4_FULL ? 0xC8C4CC20u : 0xC8C40000u;
        d[8] = 0x1303050Du;
        /* the sun's glare, r0.a, belongs to what mirrors */
        if (mirror != GT4_FULL) {
            d[6] = mirror == GT4_SCALED ? 0xDCD80000u : 0u;
            d[32] = 0xC0u;
        }
    } else {
        /* stage 0: t0 (t0.a) + paint (1 - t0.a); v0.a: the surroundings */
        if (d[8] != 0x13030C00u || d[34] != 0xC138C8D8u || d[6] || d[32])
            return 0;
        d[34] = 0xC100C820u;
        if (mirror != GT4_FULL) {
            d[6] = mirror == GT4_SCALED ? 0xD4D80000u : 0u;
            d[32] = 0x40u;
        }
    }
    if (kind & GT4_ALPHA)
        d[9] = (d[9] & 0xFFFF00FFu) | 0x1800u;
    return 1;
}

/* Handle of the changed copy, 0 when it cannot be made. */
static uint32_t changed_shader(int shader, uint32_t kind)
{
    static uint32_t handles[GT4_SHADERS][8];
    static uint8_t tried[GT4_SHADERS][8];
    uint32_t def[60], at, i;

    if (tried[shader][kind])
        return handles[shader][kind];
    tried[shader][kind] = 1;
    for (i = 0; i < 60u; i++)
        def[i] = MEM32(shaders[shader].def + 4u * i);
    at = gt4_cars_combiners(def, shader, kind) ? call1(sub_000594D0, 0u, 61u * 4u) : 0u;
    if (at) {
        for (i = 0; i < 60u; i++)
            MEM32(at + 4u * i) = def[i];
        MEM32(at + 240u) = 0u;
        call2(sub_001D8EA0, 0u, at, at + 240u);
        handles[shader][kind] = MEM32(at + 240u);
    }
    fprintf(stderr, "[GT4-CARS] pixel shader %02X kind %u: %s\n", shaders[shader].number, kind,
            handles[shader][kind] ? "made" : "NOT made");
    return handles[shader][kind];
}

/* ── The pieces ────────────────────────────────────────────── */

/* The levels a car is drawn at. At any other one the converted pieces show. */
static int level_known(uint32_t car)
{
    const uint32_t level = MEM32(car + CAR_LEVEL);
    return level >= 1u && level <= 4u;
}

static uint32_t list_count(uint32_t car, uint32_t material) { return MEM32(car + CAR_LIST_COUNT + 16u * material); }
static uint32_t list_piece(uint32_t car, uint32_t material, uint32_t i)
{
    return MEM32(MEM32(car + CAR_LIST + 16u * material) + 4u * i);
}

/* Puts the converted pieces of a material aside for the title's function, and
 * back after it. */
static void converted_pieces(uint32_t car, uint32_t material, int aside)
{
    uint32_t i, n = list_count(car, material);
    for (i = 0; i < n; i++) {
        uint32_t piece = list_piece(car, material, i);
        if (MEM32(piece + PIECE_SPARE) == GT4_OTHER) {
            if (aside)
                MEM32(piece + PIECE_LEVEL) |= LEVEL_ASIDE;
            else
                MEM32(piece + PIECE_LEVEL) &= ~LEVEL_ASIDE;
        }
    }
}

/* What is drawn together: the shadow's depth takes the solid pieces, without
 * those that have holes (a wheel arch would shade the wheel: that pass has no
 * picture to test); a ghost takes all. */
enum { SOLID, BLENDED, DEPTH, GHOST };

static int wanted(uint32_t piece, int group)
{
    const uint32_t part = MEM32(piece + PIECE_PART), state = MEM32(piece + PIECE_SPARE + 4u);
    int in;
    if (MEM32(piece + PIECE_SPARE) != GT4_MARK)
        return 0;
    if (group == DEPTH)
        in = !(state & (STATE_BLEND | STATE_TEST));
    else if (group == GHOST)
        in = 1;
    else
        in = (group == BLENDED) == ((state & (STATE_BLEND | STATE_LATE)) != 0);
    return in && !MEM32(part + PART_GONE) && !MEM32(part + PART_HIDDEN) && MEM32(part + PART_KIND) != 2u
        && MEM32(part + PART_BUFFER);
}

static void piece_state(uint32_t state, uint32_t was)
{
    const uint32_t other = state ^ was;
    if (other & (STATE_TEST | STATE_BELOW | STATE_REF)) {
        render_state(RS_TEST, state & STATE_TEST ? 1u : 0u);
        if (state & STATE_TEST) {
            render_state(RS_ALPHAFUNC, state & STATE_BELOW ? CMP_LEQUAL : CMP_GREATER);
            render_state(RS_ALPHAREF, state & STATE_REF);
        }
    }
    if (other & STATE_BLEND) {
        render_state(RS_BLEND, state & STATE_BLEND ? 1u : 0u);
        if (state & STATE_BLEND) {
            render_state(RS_SRCBLEND, BLEND_SRCALPHA);
            render_state(RS_DESTBLEND, BLEND_INVSRCALPHA);
        }
    }
    if (other & STATE_NO_DEPTH)
        render_state(RS_ZWRITE, state & STATE_NO_DEPTH ? 0u : 1u);
    if (other & STATE_OFFSET) {
        render_state(RS_OFFSET, state & STATE_OFFSET ? 1u : 0u);
        if (state & STATE_OFFSET) {
            render_state(RS_OFFSET_BIAS, MEM32(DECAL_BIAS));
            render_state(RS_OFFSET_SCALE, MEM32(DECAL_SCALE));
        }
    }
}

/* The title's material a piece is drawn with. */
static uint32_t material_of(uint32_t state, int plain)
{
    const uint32_t lamp = STATE_LAMP(state);
    if (plain)
        return BODY;
    if (state & STATE_BLEND)
        return BADGE;
    return lamp >= 3u && lamp <= 5u && !(state & (STATE_TEST | STATE_LATE)) ? lamp : BODY;
}

/* Which of the body shaders is in use, -1 for one not known: it is then used
 * as it is, with the picture's alpha as its paint mask. */
static int body_shader(uint32_t pass)
{
    const uint32_t now = MEM32(SHADER_NOW);
    static uint32_t told[4];
    static unsigned n_told;
    unsigned i;
    for (i = 0; i < GT4_SHADERS; i++)
        if (now && MEM32(SHADERS + 4u * shaders[i].number) == now)
            return (int)i;
    for (i = 0; i < n_told && told[i] != now; i++)
        ;
    if (i == n_told && n_told < 4u) {
        told[n_told++] = now;
        for (i = 0; i < 0x200u && MEM32(SHADERS + 4u * i) != now; i++)
            ;
        fprintf(stderr, "[GT4-CARS] body shader %03X is not one of those known, pass %08X\n", i, pass);
    }
    return -1;
}

static void write_alpha(int on) { call1(sub_00088BC0, MEM32(RENDER_DEVICE), on ? 0u : 1u); }

/* The light from below: that of the sky, or what the title had set. */
static void light_from_below(int as_sky, const uint32_t *had)
{
    const uint32_t sp = g_esp;
    uint32_t i;
    for (i = 4u; i-- > 0; )
        PUSH32(g_esp, as_sky ? MEM32(CONSTANTS + 16u * LIGHT_SKY + 4u * i) : had[i]);
    call3(sub_001DA100, 0u, LIGHT_GROUND, g_esp, 1u);
    g_esp = sp;
}

/* A material of the title, and the states piece_state takes for granted before
 * its first piece. */
static void begin_material(uint32_t car, uint32_t material, uint32_t pass, int group, int plain)
{
    if (group != DEPTH)
        call1(sub_002188A0, car, 0u);
    call2(sub_00215140, car, material, pass);
    if (!plain) {
        render_state(RS_TEST, 0u);
        render_state(RS_BLEND, 0u);
        render_state(RS_ZWRITE, 1u);
        render_state(RS_OFFSET, 0u);
    }
}

static void end_material(uint32_t car, uint32_t material, uint32_t pass, int plain)
{
    static const uint8_t states[] = { RS_ALPHAFUNC, RS_BLEND, RS_TEST, RS_ALPHAREF, RS_SRCBLEND, RS_DESTBLEND,
                                      RS_ZWRITE, RS_OFFSET_SCALE, RS_OFFSET_BIAS, RS_OFFSET };
    unsigned i;
    if (!plain)
        for (i = 0; i < sizeof states; i++)
            render_state_back(states[i]);
    call2(sub_00215560, car, material, pass);
}

/* In GT4's order, the lamps after the other solid pieces. A ghost and the
 * shadow's depth keep the title's own state, alike for all pieces. */
static void draw_pieces(uint32_t car, uint32_t pass, int group)
{
    static uint32_t order[MOST_PIECES], place[MOST_PIECES];
    uint32_t n = 0, i, k, count = list_count(car, LITERAL), bound = 0, was = 0, kind = 0, own_shader = 0;
    uint32_t options = MEM32(car + CAR_OPTIONS), own = MEM32(car + CAR_SECTION), cull = 0, material = 0;
    uint32_t ground[4] = { 0u, 0u, 0u, 0u };
    int shader = -1, alpha = 1, as_sky = 0;
    const int plain = group == DEPTH || group == GHOST;

    for (i = 0; i < count && n < MOST_PIECES; i++) {
        uint32_t piece = list_piece(car, LITERAL, i), at, lamp;
        if (!wanted(piece, group))
            continue;
        at = MEM32(piece + PIECE_SPARE + 8u) & 0xFFFFu;
        lamp = material_of(MEM32(piece + PIECE_SPARE + 4u), plain);
        if (lamp != BODY && lamp != BADGE)
            at |= lamp << 16;
        for (k = n++; k > 0 && place[k - 1u] > at; k--) {
            order[k] = order[k - 1u];
            place[k] = place[k - 1u];
        }
        order[k] = piece;
        place[k] = at;
    }
    if (!n)
        return;

    if (own)
        MEM32(car + CAR_OPTIONS) = own;
    for (i = 0; i < n; i++) {
        const uint32_t piece = order[i], part = MEM32(piece + PIECE_PART), state = MEM32(piece + PIECE_SPARE + 4u);
        const uint32_t wants = material_of(state, plain);
        if (wants != material) {
            if (material) {
                if (was & STATE_BOTH_SIDES)
                    call1(sub_003B78D0, 0u, cull);
                if (!alpha)
                    write_alpha(1);
                if (as_sky)
                    light_from_below(0, ground);
                end_material(car, material, pass, plain);
            }
            material = wants;
            begin_material(car, material, pass, group, plain);
            cull = MEM32(CULL_NOW);
            own_shader = MEM32(SHADER_NOW);
            shader = material == BODY && !plain ? body_shader(pass) : -1;
            kind = ~0u;
            was = bound = 0;
            alpha = 1;
            as_sky = 0;
            for (k = 0; k < 4u; k++)
                ground[k] = MEM32(CONSTANTS + 16u * LIGHT_GROUND + 4u * k);
        }
        if (!plain) {
            uint32_t k2 = STATE_MIRROR(state) | (state & STATE_TEST ? GT4_ALPHA : 0u);
            piece_state(state, was);
            if (shader >= 0 && k2 != kind) {
                uint32_t handle = changed_shader(shader, k2);
                /* not made: the title's own, never that of the piece before */
                call1(sub_001D8E80, 0u, handle ? handle : own_shader);
                kind = k2;
            }
            if (material == BODY && alpha != !(state & STATE_TEST)) {
                alpha = !alpha;
                write_alpha(alpha);
            }
            if ((shader == 0 || shader == 1) && MEM8(CONSTANTS_KEPT)
                && as_sky != (STATE_MIRROR(state) == GT4_DULL)) {
                as_sky = !as_sky;
                light_from_below(as_sky, ground);
            }
        }
        if ((state ^ was) & STATE_BOTH_SIDES)
            call1(sub_003B78D0, 0u, state & STATE_BOTH_SIDES ? 0u : cull);
        was = state;
        if (part != bound) {
            uint32_t how = MEM32(part + PART_KIND);
            if (how == 1u || how == 3u)
                call1(sub_001F5C30, car, part + PART_MATRIX);
            else
                call0(sub_001F5C70, car);
            call3(sub_003BB5D0, 0u, 0u, part + PART_VERTICES, VERTEX_SIZE);
            bound = part;
        }
        call0(sub_001DAB10, 0u);
        call3(sub_003BAA40, 0u, MEM32(piece + PIECE_PRIMITIVE), MEM32(piece + PIECE_COUNT),
              MEM32(piece + PIECE_INDICES));
    }

    if (was & STATE_BOTH_SIDES)
        call1(sub_003B78D0, 0u, cull);
    if (!alpha)
        write_alpha(1);
    if (as_sky)
        light_from_below(0, ground);
    end_material(car, material, pass, plain);
    MEM32(car + CAR_OPTIONS) = options;
}

/* ── Around the title's CarRender_DrawPieces ───────────────── */

int gt4_cars_before(uint32_t car, uint32_t material)
{
    if (gt4_cars_read < 0) {
        const char *e = getenv("FZ_GT4_CARS");
        gt4_cars_read = 1;
        gt4_on = !(e && !strcmp(e, "forza"));
        fprintf(stderr, "[GT4-CARS] cars that have both are drawn as in %s\n", gt4_on ? "Gran Turismo 4" : "Forza");
    }
    if (!gt4_on || !level_known(car))
        return 0;
    if (MEM8(car + CAR_LISTS_OLD))
        call0(sub_00216840, car);
    if (!list_count(car, LITERAL) || MEM32(list_piece(car, LITERAL, 0u) + PIECE_SPARE) != GT4_MARK)
        return 0;
    if (material < LAST_MATERIAL + 1u && material != LITERAL)
        converted_pieces(car, material, 1);
    return 1;
}

void gt4_cars_after(uint32_t car, uint32_t material, uint32_t pass, uint32_t section)
{
    if (material < LAST_MATERIAL + 1u && material != LITERAL)
        converted_pieces(car, material, 0);
    if (section || !level_known(car))
        return;
    if ((pass & PASS_KIND) == PASS_DEPTH) {
        if (material == LAST_MATERIAL)
            draw_pieces(car, pass, DEPTH);
    } else if (MEM8(car + CAR_GHOST)) {
        if (material == LAST_MATERIAL)
            draw_pieces(car, pass, GHOST);
    } else if (material == LAST_MATERIAL) {
        draw_pieces(car, pass, SOLID);
    } else if (material == TRANSPARENT_LAST) {
        draw_pieces(car, pass, BLENDED);
    }
}
