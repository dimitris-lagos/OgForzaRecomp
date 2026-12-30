/* Is an address guest memory? (guest_range.h) */
#if defined(RECOMP_ADDR_MASK) && defined(_WIN32)
#include <windows.h>
#endif
#include "recomp_types.h"
#include "guest_range.h"

#if defined(RECOMP_ADDR_MASK) && defined(_WIN32)
/* Folded addresses: the title's small reservations lie in the mirrors of RAM,
 * anywhere below 0x7FFE0000, and lifted code reaches them at the folded
 * address. Which of those the host has mapped depends on the layout, so the
 * system is asked. To answer it walks the pages up to the next change of
 * protection, so its whole answer is used and not only that for one page. */
#define FOLD_HALF (((uint32_t)(RECOMP_ADDR_MASK) & 0x7FFFFFFFu) + 1u)
uint32_t fz_guest_range_asked;

static int pages_mapped(uint32_t va, uint32_t n)
{
    uint32_t page = va & ~0xFFFu, last = va + n - 1u;
    for (;;) {
        MEMORY_BASIC_INFORMATION m;
        uint32_t step = FOLD_HALF - (page & (FOLD_HALF - 1u));  /* there the host address starts over */
        fz_guest_range_asked++;
        if (!VirtualQuery((const void *)XBOX_PTR(page), &m, sizeof m) || m.State != MEM_COMMIT
            || (m.Protect & (PAGE_NOACCESS | PAGE_GUARD)))
            return 0;
        if (m.RegionSize < step)
            step = (uint32_t)m.RegionSize;
        if (last - page < step)
            return 1;
        page += step;
    }
}
static const uint32_t area[][2] = {
    { 0x00010000u, 0x7FFE0000u }, { 0x80000000u, 0x88000000u },
};
#else
uint32_t fz_guest_range_asked;

static int pages_mapped(uint32_t va, uint32_t n)
{
    (void)va; (void)n;
    return 1;
}
/* RAM (up to 128 MB), the extended VirtualAlloc area, the contiguous window. */
static const uint32_t area[][2] = {
    { 0x00010000u, 0x08000000u }, { 0x70000000u, 0x7FFE0000u }, { 0x80000000u, 0x88000000u },
};
#endif

int fz_guest_range_ok(uint32_t va, uint32_t n)
{
    unsigned i;
    for (i = 0; i < sizeof area / sizeof area[0]; i++)
        if (va >= area[i][0] && va < area[i][1] && n <= area[i][1] - va)
            return !n || pages_mapped(va, n);
    return 0;
}

int fz_guest_small_ok(uint32_t va, uint32_t n)
{
#if defined(RECOMP_ADDR_MASK) && defined(_WIN32)
    /* 64 MB at a time: RAM and its mirrors stay mapped while the title runs */
    static uint8_t known[32];                      /* 1 all of it is readable, 2 not all */
    uint32_t at = va & (FOLD_HALF - 1u), b = at >> 26;
    if (va >= 0x00010000u && va < 0x7FFE0000u && n <= 0x7FFE0000u - va
        && at >= 0x00010000u && n <= 0x04000000u - (at & 0x03FFFFFFu)) {
        if (!known[b])
            known[b] = pages_mapped(b ? b << 26 : 0x00010000u, b ? 0x04000000u : 0x03FF0000u) ? 1 : 2;
        if (known[b] == 1)
            return 1;
    }
#endif
    return fz_guest_range_ok(va, n);
}
