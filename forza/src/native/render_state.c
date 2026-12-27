/* Render state on its way to the pushbuffer (render_state.h): matrices and
 * shared vertex shader constants of the title's RenderDevice, and the small
 * state functions of the Direct3D library below it. Every draw comes through
 * RenderDevice_FlushConstants.
 *
 * What is here instead of in the header is called from many places or is
 * large. Nothing goes to the lifted body but a matrix or constants that lie
 * partly over their own destination, which the title never has. Calls out of
 * the file: render_state_call_*, one per callee.
 *
 * verify (FZ_NATIVE_HOT=v): these functions write the pushbuffer and return
 * nothing to compare, so the lifted code runs; tests compare the two. */
#include <intrin.h>
#include <xmmintrin.h>
#include <stdio.h>
#include <stdint.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

#define RECOMP_X87_LOCALS       /* the host's x87 does the title's x87 arithmetic */
#include "recomp_types.h"
#include "recomp_manual_memory.h"

/* recomp_leaf.h, which native_math.h builds on, is written for the lifted
 * code, which has these. */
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
#include "render_state.h"

/* ---- calls out of this file --------------------------------------------- */

/* Arguments on the guest's stack and the title's return address, as the
 * callee and the hooks in recomp_manual.c know them. The callee pops both. */
static __forceinline void rd_push(uint32_t v)
{
    g_esp -= 4;
    *NM_U(g_esp) = v;
}

extern void sub_003BD6C0(void);
__declspec(noinline) uint32_t render_state_call_MakeRequestedSpace(uint32_t least, uint32_t wanted)
{
    rd_push(wanted);
    rd_push(least);
    rd_push(0x003BD80Eu);
    sub_003BD6C0();
    return g_eax;
}

extern void sub_003BD990(void);
__declspec(noinline) void render_state_call_SetPixelShader(uint32_t shader)
{
    rd_push(shader);
    rd_push(0x001D8E97u);
    sub_003BD990();
}

extern void sub_003BBDF0(void);
__declspec(noinline) void render_state_call_DestroyResource(uint32_t resource)
{
    rd_push(resource);
    rd_push(0x003BB620u);
    sub_003BBDF0();
}

/* D3D_LazySetState (0x003C4420, no arguments): sends what D3D_DIRTY marks. */
extern void sub_003C4420(void);
static __declspec(noinline) void render_state_call_LazySetState(void)
{
    rd_push(0x003BAD9Cu);
    sub_003C4420();
}

/* D3D_SetFence (0x003BD490, stdcall: kind). */
extern void sub_003BD490(void);
static __declspec(noinline) void render_state_call_SetFence(uint32_t kind)
{
    rd_push(kind);
    rd_push(0x003BAE10u);
    sub_003BD490();
}

/* 0x003B80D0 (registers: device, where): the screen transform for the vertex
 * shader now in use; the end of what it wrote. */
extern void sub_003B80D0(void);
static __declspec(noinline) uint32_t render_state_call_CommonSetViewport(uint32_t device, uint32_t put)
{
    rd_push(0x003BB7C8u);
    g_ecx = device;
    g_edx = put;
    sub_003B80D0();
    return g_eax;
}

/* XGMatrixReflect (0x0026ED0A, stdcall: out, plane). */
extern void sub_0026ED0A(void);
static __declspec(noinline) void render_state_call_XGMatrixReflect(uint32_t out, uint32_t plane)
{
    rd_push(plane);
    rd_push(out);
    rd_push(0x001D9F25u);
    sub_0026ED0A();
}

/* The render states with a function of their own, 0x88 to 0xA5, each stdcall
 * with the value. A state above them does nothing. */
