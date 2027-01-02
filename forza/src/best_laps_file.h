/*
 * best_laps_file.h - the file of best laps of courses that were added
 * (best_laps.h says what for). No guest memory here, only the host's files.
 *
 * One record for each course and class, found by the course's name, so neither
 * another order of the courses nor a course less gives a time to another one.
 * A record holds the 360 bytes of a row as the title's own files have it.
 *
 *   "FZBL", u32 version, u32 records, u32 CRC-32 of all that follows,
 *   u32 rows of an older program that are still to be taken over (BL_OLD)
 *   records: 64 bytes name, u32 kind of board, 360 bytes row
 */
#ifndef FORZA_BEST_LAPS_FILE_H
#define FORZA_BEST_LAPS_FILE_H

#include <stdint.h>
#include <wchar.h>

#define BL_NAME      64u
#define BL_ENTRIES   10u
#define BL_ENTRY     36u    /* u32 score (2^32 - 1 - ms, 0: none), u16 car, 15 characters of UTF-16 */
#define BL_ROW       (BL_ENTRIES * BL_ENTRY)
#define BL_MOST      4096u  /* records: far more than courses and classes */

/* A file of the title: version byte 3, the rows, 20 bytes signature. Its own courses have the rows before BL_FIRST. */
#define BL_TITLE_ROWS       27u
#define BL_TITLE_SIZE       (1u + BL_TITLE_ROWS * BL_ROW + 20u)
#define BL_FIRST            22u
#define BL_OLD_ROWS         (BL_TITLE_ROWS - BL_FIRST)
#define BL_OLD(class, i)    (1u << ((class) * BL_OLD_ROWS + (i)))   /* class 0 to 5, row BL_FIRST + i */
#define BL_OLD_ALL          0x3FFFFFFFu

typedef struct {
    char     course[BL_NAME];
    uint32_t kind;
    uint8_t  row[BL_ROW];
} BestLapsRecord;

/* What a file is. Only the first three say something about its contents. */
enum {
    BL_ABSENT,      /* there is none, and there never was one */
    BL_GOOD,
    BL_DAMAGED,     /* read from end to end, and wrong; or gone, with a damaged one kept beside it */
    BL_UNREADABLE   /* not now (in use, no memory, an error), or written by a newer program */
};

typedef struct {
    int             state;
    uint32_t        n;
    uint32_t        old;        /* BL_OLD of each row that is still to be taken over */
    BestLapsRecord *rec;
} BestLaps;

/* Returns the state; the table is empty unless it is BL_GOOD. A good <path>.new
 * beside a damaged file, or beside none, takes its place first. One that cannot be
 * read now is tried again for about a tenth of a second. */
int best_laps_read(const wchar_t *path, BestLaps *t);

/* Into <path>.new, which then takes the place of the file in one step, so there
 * is a whole file at any moment. A damaged one is copied to <path>.bad (.bad2 ..)
 * before. 0: not written, and the file is what it was. Not for BL_UNREADABLE. */
int best_laps_write(const wchar_t *path, const BestLaps *t);

/* The row of a course and class, or NULL; with `make` a new, empty one. */
uint8_t *best_laps_row(BestLaps *t, const char *course, uint32_t kind, int make);

/* A time into a row, as the title does it: the best first, behind those which
 * are as good, ten of them. One that is there already is not added. */
void best_laps_merge(uint8_t row[BL_ROW], const uint8_t entry[BL_ENTRY]);

/* The rows of a file of the title that its courses do not use. It is only read. */
int best_laps_title_rows(const wchar_t *path, uint8_t rows[BL_OLD_ROWS][BL_ROW]);

void best_laps_free(BestLaps *t);

#endif
