/*
 * best_laps.c - best laps of added courses, by name (best_laps.h says why).
 *
 * All of this runs on the title's main thread, as its boards do.
 * The addresses are those of the v1.0 executable.
 */
#include <windows.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "recomp_types.h"
#include "recomp_manual_memory.h"
#include "kernel.h"
#include "best_laps.h"
#include "best_laps_file.h"

/* ── The title's functions ─────────────────────────────────── */

extern void sub_00034180(void);   /* string table (id): text */
extern void sub_000594D0(void);   /* cdecl (size): allocate on the title's heap, 0 on failure */
extern void sub_00072110(void);   /* entry of a board: constructor */
extern void sub_0007AEF0(void);   /* saved profile: open it, its folder goes to +0x144; 0: not there */
extern void sub_0007B0A0(void);   /* saved profiles: how many */
extern void sub_0007B880(void);   /* saved profiles: constructor (which kind) */
extern void sub_00099CF0(void);   /* board: constructor of the base class (key, base, kind, row) */
extern void sub_0009A6F0(void);   /* list of entries: add a copy at the end (entry) */
extern void sub_0009A7A0(void);   /* board on this console: constructor (key, base, kind, row) */
extern void sub_0009AA60(void);   /* board on this console: a time (result) */
extern void sub_0009AE90(void);   /* result: constructor */
extern void sub_000C4180(void);   /* saved profiles: destructor */
extern void sub_00275B00(void);   /* text: take another's (text) */
extern void sub_00275B70(void);   /* text: constructor (UTF-16) */
extern void sub_002753B0(void);   /* text: destructor */
extern void sub_0032E1A0(void);   /* boards: one of them (base, kind, row) */
extern void sub_00331220(void);   /* the boards */

/* ── The title's data ──────────────────────────────────────── */

#define LOCAL             100000u       /* base of the boards on this console; 0: Xbox Live */
#define TITLE_COURSES     22u           /* rows of the title's own courses */
#define ADDED             1000000u      /* in the key of a board of an added course */

#define COURSES           0x00590500u   /* +4 records, +0xC how many */
#define COURSE_SIZE       0xDC4u
#define COURSE_ROW        0x004u
#define COURSE_NAME       0xA96u

#define SAVE_KIND         5u
#define SAVE_FOLDER       0x144u
#define FOLDER_MOST       0x104u

#define BOARD_VTABLE      0x00495EF0u
#define BOARD_BASE        0x04u
#define BOARD_KIND        0x08u
#define BOARD_ROW         0x0Cu
#define BOARD_KEY         0x10u
#define BOARD_LIST        0x18u         /* of entries: +4 head, +8 how many */
#define BOARD_HEAD        0x1Cu
#define BOARD_COUNT       0x20u
#define BOARD_SIZE        0x24u
#define BOARD_DESTRUCTOR  0x30u         /* in the vtable; (1: free the board too) */
#define FREE              0x00059560u   /* cdecl (memory), found by its address */

#define NODE_SIZE         0x380u        /* +0 next, +4 the one before, +8 entry */
#define NODE_ENTRY        0x08u
#define ENTRY_SIZE        0x378u
#define ENTRY_SCORE       0x14u
#define ENTRY_CAR         0x18u
#define ENTRY_NAME        0x1Cu         /* text: +0 characters, or +8 string table and +0xC id */

#define RESULT_SIZE       0x2A0u
#define RESULT_SCORE      0x18u
#define RESULT_CAR        0x20u
#define RESULT_NAME       0x208u

#define STORE_NAME        0x24u         /* what 0xA2340 makes */
#define STORE_SCORE       0x34u
#define STORE_CLASS       0x38u
#define STORE_CAR         0x3Cu

static const uint32_t kind_of_class[6] = { 5300u, 5200u, 5100u, 5000u, 5400u, 5500u };  /* A B C D S R */
#define OUR_FILE          "BestLapsByName"

/* ── Calls into the title ──────────────────────────────────── */

static uint32_t guest_call(void (*fn)(void), uint32_t self, const uint32_t *a, uint32_t n)
{
    const uint32_t sp = g_esp, bp = g_ebp, seh_bp = g_seh_ebp;
    while (n-- > 0)
        PUSH32(g_esp, a[n]);
    PUSH32(g_esp, 0u);                  /* return address slot */
    g_ecx = self;
    fn();
    g_esp = sp;                         /* whoever takes the arguments off */
    g_ebp = bp;                         /* a lifted callee may leave its own frame in them */
    g_seh_ebp = seh_bp;
    return g_eax;
}

