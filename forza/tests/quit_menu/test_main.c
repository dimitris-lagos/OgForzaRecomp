/* Unit test of quit_menu.c against a model of the title's menu functions.
 *
 * The model (section 2) does to guest memory what the title's functions do, as
 * far as quit_menu.c can see it, and is unkind where real code is: every call
 * overwrites the registers a callee may change and the stack below its own
 * stack pointer, and objects are born full of 0xCD.
 *
 * enter() calls a wrapper function as recomp_manual.c does and checks the
 * contract of quit_menu.h each time: every register, the x87 stack and the
 * caller's stack.
 *
 *     quit_menu_test [off]     exit 0: all passed. "off" expects FZ_QUIT_MENU=0 */
#ifdef RECOMP_ADDR_MASK
#include <windows.h>
#endif
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "recomp_types.h"
#include "quit_menu.h"

/* ── 1. The runtime's side ─────────────────────────────────── */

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

#define GUEST_SIZE  0x01000000u
#define STACK_OBJ   0x00700000u     /* the state stack */
#define STATES      0x00710000u     /* states of the tests, STATE_STEP apart */
#define STATE_STEP  0x00003000u
#define HEAP        0x00900000u
#define HEAP_END    0x00C00000u
#define ESP         0x00E00000u     /* the caller's stack pointer */
#define EVENT       0x006F0000u

static uint8_t *guest;
static int failures;
static const char *test_name;

