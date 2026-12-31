/* One lifted tree on the memory of a race: what each step leaves, as text.
 *
 *   tree_twin --xbe <default.xbe> --out <file> [options] <capture.fzr>
 *     --steps N       calls of the captured function, memory carried on (default 4)
 *     --timeout S     seconds a step may take (default 20)
 *     --dump N:P:F    write page P (hex, as in the output) after step N to file F
 *     --fault N       the planted fault N of a tree that has them (plant_faults.py)
 *
 * The same function is called again and again from the captured registers, on the
 * memory the call before it left. It is no second of a real race: it is the same
 * work for two trees that have to agree (compare.py runs and compares them).
 *
 * Built like the game on x64: a memory base in a variable, no folded addresses.
 * 4 GB are reserved and only the captured memory is there, RAM with its repeats
 * and the contiguous window, so whatever else is touched ends the run with its address. So does a
 * kernel call without an answer here, a device, an entry hook of the game or a
 * function that was never lifted: nothing is passed over in silence.
 *
 * Output, a line each: "step <n> <kind> <name> <value>".
 *   reg    what a caller may rely on: has to be equal
 *   other  registers and flags the calling convention calls dead: for the reader
 *   call   a kernel call or a reading of the clock, in order, with its arguments
 *   page   a page whose bytes changed in the step, with a hash of them
 *   left   the same in a step that did not return: for the reader
 *   dead   the stack below esp after the step: its lowest changed word, a hash.
 *          Then it is filled with a pattern, so a later step reads the same.
 * exit 0: all steps returned. 3: a step did not; the last line says why. */
#define _CRT_SECURE_NO_WARNINGS
#include <windows.h>
#include <intrin.h>
#include <immintrin.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "recomp_types.h"
#include "replay_capture.h"

typedef char header_is_64_bytes[sizeof(FzReplayHeader) == 64 ? 1 : -1];
typedef char state_is_336_bytes[sizeof(FzReplayState) == 336 ? 1 : -1];

/* ---- what the lifted code expects of the runtime ---- */
RECOMP_TLS uint32_t g_eax, g_ecx, g_edx, g_esp, g_ebx, g_esi, g_edi, g_ebp, g_seh_ebp;
RECOMP_TLS double g_fp_stack[8];
RECOMP_TLS int g_fp_top;
RECOMP_TLS uint16_t g_fp_control_word;
RECOMP_TLS int g_fp_cmp;
RECOMP_TLS uint16_t g_fp_cc;
RECOMP_TLS uint32_t g_mxcsr;
RECOMP_TLS int g_df;
RECOMP_TLS uint32_t g_eflags;
RECOMP_TLS uint32_t g_fs_base;
RECOMP_TLS RecompXmm g_xmm0, g_xmm1, g_xmm2, g_xmm3, g_xmm4, g_xmm5, g_xmm6, g_xmm7;
/* recomp_types.h has the type for generated code only; for the linker the eight are 64 bits each */
#ifndef RECOMP_MMX_DEFINED
#define RECOMP_MMX_DEFINED
typedef union RecompMmx { uint8_t ub[8]; uint32_t ud[2]; uint64_t q; } RecompMmx;
#endif
RECOMP_TLS RecompMmx g_mm0, g_mm1, g_mm2, g_mm3, g_mm4, g_mm5, g_mm6, g_mm7;
ptrdiff_t g_xbox_mem_offset;
int32_t g_xbox_guest_cpu_preempt;
int g_force_return;
uint32_t g_xbox_code_lo, g_xbox_code_hi;
volatile uint32_t g_icall_trace[ICALL_TRACE_SIZE];
volatile uint32_t g_icall_trace_idx;
volatile uint64_t g_icall_count;

/* plant_faults.py: which fault is on, and how often its place was passed */
int g_twin_fault;
uint32_t g_twin_differs[64];                      /* leaving it out would have changed a value */
uint32_t g_twin_passed[64];

typedef void (*guest_fn)(void);
extern recomp_func_t recomp_lookup(uint32_t va);
extern int recomp_dispatch_init(void);

static FILE *out;
static FzReplayHeader head;
static FzReplayState state;

static __declspec(noreturn) void die(const char *text, const char *what)
{
    fprintf(stderr, "tree_twin: %s%s (error %u)\n", text, what, (unsigned)GetLastError());
    exit(2);
}

/* ---- how a step ends when it does not return ---- */
#define STOP_CODE 0xE0465A52u
static struct { const char *why; uint32_t at; } stopped;
static __declspec(noreturn) void stop(const char *why, uint32_t at)
{
    stopped.why = why;
    stopped.at = at;
    RaiseException(STOP_CODE, EXCEPTION_NONCONTINUABLE, 0, NULL);
    ExitProcess(4);
}