static void *at(uint32_t address) { return (void *)XBOX_PTR(address); }
static uint32_t call0(void (*fn)(void), uint32_t self) { return guest_call(fn, self, NULL, 0); }
static uint32_t call1(void (*fn)(void), uint32_t self, uint32_t a) { return guest_call(fn, self, &a, 1); }

static uint32_t call_at(uint32_t address, uint32_t self, uint32_t a)
{
    recomp_func_t fn = recomp_lookup_manual(address);
    if (!fn)
        fn = recomp_lookup(address);
    return fn ? call1(fn, self, a) : 0;
}

/* The title's lists do not check what they allocate: is there room for one more entry? */
static int room_for_entry(void)
{
    const uint32_t node = call1(sub_000594D0, 0u, NODE_SIZE);
    if (node)
        call_at(FREE, 0u, node);
    return node != 0;
}

/* Room on the title's stack below all that is in use; the caller puts g_esp back. */
static uint32_t guest_room(uint32_t size)
{
    g_esp = (g_esp - size) & ~15u;
    memset(at(g_esp), 0, size);
    return g_esp;
}

/* ── Courses and boards ────────────────────────────────────── */

static int lap_kind(uint32_t kind) { return kind >= 5000u && kind <= 5500u && kind % 100u == 0; }
static int is_added(uint32_t row) { return row >= TITLE_COURSES && row < ADDED; }
static int courses_loaded(void) { return MEM32(COURSES + 4u) && MEM32(COURSES + 0xCu) >= TITLE_COURSES; }

/* The name of the added course with this row; 0: none, or more than one has it. */
static int course_of_row(uint32_t row, char name[BL_NAME])
{
    const uint32_t first = MEM32(COURSES + 4u), n = MEM32(COURSES + 0xCu);
    uint32_t i, k, found = 0;
    name[0] = 0;
    if (!is_added(row) || !first)
        return 0;
    for (i = 0; i < n; i++) {
        const uint32_t course = first + i * COURSE_SIZE;
        if (MEM32(course + COURSE_ROW) != row)
            continue;
        found++;
        memset(name, 0, BL_NAME);
        for (k = 0; k < BL_NAME - 1u && (name[k] = (char)MEM8(course + COURSE_NAME + k)) != 0; k++)
            ;
        if (k == BL_NAME - 1u)
            name[0] = 0;                /* too long: no name rather than half of one */
    }
    if (found != 1)
        name[0] = 0;
    return name[0] != 0;
}

static uint32_t added_row(uint32_t board)
{
    const uint32_t row = MEM32(board + BOARD_KEY) - MEM32(board + BOARD_BASE) - MEM32(board + BOARD_KIND);
    return MEM32(board + BOARD_BASE) == LOCAL && row >= ADDED ? row - ADDED : 0;
}

static uint32_t score_of(const uint8_t *entry) { uint32_t score; memcpy(&score, entry, 4u); return score; }

/* ── The file ──────────────────────────────────────────────── */

/* Times that are in no file yet. */
#define WAITING 256u
static struct {
    char     folder[FOLDER_MOST + 1u];  /* "": none was found; then the first one that is */
    char     course[BL_NAME];
    uint32_t kind;
    uint8_t  entry[BL_ENTRY];
    int      merged;                    /* it is in the table that is being written */
} waiting[WAITING];
static uint32_t n_waiting;

/* A state that lasts is said once, not for every board. */
static void say(int *said, const char *what)
{
    if (!*said)
        fprintf(stderr, "[LAPS] %s\n", what);
    *said = 1;
}
static int said_unreadable, said_waits, said_old;

/* The folder where the title keeps its boards: 0x7B880 with this kind lists the
 * saves that hold a Leaderboard file, and the title, too, takes the first. There
 * is one for the console, whoever plays. 0: none yet. */
static int boards_folder(char folder[FOLDER_MOST + 1u])
{
    const uint32_t sp = g_esp, saves = guest_room(16u);
    uint32_t i, save;
    folder[0] = 0;
    call1(sub_0007B880, saves, SAVE_KIND);
    if (call0(sub_0007B0A0, saves)) {
        save = MEM32(saves + 4u);
        if (call0(sub_0007AEF0, save) & 0xFFu) {
            for (i = 0; i < FOLDER_MOST - 1u && (folder[i] = (char)MEM8(save + SAVE_FOLDER + i)) != 0; i++)
                ;
            folder[i] = 0;
            if (i && folder[i - 1u] != '\\')
                strcat(folder, "\\");
        }
    }
    call0(sub_000C4180, saves);
    g_esp = sp;
    return folder[0] != 0;
}