extern void sub_003B74D0(void); extern void sub_003B7D20(void); extern void sub_003B7880(void);
extern void sub_003B7BF0(void); extern void sub_003B7C40(void); extern void sub_003B7CA0(void);
extern void sub_003B7980(void); extern void sub_003B87F0(void); extern void sub_003B8880(void);
extern void sub_003B8920(void); extern void sub_003B7940(void); extern void sub_003B78D0(void);
extern void sub_003B79C0(void); extern void sub_003B7B10(void); extern void sub_003B7B90(void);
extern void sub_003B7800(void); extern void sub_003B8B60(void); extern void sub_003B8BE0(void);
extern void sub_003B8B00(void); extern void sub_003B8B30(void); extern void sub_003B7840(void);
extern void sub_003B7A20(void); extern void sub_003B8C30(void); extern void sub_003B7A90(void);
extern void sub_003B8990(void); extern void sub_003B89C0(void); extern void sub_003B8A30(void);
extern void sub_003B8AA0(void); extern void sub_003B8AC0(void); extern void sub_003B8AE0(void);
void render_state_call_SetComplexRenderState(uint32_t state, uint32_t value)
{
    static const struct { void (*set)(void); uint32_t from; } complex_state[] = {
        { sub_003B74D0, 0x0002584Du }, { sub_003B7D20, 0x0002585Fu }, { sub_003B7880, 0x00025871u },   /* 0x88 */
        { sub_003B7BF0, 0x00025883u }, { sub_003B7C40, 0x00025895u }, { sub_003B7CA0, 0x000258A7u },   /* 0x8B */
        { sub_003B7980, 0x000258B9u }, { sub_003B87F0, 0x000258CBu }, { sub_003B8880, 0x000258DDu },   /* 0x8E */
        { sub_003B8920, 0x000258EFu }, { sub_003B7940, 0x00025913u }, { sub_003B78D0, 0x00025901u },   /* 0x91 */
        { sub_003B79C0, 0x00025925u }, { sub_003B7B10, 0x00025937u }, { sub_003B7B90, 0x00025949u },   /* 0x94 */
        { sub_003B7800, 0x0002595Bu }, { sub_003B8B60, 0x0002596Du }, { sub_003B8BE0, 0x0002597Fu },   /* 0x97 */
        { sub_003B8B00, 0x00025991u }, { sub_003B8B30, 0x000259A3u }, { sub_003B7840, 0x000259B5u },   /* 0x9A */
        { sub_003B7A20, 0x000259C7u }, { sub_003B8C30, 0x000259D9u }, { sub_003B7A90, 0x000259EBu },   /* 0x9D */
        { sub_003B8990, 0x000259FDu }, { sub_003B89C0, 0x00025A0Fu }, { sub_003B8A30, 0x00025A21u },   /* 0xA0 */
        { sub_003B8AA0, 0x00025A33u }, { sub_003B8AC0, 0x00025A45u }, { sub_003B8AE0, 0x00025A57u },   /* 0xA3 */
    };
    const uint32_t i = state - D3D_RS_LAZY_END;
    if (i >= sizeof complex_state / sizeof *complex_state)
        return;
    rd_push(value);
    rd_push(complex_state[i].from);
    complex_state[i].set();
}

/* The texture states with a function: border colour, colour key, coordinate
 * index and the bump environment, stdcall. 0x1F and above do nothing. */
extern void sub_003B7D70(void); extern void sub_003B7EF0(void); extern void sub_003B7F30(void); extern void sub_003B7E80(void);
void render_state_call_SetComplexTextureState(uint32_t stage, uint32_t type, uint32_t value)
{
    if ((int32_t)type > 0x1E)
        return;
    rd_push(value);
    if ((int32_t)type <= 0x1B)
        rd_push(type);
    rd_push(stage);
    switch (type) {
    case 0x1C: rd_push(0x00032B20u); sub_003B7D70(); break;
    case 0x1D: rd_push(0x00032B35u); sub_003B7EF0(); break;
    case 0x1E: rd_push(0x00032B4Au); sub_003B7F30(); break;
    default:   rd_push(0x00032B60u); sub_003B7E80(); break;
    }
}

/* ---- vertex shader constants -------------------------------------------- */

/* Four words from v to p, and with keep (a constant) to s as well. Integer
 * moves: they forward from whatever wrote v word by word, and two of their
 * stores fit in a cycle, so 8 byte moves would save nothing. */
static __forceinline void rd_send4(uint32_t *p, uint32_t *s, const uint32_t *v, const int keep)
{
    uint32_t a = v[0], b = v[1];
    p[0] = a; if (keep) s[0] = a;
    p[1] = b; if (keep) s[1] = b;
    a = v[2]; b = v[3];
    p[2] = a; if (keep) s[2] = a;
    p[3] = b; if (keep) s[3] = b;
}

/* D3DDevice_SetVertexShaderConstantNotInlineFast (0x003BB4F0, registers:
 * register of the GPU, data; stdcall: words): commands of 16 words and one
 * with the rest, room asked for before each full one. With keep the
 * words go to s as well, which spares the title's separate copy into RD_SENT;
 * the library, called for room in between, never reads that. */
static __forceinline void rd_send(uint32_t reg, const uint32_t *v, uint32_t words, uint32_t *s, const int keep)
{
    uint32_t put = D3D_Room();
    uint32_t *p = NM_U(put);
    int i;
    p[0] = PB_CONSTANT_LOAD;
    p[1] = reg;
    p += 2;
    put += 8;
    while (words >= 16) {
        p[0] = PB_CONSTANTS + (16u << 18);
        p++;
        for (i = 4; i; i--) {
            rd_send4(p, s, v, keep);
            p += 4;
            v += 4;
            s += 4;
        }
        put += 68;
        words -= 16;
        if (!words) {
            D3D_Advance(put);
            return;
        }
        if (words >= 16 && put >= *NM_U(D3D_DEVICE + D3D_LIMIT)) {
            D3D_Advance(put);
            put = D3DDevice_MakeSpace();
            p = NM_U(put);
        }
    }
    *p++ = PB_CONSTANTS | words << 18;
    put += 4 + words * 4;
    for (; words >= 4; words -= 4) {
        rd_send4(p, s, v, keep);
        p += 4;
        v += 4;
        s += 4;
    }
    for (; words; words--) {
        const uint32_t a = *v++;
        *p++ = a;
        if (keep)
            *s++ = a;
    }
    D3D_Advance(put);
}

