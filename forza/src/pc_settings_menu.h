/*
 * pc_settings_menu.h - "PC Settings" in the title's own menus
 * (pc_settings_menu.c).
 *
 * One function per wrapper of recomp_manual.c. Those called at the entry of the
 * title's function follow quit_menu.h:
 * 0: the title's function is to run; registers and stack are as at the entry.
 * 1: handled; esp is past the return address and the arguments, eax is 0.
 */
#ifndef FORZA_PC_SETTINGS_MENU_H
#define FORZA_PC_SETTINGS_MENU_H

#include <stdint.h>

void pc_settings_options(void);       /* after 0x15A2F0: adds the entry to the Options menu */
void pc_settings_input(void);         /* before 0x15A5F0, the Options menu's input handler */
void pc_settings_input_done(void);    /* after it */
void pc_settings_button(void);        /* after 0x65E10, called from there */
int pc_settings_message(void);        /* 0x272B10: an entry's message is sent */
void pc_settings_append(void);        /* before 0x1935E0: adds the entry to the pause menu */
int pc_settings_choice(void);         /* 0x1A2110: a pause menu entry was chosen */

/* Before 0x500E0, once a frame: starts again when the player asked for it. */
void pc_settings_frame(void);

/* Every pad state the title is about to read: its XINPUT_STATE in guest memory
 * and the handle it was read from. While the menu has the pad, the state
 * becomes that of a pad at rest and the answer is 1. */
int pc_settings_pad(uint32_t handle, uint32_t state);
void pc_settings_pad_gone(uint32_t handle);     /* it did not answer */

/* recomp_manual.c: a recorded tape is playing. */
int fz_tape_playing(void);

#endif
