/* FZ_REPLAY_CAPTURE (replay_capture.h): guest memory and registers at the start
 * of a simulation frame, for tests/tree_replay.
 *
 * The state is that of the call of Race_RunTicks, made out at the first call it
 * makes. Up to there it has only saved registers on its stack and advanced
 * three fields of the race: +0x80 (frame counter), +0x84 (length of a tick) and
 * +0xB0 (race time). The memory is the title's as it was at that moment, so the
 * frame a replay runs from it is one frame later by those fields, and otherwise
 * the game's own.
 *
 * Nobody may write while the memory is copied. Another guest thread cannot run:
 * this one holds the guest CPU (RECOMP_GUEST_LOCK) and makes no kernel call
 * here. The host's own threads (file reads, sound, the GPU's reports) are
 * stopped for the copy, a few tenths of a second. While they are, this thread
 * makes system calls only: one of them may hold any lock of the process. */
#include <windows.h>
#include <tlhelp32.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <xmmintrin.h>
#include "recomp_types.h"
#include "recomp_manual_memory.h"
#include "replay_capture.h"
#include "kernel.h"
#include "xbox_memory_layout.h"

extern RECOMP_TLS RecompMmx g_mm0, g_mm1, g_mm2, g_mm3, g_mm4, g_mm5, g_mm6, g_mm7;

int fz_capture_armed = -1;
static const char *s_folder;
static uint32_t s_first, s_every, s_left, s_next;

#define FZ_THREADS_MAX 512
static HANDLE s_thread[FZ_THREADS_MAX];
static DWORD s_thread_id[FZ_THREADS_MAX];
static uint32_t s_threads, s_not_held;
static uint8_t s_map[2 * 128 * 1024 * 1024 / FZ_REPLAY_PAGE];
static uint8_t s_block[256 * 1024];

/* Stop every other thread. Twice, for one that a thread started meanwhile. */
static void hold_threads(void)
{
    int pass;
    s_threads = s_not_held = 0;
    for (pass = 0; pass < 2; pass++) {
        HANDLE list = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
        THREADENTRY32 t;
        const uint32_t before = s_threads;
        BOOL more;
        uint32_t i;
        if (list == INVALID_HANDLE_VALUE)
            break;
        t.dwSize = sizeof t;
        s_not_held = 0;
        for (more = Thread32First(list, &t); more; more = Thread32Next(list, &t)) {
            if (t.th32OwnerProcessID != GetCurrentProcessId() || t.th32ThreadID == GetCurrentThreadId())
                continue;
            for (i = 0; i < before && s_thread_id[i] != t.th32ThreadID; i++)
                ;
            if (i < before)
                continue;
            if (s_threads == FZ_THREADS_MAX) {
                s_not_held++;
                continue;
            }
            s_thread[s_threads] = OpenThread(THREAD_SUSPEND_RESUME, FALSE, t.th32ThreadID);
            if (!s_thread[s_threads]) {
                s_not_held++;
                continue;
            }
            s_thread_id[s_threads] = t.th32ThreadID;
            if (SuspendThread(s_thread[s_threads]) == (DWORD)-1) {
                CloseHandle(s_thread[s_threads]);
                s_not_held++;
                continue;
            }
            s_threads++;
        }
        CloseHandle(list);
    }
}

static void release_threads(void)
{
    uint32_t i;
    for (i = s_threads; i-- > 0; ) {
        ResumeThread(s_thread[i]);
        CloseHandle(s_thread[i]);
    }
}

static int put(HANDLE file, const void *data, uint32_t size)
{
    DWORD done;
    return WriteFile(file, data, size, &done, NULL) && done == size;
}

static int page_is_zero(const uint8_t *p)
{
    const uint32_t *w = (const uint32_t *)p;
    uint32_t i;
    for (i = 0; i < FZ_REPLAY_PAGE / 4; i++)
        if (w[i])
            return 0;
    return 1;
}

