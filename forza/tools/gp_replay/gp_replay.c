/* gp_replay: run GP frames recorded with RECOMP_APU_GP_RECORD through the
 * DSP56300 interpreter again, check that each ends as it did in the title
 * (every bus access in order, the instruction count, the core state and a
 * hash of X, Y and P memory) and time the interpreter on them.
 *
 *   gp_replay <recording> [--repeat N] [--profile | --sample]
 *             [--emit-c <out.c> [--emit-name <function>]] [--compiled]
 *             [--counts-out <file>] [--counts-in <file>]...
 *
 * --profile counts instructions per P address and samples the host's
 * instruction pointer; --sample only samples (the counts slow the core).
 * --emit-c writes the instructions that ran as C (see gp_emit.c), for
 * building into the title and, with -DGP_COMPILED_SRC=<out.c>, into this
 * tool, where --compiled runs it in place of the interpreter.
 * --dma-list lists every distinct DMA block the program started (control,
 * count, DSP address, scratch base and size) with how often it ran.
 * --counts-out <file> keeps the execution counts, --counts-in <file> adds
 * saved ones (repeatable), so that --emit-c can cover several recordings.
 *
 * Frames in which the title wrote GP memory itself while the program ran
 * (effect parameters, through the CPU's window) do not match the recording,
 * since those writes are not in it; they stop at the first difference. The
 * digest printed at the end covers every frame's outcome (where it stopped,
 * instructions, state, memory), so an interpreter change that keeps it is
 * one that gives the same results on all of them.
 *
 * The recording format is described with RECOMP_APU_GP_RECORD in
 * src/apu/apu_gp.c. Exit status: 0 when every frame matched, 1 otherwise,
 * 2 on a usage or file error. */
#include "dsp56k.h"
#include "gp_emit.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include <dbghelp.h>

/* --profile: a thread samples the replay's instruction pointer about every
 * millisecond; the report gives the source lines (from the PDB) that held
 * the most samples. */
static volatile LONG s_prof_stop;
static HANDLE s_prof_target;
static DWORD64 *s_rips;
static size_t s_nrips, s_caprips;

static DWORD WINAPI prof_sampler(LPVOID arg)
{
    CONTEXT c;
    (void)arg;
    while (!s_prof_stop) {
        if (SuspendThread(s_prof_target) != (DWORD)-1) {
            c.ContextFlags = CONTEXT_CONTROL;
            if (GetThreadContext(s_prof_target, &c) && s_nrips < s_caprips)
                s_rips[s_nrips++] = c.Rip;
            ResumeThread(s_prof_target);
        }
        Sleep(1);
    }
    return 0;
}

static int cmp_u64(const void *a, const void *b)
{
    DWORD64 x = *(const DWORD64 *)a, y = *(const DWORD64 *)b;
    return x < y ? -1 : x > y;
}

typedef struct { char where[200]; size_t n; } ProfLine;

static int cmp_line(const void *a, const void *b)
{
    size_t x = ((const ProfLine *)a)->n, y = ((const ProfLine *)b)->n;
    return x < y ? 1 : x > y ? -1 : 0;
}

