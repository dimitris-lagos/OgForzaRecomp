/* Render state on its way to the pushbuffer: the title's RenderDevice
 * (matrices and shared vertex shader constants, with the copy of what the GPU
 * has) and the small functions of the title's Direct3D library below it.
 *
 * The pushbuffer gets the words the title's code writes, in the same order,
 * and the title's variables end up the same; how the values travel is all
 * that differs. The functions take host pointers for data and integers for
 * the rest; floats that are only copied travel as uint32_t, so a NaN keeps
 * its bits and nothing waits for the FPU.
 *
 * With constant arguments the inline functions fold: a native caller of
 * D3DDevice_SetRenderState(state, value) with a known state gets the one path
 * of that state.
 *
 * Include after native_math.h. */
#ifndef FORZA_NATIVE_RENDER_STATE_H
#define FORZA_NATIVE_RENDER_STATE_H

/* ---- the RenderDevice of the title: guest addresses --------------------- */

#define RD_PENDING          0x005548F8u  /* products to multiply again: RD_WORLD_VIEW, RD_WORLD_VIEW_PROJ */
#define RD_WANTED           0x005548FCu  /* constants the shader in use reads: RD_VIEW ... RD_FIXED */
#define RD_CACHE_ON         0x00554904u  /* byte: compare with RD_SENT before sending */
#define RD_CONST_BB         0x0055495Cu  /* four floats each */
#define RD_CONST_BD         0x0055496Cu
#define RD_CONST_B9         0x0055497Cu
#define RD_SUN_DIRECTION    0x0055498Cu  /* three floats */
#define RD_PIXEL_SHADER     0x005DA1E8u  /* the one set last */
#define RD_VALID            0x005DA1F4u  /* matrices the GPU has: RD_VIEW ... */
#define RD_CONST_BA         0x005DA240u  /* four floats */
#define RD_MIRROR_ON        0x005DA3C0u  /* byte: the world is seen in RD_MIRROR_PLANE */
#define RD_MIRROR_PLANE     0x005DA3C4u  /* four floats */
#define RD_MATRIX_WORLD     0x005DDA10u  /* as it was set */
#define RD_MATRIX_DRAWN     0x005DDA50u  /* the same, mirrored when the mirror is on */
#define RD_MATRIX_VIEW      0x005DDA90u
#define RD_MATRIX_PROJ      0x005DDAD0u
#define RD_MATRIX_WV        0x005DDB10u  /* drawn world * view */
#define RD_MATRIX_WVP       0x005DDB50u  /* the same * projection */
#define RD_SENT             0x005DE190u  /* what the GPU has: 16 bytes per register of the title */
#define RD_FIRST_REGISTER   0x60u        /* the title's register 0 is this one of the GPU */

/* bits of RD_WANTED, RD_VALID and RD_PENDING */
#define RD_VIEW             0x001u
#define RD_WORLD_VIEW       0x002u
#define RD_PROJ             0x004u
#define RD_WORLD            0x008u
#define RD_WORLD_VIEW_PROJ  0x010u
#define RD_MATRICES         0x01Fu
#define RD_WANT_SUN         0x020u
#define RD_WANT_BA          0x040u
#define RD_WANT_BB          0x080u
#define RD_WANT_BD          0x100u
#define RD_WANT_B9          0x200u
#define RD_WANT_LIGHTS      0x3E0u
#define RD_WANT_FIXED       0x400u       /* (0, 1, 2, 0.5) */

/* ---- Direct3D: guest addresses ------------------------------------------ */

/* The device. The library reads its address from 0x003C8A48, which holds this
 * one from the creation of the device to its end and 0 otherwise: the only
 * device object is a static one. */
