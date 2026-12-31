/*
 * pc_settings_menu.c - "PC Settings" in the title's own menus.
 *
 * The settings of the start window as a menu inside the game: the runtime draws
 * it over the picture and changes the settings (settings_menu.h). Here is what
 * leads to it:
 *
 *   - "PC Settings" in the front end's Options menu, above "Credits", and in the
 *     pause menu of a race above "Quit Game". The title's menu stays where it
 *     is, under ours, and goes on running;
 *   - the pad, which the menu gets instead of the title while it is open;
 *   - the start again for settings that need one. From the front end the
 *     profile is saved first, as "Save" in the exit question does
 *     (quit_menu.c); from a paused race nothing is saved.
 *
 * FZ_PC_SETTINGS=0: the title's own menus.
 *
 * Called from the wrappers in recomp_manual.c (pc_settings_menu.h), on the
 * guest thread that runs the menus. The addresses are those of the v1.0
 * executable.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define GUEST_MENU_LOG "[PC-SETTINGS]"
#include "guest_menu.h"
#include "launcher.h"
#include "recomp_log.h"
#include "settings_menu.h"
#include "pc_settings_menu.h"

extern void sub_001981A0(void);   /* full-screen menu, add an item: (label, text, picture, message, byte) */

#define ENTRY_ID          0x1000u       /* free among the ids of the Options and the pause menu */
#define ENTRY_LABEL       "PC Settings"
#define ENTRY_TEXT        "Graphics, sound, controls and more"
#define ENTRY_PICTURE     4u            /* a screen: in the Options' pictures, used by no entry */

#define OPTIONS_ITEMS     0x1D10u       /* the Options menu's items, a pointer array */
#define OPTIONS_OWN       6u            /* entries the title gives it: as many as the menu shows at once */
#define ENTRY_PLACE       5u            /* ours among them: seen without scrolling */
#define OPTIONS_MESSAGE   0x28u         /* in such an item: its message */

static int pc_settings_on(void)
{
    static int on = -1;
    if (on < 0) {
        const char *e = getenv("FZ_PC_SETTINGS");
        on = !(e && !strcmp(e, "0"));
    }
    return on;
}

/* ── Opening ───────────────────────────────────────────────── */

/* The title's menu ours was opened from. */
static struct {
    uint32_t menu, vtable, stack;
    int save;                             /* save the profile before starting again */
} from;

static void open_settings(uint32_t menu, int can_save)
{
    if (fz_tape_playing()) {
        /* What was pressed in the menu is not on the tape, so nothing on it
         * would close the menu again. */
        fprintf(stderr, "[PC-SETTINGS] not while a tape plays\n");
        return;
    }
    if (!settings_menu_open(can_save)) {
        fprintf(stderr, "[PC-SETTINGS] the menu cannot open\n");
        return;
    }
    from.menu = menu;
    from.vtable = MEM32(menu);
    from.stack = MEM32(menu + STATE_STACK);
    from.save = can_save;
    fprintf(stderr, "[PC-SETTINGS] opened from the %s\n",
            from.vtable == VT_PAUSE_MENU ? "pause menu" : "Options menu");
}

/* ── Options menu ──────────────────────────────────────────── */

/* The last item of the list goes to our place, those behind it one further. */
static void entry_to_its_place(uint32_t items)
{
    uint32_t data = MEM32(items + ARRAY_DATA), n = MEM32(items + ARRAY_COUNT), item;
    if (n <= ENTRY_PLACE + 1u)
        return;
    item = MEM32(data + --n * 4u);
    for (; n > ENTRY_PLACE; n--)
        MEM32(data + n * 4u) = MEM32(data + (n - 1u) * 4u);
    MEM32(data + ENTRY_PLACE * 4u) = item;
}

/* The constructor (0x15A2F0) is done: eax = the menu. */
void pc_settings_options(void)
{
    GuestRegs r;
    uint32_t menu = g_eax, message, size = MESSAGE_SIZE;

    if (!pc_settings_on() || !menu || MEM32(menu) != VT_OPTIONS_MENU)
        return;
    regs_save(&r);
    message = CDECL1(000594D0, size);
    if (message) {
        uint32_t name = stack_room(16);
        memcpy((void *)XBOX_PTR(name), "PCSettingsMsg", 14);
        {
            const uint32_t arg[3] = { name, menu + STATE_INPUT, ENTRY_ID };
            THISCALL(00271B00, message, arg);
        }
        {
            const uint32_t arg[5] = { guest_string(ENTRY_LABEL), guest_string(ENTRY_TEXT),
                                      ENTRY_PICTURE, message, 0u };
            THISCALL(001981A0, menu, arg);
            entry_to_its_place(menu + OPTIONS_ITEMS);
        }
    } else {
        fprintf(stderr, "[PC-SETTINGS] no memory for the Options menu's entry\n");
    }
    regs_restore(&r);
}

