/*
 * quit_menu.c - "Quit Game" in the title's own menus.
 *
 * The console had a power button; the title offers no way to end the program.
 * Two are added, drawn by the title's own menu code:
 *
 *   - "Quit Game", the last entry of the pause menu in a race, with the
 *     title's full-screen question;
 *   - Start in a front-end menu opens the title's popup with "Exit Game":
 *     A saves the profile and ends, Y ends without saving, B goes back.
 *
 * In a race nothing is saved on the way out: what stays on the disk is the last
 * save the title made by itself. The program ends only between saves
 * (exit_refused).
 *
 * FZ_QUIT_MENU: 0 = the title's own menus, probe = the menus without the exit,
 * unset or 1 = on. The exit itself is compiled in with FZ_QUIT_MENU_EXIT
 * (CMake: FORZA_QUIT_MENU_EXIT); without it a "yes" writes its log line and
 * returns to the menu.
 *
 * Called from the wrappers in recomp_manual.c (quit_menu.h), on the guest
 * thread that runs the menus. The addresses are those of the v1.0 executable.
 */
#ifdef FZ_QUIT_MENU_EXIT
#include <windows.h>
#endif
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "recomp_types.h"
#include "recomp_manual_memory.h"
#include "guest_range.h"
#include "recomp_log.h"
#include "quit_menu.h"

/* ── The title's functions ─────────────────────────────────── */

extern void sub_000594D0(void);   /* cdecl (size): allocate on the title's heap, 0 on failure */
extern void sub_0007C8F0(void);   /* pointer array: (capacity) */
extern void sub_00271B00(void);   /* menu message: (name, target, id) */
extern void sub_001298E0(void);   /* menu item: (label, text, message, byte) */
extern void sub_00094E60(void);   /* FullScreenPopupMenu: (class name, 2) */
extern void sub_00196FE0(void);   /* ... show: (title, text, yes, no, name) */
extern void sub_00097610(void);   /* hide a menu */
extern void sub_000975F0(void);   /* show it again */
extern void sub_000851C0(void);   /* PopupMenu: (name, 2) */
extern void sub_00196C90(void);   /* ... show: (title, text, yes, no, name) */
extern void sub_000960B0(void);   /* state: run frames until it is on top again */
extern void sub_00124080(void);   /* destroy the button panel of a PopupMenu */
extern void sub_00085100(void);   /* destroy a PopupMenu */
extern void sub_00129BF0(void);   /* set the label of a button: (text) */
extern void sub_00275B00(void);   /* assign a string: (from) */
extern void sub_00077AC0(void);   /* the current profile, one reference more; 0: none */
extern void sub_000777F0(void);   /* give a reference to a profile back */
extern void sub_00079610(void);   /* save a profile with its garage: (1); al: it worked */

/* ── The title's data ──────────────────────────────────────── */

#define RUN_FLAG          0x0059299Eu   /* byte: frames are being run */
#define OPEN_SAVE_STREAMS 0x005E5BF0u   /* save streams alive */
#define PADS_MERGED       0x00591D20u   /* byte: every index means the merged pad */
#define PAD_FIRST         0x00592284u   /* pads 0..3, then the merged pad as 4 */
#define PAD_SIZE          0x114u
#define PAD_MERGED        4u

#define PROFILES          0x0058E2A0u   /* the owner of the current profile ... */
#define PROFILE_CURRENT   0x1A44u       /* ... which it keeps here */
#define NO_SAVING         0x005881B1u   /* byte: 0x79610 reports success without writing */
#define ICON_Y            0x0059E238u   /* string: the picture of the Y button */

/* Pad: +0 off; button n has "went down in this frame" at n*8+8, "used" at n*8+9. */
#define BUTTON_START      2u
#define BUTTON_A          0xAu
#define BUTTON_X          0xCu
#define BUTTON_Y          0xDu
#define PAD_DOWN(n)       ((n) * 8u + 8u)
#define PAD_USED(n)       ((n) * 8u + 9u)

/* Input event: +4 off (byte), +0x20 pad index. */
#define EVENT_OFF         0x04u
#define EVENT_PAD         0x20u

/* State stack: +4 top state, +0x10 state waiting to be pushed. */
#define STACK_TOP         0x04u
#define STACK_PENDING     0x10u

/* State (every menu and popup): +0 vtable, +0x10 the state below, +0x20 its
 * stack (0 once closed), +0x24 result. The input handlers get this + 0x28. */
