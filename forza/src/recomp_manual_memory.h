#ifndef FORZA_RECOMP_MANUAL_MEMORY_H
#define FORZA_RECOMP_MANUAL_MEMORY_H

/* Include after recomp_types.h. The generated code already embeds this
 * base when the runtime requires a fixed guest mapping. The same guarantee
 * applies to native game overrides and the DirectSound HLE: avoid reloading
 * the guest base for every MEM8/MEM32/MEMF access on that build. Preserve the
 * address-mask diagnostic and the dynamic mapping on other builds. Define
 * FZ_MANUAL_DYNAMIC_BASE for a reference build. */
#if defined(RECOMP_FIXED_BASE) && !defined(RECOMP_ADDR_MASK_CHECK) \
    && !defined(FZ_MANUAL_DYNAMIC_BASE)
#undef XBOX_PTR
#if defined(RECOMP_ADDR_MASK)
#define XBOX_PTR(addr) ((uintptr_t)RECOMP_GUEST_FOLD(addr) + (uintptr_t)RECOMP_FIXED_BASE)
#else
#define XBOX_PTR(addr) ((uintptr_t)(uint32_t)(addr) + (uintptr_t)RECOMP_FIXED_BASE)
#endif
#endif

/* n bytes at va lie in one area of guest memory: RAM (up to 128 MB), the
 * extended VirtualAlloc area or the contiguous window. */
static inline int fz_guest_range_ok(uint32_t va, uint32_t n)
{
    static const uint32_t area[3][2] = {
        { 0x00010000u, 0x08000000u }, { 0x70000000u, 0x7FFE0000u }, { 0x80000000u, 0x88000000u },
    };
    int i;
    for (i = 0; i < 3; i++)
        if (va >= area[i][0] && va < area[i][1] && n <= area[i][1] - va)
            return 1;
    return 0;
}

#endif