/* The Options menu has a hidden entry of the title's own: its input handler
 * (0x15A5F0) adds it on a button, and only to a menu of six. At that test ours
 * is taken off the list, and goes back to its place afterwards. */
static uint32_t input_menu, input_item;

void pc_settings_input(void)
{
    const uint32_t menu = g_ecx - STATE_INPUT;
    input_item = 0;
    input_menu = pc_settings_on() && MEM32(menu) == VT_OPTIONS_MENU ? menu : 0;
}

/* 0x65E10 has said in al whether the button was pressed. */
void pc_settings_button(void)
{
    uint32_t items, data, item, message;
    if (!input_menu || !(g_eax & 0xFFu))
        return;
    items = input_menu + OPTIONS_ITEMS;
    if (MEM32(items + ARRAY_COUNT) != OPTIONS_OWN + 1u)
        return;
    data = MEM32(items + ARRAY_DATA);
    item = MEM32(data + ENTRY_PLACE * 4u);
    message = item ? MEM32(item + OPTIONS_MESSAGE) : 0;
    if (!message || MEM32(message + MESSAGE_ID) != ENTRY_ID)
        return;
    input_item = item;
    MEM32(data + ENTRY_PLACE * 4u) = MEM32(data + OPTIONS_OWN * 4u);
    MEM32(items + ARRAY_COUNT) = OPTIONS_OWN;
}

void pc_settings_input_done(void)
{
    GuestRegs r;
    if (input_item) {
        regs_save(&r);
        guest_array_append(input_menu + OPTIONS_ITEMS, input_item);
        entry_to_its_place(input_menu + OPTIONS_ITEMS);
        regs_restore(&r);
    }
    input_menu = input_item = 0;
}

/* 0x272B10 sends the message of the chosen entry (thiscall, no arguments). The
 * Options menu itself listens to none. */
int pc_settings_message(void)
{
    uint32_t message = g_ecx, target, menu;

    if (MEM32(message + MESSAGE_ID) != ENTRY_ID || !pc_settings_on())
        return 0;
    target = MEM32(message + MESSAGE_TARGET);
    menu = target - STATE_INPUT;
    if (target < STATE_INPUT || (menu & 3u) || !fz_guest_range_ok(menu, STATE_SIZE)
        || MEM32(menu) != VT_OPTIONS_MENU)
        return 0;
    open_settings(menu, MEM32(PROFILES + PROFILE_CURRENT) != 0 && !MEM8(NO_SAVING));
    g_eax = 0;
    g_esp += 4;
    return 1;
}

/* ── Pause menu ────────────────────────────────────────────── */

/* At the entry of 0x1935E0, before quit_menu_append adds its own. */
void pc_settings_append(void)
{
    GuestRegs r;

    if (!pc_settings_on() || !pause_menu_built())
        return;
    regs_save(&r);
    if (!pause_menu_entry(g_esi, ENTRY_LABEL, "PCSettingsMsg", ENTRY_ID))
        fprintf(stderr, "[PC-SETTINGS] no memory for the pause menu's entry\n");
    regs_restore(&r);
}

/* 0x1A2110 runs the chosen entry: this = menu + 0x28, [arg + 4] = its id. */
int pc_settings_choice(void)
{
    GuestRegs r;

    if (MEM32(MEM32(g_esp + 4) + 4) != ENTRY_ID || !pc_settings_on())
        return 0;
    regs_save(&r);
    open_settings(g_ecx - STATE_INPUT, 0);
    return handled_ret4(&r);
}

/* ── Starting again ────────────────────────────────────────── */

/* Is the menu ours was opened from still among the title's states? It holds
 * what a save would write; after it, the player is somewhere else. */
static int still_there(void)
{
    uint32_t state;
    int n;
    if ((from.stack & 3u) || !fz_guest_range_ok(from.stack, STACK_PENDING + 4u))
        return 0;
    state = MEM32(from.stack + STACK_TOP);
    for (n = 0; state && n < STATES_MAX; n++) {
        if ((state & 3u) || !fz_guest_range_ok(state, STATE_SIZE))
            return 0;
        if (state == from.menu)
            return MEM32(state) == from.vtable;
        state = MEM32(state + STATE_BELOW);
    }
    return 0;
}

