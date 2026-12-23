/*
 * quit_menu.h - "Quit Game" in the title's own menus (quit_menu.c).
 *
 * One function per wrapper of recomp_manual.c, called at the entry of the
 * title's function with its registers and stack:
 *
 *     void sub_X(void) { if (!quit_menu_x()) sub_X_gen(); }
 *
 * 0: the title's function is to run; registers, esp and the x87 stack are as
 *    they were at the entry.
 * 1: handled; esp is past the return address and the arguments, eax is 0.
 */
#ifndef FORZA_QUIT_MENU_H
#define FORZA_QUIT_MENU_H

int quit_menu_append(void);      /* 0x1935E0: adds "Quit Game" to the pause menu; always 0 */
int quit_menu_choice(void);      /* 0x1A2110: the entry was chosen, ask */
int quit_menu_answer(void);      /* 0x1A1060: the question was answered */
int quit_menu_front_end(void);   /* 0x1988A0: Start in a front-end menu asks "Exit Game" */
int quit_menu_popup_input(void); /* 0x197420: that question: Y answers, Start and X do not */

#endif