/* ---- kernel calls and the clock, in order ---- */
#define CALLS_MAX 200000
typedef struct { uint32_t what, n, a[3]; } Call;
static Call calls[CALLS_MAX];
static uint32_t calls_n;
static unsigned __int64 tsc = 0x100000000ull;     /* goes on from step to step */
static void note(uint32_t what, uint32_t n, uint32_t a, uint32_t b, uint32_t c)
{
    Call *e;
    if (calls_n == CALLS_MAX)
        stop("too many kernel calls for the list", what);
    e = &calls[calls_n++];
    e->what = what; e->n = n; e->a[0] = a; e->a[1] = b; e->a[2] = c;
}

void xbox_GuestCpuPreempt(uint32_t va) { g_xbox_guest_cpu_preempt = 0; stop("endless loop", va); }
void recomp_icall_fail_log(uint32_t va) { stop("call to an unknown function", va); }
void recomp_icall_not_code_log(uint32_t va) { stop("call to no code", va); }
void replay_never_lifted(uint32_t va) { stop("function that was never lifted", va); }
void replay_entry_hook(uint32_t va) { stop("entry hook of the game", va); }
void replay_call_lifted(uint32_t va) { stop("native code calls a lifted body that the tree does not have", va); }
uint64_t xbox_MmioRead(uint32_t va, int size) { (void)size; stop("device register, read", va); }
void xbox_MmioWrite(uint32_t va, int size, uint64_t v) { (void)size; (void)v; stop("device register, write", va); }
uint32_t xbox_PortIn(uint32_t port, int width) { (void)width; stop("port, read", port); }
void xbox_PortOut(uint32_t port, uint32_t v, int width) { (void)v; (void)width; stop("port, write", port); }
void xbox_Cpuid(uint32_t leaf, uint32_t sub, uint32_t to[4]) { (void)sub; (void)to; stop("cpuid", leaf); }
jmp_buf *recomp_setjmp_slot(uint32_t va) { stop("setjmp", va); }
int recomp_guest_longjmp(uint32_t va, uint32_t v) { (void)v; stop("longjmp", va); }
void recomp_unimpl(const char *text, uint32_t va) { (void)text; stop("untranslated instruction", va); }
void recomp_debug_service(uint32_t service, uint32_t arg) { note(0x2D00u, 2, service, arg, 0); }
uint64_t xbox_ReadTimeStampCounter(void) { note(0x3100u, 0, 0, 0, 0); return tsc += 1000; }

#define KERNEL_VA 0xFE000000u
#define KERNEL_SLOTS 512
static uint16_t ordinal_of[KERNEL_SLOTS];
static uint32_t kernel_slot;
/* Those with an answer that holds outside the game: locks (one thread runs
 * here), the interrupt level, the time, setting an event nobody here waits for. */
static void kernel_call(void)
{
    const uint32_t n = ordinal_of[kernel_slot];
    const uint32_t a = MEM32(g_esp + 4), b = MEM32(g_esp + 8), c = MEM32(g_esp + 12);
    const uint32_t irql = g_fs_base + 0x24;
    switch (n) {
    case 277: case 294: note(n, 1, a, 0, 0); g_eax = 0; g_esp += 8; break;      /* RtlEnter/LeaveCriticalSection */
    case 306: note(n, 1, a, 0, 0); g_eax = 1; g_esp += 8; break;                /* RtlTryEnterCriticalSection */
    case 126:                                                                   /* KeQueryPerformanceCounter */
        note(n, 0, 0, 0, 0);
        tsc += 1000; g_eax = (uint32_t)tsc; g_edx = (uint32_t)(tsc >> 32); g_esp += 4;
        break;
    case 127: note(n, 0, 0, 0, 0); g_eax = 733333333u; g_edx = 0; g_esp += 4; break;    /* KeQueryPerformanceFrequency */
    case 128:                                                                   /* KeQuerySystemTime */
        note(n, 1, a, 0, 0);
        tsc += 1000; MEM32(a) = (uint32_t)tsc; MEM32(a + 4) = 0x01C00000u; g_eax = 0; g_esp += 8;
        break;
    case 129: case 130: note(n, 0, 0, 0, 0); g_eax = MEM8(irql); MEM8(irql) = 2; g_esp += 4; break;    /* KeRaiseIrqlTo... */
    case 160: note(n, 1, g_ecx & 0xFF, 0, 0); g_eax = MEM8(irql); MEM8(irql) = (uint8_t)g_ecx; g_esp += 4; break;    /* KfRaiseIrql */
    case 161: note(n, 1, g_ecx & 0xFF, 0, 0); MEM8(irql) = (uint8_t)g_ecx; g_eax = 0; g_esp += 4; break;             /* KfLowerIrql */
    case 145: note(n, 3, a, b, c); g_eax = MEM32(a + 4); MEM32(a + 4) = 1; g_esp += 16; break;         /* KeSetEvent */
    case 225:                                                                   /* NtSetEvent, the state before not asked for */
        note(n, 2, a, b, 0);
        if (b)
            stop("kernel call, ordinal", n);
        g_eax = 0; g_esp += 12;
        break;
    default:
        stop(n ? "kernel call, ordinal" : "kernel call, import slot", n ? n : kernel_slot);
    }
    /* a kernel function may leave anything here: a caller that reads it shows */
    if (n != 126 && n != 127)
        g_edx = 0xDEADED00u;
    g_ecx = 0xDEADEC00u;
}
recomp_func_t recomp_lookup_kernel(uint32_t va)
{
    if (va < KERNEL_VA || va >= KERNEL_VA + 4 * KERNEL_SLOTS)
        return NULL;
    kernel_slot = (va - KERNEL_VA) / 4;
    return kernel_call;
}

