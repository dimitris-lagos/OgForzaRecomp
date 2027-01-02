/* Test of best_laps_file.c: the file alone, in the folder named as argument. */
#include <windows.h>
#include <direct.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "best_laps_file.h"

static int failures;
#define CHECK(c) do { if (!(c)) { failures++; printf("FAIL line %d: %s\n", __LINE__, #c); } } while (0)

static wchar_t path[MAX_PATH], fresh[MAX_PATH], bad[MAX_PATH], bad2[MAX_PATH], title[MAX_PATH];
static uint8_t whole[8192], spoiled[8192], got[8192];
static size_t size;

/* best_laps_file.c allocates with this (BL_REALLOC). */
static int refuse;
void *test_realloc(void *p, size_t n)
{
    if (refuse && !--refuse) return NULL;
    return (realloc)(p, n);
}

static int there(const wchar_t *p) { return GetFileAttributesW(p) != INVALID_FILE_ATTRIBUTES; }
static size_t load(const wchar_t *p, uint8_t *to, size_t room)
{
    FILE *f = _wfopen(p, L"rb");
    size_t n = f ? fread(to, 1, room, f) : 0;
    if (f) fclose(f);
    return n;
}
static void store(const wchar_t *p, const uint8_t *from, size_t n)
{
    FILE *f = _wfopen(p, L"wb");
    if (!f) { CHECK(!"a file of the test cannot be written"); return; }
    fwrite(from, 1, n, f); fclose(f);
}
static int is(const wchar_t *p, const uint8_t *want, size_t n) { return load(p, got, sizeof got) == n && !memcmp(got, want, n); }
static void none(void) { DeleteFileW(path); DeleteFileW(fresh); DeleteFileW(bad); DeleteFileW(bad2); }
static HANDLE hold(const wchar_t *p, DWORD share) { return CreateFileW(p, GENERIC_READ, share, NULL, OPEN_EXISTING, 0, NULL); }
static int state_of(const wchar_t *p, uint32_t *n)
{
    BestLaps t;
    const int state = best_laps_read(p, &t);
    CHECK(t.state == state);
    if (n) *n = t.n;
    best_laps_free(&t);
    return state;
}
/* Reads, adds a record with this name, writes. */
static int one_more(const char *name)
{
    BestLaps t;
    uint8_t *r;
    int good;
    best_laps_read(path, &t);
    r = best_laps_row(&t, name, 5500, 1);
    good = r && best_laps_write(path, &t);
    best_laps_free(&t);
    return good;
}
static DWORD WINAPI let_go(LPVOID h) { Sleep(40); CloseHandle(h); return 0; }

static void entry(uint8_t *to, uint32_t ms, uint8_t car)
{
    const uint32_t score = ms ? ~ms : 0;
    memset(to, 0, BL_ENTRY); memcpy(to, &score, 4); to[4] = car;
}

