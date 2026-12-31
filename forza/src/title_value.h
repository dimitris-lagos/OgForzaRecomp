/* A value of the title's own that a setting replaces while the game runs, and
 * that comes back when the setting no longer asks for another
 * (recomp_manual.c; test: forza/tests/pc_settings). */
#ifndef TITLE_VALUE_H
#define TITLE_VALUE_H

#include <stdint.h>

typedef struct {
    int ours;                   /* what is there was put there by us ... */
    uint32_t put, own;          /* ... this; and what the title had */
} title_value;

/* What is to stand where `now` stands: `value` when `set`, else the title's
 * own. When something else is there than we put, the title has written it
 * since, and that is its own now. */
static __inline uint32_t title_value_over(title_value *t, int set, uint32_t value, uint32_t now)
{
    if (!t->ours || now != t->put)
        t->own = now;
    t->ours = set;
    t->put = value;
    return set ? value : t->own;
}

#endif
