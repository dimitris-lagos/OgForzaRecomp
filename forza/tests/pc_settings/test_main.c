/* Unit test of pc_settings_menu.c against a model of the title's menu
 * functions and of the runtime's settings menu, and of title_value.h.
 *
 * The model (section 2) does to guest memory what the title's functions do, as
 * far as the code under test can see it; every call overwrites the registers a
 * callee may change. kept() checks that a function called at the entry of one
 * of the title's leaves every register as it was.
 *
 *     pc_settings_test [off|noquit]    exit 0: all passed. "off" expects
 *     FZ_PC_SETTINGS=0, "noquit" FZ_QUIT_MENU=0 */
#ifdef RECOMP_ADDR_MASK
#include <windows.h>
#endif
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "recomp_types.h"
#include "pc_settings_menu.h"
#include "quit_menu.h"
#include "title_value.h"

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
#define STACK_OBJ   0x00588864u     /* the state stack */
#define MENU        0x00710000u     /* the title's menu */
#define BELOW       0x00720000u     /* the state under it */
#define ABOVE       0x00728000u     /* ... and one over it */
#define DATA        0x00730000u     /* the array of a list */
#define EVENT       0x006F0000u
#define PAD_STATE   0x006F1000u
#define PROFILE     0x006F2000u
#define HEAP        0x00900000u
#define ESP         0x00E00000u

#define VT_OPTIONS  0x004AC264u
#define VT_PAUSE    0x004BD32Cu
#define VT_OTHER    0x004A9998u
#define VT_SAVING   0x004C0DC4u

static uint8_t *guest;
static int failures;
static const char *test_name;