#define STATE_BELOW       0x10u
#define STATE_STACK       0x20u
#define STATE_RESULT      0x24u
#define STATE_INPUT       0x28u
#define STATE_SIZE        0x28u
#define STATES_MAX        64

#define VT_PAUSE_MENU     0x004BD32Cu
#define VT_SAVE_HANDLER   0x004C0DC4u   /* SaveLoad::Handler */
#define VT_SAVE_SPACE     0x004C0BBCu   /* FreeSaveGameSpace */
#define VT_SAVE_MESSAGE   0x004C0D14u   /* TaskMessagePopup, the "do not switch off" one */
#define VT_SAVE_REPLAY    0x004BE8A4u   /* CSavingReplayPopup */

/* PauseMenu */
#define PAUSE_LIST        0x270u        /* the list widget ... */
#define LIST_ARRAY        0xE0u         /* ... its items: +4 data, +8 capacity, +0xC count */
#define PAUSE_POPUP       0x11BCu       /* the open question, owned by the menu */
#define PAUSE_ACTION      0x1324u       /* what a "yes" does; the title uses 0, 1 and 3 */
#define PAUSE_LIST_DONE   0x001A1F14u   /* return address of the constructor's last list call */

#define ENTRY_ID          0x800u        /* free among the pause menu's entry ids */
#define ACTION_QUIT_GAME  0x51u
#define ITEM_SIZE         0x2Cu
#define MESSAGE_SIZE      0x20u

#define FULL_POPUP_SIZE   0xDE0u
#define POPUP_SIZE        0xC68u
#define POPUP_BUTTONS     0x650u        /* the row; it shares its width among the shown ones */
#define POPUP_THIRD       0xAB0u        /* the button after A and B, hidden at first; X in the title */
#define BUTTON_SHOWN      0x18u         /* byte */
#define BUTTON_ICON       0x120u        /* string */
#define SLOT_DELETE       0x00u
#define SLOT_ANSWER       0x0Cu         /* close with a result: (result) */
#define SLOT_SHOW         0x9Cu

#define ANSWER_YES        0u            /* A */
#define ANSWER_THIRD      1u
#define ANSWER_NONE       0xFFFFFFFFu   /* B, Back */

/* Names in the executable; the popups keep the pointers. */
#define NAME_FULL_POPUP   0x004BD3F8u   /* "FullScreenPopupMenu" */
#define NAME_QUIT_RACE    0x004BD3D4u   /* "QuitRaceConfirm" */
#define NAME_CONFIRM_EXIT 0x004AA280u   /* the main menu's own popup */
#define NAME_EMPTY        0x00487235u

#define TEXT_LOST         "Any progress since the last save will be lost."
#define TEXT_SAVE         "Save your progress before you exit?"
#define TEXT_NOT_SAVED    "Your progress could not be saved. Try again?"

/* ── Switch ────────────────────────────────────────────────── */

enum { QUIT_MENU_OFF, QUIT_MENU_PROBE, QUIT_MENU_ON };

static int quit_menu_mode(void)
{
    static int mode = -1;
    if (mode < 0) {
        const char *e = getenv("FZ_QUIT_MENU");
        mode = e && !strcmp(e, "0") ? QUIT_MENU_OFF
             : e && !strcmp(e, "probe") ? QUIT_MENU_PROBE : QUIT_MENU_ON;
    }
    return mode;
}

/* ── Calls into the title ──────────────────────────────────── */

typedef struct {
    uint32_t a, c, d, b, si, di, sp, bp, seh_bp, flags;
    int df, fp_cmp, fp_top;
    uint16_t fp_cc;
    double fp[8];
    RecompXmm x[8];
} GuestRegs;

static void regs_save(GuestRegs *r)
{
    r->a = g_eax; r->c = g_ecx; r->d = g_edx; r->b = g_ebx;
    r->si = g_esi; r->di = g_edi; r->sp = g_esp;
    r->bp = g_ebp; r->seh_bp = g_seh_ebp;
    r->flags = g_eflags; r->df = g_df;
    r->fp_cmp = g_fp_cmp; r->fp_cc = g_fp_cc; r->fp_top = g_fp_top;
    memcpy(r->fp, g_fp_stack, sizeof r->fp);
    r->x[0] = g_xmm0; r->x[1] = g_xmm1; r->x[2] = g_xmm2; r->x[3] = g_xmm3;
    r->x[4] = g_xmm4; r->x[5] = g_xmm5; r->x[6] = g_xmm6; r->x[7] = g_xmm7;
}