/* Which pages of a window there are and which hold something. */
static uint32_t map_window(uint32_t guest, uint32_t size, uint8_t *map)
{
    const uint8_t *base = (const uint8_t *)XBOX_PTR(guest);
    uint32_t at = 0, stored = 0;
    while (at < size) {
        MEMORY_BASIC_INFORMATION m;
        uint32_t end;
        int readable;
        if (!VirtualQuery(base + at, &m, sizeof m))
            break;
        end = (uint32_t)((const uint8_t *)m.BaseAddress + m.RegionSize - base);
        if (end > size || end <= at)
            end = size;
        readable = m.State == MEM_COMMIT && !(m.Protect & (PAGE_NOACCESS | PAGE_GUARD));
        for (; at < end; at += FZ_REPLAY_PAGE) {
            const int kind = !readable ? FZ_REPLAY_ABSENT : page_is_zero(base + at) ? FZ_REPLAY_ZERO : FZ_REPLAY_STORED;
            map[at / FZ_REPLAY_PAGE] = (uint8_t)kind;
            stored += kind == FZ_REPLAY_STORED;
        }
    }
    return stored;
}

static int write_window(HANDLE file, uint32_t guest, uint32_t size, const uint8_t *map)
{
    const uint8_t *base = (const uint8_t *)XBOX_PTR(guest);
    uint32_t at, held = 0;
    for (at = 0; at < size; at += FZ_REPLAY_PAGE) {
        if (map[at / FZ_REPLAY_PAGE] != FZ_REPLAY_STORED)
            continue;
        memcpy(s_block + held, base + at, FZ_REPLAY_PAGE);
        held += FZ_REPLAY_PAGE;
        if (held == sizeof s_block) {
            if (!put(file, s_block, held))
                return 0;
            held = 0;
        }
    }
    return !held || put(file, s_block, held);
}

static uint32_t setting(const char *name, uint32_t otherwise)
{
    const char *e = getenv(name);
    return e && *e ? (uint32_t)strtoul(e, NULL, 0) : otherwise;
}

int fz_capture_start(void)
{
    s_folder = getenv("FZ_REPLAY_CAPTURE");
    fz_capture_armed = s_folder && *s_folder;
    if (!fz_capture_armed)
        return 0;
    s_first = s_next = setting("FZ_REPLAY_CAPTURE_FIRST", 600);
    s_every = setting("FZ_REPLAY_CAPTURE_EVERY", 900);
    s_left = setting("FZ_REPLAY_CAPTURE_COUNT", 6);
    fprintf(stderr, "[REPLAY] capture on: %u files, from frame %u of a race, every %u\n", s_left, s_first, s_every);
    return 1;
}

/* Called with the registers of the call at 0x000B2520 in the globals. There esp
 * points at its return address; above it are its three arguments, edi, esi, ebp
 * and ebx as Race_RunTicks found them, 0x40 bytes of locals, its own return
 * address and arguments. */