void D3DDevice_SetVertexShaderConstantNotInlineFast(uint32_t reg, const uint32_t *v, uint32_t words)
{
    rd_send(reg, v, words, NM_U(RD_SENT), 0);
}

/* RenderDevice_SetVertexConstants (0x001DA100, cdecl: register of the title,
 * data, count of four floats): sends them unless the GPU has them already.
 * Most calls end in the compare: four words at a time without a jump between
 * them, from the first register on, where matrices that differ do differ. */
void RenderDevice_SetVertexConstants(uint32_t reg, const uint32_t *v, uint32_t count)
{
    uint32_t *s = NULL;
    if (*NM_B(RD_CACHE_ON)) {
        const uint32_t *a = v, *end = v + count * 4u;
        const uint32_t *b;
        s = NM_U(RD_SENT + reg * 16u);
        for (b = s; ; a += 4, b += 4) {
            if (a == end)
                return;
            if ((a[0] ^ b[0]) | (a[1] ^ b[1]) | (a[2] ^ b[2]) | (a[3] ^ b[3]))
                break;
        }
    }
    reg += RD_FIRST_REGISTER;
    if (count == 1) {
        if (s) {
            const uint32_t a = v[0], b = v[1], c = v[2], d = v[3];
            s[0] = a; s[1] = b; s[2] = c; s[3] = d;
        }
        D3DDevice_SetVertexShaderConstant1Fast(reg, v);
    } else if (s)
        rd_send(reg, v, count * 4u, s, 1);
    else
        D3DDevice_SetVertexShaderConstantNotInlineFast(reg, v, count * 4u);
}

/* ---- matrices ------------------------------------------------------------ */

/* XGMatrixMultiply (0x0026DF2C, stdcall: out, a, b): the title's packed
 * operations in its order, ((x + y) + z) + w per row. b and out lie on 16
 * bytes and apart, as every caller here has them; out may be a, which is why
 * each row is stored before the next is read. The rows of b are read through
 * the type, not with _mm_load_ps: that becomes a movups, five operations on
 * an Athlon and VectorPath, where a memory operand of mulps costs nothing
 * extra. The same for the store: two halves, one DirectPath operation each,
 * from which the next product's movlps forwards.
 * Of two different NaNs the first operand's comes through, and the compiler
 * is free to turn an addition round: after a change here look at the listing,
 * the sum must be the first operand of all three addps. */
static __declspec(noinline) void __fastcall rd_multiply(float *out, const float *a, const float *b)
{
    const __m128 *const row = (const __m128 *)b;
    __m128 x = _mm_setzero_ps(), y, z = x, w;
    int i;
    for (i = 4; i; i--) {
        x = _mm_loadl_pi(x, (const __m64 *)a);           /* x y . . */
        z = _mm_loadl_pi(z, (const __m64 *)(a + 2));
        x = _mm_unpacklo_ps(x, x);                       /* x x y y */
        z = _mm_unpacklo_ps(z, z);
        y = _mm_movehl_ps(x, x);
        y = _mm_mul_ps(y, row[1]);
        _ReadWriteBarrier();             /* no instruction: keeps the sum x + y and not y + x, see above */
        x = _mm_movelh_ps(x, x);
        x = _mm_mul_ps(x, row[0]);
        x = _mm_add_ps(x, y);
        w = _mm_movehl_ps(z, z);
        z = _mm_movelh_ps(z, z);
        x = _mm_add_ps(x, _mm_mul_ps(z, row[2]));
        x = _mm_add_ps(x, _mm_mul_ps(w, row[3]));
        _mm_storel_pi((__m64 *)out, x);
        _mm_storeh_pi((__m64 *)(out + 2), x);
        a += 4;
        out += 4;
    }
}

/* The mirror's matrix. The plane changes once a pass and the world matrix
 * for every object, so the last one is kept. Its x87 arithmetic is the
 * lifted code's, and the guest's precision is part of the key. */
static const float *rd_mirror(void)
{
    static __declspec(align(16)) uint32_t matrix[16];
    static uint32_t key[5];
    static int known;
    const uint32_t *const plane = NM_U(RD_MIRROR_PLANE);
    const uint32_t control = g_fp_control_word;
    if (!known || ((plane[0] ^ key[0]) | (plane[1] ^ key[1]) | (plane[2] ^ key[2]) | (plane[3] ^ key[3]) | (control ^ key[4]))) {
        const uint32_t esp = g_esp, out = (esp - 0x40u) & ~15u;
        key[0] = plane[0]; key[1] = plane[1]; key[2] = plane[2]; key[3] = plane[3];
        key[4] = control;
        g_esp = out;
        render_state_call_XGMatrixReflect(out, RD_MIRROR_PLANE);
        g_esp = esp;
        rd_copy16(matrix, NM_U(out));
        known = 1;
    }
    return (const float *)matrix;
}