#define D3D_DEVICE          0x003C8A50u
/* offsets in it */
#define D3D_PUT             0x0000u      /* where the next word of the pushbuffer goes */
#define D3D_LIMIT           0x0004u      /* 0x204 bytes before the end of the room */
#define D3D_FLAGS           0x0008u
#define D3D_TIME            0x002Cu      /* of the commands being written; a resource keeps it */
#define D3D_VERTEX_SHADER   0x0794u      /* the object in use; its flags are at +4 */
#define D3D_VERTEX_HANDLE   0x0798u
#define D3D_VERTEX_ADDRESS  0x079Cu
#define D3D_SCALE_W         0x0944u      /* screen scale: floats */
#define D3D_SCALE_Z         0x0948u
#define D3D_SCALE_X         0x095Cu
#define D3D_SCALE_Y         0x0960u
#define D3D_OFFSET_X        0x0EF8u
#define D3D_OFFSET_Y        0x0EFCu
#define D3D_DEPTH_SURFACE   0x1A08u      /* 0: none; its format is the byte at +0xD */
#define D3D_IN_BEGIN        0x0800u      /* D3D_FLAGS: between Begin and End */
#define D3D_FENCE_WAITS     0x1000u      /* D3D_FLAGS: a fence to set after End */
#define D3D_JITTER          0x8000u      /* D3D_FLAGS */

#define D3D_DIRTY           0x003C85A8u  /* state to send before the next draw */
#define D3D_DIRTY_LAZY      0x00FF7F0Fu  /* the bits D3D_LazySetState has work for */
#define D3D_DIRTY_KEPT      0xC0000070u  /* the bits it leaves */
#define D3D_TEXTURE_STATES  0x003C85B0u  /* 32 words per stage */
#define D3D_TEXTURE_DIRTY   0x00486B80u  /* bits for D3D_DIRTY by type of texture state */
#define D3D_RENDER_STATES   0x003C87B0u  /* a word per render state */
#define D3D_RENDER_DIRTY    0x00486A68u  /* bits for D3D_DIRTY by render state */
#define D3D_RENDER_METHODS  0x00486C88u  /* command by simple render state */
#define D3D_STREAMS         0x003CAF08u  /* 12 bytes per stream: */
#define D3D_STREAM_STRIDE   0
#define D3D_STREAM_BUFFER   8
#define D3D_DIRECT_SHADER   0x003CAFC8u  /* vertex shader object of SelectVertexShaderDirect */
#define D3D_DIRECT_FORMAT   0x003CAFDCu  /* its 64 words of vertex format */
#define D3D_PB_SEGMENT      0x003CB240u  /* bytes asked for when the room is used up */
#define D3D_RS(state)       (D3D_RENDER_STATES + 4u * (state))
#define D3D_RS_SIMPLE_END   0x5C         /* below: sent at once */
#define D3D_RS_FOG_TABLE    0x5D
#define D3D_RS_LAZY_END     0x88         /* below: stored and marked in D3D_DIRTY */
#define D3D_RS_Z_ENABLE     0x8F         /* 2: a W buffer */
#define D3D_RS_MULTISAMPLE  0x98
#define D3D_RS_YUV          0xA0

/* D3DResource: a word of flags and counts, the data, the time of last use */
#define D3DR_COMMON         0
#define D3DR_TIME           8
#define D3DR_IN_DEVICE      0x00080000u  /* one use by the device, in D3DR_COMMON */
#define D3DR_USES           0x0078FFFFu  /* all references and uses */

/* words of the pushbuffer: count << 18 | (4 for a repeated method) | method */
#define PB_CONSTANT_LOAD    0x00041EA4u  /* + the first register */
#define PB_CONSTANTS        0x00000B80u  /* + count << 18 */
#define PB_PROGRAM_LOAD     0x00041E9Cu
#define PB_PROGRAM          0x00000B00u  /* + count << 18 */
#define PB_PROGRAM_START    0x00041EA0u
#define PB_PROGRAM_MODE     0x00081E94u
#define PB_BEGIN_END        0x000417FCu
#define PB_CONTROL0         0x00040290u
#define PB_VERTEX_DATA2     0x00081880u  /* + register * 8 */
#define PB_VERTEX_COLOR     0x00041940u  /* + register * 4 */
#define PB_VERTEX_DATA4     0x00100000u  /* + (register + 0x1A0) * 16 */
#define PB_VERTEX_POSITION4 0x00101518u

/* ---- calls out of this file (render_state.c) ---------------------------- */

/* D3D_MakeRequestedSpace: new room of the pushbuffer, its guest address. */
uint32_t render_state_call_MakeRequestedSpace(uint32_t least, uint32_t wanted);
void render_state_call_SetPixelShader(uint32_t shader);
void render_state_call_DestroyResource(uint32_t resource);
void render_state_call_SetComplexRenderState(uint32_t state, uint32_t value);
void render_state_call_SetComplexTextureState(uint32_t stage, uint32_t type, uint32_t value);