static int host_file(const char *folder, const char *name, wchar_t host[MAX_PATH])
{
    char path[FOLDER_MOST + 40u];
    snprintf(path, sizeof path, "%s%s", folder, name);
    return xbox_translate_path(path, host, MAX_PATH);
}

/* Does the title read the same times there? It opens the file with the check of
 * its signature, and its board stays empty when that fails. */
static int title_agrees(uint32_t kind, uint32_t row, const uint8_t times[BL_ROW])
{
    const uint32_t sp = g_esp, a[4] = { LOCAL + kind + row, LOCAL, kind, row };
    uint32_t board, head, node, i, same = 1;
    if (!room_for_entry())
        return 0;
    board = guest_room(BOARD_SIZE);
    guest_call(sub_0009A7A0, board, a, 4);
    head = MEM32(board + BOARD_HEAD);
    if (!head) {
        g_esp = sp;
        return 0;
    }
    node = MEM32(head);
    for (i = 0; i < BL_ENTRIES && score_of(times + i * BL_ENTRY); i++) {
        if (node == head || MEM32(node + NODE_ENTRY + ENTRY_SCORE) != score_of(times + i * BL_ENTRY)) {
            same = 0;
            break;
        }
        node = MEM32(node);
    }
    call_at(MEM32(MEM32(board) + BOARD_DESTRUCTOR), board, 0u);
    g_esp = sp;
    return same && node == head;
}

/* What an older program wrote into the rows of the title's files that its own
 * courses do not use belongs to the courses which have these rows today. t->old
 * says which are still to be looked at; one that cannot be taken over now stays
 * there. To take one over twice changes nothing. */
static void take_over(const char *folder, BestLaps *t)
{
    static uint8_t rows[BL_OLD_ROWS][BL_ROW];
    char course[BL_OLD_ROWS][BL_NAME];
    int twice[BL_OLD_ROWS] = { 0 };
    uint32_t i, j, k;

    if (!courses_loaded())
        return;
    for (i = 0; i < BL_OLD_ROWS; i++) {
        course_of_row(BL_FIRST + i, course[i]);
        for (j = 0; j < i; j++)
            if (course[i][0] && !strcmp(course[i], course[j]))
                twice[i] = twice[j] = 1;    /* one course with two rows: whose times are they? */
    }
    for (k = 0; k < 6u; k++) {
        char name[32];
        wchar_t host[MAX_PATH];
        int state;
        if (!(t->old & (BL_OLD(k, BL_OLD_ROWS) - BL_OLD(k, 0))))
            continue;
        snprintf(name, sizeof name, "Leaderboard%u", LOCAL + kind_of_class[k]);
        state = host_file(folder, name, host) ? best_laps_title_rows(host, rows) : BL_UNREADABLE;
        if (state != BL_GOOD && state != BL_ABSENT)
            continue;
        for (i = 0; i < BL_OLD_ROWS; i++) {
            uint8_t *to;
            if (!(t->old & BL_OLD(k, i)))
                continue;
            if (state == BL_GOOD && score_of(rows[i])) {
                if (!course[i][0] || twice[i] || !title_agrees(kind_of_class[k], BL_FIRST + i, rows[i])
                        || !(to = best_laps_row(t, course[i], kind_of_class[k], 1)))
                    continue;
                for (j = 0; j < BL_ENTRIES && score_of(rows[i] + j * BL_ENTRY); j++)
                    best_laps_merge(to, rows[i] + j * BL_ENTRY);
                fprintf(stderr, "[LAPS] %s, board %u: the times of an older program are taken over\n", course[i], kind_of_class[k]);
            }
            t->old &= ~BL_OLD(k, i);
        }
    }
}

/* What there is to show now, and everything into the file that is not yet in it
 * and can be. The table is the caller's to free; its state says nothing here. */