int main(int argc, char **argv)
{
    static uint8_t rows[BL_OLD_ROWS][BL_ROW], all[BL_TITLE_SIZE + 1];
    uint8_t row[BL_ROW], e[BL_ENTRY];
    BestLaps t;
    uint8_t *r;
    size_t i, small, wrong = 0;
    uint32_t n;
    HANDLE h;

    if (argc < 2) return 2;
    _mkdir(argv[1]);
    swprintf(path, MAX_PATH, L"%hs\\laps", argv[1]);
    swprintf(fresh, MAX_PATH, L"%ls.new", path);
    swprintf(bad, MAX_PATH, L"%ls.bad", path);
    swprintf(bad2, MAX_PATH, L"%ls.bad2", path);
    swprintf(title, MAX_PATH, L"%hs\\title", argv[1]);
    none();

    CHECK(best_laps_read(path, &t) == BL_ABSENT && t.n == 0);   /* no file */
    CHECK(!best_laps_row(&t, "a", 5000, 0) && !best_laps_row(&t, "", 5000, 1));
    for (i = 0; i < 12; i++) {
        char name[16];
        snprintf(name, sizeof name, "course%u", (unsigned)(i / 2));
        CHECK((r = best_laps_row(&t, name, 5000u + 100u * (uint32_t)(i % 2), 1)) != NULL);
        if (r) memset(r, (int)i + 1, BL_ROW);
    }
    t.old = 0x12345678u;
    CHECK(t.n == 12 && best_laps_write(path, &t) && !there(fresh) && !there(bad));
    best_laps_free(&t);

    CHECK(best_laps_read(path, &t) == BL_GOOD && t.n == 12 && t.old == 0x12345678u);    /* and again */
    r = best_laps_row(&t, "course3", 5100, 0); CHECK(r && r[0] == 8 && r[BL_ROW - 1] == 8);
    r = best_laps_row(&t, "course3", 5000, 1); CHECK(r && r[0] == 7 && t.n == 12);
    CHECK(!best_laps_row(&t, "course", 5000, 0) && !best_laps_row(&t, "course33", 5000, 0) && !best_laps_row(&t, "course3", 5200, 0));
    best_laps_free(&t);

    size = load(path, whole, sizeof whole);
    CHECK(size == 20 + 12 * sizeof(BestLapsRecord));
    best_laps_read(path, &t);                                   /* a short one: every write costs the test some ms */
    t.n = 2;
    CHECK(best_laps_write(path, &t));
    best_laps_free(&t);
    small = load(path, spoiled, sizeof spoiled);
    for (i = 0; i < small; i++) {                               /* every byte spoiled; a higher version is a newer program's */
        spoiled[i] ^= 0x10;
        store(path, spoiled, small);
        wrong += state_of(path, &n) != (i >= 4 && i < 8 ? BL_UNREADABLE : BL_DAMAGED) || n;
        spoiled[i] ^= 0x10;
    }
    CHECK(small == 20 + 2 * sizeof(BestLapsRecord) && wrong == 0);
    spoiled[small] = 0;
    for (i = 0; i <= small + 1; i++) {                          /* every length up to one byte too many */
        store(path, spoiled, i);
        wrong += state_of(path, &n) != (i == small ? BL_GOOD : BL_DAMAGED) || n != (i == small ? 2u : 0);
    }
    CHECK(wrong == 0);

    /* Damaged: the next one that is written keeps it, and the one that was kept before. */
    none(); store(path, whole, size - 1);
    CHECK(one_more("x") && is(bad, whole, size - 1) && !there(fresh));
    CHECK(state_of(path, &n) == BL_GOOD && n == 1);
    memcpy(spoiled, whole, size); spoiled[100] ^= 1; store(path, spoiled, size);
    CHECK(one_more("x") && is(bad, whole, size - 1) && is(bad2, spoiled, size));
    /* One that cannot take its place takes no name either. */
    none(); store(path, spoiled, size);
    h = hold(path, FILE_SHARE_READ);
    CHECK(!one_more("x") && is(path, spoiled, size) && !there(bad) && !there(fresh));
    CloseHandle(h);

    /* A newer program's: it stays as it is. */
    none(); memcpy(spoiled, whole, size); spoiled[4] = 2; store(path, spoiled, size);
    CHECK(!one_more("x") && is(path, spoiled, size) && !there(bad) && !there(fresh));
    store(path, spoiled, 20); CHECK(!one_more("x") && is(path, spoiled, 20));

    /* In use: nobody else may read it, for long or for a moment. */
    none(); store(path, whole, size);
    h = hold(path, 0);
    CHECK(state_of(path, &n) == BL_UNREADABLE && !n && !one_more("x") && !there(bad) && !there(fresh));
    CloseHandle(h);
    CHECK(is(path, whole, size));
    h = hold(path, 0);
    {
        const HANDLE thread = CreateThread(NULL, 0, let_go, h, 0, NULL);
        CHECK(thread && state_of(path, &n) == BL_GOOD && n == 12);
        if (thread) { WaitForSingleObject(thread, INFINITE); CloseHandle(thread); }
    }

    /* No memory to read it, which passes or does not. */
    refuse = 1; CHECK(state_of(path, &n) == BL_GOOD && n == 12);
    best_laps_read(path, &t); refuse = 1; CHECK(!best_laps_row(&t, "x", 5500, 1) && t.n == 12); refuse = 0; best_laps_free(&t);
    CHECK(is(path, whole, size));

    /* A folder has that name: no file, but not "none" either. */
    none(); CreateDirectoryW(path, NULL);
    CHECK(state_of(path, NULL) == BL_UNREADABLE && !one_more("x"));
    RemoveDirectoryW(path);

    /* It cannot be written: the new one (its name is a folder's), or the exchange. The old one stays. */
    store(path, whole, size); CreateDirectoryW(fresh, NULL);
    CHECK(!one_more("x") && is(path, whole, size));
    RemoveDirectoryW(fresh);
    h = hold(path, FILE_SHARE_READ);
    CHECK(h != INVALID_HANDLE_VALUE && !one_more("x") && !there(fresh) && !there(bad));
    CloseHandle(h);
    CHECK(is(path, whole, size));

    /* The program ended in the middle of it. Before the exchange there is the old
     * file, or a damaged one with its copy and the new one beside it. */
    store(fresh, whole, 77);                                    /* the new one only begun */
    CHECK(state_of(path, &n) == BL_GOOD && n == 12 && one_more("x") && !there(fresh));
    none(); store(path, whole, size - 1); store(bad, whole, size - 1); store(fresh, whole, size);
    DeleteFileW(bad); store(bad, whole, 50);                    /* kept from another time */
    CHECK(best_laps_read(path, &t) == BL_GOOD && t.n == 12);    /* the new one gets its place first .. */
    CHECK(is(path, whole, size) && !there(fresh) && is(bad, whole, 50) && is(bad2, whole, size - 1));
    CreateDirectoryW(fresh, NULL);                              /* .. so the next one may fail */
    CHECK(best_laps_row(&t, "x", 5500, 1) && !best_laps_write(path, &t) && is(path, whole, size));
    RemoveDirectoryW(fresh); best_laps_free(&t);
    CHECK(one_more("x") && state_of(path, &n) == BL_GOOD && n == 13);
    none(); store(path, whole, size - 1); store(fresh, whole, size); h = hold(fresh, 0);
    CHECK(state_of(path, &n) == BL_UNREADABLE && !n && !one_more("x") && !there(bad)); /* it may be good */
    CloseHandle(h);
    CHECK(is(path, whole, size - 1) && is(fresh, whole, size));
    h = hold(path, FILE_SHARE_READ);                            /* the place cannot be taken */
    CHECK(state_of(path, &n) == BL_UNREADABLE && !one_more("x") && !there(bad));
    CloseHandle(h);
    CHECK(is(path, whole, size - 1) && is(fresh, whole, size) && one_more("x") && state_of(path, &n) == BL_GOOD && n == 13);
    none(); store(path, whole, size - 1); store(fresh, whole, 77);      /* neither is good */
    CHECK(state_of(path, &n) == BL_DAMAGED && !n && one_more("x") && is(bad, whole, size - 1));
    /* Something took the file away: what is beside it says that there was one. */
    none(); store(fresh, whole, size);
    CHECK(state_of(path, &n) == BL_GOOD && n == 12 && is(path, whole, size) && !there(fresh));
    none(); store(bad, whole, 50);
    CHECK(state_of(path, &n) == BL_DAMAGED && !n && one_more("x") && is(bad, whole, 50) && state_of(path, &n) == BL_GOOD && n == 1);
    none(); store(fresh, whole, size); h = hold(fresh, 0);
    CHECK(state_of(path, &n) == BL_UNREADABLE && !one_more("x"));
    CloseHandle(h);
    CHECK(is(fresh, whole, size));
    none(); store(fresh, whole, 77);                            /* the first one of all was only begun: none */
    CHECK(state_of(path, &n) == BL_ABSENT && one_more("x") && state_of(path, &n) == BL_GOOD && n == 1);

    /* Times into a row: sorted, the older of two equal ones first, ten, the same one once. */
    memset(row, 0, sizeof row);
    for (i = 0; i < 12; i++) { entry(e, 60000u + (uint32_t)(i * 5) % 12u, 1); best_laps_merge(row, e); best_laps_merge(row, e); }
    for (i = 0; i < 10; i++) { entry(e, 60000u + (uint32_t)i, 1); CHECK(!memcmp(row + i * BL_ENTRY, e, BL_ENTRY)); }
    entry(e, 60003, 2); best_laps_merge(row, e);
    CHECK(row[3 * BL_ENTRY + 4] == 1 && row[4 * BL_ENTRY + 4] == 2 && row[9 * BL_ENTRY] == (uint8_t)~60008u);
    memcpy(spoiled, row, BL_ROW);
    entry(e, 0, 3); best_laps_merge(row, e); entry(e, 99999, 3); best_laps_merge(row, e); CHECK(!memcmp(spoiled, row, BL_ROW));

    /* The rows of the title's. */
    memset(all, 0, sizeof all);
    all[0] = 3;
    memset(all + 1 + 24 * BL_ROW, 0x77, BL_ROW);
    memset(all + 1 + 21 * BL_ROW, 0x55, BL_ROW);
    store(title, all, BL_TITLE_SIZE);
    CHECK(best_laps_title_rows(title, rows) == BL_GOOD && rows[2][0] == 0x77 && rows[2][BL_ROW - 1] == 0x77 && !rows[1][BL_ROW - 1] && !rows[3][0]);
    store(title, all, BL_TITLE_SIZE - 1); CHECK(best_laps_title_rows(title, rows) == BL_DAMAGED && !rows[2][0]);
    store(title, all, BL_TITLE_SIZE + 1); CHECK(best_laps_title_rows(title, rows) == BL_DAMAGED);
    all[0] = 2; store(title, all, BL_TITLE_SIZE); CHECK(best_laps_title_rows(title, rows) == BL_DAMAGED);
    h = hold(title, 0); CHECK(best_laps_title_rows(title, rows) == BL_UNREADABLE); CloseHandle(h);
    DeleteFileW(title); CHECK(best_laps_title_rows(title, rows) == BL_ABSENT);

    printf("best_laps_file: %s\n", failures ? "FAILED" : "ok");
    return failures != 0;
}