static void regs_restore(const GuestRegs *r)
{
    if (g_fp_top != r->fp_top)
        fprintf(stderr, "[QUIT] x87 stack: top %d, was %d\n", g_fp_top, r->fp_top);
    g_eax = r->a; g_ecx = r->c; g_edx = r->d; g_ebx = r->b;
    g_esi = r->si; g_edi = r->di; g_esp = r->sp;
    g_ebp = r->bp; g_seh_ebp = r->seh_bp;
    g_eflags = r->flags; g_df = r->df;
    g_fp_cmp = r->fp_cmp; g_fp_cc = r->fp_cc; g_fp_top = r->fp_top;
    memcpy(g_fp_stack, r->fp, sizeof r->fp);
    g_xmm0 = r->x[0]; g_xmm1 = r->x[1]; g_xmm2 = r->x[2]; g_xmm3 = r->x[3];
    g_xmm4 = r->x[4]; g_xmm5 = r->x[5]; g_xmm6 = r->x[6]; g_xmm7 = r->x[7];
}

/* The wrapped function is done: as at its entry, eax 0, `ret 4`. */
static int handled_ret4(const GuestRegs *r)
{
    regs_restore(r);
    g_eax = 0;
    g_esp += 8;
    return 1;
}

/* Every call of the title from here. `popped` is what the callee's own ret
 * takes off besides the return address (0: cdecl). */
static uint32_t guest_call(uint32_t va, void (*fn)(void), uint32_t self,
                           const uint32_t *arg, uint32_t args, uint32_t popped)
{
    uint32_t sp = g_esp, i;
    for (i = args; i-- > 0; )
        PUSH32(g_esp, arg[i]);
    PUSH32(g_esp, 0u);                    /* return address slot */
    g_ecx = self;
    if (fn)
        fn();
    else                                  /* through a vtable */
        RECOMP_ICALL_SAFE(va, sp - 4u * args + popped);
    if (g_esp != sp - 4u * args + popped)
        fprintf(stderr, "[QUIT] %08X: esp %08X after the call, expected %08X\n",
                va, g_esp, sp - 4u * args + popped);
    g_esp = sp;
    return g_eax;
}

#define CALL0(va, self)      guest_call(0x##va##u, sub_##va, (self), NULL, 0, 0)
#define THISCALL(va, self, arg) \
    guest_call(0x##va##u, sub_##va, (self), (arg), \
               (uint32_t)(sizeof(arg) / sizeof(arg)[0]), (uint32_t)sizeof(arg))
#define CDECL1(va, a)        guest_call(0x##va##u, sub_##va, 0u, &(a), 1, 0)

/* `delete object`, through its vtable. */
static void guest_delete(uint32_t object)
{
    const uint32_t arg[1] = { 1u };
    guest_call(MEM32(MEM32(object) + SLOT_DELETE), NULL, object, arg, 1, 4);
}

/* Room on the guest stack; regs_restore gives it back. */
static uint32_t stack_room(uint32_t bytes)
{
    g_esp = (g_esp - bytes) & ~3u;
    return g_esp;
}

/* A string object of the title (16 bytes: UTF-16 text, second buffer, string
 * table, entry) with a text of ours. Every receiver copies the text, so both
 * live on the guest stack and are never handed to the title's destructor. */
static uint32_t guest_string(const char *text)
{
    uint32_t n = (uint32_t)strlen(text) + 1u, buffer = 0, object, i;
    if (n > 1) {
        buffer = stack_room(n * 2u);
        for (i = 0; i < n; i++)
            MEM16(buffer + i * 2u) = (uint8_t)text[i];
    }
    object = stack_room(16);
    MEM32(object) = buffer;
    MEM32(object + 4) = 0;
    MEM32(object + 8) = 0;
    MEM32(object + 12) = 0;
    return object;
}

/* ── The state stack, and whether the program may end ──────── */

/* Why not, or NULL: a save (or, with no_pause, a pause menu) is among the
 * states, or the stack is not what it should be. */
static const char *states_refused(uint32_t stack, int no_pause)
{
    uint32_t state;
    int n;

    if ((stack & 3u) || !fz_guest_range_ok(stack, STACK_PENDING + 4u))
        return "no state stack";
    state = MEM32(stack + STACK_TOP);
    if (!state)
        return "the state stack is empty";
    for (n = 0; state; n++) {
        if (n == STATES_MAX)
            return "the state stack does not end";
        if ((state & 3u) || !fz_guest_range_ok(state, STATE_SIZE))
            return "a state outside guest memory";
        switch (MEM32(state)) {
        case VT_SAVE_HANDLER:
        case VT_SAVE_SPACE:
        case VT_SAVE_MESSAGE:
        case VT_SAVE_REPLAY:
            return "a save is under way";
        case VT_PAUSE_MENU:
            if (no_pause)
                return "a race is paused";
            break;
        }
        state = MEM32(state + STATE_BELOW);
    }
    return NULL;
}