static void load(BestLaps *t)
{
    char folder[FOLDER_MOST + 1u];
    wchar_t host[MAX_PATH];
    uint32_t i, n, old, merged = 0;
    int may_write = 0, changed = 0;

    memset(t, 0, sizeof *t);
    t->state = BL_UNREADABLE;
    if (boards_folder(folder) && host_file(folder, OUR_FILE, host)) {
        best_laps_read(host, t);
        if (t->state == BL_ABSENT)
            t->old = BL_OLD_ALL;
        if (t->state == BL_UNREADABLE)
            say(&said_unreadable, OUR_FILE " cannot be read now, or a newer program wrote it: it stays as it is");
        else {
            may_write = 1;
            said_unreadable = 0;
            old = t->old;
            if (old)
                take_over(folder, t);
            changed = t->old != old || (t->state == BL_ABSENT && courses_loaded());
            if (t->old && courses_loaded())
                say(&said_old, "times of an older program cannot be taken over yet (a file of the title, or no course): tried again later");
        }
    }
    for (i = 0; i < n_waiting; i++) {
        uint8_t *row;
        if (!waiting[i].folder[0])
            strcpy(waiting[i].folder, folder);
        waiting[i].merged = !strcmp(waiting[i].folder, folder)
                         && (row = best_laps_row(t, waiting[i].course, waiting[i].kind, 1)) != NULL;
        if (waiting[i].merged) {
            best_laps_merge(row, waiting[i].entry);
            merged++;
        }
    }
    if (!may_write || (!merged && !changed))
        return;
    if (!best_laps_write(host, t)) {
        say(&said_waits, OUR_FILE " cannot be written: new times wait in memory");
        return;
    }
    if (t->state == BL_DAMAGED)
        fprintf(stderr, "[LAPS] %s was damaged: a new one is made, the old one is beside it (.bad)\n", OUR_FILE);
    for (i = n = 0; i < n_waiting; i++)
        if (!waiting[i].merged)
            waiting[n++] = waiting[i];
    n_waiting = n;
    said_waits = 0;
}

static void keep(const char *course, uint32_t kind, const uint8_t entry[BL_ENTRY])
{
    const uint32_t ms = ~score_of(entry);
    BestLaps t;
    int waits;

    if (n_waiting == WAITING) {
        fprintf(stderr, "[LAPS] %s, board %u: a time is lost, too many wait for the file\n", waiting[0].course, waiting[0].kind);
        memmove(waiting, waiting + 1, (WAITING - 1u) * sizeof waiting[0]);
        n_waiting--;
    }
    memset(&waiting[n_waiting], 0, sizeof waiting[0]);
    strcpy(waiting[n_waiting].course, course);
    waiting[n_waiting].kind = kind;
    memcpy(waiting[n_waiting].entry, entry, BL_ENTRY);
    n_waiting++;
    load(&t);
    best_laps_free(&t);
    waits = n_waiting && waiting[n_waiting - 1u].kind == kind && !strcmp(waiting[n_waiting - 1u].course, course)
         && !memcmp(waiting[n_waiting - 1u].entry, entry, BL_ENTRY);
    fprintf(stderr, "[LAPS] %s, board %u: %u:%02u.%03u%s\n", course, kind, ms / 60000u, ms / 1000u % 60u, ms % 1000u,
            waits ? ", waits for the file" : "");
}

/* ── Around the title's functions ──────────────────────────── */

static int in_store;    /* 0xA2340 runs: the totals of a class ask for every row of the title's file */

void best_laps_key(void)
{
    const uint32_t row = MEM32(g_esp + 12u);
    if (MEM32(g_esp + 4u) == LOCAL && lap_kind(MEM32(g_esp + 8u)) && !in_store && is_added(row))
        MEM32(g_esp + 12u) = row + ADDED;
}

static void add_entry(uint32_t board, const uint8_t *from)
{
    const uint32_t sp = g_esp, entry = guest_room(ENTRY_SIZE), text = guest_room(16u), name = guest_room(32u);
    uint16_t car;
    memcpy(&car, from + 4u, 2u);
    call0(sub_00072110, entry);
    memcpy(at(entry + ENTRY_SCORE), from, 4u);
    MEM32(entry + ENTRY_CAR) = car;
    memcpy(at(name), from + 6u, 30u);
    call1(sub_00275B70, text, name);
    call1(sub_00275B00, entry + ENTRY_NAME, text);
    call0(sub_002753B0, text);
    call1(sub_0009A6F0, board + BOARD_LIST, entry);
    call0(sub_002753B0, entry + ENTRY_NAME);
    g_esp = sp;
}

int best_laps_make(void)
{
    const uint32_t board = g_ecx, sp = g_esp, base = MEM32(sp + 8u), row = MEM32(sp + 16u);
    uint32_t a[4], head, i;
    char course[BL_NAME];
    BestLaps t;

    if (base != LOCAL || row < ADDED)
        return 0;
    a[0] = MEM32(sp + 4u); a[1] = base; a[2] = MEM32(sp + 12u); a[3] = row - ADDED;
    head = call1(sub_000594D0, 0u, NODE_SIZE);
    if (head) {
        guest_call(sub_00099CF0, board, a, 4);
        MEM32(board) = BOARD_VTABLE;
        MEM32(board + BOARD_HEAD) = head;
        MEM32(board + BOARD_COUNT) = 0;
        MEM32(head) = MEM32(head + 4u) = head;
        if (course_of_row(a[3], course)) {
            const uint8_t *from;
            load(&t);
            from = best_laps_row(&t, course, a[2], 0);
            for (i = 0; from && i < BL_ENTRIES && score_of(from) && room_for_entry(); i++, from += BL_ENTRY)
                add_entry(board, from);
            best_laps_free(&t);
        }
        g_eax = board;
    } else {
        /* A list without a head cannot be used. 0x32E1A0, the only caller, has
         * allocated the board; without one it gives 0 and keeps nothing. */
        call_at(FREE, 0u, board);
        g_eax = 0;
    }
    g_esp = sp + 4u + 16u;
    return 1;
}