#define CHECK(c) do { if (!(c)) { failures++; \
    printf("FAIL %s, line %d: %s\n", test_name, __LINE__, #c); } } while (0)

/* What happened, in order: S profile saved, F saving failed, f log flush,
 * R started again. */
static char happened[32];
static void happen(char c)
{
    size_t n = strlen(happened);
    if (n + 1 < sizeof happened)
        happened[n] = c, happened[n + 1] = 0;
}
void recomp_log_flush(void) { happen('f'); }
void recomp_launcher_restart(void) { happen('R'); }

/* The runtime's menu, as settings_menu.h describes it. */
static int menu_open, menu_cannot_open, menu_can_save, menu_closing, restart_asked, tape;
static int menu_reads;
static uint16_t menu_saw[9];
int settings_menu_open(int can_save)
{
    if (menu_cannot_open || menu_open)
        return 0;
    menu_open = 1;
    menu_can_save = can_save;
    return 1;
}
int settings_menu_is_open(void) { return menu_open; }
int settings_menu_pad(const struct XBOX_GAMEPAD *pad)
{
    int k, pressed = 0;
    if (!menu_open && !menu_closing)
        return 0;
    menu_reads++;
    memcpy(menu_saw, pad, sizeof menu_saw);
    for (k = 0; k < 9; k++)
        pressed |= menu_saw[k];
    if (menu_closing && !pressed)
        menu_closing = 0;
    return 1;
}
int settings_menu_restart_wanted(void)
{
    int r = restart_asked;
    restart_asked = 0;
    return r;
}
int fz_tape_playing(void) { return tape; }

/* ── 2. The model of the title ─────────────────────────────── */

static uint32_t heap_next, heap_fail, profile_there, saves_fail, item_picture;
static char label[64], text[64], entry_name[32];

static uint32_t arg(int n) { return MEM32(g_esp + 4u + 4u * (uint32_t)n); }
static void leave(uint32_t result, uint32_t popped)
{
    memset(guest + g_esp - 0x200, 0xEE, 0x200);
    g_eax = result;
    g_ecx = g_edx = 0xEEEEEEEEu;
    g_eflags ^= 0x8D5u;
    memset(&g_xmm0, 0xEE, sizeof g_xmm0);
    g_esp += 4u + popped;
}
static uint32_t heap_take(uint32_t size)
{
    uint32_t p = heap_next;
    if (heap_fail)
        return 0;
    memset(guest + p, 0xCD, size);
    heap_next += (size + 0x1Fu) & ~0xFu;
    return p;
}
static void copy_string(char *to, uint32_t object)
{
    uint32_t p = MEM32(object), i = 0;
    for (; p && i < 63 && MEM16(p + i * 2u); i++)
        to[i] = (char)MEM16(p + i * 2u);
    to[i] = 0;
}
static void array_room(uint32_t a, uint32_t n)
{
    uint32_t now = heap_take(n * 4u), i;
    for (i = 0; i < MEM32(a + 0xC); i++)
        MEM32(now + i * 4u) = MEM32(MEM32(a + 4) + i * 4u);
    MEM32(a + 4) = now;
    MEM32(a + 8) = n;
}
void sub_000594D0(void) { leave(heap_take(arg(0)), 0); }
void sub_0007C8F0(void) { array_room(g_ecx, arg(0)); leave(0, 4); }
void sub_00271B00(void)
{
    uint32_t m = g_ecx;
    snprintf(entry_name, sizeof entry_name, "%s", (const char *)(guest + arg(0)));
    MEM32(m) = 0x004CF464u;
    MEM32(m + 0x18) = arg(1);
    MEM32(m + 0x1C) = arg(2);
    leave(m, 12);
}
static void make_item(uint32_t item, uint32_t message)
{
    copy_string(label, arg(0));
    copy_string(text, arg(1));
    MEM32(item + 0x28) = message;
}
void sub_001298E0(void) { make_item(g_ecx, arg(2)); leave(g_ecx, 16); }
void sub_001981A0(void)
{
    uint32_t a = g_ecx + 0x1D10u, item = heap_take(0x34);
    make_item(item, arg(3));
    item_picture = arg(2);
    if (MEM32(a + 8) < MEM32(a + 0xC) + 1)
        array_room(a, MEM32(a + 0xC) + 1);
    MEM32(MEM32(a + 4) + 4 * MEM32(a + 0xC)++) = item;
    leave(item, 20);
}
void sub_00077AC0(void) { leave(profile_there ? PROFILE : 0, 0); }
void sub_000777F0(void) { leave(0, 0); }
void sub_00079610(void)
{
    CHECK(g_ecx == PROFILE && arg(0) == 1);
    happen(saves_fail ? 'F' : 'S');
    leave(!saves_fail, 4);
}

/* quit_menu.c's others, of which these tests call none */
#define UNUSED(va) void sub_##va(void) { printf("called " #va "\n"); failures++; }
UNUSED(00094E60) UNUSED(00196FE0) UNUSED(00097610) UNUSED(000975F0) UNUSED(000851C0)
UNUSED(00196C90) UNUSED(000960B0) UNUSED(00124080) UNUSED(00085100) UNUSED(00129BF0)
UNUSED(00275B00)

recomp_func_t recomp_lookup_manual(uint32_t va) { (void)va; return 0; }
recomp_func_t recomp_lookup(uint32_t va) { (void)va; return 0; }
recomp_func_t recomp_lookup_kernel(uint32_t va) { (void)va; return 0; }
void recomp_icall_fail_log(uint32_t va) { printf("no function %08X\n", (unsigned)va); failures++; }
void recomp_icall_not_code_log(uint32_t va) { recomp_icall_fail_log(va); }

/* ── 3. Testing language ───────────────────────────────────── */

typedef struct { uint32_t g[10]; RecompXmm x; int top; } Regs;
static Regs regs_now(void)
{
    Regs r;
    memset(&r, 0, sizeof r);
    r.g[0] = g_eax; r.g[1] = g_ecx; r.g[2] = g_edx; r.g[3] = g_ebx; r.g[4] = g_esi;
    r.g[5] = g_edi; r.g[6] = g_esp; r.g[7] = g_ebp; r.g[8] = g_seh_ebp; r.g[9] = g_eflags;
    r.x = g_xmm0;
    r.top = g_fp_top;
    return r;
}
static void kept(void (*fn)(void))
{
    Regs before = regs_now(), after;
    fn();
    after = regs_now();
    CHECK(!memcmp(&before, &after, sizeof before));
}

static void given_menu(uint32_t vtable)
{
    MEM32(BELOW) = VT_OTHER;
    MEM32(MENU) = vtable;
    MEM32(MENU + 0x10) = BELOW;
    MEM32(MENU + 0x20) = STACK_OBJ;
    MEM32(STACK_OBJ + 4) = MENU;
}
static void given_list(uint32_t array, uint32_t entries, uint32_t room)
{
    uint32_t i;
    MEM32(array + 4) = DATA;
    MEM32(array + 8) = room;
    MEM32(array + 0xC) = entries;
    for (i = 0; i < entries; i++)
        MEM32(DATA + i * 4u) = 0x00740000u + i * 0x40u;   /* items without a message */
}

#define OPTIONS_LIST (MENU + 0x1D10u)
#define PAUSE_LIST   (MENU + 0x270u)
#define PAUSE_ITEMS  (PAUSE_LIST + 0xE0u)
static uint32_t count(uint32_t array) { return MEM32(array + 0xC); }
static uint32_t entry(uint32_t array, uint32_t i) { return MEM32(MEM32(array + 4) + i * 4u); }
static uint32_t entry_id(uint32_t array, uint32_t i)
{
    uint32_t message = MEM32(entry(array, i) + 0x28);
    return message ? MEM32(message + 0x1C) : 0;
}

static void given_options(uint32_t room)
{
    given_menu(VT_OPTIONS);
    given_list(OPTIONS_LIST, 6, room);
    g_eax = MENU;
    kept(pc_settings_options);
}
/* The message of the entry at i is sent, as the title's list does. */
static int choose_option(uint32_t i)
{
    int r;
    uint32_t sp = g_esp - 0x20u;
    g_esp = sp;
    MEM32(sp) = 0x00198888u;
    g_ecx = MEM32(entry(OPTIONS_LIST, i) + 0x28);
    r = pc_settings_message();
    CHECK(g_esp == sp + (r ? 4u : 0u));
    g_esp = sp + 0x20u;
    return r;
}
static void given_pause(void)
{
    given_menu(VT_PAUSE);
    given_list(PAUSE_ITEMS, 5, 5);
    g_esp -= 0x20u;
    MEM32(g_esp) = 0x001A1F14u;
    g_esi = MENU;
    g_ecx = PAUSE_LIST;
    kept(pc_settings_append);
    CHECK(quit_menu_append() == 0);
    g_esp += 0x20u;
}
static int choose_pause(uint32_t id)
{
    int r;
    uint32_t sp = g_esp - 0x20u;
    g_esp = sp;
    MEM32(sp) = 0x00012345u;
    MEM32(sp + 4) = EVENT;
    MEM32(EVENT + 4) = id;
    g_ecx = MENU + 0x28u;
    r = pc_settings_choice();
    CHECK(g_esp == sp + (r ? 8u : 0u));
    g_esp = sp + 0x20u;
    return r;
}
static void frame(void) { kept(pc_settings_frame); }

enum { A = 1 };
static uint32_t packet_seen;
/* The title reads a pad: digital buttons, the A button's pressure, the left
 * stick; the packet number is the pad's own. */
static int read_pad(uint32_t handle, uint32_t packet, uint16_t buttons, uint8_t a, int16_t stick)
{
    int r;
    memset(guest + PAD_STATE, 0, 32);
    MEM32(PAD_STATE) = packet;
    MEM16(PAD_STATE + 4) = buttons;
    MEM8(PAD_STATE + 6) = a;
    MEM16(PAD_STATE + 14) = (uint16_t)stick;
    r = pc_settings_pad(handle, PAD_STATE);
    packet_seen = MEM32(PAD_STATE);
    CHECK(MEM32(PAD_STATE + 24) == 0);
    return r;
}
static int at_rest(void)
{
    static const uint8_t none[18];
    return !memcmp(guest + PAD_STATE + 4, none, sizeof none);
}

/* The code under test keeps its state between tests: each leaves with the menu
 * closed, the restart answered and the pads gone. */
static void fresh(void)
{
    memset(guest, 0, GUEST_SIZE);
    MEM8(0x0059299Eu) = 1;               /* frames are being run */
    heap_next = HEAP;
    heap_fail = saves_fail = 0;
    profile_there = 1;
    MEM32(0x0058E2A0u + 0x1A44u) = PROFILE;
    menu_open = menu_cannot_open = menu_closing = restart_asked = tape = menu_reads = 0;
    menu_can_save = -1;
    happened[0] = label[0] = text[0] = entry_name[0] = 0;
    g_esp = ESP;
    g_eax = g_ecx = g_edx = 0;
    g_ebx = 0xB1B1B1B1u; g_esi = 0x51515151u; g_edi = 0xD1D1D1D1u;
    g_ebp = g_seh_ebp = 0x00E12340u;
}

/* ── 4. The Options menu ───────────────────────────────────── */

static void options_get_the_entry_above_credits(void)
{
    uint32_t message, i;
    given_options(8);
    CHECK(count(OPTIONS_LIST) == 7 && entry_id(OPTIONS_LIST, 5) == 0x1000);
    for (i = 0; i < 5; i++)
        CHECK(entry(OPTIONS_LIST, i) == 0x00740000u + i * 0x40u);
    CHECK(entry(OPTIONS_LIST, 6) == 0x00740000u + 5 * 0x40u);
    CHECK(!strcmp(label, "PC Settings") && text[0] && item_picture == 4);
    message = MEM32(entry(OPTIONS_LIST, 5) + 0x28);
    CHECK(MEM32(message + 0x18) == MENU + 0x28u && !strcmp(entry_name, "PCSettingsMsg"));
}
static void options_without_memory_stay_as_they_are(void)
{
    heap_fail = 1;
    given_options(8);
    CHECK(count(OPTIONS_LIST) == 6);
}
static void another_menu_gets_no_entry(void)
{
    given_menu(VT_OTHER);
    given_list(OPTIONS_LIST, 6, 8);
    g_eax = MENU;
    kept(pc_settings_options);
    CHECK(count(OPTIONS_LIST) == 6);
}
static void choosing_it_opens_the_menu_and_saves_later(void)
{
    given_options(8);
    CHECK(choose_option(5) == 1 && menu_open && menu_can_save == 1);
}
static void without_a_profile_nothing_is_to_be_saved(void)
{
    given_options(8);
    MEM32(0x0058E2A0u + 0x1A44u) = 0;
    CHECK(choose_option(5) == 1 && menu_can_save == 0);
    menu_open = 0;
    MEM32(0x0058E2A0u + 0x1A44u) = PROFILE;
    MEM8(0x005881B1u) = 1;               /* the title does not save at all */
    CHECK(choose_option(5) == 1 && menu_can_save == 0);
}
static void a_menu_that_cannot_open_changes_nothing(void)
{
    given_options(8);
    menu_cannot_open = 1;
    CHECK(choose_option(5) == 1 && !menu_open);
}
static void a_playing_tape_does_not_open_it(void)
{
    given_options(8);
    tape = 1;
    CHECK(choose_option(5) == 1 && !menu_open);
}
static void other_messages_are_the_titles(void)
{
    uint32_t message;
    given_options(8);
    message = MEM32(entry(OPTIONS_LIST, 5) + 0x28);
    MEM32(message + 0x1C) = 0x800;                      /* another id */
    CHECK(choose_option(5) == 0);
    MEM32(message + 0x1C) = 0x1000;
    MEM32(MENU) = VT_OTHER;                             /* another menu */
    CHECK(choose_option(5) == 0);
    MEM32(message + 0x18) = 0;                          /* no receiver */
    CHECK(choose_option(5) == 0);
    MEM32(message + 0x18) = 0xEEEEEEEEu;                /* one outside guest memory */
    CHECK(choose_option(5) == 0);
    CHECK(!menu_open);
}

/* The title's input handler: its hidden entry on a button, to a menu of six. */
static uint32_t hidden;
static void options_input(int button)
{
    g_ecx = MENU + 0x28u;
    kept(pc_settings_input);
    g_eax = 0xEEEEEE00u | (uint32_t)button;
    kept(pc_settings_button);
    if (button && count(OPTIONS_LIST) == 6) {
        if (MEM32(OPTIONS_LIST + 8) < 7)
            array_room(OPTIONS_LIST, 7);
        hidden = heap_take(0x34);
        MEM32(hidden + 0x28) = 0;
        MEM32(MEM32(OPTIONS_LIST + 4) + 24) = hidden;
        MEM32(OPTIONS_LIST + 0xC) = 7;
    }
    kept(pc_settings_input_done);
}
static void the_hidden_entry_still_comes(void)
{
    uint32_t ours, credits;
    given_options(7);
    ours = entry(OPTIONS_LIST, 5);
    credits = entry(OPTIONS_LIST, 6);
    options_input(0);
    CHECK(count(OPTIONS_LIST) == 7 && entry(OPTIONS_LIST, 5) == ours && entry(OPTIONS_LIST, 6) == credits);
    options_input(1);
    CHECK(count(OPTIONS_LIST) == 8 && entry(OPTIONS_LIST, 5) == ours
          && entry(OPTIONS_LIST, 6) == credits && entry(OPTIONS_LIST, 7) == hidden);
    options_input(1);                                   /* once */
    CHECK(count(OPTIONS_LIST) == 8 && entry(OPTIONS_LIST, 5) == ours);
    CHECK(choose_option(5) == 1 && menu_open);
}
static void the_button_outside_the_options_is_the_titles(void)
{
    given_options(8);
    g_eax = 1;
    kept(pc_settings_button);                           /* not inside their input handler */
    CHECK(count(OPTIONS_LIST) == 7);
}

/* ── 5. The pause menu ─────────────────────────────────────── */

static int quit_menu_there = 1;

static void pause_gets_the_entry_above_quit_game(void)
{
    given_pause();
    CHECK(count(PAUSE_ITEMS) == (quit_menu_there ? 7u : 6u) && entry_id(PAUSE_ITEMS, 5) == 0x1000);
    if (quit_menu_there)
        CHECK(entry_id(PAUSE_ITEMS, 6) == 0x800 && !strcmp(label, "Quit Game"));
    else
        CHECK(!strcmp(label, "PC Settings"));
}
static void choosing_it_in_a_race_never_saves(void)
{
    given_pause();
    CHECK(choose_pause(0x1000) == 1 && menu_open && menu_can_save == 0);
    CHECK(MEM32(STACK_OBJ + 4) == MENU);                /* the pause menu stays */
}
static void other_pause_entries_are_not_ours(void)
{
    given_pause();
    CHECK(choose_pause(0x800) == 0 && choose_pause(0) == 0 && choose_pause(0x400) == 0 && !menu_open);
}

/* ── 6. Starting again ─────────────────────────────────────── */

static void asked_from_options(void)
{
    given_options(8);
    choose_option(5);
    menu_open = 0;
    restart_asked = 1;
}
static void no_wish_no_restart(void)
{
    given_options(8);
    choose_option(5);
    frame();
    CHECK(!happened[0]);
}
static void from_the_front_end_it_saves_first(void)
{
    asked_from_options();
    frame();
    CHECK(!strcmp(happened, "SfR"));
    frame();
    CHECK(!strcmp(happened, "SfR"));                    /* it could not start: once is enough */
}
static void a_failed_save_keeps_the_game(void)
{
    asked_from_options();
    saves_fail = 1;
    frame();
    frame();
    CHECK(!strcmp(happened, "F"));
}
static void from_a_race_it_does_not_save(void)
{
    given_pause();
    choose_pause(0x1000);
    menu_open = 0;
    restart_asked = 1;
    frame();
    CHECK(!strcmp(happened, "fR"));
}
static void a_save_under_way_is_waited_for(void)
{
    asked_from_options();
    MEM32(ABOVE) = VT_SAVING;
    MEM32(ABOVE + 0x10) = MENU;
    MEM32(STACK_OBJ + 4) = ABOVE;
    frame();
    frame();
    CHECK(!happened[0]);
    MEM32(STACK_OBJ + 4) = MENU;
    MEM32(0x005E5BF0u) = 1;                             /* a save stream is open */
    frame();
    CHECK(!happened[0]);
    MEM32(0x005E5BF0u) = 0;
    frame();
    CHECK(!strcmp(happened, "SfR"));
}
static void a_menu_left_meanwhile_ends_the_wish(void)
{
    asked_from_options();
    MEM32(0x005E5BF0u) = 1;
    frame();
    MEM32(STACK_OBJ + 4) = BELOW;
    MEM32(0x005E5BF0u) = 0;
    frame();
    MEM32(STACK_OBJ + 4) = MENU;
    frame();
    CHECK(!happened[0]);
}

/* ── 7. The pad ────────────────────────────────────────────── */

static void a_closed_menu_leaves_the_pad_alone(void)
{
    CHECK(read_pad(7, 100, A, 255, -20000) == 0 && packet_seen == 100);
    CHECK(MEM16(PAD_STATE + 4) == A && MEM8(PAD_STATE + 6) == 255 && MEM16(PAD_STATE + 14) == (uint16_t)-20000);
    CHECK(menu_reads == 0);
}
static void an_open_menu_takes_the_pad(void)
{
    uint32_t resting;
    read_pad(7, 100, 0, 0, 0);
    menu_open = 1;
    CHECK(read_pad(7, 101, 0x10, 200, 9000) == 1 && at_rest());
    CHECK(menu_saw[0] == 0x10 && (menu_saw[1] & 0xFF) == 200 && (int16_t)menu_saw[5] == 9000);
    resting = packet_seen;
    CHECK(resting != 100);
    CHECK(read_pad(7, 105, 0, 0, 0) == 1 && packet_seen == resting);    /* nothing changed */
    menu_open = 0;
    menu_closing = 1;
    CHECK(read_pad(7, 106, A, 0, 0) == 1 && at_rest() && packet_seen == resting);
    CHECK(read_pad(7, 107, 0, 0, 0) == 1);
    CHECK(read_pad(7, 107, 0, 0, 0) == 0 && packet_seen == resting + 1);
    CHECK(read_pad(7, 108, A, 0, 0) == 0 && packet_seen == resting + 2 && MEM16(PAD_STATE + 4) == A);
}
static void the_pad_that_opened_it_drives_it(void)
{
    read_pad(7, 1, 0, 0, 0);
    read_pad(9, 1, A, 0, 0);                            /* the second pad chose the entry */
    read_pad(7, 1, 0, 0, 0);
    menu_open = 1;
    CHECK(read_pad(7, 2, 0x20, 0, 0) == 1 && at_rest());
    CHECK(menu_reads == 0);
    CHECK(read_pad(9, 2, 0x10, 0, 0) == 1 && menu_reads == 1 && menu_saw[0] == 0x10);
    CHECK(read_pad(7, 3, 0x20, 0, 0) == 1 && at_rest() && menu_reads == 1);  /* the other one rests too */
    menu_open = 0;
    CHECK(read_pad(9, 4, 0, 0, 0) == 0 && read_pad(7, 4, 0x20, 0, 0) == 0 && MEM16(PAD_STATE + 4) == 0x20);
}
static void a_pad_unplugged_leaves_it_to_the_next(void)
{
    read_pad(7, 1, A, 0, 0);
    menu_open = 1;
    read_pad(7, 2, 0, 0, 0);
    pc_settings_pad_gone(9);                            /* another one: no matter */
    pc_settings_pad_gone(7);
    menu_reads = 0;
    CHECK(read_pad(9, 1, 0x10, 0, 0) == 1 && menu_reads == 1);
    menu_open = 0;
    read_pad(9, 2, 0, 0, 0);
}
static void a_script_that_counts_no_packets_works(void)
{
    read_pad(7, 0, A, 0, 0);
    menu_open = 1;
    CHECK(read_pad(7, 0, 0x10, 0, 0) == 1 && menu_saw[0] == 0x10 && at_rest());
    menu_open = 0;
    CHECK(read_pad(7, 0, 0x10, 0, 0) == 0 && MEM16(PAD_STATE + 4) == 0x10);
}

/* ── 8. title_value.h ──────────────────────────────────────── */

static void the_titles_value_comes_back(void)
{
    title_value t = { 0 };
    uint32_t v = 30;
    v = title_value_over(&t, 0, 0, v);
    CHECK(v == 30);
    v = title_value_over(&t, 1, 100, v);
    v = title_value_over(&t, 1, 200, v);
    CHECK(v == 200);
    v = title_value_over(&t, 0, 0, v);
    CHECK(v == 30);
    v = title_value_over(&t, 1, 100, v);
    v = 40;                                             /* the title writes it itself */
    v = title_value_over(&t, 1, 100, v);
    CHECK(v == 100);
    v = title_value_over(&t, 0, 0, v);
    CHECK(v == 40);
}

/* ── 9. Switched off ───────────────────────────────────────── */

static void off_leaves_both_menus_alone(void)
{
    given_options(8);
    CHECK(count(OPTIONS_LIST) == 6);
    options_input(1);
    CHECK(count(OPTIONS_LIST) == 7 && entry(OPTIONS_LIST, 6) == hidden);
    given_pause();
    CHECK(count(PAUSE_ITEMS) == 6 && entry_id(PAUSE_ITEMS, 5) == 0x800);
    CHECK(choose_pause(0x1000) == 0 && !menu_open);
}

#define RUN(t) do { test_name = #t; fresh(); t(); \
    pc_settings_pad_gone(7); pc_settings_pad_gone(9); ran++; } while (0)