/* RenderDevice_SetWorldMatrix (0x001D9EF0, cdecl: matrix). */
void RenderDevice_SetWorldMatrix(const uint32_t *m)
{
    uint32_t *const world = NM_U(RD_MATRIX_WORLD);
    uint32_t *const drawn = NM_U(RD_MATRIX_DRAWN);
    if (*NM_B(RD_MIRROR_ON)) {
        rd_copy16(world, m);
        rd_multiply((float *)drawn, (const float *)m, rd_mirror());
    } else {
        /* written out: both places are constants, and a loop would keep a pointer for each word */
#define RD_ROW(i) { \
            const uint32_t a = m[i], b = m[(i) + 1], c = m[(i) + 2], d = m[(i) + 3]; \
            world[i] = a; world[(i) + 1] = b; world[(i) + 2] = c; world[(i) + 3] = d; \
            drawn[i] = a; drawn[(i) + 1] = b; drawn[(i) + 2] = c; drawn[(i) + 3] = d; }
        RD_ROW(0) RD_ROW(4) RD_ROW(8) RD_ROW(12)
#undef RD_ROW
    }
    *NM_U(RD_VALID) &= ~(RD_WORLD_VIEW | RD_WORLD | RD_WORLD_VIEW_PROJ);
    *NM_U(RD_PENDING) |= RD_WORLD_VIEW | RD_WORLD_VIEW_PROJ;
}

/* A matrix as four constants, column by column: XGMatrixTranspose
 * (0x0026E02A) and RenderDevice_SetVertexConstants of the result in one, with
 * no matrix in between. The compare reads the columns straight from m. */
static __declspec(noinline) void __fastcall rd_upload_matrix(uint32_t reg, const uint32_t *m)
{
    uint32_t *s = NULL;
    uint32_t put, *p;
    if (*NM_B(RD_CACHE_ON)) {
        s = NM_U(RD_SENT + reg * 16u);
#define RD_DIFFERS(c) ((m[c] ^ s[4 * (c)]) | (m[4 + (c)] ^ s[4 * (c) + 1]) | (m[8 + (c)] ^ s[4 * (c) + 2]) | (m[12 + (c)] ^ s[4 * (c) + 3]))
        if (!RD_DIFFERS(0) && !RD_DIFFERS(1) && !RD_DIFFERS(2) && !RD_DIFFERS(3))
            return;
#undef RD_DIFFERS
    }
    put = D3D_Room();
    p = NM_U(put);
    p[0] = PB_CONSTANT_LOAD;
    p[1] = reg + RD_FIRST_REGISTER;
    p[2] = PB_CONSTANTS + (16u << 18);
#define RD_COLUMN(c) { \
        uint32_t a = m[c], b = m[4 + (c)]; \
        p[3 + 4 * (c)] = a; p[4 + 4 * (c)] = b; \
        if (s) { s[4 * (c)] = a; s[4 * (c) + 1] = b; } \
        a = m[8 + (c)]; b = m[12 + (c)]; \
        p[5 + 4 * (c)] = a; p[6 + 4 * (c)] = b; \
        if (s) { s[4 * (c) + 2] = a; s[4 * (c) + 3] = b; } }
    if (s) {
        RD_COLUMN(0) RD_COLUMN(1) RD_COLUMN(2) RD_COLUMN(3)
    } else {
        RD_COLUMN(0) RD_COLUMN(1) RD_COLUMN(2) RD_COLUMN(3)
    }
#undef RD_COLUMN
    D3D_Advance(put + 0x4Cu);
}

/* RenderDevice_UploadMatrixConstants (0x001DA670, cdecl, no arguments): the
 * matrices the shader wants and the GPU does not have, in the title's order.
 * The products are made here, only when a shader wants them. */
static __forceinline void rd_upload_matrices(uint32_t wanted)
{
    uint32_t valid = *NM_U(RD_VALID), send = wanted & ~valid & RD_MATRICES;
    if (!send)
        return;
    if (wanted & (RD_WORLD_VIEW | RD_WORLD_VIEW_PROJ)) {
        const uint32_t before = *NM_U(RD_PENDING);
        uint32_t pending = before;
        if (pending & RD_WORLD_VIEW) {
            rd_multiply(NM_F(RD_MATRIX_WV), NM_F(RD_MATRIX_DRAWN), NM_F(RD_MATRIX_VIEW));
            pending &= ~RD_WORLD_VIEW;
            valid &= ~RD_WORLD_VIEW;
        }
        if (pending & wanted & RD_WORLD_VIEW_PROJ) {
            rd_multiply(NM_F(RD_MATRIX_WVP), NM_F(RD_MATRIX_WV), NM_F(RD_MATRIX_PROJ));
            pending &= ~RD_WORLD_VIEW_PROJ;
            valid &= ~RD_WORLD_VIEW_PROJ;
        }
        if (pending != before)
            *NM_U(RD_PENDING) = pending;
        send = wanted & ~valid & RD_MATRICES;
    }
    if (send & RD_WORLD_VIEW)
        rd_upload_matrix(0x49, NM_U(RD_MATRIX_WV));
    if (send & RD_WORLD_VIEW_PROJ)
        rd_upload_matrix(0x55, NM_U(RD_MATRIX_WVP));
    if (send & RD_WORLD)
        rd_upload_matrix(0x51, NM_U(RD_MATRIX_DRAWN));
    if (send & RD_VIEW)
        rd_upload_matrix(0x45, NM_U(RD_MATRIX_VIEW));
    if (send & RD_PROJ)
        rd_upload_matrix(0x4D, NM_U(RD_MATRIX_PROJ));
    *NM_U(RD_VALID) = valid | send;
}