/* ---- functions reached ---- */
#define SEEN_MAX 65536
typedef struct { uint32_t va; unsigned __int64 n; } Seen;
static Seen by_pointer[SEEN_MAX];
static void see(Seen *t, uint32_t va)
{
    uint32_t i = (va * 0x9E3779B1u) >> 16;
    while (t[i].va && t[i].va != va)
        i = (i + 1) & (SEEN_MAX - 1);
    t[i].va = va;
    t[i].n++;
}
/* Every call through a pointer asks here first. */
recomp_func_t recomp_lookup_manual(uint32_t va) { see(by_pointer, va); return NULL; }
#ifdef RECOMP_CALL_PROFILE
static Seen called[SEEN_MAX];
void recomp_call_profile_hit(uint32_t va) { see(called, va); }
#endif
static int by_va(const void *a, const void *b)
{
    const uint32_t x = ((const Seen *)a)->va, y = ((const Seen *)b)->va;
    return x < y ? -1 : x > y;
}
static void list_seen(const char *kind, Seen *t)
{
    int i;
    qsort(t, SEEN_MAX, sizeof *t, by_va);
    for (i = 0; i < SEEN_MAX; i++)
        if (t[i].va)
            fprintf(out, "%s %08X %llu\n", kind, t[i].va, t[i].n);
}

/* ---- registers ---- */
static void cpu_set(const FzReplayState *s)
{
    int i;
    g_eax = s->eax; g_ecx = s->ecx; g_edx = s->edx; g_ebx = s->ebx; g_esi = s->esi; g_edi = s->edi;
    g_ebp = s->ebp; g_esp = s->esp; g_seh_ebp = s->seh_ebp; g_fs_base = s->fs_base; g_eflags = s->eflags;
    g_df = s->df; g_fp_top = s->fp_top; g_fp_cmp = s->fp_cmp; g_fp_control_word = (uint16_t)s->fp_control_word;
    g_fp_cc = (uint16_t)s->fp_cc; g_mxcsr = s->mxcsr;
    memcpy(g_fp_stack, s->fp, sizeof s->fp);
    for (i = 0; i < 8; i++)
        memcpy(recomp_xmm_reg(i), s->xmm[i], 16);
    g_mm0.q = s->mm[0]; g_mm1.q = s->mm[1]; g_mm2.q = s->mm[2]; g_mm3.q = s->mm[3];
    g_mm4.q = s->mm[4]; g_mm5.q = s->mm[5]; g_mm6.q = s->mm[6]; g_mm7.q = s->mm[7];
}

/* The host's own x87: a C runtime may calculate on it. */
typedef __declspec(align(16)) struct { uint16_t cw, sw; uint8_t tags, r, op[2]; uint8_t rest[504]; } Fx;
static void host_fpu(uint16_t cw, uint32_t mxcsr)
{
    Fx x;
    _fxsave64(&x);
    x.cw = cw; x.sw = 0; x.tags = 0;
    _fxrstor64(&x);
    _mm_setcsr(mxcsr);
}

