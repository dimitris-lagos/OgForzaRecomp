/*
 * guest_menu.h - what the port's additions to the title's own menus share
 * (quit_menu.c, pc_settings_menu.c): calls into the title, its strings, lists
 * and state stack, whether a save is under way, and the save itself.
 *
 * Functions, not a library: each file has its own copy, and names itself in
 * the run log with GUEST_MENU_LOG, defined before this is included. The
 * addresses are those of the v1.0 executable. The lift keeps only the names
 * that recomp_manual.c mentions: whatever is called here is listed there too.
 */
#ifndef FORZA_GUEST_MENU_H
#define FORZA_GUEST_MENU_H

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "recomp_types.h"
#include "recomp_manual_memory.h"
#include "guest_range.h"

/* ── The title's functions ─────────────────────────────────── */

extern void sub_000594D0(void);   /* cdecl (size): allocate on the title's heap, 0 on failure */
extern void sub_0007C8F0(void);   /* pointer array: (capacity) */
extern void sub_00271B00(void);   /* menu message: (name, target, id) */
extern void sub_001298E0(void);   /* menu item: (label, text, message, byte) */
extern void sub_00077AC0(void);   /* the current profile, one reference more; 0: none */
extern void sub_000777F0(void);   /* give a reference to a profile back */
extern void sub_00079610(void);   /* save a profile with its garage: (1); al: it worked */

/* ── The title's data ──────────────────────────────────────── */

#define RUN_FLAG          0x0059299Eu   /* byte: frames are being run */
#define OPEN_SAVE_STREAMS 0x005E5BF0u   /* save streams alive */

#define PROFILES          0x0058E2A0u   /* the owner of the current profile ... */
#define PROFILE_CURRENT   0x1A44u       /* ... which it keeps here */
#define NO_SAVING         0x005881B1u   /* byte: 0x79610 reports success without writing */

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
#define VT_OPTIONS_MENU   0x004AC264u   /* CUIOptionsMenu, in the front end */
#define VT_SAVE_HANDLER   0x004C0DC4u   /* SaveLoad::Handler */
#define VT_SAVE_SPACE     0x004C0BBCu   /* FreeSaveGameSpace */
#define VT_SAVE_MESSAGE   0x004C0D14u   /* TaskMessagePopup, the "do not switch off" one */
#define VT_SAVE_REPLAY    0x004BE8A4u   /* CSavingReplayPopup */

/* Pointer array: +4 data, +8 capacity (31 bits), +0xC count. */
#define ARRAY_DATA        0x04u
#define ARRAY_CAPACITY    0x08u
#define ARRAY_COUNT       0x0Cu

/* PauseMenu */
#define PAUSE_LIST        0x270u        /* the list widget ... */
#define LIST_ARRAY        0xE0u         /* ... its items, a pointer array */
#define PAUSE_LIST_DONE   0x001A1F14u   /* return address of the constructor's last list call */

#define ITEM_SIZE         0x2Cu
#define MESSAGE_SIZE      0x20u
#define MESSAGE_TARGET    0x18u         /* the receiver: a menu + STATE_INPUT */
#define MESSAGE_ID        0x1Cu

/* ── Calls into the title ──────────────────────────────────── */

typedef struct {
    uint32_t a, c, d, b, si, di, sp, bp, seh_bp, flags;
    int df, fp_cmp, fp_top;
    uint16_t fp_cc;
    double fp[8];
    RecompXmm x[8];
} GuestRegs;

static __inline void regs_save(GuestRegs *r)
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