static const char *exit_refused(uint32_t stack)
{
    const char *why;
    if (!MEM8(RUN_FLAG))
        return "the title is shutting down";
    why = states_refused(stack, 0);
    if (!why && MEM32(OPEN_SAVE_STREAMS))
        why = "a save stream is open";
    return why;
}

/* The question was answered with yes. Returns when the program does not end;
 * the caller then goes on as after a no. */
static void quit_game(const char *where, uint32_t stack)
{
    const char *why = exit_refused(stack);
    if (why) {
        fprintf(stderr, "[QUIT] %s: not now, %s\n", where, why);
        return;
    }
    fprintf(stderr, "[QUIT] %s\n", where);
    recomp_log_flush();                   /* 2 s at most */
#ifdef FZ_QUIT_MENU_EXIT
    if (quit_menu_mode() == QUIT_MENU_ON)
        TerminateProcess(GetCurrentProcess(), 0);
#endif
    fprintf(stderr, "[QUIT] %s: the exit is left out, back to the menu\n", where);
}

/* ── Pause menu ────────────────────────────────────────────── */

/* 0x1935E0 selects an entry of a list. The constructor of the pause menu
 * calls it once, when all its entries are in the list: ours goes behind them.
 *
 * The item and its message are one block of the title's heap. The list frees
 * an item with one call on its address and does not touch the message, so the
 * block goes with the menu. A full list grows as in the title's constructor
 * (0x1A1EA2); like there, the title does not survive a heap too full for that. */
int quit_menu_append(void)
{
    GuestRegs r;
    uint32_t menu, list, array, count, block, size = ITEM_SIZE + MESSAGE_SIZE;

    if (!quit_menu_mode() || MEM32(g_esp) != PAUSE_LIST_DONE)
        return 0;
    menu = g_esi;
    list = g_ecx;
    if (list != menu + PAUSE_LIST || MEM32(menu) != VT_PAUSE_MENU)
        return 0;
    regs_save(&r);
    array = list + LIST_ARRAY;
    count = MEM32(array + 0xC);

    block = CDECL1(000594D0, size);
    if (block && (int32_t)(MEM32(array + 8) << 1) >> 1 < (int32_t)(count + 1u)) {
        const uint32_t arg[1] = { count + 1u };
        THISCALL(0007C8F0, array, arg);
    }
    if (block) {
        uint32_t message = block + ITEM_SIZE;
        uint32_t name = stack_room(12);
        memcpy((void *)XBOX_PTR(name), "QuitGameMsg", 12);
        {
            const uint32_t arg[3] = { name, menu + STATE_INPUT, ENTRY_ID };
            THISCALL(00271B00, message, arg);
        }
        {
            const uint32_t arg[4] = { guest_string("Quit Game"), guest_string(""), message, 0u };
            THISCALL(001298E0, block, arg);
        }
        MEM32(MEM32(array + 4) + count * 4u) = block;
        MEM32(array + 0xC) = count + 1u;
    } else {
        fprintf(stderr, "[QUIT] no memory for the pause menu's entry\n");
    }
    regs_restore(&r);
    return 0;
}

/* 0x1A2110 runs the chosen entry: this = menu + 0x28, [arg + 4] = its id. For
 * ours, what the title does for its own Quit: hide the menu, open a
 * full-screen question the menu owns, note what a yes means. */