static void reg(int step, const char *name, uint32_t v) { fprintf(out, "step %d reg %s %08X\n", step, name, v); }
static void other(int step, const char *name, uint32_t v) { fprintf(out, "step %d other %s %08X\n", step, name, v); }
static void registers(int step)
{
    static const char *const lane[8] = { "xmm0", "xmm1", "xmm2", "xmm3", "xmm4", "xmm5", "xmm6", "xmm7" };
    const RecompMmx *const mm[8] = { &g_mm0, &g_mm1, &g_mm2, &g_mm3, &g_mm4, &g_mm5, &g_mm6, &g_mm7 };
    const int depth = (state.fp_top - g_fp_top) & 7;
    int i;
    reg(step, "esp", g_esp);
    reg(step, "ebp", g_ebp);
    reg(step, "ebx", g_ebx);
    reg(step, "esi", g_esi);
    reg(step, "edi", g_edi);
    reg(step, "seh_ebp", g_seh_ebp);
    reg(step, "fs", g_fs_base);
    reg(step, "seh_chain", MEM32(g_fs_base));
    reg(step, "df", (uint32_t)g_df);
    reg(step, "fp_top", (uint32_t)g_fp_top);
    for (i = 0; i < 8; i++) {
        unsigned __int64 v;
        memcpy(&v, &g_fp_stack[(g_fp_top + i) & 7], 8);
        fprintf(out, "step %d %s st%d %016llX\n", step, i < depth ? "reg" : "other", i, v);
    }
    reg(step, "fp_control_word", g_fp_control_word);
    reg(step, "mxcsr", g_mxcsr);
    other(step, "eax", g_eax);
    other(step, "ecx", g_ecx);
    other(step, "edx", g_edx);
    other(step, "eflags", g_eflags);
    other(step, "fp_cc", g_fp_cc);
    other(step, "fp_cmp", (uint32_t)g_fp_cmp);
    for (i = 0; i < 8; i++) {
        const uint32_t *x = (const uint32_t *)recomp_xmm_reg(i);
        fprintf(out, "step %d other %s %08X_%08X_%08X_%08X\n", step, lane[i], x[0], x[1], x[2], x[3]);
    }
    for (i = 0; i < 8; i++)
        fprintf(out, "step %d other mm%d %016llX\n", step, i, mm[i]->q);
}

/* ---- a step ---- */
static uint32_t host_mxcsr_after;
static uint16_t host_cw_after;
static uint8_t host_tags_after;
static DWORD fault_code;
static uint64_t fault_at, fault_pc;
static volatile LONG running;          /* the watch may end the step */
static volatile DWORD began;

static int on_exception(EXCEPTION_POINTERS *x)
{
    const EXCEPTION_RECORD *e = x->ExceptionRecord;
    if (e->ExceptionCode == EXCEPTION_BREAKPOINT || e->ExceptionCode == EXCEPTION_SINGLE_STEP)
        return EXCEPTION_CONTINUE_SEARCH;
    fault_code = e->ExceptionCode;
    fault_pc = (uint64_t)e->ExceptionAddress;
    fault_at = e->NumberParameters > 1 ? (uint64_t)e->ExceptionInformation[1] : 0;
    return EXCEPTION_EXECUTE_HANDLER;
}
static __declspec(noinline) int run(guest_fn f)
{
    int returned = 0;
    cpu_set(&state);
    calls_n = 0;
    fault_code = 0;
    g_xbox_guest_cpu_preempt = 0;
    began = GetTickCount();
    running = 1;
    __try {
        host_fpu((uint16_t)state.host_control_word, state.host_mxcsr);
        f();
        returned = 1;
    } __except (on_exception(GetExceptionInformation())) {
    }
    running = 0;
    {
        Fx x;
        host_mxcsr_after = _mm_getcsr() & ~0x3Fu;     /* without the exception flags */
        _fxsave64(&x);
        host_cw_after = x.cw;
        host_tags_after = x.tags;
        host_fpu(0x027F, 0x1F80);
    }
    return returned;
}

static DWORD timeout_ms = 20000;
static DWORD WINAPI watch(void *unused)
{
    (void)unused;
    for (;;) {
        DWORD t;
        Sleep(50);
        t = GetTickCount() - began;
        if (!running || (LONG)t < (LONG)timeout_ms)
            continue;
        g_xbox_guest_cpu_preempt = 1;                 /* the next loop of lifted code ends the step */
        if (t > timeout_ms + 5000) {
            fprintf(stderr, "tree_twin: the step hangs and no loop of it can be stopped\n");
            ExitProcess(4);
        }
    }
}