void pc_settings_frame(void)
{
    static int wanted;
    static const char *said;              /* the reason in the log already */
    const char *why;

    if (!wanted) {
        if (!settings_menu_restart_wanted())
            return;
        wanted = 1;
        said = NULL;
    }
    if (!still_there()) {
        fprintf(stderr, "[PC-SETTINGS] not starting again: the menu it was asked from is closed\n");
        wanted = 0;
        return;
    }
    why = exit_refused(from.stack);
    if (why) {                            /* a save of the title's: the next frames ask again */
        if (why != said)
            fprintf(stderr, "[PC-SETTINGS] starting again waits: %s\n", why);
        said = why;
        return;
    }
    if (from.save) {
        GuestRegs r;
        int ok;
        regs_save(&r);
        ok = save_profile();
        regs_restore(&r);
        if (!ok) {
            fprintf(stderr, "[PC-SETTINGS] not starting again: the profile is not saved\n");
            wanted = 0;
            return;
        }
        from.save = 0;
        if (exit_refused(from.stack))
            return;
    }
    wanted = 0;
    fprintf(stderr, "[PC-SETTINGS] starting again\n");
    recomp_log_flush();                   /* 2 s at most */
    recomp_launcher_restart();
    fprintf(stderr, "[PC-SETTINGS] could not start again, the game goes on\n");
}

/* ── The pad ───────────────────────────────────────────────── */

/* XINPUT_STATE: a packet number, then the pad: buttons (2 bytes), eight analog
 * buttons (a byte each), four stick axes (2 bytes each). */
#define PAD_BYTES 18u
#define PAD_WORDS 9
#define PADS      4

typedef struct {
    uint32_t handle;                      /* 0: free */
    uint32_t packet, add;                 /* the last number given; ours minus the pad's */
    int at_rest;
} PadSeen;
static PadSeen pads[PADS];
static uint32_t player;                   /* the pad that was used last, the menu's */
static int taken;

static PadSeen *pad_seen(uint32_t handle)
{
    int k;
    for (k = 0; k < PADS && pads[k].handle; k++)
        if (pads[k].handle == handle)
            return &pads[k];
    if (k == PADS)                        /* plugged in and out many times */
        k = 0;
    memset(&pads[k], 0, sizeof pads[k]);
    pads[k].handle = handle;
    return &pads[k];
}

/* Something is pressed, or a stick is well off its middle. */
static int in_use(const uint16_t *pad)
{
    const uint8_t *analog = (const uint8_t *)(pad + 1);
    int k;
    if (pad[0])
        return 1;
    for (k = 0; k < 8; k++)
        if (analog[k] > 0x30)
            return 1;
    for (k = 5; k < PAD_WORDS; k++)
        if ((int16_t)pad[k] > 16000 || (int16_t)pad[k] < -16000)
            return 1;
    return 0;
}

int pc_settings_pad(uint32_t handle, uint32_t state)
{
    uint16_t pad[PAD_WORDS];
    PadSeen *seen = pad_seen(handle);
    int k;

    for (k = 0; k < PAD_WORDS; k++)
        pad[k] = MEM16(state + 4u + 2u * (uint32_t)k);
    if (!player || (!taken && !settings_menu_is_open() && in_use(pad)))
        player = handle;
    if (handle == player)
        taken = settings_menu_pad((const struct XBOX_GAMEPAD *)pad);
    else if (settings_menu_is_open())     /* opened since the player's pad was read */
        taken = 1;

    /* The number moves once when the pad comes to rest and once when the title
     * has it back; in between nothing changed. */
    if (taken) {
        if (!seen->at_rest)
            seen->packet = MEM32(state) + seen->add + 1u;
        seen->at_rest = 1;
        MEM32(state) = seen->packet;
        memset((void *)XBOX_PTR(state + 4u), 0, PAD_BYTES);
        return 1;
    }
    if (seen->at_rest)
        seen->add = seen->packet + 1u - MEM32(state);
    seen->at_rest = 0;
    MEM32(state) += seen->add;
    return 0;
}

void pc_settings_pad_gone(uint32_t handle)
{
    if (handle == player)
        player = 0;
}