static __inline void regs_restore(const GuestRegs *r)
{
    if (g_fp_top != r->fp_top)
        fprintf(stderr, GUEST_MENU_LOG " x87 stack: top %d, was %d\n", g_fp_top, r->fp_top);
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
static __inline int handled_ret4(const GuestRegs *r)
{
    regs_restore(r);
    g_eax = 0;
    g_esp += 8;
    return 1;
}

/* Every call of the title from here. `popped` is what the callee's own ret
 * takes off besides the return address (0: cdecl). */
static __inline uint32_t guest_call(uint32_t va, void (*fn)(void), uint32_t self,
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
        fprintf(stderr, GUEST_MENU_LOG " %08X: esp %08X after the call, expected %08X\n",
                va, g_esp, sp - 4u * args + popped);
    g_esp = sp;
    return g_eax;
}

#define CALL0(va, self)      guest_call(0x##va##u, sub_##va, (self), NULL, 0, 0)
#define THISCALL(va, self, arg) \
    guest_call(0x##va##u, sub_##va, (self), (arg), \
               (uint32_t)(sizeof(arg) / sizeof(arg)[0]), (uint32_t)sizeof(arg))
#define CDECL1(va, a)        guest_call(0x##va##u, sub_##va, 0u, &(a), 1, 0)

/* Room on the guest stack; regs_restore gives it back. */
static __inline uint32_t stack_room(uint32_t bytes)
{
    g_esp = (g_esp - bytes) & ~3u;
    return g_esp;
}

/* A string object of the title (16 bytes: UTF-16 text, second buffer, string
 * table, entry) with a text of ours. Every receiver copies the text, so both
 * live on the guest stack and are never handed to the title's destructor. */
static __inline uint32_t guest_string(const char *text)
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

/* ── Lists ─────────────────────────────────────────────────── */

/* One pointer more, behind the others. A full array grows as in the title's
 * own code (0x1A1EA2); like there, the title does not survive a heap too full
 * for that. */
static __inline void guest_array_append(uint32_t array, uint32_t item)
{
    uint32_t count = MEM32(array + ARRAY_COUNT);
    if ((int32_t)(MEM32(array + ARRAY_CAPACITY) << 1) >> 1 < (int32_t)(count + 1u)) {
        const uint32_t arg[1] = { count + 1u };
        THISCALL(0007C8F0, array, arg);
    }
    MEM32(MEM32(array + ARRAY_DATA) + count * 4u) = item;
    MEM32(array + ARRAY_COUNT) = count + 1u;
}

/* 0x1935E0 selects an entry of a list. The constructor of the pause menu calls
 * it once, when all its entries are in the list: at its entry, is it that call? */
static __inline int pause_menu_built(void)
{
    return MEM32(g_esp) == PAUSE_LIST_DONE && g_ecx == g_esi + PAUSE_LIST
        && MEM32(g_esi) == VT_PAUSE_MENU;
}

/* An entry behind those of the pause menu. Choosing it calls 0x1A2110 with the
 * message, whose id is `id`.
 *
 * The item and its message are one block of the title's heap. The list frees
 * an item with one call on its address and does not touch the message, so the
 * block goes with the menu. Returns 0 without memory. */
static __inline int pause_menu_entry(uint32_t menu, const char *label, const char *message_name,
                                     uint32_t id)
{
    uint32_t size = ITEM_SIZE + MESSAGE_SIZE, block = CDECL1(000594D0, size), message, name;
    if (!block)
        return 0;
    message = block + ITEM_SIZE;
    name = stack_room((uint32_t)strlen(message_name) + 1u);
    memcpy((void *)XBOX_PTR(name), message_name, strlen(message_name) + 1u);
    {
        const uint32_t arg[3] = { name, menu + STATE_INPUT, id };
        THISCALL(00271B00, message, arg);
    }
    {
        const uint32_t arg[4] = { guest_string(label), guest_string(""), message, 0u };
        THISCALL(001298E0, block, arg);
    }
    guest_array_append(menu + PAUSE_LIST + LIST_ARRAY, block);
    return 1;
}

/* ── The state stack, and whether the program may end ──────── */

/* Why not, or NULL: a save (or, with no_pause, a pause menu) is among the
 * states, or the stack is not what it should be. */
static __inline const char *states_refused(uint32_t stack, int no_pause)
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

static __inline const char *exit_refused(uint32_t stack)
{
    const char *why;
    if (!MEM8(RUN_FLAG))
        return "the title is shutting down";
    why = states_refused(stack, 0);
    if (!why && MEM32(OPEN_SAVE_STREAMS))
        why = "a save stream is open";
    return why;
}

/* What the title does itself where it saves outside its save message (0x370080):
 * one plain call that writes, signs and closes the files, no frame in between. */
static __inline int save_profile(void)
{
    const uint32_t arg[1] = { 1u };
    uint32_t profile = CALL0(00077AC0, PROFILES), ok;
    if (!profile)
        return 0;
    ok = THISCALL(00079610, profile, arg) & 0xFFu;
    CALL0(000777F0, profile);
    fprintf(stderr, GUEST_MENU_LOG " front end: the profile was %s\n", ok ? "saved" : "NOT saved");
    return ok != 0;
}

#endif