/* ---- memory ---- */
static uint8_t *base;
static uint32_t pages, ram_pages;
static uint64_t *hash;                 /* of each page, as last written out */
static __forceinline uint32_t guest_of(uint32_t p)
{
    return p < ram_pages ? p * FZ_REPLAY_PAGE : FZ_REPLAY_CONTIG + (p - ram_pages) * FZ_REPLAY_PAGE;
}
static __forceinline uint8_t *host_of(uint32_t p) { return base + guest_of(p); }

static uint64_t hash_of(const void *at, size_t bytes)
{
    const uint64_t *w = at;
    uint64_t h = 0x9E3779B97F4A7C15ull ^ bytes;
    size_t i;
    for (i = 0; i < bytes / 8; i++) {                 /* each step can be undone: one other word, another hash */
        h = (h ^ w[i]) * 0xFF51AFD7ED558CCDull;
        h ^= h >> 32;
    }
    if (bytes & 4)
        h = (h ^ *(const uint32_t *)(w + i)) * 0xFF51AFD7ED558CCDull;
    return h ^ (h >> 29);
}

/* RAM is mapped many times (load), where Windows has no write watch: every page
 * is looked at, 128 MB in some 30 ms. */
static void changed_pages(int step, const char *kind)
{
    uint32_t p;
    for (p = 0; p < pages; p++) {
        uint64_t h;
        if (!hash[p])
            continue;                                 /* not there */
        h = hash_of(host_of(p), FZ_REPLAY_PAGE);
        if (h == hash[p])
            continue;
        hash[p] = h;
        fprintf(out, "step %d %s %08X %016llX\n", step, kind, guest_of(p), h);
    }
}

/* The stack below esp is nobody's. What a tree left there is listed, then both
 * trees go on with the same words there. */
#define DEAD_WORD 0xD5D5D5D5u
static int dead_filled;
static uint32_t dead_top;
static void dead_stack(int step)
{
    const uint32_t lo = head.stack_lo, hi = g_esp;
    uint32_t *const w = (uint32_t *)(base + lo);
    uint32_t i, n;
    if (!lo || hi < lo || hi > head.stack_hi || hi & 3)
        return;                                       /* esp itself is wrong, and reported */
    n = (hi - lo) / 4;
    if (dead_filled && hi <= dead_top) {
        for (i = 0; i < n && w[i] == DEAD_WORD; i++)
            ;
        fprintf(out, "step %d dead %08X %016llX\n", step, lo + 4 * i, hash_of(w + i, (n - i) * 4));
    } else
        fprintf(out, "step %d dead %08X %016llX\n", step, lo, hash_of(w, n * 4));
    for (i = 0; i < n; i++)
        if (w[i] != DEAD_WORD)
            w[i] = DEAD_WORD;
    dead_filled = 1;
    dead_top = hi;
}

/* As the runtime of the PC build has it: RAM again and again up to 0x80000000
 * (pointers of the title lie in the repeats), then the contiguous window. What
 * is left of the 4 GB is reserved, so that no memory of the host lies there. */
static void map_memory(void)
{
    const uint64_t whole = 0x100010000ull;
    const uint64_t end = FZ_REPLAY_CONTIG + (uint64_t)head.contig_size;
    const HANDLE ram = CreateFileMappingA(INVALID_HANDLE_VALUE, NULL, PAGE_READWRITE, 0, head.ram_size, NULL);
    const HANDLE contig = head.contig_size
        ? CreateFileMappingA(INVALID_HANDLE_VALUE, NULL, PAGE_READWRITE, 0, head.contig_size, NULL) : NULL;
    uint64_t at;
    base = VirtualAlloc(NULL, whole, MEM_RESERVE, PAGE_NOACCESS);
    if (!ram || (head.contig_size && !contig) || !base || !VirtualFree(base, 0, MEM_RELEASE))
        die("cannot reserve 4 GB", "");
    for (at = 0; at < FZ_REPLAY_CONTIG; at += head.ram_size)
        if (MapViewOfFileEx(ram, FILE_MAP_ALL_ACCESS, 0, 0, 0, base + at) != base + at)
            die("no memory for the guest", "");
    if ((contig && MapViewOfFileEx(contig, FILE_MAP_ALL_ACCESS, 0, 0, 0, base + at) != base + at)
        || VirtualAlloc(base + end, whole - end, MEM_RESERVE, PAGE_NOACCESS) != base + end)
        die("no memory for the guest", "");
    g_xbox_mem_offset = (ptrdiff_t)base;
}