/* ---- the pushbuffer ------------------------------------------------------ */

/* D3DDevice_MakeSpace (0x003BD800, no arguments): room for a usual segment. */
static __forceinline uint32_t D3DDevice_MakeSpace(void)
{
    const uint32_t size = *NM_U(D3D_PB_SEGMENT);
    return render_state_call_MakeRequestedSpace(size >> 1, size);
}

/* The guest address to write at. Commands of up to 0x204 bytes need no more
 * than this: the limit lies that far before the end. */
static __forceinline uint32_t D3D_Room(void)
{
    const uint32_t put = *NM_U(D3D_DEVICE + D3D_PUT);
    return put < *NM_U(D3D_DEVICE + D3D_LIMIT) ? put : D3DDevice_MakeSpace();
}

/* The other form the library has: n bytes must end below the limit. */
static __forceinline uint32_t D3D_RoomFor(uint32_t n)
{
    uint32_t put;
    while ((put = *NM_U(D3D_DEVICE + D3D_PUT)) + n >= *NM_U(D3D_DEVICE + D3D_LIMIT))
        D3DDevice_MakeSpace();
    return put;
}

static __forceinline void D3D_Advance(uint32_t put)
{
    *NM_U(D3D_DEVICE + D3D_PUT) = put;
}

/* D3DDevice_BeginStateBig (0x003BD810, stdcall: words): the guest address of
 * room for that many words, which the caller writes and then advances over. */
static __forceinline uint32_t D3DDevice_BeginStateBig(uint32_t words)
{
    const uint32_t put = *NM_U(D3D_DEVICE + D3D_PUT);
    uint32_t need, half, size;
    if (put + words * 4u < *NM_U(D3D_DEVICE + D3D_LIMIT) + 0x200u)
        return put;
    need = words * 4u + 0x204u;
    size = *NM_U(D3D_PB_SEGMENT);
    half = size >> 1;
    return render_state_call_MakeRequestedSpace(need > half ? need : half, need > size ? need : size);
}

/* ---- immediate vertex data ----------------------------------------------- */

/* D3DDevice_SetVertexData2f (0x003BACA0, stdcall: register, a, b). */
static __forceinline void D3DDevice_SetVertexData2f(uint32_t reg, uint32_t a, uint32_t b)
{
    const uint32_t put = D3D_Room();
    uint32_t *const p = NM_U(put);
    p[0] = reg * 8u + PB_VERTEX_DATA2;
    p[1] = a;
    p[2] = b;
    D3D_Advance(put + 12u);
}

/* D3DDevice_SetVertexData4f (0x003BACE0, stdcall: register, a, b, c, d);
 * register -1 is the position that ends a vertex. */
static __forceinline void D3DDevice_SetVertexData4f(uint32_t reg, uint32_t a, uint32_t b, uint32_t c, uint32_t d)
{
    const uint32_t put = D3D_Room();
    uint32_t *const p = NM_U(put);
    p[0] = reg == 0xFFFFFFFFu ? PB_VERTEX_POSITION4 : ((reg + 0x1A0u) << 4) + PB_VERTEX_DATA4;
    p[1] = a;
    p[2] = b;
    p[3] = c;
    p[4] = d;
    D3D_Advance(put + 20u);
}

/* D3DDevice_SetVertexDataColor (0x003BAD40, stdcall: register, colour): red
 * and blue change places, which is a byte swap and a turn by one byte. */
static __forceinline void D3DDevice_SetVertexDataColor(uint32_t reg, uint32_t color)
{
    const uint32_t put = D3D_Room();
    uint32_t *const p = NM_U(put);
    p[0] = reg * 4u + PB_VERTEX_COLOR;
    p[1] = _rotr(_byteswap_ulong(color), 8);
    D3D_Advance(put + 8u);
}

/* ---- render and texture states ------------------------------------------- */