#define CHECK(c) do { if (!(c)) { failures++; \
    printf("FAIL %s, line %d: %s\n", test_name, __LINE__, #c); } } while (0)

/* What happened, in order, one letter each: f log flush, d popup deleted,
 * h menu hidden, s menu shown, b buttons destroyed, p popup destroyed,
 * S profile saved, F saving it failed. */
static char happened[64];
static void happen(char c)
{
    size_t n = strlen(happened);
    if (n + 1 < sizeof happened) {
        happened[n] = c;
        happened[n + 1] = 0;
    }
}

void recomp_log_flush(void) { happen('f'); }

static const char *log_name = "quit_menu_test.log";
static char log_text[8192];
static const char *log_so_far(void)
{
    FILE *f;
    size_t n;
    fflush(stderr);
    f = fopen(log_name, "rb");
    n = f ? fread(log_text, 1, sizeof log_text - 1, f) : 0;
    log_text[n] = 0;
    if (f)
        fclose(f);
    return log_text;
}
static int logged(const char *text) { return strstr(log_so_far(), text) != NULL; }

/* ── 2. The model of the title ─────────────────────────────── */

#define VT_FULL_POPUP   0x0049523Cu
#define VT_POPUP        0x00494224u
#define FN_DELETE_POPUP 0x000954B0u
#define FN_ANSWER       0x00096110u
#define VT_PAUSE        0x004BD32Cu
#define VT_MAIN_MENU    0x004AA16Cu
#define VT_BUTTON       0x004A27C4u
#define VT_OTHER        0x004A9998u          /* no menu the code knows */

static uint32_t heap_next, heap_fail_at, heap_calls, freed[16], freed_n;
static uint32_t popup_vtable;            /* what the full-screen popup's constructor sets */
static int push_waits;                   /* a push stays pending until the next frame */
static void (*frames)(uint32_t popup);   /* what the player does while the popup is open */
static uint32_t shown;                   /* the popup last shown, and what it said */
static uint32_t shown_name;
static char shown_text[4][64];           /* title, text, yes, no */
static char third_label[64];             /* the third button of the popup last shown, if any */
static uint32_t third_icon;
static uint32_t profile;                 /* the current profile */
static int saves_fail;                   /* so many saves fail */
static uint32_t calls;                   /* calls of any function of the title */
static uint32_t entry_esp;               /* esp at the entry of the wrapper that runs */

static uint32_t arg(int n) { return MEM32(g_esp + 4u + 4u * (uint32_t)n); }

/* Return from a function that takes `popped` bytes of arguments off. */
static void leave(uint32_t result, uint32_t popped)
{
    RecompXmm junk;
    memset(&junk, 0xEE, sizeof junk);
    memset(guest + g_esp - 0x400, 0xEE, 0x400);
    g_eax = result;
    g_ecx = g_edx = 0xEEEEEEEEu;
    g_eflags ^= 0x8D5u;
    g_fp_cmp = 7;
    g_fp_cc = 0x4700;
    g_fp_stack[0] += 1.0;
    g_xmm0 = g_xmm1 = g_xmm2 = g_xmm3 = g_xmm4 = g_xmm5 = g_xmm6 = g_xmm7 = junk;
    g_esp += 4u + popped;
    calls++;
}

static uint32_t heap_take(uint32_t size)
{
    uint32_t p = heap_next;
    if (++heap_calls == heap_fail_at)
        return 0;
    memset(guest + p, 0xCD, size);
    heap_next += (size + 0x1Fu) & ~0xFu;
    return p;
}
void sub_000594D0(void) { leave(heap_take(arg(0)), 0); }

static uint32_t capacity(uint32_t array) { return MEM32(array + 8) & 0x7FFFFFFFu; }
void sub_0007C8F0(void)
{
    uint32_t a = g_ecx, n = arg(0), old = MEM32(a + 4), now = heap_take(n * 4u), i;
    for (i = 0; i < MEM32(a + 0xC); i++)
        MEM32(now + i * 4u) = MEM32(old + i * 4u);
    MEM32(a + 4) = now;
    MEM32(a + 8) = (MEM32(a + 8) & 0x80000000u) | n;
    leave(0, 4);
}

static void copy_string(char *to, uint32_t object)   /* a title string: UTF-16 at +0, or empty */
{
    uint32_t p = MEM32(object), i = 0;
    CHECK(!(object & 3u) && object >= g_esp && object < ESP);
    CHECK(!MEM32(object + 4) && !MEM32(object + 8) && !MEM16(object + 12));
    if (p) {
        CHECK(!(p & 1u) && p >= g_esp && p < ESP);
        for (; i < 63 && MEM16(p + i * 2u); i++)
            to[i] = (char)MEM16(p + i * 2u);
    }
    to[i] = 0;
}

static char item_label[64], item_text[64], message_name[32];
void sub_00271B00(void)
{
    uint32_t m = g_ecx;
    snprintf(message_name, sizeof message_name, "%s", (const char *)(guest + arg(0)));
    MEM32(m) = 0x004CF464u;
    MEM32(m + 0x14) = 3;
    MEM32(m + 0x18) = arg(1);
    MEM32(m + 0x1C) = arg(2);
    leave(m, 12);
}
void sub_001298E0(void)
{
    uint32_t item = g_ecx;
    copy_string(item_label, arg(0));
    copy_string(item_text, arg(1));
    MEM32(item) = 0x004A21ACu;
    MEM8(item + 0x24) = (uint8_t)arg(3);
    MEM32(item + 0x28) = arg(2);
    leave(item, 16);
}

void sub_00094E60(void)
{
    uint32_t p = g_ecx;
    CHECK(!strcmp((const char *)(guest + arg(0)), "FullScreenPopupMenu") && arg(1) == 2);
    MEM32(p) = popup_vtable;
    MEM32(p + 0x20) = 0;
    leave(p, 8);
}
static void show(uint32_t popup)         /* both popups take the same five arguments */
{
    int i;
    for (i = 0; i < 4; i++)
        copy_string(shown_text[i], arg(i));
    shown = popup;
    shown_name = arg(4);
}
void sub_00196FE0(void) { show(g_ecx); leave(0, 20); }
void sub_00097610(void) { MEM8(g_ecx + 0x18) = 0; happen('h'); leave(0, 0); }
void sub_000975F0(void)
{
    MEM8(g_ecx + 0x18) = 1;
    if (MEM32(g_ecx) != VT_BUTTON)
        happen('s');
    leave(0, 0);
}
static void delete_popup(void)
{
    CHECK(arg(0) == 1);
    freed[freed_n++ & 15u] = g_ecx;
    happen('d');
    leave(0, 4);
}

void sub_000851C0(void)
{
    uint32_t p = g_ecx;
    CHECK(p >= g_esp + 12 && p + 0xC68u <= entry_esp);     /* room below the caller's frame */
    memset(guest + p, 0xCD, 0xC68);
    MEM32(p) = VT_POPUP;
    MEM32(p + 0x20) = 0;
    MEM32(p + 0xAB0) = VT_BUTTON;        /* hidden, with the icon of X */
    MEM8(p + 0xAB0 + 0x18) = 0;
    third_label[0] = 0;
    third_icon = 0x0059E228u;
    leave(p, 8);
}
void sub_00129BF0(void)
{
    CHECK(MEM32(g_ecx) == VT_BUTTON);
    copy_string(third_label, arg(0));
    leave(0, 4);
}
void sub_00275B00(void)
{
    CHECK(MEM32(g_ecx - 0x120u) == VT_BUTTON);
    third_icon = arg(0);
    leave(g_ecx, 4);
}
void sub_00077AC0(void)
{
    CHECK(g_ecx == 0x0058E2A0u);
    if (profile)
        MEM32(profile + 4)++;
    leave(profile, 0);
}
void sub_000777F0(void) { MEM32(g_ecx + 4)--; leave(0, 0); }
void sub_00079610(void)                  /* only al counts */
{
    int ok = saves_fail-- <= 0;
    CHECK(g_ecx == profile && arg(0) == 1 && MEM32(profile + 4) == 2);
    happen(ok ? 'S' : 'F');
    leave(0xEEEEEE00u | (uint32_t)ok, 4);
}
static void link(uint32_t popup)
{
    MEM32(popup + 0x10) = MEM32(STACK_OBJ + 4);
    MEM32(popup + 0x20) = STACK_OBJ;
    MEM32(STACK_OBJ + 4) = popup;
}
static void answer(uint32_t popup, uint32_t result)
{
    MEM32(popup + 0x24) = result;
    MEM32(STACK_OBJ + 4) = MEM32(popup + 0x10);
    MEM32(popup + 0x20) = 0;
}
static void answer_slot(void) { answer(g_ecx, arg(0)); leave(0, 4); }
void sub_00196C90(void)
{
    show(g_ecx);
    if (push_waits)
        MEM32(STACK_OBJ + 0x10) = shown;
    else
        link(shown);
    leave(0, 20);
}
void sub_000960B0(void)
{
    uint32_t sp = g_esp;
    CHECK(g_ecx == MEM32(shown + 0x10) || MEM32(STACK_OBJ + 0x10) == shown);
    if (frames)
        frames(shown);
    g_esp = sp;
    leave(0, 0);
}
void sub_00124080(void) { CHECK(g_ecx == shown + 0x650u); happen('b'); leave(0, 0); }
void sub_00085100(void) { CHECK(g_ecx == shown); happen('p'); leave(0, 0); }

recomp_func_t recomp_lookup_manual(uint32_t va) { (void)va; return 0; }
recomp_func_t recomp_lookup(uint32_t va)
{
    return va == FN_DELETE_POPUP ? delete_popup : va == FN_ANSWER ? answer_slot : 0;
}
recomp_func_t recomp_lookup_kernel(uint32_t va) { (void)va; return 0; }
void recomp_icall_fail_log(uint32_t va) { printf("no function %08X\n", (unsigned)va); failures++; }
void recomp_icall_not_code_log(uint32_t va) { recomp_icall_fail_log(va); }

/* ── 3. Testing language ───────────────────────────────────── */

typedef struct { uint32_t g[11]; int i[3]; uint16_t cc; double fp[8]; RecompXmm x[8]; } Regs;

static void regs_now(Regs *r)
{
    memset(r, 0, sizeof *r);
    r->g[0] = g_eax; r->g[1] = g_ecx; r->g[2] = g_edx; r->g[3] = g_ebx; r->g[4] = g_esi;
    r->g[5] = g_edi; r->g[6] = g_esp; r->g[7] = g_ebp; r->g[8] = g_seh_ebp; r->g[9] = g_eflags;
    r->i[0] = g_df; r->i[1] = g_fp_cmp; r->i[2] = g_fp_top;
    r->cc = g_fp_cc;
    memcpy(r->fp, g_fp_stack, sizeof r->fp);
    r->x[0] = g_xmm0; r->x[1] = g_xmm1; r->x[2] = g_xmm2; r->x[3] = g_xmm3;
    r->x[4] = g_xmm4; r->x[5] = g_xmm5; r->x[6] = g_xmm6; r->x[7] = g_xmm7;
}

/* Calls a wrapper's function at the entry of the title's function: this, up to
 * two arguments and the return address. */
static int enter_from(uint32_t return_va, int (*fn)(void), uint32_t self, uint32_t a0, uint32_t a1)
{
    uint8_t above[0x1000];
    Regs before, after;
    uint32_t sp = g_esp - 0x40u;         /* the caller's frame, off any large alignment */
    uint32_t outer = entry_esp;
    int i, handled;

    MEM32(sp + 8) = a1;
    MEM32(sp + 4) = a0;
    MEM32(sp) = return_va;
    memcpy(above, guest + sp, sizeof above);
    g_eax = 0xA1A1A1A1u; g_ecx = self; g_edx = 0xD1D1D1D1u; g_ebx = 0xB1B1B1B1u;
    g_ebp = 0x00E12340u; g_seh_ebp = 0x00E12344u; g_eflags = 0x202; g_df = 0;
    g_fp_top = 5; g_fp_cmp = -1; g_fp_cc = 0x0100;
    for (i = 0; i < 8; i++)
        g_fp_stack[i] = 1.5 + i;
    memset(&g_xmm0, 0x10, sizeof g_xmm0); memset(&g_xmm1, 0x11, sizeof g_xmm1);
    memset(&g_xmm2, 0x12, sizeof g_xmm2); memset(&g_xmm3, 0x13, sizeof g_xmm3);
    memset(&g_xmm4, 0x14, sizeof g_xmm4); memset(&g_xmm5, 0x15, sizeof g_xmm5);
    memset(&g_xmm6, 0x16, sizeof g_xmm6); memset(&g_xmm7, 0x17, sizeof g_xmm7);
    g_esp = sp;
    regs_now(&before);

    entry_esp = sp;
    handled = fn();
    entry_esp = outer;

    regs_now(&after);
    if (handled) {
        before.g[0] = 0;                 /* eax */
        before.g[6] = sp + 8;            /* `ret 4` */
    }
    CHECK(!memcmp(&before, &after, sizeof before));
    if (shown > sp && shown + 0x28u <= sp + sizeof above)     /* our popup lies there; it may close */
        memcpy(above + (shown - sp), guest + shown, 0x28);
    CHECK(!memcmp(above, guest + sp, sizeof above));
    g_esp = sp + 0x40u;
    return handled;
}
static int enter(int (*fn)(void), uint32_t self, uint32_t a0)
{
    return enter_from(0x00012345u, fn, self, a0, 0);
}

static uint32_t state(int i) { return STATES + (uint32_t)i * STATE_STEP; }

/* States from the bottom to the top of the stack. */
static uint32_t given_states(const uint32_t *vtables, int n)
{
    int i;
    for (i = 0; i < n; i++) {
        MEM32(state(i)) = vtables[i];
        MEM32(state(i) + 0x10) = i ? state(i - 1) : 0;
        MEM32(state(i) + 0x20) = STACK_OBJ;
    }
    MEM32(STACK_OBJ + 4) = state(n - 1);
    MEM32(STACK_OBJ + 0x10) = 0;
    return state(n - 1);
}
static uint32_t given_menu(uint32_t vtable)
{
    const uint32_t vt[2] = { VT_OTHER, vtable };
    return given_states(vt, 2);
}

enum { BACK = 1, START = 2, A = 10, B = 11, X = 12, Y = 13 };
static uint32_t pad_at(uint32_t index) { return 0x00592284u + index * 0x114u; }
static void press(uint32_t index, uint32_t button)
{
    MEM8(pad_at(index) + button * 8u + 8u) = 1;
    MEM8(pad_at(index) + button * 8u + 9u) = 0;
}
static int used(uint32_t index, uint32_t button) { return MEM8(pad_at(index) + button * 8u + 9u); }
static void release_all(void) { memset(guest + pad_at(0), 0, 5 * 0x114u); }
static uint32_t event_of(uint32_t index)
{
    memset(guest + EVENT, 0, 0x40);
    MEM32(EVENT + 0x20) = index;
    return EVENT;
}

/* One frame of an open popup: the wrapper of its input handler, then what the
 * title's handler does with the merged pad. */
static void popup_frame(uint32_t popup)
{
    if (enter(quit_menu_popup_input, popup + 0x28u, event_of(4)))
        return;
    if (MEM8(popup + 0xAB0 + 0x18) && MEM8(pad_at(4) + X * 8 + 8) && !used(4, X))
        answer(popup, 1);
    else if ((MEM8(pad_at(4) + A * 8 + 8) && !used(4, A)) ||
        (MEM8(pad_at(4) + START * 8 + 8) && !used(4, START)))
        answer(popup, 0);
    else if ((MEM8(pad_at(4) + B * 8 + 8) && !used(4, B)) ||
             (MEM8(pad_at(4) + BACK * 8 + 8) && !used(4, BACK)))
        answer(popup, 0xFFFFFFFFu);
}
static void player_presses(uint32_t popup, uint32_t button)
{
    release_all();
    if (button)
        press(4, button);
    popup_frame(popup);
}

/* Start in a front-end menu; the script plays while the popup is open. */
static int start_in(uint32_t menu, void (*script)(uint32_t))
{
    frames = script;
    release_all();
    press(4, START);
    return enter(quit_menu_front_end, menu + 0x28u, event_of(4));
}

static void fresh(void)
{
    memset(guest, 0, GUEST_SIZE);
    memset(guest + ESP - 0x8000, 0x5A, 0x9000);
    MEM8(0x0059299Eu) = 1;               /* frames are being run */
    MEM32(VT_FULL_POPUP) = FN_DELETE_POPUP;
    MEM32(VT_FULL_POPUP + 0x9C) = 0x00196FE0u;
    MEM32(VT_POPUP + 0xC) = FN_ANSWER;
    strcpy((char *)guest + 0x004BD3F8u, "FullScreenPopupMenu");
    strcpy((char *)guest + 0x004BD3D4u, "QuitRaceConfirm");
    heap_next = HEAP;
    heap_calls = heap_fail_at = freed_n = calls = shown = shown_name = 0;
    memset(shown_text, 0, sizeof shown_text);
    item_label[0] = item_text[0] = message_name[0] = happened[0] = 0;
    popup_vtable = VT_FULL_POPUP;
    push_waits = saves_fail = 0;
    profile = 0;
    frames = NULL;
    g_esp = ESP;
    g_esi = 0x51515151u;
    g_edi = 0xD0D0D0D0u;
    if (!freopen(log_name, "wb", stderr))
        exit(2);
    setvbuf(stderr, NULL, _IONBF, 0);
}

/* ── 4. The entry of the pause menu ────────────────────────── */

#define PAUSE       (state(1))
#define LIST        (PAUSE + 0x270u)
#define ITEMS       (LIST + 0xE0u)
#define LIST_CALL   0x001A1F14u

static void given_pause_menu(uint32_t entries, uint32_t room)
{
    uint32_t i, data = heap_take(room * 4u);
    given_menu(VT_PAUSE);
    MEM32(ITEMS + 4) = data;
    MEM32(ITEMS + 8) = 0x80000000u | room;   /* the top bit is a flag of the title's */
    MEM32(ITEMS + 0xC) = entries;
    for (i = 0; i < entries; i++)
        MEM32(data + i * 4u) = 0x1000u + i;
    heap_calls = 0;
    g_esi = PAUSE;
    g_edi = LIST;
}
static int constructor_selects_first_entry(void)
{
    return enter_from(LIST_CALL, quit_menu_append, LIST, 0, 0);
}
static uint32_t entry(uint32_t i) { return MEM32(MEM32(ITEMS + 4) + i * 4u); }

static void append_puts_quit_game_last(void)
{
    uint32_t item, message;
    given_pause_menu(7, 8);

    CHECK(constructor_selects_first_entry() == 0);

    CHECK(MEM32(ITEMS + 0xC) == 8 && entry(0) == 0x1000 && entry(6) == 0x1006);
    item = entry(7);
    message = MEM32(item + 0x28);
    CHECK(!strcmp(item_label, "Quit Game") && !strcmp(item_text, "") && MEM8(item + 0x24) == 0);
    CHECK(!strcmp(message_name, "QuitGameMsg"));
    CHECK(MEM32(message + 0x18) == PAUSE + 0x28u && MEM32(message + 0x1C) == 0x800u);
}
static void append_keeps_item_and_message_in_one_block(void)
{
    given_pause_menu(7, 8);
    constructor_selects_first_entry();
    CHECK(heap_calls == 1 && MEM32(entry(7) + 0x28) == entry(7) + 0x2Cu);
}
static void append_grows_a_full_list(void)
{
    given_pause_menu(8, 8);
    constructor_selects_first_entry();
    CHECK(MEM32(ITEMS + 0xC) == 9 && capacity(ITEMS) == 9);
    CHECK(entry(0) == 0x1000 && entry(7) == 0x1007 && MEM32(entry(8)) == 0x004A21ACu);
}
static void append_without_memory_for_the_entry_leaves_the_menu(void)
{
    given_pause_menu(8, 8);
    heap_fail_at = 1;
    CHECK(constructor_selects_first_entry() == 0);
    CHECK(MEM32(ITEMS + 0xC) == 8 && capacity(ITEMS) == 8 && freed_n == 0);
}
static void append_leaves_other_lists_alone(void)
{
    given_pause_menu(7, 8);
    CHECK(enter_from(LIST_CALL + 1u, quit_menu_append, LIST, 0, 0) == 0);   /* another caller */
    CHECK(enter_from(LIST_CALL, quit_menu_append, LIST + 4u, 0, 0) == 0);   /* another list */
    MEM32(PAUSE) = VT_OTHER;
    CHECK(constructor_selects_first_entry() == 0);                          /* another menu */
    CHECK(calls == 0 && MEM32(ITEMS + 0xC) == 7);
}

/* ── 5. The question in a race ─────────────────────────────── */

#define QUESTION    MEM32(PAUSE + 0x11BCu)
#define ACTION      MEM32(PAUSE + 0x1324u)
#define MENU_SHOWN  MEM8(PAUSE + 0x40u)

static void given_race_paused(void)
{
    given_menu(VT_PAUSE);
    MENU_SHOWN = 1;
}
static int choose(uint32_t id)
{
    MEM32(EVENT) = 1;
    MEM32(EVENT + 4) = id;
    return enter(quit_menu_choice, PAUSE + 0x28u, EVENT);
}
static void given_question_answered(uint32_t result)
{
    given_race_paused();
    choose(0x800);
    MEM32(QUESTION + 0x24) = result;
    happened[0] = 0;
}
static int title_carries_out(uint32_t action) { return enter(quit_menu_answer, PAUSE, action); }

static void choice_asks_in_the_titles_own_popup(void)
{
    given_race_paused();

    CHECK(choose(0x800) == 1);

    CHECK(shown && shown == QUESTION && !MENU_SHOWN && !strcmp(happened, "h"));
    CHECK(MEM32(shown + 0x24) == 0xFFFFFFFFu && ACTION == 0x51);
    CHECK(!strcmp(shown_text[0], "QUIT GAME?") && !strcmp(shown_text[2], "Exit"));
    CHECK(!strcmp(shown_text[1], "Any progress since the last save will be lost."));
    CHECK(!strcmp(shown_text[3], "Cancel"));
    CHECK(!strcmp((const char *)(guest + shown_name), "QuitRaceConfirm"));
}
static void choice_of_the_titles_entries_is_the_titles(void)
{
    static const uint32_t ids[] = { 0, 1, 2, 4, 8, 0x10, 0x20, 0x40, 0x80, 0x100, 0x200, 0x400, 0x801 };
    size_t i;
    given_race_paused();
    for (i = 0; i < sizeof ids / sizeof ids[0]; i++)
        CHECK(choose(ids[i]) == 0);
    CHECK(calls == 0 && ACTION == 0);
}
static void choice_replaces_an_old_question(void)
{
    given_race_paused();
    QUESTION = heap_take(0xDE0);
    MEM32(QUESTION) = VT_FULL_POPUP;
    {
        uint32_t old = QUESTION;
        CHECK(choose(0x800) == 1);
        CHECK(freed_n == 1 && freed[0] == old && QUESTION == shown && shown != old);
    }
}
static void choice_without_memory_leaves_the_menu(void)
{
    given_race_paused();
    heap_fail_at = heap_calls + 1;
    CHECK(choose(0x800) == 1);
    CHECK(MENU_SHOWN && !QUESTION && !ACTION && !shown);
}
static void choice_with_an_unknown_popup_leaves_the_menu(void)
{
    given_race_paused();
    popup_vtable = VT_POPUP;
    MEM32(VT_POPUP) = FN_DELETE_POPUP;
    CHECK(choose(0x800) == 1);
    CHECK(MENU_SHOWN && !QUESTION && !ACTION && !shown && freed_n == 1);
}
static void yes_in_a_race_ends_the_game(void)
{
    given_question_answered(0);
    CHECK(title_carries_out(0x51) == 1);
    CHECK(!strcmp(happened, "fs") && logged("[QUIT] race\n"));
    CHECK(MENU_SHOWN && ACTION == 0);                   /* the exit is not compiled in */
}
static void other_answers_in_a_race_bring_the_menu_back(void)
{
    static const uint32_t results[] = { 0xFFFFFFFFu, 1, 2, 0x80000001u };
    size_t i;
    for (i = 0; i < sizeof results / sizeof results[0]; i++) {
        fresh();
        given_question_answered(results[i]);
        CHECK(title_carries_out(0x51) == 1);
        CHECK(!strcmp(happened, "s") && MENU_SHOWN && ACTION == 0);
    }
}
static void answer_without_a_popup_does_not_end_the_game(void)
{
    given_question_answered(0);
    QUESTION = 0;
    CHECK(title_carries_out(0x51) == 1);
    CHECK(!strcmp(happened, "s") && ACTION == 0);
}
static void the_titles_actions_stay_the_titles(void)
{
    static const uint32_t actions[] = { 0, 1, 3, 0x50, 0x52 };
    size_t i;
    given_question_answered(0);
    calls = 0;
    for (i = 0; i < sizeof actions / sizeof actions[0]; i++)
        CHECK(title_carries_out(actions[i]) == 0);
    CHECK(calls == 0);
}

/* ── 6. When the game may end ──────────────────────────────── */

static void yes_during_a_save_does_not_end_the_game(void)
{
    static const uint32_t saves[] = { 0x004C0DC4u, 0x004C0BBCu, 0x004C0D14u, 0x004BE8A4u };
    size_t i;
    for (i = 0; i < sizeof saves / sizeof saves[0]; i++) {
        fresh();
        given_question_answered(0);
        MEM32(state(0)) = saves[i];                     /* below the pause menu */
        CHECK(title_carries_out(0x51) == 1);
        CHECK(!strcmp(happened, "s") && logged("a save is under way"));
    }
}
static void yes_with_an_open_save_stream_does_not_end_the_game(void)
{
    given_question_answered(0);
    MEM32(0x005E5BF0u) = 1;
    title_carries_out(0x51);
    CHECK(!strcmp(happened, "s") && logged("a save stream is open"));
}
static void yes_while_the_title_shuts_down_does_not_end_the_game(void)
{
    given_question_answered(0);
    MEM8(0x0059299Eu) = 0;
    title_carries_out(0x51);
    CHECK(!strcmp(happened, "s") && logged("the title is shutting down"));
}
static void yes_with_a_stack_that_makes_no_sense_does_not_end_the_game(void)
{
    static const struct { uint32_t below; const char *why; } bad[] = {
        { 0x0FFF0000u, "a state outside guest memory" }, { 0x00000040u, "a state outside guest memory" },
        { 0x07FFFFF0u, "a state outside guest memory" }, { STATES + 2u, "a state outside guest memory" },
        { STATES + STATE_STEP, "the state stack does not end" },          /* the menu itself: a loop */
    };
    size_t i;
    for (i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        fresh();
        given_question_answered(0);
        MEM32(PAUSE + 0x10) = bad[i].below;
        title_carries_out(0x51);
        CHECK(!strcmp(happened, "s") && logged(bad[i].why));
    }
    fresh();
    given_question_answered(0);
    MEM32(STACK_OBJ + 4) = 0;
    title_carries_out(0x51);
    CHECK(!strcmp(happened, "s") && logged("the state stack is empty"));
    fresh();
    given_question_answered(0);
    MEM32(PAUSE + 0x20) = 0;
    title_carries_out(0x51);
    CHECK(!strcmp(happened, "s") && logged("no state stack"));
}
#ifdef RECOMP_ADDR_MASK
#define MIRROR 0x24710000u                   /* the title reads it at 0x04710000 */
static void a_state_in_a_mirror_of_ram_is_guest_memory(void)
{
    given_question_answered(0);
    memset((void *)XBOX_PTR(MIRROR), 0, 0x1000);
    MEM32(MIRROR) = VT_OTHER;
    MEM32(PAUSE + 0x10) = MIRROR;
    title_carries_out(0x51);
    CHECK(!strcmp(happened, "fs") && logged("[QUIT] race\n"));
}
static void a_state_that_runs_out_of_mapped_memory_does_not_end_the_game(void)
{
    given_question_answered(0);
    MEM32(PAUSE + 0x10) = MIRROR + 0x10000u - 0x10u;    /* its last bytes are not there */
    title_carries_out(0x51);
    CHECK(!strcmp(happened, "s") && logged("a state outside guest memory"));
}
#endif
static void the_walk_takes_64_states_and_no_more(void)
{
    int n;
    for (n = 64; n <= 65; n++) {
        uint32_t vt[65];
        int i;
        fresh();
        for (i = 0; i < n; i++)
            vt[i] = VT_OTHER;
        vt[1] = VT_PAUSE;
        given_states(vt, n);
        MEM32(PAUSE + 0x1324u) = 0x51;
        QUESTION = heap_take(0xDE0);
        MEM32(QUESTION + 0x24) = 0;
        title_carries_out(0x51);
        CHECK(!strcmp(happened, n == 64 ? "fs" : "s"));
    }
}

/* ── 7. The question in the front end ──────────────────────── */

static void says_yes(uint32_t popup) { player_presses(popup, A); }
static void says_no(uint32_t popup) { player_presses(popup, B); }
static void goes_back(uint32_t popup) { player_presses(popup, BACK); }

static void start_in_the_six_menus_asks(void)
{
    static const uint32_t menus[] = { 0x004AA16Cu, 0x004B2BB4u, 0x004AC264u,
                                      0x004B55DCu, 0x004BC234u, 0x004A40C4u };
    size_t i;
    for (i = 0; i < sizeof menus / sizeof menus[0]; i++) {
        uint32_t menu;
        fresh();
        menu = given_menu(menus[i]);
        CHECK(start_in(menu, says_no) == 1);
        CHECK(!strcmp(shown_text[0], "Exit Game") && !strcmp(shown_text[2], "Exit"));
        CHECK(!strcmp(shown_text[1], "Any progress since the last save will be lost."));
        CHECK(!strcmp(shown_text[3], "Cancel") && shown_name == 0x00487235u);
        CHECK(!strcmp(happened, "bp") && MEM32(STACK_OBJ + 4) == menu);
    }
}
static void start_in_other_menus_is_the_titles(void)
{
    CHECK(start_in(given_menu(VT_OTHER), says_yes) == 0);
    CHECK(start_in(given_menu(VT_PAUSE), says_yes) == 0);
    CHECK(calls == 0 && !used(4, START));
}
static void yes_in_the_front_end_ends_the_game(void)
{
    CHECK(start_in(given_menu(VT_MAIN_MENU), says_yes) == 1);
    CHECK(!strcmp(happened, "bpf") && logged("[QUIT] front end, without saving\n"));
}
static void back_and_b_return_to_the_menu(void)
{
    CHECK(start_in(given_menu(VT_MAIN_MENU), goes_back) == 1);
    CHECK(start_in(given_menu(VT_MAIN_MENU), says_no) == 1);
    CHECK(!strcmp(happened, "bpbp"));
}
static void times_out(uint32_t popup) { answer(popup, 1); }
static void closed_from_outside(uint32_t popup) { answer(popup, 0x80000001u); }
static void an_answer_that_is_not_yes_does_not_end_the_game(void)
{
    start_in(given_menu(VT_MAIN_MENU), times_out);
    start_in(given_menu(VT_MAIN_MENU), closed_from_outside);
    CHECK(!strcmp(happened, "bpbp"));
}
static void save_stream_opens(uint32_t popup) { MEM32(0x005E5BF0u) = 1; says_yes(popup); }
static void a_refused_yes_returns_to_the_menu(void)
{
    CHECK(start_in(given_menu(VT_MAIN_MENU), save_stream_opens) == 1);
    CHECK(!strcmp(happened, "bp") && logged("not now, a save stream is open"));
}

static void only_a_fresh_start_of_the_events_pad_asks(void)
{
    uint32_t menu = given_menu(VT_MAIN_MENU);
    frames = says_yes;
    CHECK(enter(quit_menu_front_end, menu + 0x28u, event_of(4)) == 0);      /* nothing pressed */
    press(4, A);
    CHECK(enter(quit_menu_front_end, menu + 0x28u, event_of(4)) == 0);      /* another button */
    press(1, START);
    CHECK(enter(quit_menu_front_end, menu + 0x28u, event_of(0)) == 0);      /* another pad */
    CHECK(enter(quit_menu_front_end, menu + 0x28u, event_of(5)) == 0);      /* no such pad */
    MEM8(pad_at(1) + START * 8 + 9) = 1;
    CHECK(enter(quit_menu_front_end, menu + 0x28u, event_of(1)) == 0);      /* used already */
    press(1, START);
    MEM8(pad_at(1)) = 1;
    CHECK(enter(quit_menu_front_end, menu + 0x28u, event_of(1)) == 0);      /* pad switched off */
    MEM8(pad_at(1)) = 0;
    event_of(1);
    MEM8(EVENT + 4) = 1;
    CHECK(enter(quit_menu_front_end, menu + 0x28u, EVENT) == 0);            /* event switched off */
    CHECK(calls == 0);
    frames = says_no;
    CHECK(enter(quit_menu_front_end, menu + 0x28u, event_of(1)) == 1);
}
static void merged_pads_make_every_index_pad_4(void)
{
    uint32_t menu = given_menu(VT_MAIN_MENU);
    frames = says_no;
    MEM8(0x00591D20u) = 1;
    press(0, START);
    CHECK(enter(quit_menu_front_end, menu + 0x28u, event_of(0)) == 0);
    press(4, START);
    CHECK(enter(quit_menu_front_end, menu + 0x28u, event_of(0)) == 1);
}
static uint32_t start_was_used;
static void look_at_start(uint32_t popup) { start_was_used = (uint32_t)used(4, START); says_no(popup); }
static void the_start_that_asks_is_used_up(void)
{
    start_was_used = 0;
    start_in(given_menu(VT_MAIN_MENU), look_at_start);
    CHECK(start_was_used);
}
static void no_question_unless_the_menu_is_at_rest_on_top(void)
{
    static const uint32_t below[] = { VT_PAUSE, 0x004C0DC4u, 0x004C0BBCu, 0x004C0D14u, 0x004BE8A4u };
    size_t i;
    uint32_t menu;
    for (i = 0; i < sizeof below / sizeof below[0]; i++) {
        menu = given_menu(VT_MAIN_MENU);
        MEM32(state(0)) = below[i];
        CHECK(start_in(menu, says_yes) == 0);
    }
    menu = given_menu(VT_MAIN_MENU);
    MEM32(STACK_OBJ + 0x10) = state(5);                 /* something waits to be pushed */
    CHECK(start_in(menu, says_yes) == 0);
    given_menu(VT_MAIN_MENU);
    MEM32(state(0)) = VT_MAIN_MENU;
    MEM32(state(0) + 0x20) = STACK_OBJ;
    CHECK(start_in(state(0), says_yes) == 0);           /* not the top state */
    menu = given_menu(VT_MAIN_MENU);
    MEM8(0x0059299Eu) = 0;                              /* no frames */
    CHECK(start_in(menu, says_yes) == 0);
    CHECK(calls == 0 && !used(4, START));
}

static int questions;                    /* asked in this test */

/* With a profile the question has three answers. */
static uint32_t given_profile_in(uint32_t vtable)
{
    profile = heap_take(0x400);
    MEM32(profile + 4) = 1;
    MEM32(0x0058E2A0u + 0x1A44u) = profile;
    return given_menu(vtable);
}
static void says_without_saving(uint32_t popup) { player_presses(popup, Y); }
static void with_a_profile_the_question_offers_to_save(void)
{
    CHECK(start_in(given_profile_in(VT_MAIN_MENU), says_no) == 1);
    CHECK(!strcmp(shown_text[0], "Exit Game") && !strcmp(shown_text[2], "Save"));
    CHECK(!strcmp(shown_text[1], "Save your progress before you exit?"));
    CHECK(!strcmp(shown_text[3], "Cancel") && !strcmp(third_label, "Don't Save"));
    CHECK(third_icon == 0x0059E238u && MEM8(shown + 0xAB0 + 0x18) == 1);
    CHECK(!strcmp(happened, "bp") && MEM32(profile + 4) == 1);
}
static void a_saves_and_then_ends_the_game(void)
{
    CHECK(start_in(given_profile_in(VT_MAIN_MENU), says_yes) == 1);
    CHECK(!strcmp(happened, "bpSf") && logged("[QUIT] front end\n") && MEM32(profile + 4) == 1);
}
static void y_ends_the_game_without_saving(void)
{
    CHECK(start_in(given_profile_in(VT_MAIN_MENU), says_without_saving) == 1);
    CHECK(!strcmp(happened, "bpf") && logged("[QUIT] front end, without saving\n"));
}
static void the_time_limit_is_not_the_third_button(void)
{
    CHECK(start_in(given_profile_in(VT_MAIN_MENU), times_out) == 1);
    CHECK(!strcmp(happened, "bp"));
    start_in(given_profile_in(VT_MAIN_MENU), says_without_saving);
    happened[0] = 0;
    start_in(given_profile_in(VT_MAIN_MENU), times_out);   /* also after an earlier Y */
    CHECK(!strcmp(happened, "bp"));
}
static void a_title_that_does_not_save_offers_no_save(void)
{
    uint32_t menu = given_profile_in(VT_MAIN_MENU);
    MEM8(0x005881B1u) = 1;
    CHECK(start_in(menu, says_yes) == 1);
    CHECK(!strcmp(shown_text[1], "Any progress since the last save will be lost.") && !third_label[0]);
    CHECK(!strcmp(happened, "bpf") && logged("[QUIT] front end, without saving\n"));
}
static void profile_goes(uint32_t popup) { profile = 0; says_yes(popup); }
static void profile_gone_then_no(uint32_t popup)
{
    if (++questions == 1)
        profile_goes(popup);
    else
        says_no(popup);
}
static void a_profile_that_is_gone_is_not_reported_as_saved(void)
{
    questions = 0;
    start_in(given_profile_in(VT_MAIN_MENU), profile_gone_then_no);
    CHECK(questions == 2 && !strcmp(happened, "bpbp"));
}
static void y_without_a_profile(uint32_t popup)
{
    player_presses(popup, Y);
    CHECK(MEM32(popup + 0x20) != 0);
    says_no(popup);
}
static void without_a_profile_y_does_nothing(void)
{
    CHECK(start_in(given_menu(VT_MAIN_MENU), y_without_a_profile) == 1);
    CHECK(!strcmp(happened, "bp") && !third_label[0]);
}
static void x_then_no(uint32_t popup)
{
    player_presses(popup, X);
    CHECK(MEM32(popup + 0x20) != 0 && used(4, X));
    says_no(popup);
}
static void x_does_not_answer(void)
{
    start_in(given_profile_in(VT_MAIN_MENU), x_then_no);
    CHECK(!strcmp(happened, "bp"));
}
static void y_together_with_a(uint32_t popup)
{
    release_all();
    press(4, Y);
    press(4, A);
    popup_frame(popup);
}
static void a_and_y_together_save(void)
{
    start_in(given_profile_in(VT_MAIN_MENU), y_together_with_a);
    CHECK(!strcmp(happened, "bpSf"));
}
static void a_refused_exit_does_not_save_either(void)
{
    CHECK(start_in(given_profile_in(VT_MAIN_MENU), save_stream_opens) == 1);
    CHECK(!strcmp(happened, "bp") && logged("not now, a save stream is open"));
}
static char second_text[64];
static void yes_twice(uint32_t popup)
{
    if (++questions == 2)
        strcpy(second_text, shown_text[1]);
    says_yes(popup);
}
static void a_failed_save_asks_again(void)
{
    questions = 0;
    saves_fail = 1;
    CHECK(start_in(given_profile_in(VT_MAIN_MENU), yes_twice) == 1);
    CHECK(questions == 2 && !strcmp(happened, "bpFbpSf"));
    CHECK(!strcmp(second_text, "Your progress could not be saved. Try again?"));
    CHECK(MEM32(profile + 4) == 1);
}
static void yes_then_without_saving(uint32_t popup)
{
    if (++questions == 1)
        says_yes(popup);
    else
        says_without_saving(popup);
}
static void after_a_failed_save_y_ends_the_game(void)
{
    questions = 0;
    saves_fail = 1;
    start_in(given_profile_in(VT_MAIN_MENU), yes_then_without_saving);
    CHECK(!strcmp(happened, "bpFbpf"));
}
static void yes_then_no(uint32_t popup)
{
    if (++questions == 1)
        says_yes(popup);
    else
        says_no(popup);
}
static void after_a_failed_save_b_goes_back(void)
{
    uint32_t menu = given_profile_in(VT_MAIN_MENU);
    questions = 0;
    saves_fail = 1;
    start_in(menu, yes_then_no);
    CHECK(!strcmp(happened, "bpFbp") && MEM32(STACK_OBJ + 4) == menu);
}

/* Start does not answer the question. */
static int still_open(uint32_t popup) { return MEM32(popup + 0x20) != 0; }
static void start_again_then_no(uint32_t popup)
{
    player_presses(popup, 0);
    CHECK(still_open(popup));
    player_presses(popup, START);
    CHECK(still_open(popup) && used(4, START));
    player_presses(popup, B);
}
static void start_does_not_confirm(void)
{
    start_in(given_menu(VT_MAIN_MENU), start_again_then_no);
    CHECK(!strcmp(happened, "bp"));
}
static void start_together_with_a(uint32_t popup)
{
    release_all();
    press(4, START);
    press(4, A);
    popup_frame(popup);
}
static void a_confirms_also_with_start(void)
{
    start_in(given_menu(VT_MAIN_MENU), start_together_with_a);
    CHECK(!strcmp(happened, "bpf"));
}
static void another_popup_above(uint32_t popup)
{
    uint32_t other = state(4);
    link(other);
    player_presses(other, START);
    CHECK(!still_open(other) && MEM32(other + 0x24) == 0);
    player_presses(popup, B);
}
static void start_confirms_other_popups(void)
{
    uint32_t menu = given_menu(VT_MAIN_MENU);
    start_in(menu, another_popup_above);
    CHECK(!strcmp(happened, "bp"));
    link(shown);                                        /* the title's popup where ours was */
    player_presses(shown, START);
    CHECK(!still_open(shown) && MEM32(shown + 0x24) == 0);
}
static void popup_ignores_events_that_are_off(uint32_t popup)
{
    release_all();
    press(4, START);
    event_of(4);
    MEM8(EVENT + 4) = 1;
    enter(quit_menu_popup_input, popup + 0x28u, EVENT);
    CHECK(!used(4, START));
    enter(quit_menu_popup_input, popup + 0x28u, event_of(5));
    CHECK(!used(4, START));
    says_no(popup);
}
static void start_stays_unused_without_a_live_event(void)
{
    CHECK(start_in(given_menu(VT_MAIN_MENU), popup_ignores_events_that_are_off) == 1);
}
static void start_reaches_the_menu_again(uint32_t popup)
{
    uint32_t before = calls;
    release_all();
    press(4, START);
    MEM32(STACK_OBJ + 4) = state(1);                    /* the menu on top, our popup not closed */
    CHECK(enter(quit_menu_front_end, state(1) + 0x28u, event_of(4)) == 0 && calls == before);
    MEM32(STACK_OBJ + 4) = popup;
    says_no(popup);
}
static void one_question_at_a_time(void)
{
    CHECK(start_in(given_menu(VT_MAIN_MENU), start_reaches_the_menu_again) == 1);
}

/* The title stops running frames while the question is open (0x98590). */
static void frames_end_and_states_go(uint32_t popup)
{
    MEM8(0x0059299Eu) = 0;
    answer(popup, 0xFFFFFFFFu);
}
static void frames_end(uint32_t popup) { (void)popup; MEM8(0x0059299Eu) = 0; }
static void the_title_shutting_down_closes_the_question(void)
{
    CHECK(start_in(given_menu(VT_MAIN_MENU), frames_end_and_states_go) == 1);
    CHECK(!strcmp(happened, "bp"));
}
static void a_question_never_pushed_is_taken_back(void)
{
    push_waits = 1;
    CHECK(start_in(given_menu(VT_MAIN_MENU), frames_end) == 1);
    CHECK(MEM32(STACK_OBJ + 0x10) == 0 && !strcmp(happened, "bp"));
}
static void a_question_left_open_is_not_destroyed(void)
{
    CHECK(start_in(given_menu(VT_MAIN_MENU), frames_end) == 1);
    CHECK(!happened[0] && logged("the frames ended with the question open"));
}
static void pushed_late(uint32_t popup)
{
    MEM32(STACK_OBJ + 0x10) = 0;
    link(popup);
    says_yes(popup);
}
static void a_question_pushed_a_frame_later_works(void)
{
    push_waits = 1;
    CHECK(start_in(given_menu(VT_MAIN_MENU), pushed_late) == 1);
    CHECK(!strcmp(happened, "bpf"));
}

/* ── 8. FZ_QUIT_MENU=0 ─────────────────────────────────────── */

static void switched_off_everything_is_the_titles(void)
{
    given_pause_menu(7, 8);
    CHECK(constructor_selects_first_entry() == 0);
    CHECK(choose(0x800) == 0);
    CHECK(start_in(given_menu(VT_MAIN_MENU), says_yes) == 0);
    CHECK(enter(quit_menu_popup_input, state(3) + 0x28u, event_of(4)) == 0);
    CHECK(calls == 0 && !used(4, START) && !log_so_far()[0]);
}

/* ── 9. Run ────────────────────────────────────────────────── */

typedef struct { const char *name; void (*run)(void); } Test;
#define T(f) { #f, f }
static const Test tests_on[] = {
    T(append_puts_quit_game_last), T(append_keeps_item_and_message_in_one_block),
    T(append_grows_a_full_list), T(append_without_memory_for_the_entry_leaves_the_menu),
    T(append_leaves_other_lists_alone),
    T(choice_asks_in_the_titles_own_popup), T(choice_of_the_titles_entries_is_the_titles),
    T(choice_replaces_an_old_question), T(choice_without_memory_leaves_the_menu),
    T(choice_with_an_unknown_popup_leaves_the_menu), T(yes_in_a_race_ends_the_game),
    T(other_answers_in_a_race_bring_the_menu_back), T(answer_without_a_popup_does_not_end_the_game),
    T(the_titles_actions_stay_the_titles), T(yes_during_a_save_does_not_end_the_game),
    T(yes_with_an_open_save_stream_does_not_end_the_game),
    T(yes_while_the_title_shuts_down_does_not_end_the_game),
    T(yes_with_a_stack_that_makes_no_sense_does_not_end_the_game),
#ifdef RECOMP_ADDR_MASK
    T(a_state_in_a_mirror_of_ram_is_guest_memory),
    T(a_state_that_runs_out_of_mapped_memory_does_not_end_the_game),
#endif
    T(the_walk_takes_64_states_and_no_more), T(start_in_the_six_menus_asks),
    T(start_in_other_menus_is_the_titles),
    T(yes_in_the_front_end_ends_the_game), T(back_and_b_return_to_the_menu),
    T(an_answer_that_is_not_yes_does_not_end_the_game), T(a_refused_yes_returns_to_the_menu),
    T(only_a_fresh_start_of_the_events_pad_asks), T(merged_pads_make_every_index_pad_4),
    T(the_start_that_asks_is_used_up), T(no_question_unless_the_menu_is_at_rest_on_top),
    T(start_does_not_confirm), T(a_confirms_also_with_start), T(start_confirms_other_popups),
    T(start_stays_unused_without_a_live_event), T(one_question_at_a_time),
    T(the_title_shutting_down_closes_the_question), T(a_question_never_pushed_is_taken_back),
    T(a_question_left_open_is_not_destroyed), T(a_question_pushed_a_frame_later_works),
    T(with_a_profile_the_question_offers_to_save), T(a_saves_and_then_ends_the_game),
    T(y_ends_the_game_without_saving), T(without_a_profile_y_does_nothing), T(x_does_not_answer),
    T(a_and_y_together_save), T(a_refused_exit_does_not_save_either), T(a_failed_save_asks_again),
    T(after_a_failed_save_y_ends_the_game), T(after_a_failed_save_b_goes_back),
    T(the_time_limit_is_not_the_third_button), T(a_title_that_does_not_save_offers_no_save),
    T(a_profile_that_is_gone_is_not_reported_as_saved),
};
static const Test tests_off[] = { T(switched_off_everything_is_the_titles) };

int main(int argc, char **argv)
{
    int off = argc > 1 && !strcmp(argv[1], "off"), failed = 0, i;
    const Test *t = off ? tests_off : tests_on;
    int n = off ? (int)(sizeof tests_off / sizeof tests_off[0])
                : (int)(sizeof tests_on / sizeof tests_on[0]);

    if (off)
        log_name = "quit_menu_test_off.log";
#ifdef RECOMP_ADDR_MASK
    log_name = "quit_menu_test_folded.log";
    guest = VirtualAlloc(NULL, 0x10000000u, MEM_RESERVE, PAGE_NOACCESS);
    if (!guest || !VirtualAlloc(guest, GUEST_SIZE, MEM_COMMIT, PAGE_READWRITE)
        || !VirtualAlloc(guest + (MIRROR & 0x0FFFFFFFu), 0x10000, MEM_COMMIT, PAGE_READWRITE))
        return 2;
#else
    guest = malloc(GUEST_SIZE);
    if (!guest)
        return 2;
#endif
    g_xbox_mem_offset = (ptrdiff_t)guest;
    for (i = 0; i < n; i++) {
        int before = failures;
        test_name = t[i].name;
        fresh();
        t[i].run();
        CHECK(!logged("after the call") && !logged("x87"));   /* quit_menu.c's own check of each call */
        if (failures != before) {
            failed++;
            printf("     log: %s\n", log_so_far());
        }
    }
    printf("%d tests, %d failed\n", n, failed);
    return failed != 0;
}