static void load(const char *path)
{
    FILE *f = fopen(path, "rb");
    uint8_t *kind;
    uint32_t p, i, stored = 0;
    __int64 size;
    if (!f || fread(&head, sizeof head, 1, f) != 1 || head.magic != FZ_REPLAY_MAGIC || head.header_size != sizeof head
        || head.state_size != sizeof state || head.entries != 1)
        die("not a capture of this version with one state: ", path);
    if ((head.ram_size != 0x04000000u && head.ram_size != 0x08000000u) || head.contig_size > head.ram_size
        || head.contig_size % FZ_REPLAY_PAGE)
        die("a size of memory this program does not know: ", path);
    if (fread(&state, sizeof state, 1, f) != 1)
        die("short file: ", path);
    if (!head.stack_lo || head.stack_lo % FZ_REPLAY_PAGE || head.stack_hi > head.ram_size || head.stack_lo >= head.stack_hi
        || state.esp < head.stack_lo + FZ_REPLAY_PAGE || state.esp > head.stack_hi - 64 || state.esp & 3
        || state.fs_base >= head.ram_size)
        die("the stack or the thread block is not in RAM: ", path);
    ram_pages = head.ram_size / FZ_REPLAY_PAGE;
    pages = ram_pages + head.contig_size / FZ_REPLAY_PAGE;
    kind = malloc(pages);
    hash = calloc(pages, sizeof *hash);
    if (!kind || !hash)
        die("no memory", "");
    if (fread(kind, 1, pages, f) != pages)
        die("short file: ", path);
    for (p = 0; p < pages; p++) {
        if (kind[p] > FZ_REPLAY_STORED)
            die("the list of pages is damaged: ", path);
        stored += kind[p] == FZ_REPLAY_STORED;
    }
    if (_fseeki64(f, 0, SEEK_END) || (size = _ftelli64(f)) < 0
        || (uint64_t)size != sizeof head + sizeof state + pages + (uint64_t)stored * FZ_REPLAY_PAGE
        || stored != head.stored_pages || _fseeki64(f, (__int64)(sizeof head + sizeof state + pages), SEEK_SET))
        die("the file's length does not fit its list of pages: ", path);

    map_memory();
    for (p = 0; p < pages; p++)
        if (kind[p] == FZ_REPLAY_STORED && fread(host_of(p), FZ_REPLAY_PAGE, 1, f) != 1)
            die("short file: ", path);
    fclose(f);
    for (p = 0; p < pages; p++)
        if (kind[p] != FZ_REPLAY_ABSENT)
            hash[p] = hash_of(host_of(p), FZ_REPLAY_PAGE);
    for (p = 0; p < pages; p = i) {                   /* what the game had no memory at faults here too */
        for (i = p + 1; i < pages && i != ram_pages && (kind[i] == FZ_REPLAY_ABSENT) == (kind[p] == FZ_REPLAY_ABSENT); i++)
            ;
        if (kind[p] == FZ_REPLAY_ABSENT) {
            uint32_t at = guest_of(p);
            do {
                DWORD was;
                if (!VirtualProtect(base + at, (size_t)(i - p) * FZ_REPLAY_PAGE, PAGE_NOACCESS, &was))
                    die("cannot close a page", "");
            } while (p < ram_pages && (at += head.ram_size) < FZ_REPLAY_CONTIG);
        }
    }
    free(kind);
    if (!state.host_control_word)
        state.host_control_word = 0x027F;
    fprintf(out, "capture frame %u, ram %08X, contiguous %08X, stack %08X to %08X, memory %016llX, state %016llX\n", head.frame,
            head.ram_size, head.contig_size, head.stack_lo, head.stack_hi, hash_of(hash, pages * sizeof *hash), hash_of(&state, sizeof state));
}

/* The kernel imports, the bounds of the code, and the proof that the capture is
 * of this executable: its code sections are in the captured memory. */