int quit_menu_choice(void)
{
    GuestRegs r;
    uint32_t menu, popup, old, size = FULL_POPUP_SIZE;

    if (!quit_menu_mode() || MEM32(MEM32(g_esp + 4) + 4) != ENTRY_ID)
        return 0;
    regs_save(&r);
    menu = g_ecx - STATE_INPUT;

    popup = CDECL1(000594D0, size);
    if (!popup) {
        fprintf(stderr, "[QUIT] no memory for the question\n");
        return handled_ret4(&r);
    }
    {
        const uint32_t arg[2] = { NAME_FULL_POPUP, 2u };
        THISCALL(00094E60, popup, arg);
    }
    if (MEM32(MEM32(popup) + SLOT_SHOW) != 0x00196FE0u) {
        fprintf(stderr, "[QUIT] not the popup expected: vtable %08X\n", MEM32(popup));
        guest_delete(popup);
        return handled_ret4(&r);
    }

    CALL0(00097610, menu + STATE_INPUT);
    old = MEM32(menu + PAUSE_POPUP);
    if (old)
        guest_delete(old);
    MEM32(menu + PAUSE_POPUP) = popup;
    MEM32(popup + STATE_RESULT) = ANSWER_NONE;
    MEM32(menu + PAUSE_ACTION) = ACTION_QUIT_GAME;
    {
        const uint32_t arg[5] = { guest_string("QUIT GAME?"), guest_string(TEXT_LOST),
                                  guest_string("Exit"), guest_string("Cancel"), NAME_QUIT_RACE };
        THISCALL(00196FE0, popup, arg);
    }
    return handled_ret4(&r);
}

/* 0x1A1060 carries out the noted action (thiscall on the menu) when the
 * question was not cancelled. The caller deletes the popup afterwards. After
 * a cancel the title shows the menu and clears the action itself. */
int quit_menu_answer(void)
{
    GuestRegs r;
    uint32_t menu, popup;

    if (MEM32(g_esp + 4) != ACTION_QUIT_GAME)
        return 0;
    regs_save(&r);
    menu = g_ecx;
    popup = MEM32(menu + PAUSE_POPUP);
    if (popup && MEM32(popup + STATE_RESULT) == ANSWER_YES)
        quit_game("race", MEM32(menu + STATE_STACK));
    CALL0(000975F0, menu + STATE_INPUT);  /* as after a no */
    MEM32(menu + PAUSE_ACTION) = 0;
    return handled_ret4(&r);
}

/* ── Front end ─────────────────────────────────────────────── */

static uint32_t front_end_popup;          /* guest address of our open popup */
static int front_end_y;                   /* its third button was pressed */

/* The pad of an input event, or 0. */
static uint32_t event_pad(uint32_t event)
{
    uint32_t index = MEM32(event + EVENT_PAD);
    if (MEM8(event + EVENT_OFF) || index > PAD_MERGED)
        return 0;
    if (MEM8(PADS_MERGED))
        index = PAD_MERGED;
    return PAD_FIRST + index * PAD_SIZE;
}

/* The button went down in this frame and nothing has used the press. */
static int pressed(uint32_t pad, uint32_t button)
{
    return pad && !MEM8(pad) && !MEM8(pad + PAD_USED(button))
        && MEM8(pad + PAD_DOWN(button));
}

/* Asks above `menu`, the top state, and runs frames until the answer is there.
 * With can_save the question has the third button. The popup is modal and lies
 * on the guest stack, as the main menu's own question before the title screen
 * (0x35AF80) does. Returns 0 when the frames ended with the popup open. */
static int front_end_ask(uint32_t menu, uint32_t stack, int can_save, const char *text,
                         uint32_t *answer)
{
    uint32_t sp = g_esp, popup = stack_room(POPUP_SIZE);
    {
        const uint32_t arg[2] = { NAME_CONFIRM_EXIT, 2u };
        THISCALL(000851C0, popup, arg);
    }
    MEM32(popup + STATE_RESULT) = ANSWER_NONE;
    if (can_save) {
        const uint32_t label[1] = { guest_string("Don't Save") }, icon[1] = { ICON_Y };
        THISCALL(00129BF0, popup + POPUP_THIRD, label);
        THISCALL(00275B00, popup + POPUP_THIRD + BUTTON_ICON, icon);
        CALL0(000975F0, popup + POPUP_THIRD);
    }
    front_end_popup = popup;
    front_end_y = 0;
    {
        const uint32_t arg[5] = { guest_string("Exit Game"), guest_string(text),
                                  guest_string(can_save ? "Save" : "Exit"),
                                  guest_string("Cancel"), NAME_EMPTY };
        THISCALL(00196C90, popup, arg);
    }
    CALL0(000960B0, menu);                /* frames, until the menu is on top again */
    front_end_popup = 0;

    /* The title stopped running frames before the popup was linked. */
    if (MEM32(stack + STACK_PENDING) == popup)
        MEM32(stack + STACK_PENDING) = 0;
    if (MEM32(popup + STATE_STACK)) {     /* still open: neither an answer nor ours to destroy */
        fprintf(stderr, "[QUIT] front end: the frames ended with the question open\n");
        return 0;
    }
    *answer = MEM32(popup + STATE_RESULT);
    if (*answer == ANSWER_THIRD && !front_end_y)
        *answer = ANSWER_NONE;            /* the title's popups also give it when their time is up */
    CALL0(00124080, popup + POPUP_BUTTONS);
    CALL0(00085100, popup);
    g_esp = sp;
    return 1;
}