void RenderDevice_UploadMatrixConstants(void)
{
    rd_upload_matrices(*NM_U(RD_WANTED));
}

/* ---- the single constants ----------------------------------------------- */

/* Four words for one register of the title, unless the GPU has them. */
static __forceinline void rd_upload4(uint32_t reg, uint32_t a, uint32_t b, uint32_t c, uint32_t d)
{
    uint32_t put, *p;
    if (*NM_B(RD_CACHE_ON)) {
        uint32_t *const s = NM_U(RD_SENT + reg * 16u);
        if (!((s[0] ^ a) | (s[1] ^ b) | (s[2] ^ c) | (s[3] ^ d)))
            return;
        s[0] = a; s[1] = b; s[2] = c; s[3] = d;
    }
    put = D3D_RoomFor(0x1C);
    p = NM_U(put);
    p[0] = PB_CONSTANT_LOAD;
    p[1] = reg + RD_FIRST_REGISTER;
    p[2] = PB_CONSTANTS + (4u << 18);
    p[3] = a; p[4] = b; p[5] = c; p[6] = d;
    D3D_Advance(put + 0x1Cu);
}

/* The same as a call, for four words in the title's data. */
static __declspec(noinline) void __fastcall rd_upload_at(uint32_t reg, const uint32_t *v)
{
    rd_upload4(reg, v[0], v[1], v[2], v[3]);
}

/* RenderDevice_UploadLightConstants (0x001DA830, cdecl, no arguments). */
static __forceinline void rd_upload_lights(uint32_t wanted)
{
    if (!(wanted & RD_WANT_LIGHTS))
        return;
    if (wanted & RD_WANT_SUN) {
        const uint32_t *const sun = NM_U(RD_SUN_DIRECTION);
        rd_upload4(0x5C, sun[0], sun[1], sun[2], 0);
    }
    if (wanted & RD_WANT_BA)
        rd_upload_at(0x5A, NM_U(RD_CONST_BA));
    if (wanted & RD_WANT_BB)
        rd_upload_at(0x5B, NM_U(RD_CONST_BB));
    if (wanted & RD_WANT_BD)
        rd_upload_at(0x5D, NM_U(RD_CONST_BD));
    if (wanted & RD_WANT_B9)
        rd_upload_at(0x59, NM_U(RD_CONST_B9));
}

void RenderDevice_UploadLightConstants(void)
{
    rd_upload_lights(*NM_U(RD_WANTED));
}

/* RenderDevice_UploadFixedConstant (0x001DAA70, cdecl, no arguments):
 * 0, 1, 2 and 0.5, which the title reads from its constant data. */
static __forceinline void rd_upload_fixed(uint32_t wanted)
{
    if (wanted & RD_WANT_FIXED)
        rd_upload4(0x44, 0, 0x3F800000u, 0x40000000u, 0x3F000000u);
}

/* RenderDevice_FlushConstants (0x001DAB10, cdecl, no arguments), before every
 * draw. What is wanted does not change on the way. */
void RenderDevice_FlushConstants(void)
{
    const uint32_t wanted = *NM_U(RD_WANTED);
    rd_upload_matrices(wanted);
    rd_upload_lights(wanted);
    rd_upload_fixed(wanted);
}

/* ---- Direct3D: vertex shaders, immediate drawing ------------------------- */

/* D3DDevice_SelectVertexShader (0x003BB770, stdcall: handle, address): the
 * program loaded at that address, and with a handle its vertex format. */
void D3DDevice_SelectVertexShader(uint32_t handle, uint32_t address)
{
    uint32_t put;
    if (handle) {
        const uint32_t before = *NM_U(*NM_U(D3D_DEVICE + D3D_VERTEX_SHADER) + 4u);
        const uint32_t shader = handle - 1u;           /* a handle is the object's address + 1 */
        *NM_U(D3D_DEVICE + D3D_VERTEX_SHADER) = shader;
        *NM_U(D3D_DEVICE + D3D_VERTEX_HANDLE) = handle;
        *NM_U(D3D_DIRTY) |= 0x70u;
        if ((*NM_U(shader + 4u) ^ before) & 0x13u) {
            uint32_t *p;
            *NM_U(D3D_DIRTY) |= 0x1000u;
            put = render_state_call_CommonSetViewport(D3D_DEVICE, D3D_Room());
            p = NM_U(put);
            p[0] = PB_PROGRAM_MODE;
            p[1] = 6;
            p[2] = *NM_U(shader + 4u) & 1u;
            D3D_Advance(put + 12u);
        }
    }
    put = D3D_Room();
    NM_U(put)[0] = PB_PROGRAM_START;
    NM_U(put)[1] = address;
    D3D_Advance(put + 8u);
    *NM_U(D3D_DEVICE + D3D_VERTEX_ADDRESS) = address;
}

/* D3DDevice_SelectVertexShaderDirect (0x003BB080, stdcall: vertex format or
 * 0, address). 256 bytes as movlps: one DirectPath instruction per 8. */