static void read_xbe(const char *path)
{
    static const uint32_t key = 0x5B6D40B6u;          /* the thunk address of a retail executable is XORed with it */
    FILE *f = fopen(path, "rb");
    uint8_t *x;
    long size;
    uint32_t image, n, at, i, k, table, same = 0;
    if (!f || fseek(f, 0, SEEK_END) || (size = ftell(f)) < 0x1000 || fseek(f, 0, SEEK_SET) || !(x = malloc(size))
        || fread(x, 1, size, f) != (size_t)size || memcmp(x, "XBEH", 4))
        die("not an executable of the console: ", path);
    fclose(f);
#define W(o) (*(uint32_t *)(x + (o)))
    image = W(0x104);
    n = W(0x11C);
    at = W(0x120) - image;
    table = W(0x158) ^ key;
    if (n > 256 || at > (uint32_t)size - n * 0x38)
        die("a header this program cannot read: ", path);
    g_xbox_code_lo = ~0u;
    for (i = 0; i < n; i++, at += 0x38) {
        const uint32_t va = W(at + 4), vsize = W(at + 8), raw = W(at + 12), rsize = W(at + 16);
        if ((uint64_t)raw + rsize > (uint64_t)size || (uint64_t)va + vsize > head.ram_size)
            die("a section outside the file or RAM: ", path);
        k = 0;
        if (table >= va && table < va + rsize)
            for (; k < KERNEL_SLOTS && raw + table - va + 4 * k + 4 <= (uint32_t)size && W(raw + table - va + 4 * k); k++)
                ordinal_of[k] = (uint16_t)(W(raw + table - va + 4 * k) & 0x7FFF);
        if (!(W(at) & 4))
            continue;                                 /* not executable */
        if (va < g_xbox_code_lo) g_xbox_code_lo = va;
        if (va + vsize > g_xbox_code_hi) g_xbox_code_hi = va + vsize;
        if (!(W(at) & 1)) {                           /* writable ones may have changed */
            __try {
                if (k)                                /* the loader wrote the addresses of the kernel's functions there */
                    memcpy(x + raw + table - va, base + table, 4 * k);
                if (memcmp(x + raw, base + va, __min(rsize, vsize)))
                    die("the capture is not of this executable: ", path);
            } __except (EXCEPTION_EXECUTE_HANDLER) {
                continue;                             /* a section that is not loaded */
            }
            same += __min(rsize, vsize);
        }
    }
#undef W
    free(x);
    if (!ordinal_of[0])
        die("no kernel imports found in ", path);
    if (!same)
        die("no code section to hold against the capture: ", path);
    fprintf(out, "code %08X to %08X, %u bytes equal to the executable\n", g_xbox_code_lo, g_xbox_code_hi, same);
}

#ifdef TWIN_NATIVE
/* Around every entry of a native function (ship_part.c, make_glue.py). --plant A: in the last step, one bit of the first
 * word is changed that the first call of A there has written, outside the stack near esp. */
extern const uint32_t twin_entries[];
extern const int twin_entries_n;
static uint32_t entered[1024], plant_va, planted_at;
static int plant_now;
static uint8_t *plant_before;
void twin_enter(int entry)
{
    uint32_t p;
    entered[entry]++;
    if (!plant_now || twin_entries[entry] != plant_va)
        return;
    if (!plant_before && !(plant_before = VirtualAlloc(NULL, (size_t)pages * FZ_REPLAY_PAGE, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE)))
        die("no memory", "");
    for (p = 0; p < pages; p++)
        if (hash[p])
            memcpy(plant_before + (size_t)p * FZ_REPLAY_PAGE, host_of(p), FZ_REPLAY_PAGE);
}
void twin_leave(int entry)
{
    uint32_t p, k;
    if (!plant_now || twin_entries[entry] != plant_va)
        return;
    for (p = 0; p < pages; p++) {
        const uint32_t *const was = (const uint32_t *)(plant_before + (size_t)p * FZ_REPLAY_PAGE), *const now = (const uint32_t *)host_of(p);
        if (!hash[p] || !memcmp(was, now, FZ_REPLAY_PAGE))
            continue;
        for (k = 0; k < FZ_REPLAY_PAGE / 4; k++) {
            const uint32_t a = guest_of(p) + 4 * k;
            if (was[k] != now[k] && !(a >= head.stack_lo && a < g_esp + 0x400)) {
                MEM32(a) ^= 1;
                planted_at = a;
                plant_now = 0;
                return;
            }
        }
    }
}
#endif

static void why_not(int step)
{
    if (fault_code == STOP_CODE)
        fprintf(out, "step %d stopped %s %08X\n", step, stopped.why, stopped.at);
    else if (fault_code == EXCEPTION_ACCESS_VIOLATION && fault_at - (uint64_t)base < 0x100010000ull)
        fprintf(out, "step %d stopped access violation at guest %08llX\n", step, fault_at - (uint64_t)base);
    else
        fprintf(out, "step %d stopped exception %08X\n", step, fault_code);
    /* not the same in two programs: for the reader, with the .map */
    fprintf(out, "note code at %016llX, address %016llX, eax %08X ecx %08X edx %08X esp %08X\n", fault_pc, fault_at, g_eax, g_ecx, g_edx, g_esp);
}