static void prof_report(void)
{
    HANDLE p = GetCurrentProcess();
    ProfLine *lines = (ProfLine *)calloc(s_nrips ? s_nrips : 1, sizeof(ProfLine));
    size_t nl = 0, i, j;
    SymSetOptions(SYMOPT_LOAD_LINES | SYMOPT_UNDNAME);
    SymInitialize(p, NULL, TRUE);
    qsort(s_rips, s_nrips, sizeof *s_rips, cmp_u64);
    for (i = 0; i < s_nrips; ) {
        IMAGEHLP_LINE64 ln;
        DWORD disp = 0;
        char buf[sizeof(SYMBOL_INFO) + 128];
        SYMBOL_INFO *sym = (SYMBOL_INFO *)buf;
        DWORD64 d64 = 0;
        char where[200];
        size_t k = i;
        while (k < s_nrips && s_rips[k] == s_rips[i])
            k++;
        memset(&ln, 0, sizeof ln);
        ln.SizeOfStruct = sizeof ln;
        sym->SizeOfStruct = sizeof(SYMBOL_INFO);
        sym->MaxNameLen = 127;
        if (SymGetLineFromAddr64(p, s_rips[i], &disp, &ln)) {
            const char *f = strrchr(ln.FileName, '\\');
            snprintf(where, sizeof where, "%s:%lu %s", f ? f + 1 : ln.FileName, ln.LineNumber,
                     SymFromAddr(p, s_rips[i], &d64, sym) ? sym->Name : "");
        } else {
            snprintf(where, sizeof where, "%s",
                     SymFromAddr(p, s_rips[i], &d64, sym) ? sym->Name : "?");
        }
        for (j = 0; j < nl && strcmp(lines[j].where, where); j++)
            ;
        if (j == nl) {
            strcpy(lines[nl].where, where);
            nl++;
        }
        lines[j].n += k - i;
        i = k;
    }
    qsort(lines, nl, sizeof *lines, cmp_line);
    printf("profile: %u samples\n", (unsigned)s_nrips);
    for (i = 0; i < nl && i < 60; i++)
        printf("  %5.1f%%  %s\n", 100.0 * lines[i].n / (double)s_nrips, lines[i].where);
    free(lines);
}

enum { REC_START = 0x46524D30, REC_READ = 1, REC_WRITE = 2, REC_DELTA = 3, REC_END = 4 };
#define STATE_WORDS (sizeof(Dsp56kState) / 4)
#define PER_HALT 0xFFFFC4u

typedef struct {
    const uint32_t *ev;     /* this frame's events */
    size_t n, pos;
    int bad, halted;
    char why[160];
    Dsp56k *core;
} Replay;

static Replay R;

/* --dma-list: distinct DMA blocks, keyed by their descriptor words 1..6
 * (the offset, word 4, moves along a circular buffer and is left out). */
static int s_dma_list;
static uint32_t s_dma_start;
static struct { uint32_t w[7]; unsigned long n; } s_dmas[512];
static int s_ndma;

static void dma_note(Dsp56k *core)
{
    const uint32_t *x = dsp56k_mem(core, 0);
    uint32_t a = s_dma_start & 0x3FFF;
    int guard, i;
    for (guard = 0; guard < 256 && a + 7 <= 0x1000; guard++) {
        const uint32_t *d = x + a;
        for (i = 0; i < s_ndma; i++)
            if (s_dmas[i].w[1] == (d[1] & 0xFFFFFF) && s_dmas[i].w[2] == (d[2] & 0xFFFFFF) &&
                s_dmas[i].w[3] == (d[3] & 0xFFFFFF) && s_dmas[i].w[5] == (d[5] & 0xFFFFFF) &&
                s_dmas[i].w[6] == (d[6] & 0xFFFFFF))
                break;
        if (i == s_ndma && s_ndma < 512) {
            int k;
            for (k = 0; k < 7; k++)
                s_dmas[i].w[k] = d[k] & 0xFFFFFF;
            s_ndma++;
        }
        if (i < 512)
            s_dmas[i].n++;
        if (d[0] & 0x4000)
            break;
        a = d[0] & 0x3FFF;
    }
}

#ifdef GP_COMPILED_FN
int GP_COMPILED_FN(Dsp56k *d, int max);
#endif

static void diverge(const char *what, int space, uint32_t addr, uint32_t v)
{
    if (!R.bad)
        snprintf(R.why, sizeof R.why, "%s %c:%06X=%06X at event word %u", what,
                 "XYP"[space & 3], addr, v, (unsigned)R.pos);
    R.bad = 1;
    dsp56k_stop(R.core);
}

