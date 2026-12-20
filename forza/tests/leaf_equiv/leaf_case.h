/* One leaf of recomp_leaf.h under test: the lifted function and two callers
 * whose call x87_locals.py replaced by the inline C (gen_leaf_test.py). */
#ifndef LEAF_CASE_H
#define LEAF_CASE_H

#include <stdint.h>

enum { LEAF_NONE, LEAF_EAX, LEAF_FP, LEAF_EDX_EAX };

typedef struct LeafCase {
    uint32_t addr;
    const char *args;          /* "stack:u32 stack:float ..." */
    const char *result;
    void (*lifted)(void);      /* called with the return address pushed */
    void (*native_named)(void);   /* caller keeping the registers in locals */
    void (*native_global)(void);  /* caller keeping them in the globals */
    int arg_bytes;
    int popped;                /* bytes of arguments the function pops */
    int result_kind;
    uint32_t dead;             /* bit n: eax ecx edx ebx esi edi xmm0..xmm7 */
    uint32_t reads;            /* bit n: a general register it reads as a pointer (this) */
    const uint32_t *consts;    /* guest addresses of the constants it reads */
    int const_count;
} LeafCase;

extern const LeafCase leaf_cases[];
extern const int leaf_case_count;

#endif