void D3DDevice_SelectVertexShaderDirect(uint32_t format, uint32_t address)
{
    if (format) {
        const __m64 *from = (const __m64 *)NM_U(format);
        __m64 *to = (__m64 *)NM_U(D3D_DIRECT_FORMAT);
        __m128 a = _mm_setzero_ps(), b = _mm_setzero_ps();
        int i;
        for (i = 0; i < 32; i += 2) {
            a = _mm_loadl_pi(a, from + i);     _mm_storel_pi(to + i, a);
            b = _mm_loadl_pi(b, from + i + 1); _mm_storel_pi(to + i + 1, b);
        }
    }
    D3DDevice_SelectVertexShader(format ? D3D_DIRECT_SHADER | 1u : 0, address);
}

/* D3DDevice_Begin (0x003BAD90, stdcall: primitive). The lazy state is looked
 * at here first: often there is none. */
void D3DDevice_Begin(uint32_t primitive)
{
    const uint32_t dirty = *NM_U(D3D_DIRTY);
    uint32_t put;
    if (dirty & D3D_DIRTY_LAZY)
        render_state_call_LazySetState();
    else
        *NM_U(D3D_DIRTY) = dirty & D3D_DIRTY_KEPT;
    put = D3D_Room();
    NM_U(put)[0] = PB_BEGIN_END;
    NM_U(put)[1] = primitive;
    D3D_Advance(put + 8u);
    *NM_U(D3D_DEVICE + D3D_FLAGS) |= D3D_IN_BEGIN;
}

/* D3DDevice_End (0x003BADD0, stdcall, no arguments). */
void D3DDevice_End(void)
{
    const uint32_t put = D3D_Room();
    uint32_t flags;
    NM_U(put)[0] = PB_BEGIN_END;
    NM_U(put)[1] = 0;
    D3D_Advance(put + 8u);
    flags = *NM_U(D3D_DEVICE + D3D_FLAGS);
    *NM_U(D3D_DEVICE + D3D_FLAGS) = flags & ~(D3D_IN_BEGIN | D3D_FENCE_WAITS);
    if (flags & D3D_FENCE_WAITS)
        render_state_call_SetFence(1);
}

/* D3D_ParseProgram (0x003BB010, stdcall: where, program, words): in commands
 * of up to 32 words; the end of them. words is not 0. */
static uint32_t rd_put_program(uint32_t put, const uint32_t *program, uint32_t words)
{
    uint32_t *p = NM_U(put), n, i;
    put += words * 4u + ((words + 31u) >> 5) * 4u;
    for (; words; words -= n) {
        n = words < 32u ? words : 32u;
        *p++ = (n << 18) + PB_PROGRAM;
        for (i = 0; i < n; i++)
            *p++ = *program++;
    }
    return put;
}

/* D3D_CommonSetPassthroughProgram (0x003BB970, thiscall: device): for a
 * shader of vertices already on the screen (bit 2 of its flags), the library's
 * own program with the screen scale and offset. The three operations are the
 * title's x87's. */
void D3D_CommonSetPassthroughProgram(uint32_t device)
{
    const uint32_t *const d = NM_U(device);
    const float *const f = NM_F(device);
    uint32_t put, *p, program = 0x003C6918u, words = 0x30;
    double w, half;
    if (!(*NM_U(d[D3D_VERTEX_SHADER / 4] + 4u) & 2u))
        return;
    if (*NM_U(D3D_RS(D3D_RS_FOG_TABLE))) {
        program = 0x003C67A8u;
        if (d[D3D_FLAGS / 4] & 2u) {
            program = 0x003C6868u;
            words = 0x2C;
        }
    }
    put = D3DDevice_BeginStateBig(words + 0x1Eu);
    p = NM_U(put);
    p[0] = PB_CONSTANT_LOAD;
    p[1] = 0;
    p[2] = PB_CONSTANTS + (8u << 18);
    if (*NM_U(D3D_RS(D3D_RS_Z_ENABLE)) == 2)
        w = RECOMP_FP_PC((double)f[D3D_SCALE_Z / 4] * f[D3D_SCALE_W / 4]);
    else
        w = NM_K(NM_ONE);
    p[3] = d[D3D_SCALE_X / 4];
    p[4] = d[D3D_SCALE_Y / 4];
    p[5] = d[D3D_SCALE_Z / 4];
    *(float *)(p + 6) = (float)w;
    half = NM_K(NM_ZERO);
    if ((d[D3D_FLAGS / 4] & D3D_JITTER) && *NM_U(D3D_RS(D3D_RS_MULTISAMPLE)))
        half = NM_K(NM_HALF);
    *(float *)(p + 7) = (float)RECOMP_FP_PC(f[D3D_OFFSET_X / 4] - half);
    *(float *)(p + 8) = (float)RECOMP_FP_PC(f[D3D_OFFSET_Y / 4] - half);
    p[9] = 0;
    p[10] = 0;
    p[11] = PB_PROGRAM_LOAD;
    p[12] = 0;
    *NM_U(device + D3D_PUT) = rd_put_program(put + 0x34u, NM_U(program), words);
}

