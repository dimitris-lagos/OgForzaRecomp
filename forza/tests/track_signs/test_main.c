/* Test of the track menu with signs after the 50th.
 *
 * The title's own lifted functions run (gen_test.py): show and hide of the
 * menu, behind the wrappers of recomp_manual.c, and what a row does with its
 * sign (0x12B2B0). Played here: heap, texture, strings, controls.
 *
 *     track_signs_test        each row has its place of the sheet, or no sign
 *     track_signs_test raw    without the wrappers: the test has to see a row
 *                             count in memory that is not a texture
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "recomp_types.h"

RECOMP_TLS uint32_t g_eax, g_ecx, g_edx, g_esp, g_ebx, g_esi, g_edi, g_ebp, g_seh_ebp;
RECOMP_TLS double g_fp_stack[8];
RECOMP_TLS int g_fp_top;
RECOMP_TLS uint16_t g_fp_control_word = 0x027F;
RECOMP_TLS int g_fp_cmp;
RECOMP_TLS uint16_t g_fp_cc;
RECOMP_TLS uint32_t g_mxcsr = 0x1F80;
RECOMP_TLS int g_df;
RECOMP_TLS uint32_t g_eflags;
RECOMP_TLS uint32_t g_fs_base;
RECOMP_TLS RecompXmm g_xmm0, g_xmm1, g_xmm2, g_xmm3, g_xmm4, g_xmm5, g_xmm6, g_xmm7;
ptrdiff_t g_xbox_mem_offset;
int32_t g_xbox_guest_cpu_preempt;
uint32_t g_xbox_code_lo = 0x00011000u, g_xbox_code_hi = 0x00480000u;
volatile uint32_t g_icall_trace[ICALL_TRACE_SIZE];
volatile uint32_t g_icall_trace_idx;
volatile uint64_t g_icall_count;

void wrapper_00141DC0(void);
void wrapper_00168A30(void);
void sub_00141DC0_gen(void);
void sub_00168A30_gen(void);
void sub_0036AAD0(void);
void sub_0036AA60(void);
void sub_001418A0(void);
void sub_0001A270(void);
void sub_0012B2B0(void);

#define GUEST_SIZE  0x01000000u
#define VT_SIGN     0x0049DFE0u
#define MENU        0x00700000u     /* CUITrackSelect */
#define CONTROL_VT  0x00704000u
#define LIST        0x00705000u     /* +4 -> tracks, +0xC how many */
#define TRACK_PTRS  0x00705100u
#define TRACK_AT    0x00710000u
#define TRACK_SIZE  0x1000u
#define TEXTURE     0x00706000u
#define IMAGE       0x00707000u     /* the picture control of a row on the screen */
#define VICTIM      0x00708000u     /* the list head of the heap, as it were */
#define HEAP        0x00900000u
#define ESP         0x00E00000u
#define BEHIND      0x400u          /* bytes behind a block, full of pointers to VICTIM - 0x110 */
#define FAKE_SHOW   0x000F0010u
#define FAKE_DELETE 0x000F0020u

static uint8_t *guest;
static int failures, raw, deleted;
static uint32_t sheet_w, sheet_h, sheet_loaded;
#define CHECK(c) do { if (!(c)) { failures++; printf("FAIL line %d: %s\n", __LINE__, #c); } } while (0)

static uint32_t arg(int n) { return MEM32(g_esp + 4u + 4u * (uint32_t)n); }
static void leave(uint32_t result, uint32_t popped)
{
    memset(guest + g_esp - 0x200, 0xEE, 0x200);
    g_eax = result; g_ecx = g_edx = 0xEEEEEEEEu; g_esp += 4u + popped;
}

/* ── Heap ──────────────────────────────────────────────────── */

static struct { uint32_t at, size; int live; } blocks[4096];
static uint32_t nblocks, heap_next;
static void fill(uint32_t at, uint32_t size)
{
    uint32_t i;
    for (i = 0; i + 4u <= size; i += 4u)
        MEM32(at + i) = VICTIM - 0x110u;
}
static void heap_check(void)
{
    uint32_t i, k, wrong = 0;
    for (i = 0; i < nblocks; i++)
        for (k = 0; k + 4u <= BEHIND; k += 4u)
            wrong += MEM32(blocks[i].at + blocks[i].size + k) != VICTIM - 0x110u;
    CHECK(wrong == 0);
}
void sub_000594D0(void)
{
    const uint32_t size = (arg(0) + 3u) & ~3u, at = heap_next;
    blocks[nblocks].at = at; blocks[nblocks].size = size; blocks[nblocks++].live = 1;
    fill(at, size + BEHIND);
    heap_next += (size + BEHIND + 15u) & ~15u;
    leave(at, 0);
}
void sub_00059560(void)
{
    uint32_t i;
    for (i = 0; i < nblocks && !(blocks[i].live && blocks[i].at == arg(0)); i++) { }
    CHECK(i < nblocks);
    if (i < nblocks) { blocks[i].live = 0; fill(blocks[i].at, blocks[i].size); }
    leave(0xEEEEEEEEu, 0);
}
void sub_000120A0(void)             /* constructs the elements of an array: at, size, how many, constructor */
{
    const uint32_t at = arg(0), size = arg(1), n = arg(2);
    uint32_t i;
    CHECK(arg(3) == 0x001418A0u);
    for (i = 0; i < n; i++) {
        PUSH32(g_esp, 0u); g_ecx = at + i * size;
        sub_001418A0();
    }
    leave(0, 16);
}