/* D3DDevice_SetRenderState_Simple (0x003B7500, registers: command, value). */
static __forceinline void D3DDevice_SetRenderState_Simple(uint32_t command, uint32_t value)
{
    const uint32_t put = D3D_RoomFor(8);
    uint32_t *const p = NM_U(put);
    D3D_Advance(put + 8u);
    p[0] = command;
    p[1] = value;
}

/* D3DDevice_SetRenderState (0x00025800, cdecl: state, value). */
static __forceinline void D3DDevice_SetRenderState(uint32_t state, uint32_t value)
{
    if ((int32_t)state < D3D_RS_SIMPLE_END)
        D3DDevice_SetRenderState_Simple(*NM_U(state * 4u + D3D_RENDER_METHODS), value);
    else if ((int32_t)state < D3D_RS_LAZY_END) {
        *NM_U(D3D_DIRTY) |= *NM_U(state * 4u + D3D_RENDER_DIRTY);
        *NM_U(D3D_RS(state)) = value;
    } else
        render_state_call_SetComplexRenderState(state, value);
}

/* D3DDevice_SetTextureState (0x00032AB0, cdecl: stage, type, value). */
static __forceinline void D3DDevice_SetTextureState(uint32_t stage, uint32_t type, uint32_t value)
{
    if ((int32_t)type < 0x16) {
        *NM_U(D3D_DIRTY) |= (int32_t)type < 0xC ? 1u << (stage & 31u) : *NM_U(type * 4u + D3D_TEXTURE_DIRTY);
        *NM_U((stage * 32u + type) * 4u + D3D_TEXTURE_STATES) = value;
    } else
        render_state_call_SetComplexTextureState(stage, type, value);
}

/* D3DDevice_SetStreamSource (0x003BB5D0, stdcall: stream, vertex buffer,
 * stride). The buffer that was there keeps the time of its last use and goes
 * when nothing refers to it any more. */
static __forceinline void D3DDevice_SetStreamSource(uint32_t stream, uint32_t buffer, uint32_t stride)
{
    uint32_t *const slot = NM_U(D3D_STREAMS + stream * 12u);
    uint32_t old, before;
    if (buffer)
        *NM_U(buffer + D3DR_COMMON) += D3DR_IN_DEVICE;
    old = slot[D3D_STREAM_BUFFER / 4];
    if (old) {
        uint32_t *const o = NM_U(old);
        uint32_t uses;
        o[D3DR_TIME / 4] = *NM_U(D3D_DEVICE + D3D_TIME);
        uses = o[D3DR_COMMON / 4] - D3DR_IN_DEVICE;
        o[D3DR_COMMON / 4] = uses;
        if (!(uses & D3DR_USES))
            render_state_call_DestroyResource(old);
    }
    before = slot[D3D_STREAM_STRIDE / 4];
    slot[D3D_STREAM_STRIDE / 4] = stride;
    slot[D3D_STREAM_BUFFER / 4] = buffer;
    *NM_U(D3D_DIRTY) |= before == stride ? 0x40u : 0x70u;
}

/* D3D_CommonSetControl0 (0x003B82C0, registers: device, where): the depth
 * buffer's mode; the end of the two words. */
static __forceinline uint32_t D3D_CommonSetControl0(uint32_t device, uint32_t put)
{
    uint32_t *const p = NM_U(put);
    const uint32_t depth = *NM_U(device + D3D_DEPTH_SURFACE);
    uint32_t v = 0x00100001u;
    if (*NM_U(D3D_RS(D3D_RS_YUV)))
        v = 0x10100001u;
    if (*NM_U(D3D_RS(D3D_RS_Z_ENABLE)) == 2)
        v |= 0x00010000u;
    if (depth) {                           /* 0x2B, 0x2D, 0x2F, 0x31: depth as a float */
        const uint32_t format = *NM_B(depth + 0xDu);
        if (format - 0x2Bu <= 6u && (format & 1u))
            v |= 0x00001000u;
    }
    p[0] = PB_CONTROL0;
    p[1] = v;
    return put + 8u;
}

/* D3D_Float2Int (0x003C0290, stdcall: x): cut off, 0x80000000 for what no
 * int32 holds. */
static __forceinline uint32_t D3D_Float2Int(const float *x)
{
    return (uint32_t)_mm_cvttss_si32(_mm_load_ss(x));
}

