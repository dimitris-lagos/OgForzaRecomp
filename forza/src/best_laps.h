/*
 * best_laps.h - best laps of courses that were added to the title (best_laps.c).
 *
 * The title keeps them in six files of one saved game, one for each class, with a
 * row for each course (hotlapordinal). There are 27 rows; the title's courses
 * have 0 to 21. For a row behind the last one the title writes nothing, but it
 * reads all the same: the helper that looks for the row does nothing behind the
 * end of the file, so the page shows row 0, times of another course. And a row
 * says nothing about the course: with other courses added it is another one's.
 *
 * So a row from 22 on is never the title's here, whether or not the course has a
 * name: its times are kept in a file of ours in the same folder, by the name of
 * the course and the class (best_laps_file.h). The title's own functions still
 * sort the list of a board, keep ten and show them, and everything about its own
 * 22 courses runs on its own code. Only a new time goes into our file, into what
 * the file holds at that moment, never the list of a board: that list may have
 * been made when the file could not be read, or for another list of courses.
 * What cannot be written waits in memory for the next time it can.
 *
 * What an older program wrote into the title's files for an added course is taken
 * over once, each row as soon as it can be read and has exactly one course; our
 * file says which rows are still to come. The totals of a class go on counting what the title's files
 * hold; nothing else reads them for these rows, and nothing writes them.
 *
 * Without such a course nothing is done, and no file is made.
 */
#ifndef FORZA_BEST_LAPS_H
#define FORZA_BEST_LAPS_H

#include <stdint.h>

/* Each of these stands for the title's function, or runs before it; `original`
 * is the lifted one. Registers and stack are as the title's caller left them. */

/* 0x32E1A0 GetBoard(base, kind, row), before it runs: an added course gets a key of its own. */
void best_laps_key(void);

/* 0x9A7A0, the constructor of a board that is kept on this console: 1 when it was made here. */
int best_laps_make(void);

/* 0x9AA60, a time for such a board. */
void best_laps_add(void (*original)(void));

/* 0xA2340, which takes the result of a race to its boards. */
void best_laps_store(void (*original)(void));

#endif