/* ---- guest entries ------------------------------------------------------- */

/* a and b, n bytes each, overlap without being the same place */
static __forceinline int rd_partly_over(uint32_t a, uint32_t b, uint32_t n)
{
    return a != b && a - b + n - 1u < 2u * n - 1u;
}
/* a matrix the title sets lies partly over the one it is copied to */
#define RD_CLEAR_OF(m, to) (!rd_partly_over((m), (to), 0x40u))
#define RD_ARG(n) (*NM_U(esp + 4u * (n)))

extern void sub_001DA100_gen(void);
void nat_001DA100(void)
{
    const uint32_t esp = g_esp, reg = RD_ARG(1), v = RD_ARG(2), count = RD_ARG(3);
    if (FZ_HOT() != 1 || count > 256u || rd_partly_over(v, RD_SENT + reg * 16u, count * 16u)) {
        sub_001DA100_gen();
        return;
    }
    RenderDevice_SetVertexConstants(reg, NM_U(v), count);
    g_esp = esp + 4;
}

extern void sub_001DA670_gen(void);
void nat_001DA670(void)
{
    if (FZ_HOT() != 1) {
        sub_001DA670_gen();
        return;
    }
    RenderDevice_UploadMatrixConstants();
    g_esp += 4;
}

extern void sub_001DA830_gen(void);
void nat_001DA830(void)
{
    if (FZ_HOT() != 1) {
        sub_001DA830_gen();
        return;
    }
    RenderDevice_UploadLightConstants();
    g_esp += 4;
}

extern void sub_001DAA70_gen(void);
void nat_001DAA70(void)
{
    if (FZ_HOT() != 1) {
        sub_001DAA70_gen();
        return;
    }
    rd_upload_fixed(*NM_U(RD_WANTED));
    g_esp += 4;
}

extern void sub_001DAB10_gen(void);
void nat_001DAB10(void)
{
    if (FZ_HOT() != 1) {
        sub_001DAB10_gen();
        return;
    }
    RenderDevice_FlushConstants();
    g_esp += 4;
}

extern void sub_001D9EF0_gen(void);
void nat_001D9EF0(void)
{
    const uint32_t esp = g_esp, m = RD_ARG(1);
    if (FZ_HOT() != 1 || !RD_CLEAR_OF(m, RD_MATRIX_WORLD) || !RD_CLEAR_OF(m, RD_MATRIX_DRAWN)) {
        sub_001D9EF0_gen();
        return;
    }
    RenderDevice_SetWorldMatrix(NM_U(m));
    g_esp = esp + 4;
}

extern void sub_001D8D80_gen(void);
void nat_001D8D80(void)
{
    const uint32_t esp = g_esp, m = RD_ARG(1);
    if (FZ_HOT() != 1 || !RD_CLEAR_OF(m, RD_MATRIX_VIEW)) {
        sub_001D8D80_gen();
        return;
    }
    RenderDevice_SetViewMatrix(NM_U(m));
    g_esp = esp + 4;
}

extern void sub_001D8DC0_gen(void);
void nat_001D8DC0(void)
{
    const uint32_t esp = g_esp, m = RD_ARG(1);
    if (FZ_HOT() != 1 || !RD_CLEAR_OF(m, RD_MATRIX_PROJ)) {
        sub_001D8DC0_gen();
        return;
    }
    RenderDevice_SetProjectionMatrix(NM_U(m));
    g_esp = esp + 4;
}

extern void sub_001D8E00_gen(void);
void nat_001D8E00(void)
{
    const uint32_t esp = g_esp, out = RD_ARG(1);
    if (FZ_HOT() != 1 || !RD_CLEAR_OF(out, RD_MATRIX_VIEW)) {
        sub_001D8E00_gen();
        return;
    }
    RenderDevice_GetViewMatrix(NM_U(out));
    g_esp = esp + 4;
}

extern void sub_001D8E40_gen(void);
void nat_001D8E40(void)
{
    const uint32_t esp = g_esp, out = RD_ARG(1);
    if (FZ_HOT() != 1 || !RD_CLEAR_OF(out, RD_MATRIX_PROJ)) {
        sub_001D8E40_gen();
        return;
    }
    RenderDevice_GetProjectionMatrix(NM_U(out));
    g_esp = esp + 4;
}

extern void sub_001D8E80_gen(void);
void nat_001D8E80(void)
{
    const uint32_t esp = g_esp;
    if (FZ_HOT() != 1) {
        sub_001D8E80_gen();
        return;
    }
    RenderDevice_SetPixelShader(RD_ARG(1));
    g_esp = esp + 4;
}

extern void sub_003BACA0_gen(void);
void nat_003BACA0(void)
{
    const uint32_t esp = g_esp;
    if (FZ_HOT() != 1) {
        sub_003BACA0_gen();
        return;
    }
    D3DDevice_SetVertexData2f(RD_ARG(1), RD_ARG(2), RD_ARG(3));
    g_esp = esp + 16;
}