static uint32_t bus_read(void *opaque, int space, uint32_t addr)
{
    const uint32_t *e = R.ev + R.pos;
    (void)opaque;
    if (R.bad || R.pos + 4 > R.n || e[0] != REC_READ || e[1] != (uint32_t)space || e[2] != addr) {
        diverge("unexpected read", space, addr, 0);
        return 0;
    }
    R.pos += 4;
    return e[3];
}

static void bus_write(void *opaque, int space, uint32_t addr, uint32_t v)
{
    const uint32_t *e = R.ev + R.pos;
    (void)opaque;
    v &= 0xFFFFFF;
    if (R.bad || R.pos + 4 > R.n || e[0] != REC_WRITE || e[1] != (uint32_t)space ||
        e[2] != addr || e[3] != v) {
        diverge("unexpected write", space, addr, v);
        return;
    }
    R.pos += 4;
    if (R.pos + 2 <= R.n && R.ev[R.pos] == REC_DELTA) {
        uint32_t cnt = R.ev[R.pos + 1], i;
        const uint32_t *t = R.ev + R.pos + 2;
        for (i = 0; i < cnt; i++)
            dsp56k_mem(R.core, (int)t[3 * i])[t[3 * i + 1]] = t[3 * i + 2];
        R.pos += 2 + 3 * (size_t)cnt;
    }
    if (s_dma_list && space == 0 && addr == 0xFFFFD4)
        s_dma_start = v;
    if (s_dma_list && space == 0 && addr == 0xFFFFD6 && v == 1)
        dma_note(R.core);
    if (space == 0 && addr == PER_HALT && (v & 1)) {
        R.halted = 1;
        dsp56k_stop(R.core);
    }
}

static uint32_t mem_hash(Dsp56k *core, const uint32_t size[3])
{
    uint32_t h = 2166136261u, s, a;
    for (s = 0; s < 3; s++) {
        const uint32_t *m = dsp56k_mem(core, (int)s);
        for (a = 0; a < size[s]; a++) {
            h ^= m[a] & 0xFFFFFF;
            h *= 16777619u;
        }
    }
    return h;
}

