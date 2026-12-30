#ifndef FORZA_GUEST_RANGE_H
#define FORZA_GUEST_RANGE_H

#include <stdint.h>

/* n bytes at va can be read as guest memory. For addresses that may be
 * anything (reports, checks before the program ends), not for hot code. */
int fz_guest_range_ok(uint32_t va, uint32_t n);

/* The same for a block of the title's below the contiguous window, asked for in
 * a frame: the system is asked once for each 64 MB. One thread only. */
int fz_guest_small_ok(uint32_t va, uint32_t n);

/* The same for the contiguous window of `size` bytes, which is always mapped:
 * no question at all. */
static inline int fz_guest_window_ok(uint32_t va, uint32_t n, uint32_t size)
{
    return va >= 0x80000000u && n <= size && va - 0x80000000u <= size - n;
}

/* how often the system was asked so far */
extern uint32_t fz_guest_range_asked;

#endif