/* What the title does itself where it saves outside its save message (0x370080):
 * one plain call that writes, signs and closes the files, no frame in between. */
static int save_profile(void)
{
    const uint32_t arg[1] = { 1u };
    uint32_t profile = CALL0(00077AC0, PROFILES), ok;
    if (!profile)
        return 0;
    ok = THISCALL(00079610, profile, arg) & 0xFFu;
    CALL0(000777F0, profile);
    fprintf(stderr, "[QUIT] front end: the profile was %s\n", ok ? "saved" : "NOT saved");
    return ok != 0;
}

/* 0x1988A0, the shared input handler of the full-screen menus: this = menu +
 * 0x28, the event. In the six menus below Start did what A does; now it asks. */
int quit_menu_front_end(void)
{
    GuestRegs r;
    const char *why, *text;
    uint32_t menu = g_ecx - STATE_INPUT, pad, stack, answer;
    int can_save;

    if (!quit_menu_mode())
        return 0;
    switch (MEM32(menu)) {
    case 0x004AA16Cu:   /* CUIMainMenu */
    case 0x004B2BB4u:   /* CUICareerMenu */
    case 0x004AC264u:   /* CUIOptionsMenu */
    case 0x004B55DCu:   /* CUICareerGarage */
    case 0x004BC234u:   /* CUIScoreboardsMain */
    case 0x004A40C4u:   /* CUIDrivatarMenu */
        break;
    default:
        return 0;
    }
    pad = event_pad(MEM32(g_esp + 4));
    if (!pressed(pad, BUTTON_START) || !MEM8(RUN_FLAG) || front_end_popup)
        return 0;
    stack = MEM32(menu + STATE_STACK);
    why = states_refused(stack, 1);
    if (!why && (MEM32(stack + STACK_TOP) != menu || MEM32(stack + STACK_PENDING)))
        why = "the menu is not on top";
    if (why) {
        fprintf(stderr, "[QUIT] front end: no question, %s\n", why);
        return 0;
    }

    regs_save(&r);
    MEM8(pad + PAD_USED(BUTTON_START)) = 1;
    can_save = MEM32(PROFILES + PROFILE_CURRENT) != 0 && !MEM8(NO_SAVING);
    text = can_save ? TEXT_SAVE : TEXT_LOST;
    while (front_end_ask(menu, stack, can_save, text, &answer)) {
        if (answer == ANSWER_YES && can_save) {
            why = exit_refused(stack);
            if (why) {
                fprintf(stderr, "[QUIT] front end: not now, %s\n", why);
                break;
            }
            if (!save_profile()) {
                if (exit_refused(stack))
                    break;
                text = TEXT_NOT_SAVED;
                continue;
            }
            quit_game("front end", stack);
        } else if (answer == ANSWER_YES || (answer == ANSWER_THIRD && can_save)) {
            quit_game("front end, without saving", stack);
        }
        break;
    }
    return handled_ret4(&r);
}

/* 0x197420, the input handler of the popups: this = popup + 0x28, the event.
 * In our question Y presses the third button, not X as in the title's own, and
 * the Start that opened it does not also confirm it when pressed twice. */
int quit_menu_popup_input(void)
{
    const uint32_t arg[1] = { ANSWER_THIRD };
    uint32_t popup = g_ecx - STATE_INPUT, pad;
    GuestRegs r;

    if (!front_end_popup || popup != front_end_popup)
        return 0;
    pad = event_pad(MEM32(g_esp + 4));
    if (pressed(pad, BUTTON_START))
        MEM8(pad + PAD_USED(BUTTON_START)) = 1;
    if (pressed(pad, BUTTON_X))
        MEM8(pad + PAD_USED(BUTTON_X)) = 1;
    if (!pressed(pad, BUTTON_Y) || pressed(pad, BUTTON_A)      /* both: rather save */
        || !MEM8(popup + POPUP_THIRD + BUTTON_SHOWN))
        return 0;
    MEM8(pad + PAD_USED(BUTTON_Y)) = 1;
    front_end_y = 1;
    regs_save(&r);
    guest_call(MEM32(MEM32(popup) + SLOT_ANSWER), NULL, popup, arg, 1, 4);
    return handled_ret4(&r);
}