int main(int argc, char **argv)
{
    FILE *f;
    long bytes;
    uint32_t *w, size[3], words;
    size_t n, pos;
    int repeat = 1, i, frames = 0, matched = 0, profile = 0, compiled = 0;
    const char *emit = NULL, *emit_name = "dsp56k_compiled";
    const char *counts_out = NULL, *counts_in[16];
    int ncounts_in = 0;
    HANDLE sampler = NULL;
    double secs = 0.0;
    uint64_t instructions = 0;
    uint32_t digest = 2166136261u;
    LARGE_INTEGER freq;
    Dsp56kConfig cfg;
    Dsp56kBus bus = { NULL, bus_read, bus_write };

    if (argc < 2) {
        fprintf(stderr, "usage: gp_replay <recording> [--repeat N] [--profile | --sample]"
                        " [--emit-c <out.c> [--emit-name <function>]] [--compiled]"
                        " [--counts-out <file>] [--counts-in <file>]...\n");
        return 2;
    }
    for (i = 2; i < argc; i++)
        if (!strcmp(argv[i], "--repeat") && i + 1 < argc)
            repeat = atoi(argv[++i]) > 0 ? atoi(argv[i]) : 1;
        else if (!strcmp(argv[i], "--profile"))
            profile = 1;
        else if (!strcmp(argv[i], "--sample"))
            profile = 2;   /* the sampler only: the core's own counters slow it */
        else if (!strcmp(argv[i], "--emit-c") && i + 1 < argc)
            emit = argv[++i];
        else if (!strcmp(argv[i], "--emit-name") && i + 1 < argc)
            emit_name = argv[++i];
        else if (!strcmp(argv[i], "--dma-list"))
            s_dma_list = 1;
        else if (!strcmp(argv[i], "--compiled"))
            compiled = 1;
        else if (!strcmp(argv[i], "--counts-out") && i + 1 < argc)
            counts_out = argv[++i];
        else if (!strcmp(argv[i], "--counts-in") && i + 1 < argc && ncounts_in < 16)
            counts_in[ncounts_in++] = argv[++i];
    f = fopen(argv[1], "rb");
    if (!f) {
        fprintf(stderr, "cannot open %s\n", argv[1]);
        return 2;
    }
    fseek(f, 0, SEEK_END);
    bytes = ftell(f);
    fseek(f, 0, SEEK_SET);
    w = (uint32_t *)malloc((size_t)bytes);
    if (!w || fread(w, 1, (size_t)bytes, f) != (size_t)bytes) {
        fprintf(stderr, "cannot read %s\n", argv[1]);
        return 2;
    }
    fclose(f);
    n = (size_t)bytes / 4;
    if (n < 4 || w[0] != 0x31525047u) {
        fprintf(stderr, "%s is not a GP recording\n", argv[1]);
        return 2;
    }
    size[0] = w[1];
    size[1] = w[2];
    size[2] = w[3];
    words = size[0] + size[1] + size[2];
    memset(&cfg, 0, sizeof cfg);
    cfg.x_size = size[0];
    cfg.y_size = size[1];
    cfg.p_size = size[2];
    R.core = dsp56k_create(&cfg, &bus);
    if (!R.core)
        return 2;
    QueryPerformanceFrequency(&freq);
    if (compiled) {
#ifdef GP_COMPILED_FN
        dsp56k_set_compiled(R.core, GP_COMPILED_FN);
#else
        fprintf(stderr, "--compiled: built without -DGP_COMPILED_SRC\n");
        return 2;
#endif
    }
    if (emit || counts_out || ncounts_in)
        dsp56k_profile(R.core, 1);
    if (profile) {
        s_caprips = 1u << 20;
        s_rips = (DWORD64 *)malloc(s_caprips * sizeof *s_rips);
        DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(),
                        &s_prof_target, 0, FALSE, DUPLICATE_SAME_ACCESS);
        timeBeginPeriod(1);
        sampler = CreateThread(NULL, 0, prof_sampler, NULL, 0, NULL);
        if (profile == 1)
            dsp56k_profile(R.core, 1);
    }

    for (pos = 4; pos + 1 + STATE_WORDS + words <= n && w[pos] == REC_START; ) {
        const Dsp56kState *st0 = (const Dsp56kState *)(w + pos + 1);
        const uint32_t *mem0 = w + pos + 1 + STATE_WORDS;
        size_t ev0 = pos + 1 + STATE_WORDS + words, end = ev0;
        uint32_t want_n, want_hash;
        const Dsp56kState *st1;
        int r, ok = 1, budget = 0;

        /* The end record: skip over the events (a delta's words are data). */
        while (end + 2 <= n && w[end] != REC_END) {
            if (w[end] == REC_READ || w[end] == REC_WRITE)
                end += 4;
            else if (w[end] == REC_DELTA)
                end += 2 + 3 * (size_t)w[end + 1];
            else
                break;
        }
        if (end + 2 + STATE_WORDS + 1 > n || w[end] != REC_END) {
            fprintf(stderr, "frame %d: truncated or malformed\n", frames);
            break;
        }
        want_n = w[end + 1];
        st1 = (const Dsp56kState *)(w + end + 2);
        want_hash = w[end + 2 + STATE_WORDS];

        for (r = 0; r < repeat; r++) {
            LARGE_INTEGER t0, t1;
            uint32_t s, off = 0;
            for (s = 0; s < 3; s++) {
                memcpy(dsp56k_mem(R.core, (int)s), mem0 + off, size[s] * 4);
                off += size[s];
            }
            dsp56k_set_state(R.core, st0);
            R.ev = w + ev0;
            R.n = end - ev0;
            R.pos = 0;
            R.bad = R.halted = 0;
            budget = 0;
            QueryPerformanceCounter(&t0);
            while (budget < 400000 && !R.halted && !R.bad) {
                int k = dsp56k_run(R.core, 2000);
                budget += k;
                if (k == 0 || dsp56k_waiting(R.core))
                    break;
            }
            QueryPerformanceCounter(&t1);
            secs += (double)(t1.QuadPart - t0.QuadPart) / (double)freq.QuadPart;
            instructions += (uint64_t)budget;
            if (r == 0) {
                Dsp56kState got;
                uint32_t outcome[4], k;
                const unsigned char *b;
                dsp56k_get_state(R.core, &got);
                outcome[0] = (uint32_t)R.bad;
                outcome[1] = (uint32_t)R.pos;
                outcome[2] = (uint32_t)budget;
                outcome[3] = mem_hash(R.core, size);
                for (b = (const unsigned char *)outcome, k = 0; k < sizeof outcome; k++)
                    digest = (digest ^ b[k]) * 16777619u;
                for (b = (const unsigned char *)&got, k = 0; k < sizeof got; k++)
                    digest = (digest ^ b[k]) * 16777619u;
                if (R.bad) {
                    fprintf(stderr, "frame %d: %s\n", frames, R.why);
                    ok = 0;
                } else if (R.pos != R.n) {
                    fprintf(stderr, "frame %d: %u event words left over\n", frames,
                            (unsigned)(R.n - R.pos));
                    ok = 0;
                } else if ((uint32_t)budget != want_n) {
                    fprintf(stderr, "frame %d: %d instructions, recorded %u\n", frames, budget, want_n);
                    ok = 0;
                } else if (memcmp(&got, st1, sizeof got)) {
                    fprintf(stderr, "frame %d: core state differs at the end (pc %06X, recorded %06X)\n",
                            frames, got.pc, st1->pc);
                    ok = 0;
                } else if (mem_hash(R.core, size) != want_hash) {
                    fprintf(stderr, "frame %d: memory differs at the end\n", frames);
                    ok = 0;
                }
            }
        }
        matched += ok;
        frames++;
        pos = end + 2 + STATE_WORDS + 1;
    }
    for (i = 0; i < ncounts_in; i++)
        if (gp_counts_add(R.core, counts_in[i]) < 0) {
            fprintf(stderr, "cannot add counts from %s\n", counts_in[i]);
            return 2;
        }
    if (counts_out && gp_counts_save(R.core, counts_out) < 0) {
        fprintf(stderr, "cannot write %s\n", counts_out);
        return 2;
    }
    if (sampler) {
        s_prof_stop = 1;
        WaitForSingleObject(sampler, INFINITE);
        prof_report();
        dsp56k_profile_report(R.core, stdout, (unsigned)(frames * repeat), 10);
    }
    if (emit) {
        int k = gp_emit_c(R.core, emit, emit_name);
        if (k < 0) {
            fprintf(stderr, "cannot write %s\n", emit);
            return 2;
        }
        printf("%s: %d instructions as %s()\n", emit, k, emit_name);
    }
    if (s_dma_list) {
        int k;
        printf("DMA blocks (next ctl count dsp off base size-1: runs)\n");
        for (k = 0; k < s_ndma; k++)
            printf("  %06X %06X %06X %06X %06X %06X %06X: %lu\n", s_dmas[k].w[0], s_dmas[k].w[1],
                   s_dmas[k].w[2], s_dmas[k].w[3], s_dmas[k].w[4], s_dmas[k].w[5], s_dmas[k].w[6],
                   s_dmas[k].n);
    }
    printf("%d frames, %d matched, digest %08X; %.0f instructions/frame; %.2f ns/instruction,"
           " %.1f us/frame (%d repetitions)\n",
           frames, matched, digest, frames ? (double)instructions / frames / repeat : 0.0,
           instructions ? secs * 1e9 / (double)instructions : 0.0,
           frames ? secs * 1e6 / frames / repeat : 0.0, repeat);
    dsp56k_destroy(R.core);
    free(w);
    return frames && matched == frames ? 0 : 1;
}