int main(int argc, char **argv)
{
    const char *xbe = NULL, *capture = NULL, *to = NULL, *dump_file = NULL;
    int steps = 4, dump_step = 0, i, k, rc = 0;
    uint32_t dump_page = 0, args[16];
    guest_fn root;

    for (i = 1; i < argc; i++) {
        const char *a = argv[i], *v = i + 1 < argc ? argv[i + 1] : NULL;
        if (a[0] != '-') {
            if (capture)
                die("one capture a run: ", a);
            capture = a;
            continue;
        }
        if (!v)
            die("no value for ", a);
        i++;
        if (!strcmp(a, "--xbe")) xbe = v;
        else if (!strcmp(a, "--out")) to = v;
        else if (!strcmp(a, "--steps")) steps = atoi(v);
        else if (!strcmp(a, "--timeout")) timeout_ms = strtoul(v, NULL, 0) * 1000;
        else if (!strcmp(a, "--fault")) g_twin_fault = atoi(v);
#ifdef TWIN_NATIVE
        else if (!strcmp(a, "--plant")) plant_va = strtoul(v, NULL, 0);
#endif
        else if (!strcmp(a, "--dump")) {
            char *end;
            dump_step = strtol(v, &end, 10);
            if (*end++ != ':')
                die("--dump step:page:file, not ", v);
            dump_page = strtoul(end, &end, 16);
            if (*end++ != ':' || !*end || dump_page % FZ_REPLAY_PAGE)
                die("--dump step:page:file, not ", v);
            dump_file = end;
        } else
            die("unknown option ", a);
    }
    if (!xbe || !capture || !to || steps < 1) {
        fprintf(stderr, "usage: tree_twin --xbe <default.xbe> --out <file> [--steps N] [--timeout S] [--dump N:P:F] [--fault N] <capture.fzr>\n");
        return 2;
    }
    if (!(out = fopen(to, "w")))
        die("cannot write ", to);
    load(capture);
    read_xbe(xbe);
    recomp_dispatch_init();
    if (!(root = recomp_lookup(state.root)))
        die("the captured function is no lifted one", "");
    CloseHandle(CreateThread(NULL, 0, watch, NULL, 0, NULL));

    for (i = 0; i < 16; i++)
        args[i] = MEM32(state.esp + 4 * i);
    for (k = 1; k <= steps; k++) {
        uint32_t j;
        for (i = 0; i < 16; i++)                      /* the callee may have used them up */
            if (MEM32(state.esp + 4 * i) != args[i])
                MEM32(state.esp + 4 * i) = args[i];
#ifdef TWIN_NATIVE
        plant_now = plant_va && k == steps;
#endif
        i = run(root);
        for (j = 0; j < calls_n; j++) {
            const Call *c = &calls[j];
            uint32_t m;
            fprintf(out, "step %d call %u_%X", k, j + 1, c->what);
            for (m = 0; m < c->n; m++)
                fprintf(out, "%c%08X", m ? '_' : ' ', c->a[m]);
            fputs(c->n ? "\n" : " -\n", out);
        }
        if (!i) {
            why_not(k);
            changed_pages(k, "left");                 /* the stack is as the stop found it: not compared */
            rc = 3;
            break;
        }
        registers(k);
        reg(k, "host_mxcsr", host_mxcsr_after);
        reg(k, "host_control_word", host_cw_after);
        reg(k, "host_x87_tags", host_tags_after);
        dead_stack(k);
        changed_pages(k, "page");
        fprintf(out, "step %d returned\n", k);
        if (dump_file && dump_step == k) {
            FILE *f = fopen(dump_file, "wb");
            if (!f || fwrite(base + dump_page, FZ_REPLAY_PAGE, 1, f) != 1 || fclose(f))
                die("cannot write ", dump_file);
            break;
        }
    }
    list_seen("pointer", by_pointer);
#ifdef RECOMP_CALL_PROFILE
    list_seen("called", called);
#endif
    for (i = 0; i < 64; i++)
        if (g_twin_passed[i])
            fprintf(out, "fault %d passed %u times, %u with another value\n", i, g_twin_passed[i], g_twin_differs[i]);
#ifdef TWIN_NATIVE
    if (twin_entries_n > (int)(sizeof entered / sizeof *entered))
        die("too many native entries", "");
    for (i = 0; i < twin_entries_n; i++)
        fprintf(out, "native %08X %u\n", twin_entries[i], entered[i]);
    if (plant_va)
        fprintf(out, "fault planted at %08X\n", planted_at);
#endif
    fprintf(out, "end\n");
    if (fclose(out))
        die("cannot write ", to);
    return rc;
}
