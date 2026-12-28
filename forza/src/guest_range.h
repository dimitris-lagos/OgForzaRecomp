#ifndef FORZA_GUEST_RANGE_H
#define FORZA_GUEST_RANGE_H

#include <stdint.h>

/* n bytes at va can be read as guest memory. For addresses that may be
 * anything (reports, checks before the program ends), not for hot code. */
int fz_guest_range_ok(uint32_t va, uint32_t n);

#endif