void fz_capture_frame(void)
{
    static uint32_t last_frame, files;
    const uint32_t frame_esp = g_esp + 0x10, entry_esp = frame_esp + 0x50, race = g_ecx;
    uint32_t frame, ram, contig, i;
    FzReplayHeader h;
    FzReplayState s;
    LARGE_INTEGER f, t0, t1;
    char path[MAX_PATH];
    HANDLE file;
    uint16_t host_cw = 0;
    int ok;

    frame = MEM32(race + 0x80);
    if (frame < last_frame)                    /* a new race */
        s_next = s_first;
    last_frame = frame;
    /* not while it stands still: no tick to run (+0x18 of the frame) */
    if (frame < s_next || !s_left || !MEM32(frame_esp + 0x18))
        return;
    if (MEM32(entry_esp) != 0x000B2E69u && MEM32(entry_esp) != 0x000B2F42u) {
        fprintf(stderr, "[REPLAY] not the stack of Race_RunTicks (return address %08X): capture off\n", MEM32(entry_esp));
        fz_capture_armed = 0;
        return;
    }

    ram = (uint32_t)(g_xbox_map_size ? g_xbox_map_size : g_xbox_total_ram);
    contig = g_xbox_contig_size;
    memset(&h, 0, sizeof h);
    memset(&s, 0, sizeof s);
    h.magic = FZ_REPLAY_MAGIC;
    h.header_size = sizeof h;
    h.state_size = sizeof s;
    h.ram_size = ram;
    h.contig_size = contig;
    h.entries = 1;
    if (entry_esp >= XBOX_STACK_BASE && entry_esp < XBOX_STACK_BASE + XBOX_STACK_SIZE) {
        h.stack_lo = XBOX_STACK_BASE;
        h.stack_hi = XBOX_STACK_BASE + XBOX_STACK_SIZE;
    }
    h.frame = frame;

    s.root = 0x000B24A0u;
    s.ecx = race;                              /* eax and edx: nobody passes anything in them */
    s.edi = MEM32(frame_esp);
    s.esi = MEM32(frame_esp + 4);
    s.ebp = s.seh_ebp = MEM32(frame_esp + 8);
    s.ebx = MEM32(frame_esp + 12);
    s.esp = entry_esp;
    s.fs_base = g_fs_base;
    s.eflags = g_eflags;
    s.df = g_df;
    s.fp_top = g_fp_top;
    s.fp_cmp = g_fp_cmp;
    s.fp_control_word = g_fp_control_word;
    s.fp_cc = g_fp_cc;
    s.mxcsr = g_mxcsr;
#if defined(_MSC_VER) && defined(_M_IX86)
    __asm { fnstcw host_cw }
#endif
    s.host_control_word = host_cw;             /* 0: not an x87 build */
    s.host_mxcsr = _mm_getcsr();
    for (i = 0; i < 8; i++) {
        s.fp[i] = g_fp_stack[i];
        memcpy(s.xmm[i], recomp_xmm_reg(i), 16);
    }
    s.mm[0] = g_mm0.q; s.mm[1] = g_mm1.q; s.mm[2] = g_mm2.q; s.mm[3] = g_mm3.q;
    s.mm[4] = g_mm4.q; s.mm[5] = g_mm5.q; s.mm[6] = g_mm6.q; s.mm[7] = g_mm7.q;

    snprintf(path, sizeof path, "%s\\race-%u-frame-%06u.fzr", s_folder, files, frame);
    file = CreateFileA(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (file == INVALID_HANDLE_VALUE || (ram | contig) & (FZ_REPLAY_PAGE - 1)
        || (uint64_t)ram + contig > (uint64_t)sizeof s_map * FZ_REPLAY_PAGE) {
        fprintf(stderr, "[REPLAY] cannot write a capture (error %u): capture off\n", (unsigned)GetLastError());
        if (file != INVALID_HANDLE_VALUE)
            CloseHandle(file);
        fz_capture_armed = 0;
        return;
    }
    fflush(stderr);
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&t0);
    hold_threads();
    memset(s_map, FZ_REPLAY_ABSENT, sizeof s_map);
    h.stored_pages = map_window(0, ram, s_map) + map_window(FZ_REPLAY_CONTIG, contig, s_map + ram / FZ_REPLAY_PAGE);
    h.threads_held = s_threads;
    h.threads_not_held = s_not_held;
    ok = put(file, &h, sizeof h) && put(file, &s, sizeof s) && put(file, s_map, (ram + contig) / FZ_REPLAY_PAGE)
        && write_window(file, 0, ram, s_map)
        && write_window(file, FZ_REPLAY_CONTIG, contig, s_map + ram / FZ_REPLAY_PAGE);
    release_threads();
    QueryPerformanceCounter(&t1);
    CloseHandle(file);
    if (!ok)
        DeleteFileA(path);
    fprintf(stderr, "[REPLAY] capture %u at frame %u: %s, %u MB, %u threads held, %u not, %u ms\n", files, frame,
            ok ? "written" : "FAILED", h.stored_pages / 256, h.threads_held, h.threads_not_held,
            (unsigned)((t1.QuadPart - t0.QuadPart) * 1000 / f.QuadPart));
    fflush(stderr);
    files++;
    s_next = frame + s_every;
    if (!--s_left) {
        fprintf(stderr, "[REPLAY] all captures written\n");
        fz_capture_armed = 0;
    }
}
