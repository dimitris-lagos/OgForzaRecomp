#ifndef FORZA_REPLAY_CAPTURE_H
#define FORZA_REPLAY_CAPTURE_H

/* The state of the simulation at the start of a frame, in a file (.fzr) that
 * tests/tree_replay runs again outside the game: every page of guest memory and
 * the registers of the title's thread. It holds the title's memory, saves
 * included: never part of a commit or a report. */
#include <stdint.h>

#define FZ_REPLAY_MAGIC   0x31525A46u     /* "FZR1" */
#define FZ_REPLAY_PAGE    4096u
#define FZ_REPLAY_CONTIG  0x80000000u     /* guest address of the second window */
enum { FZ_REPLAY_ABSENT, FZ_REPLAY_ZERO, FZ_REPLAY_STORED };

/* File: header, entries * FzReplayState, a byte for each page (RAM, then the
 * contiguous window: FZ_REPLAY_ABSENT ...), the stored pages in that order. */
#pragma pack(push, 4)
typedef struct {
    uint32_t magic, header_size, state_size;
    uint32_t ram_size, contig_size;       /* two memories; no part of one is in the other */
    uint32_t entries;                     /* states on this memory (the game writes one) */
    uint32_t stack_lo, stack_hi;          /* guest stack of the thread, 0: not known */
    uint32_t frame;                       /* the race's frame counter */
    uint32_t stored_pages;
    uint32_t threads_held, threads_not_held;   /* host threads stopped during the copy; not to be stopped */
    uint32_t reserved[4];
} FzReplayHeader;

typedef struct {
    uint32_t root;                        /* guest address of the function to run */
    uint32_t eax, ecx, edx, ebx, esi, edi, ebp, esp;
    uint32_t seh_ebp, fs_base, eflags;
    int32_t  df, fp_top, fp_cmp;
    uint32_t fp_control_word, fp_cc, mxcsr;
    uint32_t host_control_word, host_mxcsr;
    double   fp[8];
    uint32_t xmm[8][4];
    uint64_t mm[8];
} FzReplayState;
#pragma pack(pop)

/* FZ_REPLAY_CAPTURE=<existing folder> writes captures there; unset, nothing
 * happens. FZ_REPLAY_CAPTURE_FIRST (default 600) and _EVERY (900) count the
 * simulation frames of a race, _COUNT (6) is how many files a run writes; each
 * is up to 128 MB and holds the game for a moment. The log says for each file
 * "[REPLAY] capture <n> at frame <n>: written, ...", and at the end "all captures
 * written". Any build will do; the XP build also records the precision its x87
 * works at. The other settings of the run stay as in play: what the simulation
 * reads is what is tested. */
extern int fz_capture_armed;               /* 0: off; -1: the environment has not been read */
int fz_capture_start(void);
void fz_capture_frame(void);

/* In recomp_lookup_manual, which every indirect call goes through. The first
 * thing Race_RunTicks (0x000B24A0) calls is a method of the race, at 0x000B2520:
 * the return address on the guest stack tells that call from all others. */
#define FZ_REPLAY_CAPTURE_HOOK() \
    do { \
        if (fz_capture_armed && (fz_capture_armed > 0 || fz_capture_start()) && MEM32(g_esp) == 0x000B2523u) \
            fz_capture_frame(); \
    } while (0)

#endif