extern void sub_003BACE0_gen(void);
void nat_003BACE0(void)
{
    const uint32_t esp = g_esp;
    if (FZ_HOT() != 1) {
        sub_003BACE0_gen();
        return;
    }
    D3DDevice_SetVertexData4f(RD_ARG(1), RD_ARG(2), RD_ARG(3), RD_ARG(4), RD_ARG(5));
    g_esp = esp + 24;
}

extern void sub_003BAD40_gen(void);
void nat_003BAD40(void)
{
    const uint32_t esp = g_esp;
    if (FZ_HOT() != 1) {
        sub_003BAD40_gen();
        return;
    }
    D3DDevice_SetVertexDataColor(RD_ARG(1), RD_ARG(2));
    g_esp = esp + 12;
}

extern void sub_003BAD90_gen(void);
void nat_003BAD90(void)
{
    const uint32_t esp = g_esp;
    if (FZ_HOT() != 1) {
        sub_003BAD90_gen();
        return;
    }
    D3DDevice_Begin(RD_ARG(1));
    g_esp = esp + 8;
}

extern void sub_003BADD0_gen(void);
void nat_003BADD0(void)
{
    if (FZ_HOT() != 1) {
        sub_003BADD0_gen();
        return;
    }
    D3DDevice_End();
    g_esp += 4;
}

extern void sub_003B7500_gen(void);
void nat_003B7500(void)
{
    if (FZ_HOT() != 1) {
        sub_003B7500_gen();
        return;
    }
    D3DDevice_SetRenderState_Simple(g_ecx, g_edx);
    g_esp += 4;
}

extern void sub_00025800_gen(void);
void nat_00025800(void)
{
    const uint32_t esp = g_esp;
    if (FZ_HOT() != 1) {
        sub_00025800_gen();
        return;
    }
    D3DDevice_SetRenderState(RD_ARG(1), RD_ARG(2));
    g_esp = esp + 4;
}

extern void sub_00032AB0_gen(void);
void nat_00032AB0(void)
{
    const uint32_t esp = g_esp;
    if (FZ_HOT() != 1) {
        sub_00032AB0_gen();
        return;
    }
    D3DDevice_SetTextureState(RD_ARG(1), RD_ARG(2), RD_ARG(3));
    g_esp = esp + 4;
}

extern void sub_003BB5D0_gen(void);
void nat_003BB5D0(void)
{
    const uint32_t esp = g_esp;
    if (FZ_HOT() != 1) {
        sub_003BB5D0_gen();
        return;
    }
    D3DDevice_SetStreamSource(RD_ARG(1), RD_ARG(2), RD_ARG(3));
    g_esp = esp + 16;
}

extern void sub_003BD810_gen(void);
void nat_003BD810(void)
{
    const uint32_t esp = g_esp;
    if (FZ_HOT() != 1) {
        sub_003BD810_gen();
        return;
    }
    g_eax = D3DDevice_BeginStateBig(RD_ARG(1));
    g_esp = esp + 8;
}

extern void sub_003B82C0_gen(void);
void nat_003B82C0(void)
{
    if (FZ_HOT() != 1) {
        sub_003B82C0_gen();
        return;
    }
    g_eax = D3D_CommonSetControl0(g_ecx, g_edx);
    g_esp += 4;
}

extern void sub_003BB080_gen(void);
void nat_003BB080(void)
{
    const uint32_t esp = g_esp, format = RD_ARG(1);
    if (FZ_HOT() != 1 || rd_partly_over(format, D3D_DIRECT_FORMAT, 0x100u)) {
        sub_003BB080_gen();
        return;
    }
    D3DDevice_SelectVertexShaderDirect(format, RD_ARG(2));
    g_esp = esp + 12;
}

extern void sub_003BB970_gen(void);
void nat_003BB970(void)
{
    const uint32_t device = g_ecx;
    if (FZ_HOT() != 1) {
        sub_003BB970_gen();
        return;
    }
    if (*NM_U(*NM_U(device + D3D_VERTEX_SHADER) + 4u) & 2u) {
        nm_x87_enter();
        D3D_CommonSetPassthroughProgram(device);
    }
    g_esp += 4;
}

extern void sub_003C0290_gen(void);
void nat_003C0290(void)
{
    if (FZ_HOT() != 1) {
        sub_003C0290_gen();
        return;
    }
    g_eax = D3D_Float2Int(NM_F(g_esp + 4));
    g_esp += 8;
}

/* Two leaves of the library that lifted code still calls by themselves. */
extern void sub_003BB4A0_gen(void);
void nat_003BB4A0(void)
{
    if (FZ_HOT() != 1) {
        sub_003BB4A0_gen();
        return;
    }
    D3DDevice_SetVertexShaderConstant1Fast(g_ecx, NM_U(g_edx));
    g_esp += 4;
}

extern void sub_003BB4F0_gen(void);
void nat_003BB4F0(void)
{
    const uint32_t esp = g_esp;
    if (FZ_HOT() != 1) {
        sub_003BB4F0_gen();
        return;
    }
    D3DDevice_SetVertexShaderConstantNotInlineFast(g_ecx, NM_U(g_edx), RD_ARG(1));
    g_esp = esp + 8;
}