/* ---- vertex shader constants --------------------------------------------- */

/* D3DDevice_SetVertexShaderConstant1Fast (0x003BB4A0, registers: register of
 * the GPU, four floats). */
static __forceinline void D3DDevice_SetVertexShaderConstant1Fast(uint32_t reg, const uint32_t *v)
{
    const uint32_t put = D3D_RoomFor(0x1C);
    uint32_t *const p = NM_U(put);
    D3D_Advance(put + 0x1Cu);
    p[0] = PB_CONSTANT_LOAD;
    p[1] = reg;
    p[2] = PB_CONSTANTS + (4u << 18);
    p[3] = v[0];
    p[4] = v[1];
    p[5] = v[2];
    p[6] = v[3];
}

/* ---- typed functions in render_state.c ----------------------------------- */

/* v must not lie partly over the registers' place in RD_SENT. */
void D3DDevice_SetVertexShaderConstantNotInlineFast(uint32_t reg, const uint32_t *v, uint32_t words);
void RenderDevice_SetVertexConstants(uint32_t reg, const uint32_t *v, uint32_t count);
/* m: the matrix set itself, or clear of the RenderDevice's matrices */
void RenderDevice_SetWorldMatrix(const uint32_t *m);
void RenderDevice_UploadMatrixConstants(void);
void RenderDevice_UploadLightConstants(void);
void RenderDevice_FlushConstants(void);
void D3DDevice_SelectVertexShader(uint32_t handle, uint32_t address);
void D3DDevice_SelectVertexShaderDirect(uint32_t format, uint32_t address);
void D3DDevice_Begin(uint32_t primitive);
void D3DDevice_End(void);
/* on the x87: nm_x87_enter() before it */
void D3D_CommonSetPassthroughProgram(uint32_t device);

/* ---- the RenderDevice's matrices ----------------------------------------- */

static __forceinline void rd_copy16(uint32_t *to, const uint32_t *from)
{
#define RD_4(i) { const uint32_t a = from[i], b = from[(i) + 1], c = from[(i) + 2], d = from[(i) + 3]; \
                  to[i] = a; to[(i) + 1] = b; to[(i) + 2] = c; to[(i) + 3] = d; }
    RD_4(0) RD_4(4) RD_4(8) RD_4(12)
#undef RD_4
}

/* RenderDevice_SetViewMatrix (0x001D8D80, cdecl: matrix). */
static __forceinline void RenderDevice_SetViewMatrix(const uint32_t *m)
{
    rd_copy16(NM_U(RD_MATRIX_VIEW), m);
    *NM_U(RD_VALID) &= ~(RD_VIEW | RD_WORLD_VIEW | RD_WORLD_VIEW_PROJ);
    *NM_U(RD_PENDING) |= RD_WORLD_VIEW | RD_WORLD_VIEW_PROJ;
}

/* RenderDevice_SetProjectionMatrix (0x001D8DC0, cdecl: matrix). */
static __forceinline void RenderDevice_SetProjectionMatrix(const uint32_t *m)
{
    rd_copy16(NM_U(RD_MATRIX_PROJ), m);
    *NM_U(RD_VALID) &= ~(RD_PROJ | RD_WORLD_VIEW_PROJ);
    *NM_U(RD_PENDING) |= RD_WORLD_VIEW_PROJ;
}

/* RenderDevice_GetViewMatrix (0x001D8E00), RenderDevice_GetProjectionMatrix
 * (0x001D8E40), cdecl: out. A native caller may read the matrix in place. */
static __forceinline void RenderDevice_GetViewMatrix(uint32_t *out)
{
    rd_copy16(out, NM_U(RD_MATRIX_VIEW));
}
static __forceinline void RenderDevice_GetProjectionMatrix(uint32_t *out)
{
    rd_copy16(out, NM_U(RD_MATRIX_PROJ));
}

/* RenderDevice_SetPixelShader (0x001D8E80, cdecl: shader). */
static __forceinline void RenderDevice_SetPixelShader(uint32_t shader)
{
    if (*NM_U(RD_PIXEL_SHADER) != shader) {
        *NM_U(RD_PIXEL_SHADER) = shader;
        render_state_call_SetPixelShader(shader);
    }
}

#endif
