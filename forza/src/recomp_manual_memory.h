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

#endif
