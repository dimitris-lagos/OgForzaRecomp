/* Test of forza/src/guest_range.c with folded addresses: the answers, and how
 * often the system is asked for them. */
#include <windows.h>
#include <stdio.h>
#include "recomp_types.h"
#include "guest_range.h"

ptrdiff_t g_xbox_mem_offset;

static int failed;
#define CHECK(x) do { if (!(x)) { failed++; printf("line %d: %s\n", __LINE__, #x); } } while (0)
#define MB 0x100000u

static uint32_t asked(void)
{
    static uint32_t before;
    uint32_t n = fz_guest_range_asked - before;
    before = fz_guest_range_asked;
    return n;
}

int main(void)
{
    /* the 256 MB that addresses below 0x80000000 fold onto: RAM, two mirrors,
     * and a third where one page cannot be read */
    char *guest = VirtualAlloc(NULL, 256 * MB, MEM_RESERVE, PAGE_NOACCESS);
    DWORD old;
    uint32_t i;

    if (!guest || !VirtualAlloc(guest, 256 * MB, MEM_COMMIT, PAGE_READWRITE)) {
        printf("no memory for the test\n");
        return 1;
    }
    g_xbox_mem_offset = (ptrdiff_t)guest;
    VirtualProtect(guest, 0x1000, PAGE_NOACCESS, &old);                    /* guest page 0 */
    VirtualProtect(guest + 80 * MB, 0x3000, PAGE_READONLY, &old);          /* readable all the same */
    VirtualProtect(guest + 200 * MB, 0x1000, PAGE_NOACCESS, &old);

    /* one question for a range of one protection, however long */
    CHECK(fz_guest_range_ok(0x00200000u, 40 * MB) && asked() == 1);
    CHECK(fz_guest_range_ok(80 * MB - 0x10, 0x3020) && asked() == 3);
    CHECK(fz_guest_range_ok(80 * MB + 0x2FFF, 1) && asked() == 1);
    CHECK(fz_guest_range_ok(200 * MB - 0x1000, 0x1000) && !fz_guest_range_ok(200 * MB - 0x1000, 0x1001));
    CHECK(!fz_guest_range_ok(200 * MB + 0xFFF, 1) && fz_guest_range_ok(200 * MB + 0x1000, 1));
    /* 0x10000000 is guest page 0 again: the range must not run on in the host */
    CHECK(fz_guest_range_ok(0x0FFFF000u, 0x1000) && !fz_guest_range_ok(0x0FFFF000u, 0x1001));
    CHECK(fz_guest_range_ok(0x30200000u, 0x1000) && !fz_guest_range_ok(0x30000000u, 4));
    CHECK(!fz_guest_range_ok(0, 4) && !fz_guest_range_ok(0x7FFDFFFFu, 2) && !fz_guest_range_ok(0xFD000000u, 4));

    /* small blocks: the same answers, the system asked once for 64 MB */
    asked();
    for (i = 0; i < 1000; i++)
        CHECK(fz_guest_small_ok(0x60000000u + 0x00010000u + i * 0x7001u, 0x10));
    CHECK(asked() == 1);
    for (i = 0; i < 1000; i++)
        CHECK(fz_guest_small_ok(0x74000000u + i * 0x7001u, 0x10));
    CHECK(asked() == 3);                                                   /* the read-only pages in it */
    CHECK(fz_guest_small_ok(0x03FFFFF8u, 0x10));                           /* across two of them */
    CHECK(!fz_guest_small_ok(0x4C000000u + 8 * MB, 4) && fz_guest_small_ok(0x4C000000u + 9 * MB, 4));
    CHECK(!fz_guest_small_ok(0x60000000u, 4) && !fz_guest_small_ok(0, 4) && !fz_guest_small_ok(0x7FFDFFFFu, 2));
    CHECK(!fz_guest_small_ok(0x74000000u, 0xFFFFFFFFu) && !fz_guest_small_ok(0xFFFFFFF0u, 0x20));

    /* the contiguous window: no question */
    asked();
    CHECK(fz_guest_window_ok(0x80000000u, 64 * MB, 64 * MB) && !fz_guest_window_ok(0x80000000u, 64 * MB + 1, 64 * MB));
    CHECK(fz_guest_window_ok(0x83FFFFFFu, 1, 64 * MB) && !fz_guest_window_ok(0x83FFFFFFu, 2, 64 * MB));
    CHECK(!fz_guest_window_ok(0x84000000u, 1, 64 * MB) && !fz_guest_window_ok(0x7FFFFFFFu, 1, 64 * MB));
    CHECK(!fz_guest_window_ok(0xFFFFFFFFu, 0xFFFFFFFFu, 64 * MB) && asked() == 0);

    printf(failed ? "%d failed\n" : "ok\n", failed);
    return failed != 0;
}