/* What the title's file would hold of a result (wcsncpy of 16, of which 15 are stored). */
static void entry_of_result(uint32_t result, uint8_t to[BL_ENTRY])
{
    const uint16_t car = MEM16(result + RESULT_CAR);
    const uint32_t name = result + RESULT_NAME;
    uint32_t text = MEM32(name), k;
    if (!text && MEM32(name + 8u))
        text = call1(sub_00034180, MEM32(name + 8u), MEM16(name + 12u));
    memset(to, 0, BL_ENTRY);
    memcpy(to, at(result + RESULT_SCORE), 4u);
    memcpy(to + 4u, &car, 2u);
    for (k = 0; text && k < 15u && MEM16(text + 2u * k); k++)
        memcpy(to + 6u + 2u * k, at(text + 2u * k), 2u);
}

/* The title's function puts the time into the list, keeps ten and writes the
 * row of its file, but not one behind the last: for an added course it gets
 * such a one, and only the list is left of what it does. */
void best_laps_add(void (*original)(void))
{
    const uint32_t board = g_ecx, sp = g_esp, row = added_row(board);
    uint8_t entry[BL_ENTRY];
    char course[BL_NAME];
    uint32_t eax;
    int named;

    if (!row) {
        original();
        return;
    }
    entry_of_result(MEM32(sp + 4u), entry);
    named = course_of_row(row, course);
    if (named && MEM32(board + BOARD_HEAD) && room_for_entry()) {
        MEM32(board + BOARD_ROW) = row + ADDED;
        g_ecx = board;
        original();
        MEM32(board + BOARD_ROW) = row;
    }
    g_esp = sp + 4u + 4u;
    eax = g_eax;
    if (!score_of(entry))
        ;                               /* no time */
    else if (named)
        keep(course, MEM32(board + BOARD_KIND), entry);
    else
        fprintf(stderr, "[LAPS] board %u, row %u: no course, or more than one, has this row; the time is not kept\n",
                MEM32(board + BOARD_KIND), row);
    g_eax = eax;
}

/* this: the object; (mode, id, name, name, score, class, car, row, user). Mode 1
 * is for laps. Without a row the title makes the object and is done with it, as
 * it is for every row behind the last. */
void best_laps_store(void (*original)(void))
{
    const uint32_t row = MEM32(g_esp + 32u);
    const int added = MEM32(g_esp + 4u) == 1u && is_added(row), outer = in_store;
    uint32_t store, sp, board, result, a[3];

    if (added)
        MEM32(g_esp + 32u) = 0xFFFFFFFFu;
    in_store = 1;
    original();
    in_store = 0;                       /* also within another one: this is a board of ours */
    store = g_eax;
    sp = g_esp;
    if (added && MEM32(store + STORE_CLASS) < 6u) {
        a[0] = LOCAL; a[1] = kind_of_class[MEM32(store + STORE_CLASS)]; a[2] = row;
        board = guest_call(sub_0032E1A0, call0(sub_00331220, 0u), a, 3);
        result = guest_room(RESULT_SIZE);
        call0(sub_0009AE90, result);
        MEM32(result) = 1u;
        MEM32(result + RESULT_SCORE) = MEM32(store + STORE_SCORE);
        MEM32(result + RESULT_CAR) = MEM32(store + STORE_CAR);
        call1(sub_00275B00, result + RESULT_NAME, store + STORE_NAME);
        if (board)
            call1(sub_0009AA60, board, result);
        else {                          /* no memory for the board: the time is kept all the same */
            uint8_t entry[BL_ENTRY];
            char course[BL_NAME];
            entry_of_result(result, entry);
            if (score_of(entry) && course_of_row(row, course))
                keep(course, a[1], entry);
        }
        call0(sub_002753B0, result + RESULT_NAME);
        g_esp = sp;
    }
    in_store = outer;
    g_eax = store;
}