int main(int argc, char **argv)
{
    int ran = 0;
    const char *how = argc > 1 ? argv[1] : "";
#ifdef RECOMP_ADDR_MASK
    guest = (uint8_t *)VirtualAlloc(NULL, GUEST_SIZE, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
#else
    guest = (uint8_t *)malloc(GUEST_SIZE);
#endif
    if (!guest)
        return 2;
    g_xbox_mem_offset = (ptrdiff_t)guest;
    if (!strcmp(how, "off")) {
        RUN(off_leaves_both_menus_alone);
    } else {
        quit_menu_there = strcmp(how, "noquit") != 0;
        RUN(options_get_the_entry_above_credits);
        RUN(options_without_memory_stay_as_they_are);
        RUN(another_menu_gets_no_entry);
        RUN(choosing_it_opens_the_menu_and_saves_later);
        RUN(without_a_profile_nothing_is_to_be_saved);
        RUN(a_menu_that_cannot_open_changes_nothing);
        RUN(a_playing_tape_does_not_open_it);
        RUN(other_messages_are_the_titles);
        RUN(the_hidden_entry_still_comes);
        RUN(the_button_outside_the_options_is_the_titles);
        RUN(pause_gets_the_entry_above_quit_game);
        RUN(choosing_it_in_a_race_never_saves);
        RUN(other_pause_entries_are_not_ours);
        RUN(no_wish_no_restart);
        RUN(from_the_front_end_it_saves_first);
        RUN(a_failed_save_keeps_the_game);
        RUN(from_a_race_it_does_not_save);
        RUN(a_save_under_way_is_waited_for);
        RUN(a_menu_left_meanwhile_ends_the_wish);
        RUN(a_closed_menu_leaves_the_pad_alone);
        RUN(an_open_menu_takes_the_pad);
        RUN(the_pad_that_opened_it_drives_it);
        RUN(a_pad_unplugged_leaves_it_to_the_next);
        RUN(a_script_that_counts_no_packets_works);
        RUN(the_titles_value_comes_back);
    }
    printf("%d tests, %d failures\n", ran, failures);
    return failures != 0;
}
