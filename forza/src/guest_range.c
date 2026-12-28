/* Is an address guest memory? (guest_range.h) */
#if defined(RECOMP_ADDR_MASK) && defined(_WIN32)
#include <windows.h>
#endif
#include "recomp_types.h"
#include "guest_range.h"

#if defined(RECOMP_ADDR_MASK) && defined(_WIN32)
/* Folded addresses: the title's small reservations lie in the mirrors of RAM,
 * anywhere below 0x7FFE0000, and lifted code reaches them at the folded
 * address. Which of those the host has mapped depends on the layout, so each
 * page is asked for. */
static int pages_mapped(uint32_t va, uint32_t n)
{
    uint32_t page = va & ~0xFFFu, last = (va + n - 1u) & ~0xFFFu;
    for (;; page += 0x1000u) {
        MEMORY_BASIC_INFORMATION m;
        if (!VirtualQuery((const void *)XBOX_PTR(page), &m, sizeof m) || m.State != MEM_COMMIT
            || (m.Protect & (PAGE_NOACCESS | PAGE_GUARD)))
            return 0;
        if (page == last)
            return 1;
    }
}
static const uint32_t area[][2] = {
    { 0x00010000u, 0x7FFE0000u }, { 0x80000000u, 0x88000000u },
};
#else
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
