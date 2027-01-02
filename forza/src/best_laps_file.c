/*
 * best_laps_file.c - reads and writes the file of best_laps_file.h.
 */
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "best_laps_file.h"

#ifdef BL_REALLOC                       /* the test lets it fail */
void *BL_REALLOC(void *p, size_t size);
#else
#define BL_REALLOC realloc
#endif

#define VERSION    1u
#define TRIES      6
#define PAUSE_MS   20u
#define MOST_BAD   99

typedef struct { char magic[4]; uint32_t version, records, crc, old; } Header;
typedef char record_has_no_gaps[sizeof(BestLapsRecord) == BL_NAME + 4u + BL_ROW ? 1 : -1];
#define MOST_BYTES (sizeof(Header) + BL_MOST * sizeof(BestLapsRecord))

static uint32_t crc32_of(uint32_t old, const void *data, size_t size)
{
    const uint8_t *p = (const uint8_t *)data;
    uint32_t crc = 0xFFFFFFFFu ^ old;      /* as if the four bytes stood before the data */
    int bit;
    for (bit = 0; bit < 32; bit++)
        crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
    while (size--) {
        crc ^= *p++;
        for (bit = 0; bit < 8; bit++)
            crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
    }
    return ~crc;
}

void best_laps_free(BestLaps *t)
{
    free(t->rec);
    memset(t, 0, sizeof *t);
}

/* A whole file, whatever is in it: BL_GOOD, BL_ABSENT or BL_UNREADABLE. Of one
 * with more than `most` bytes, which none of these has, most + 1 are read. */
static int whole_once(const wchar_t *path, size_t most, uint8_t **data, size_t *size)
{
    const HANDLE h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                                 OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    LARGE_INTEGER bytes;
    DWORD got = 0;
    int state = BL_UNREADABLE;
    *data = NULL;
    *size = 0;
    if (h == INVALID_HANDLE_VALUE) {
        const DWORD why = GetLastError();
        return why == ERROR_FILE_NOT_FOUND || why == ERROR_PATH_NOT_FOUND ? BL_ABSENT : BL_UNREADABLE;
    }
    if (GetFileSizeEx(h, &bytes)) {
        const DWORD want = (uint64_t)bytes.QuadPart > most ? (DWORD)most + 1u : (DWORD)bytes.QuadPart;
        if ((*data = (uint8_t *)BL_REALLOC(NULL, want + 1u)) != NULL
                && ReadFile(h, *data, want, &got, NULL) && got == want) {
            *size = got;
            state = BL_GOOD;
        }
    }
    CloseHandle(h);
    if (state != BL_GOOD) {
        free(*data);
        *data = NULL;
    }
    return state;
}

static int whole(const wchar_t *path, size_t most, uint8_t **data, size_t *size)
{
    int state, n;
    for (n = 1; (state = whole_once(path, most, data, size)) == BL_UNREADABLE && n < TRIES; n++)
        Sleep(PAUSE_MS);
    return state;
}

static int read_one(const wchar_t *path, BestLaps *t)
{
    uint8_t *data;
    size_t size, rest;
    Header h;
    uint32_t i;
    int state = whole(path, MOST_BYTES, &data, &size);

    memset(t, 0, sizeof *t);
    if (state == BL_GOOD) {
        memset(&h, 0, sizeof h);
        memcpy(&h, data, size < sizeof h ? size : sizeof h);
        rest = size < sizeof h ? 0 : size - sizeof h;
        if (size < sizeof h || memcmp(h.magic, "FZBL", 4))
            state = BL_DAMAGED;
        else if (h.version > VERSION)
            state = BL_UNREADABLE;      /* whatever a newer program wrote behind it */
        else if (h.version != VERSION || h.records > BL_MOST || rest != h.records * sizeof(BestLapsRecord)
                 || crc32_of(h.old, data + sizeof h, rest) != h.crc)
            state = BL_DAMAGED;
        if (state == BL_GOOD) {
            memmove(data, data + sizeof h, rest);
            t->rec = (BestLapsRecord *)data;
            t->n = h.records;
            t->old = h.old;
            data = NULL;
            for (i = 0; i < t->n && state == BL_GOOD; i++)
                if (!t->rec[i].course[0] || t->rec[i].course[BL_NAME - 1u])
                    state = BL_DAMAGED;
            if (state != BL_GOOD)
                best_laps_free(t);
        }
        free(data);
    }
    t->state = state;
    return state;
}

static void beside(wchar_t to[MAX_PATH + 8], const wchar_t *path, const wchar_t *what, int n)
{
    if (n > 1)
        swprintf(to, MAX_PATH + 8, L"%ls%ls%d", path, what, n);
    else
        swprintf(to, MAX_PATH + 8, L"%ls%ls", path, what);
}

static int flushed(HANDLE h)
{
    const int good = h != INVALID_HANDLE_VALUE && FlushFileBuffers(h);
    if (h != INVALID_HANDLE_VALUE)
        CloseHandle(h);
    return good;
}

/* A copy of the damaged file under a name that is free; `to` is the name. */
static int keep_damaged(const wchar_t *path, wchar_t to[MAX_PATH + 8])
{
    int n;
    for (n = 1; n <= MOST_BAD; n++) {
        beside(to, path, L".bad", n);
        if (CopyFileW(path, to, TRUE)) {
            if (flushed(CreateFileW(to, GENERIC_WRITE, 0, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL)))
                return 1;
            DeleteFileW(to);
            return 0;
        }
        if (GetFileAttributesW(to) == INVALID_FILE_ATTRIBUTES)
            return 0;                   /* not because of the name */
    }
    return 0;
}