/* ── The rest ──────────────────────────────────────────────── */

void sub_001BFB50(void)             /* the texture of a name */
{
    MEM32(TEXTURE + 0x110u)++;
    leave(TEXTURE, 8);
}
void sub_001C0300(void)             /* loads it */
{
    CHECK(g_ecx == TEXTURE);
    MEM32(TEXTURE + 0x120u) = sheet_loaded;
    MEM32(TEXTURE + 0x138u) = sheet_w; MEM32(TEXTURE + 0x13Cu) = sheet_h;
    leave(0, 0);
}
void sub_001BF730(void) { CHECK(g_ecx == TEXTURE); MEM32(TEXTURE + 0x110u)--; leave(0, 0); }
void sub_00275C00(void) { leave(g_ecx, 4); }    /* a string is copied */
void sub_00275360(void) { leave(g_ecx, 0); }
void sub_002753B0(void) { leave(0, 0); }
void sub_00050270(void) { leave(0, 0); }
void sub_000502B0(void) { leave(0, 0); }
void sub_0015E130(void) { leave(0, 0); }
void sub_001FA550(void) { MEM32(g_ecx + 0xCu) = 0; leave(0, 0); }   /* the rows of before go */
void sub_001935E0(void) { leave(0, 8); }
static void fake_show(void) { leave(0, 0); }
static void fake_delete(void) { deleted++; leave(0, 4); }

static recomp_func_t find(uint32_t va)
{
    switch (va) {
    case 0x001418A0u: return sub_001418A0;
    case 0x0001A270u: return sub_0001A270;
    case FAKE_SHOW:   return fake_show;
    case FAKE_DELETE: return fake_delete;
    }
    return 0;
}
recomp_func_t recomp_lookup(uint32_t va) { return find(va); }
recomp_func_t recomp_lookup_manual(uint32_t va) { return find(va); }
recomp_func_t recomp_lookup_kernel(uint32_t va) { (void)va; return 0; }
void recomp_icall_fail_log(uint32_t va) { printf("no function at %08X\n", va); CHECK(!"indirect call"); }
void recomp_icall_not_code_log(uint32_t va) { printf("no code at %08X\n", va); CHECK(!"indirect call"); }
void xbox_GuestCpuPreempt(uint32_t va) { (void)va; }
void sub_00141DC0(void) { if (raw) sub_00141DC0_gen(); else wrapper_00141DC0(); }
void sub_00168A30(void) { if (raw) sub_00168A30_gen(); else wrapper_00168A30(); }

/* ── Test ──────────────────────────────────────────────────── */

static uint32_t call(void (*fn)(void), uint32_t self, uint32_t a0, uint32_t a1, uint32_t args)
{
    const uint32_t sp = g_esp;
    if (args) { PUSH32(g_esp, a1); PUSH32(g_esp, a0); }
    PUSH32(g_esp, 0x00011000u);
    g_ecx = self; g_ebx = 0xB0B0B0B0u; g_esi = 0x51515151u; g_edi = 0xD1D1D1D1u;
    fn();
    CHECK(g_esp == sp);
    CHECK(g_ebx == 0xB0B0B0B0u && g_esi == 0x51515151u && g_edi == 0xD1D1D1D1u);
    g_esp = sp;
    return g_eax;
}

static const uint32_t icons[] = { 0, 1, 14, 15, 48, 49, 50, 59, 60, 61, 100000, 0x7FFFFFFFu, 0xFFFFFFFFu };
#define TRACKS ((uint32_t)(sizeof icons / sizeof icons[0]))