int best_laps_read(const wchar_t *path, BestLaps *t)
{
    wchar_t other[MAX_PATH + 8], bad[MAX_PATH + 8];
    int state = read_one(path, t);

    if ((state != BL_ABSENT && state != BL_DAMAGED) || wcslen(path) >= MAX_PATH)
        return state;
    beside(other, path, L".new", 1);
    if (state == BL_DAMAGED) {
        /* A new one may have been written and not have taken its place. It is the
         * only good one then, so it gets there before anything else is written. */
        state = read_one(other, t);
        if (state == BL_GOOD) {
            if (keep_damaged(path, bad)) {
                if (MoveFileExW(other, path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
                    return BL_GOOD;
                DeleteFileW(bad);
            }
            state = BL_UNREADABLE;
        } else if (state != BL_UNREADABLE)
            state = BL_DAMAGED;
        best_laps_free(t);
        t->state = state;
        return state;
    }
    /* best_laps_write() never leaves it like this, but something may have taken
     * the file away: what lies beside it says that there was one. */
    state = read_one(other, t);
    if (state == BL_GOOD && MoveFileExW(other, path, MOVEFILE_WRITE_THROUGH))
        return state;
    if (state == BL_GOOD || state == BL_UNREADABLE)
        state = BL_UNREADABLE;
    else {                              /* none, or the first one of all was cut off: that is no file yet */
        beside(other, path, L".bad", 1);
        state = GetFileAttributesW(other) != INVALID_FILE_ATTRIBUTES ? BL_DAMAGED
              : GetLastError() == ERROR_FILE_NOT_FOUND || GetLastError() == ERROR_PATH_NOT_FOUND ? BL_ABSENT : BL_UNREADABLE;
    }
    best_laps_free(t);
    t->state = state;
    return state;
}

uint8_t *best_laps_row(BestLaps *t, const char *course, uint32_t kind, int make)
{
    BestLapsRecord *more;
    uint32_t i;
    for (i = 0; i < t->n; i++)
        if (t->rec[i].kind == kind && !strcmp(t->rec[i].course, course))
            return t->rec[i].row;
    if (!make || t->n >= BL_MOST || !course[0] || strlen(course) >= BL_NAME)
        return NULL;
    if (!(more = (BestLapsRecord *)BL_REALLOC(t->rec, (t->n + 1u) * sizeof *more)))
        return NULL;
    t->rec = more;
    more += t->n++;
    memset(more, 0, sizeof *more);
    strcpy(more->course, course);
    more->kind = kind;
    return more->row;
}

void best_laps_merge(uint8_t row[BL_ROW], const uint8_t entry[BL_ENTRY])
{
    uint32_t score, there, i, place = BL_ENTRIES;
    memcpy(&score, entry, 4u);
    if (!score)
        return;
    for (i = 0; i < BL_ENTRIES; i++) {
        if (!memcmp(row + i * BL_ENTRY, entry, BL_ENTRY))
            return;
        memcpy(&there, row + i * BL_ENTRY, 4u);
        if (place == BL_ENTRIES && there < score)
            place = i;
    }
    if (place == BL_ENTRIES)
        return;
    memmove(row + (place + 1u) * BL_ENTRY, row + place * BL_ENTRY, (BL_ENTRIES - 1u - place) * BL_ENTRY);
    memcpy(row + place * BL_ENTRY, entry, BL_ENTRY);
}

int best_laps_write(const wchar_t *path, const BestLaps *t)
{
    const DWORD size = (DWORD)(t->n * sizeof(BestLapsRecord));
    wchar_t fresh[MAX_PATH + 8], bad[MAX_PATH + 8];
    Header h = { { 'F', 'Z', 'B', 'L' }, VERSION, 0, 0, 0 };
    HANDLE f;
    DWORD a = 0, b = 0;
    int good, kept = 0;

    if (wcslen(path) >= MAX_PATH || t->state == BL_UNREADABLE)
        return 0;
    beside(fresh, path, L".new", 1);
    h.records = t->n;
    h.old = t->old;
    h.crc = crc32_of(h.old, t->rec, size);
    f = CreateFileW(fresh, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE)
        return 0;
    good = WriteFile(f, &h, sizeof h, &a, NULL) && a == sizeof h && (!size || (WriteFile(f, t->rec, size, &b, NULL) && b == size));
    good = flushed(f) && good;
    if (good && t->state == BL_DAMAGED && GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES)
        good = kept = keep_damaged(path, bad);
    good = good && MoveFileExW(fresh, path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
    if (!good) {
        DeleteFileW(fresh);
        if (kept)
            DeleteFileW(bad);           /* the damaged one is still in its place */
    }
    return good;
}

int best_laps_title_rows(const wchar_t *path, uint8_t rows[BL_OLD_ROWS][BL_ROW])
{
    uint8_t *data;
    size_t size;
    int state = whole(path, BL_TITLE_SIZE, &data, &size);
    memset(rows, 0, BL_OLD_ROWS * BL_ROW);
    if (state == BL_GOOD) {
        if (size == BL_TITLE_SIZE && data[0] == 3)
            memcpy(rows, data + 1u + BL_FIRST * BL_ROW, BL_OLD_ROWS * BL_ROW);
        else
            state = BL_DAMAGED;
        free(data);
    }
    return state;
}