/* The rows of the menu, once it is shown. Returns those with a wrong sign. */
static uint32_t rows(uint32_t signs)
{
    const uint32_t columns = sheet_loaded ? sheet_w / 108u : 0;
    uint32_t t, wrong = 0;
    CHECK(MEM32(MENU + 0x247Cu) == TRACKS);
    CHECK(MEM32(MENU + 0x2870u) == signs);
    for (t = 0; t < TRACKS; t++) {
        const uint32_t row = MEM32(MEM32(MENU + 0x2474u) + 4u * t), icon = icons[t], texture = MEM32(row + 0x2Cu);
        const uint32_t head = MEM32(VICTIM), refs = MEM32(TEXTURE + 0x110u);
        CHECK(MEM32(row) == 0x004AE17Cu && MEM32(row + 0x28u) == VT_SIGN);
        if (raw && icon > 61u)
            continue;               /* what the title reads there is anything */
        /* The row comes on the screen, and leaves it. */
        call(sub_0012B2B0, IMAGE, row + 0x28u, 1, 2);
        CHECK(MEM32(IMAGE + 0x1E4u) == texture);
        if (MEM32(VICTIM) != head || (texture != 0 && texture != TEXTURE)) {
            wrong++;
            CHECK(MEM32(VICTIM) == head + 1u);
        } else if (icon < signs) {
            CHECK(texture == TEXTURE && MEM32(TEXTURE + 0x110u) == refs + 1u);
            if (columns && icon < columns * (sheet_h / 60u))
                CHECK(MEMF(row + 0x30u) == (float)(icon % columns * 108u) && MEMF(row + 0x34u) == (float)(icon / columns * 60u));
            CHECK(MEMF(row + 0x38u) == 108.0f && MEMF(row + 0x3Cu) == 60.0f);
        } else {
            CHECK(texture == 0 && MEM32(TEXTURE + 0x110u) == refs);
            CHECK(!MEM32(row + 0x30u) && !MEM32(row + 0x34u) && !MEM32(row + 0x38u) && !MEM32(row + 0x3Cu));
        }
        CHECK(MEM32(row + 0x50u) == 0x55u && MEM32(row + 0x54u) == 0x30u);
        if (texture == TEXTURE || texture == 0) {
            call(sub_0012B2B0, IMAGE, CONTROL_VT + 0x800u, 1, 2);       /* a row without a sign */
            CHECK(MEM32(TEXTURE + 0x110u) == refs);
        } else
            MEM32(IMAGE + 0x1E4u) = 0;
    }
    return wrong;
}

/* A sheet of this size; the menu makes `signs` of it. */
static void sheet(uint32_t w, uint32_t h, uint32_t loaded, uint32_t signs)
{
    uint32_t t, wrong, round;
    memset(guest, 0, GUEST_SIZE);
    nblocks = 0; heap_next = HEAP; g_esp = ESP; deleted = 0;
    sheet_w = w; sheet_h = h; sheet_loaded = loaded;
    MEM32(VT_SIGN) = 0x0001A270u;
    MEM32(CONTROL_VT + 0x28u) = MEM32(CONTROL_VT + 0x2Cu) = FAKE_SHOW;
    MEM32(CONTROL_VT + 0x100u) = FAKE_DELETE;
    MEM32(TEXTURE) = CONTROL_VT + 0x100u;
    MEM32(MENU + 0x1D28u) = CONTROL_VT;
    MEM32(MENU + 0x2874u) = LIST;
    MEM32(LIST + 4u) = TRACK_PTRS; MEM32(LIST + 0xCu) = TRACKS;
    for (t = 0; t < TRACKS; t++) {
        MEM32(TRACK_PTRS + 4u * t) = TRACK_AT + t * TRACK_SIZE;
        MEM32(TRACK_AT + t * TRACK_SIZE + 0xDA8u) = icons[t];
    }
    MEM32(VICTIM) = 0x00FF9F48u;
    if (raw)
        signs = 50u;
    for (round = 0; round < 2; round++) {           /* shown, left, shown again */
        call(sub_0036AAD0, MENU, 0, 0, 0);
        wrong = rows(signs);
        CHECK(wrong == (raw ? 4u : 0u));            /* 50, 59, 60, 61 */
        heap_check();
        CHECK(MEM32(TEXTURE + 0x110u) == 1u);
        call(sub_0036AA60, MENU, 0, 0, 0);
        CHECK(MEM32(TEXTURE + 0x110u) == 0 && MEM32(MENU + 0x2870u) == 0);
        printf("sheet %ux%u%s: %u signs, %u of %u rows wrong\n", w, h, loaded ? "" : " (not loaded)", signs, wrong, TRACKS);
    }
    CHECK(deleted == 0);
}

int main(int argc, char **argv)
{
    raw = argc > 1 && !strcmp(argv[1], "raw");
    guest = malloc(GUEST_SIZE);
    if (!guest)
        return 2;
    g_xbox_mem_offset = (ptrdiff_t)guest;
    sheet(1620, 240, 1, 60);        /* the sheet of the game */
    sheet(1080, 300, 1, 50);        /* as many places as the title asks for */
    sheet(1620, 120, 1, 50);        /* fewer: the title begins again at the first */
    sheet(1620, 300, 1, 75);        /* a larger one */
    sheet(1620, 240, 0, 50);        /* no sheet: its size is no size */
    printf(failures ? "%d failures\n" : "all passed\n", failures);
    return failures != 0;
}
