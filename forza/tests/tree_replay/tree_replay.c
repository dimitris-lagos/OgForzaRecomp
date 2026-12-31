/* Native functions against the lifted code they replace, on the memory of a race.
 *
 *   tree_replay --xbe <default.xbe> [options] <capture.fzr>...
 *     --mode own     each function by itself: what it calls is lifted (default)
 *     --mode tree    each function with everything below it native
 *     --mode root    a whole frame of the simulation, all native, against all lifted
 *     --mode faults  mistakes planted in every function: each must be found
 *     --steps N      frames to run from each capture (default 1)
 *     --some         the images are part of a set: a function they do not reach is no failure
 *     --only A,B     these functions of functions.def (default: all but "elsewhere")
 *     --identity A,B lifted functions against themselves: what the test can follow.
 *                    all: every function of functions.def that is wanted
 *     --precision 24 the title's x87 at 24 bits, whatever the capture has (or 53)
 *     --plant A      with --mode root: one bit of a word that the last call of A in
 *                    the frame wrote is changed. exit 0: the frame shows it there
 *     --fall-back A  the native form of A only calls the lifted one: must be refused
 *     --self-test    each way into a function runs its body once (x64)
 *     --root A       run this function from the captured registers instead
 *     --samples N    about this many samples of a function (default 200), 0: all
 *     --recapture F  write the first call of the file to folder F as the game would
 *                    (src/replay_capture.c), and run nothing: a test of that code
 *     --timeout S    seconds without progress that count as hanging (default 10)
 *
 * A capture (src/replay_capture.h) is loaded at the address the XP build has the
 * guest at, and the lifted code runs from it. The first instruction of each
 * tested function is a jump to hook(); on x64 glue.c has its name instead, and
 * calls hook() through replay_enter(). At a sample it runs the lifted function,
 * keeps the registers and the pages that changed, puts everything back, runs the
 * native one and compares; then the lifted function runs once more and the frame
 * goes on, with samples in what it calls. Windows says which pages were written
 * (MEM_WRITE_WATCH), so a sample costs what the function touches.
 *
 * What leaves the simulation is a kernel call, a device or a target nobody knows.
 * A few kernel calls have an answer here (kernel_call); any other ends the
 * sample, which then counts as not testable.
 *
 * exit 0: every requested function was reached, tested and equal. */
#define _CRT_SECURE_NO_WARNINGS
#include <windows.h>
#include <intrin.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "recomp_types.h"
#include "kernel/xbox_memory_layout.h"
#include "replay_capture.h"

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
RECOMP_TLS RecompMmx g_mm0, g_mm1, g_mm2, g_mm3, g_mm4, g_mm5, g_mm6, g_mm7;
ptrdiff_t g_xbox_mem_offset = (ptrdiff_t)RECOMP_FIXED_BASE;
int32_t g_xbox_guest_cpu_preempt;
int g_force_return;
uint32_t g_xbox_code_lo = 0x00010000u, g_xbox_code_hi = 0x00485D80u;     /* set from the XBE */
size_t g_xbox_total_ram, g_xbox_map_size;       /* for replay_capture.c (--recapture) */
uint32_t g_xbox_contig_size, g_xbox_stack_base, g_xbox_stack_size;
volatile uint32_t g_icall_trace[ICALL_TRACE_SIZE];
volatile uint32_t g_icall_trace_idx;
volatile uint64_t g_icall_count;

typedef void (*guest_fn)(void);

/* ---- a run and how it ended ---- */
enum { RAN, STOPPED, CRASHED };
enum { S_KERNEL, S_KERNEL_UNKNOWN, S_DEVICE, S_NO_CODE, S_UNKNOWN_TARGET, S_NEVER_LIFTED, S_LONGJMP, S_LOOP, S_UNTRANSLATED };
static const char *const stop_name[] = { "kernel call, ordinal", "kernel call, import slot", "device register", "call to no code at",
    "call to an unknown function at", "function that was never lifted", "longjmp of", "endless loop at", "untranslated instruction at" };
#define STOP_CODE 0xE0465A52u

#define EXITS_MAX 4096
typedef struct { uint32_t what, a[4]; } Exit;
typedef struct { Exit list[EXITS_MAX]; uint32_t n, locks; } Exits;
typedef struct {
    int how;                         /* RAN ... */
    int stop;                        /* S_... */
    uint32_t code, at;               /* the exception, or the address of a stop; the address a crash touched */
    uintptr_t host_pc;
    uint32_t fpu_left;               /* the host's x87 registers not empty at the end */
    unsigned __int64 cycles;
    FzReplayState cpu;
} Result;

static Exits exits;
static struct { int stop; uint32_t at; } stopped;
static unsigned __int64 tsc;
static volatile DWORD progress;      /* GetTickCount of the last sign of life */
static volatile const char *doing = "loading";
static volatile uint32_t doing_va;

static __declspec(noreturn) void stop(int why, uint32_t at)
{
    stopped.stop = why;
    stopped.at = at;
    RaiseException(STOP_CODE, EXCEPTION_NONCONTINUABLE, 0, NULL);
    ExitProcess(3);
}
static void note_exit(uint32_t what, uint32_t a, uint32_t b, uint32_t c, uint32_t d)
{
    Exit *e = &exits.list[exits.n < EXITS_MAX ? exits.n : EXITS_MAX - 1];
    e->what = what; e->a[0] = a; e->a[1] = b; e->a[2] = c; e->a[3] = d;
    exits.n++;
}

void xbox_GuestCpuPreempt(uint32_t va) { g_xbox_guest_cpu_preempt = 0; stop(S_LOOP, va); }
void recomp_icall_fail_log(uint32_t va) { stop(S_UNKNOWN_TARGET, va); }
void recomp_icall_not_code_log(uint32_t va) { stop(S_NO_CODE, va); }
void replay_never_lifted(uint32_t va) { stop(S_NEVER_LIFTED, va); }
uint64_t xbox_MmioRead(uint32_t va, int size) { (void)size; stop(S_DEVICE, va); }
void xbox_MmioWrite(uint32_t va, int size, uint64_t v) { (void)size; (void)v; stop(S_DEVICE, va); }
uint32_t xbox_PortIn(uint32_t port, int width) { (void)width; stop(S_DEVICE, port); }
void xbox_PortOut(uint32_t port, uint32_t v, int width) { (void)v; (void)width; stop(S_DEVICE, port); }
void xbox_Cpuid(uint32_t leaf, uint32_t sub, uint32_t out[4]) { (void)sub; (void)out; stop(S_UNTRANSLATED, leaf); }
jmp_buf *recomp_setjmp_slot(uint32_t va) { stop(S_LONGJMP, va); }
int recomp_guest_longjmp(uint32_t va, uint32_t v) { (void)v; stop(S_LONGJMP, va); }
void recomp_unimpl(const char *text, uint32_t va) { (void)text; stop(S_UNTRANSLATED, va); }
void recomp_debug_service(uint32_t service, uint32_t arg) { note_exit(0x2Du, service, arg, 0, 0); }
/* The same readings in every run: both sides start from the same count. */
uint64_t xbox_ReadTimeStampCounter(void) { note_exit(0x31u, 0, 0, 0, 0); return tsc += 1000; }

/* ---- kernel calls ---- */
#define KERNEL_VA 0xFE000000u
#define KERNEL_SLOTS 512
static uint16_t ordinal_of[KERNEL_SLOTS];
static uint32_t kernel_slot;
/* Those with an answer that holds outside the game: locks (one thread runs
 * here), the interrupt level, the time, setting an event nobody here waits for. */
static void kernel_call(void)
{
    const uint32_t ordinal = kernel_slot < KERNEL_SLOTS ? ordinal_of[kernel_slot] : 0;
    const uint32_t a = MEM32(g_esp + 4), b = MEM32(g_esp + 8), c = MEM32(g_esp + 12);
    const uint32_t irql = g_fs_base + 0x24;
    if (!ordinal)
        stop(S_KERNEL_UNKNOWN, kernel_slot);
    switch (ordinal) {
    case 277: case 294:                               /* RtlEnter/LeaveCriticalSection */
        exits.locks++;                                /* not in the list: a native function may do without the lock */
        g_eax = 0; g_esp += 8;
        return;
    case 306: exits.locks++; g_eax = 1; g_esp += 8; return;                /* RtlTryEnterCriticalSection */
    case 126: tsc += 1000; g_eax = (uint32_t)tsc; g_edx = (uint32_t)(tsc >> 32); g_esp += 4; break;    /* KeQueryPerformanceCounter */
    case 127: g_eax = 733333333u; g_edx = 0; g_esp += 4; break;            /* KeQueryPerformanceFrequency */
    case 128: tsc += 1000; MEM32(a) = (uint32_t)tsc; MEM32(a + 4) = 0x01C00000u; g_eax = 0; g_esp += 8; break;   /* KeQuerySystemTime */
    case 129: case 130: g_eax = MEM8(irql); MEM8(irql) = 2; g_esp += 4; break;    /* KeRaiseIrqlTo... */
    case 160: g_eax = MEM8(irql); MEM8(irql) = (uint8_t)g_ecx; g_esp += 4; note_exit(ordinal, g_ecx & 0xFF, 0, 0, 0); return;   /* KfRaiseIrql */
    case 161: MEM8(irql) = (uint8_t)g_ecx; g_eax = 0; g_esp += 4; note_exit(ordinal, g_ecx & 0xFF, 0, 0, 0); return;            /* KfLowerIrql */
    case 145: g_eax = MEM32(a + 4); MEM32(a + 4) = 1; g_esp += 16; note_exit(ordinal, a, b, c, 0); return;        /* KeSetEvent */
    case 225:                                         /* NtSetEvent, the state before not asked for */
        if (b)
            stop(S_KERNEL, ordinal);
        g_eax = 0; g_esp += 12;
        note_exit(ordinal, a, 0, 0, 0);
        return;
    default:
        stop(S_KERNEL, ordinal);
    }
    note_exit(ordinal, 0, 0, 0, 0);
}
recomp_func_t recomp_lookup_kernel(uint32_t va)
{
    if (va < KERNEL_VA || va >= KERNEL_VA + 4 * KERNEL_SLOTS)
        return NULL;
    kernel_slot = (va - KERNEL_VA) / 4;
    return kernel_call;
}
recomp_func_t recomp_lookup_manual(uint32_t va) { (void)va; return NULL; }
extern recomp_func_t recomp_lookup(uint32_t va);
extern int recomp_dispatch_init(void);

/* ---- registers ---- */
#define HARNESS_CW 0x027F
static void cpu_get(FzReplayState *s)
{
    int i;
    s->eax = g_eax; s->ecx = g_ecx; s->edx = g_edx; s->ebx = g_ebx; s->esi = g_esi; s->edi = g_edi;
    s->ebp = g_ebp; s->esp = g_esp; s->seh_ebp = g_seh_ebp; s->fs_base = g_fs_base; s->eflags = g_eflags;
    s->df = g_df; s->fp_top = g_fp_top; s->fp_cmp = g_fp_cmp; s->fp_control_word = g_fp_control_word;
    s->fp_cc = g_fp_cc; s->mxcsr = g_mxcsr;
    memcpy(s->fp, g_fp_stack, sizeof s->fp);
    for (i = 0; i < 8; i++)
        memcpy(s->xmm[i], recomp_xmm_reg(i), 16);
    s->mm[0] = g_mm0.q; s->mm[1] = g_mm1.q; s->mm[2] = g_mm2.q; s->mm[3] = g_mm3.q;
    s->mm[4] = g_mm4.q; s->mm[5] = g_mm5.q; s->mm[6] = g_mm6.q; s->mm[7] = g_mm7.q;
}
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
/* The host's own FPU: the lifted code calculates on it with the title's precision. */
#if defined(_M_IX86)
static __forceinline uint16_t host_cw_get(void) { uint16_t v; __asm { fnstcw v } return v; }
static __forceinline void host_cw_set(uint16_t v) { __asm { fldcw v } }
static __forceinline void host_fpu_reset(void) { __asm { fninit } }
/* The control word, and how many values are left in it; then empty. */
static __forceinline uint16_t host_fpu_end(uint32_t *left)
{
    uint32_t env[7], tags, i;
    __asm { fnstenv env }
    __asm { fninit }
    for (i = 0, tags = env[2]; i < 8; i++, tags >>= 2)
        *left += (tags & 3) != 3;
    return (uint16_t)env[0];
}
#else   /* x64: the lifted code calculates with SSE2; the guest's own x87 state is compared all the same */
static __forceinline uint16_t host_cw_get(void) { return 0; }
static __forceinline void host_cw_set(uint16_t v) { (void)v; }
static __forceinline void host_fpu_reset(void) { }
static __forceinline uint16_t host_fpu_end(uint32_t *left) { (void)left; return 0; }
#endif

static int on_exception(EXCEPTION_POINTERS *x, Result *r)
{
    const EXCEPTION_RECORD *e = x->ExceptionRecord;
    if (e->ExceptionCode == EXCEPTION_BREAKPOINT || e->ExceptionCode == EXCEPTION_SINGLE_STEP)
        return EXCEPTION_CONTINUE_SEARCH;
    r->code = e->ExceptionCode;
    r->host_pc = (uintptr_t)e->ExceptionAddress;
    if (e->ExceptionCode == STOP_CODE) {
        r->how = STOPPED;
        r->stop = stopped.stop;
        r->at = stopped.at;
    } else {
        r->how = CRASHED;
        r->at = e->NumberParameters > 1 ? (uint32_t)(e->ExceptionInformation[1] - (uintptr_t)RECOMP_FIXED_BASE) : 0;
    }
    return EXCEPTION_EXECUTE_HANDLER;
}

static __declspec(noinline) void run(guest_fn f, const FzReplayState *from, Result *r)
{
    const uint16_t cw = (uint16_t)from->host_control_word;
    memset(r, 0, sizeof *r);
    cpu_set(from);
    exits.n = exits.locks = 0;
    tsc = 0x100000000ull;
    g_xbox_guest_cpu_preempt = 0;
    progress = GetTickCount();
    __try {
        unsigned __int64 t;
        host_fpu_reset();
        host_cw_set(cw);
        _mm_setcsr(from->host_mxcsr);
        _mm_lfence();
        t = __rdtsc();
        f();
        _mm_lfence();
        r->cycles = __rdtsc() - t;
    } __except (on_exception(GetExceptionInformation(), r)) {
        if (r->code == EXCEPTION_STACK_OVERFLOW)
            _resetstkoflw();
    }
    {
        const uint16_t cw_end = host_fpu_end(&r->fpu_left);
        host_cw_set(HARNESS_CW);
        cpu_get(&r->cpu);
        r->cpu.host_control_word = cw_end;
    }
    g_xbox_guest_cpu_preempt = 0;
    r->cpu.host_mxcsr = _mm_getcsr() & ~0x3Fu;       /* without the exception flags */
    _mm_setcsr(0x1F80);
}

/* ---- memory ---- */
static FzReplayHeader head;
static FzReplayState *states;
static uint8_t *page_kind;                 /* from the capture */
static uint8_t *shadow;                    /* guest memory as it was at the last sync() */
static uint32_t pages, ram_pages;
typedef struct { uint32_t n, room, *page; uint8_t *data; } Saved;

static __forceinline uint32_t guest_of(uint32_t p)
{
    return p < ram_pages ? p * FZ_REPLAY_PAGE : FZ_REPLAY_CONTIG + (p - ram_pages) * FZ_REPLAY_PAGE;
}
static __forceinline uint8_t *host_of(uint32_t p) { return (uint8_t *)(uintptr_t)(RECOMP_FIXED_BASE + guest_of(p)); }
static __forceinline uint8_t *shadow_of(uint32_t p) { return shadow + p * FZ_REPLAY_PAGE; }

static void die(const char *text, const char *what)
{
    fprintf(stderr, "tree_replay: %s%s (error %u)\n", text, what, (unsigned)GetLastError());
    exit(2);
}

/* The pages written since the last time, and forget them. */
static uint32_t *dirty;
static uint32_t dirty_n;
static void collect(void)
{
    static void **list;
    int w;
    if (!list && !(list = malloc(pages * sizeof *list)))
        die("no memory", "");
    dirty_n = 0;
    for (w = 0; w < 2; w++) {
        ULONG_PTR n = w ? pages - ram_pages : ram_pages, i;
        DWORD size;
        uint8_t *const base = host_of(w ? ram_pages : 0);
        if (n && GetWriteWatch(WRITE_WATCH_FLAG_RESET, base, n * FZ_REPLAY_PAGE, list, &n, &size))
            die("GetWriteWatch", "");
        for (i = 0; i < n; i++)
            dirty[dirty_n++] = (w ? ram_pages : 0) + (uint32_t)((uint8_t *)list[i] - base) / FZ_REPLAY_PAGE;
    }
}
static void forget(void)
{
    ResetWriteWatch(host_of(0), ram_pages * FZ_REPLAY_PAGE);
    if (pages > ram_pages)
        ResetWriteWatch(host_of(ram_pages), (pages - ram_pages) * FZ_REPLAY_PAGE);
}
static void keep_page(Saved *s, uint32_t p, const uint8_t *from)
{
    if (s->n == s->room) {
        s->room = s->room ? s->room * 2 : 64;
        s->page = realloc(s->page, s->room * sizeof *s->page);
        s->data = realloc(s->data, s->room * FZ_REPLAY_PAGE);
        if (!s->page || !s->data)
            die("no memory", "");
    }
    s->page[s->n] = p;
    memcpy(s->data + s->n++ * FZ_REPLAY_PAGE, from, FZ_REPLAY_PAGE);
}
static void keep_dirty(Saved *s)
{
    uint32_t i;
    s->n = 0;
    for (i = 0; i < dirty_n; i++)
        keep_page(s, dirty[i], host_of(dirty[i]));
}
/* Take back what the last run wrote (the pages in dirty). */
static void put_back(void)
{
    uint32_t i;
    for (i = 0; i < dirty_n; i++)
        memcpy(host_of(dirty[i]), shadow_of(dirty[i]), FZ_REPLAY_PAGE);
    forget();
}
/* The shadow catches up; undo keeps the frame's first state of each page. */
static Saved undo;
static uint8_t *in_undo;
static void sync(void)
{
    uint32_t i;
    collect();
    for (i = 0; i < dirty_n; i++) {
        const uint32_t p = dirty[i];
        if (!in_undo[p]) {
            in_undo[p] = 1;
            keep_page(&undo, p, shadow_of(p));
        }
        memcpy(shadow_of(p), host_of(p), FZ_REPLAY_PAGE);
    }
}
static void undo_forget(void)
{
    uint32_t i;
    for (i = 0; i < undo.n; i++)
        in_undo[undo.page[i]] = 0;
    undo.n = 0;
}

/* ---- the functions ---- */
#define FN(va, native, returns) extern void native(void);
#include "functions.def"
#undef FN
enum { R_EAX = 1, R_AX = 2, R_AL = 4, R_EDX = 8, R_ECX = 16, R_XMM0 = 32, R_FP = 64, R_ELSEWHERE = 128 };
enum { D_EAX, D_ECX, D_EDX, D_XMM, D_MMX, D_FLAGS, D_COMPARE, D_LOCKS, DEAD_KINDS };
static const char *const dead_name[DEAD_KINDS] = { "eax", "ecx", "edx", "xmm", "mmx", "eflags", "x87 compare", "locks taken" };

typedef struct {
    char what[96];
    uint32_t count;                        /* different words in all */
    uint32_t at;                           /* guest address, 0: not memory */
    uint32_t want, got;
    int has_values;
} Diff;
enum { F_VALUE, F_REGISTER, F_ESP, F_WRITE, F_WRITE_LOW, F_CALLER, F_X87, F_EXIT, F_CRASH, F_HANG, F_DEAD, FAULTS };
static const char *const fault_name[FAULTS] = { "one bit of a result", "ebx", "esp", "an extra write", "an extra write below the stack",
    "a write into the caller's frame", "a value left on the x87 stack", "an extra kernel call", "a crash", "a hang",
    "dead registers and dead stack only (must pass)" };
typedef struct {
    uint32_t va;
    const char *name, *returns;
    guest_fn native;                       /* NULL: the lifted function itself (--identity) */
    guest_fn lifted;                       /* behind the jump */
    int is_stub;
    uint32_t stub_pop, stub_eax;
    int returns_set, args;
    int wanted;
    uint32_t calls, native_calls, samples, wrong, not_testable, unstable, fell_back, dead[DEAD_KINDS];
    uint32_t timed, planted, through_gen;  /* through_gen: every time native code went to the lifted body */
    double lifted_ns, native_ns;
    uint32_t found[FAULTS], missed[FAULTS];
    char first_wrong[640], first_stop[160], first_unstable[400];
} Function;
#define FUNCTIONS_MAX 1024
static Function fn[FUNCTIONS_MAX];
static int fns;
static Function frame_result;              /* --mode root, and what the test itself left behind */

enum { P_LIFTED, P_OWN, P_NATIVE, P_DRIVE };
static int phase = P_LIFTED;
static int mode_tree, mode_faults;
static uint32_t samples_wanted = 200;
static const char *capture_name = "";
static uint32_t step_now;
static int fell_back_now;
static int current = -1;                   /* the function whose native form is being sampled */

static int find(uint32_t va)
{
    int i;
    for (i = 0; i < fns; i++)
        if (fn[i].va == va)
            return i;
    return -1;
}
/* Native code that asks for sub_X_gen gets the lifted function. */
static void note_fall_back(uint32_t va)
{
    const int i = find(va);
    if (current >= 0 && fn[current].va == va)
        fell_back_now = 1;
    if (i >= 0 && (phase == P_OWN || phase == P_NATIVE))
        fn[i].through_gen++;
}
void replay_call_lifted(uint32_t va)
{
    const int i = find(va);
    note_fall_back(va);
    if (i >= 0)
        fn[i].lifted();
    else
        recomp_lookup(va)();
}

/* ---- comparing ---- */
static void differ(Diff *d, const char *what, uint32_t want, uint32_t got)
{
    if (want == got)
        return;
    if (!d->count++) {
        strncpy(d->what, what, sizeof d->what - 1);
        d->want = want;
        d->got = got;
        d->has_values = 1;
    }
}
static void how_it_ended(const Result *r, char *out, size_t size)
{
    if (r->how == STOPPED && r->stop <= S_KERNEL_UNKNOWN)
        _snprintf(out, size, "%s %u", stop_name[r->stop], r->at);
    else if (r->how == STOPPED)
        _snprintf(out, size, "%s 0x%08X", stop_name[r->stop], r->at);
    else if (r->how == CRASHED && r->code == EXCEPTION_ACCESS_VIOLATION)
        _snprintf(out, size, "access violation at guest 0x%08X (code at 0x%IX, see the .map)", r->at, r->host_pc);
    else
        _snprintf(out, size, "exception %08X (code at 0x%IX, see the .map)", r->code, r->host_pc);
    out[size - 1] = 0;
}

/* The callee's dead stack: from the end of the stack to esp at the return. */
#define STACK_GUESS 0x10000u
static uint32_t dead_from(uint32_t esp)
{
    if (head.stack_lo && esp >= head.stack_lo && esp <= head.stack_hi)
        return head.stack_lo;
    return esp > STACK_GUESS ? esp - STACK_GUESS : 0;
}

static void compare_page(Diff *d, uint32_t p, const uint8_t *want, const uint8_t *got, uint32_t dead_lo, uint32_t dead_hi,
                         uint32_t args_lo, uint32_t args_hi)
{
    const uint32_t *w = (const uint32_t *)want, *g = (const uint32_t *)got;
    const uint32_t va = guest_of(p);
    uint32_t i;
    if (!memcmp(want, got, FZ_REPLAY_PAGE))
        return;
    for (i = 0; i < FZ_REPLAY_PAGE / 4; i++) {
        const uint32_t a = va + 4 * i;
        if (w[i] == g[i] || (a >= dead_lo && a < dead_hi) || (a >= args_lo && a < args_hi))
            continue;
        if (!d->count)
            d->at = a;
        differ(d, a >= dead_hi && a < dead_hi + 0x400 ? "memory (the caller's stack)" : "memory", w[i], g[i]);
    }
}

/* Memory now against the lifted run's (after), and the shadow where that wrote nothing. */
static void compare_memory(Diff *d, const Saved *after, uint32_t dead_lo, uint32_t dead_hi, uint32_t args_lo, uint32_t args_hi)
{
    static uint8_t *seen;
    uint32_t i;
    if (!seen && !(seen = calloc(pages, 1)))
        die("no memory", "");
    for (i = 0; i < after->n; i++) {
        seen[after->page[i]] = 1;
        compare_page(d, after->page[i], after->data + i * FZ_REPLAY_PAGE, host_of(after->page[i]), dead_lo, dead_hi, args_lo, args_hi);
    }
    for (i = 0; i < dirty_n; i++)
        if (!seen[dirty[i]])
            compare_page(d, dirty[i], shadow_of(dirty[i]), host_of(dirty[i]), dead_lo, dead_hi, args_lo, args_hi);
    for (i = 0; i < after->n; i++)
        seen[after->page[i]] = 0;
}

static void compare_exits(Diff *d, const Exits *want, const Exits *got)
{
    uint32_t i, k;
    for (i = 0; i < want->n && i < got->n && i < EXITS_MAX; i++)
        for (k = 0; k < 5; k++)
            if ((&want->list[i].what)[k] != (&got->list[i].what)[k]) {
                char what[80];
                sprintf(what, k ? "kernel call or stub %u (0x%X), argument %u" : "kernel call or stub %u (0x%X): another one",
                        i + 1, want->list[i].what, k);
                differ(d, what, (&want->list[i].what)[k], (&got->list[i].what)[k]);
                return;
            }
    differ(d, "number of kernel calls and stubs", want->n, got->n);
}

static void compare(const Function *f, const Result *l, const Exits *lx, const Saved *after, const Result *n, uint32_t entry_esp,
                    Diff *d, uint32_t *dead)
{
    const FzReplayState *a = &l->cpu, *b = &n->cpu;
    const int r = f->returns_set;
    int i;
    memset(d, 0, sizeof *d);
    if (n->how != RAN) {
        how_it_ended(n, d->what, sizeof d->what);
        d->count = 1;
        return;
    }
    differ(d, "esp", a->esp, b->esp);
    differ(d, "ebx", a->ebx, b->ebx);
    differ(d, "esi", a->esi, b->esi);
    differ(d, "edi", a->edi, b->edi);
    differ(d, "ebp", a->ebp, b->ebp);
    differ(d, "ebp (g_seh_ebp)", a->seh_ebp, b->seh_ebp);
    differ(d, "fs", a->fs_base, b->fs_base);
    differ(d, "direction flag", a->df, b->df);
    differ(d, "x87 stack top", a->fp_top, b->fp_top);
    if (a->fp_top == b->fp_top && a->fp_top)
        for (i = a->fp_top; i < 8; i++)
            if (memcmp(&a->fp[i], &b->fp[i], 8)) {
                char what[64];
                sprintf(what, "st(%d), as a float", i - a->fp_top);
                if (!d->count) {                          /* the values a float can show */
                    const float want = (float)a->fp[i], got = (float)b->fp[i];
                    uint32_t w, g;
                    memcpy(&w, &want, 4);
                    memcpy(&g, &got, 4);
                    differ(d, what, w, g);
                    if (!d->count) {                      /* less than a float shows */
                        memcpy(&w, &a->fp[i], 4);
                        memcpy(&g, &b->fp[i], 4);
                        differ(d, "st(0), low word of the double", w, w == g ? ~g : g);
                    }
                } else
                    d->count++;
            }
    differ(d, "x87 control word", a->fp_control_word, b->fp_control_word);
    differ(d, "MXCSR", a->mxcsr, b->mxcsr);
    differ(d, "the host's x87 control word", a->host_control_word, b->host_control_word);
    differ(d, "the host's MXCSR", a->host_mxcsr, b->host_mxcsr);
    differ(d, "values left in the host's x87", l->fpu_left, n->fpu_left);
    if (r & R_EAX) differ(d, "eax", a->eax, b->eax);
    if (r & R_AX) differ(d, "ax", a->eax & 0xFFFF, b->eax & 0xFFFF);
    if (r & R_AL) differ(d, "al", a->eax & 0xFF, b->eax & 0xFF);
    if (r & R_EDX) differ(d, "edx", a->edx, b->edx);
    if (r & R_ECX) differ(d, "ecx", a->ecx, b->ecx);
    if (r & R_XMM0) differ(d, "xmm0", a->xmm[0][0], b->xmm[0][0]);
    compare_exits(d, lx, &exits);
    compare_memory(d, after, dead_from(a->esp), a->esp, entry_esp + 4, entry_esp + 4 + 4 * f->args);
    if (dead) {
        dead[D_EAX] += !(r & R_EAX) && a->eax != b->eax;
        dead[D_ECX] += !(r & R_ECX) && a->ecx != b->ecx;
        dead[D_EDX] += !(r & R_EDX) && a->edx != b->edx;
        dead[D_XMM] += memcmp(a->xmm, b->xmm, sizeof a->xmm) != 0;
        dead[D_MMX] += memcmp(a->mm, b->mm, sizeof a->mm) != 0;
        dead[D_FLAGS] += a->eflags != b->eflags;
        dead[D_COMPARE] += a->fp_cmp != b->fp_cmp || a->fp_cc != b->fp_cc;
        dead[D_LOCKS] += lx->locks != exits.locks;
    }
}

static void describe(const Diff *d, const FzReplayState *at, char *out, size_t size)
{
    int n = 0;
    float w, g;
    memcpy(&w, &d->want, 4);
    memcpy(&g, &d->got, 4);
    n += _snprintf(out + n, size - n, "%s", d->what);
    if (d->at)
        n += _snprintf(out + n, size - n, " at 0x%08X", d->at);
    if (d->has_values)
        n += _snprintf(out + n, size - n, ": lifted %08X (%.9g), native %08X (%.9g); %u different in all",
                       d->want, w, d->got, g, d->count);
    n += _snprintf(out + n, size - n, "\n      in %s, frame %u, ecx %08X, stack %08X %08X %08X %08X %08X, called from 0x%08X", capture_name,
                   step_now, at->ecx, MEM32(at->esp + 4), MEM32(at->esp + 8), MEM32(at->esp + 12), MEM32(at->esp + 16),
                   MEM32(at->esp + 20), MEM32(at->esp));
    out[size - 1] = 0;
}

/* ---- planted mistakes ---- */
static int fault;
static uint32_t fault_at;                  /* a word the function changes, 0: none */
static guest_fn fault_native;
static void with_fault(void)
{
    static volatile uint32_t sink;
    uint32_t i;
    fault_native();
    switch (fault) {
    case F_VALUE:
        if (fault_at)
            MEM32(fault_at) ^= 1;
        else if (fn[current].returns_set & R_FP)
            *(uint64_t *)&g_fp_stack[g_fp_top & 7] ^= 1ull << 29;      /* the lowest bit of the float */
        else
            g_eax ^= 1;
        break;
    case F_REGISTER: g_ebx ^= 4; break;
    case F_ESP: g_esp += 4; break;
    case F_WRITE: MEM32(head.ram_size / 2 + 0x120) ^= 0x80000000u; break;
    case F_WRITE_LOW: MEM32(dead_from(g_esp) - 8) += 1; break;
    case F_CALLER: MEM32(g_esp + 0x20) += 1; break;
    case F_X87: g_fp_top = (g_fp_top + 7) & 7; break;
    case F_EXIT: note_exit(160, 2, 0, 0, 0); break;
    case F_CRASH: sink = *(volatile uint32_t *)16; break;
    case F_HANG: for (;;) RECOMP_BACK_EDGE(fn[current].va);
    case F_DEAD:
        if (!(fn[current].returns_set & R_ECX)) g_ecx = 0xDEAD0001u;
        if (!(fn[current].returns_set & R_EDX)) g_edx = 0xDEAD0002u;
        for (i = 1; i <= 8; i++)
            MEM32(g_esp - 4 * i) = 0xDEAD0010u + i;
        break;
    }
}

/* ---- a sample ---- */
static double cycles_per_ns = 1;
static unsigned __int64 empty_cycles;
static void nothing(void) { }

static void lifted_itself(void) { fn[current].lifted(); }
static guest_fn native_of(int i) { return fn[i].native ? fn[i].native : lifted_itself; }

/* The best of a few calls on warm pages: the pages are put back before each, so
 * neither side pays Windows for the first write to one. */
static void measure(Function *f, guest_fn native, const FzReplayState *from, const Saved *after)
{
    unsigned __int64 best[2] = { ~0ull, ~0ull };
    uint32_t i, k;
    int side;
    for (k = 0; k < 24; k++) {
        Result r;
        side = k & 1;
        phase = side ? P_OWN : P_LIFTED;
        run(side ? native : f->lifted, from, &r);
        for (i = 0; i < after->n; i++)
            memcpy(host_of(after->page[i]), shadow_of(after->page[i]), FZ_REPLAY_PAGE);
        if (r.cycles < best[side])
            best[side] = r.cycles;
    }
    f->lifted_ns += (double)(__int64)(best[0] - min(best[0], empty_cycles)) / cycles_per_ns;
    f->native_ns += (double)(__int64)(best[1] - min(best[1], empty_cycles)) / cycles_per_ns;
    f->timed++;
    collect();                             /* a page only the native side writes is put back as well */
    put_back();
}

static void plant(Function *f, guest_fn native, const FzReplayState *from, const Result *l, const Exits *lx, const Saved *after)
{
    const uint32_t lo = dead_from(l->cpu.esp), hi = l->cpu.esp;
    uint32_t i, k;
    int on_lifted = 0;
    Result r;
    Diff d;
    fault_at = 0;
    for (i = 0; i < after->n && !fault_at; i++) {
        const uint32_t *now = (const uint32_t *)(after->data + i * FZ_REPLAY_PAGE), *was = (const uint32_t *)shadow_of(after->page[i]);
        for (k = 0; k < FZ_REPLAY_PAGE / 4 && !fault_at; k++) {
            const uint32_t a = guest_of(after->page[i]) + 4 * k;
            if (now[k] != was[k] && !(a >= lo && a < hi) && !(a > from->esp && a <= from->esp + 4u * f->args))
                fault_at = a;
        }
    }
    fault_native = native;
    for (fault = 0; fault < FAULTS; fault++) {
        if (fault == F_VALUE && !fault_at && !(f->returns_set & (R_FP | R_EAX | R_AX | R_AL)))
            continue;                      /* no result to change */
        if (fault == F_HANG && f->found[F_HANG])
            continue;
        phase = P_OWN;
        fell_back_now = 0;
        run(with_fault, from, &r);
        collect();
        compare(f, l, lx, after, &r, from->esp, &d, NULL);
        put_back();
        if (f->native && fell_back_now) {  /* the fault was laid on lifted code: says nothing about the native */
            on_lifted = 1;
            break;
        }
        if ((d.count != 0) == (fault != F_DEAD))
            f->found[fault]++;
        else {
            f->missed[fault]++;
            printf("  0x%08X %s: %s -- %s%s\n", f->va, f->name, fault_name[fault],
                   fault == F_DEAD ? "reported as a difference: " : "NOT FOUND", fault == F_DEAD ? d.what : "");
        }
    }
    f->planted += !on_lifted;
}

static Exits lifted_exits;
static void sample(int i, const FzReplayState *from)
{
    static Saved after;
    Function *const f = &fn[i];
    const guest_fn native = native_of(i);
    Result l, n;
    Diff d;

    f->samples++;
    doing = f->name;
    doing_va = f->va;
    sync();
    phase = P_LIFTED;
    run(f->lifted, from, &l);
    lifted_exits = exits;
    collect();
    keep_dirty(&after);
    put_back();
    if (l.how != RAN) {
        if (!f->not_testable++)
            how_it_ended(&l, f->first_stop, sizeof f->first_stop);
        return;
    }

    /* the lifted code twice: the same, or nothing below means anything */
    run(f->lifted, from, &n);
    collect();
    memset(&d, 0, sizeof d);
    if (n.how != RAN || memcmp(&l.cpu, &n.cpu, sizeof l.cpu))
        differ(&d, "registers", 0, 1);
    compare_exits(&d, &lifted_exits, &exits);
    compare_memory(&d, &after, 0, 0, 0, 0);
    if (d.count && !f->unstable++)
        describe(&d, from, f->first_unstable, sizeof f->first_unstable);
    put_back();

    current = i;
    if (mode_faults) {
        if (f->planted < 3)
            plant(f, native, from, &l, &lifted_exits, &after);
    }
    phase = mode_tree ? P_NATIVE : P_OWN;
    fell_back_now = 0;
    run(native, from, &n);
    collect();
    compare(f, &l, &lifted_exits, &after, &n, from->esp, &d, f->dead);
    if (d.count) {
        if (!f->wrong++) {
            put_back();                    /* describe() reads the arguments */
            describe(&d, from, f->first_wrong, sizeof f->first_wrong);
        }
    }
    put_back();
    f->fell_back += f->native && fell_back_now;
    if (!d.count && f->timed < 16 && !mode_faults)
        measure(f, native, from, &after);
    current = -1;
}

/* About samples_wanted of all the calls, and more of the first: all of the first
 * eighth, then every 2nd, 4th ... as they go on. */
static int take_sample(Function *f)
{
    const uint32_t n = f->calls++, part = samples_wanted / 8;
    uint32_t every = 1, from = part;
    if (!f->wanted)
        return 0;
    if (!samples_wanted || !part)
        return 1;
    while (n >= from) {
        every *= 2;
        from += part * every;
    }
    return n % every == 0;
}

/* --plant: the word that the last call of one function in a frame wrote */
static int plant_in = -1;
static uint32_t plant_calls, plant_last, plant_word;
static uint8_t *plant_before;
static void plant_a_word(guest_fn body, uint32_t esp)
{
    uint32_t p, k;
    if (!plant_before && !(plant_before = VirtualAlloc(NULL, pages * FZ_REPLAY_PAGE, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE)))
        die("no memory", "");
    for (p = 0; p < pages; p++)
        if (page_kind[p] != FZ_REPLAY_ABSENT)
            memcpy(plant_before + (size_t)p * FZ_REPLAY_PAGE, host_of(p), FZ_REPLAY_PAGE);
    body();
    for (p = 0; p < pages; p++) {
        const uint32_t *was = (const uint32_t *)(plant_before + (size_t)p * FZ_REPLAY_PAGE), *now = (const uint32_t *)host_of(p);
        if (page_kind[p] == FZ_REPLAY_ABSENT || !memcmp(was, now, FZ_REPLAY_PAGE))
            continue;
        for (k = 0; k < FZ_REPLAY_PAGE / 4; k++) {
            const uint32_t a = guest_of(p) + 4 * k;
            if (was[k] != now[k] && !(a >= dead_from(esp) && a < esp + 0x400)) {
                plant_word = a;
                MEM32(a) ^= 1;
                return;
            }
        }
    }
}

/* Every call of a tested function or stub comes here first. */
static void __cdecl hook(int i)
{
    Function *const f = &fn[i];
    if (i == plant_in) {
        plant_calls++;
        if (phase == P_NATIVE && plant_calls == plant_last) {
            f->native_calls++;
            plant_a_word(f->lifted, g_esp);
            return;
        }
    }
    if (f->is_stub) {
        const uint32_t a = g_esp;
        note_exit(f->va, g_ecx, f->stub_pop > 0 ? MEM32(a + 4) : 0, f->stub_pop > 4 ? MEM32(a + 8) : 0, f->stub_pop > 8 ? MEM32(a + 12) : 0);
        f->calls++;
        g_eax = f->stub_eax;
        g_esp += 4 + f->stub_pop;
        return;
    }
    if (phase == P_NATIVE)
        f->native_calls++;
    if (phase == P_NATIVE && f->wanted && f->native) {
        const int r = f->returns_set, before = current;
        current = i;
        f->native();
        current = before;
        /* a caller that reads what the convention calls dead must show */
        if (!(r & (R_EAX | R_AX | R_AL))) g_eax = 0xDEADEA00u;
        if (!(r & R_ECX)) g_ecx = 0xDEADEC00u;
        if (!(r & R_EDX)) g_edx = 0xDEADED00u;
        return;
    }
    if (phase == P_DRIVE && take_sample(f)) {
        static FzReplayState from;
        const uint16_t cw = host_cw_get();
        const uint32_t sse = _mm_getcsr();
        const unsigned __int64 tsc_before = tsc;
        static Exits exits_before;
        exits_before = exits;
        host_fpu_reset();
        host_cw_set(HARNESS_CW);
        cpu_get(&from);
        from.host_control_word = cw;
        from.host_mxcsr = sse;
        sample(i, &from);
        cpu_set(&from);
        exits = exits_before;
        tsc = tsc_before;
        progress = GetTickCount();
        phase = P_DRIVE;
        host_cw_set(cw);
        _mm_setcsr(sse);
    }
    f->lifted();
}
static int no_way_back(int i)
{
    fprintf(stderr, "tree_replay: 0x%08X %s: no way to follow its lifted code\n", fn[i].va, fn[i].name);
    return 2;
}

#if defined(_M_IX86)
static void count_fall_back(int i) { note_fall_back(fn[i].va); }

/* Length of a first instruction of the kinds the compiler puts there, 0: another. */
static int first_instruction(const uint8_t *p)
{
    int n = 0;
    if (p[0] == 0x64)                                                    /* fs: */
        n = 1;
    if (p[n] == 0xA1 || (p[n] == 0x68 && !n))                            /* mov eax, [address]; push constant */
        return n + 5;
    if (p[n] == 0x8B) {                                                  /* mov register, register or memory */
        const int mod = p[n + 1] >> 6, rm = p[n + 1] & 7;
        const int sib = mod != 3 && rm == 4;
        const int address = mod == 2 || (mod == 0 && (rm == 5 || (sib && (p[n + 2] & 7) == 5)));
        return n + 2 + sib + (address ? 4 : mod == 1);
    }
    return 0;
}

/* Turn the first two bytes of f (one instruction: /hotpatch) into a jump to code
 * that calls to(index), then returns or goes on with f. Returns f as it was. */
static guest_fn put_jump(guest_fn f, void (__cdecl *to)(int), int index, int go_on)
{
    static uint8_t *code, *end;
    uint8_t *const at = (uint8_t *)f, *rest, *c;
    const int first = first_instruction(at);
    DWORD old;
    int i;
    if (!first && at[0] != 0xE9)
        return NULL;
    for (i = 1; i <= 5; i++)                                             /* room before it: /FUNCTIONPADMIN:5 */
        if (at[-i] != 0xCC && at[-i] != 0x90)
            return NULL;
    if (!code || code + 64 > end) {
        code = VirtualAlloc(NULL, 0x10000, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE);
        if (!code)
            die("no memory", "");
        end = code + 0x10000;
    }
    if (first) {                                                         /* a copy of it, then on to the second */
        rest = code;
        memcpy(rest, at, first);
        rest[first] = 0xE9;
        *(int32_t *)(rest + first + 1) = (int32_t)(at + first - (rest + first + 5));
    } else                                                               /* glue.c: all it does is go on to sub_X_gen */
        rest = at + 5 + *(int32_t *)(at + 1);
    c = code + 32;
    code += 64;
    c[0] = 0x68; memcpy(c + 1, &index, 4);                               /* push index */
    c[5] = 0xE8; *(int32_t *)(c + 6) = (int32_t)((uint8_t *)to - (c + 10));
    c[10] = 0x83; c[11] = 0xC4; c[12] = 0x04;                            /* add esp, 4 */
    c[13] = go_on ? 0xE9 : 0xC3;
    if (go_on)
        *(int32_t *)(c + 14) = (int32_t)(rest - (c + 18));
    if (!VirtualProtect(at - 5, 7, PAGE_EXECUTE_READWRITE, &old))
        die("VirtualProtect", "");
    at[-5] = 0xE9;
    *(int32_t *)(at - 4) = (int32_t)(c - at);
    at[0] = 0xEB; at[1] = 0xF9;                                          /* jmp $-5 */
    return (guest_fn)rest;
}

typedef struct { uint32_t va; guest_fn gen; } Gen;
extern const Gen replay_gens[];
extern const int replay_gens_n;

/* The jumps into the lifted code; 0: done. */
static int follow(void)
{
    int i, k;
    for (i = 0; i < fns; i++) {
        const guest_fn f = recomp_lookup(fn[i].va);
        if (!f || !(fn[i].lifted = put_jump(f, hook, i, 0)))     /* no function; or its first instruction, /hotpatch, /FUNCTIONPADMIN:5 */
            return no_way_back(i);
    }
    /* a wrapped function's lifted body, when native code calls it by its name */
    for (i = 0; i < replay_gens_n; i++)
        if ((k = find(replay_gens[i].va)) >= 0 && fn[k].native && !put_jump(replay_gens[i].gen, count_fall_back, k, 1))
            return no_way_back(k);
    return 0;
}
/* tests/render_replay: a function that is not in fn[] goes to to(index) instead. Its lifted body, NULL: no way. */
static guest_fn follow_other(uint32_t va, void (__cdecl *to)(int), int index) { return put_jump(recomp_lookup(va), to, index, 0); }
static int self_test(void) { return 0; }
#else
/* glue.c: the lifted bodies under names of their own. Every other name of such a
 * function leads here with its place in this table. */
typedef struct { uint32_t va; guest_fn body; } Raw;
extern const Raw replay_raws[];
extern const int replay_raws_n;
static int fn_of_raw[4096];                /* 1 + the place in fn[], 0: not followed */
static struct { void (*to)(int); int index; } other_of_raw[4096];

void replay_enter(int raw)
{
    if (fn_of_raw[raw])
        hook(fn_of_raw[raw] - 1);
    else if (other_of_raw[raw].to)
        other_of_raw[raw].to(other_of_raw[raw].index);
    else
        replay_raws[raw].body();
}
void replay_fall_back(int raw)
{
    const int i = fn_of_raw[raw] - 1;
    note_fall_back(replay_raws[raw].va);
    if (i >= 0)
        fn[i].lifted();
    else
        replay_raws[raw].body();
}
static int follow(void)
{
    int i, k;
    if (replay_raws_n > (int)(sizeof fn_of_raw / sizeof *fn_of_raw))
        die("too many wrapped functions", "");
    for (k = 0; k < replay_raws_n; k++)
        if ((i = find(replay_raws[k].va)) >= 0) {
            fn_of_raw[k] = i + 1;
            fn[i].lifted = replay_raws[k].body;
        }
    for (i = 0; i < fns; i++)
        if (!fn[i].lifted)                 /* no wrapper in the game: name it in REPLAY_ALSO */
            return no_way_back(i);
    return 0;
}

/* tests/render_replay: a function that is not in fn[] goes to to(index) instead. Its lifted body, NULL: no way. */
static guest_fn follow_other(uint32_t va, void (*to)(int), int index)
{
    int k;
    for (k = 0; k < replay_raws_n; k++)
        if (replay_raws[k].va == va) {
            other_of_raw[k].to = to;
            other_of_raw[k].index = index;
            return replay_raws[k].body;
        }
    return NULL;
}

static uint32_t bodies;
static void a_body(void) { bodies++; }
extern void sub_000DD220(void);
extern void sub_000DD220_gen(void);
/* Name, address and lookup lead to the hook, the hook to the body: once each. */
static int self_test(void)
{
    const int i = find(0x000DD220u);
    void (*volatile address)(void) = sub_000DD220;
    const guest_fn looked_up = recomp_lookup(0x000DD220u);
    uint32_t way, bad = 0;
    fn[i].lifted = a_body;
    for (way = 0; way < 4; way++) {
        const uint32_t through = fn[i].through_gen;
        static const char *const name[] = { "a call by name", "a call by address", "a lookup", "the lifted body by name" };
        phase = way == 3 ? P_OWN : P_LIFTED;
        bodies = 0;
        if (way == 0) sub_000DD220();
        else if (way == 1) address();
        else if (way == 2) looked_up();
        else sub_000DD220_gen();
        printf("%s: the body ran %u times, %u fallbacks\n", name[way], bodies, fn[i].through_gen - through);
        bad += bodies != 1 || fn[i].through_gen - through != (way == 3);
    }
    printf("%s\n", bad ? "FAILED" : "passed");
    return bad != 0;
}
#endif

/* ---- captures ---- */
static uint8_t *hold(uint32_t guest, uint32_t size)
{
    uint8_t *want = (uint8_t *)(uintptr_t)(RECOMP_FIXED_BASE + guest);
    if (VirtualAlloc(want, size, MEM_RESERVE | MEM_COMMIT | MEM_WRITE_WATCH, PAGE_READWRITE) != want)
        die("the guest's address is taken; run again. ", guest ? "contiguous window" : "RAM");
    return want;
}

static int precision;                      /* --precision, 0: as captured */
static void load(const char *path)
{
    FILE *f = fopen(path, "rb");
    FzReplayHeader h;
    uint32_t p, i;
    DWORD old;
    if (!f || fread(&h, sizeof h, 1, f) != 1 || h.magic != FZ_REPLAY_MAGIC || h.header_size != sizeof h
        || h.state_size != sizeof(FzReplayState) || !h.entries || h.entries > 100000)
        die("not a capture of this version: ", path);
    if (h.ram_size != ((uint32_t)RECOMP_ADDR_MASK & 0x7FFFFFFFu) + 1 || h.contig_size > h.ram_size)
        die("the capture has another size of RAM than this build (REPLAY_RAM_MB): ", path);
    if (!pages) {
        ram_pages = h.ram_size / FZ_REPLAY_PAGE;
        pages = ram_pages + h.contig_size / FZ_REPLAY_PAGE;
        page_kind = malloc(pages);
        dirty = malloc(pages * sizeof *dirty);
        in_undo = calloc(pages, 1);
        shadow = VirtualAlloc(NULL, pages * FZ_REPLAY_PAGE, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
        if (!page_kind || !dirty || !in_undo || !shadow)
            die("no memory", "");
    } else if (h.ram_size != head.ram_size || h.contig_size != head.contig_size)
        die("captures of different sizes in one run: ", path);
    head = h;
    states = realloc(states, h.entries * sizeof *states);
    if (!states || fread(states, sizeof *states, h.entries, f) != h.entries || fread(page_kind, 1, pages, f) != pages)
        die("short file: ", path);
    VirtualProtect(host_of(0), ram_pages * FZ_REPLAY_PAGE, PAGE_READWRITE, &old);
    if (pages > ram_pages)
        VirtualProtect(host_of(ram_pages), (pages - ram_pages) * FZ_REPLAY_PAGE, PAGE_READWRITE, &old);
    for (p = 0; p < pages; p++) {
        if (page_kind[p] != FZ_REPLAY_STORED)
            memset(host_of(p), 0, FZ_REPLAY_PAGE);
        else if (fread(host_of(p), FZ_REPLAY_PAGE, 1, f) != 1)
            die("short file: ", path);
    }
    fclose(f);
    memcpy(shadow, host_of(0), ram_pages * FZ_REPLAY_PAGE);
    if (pages > ram_pages)
        memcpy(shadow_of(ram_pages), host_of(ram_pages), (pages - ram_pages) * FZ_REPLAY_PAGE);
    for (p = 0; p < pages; p = i) {        /* what the game had no memory at must fault here too */
        for (i = p + 1; i < pages && i != ram_pages && page_kind[i] == page_kind[p]; i++)
            ;
        if (page_kind[p] == FZ_REPLAY_ABSENT)
            VirtualProtect(host_of(p), (i - p) * FZ_REPLAY_PAGE, PAGE_NOACCESS, &old);
    }
    forget();
    undo_forget();
    for (i = 0; i < h.entries && precision; i++) {
        states[i].fp_control_word = (states[i].fp_control_word & ~0x300u) | (precision == 53 ? 0x200 : 0);
        states[i].host_control_word = 0;
    }
    for (i = 0; i < h.entries; i++)        /* an x64 capture has no x87: the title's precision then */
        if (!states[i].host_control_word)
            states[i].host_control_word = states[i].fp_control_word & 0x300 ? 0x027F : 0x007F;
}

static void read_xbe(const char *path)
{
    static const uint32_t key = 0x5B6D40B6u;       /* the thunk address of a retail executable is XORed with it */
    FILE *f = fopen(path, "rb");
    uint8_t *x;
    long size;
    uint32_t base, n, at, i, k, table;
    if (!f || fseek(f, 0, SEEK_END) || (size = ftell(f)) < 0x1000 || fseek(f, 0, SEEK_SET) || !(x = malloc(size))
        || fread(x, 1, size, f) != (size_t)size || memcmp(x, "XBEH", 4))
        die("not an executable of the console: ", path);
    fclose(f);
#define W(o) (*(uint32_t *)(x + (o)))
    base = W(0x104);
    n = W(0x11C);
    at = W(0x120) - base;
    table = W(0x158) ^ key;
    if (n > 256 || at > (uint32_t)size - n * 0x38)
        die("a header this program cannot read: ", path);
    g_xbox_code_hi = 0;
    for (i = 0; i < n; i++, at += 0x38) {
        const uint32_t va = W(at + 4), vsize = W(at + 8), raw = W(at + 12), rsize = W(at + 16);
        if (W(at) & 4) {                           /* executable */
            if (va < g_xbox_code_lo) g_xbox_code_lo = va;
            if (va + vsize > g_xbox_code_hi) g_xbox_code_hi = va + vsize;
        }
        if (table >= va && table < va + rsize)
            for (k = 0; k < KERNEL_SLOTS && raw + table - va + 4 * k + 4 <= (uint32_t)size && W(raw + table - va + 4 * k); k++)
                ordinal_of[k] = (uint16_t)(W(raw + table - va + 4 * k) & 0x7FFF);
    }
#undef W
    free(x);
    if (!ordinal_of[0])
        die("no kernel imports found in ", path);
}

/* ---- a frame ---- */
static guest_fn root_of(const FzReplayState *s)
{
    const guest_fn f = recomp_lookup(s->root);
    if (!f)
        die("the root is no lifted function", "");
    return f;
}

static void frame_wrong(const char *what, const Diff *d, const FzReplayState *from)
{
    if (!frame_result.wrong++) {
        const int n = _snprintf(frame_result.first_wrong, sizeof frame_result.first_wrong, "%s: ", what);
        describe(d, from, frame_result.first_wrong + n, sizeof frame_result.first_wrong - n);
    }
}
static void frame_stopped(const Result *r)
{
    char how[160];
    if (frame_result.not_testable++)
        return;
    how_it_ended(r, how, sizeof how);
    _snprintf(frame_result.first_stop, sizeof frame_result.first_stop, "%s, in %s", how, capture_name);
}

/* All lifted twice, then all native. Memory goes on from the lifted result. */
static int frame_native(const FzReplayState *from)
{
    static Saved after;
    const guest_fn root = root_of(from);
    const int listed = find(from->root);       /* what a root that is no frame gives back */
    Result l, n;
    Diff d;
    uint32_t i;
    frame_result.returns_set = listed < 0 ? 0 : fn[listed].returns_set;
    frame_result.args = listed < 0 ? 0 : fn[listed].args;
    frame_result.samples++;
    sync();
    phase = P_LIFTED;
    run(root, from, &l);
    lifted_exits = exits;
    collect();
    keep_dirty(&after);
    put_back();
    if (l.how != RAN) {
        frame_stopped(&l);
        return 0;
    }
    plant_calls = 0;
    run(root, from, &n);
    collect();
    memset(&d, 0, sizeof d);
    if (n.how != RAN || memcmp(&l.cpu, &n.cpu, sizeof l.cpu))
        differ(&d, "registers", 0, 1);
    compare_memory(&d, &after, 0, 0, 0, 0);
    put_back();
    if (d.count) {
        frame_result.unstable++;
        frame_wrong("lifted code, run twice", &d, from);
    }
    phase = P_NATIVE;
    plant_last = plant_calls;              /* of the run just made */
    plant_calls = plant_word = 0;
    run(root, from, &n);
    collect();
    compare(&frame_result, &l, &lifted_exits, &after, &n, from->esp, &d, frame_result.dead);
    if (plant_in >= 0) {
        uint32_t want = plant_word ? *(uint32_t *)(shadow + (size_t)(plant_word < FZ_REPLAY_CONTIG ? plant_word
                                         : plant_word - FZ_REPLAY_CONTIG + ram_pages * FZ_REPLAY_PAGE)) : 0;
        const uint32_t page = plant_word & ~(FZ_REPLAY_PAGE - 1u);
        for (i = 0; i < after.n; i++)
            if (guest_of(after.page[i]) == page)
                want = *(uint32_t *)(after.data + i * FZ_REPLAY_PAGE + (plant_word - page));
        i = plant_word && d.count && MEM32(plant_word) != want;
        printf("%s: a bit planted at 0x%08X after call %u: %s (%u words different, first at 0x%08X)\n", capture_name, plant_word,
               plant_last, !plant_word ? "NOTHING WRITTEN" : i ? "found" : "NOT FOUND", d.count, d.at);
        frame_result.found[F_VALUE] += i != 0;
        frame_result.missed[F_VALUE] += i == 0;
    }
    put_back();
    if (d.count)
        frame_wrong("the frame", &d, from);
    for (i = 0; i < after.n; i++)
        memcpy(host_of(after.page[i]), after.data + i * FZ_REPLAY_PAGE, FZ_REPLAY_PAGE);
    sync();
    undo_forget();
    return 1;
}

/* The frame lifted, with samples on the way. It must leave what the lifted code
 * leaves without them: random numbers drawn once, nothing of a sample behind. */
static int frame_sampled(const FzReplayState *from)
{
    static Saved after;
    static uint8_t *in_after;
    const guest_fn root = root_of(from);
    Result l, n;
    Diff d;
    uint32_t i;
    if (!in_after && !(in_after = calloc(pages, 1)))
        die("no memory", "");
    frame_result.samples++;
    sync();
    undo_forget();
    phase = P_LIFTED;
    run(root, from, &l);
    collect();
    keep_dirty(&after);
    put_back();
    phase = P_DRIVE;
    run(root, from, &n);
    sync();
    if (l.how != RAN || n.how != RAN) {
        frame_stopped(l.how != RAN ? &l : &n);
        if (l.how != n.how || l.stop != n.stop || l.at != n.at) {
            memset(&d, 0, sizeof d);
            differ(&d, "where the frame stops, with and without samples", l.at, n.at);
            frame_wrong("the test itself", &d, from);
        }
        return 0;
    }
    memset(&d, 0, sizeof d);
    if (memcmp(&l.cpu, &n.cpu, sizeof l.cpu))
        differ(&d, "registers", 0, 1);
    dirty_n = 0;
    compare_memory(&d, &after, 0, 0, 0, 0);
    for (i = 0; i < after.n; i++)
        in_after[after.page[i]] = 1;
    for (i = 0; i < undo.n; i++)
        if (!in_after[undo.page[i]])
            compare_page(&d, undo.page[i], undo.data + i * FZ_REPLAY_PAGE, host_of(undo.page[i]), 0, 0, 0, 0);
    for (i = 0; i < after.n; i++)
        in_after[after.page[i]] = 0;
    if (d.count)
        frame_wrong("the test itself: a frame with samples ends otherwise than one without", &d, from);
    undo_forget();
    return 1;
}

/* ---- the report ---- */
static int mode_root, steps = 1;
static int some;                    /* --some: other images reach what these do not */
static int report(void)
{
    int i, k, bad = 0;
    printf("\n%-10s %-28s %8s %7s %6s %7s %7s %6s %8s %10s %10s  %s\n", "function", "native", "calls", "samples", "differ", "no test",
           "native", "lifted", "to _gen", "lifted ns", "native ns", "");
    for (i = 0; i < fns && !mode_root; i++) {
        const Function *f = &fn[i];
        const uint32_t tested = f->samples - f->not_testable;
        const uint32_t ran_native = f->native && tested > f->fell_back + f->wrong ? tested - f->fell_back - f->wrong : 0;
        const char *say;
        if (f->is_stub || !f->wanted)
            continue;
        say = f->wrong ? "DIFFERENT" : f->unstable ? "UNSTABLE" : !f->calls ? "NOT REACHED" : !f->samples ? "NOT SAMPLED"
            : !tested ? "NOT TESTABLE" : tested == f->fell_back ? "LIFTED PATH ONLY" : "equal";
        if (mode_faults && !(tested && tested == f->fell_back))
            for (k = 0; k < FAULTS; k++)
                if (f->missed[k] || (tested && !f->found[k] && (k != F_VALUE || f->returns_set & (R_FP | R_EAX | R_AX | R_AL))))
                    say = "FAULT NOT FOUND";
        bad += strcmp(say, "equal") != 0 && !(some && !f->calls && !f->wrong);
        /* native: samples that ran the native code to its end and were equal */
        printf("0x%08X %-28s %8u %7u %6u %7u %7u %6u %8u ", f->va, f->name, f->calls, f->samples, f->wrong, f->not_testable, ran_native,
               f->fell_back, f->through_gen);
        if (f->timed)
            printf("%10.1f %10.1f  %s\n", f->lifted_ns / f->timed, f->native_ns / f->timed, say);
        else
            printf("%10s %10s  %s\n", "-", "-", say);
        if (f->wrong) printf("    first difference: %s\n", f->first_wrong);
        if (f->unstable) printf("    the lifted code run twice gave two results (%u samples): %s\n", f->unstable, f->first_unstable);
        if (f->not_testable) printf("    not testable: %s\n", f->first_stop);
        for (k = 0; k < DEAD_KINDS; k++)
            if (f->dead[k])
                printf("    dead, differs: %s in %u\n", dead_name[k], f->dead[k]);
    }
    if (mode_faults) {
        printf("\nplanted in each function, found / not found:\n");
        for (k = 0; k < FAULTS; k++) {
            uint32_t found = 0, missed = 0;
            for (i = 0; i < fns; i++) {
                found += fn[i].found[k];
                missed += fn[i].missed[k];
            }
            printf("  %-48s %5u / %u\n", fault_name[k], found, missed);
        }
    }
    for (i = 0; i < fns; i++)
        if (fn[i].is_stub && fn[i].calls)
            printf("stub 0x%08X %s: %u calls\n", fn[i].va, fn[i].name, fn[i].calls);
    printf("\nframes: %u, differ %u, stopped %u\n", frame_result.samples, frame_result.wrong, frame_result.not_testable);
    if (frame_result.wrong) printf("    first difference: %s\n", frame_result.first_wrong);
    if (frame_result.not_testable) printf("    first stop: %s\n", frame_result.first_stop);
    for (k = 0; k < DEAD_KINDS && mode_root; k++)
        if (frame_result.dead[k])
            printf("    dead, differs: %s in %u\n", dead_name[k], frame_result.dead[k]);
    if (plant_in >= 0) {                   /* here the frame has to differ */
        bad = !frame_result.found[F_VALUE] || frame_result.missed[F_VALUE];
        printf("%s\n", bad ? "FAILED" : "passed");
        return bad ? 1 : 0;
    }
    bad += frame_result.wrong != 0;
    if (mode_root) {
        uint32_t reached = 0;
        bad += frame_result.samples == frame_result.not_testable;
        /* A function whose callers are native too is called as plain C and does not
         * show: no fault, the modes own and tree have tested its entry. */
        for (i = 0; i < fns; i++)
            if (fn[i].wanted && !fn[i].is_stub) {
                if (fn[i].native_calls)
                    reached++;
                else
                    printf("0x%08X %s: not entered from lifted code\n", fn[i].va, fn[i].name);
            }
        if (!reached) {
            printf("no native function ran\n");
            bad++;
        }
    }
    printf("%s\n", bad ? "FAILED" : "passed");
    fflush(stdout);
    return bad ? 1 : 0;
}

static DWORD timeout_ms = 10000;
static DWORD WINAPI watch(void *unused)
{
    (void)unused;
    for (;;) {
        DWORD idle;
        Sleep(50);
        idle = GetTickCount() - progress;
        if ((LONG)idle < (LONG)timeout_ms)
            continue;
        if (idle < timeout_ms + 5000)
            g_xbox_guest_cpu_preempt = 1;  /* the next loop of lifted code ends the run */
        else {
            printf("HANGS in %s (0x%08X), %s: no loop of it asks for the guest's CPU\n", doing, doing_va,
                   phase == P_LIFTED ? "lifted" : phase == P_DRIVE ? "between samples" : "native");
            report();
            ExitProcess(4);
        }
    }
}

/* ---- start ---- */
static int returns_of(const char *text, int *args)
{
    static const struct { const char *name; int bit; } word[] = { { "eax", R_EAX }, { "ax", R_AX }, { "al", R_AL }, { "edx", R_EDX },
        { "ecx", R_ECX }, { "xmm0", R_XMM0 }, { "fp", R_FP }, { "void", 0 }, { "elsewhere", R_ELSEWHERE } };
    char copy[128], *w;
    int set = 0, i;
    strncpy(copy, text, sizeof copy - 1);
    copy[sizeof copy - 1] = 0;
    for (w = strtok(copy, " "); w; w = strtok(NULL, " ")) {
        if (!strncmp(w, "args=", 5)) {
            *args = atoi(w + 5);
            continue;
        }
        for (i = 0; i < (int)(sizeof word / sizeof *word) && strcmp(w, word[i].name); i++)
            ;
        if (i == (int)(sizeof word / sizeof *word))
            die("functions.def: unknown word: ", w);
        set |= word[i].bit;
    }
    return set;
}
static Function *add(uint32_t va, const char *name, guest_fn native, const char *returns)
{
    Function *f = &fn[fns];
    if (fns == FUNCTIONS_MAX)
        die("too many functions", "");
    if (find(va) >= 0)
        die("listed twice: ", name);
    f->va = va;
    f->name = name;
    f->native = native;
    f->returns = returns;
    f->returns_set = returns_of(returns, &f->args);
    f->wanted = !(f->returns_set & R_ELSEWHERE);
    fns++;
    return f;
}
static void each(char *list, void (*with)(uint32_t))
{
    char *w;
    for (w = strtok(list, ","); w; w = strtok(NULL, ","))
        with((uint32_t)strtoul(w, NULL, 0));
}
static void want(uint32_t va)
{
    const int i = find(va);
    if (i < 0) {
        fprintf(stderr, "tree_replay: 0x%08X is not in functions.def\n", va);
        exit(2);
    }
    fn[i].wanted = 1;
}
static void identity(uint32_t va)
{
    const int i = find(va);
    if (i < 0)
        add(va, "(lifted against itself)", NULL, "eax ecx edx xmm0 fp")->wanted = 1;
    else {
        fn[i].native = NULL;
        fn[i].name = "(lifted against itself)";
        fn[i].wanted = 1;
    }
}
static void falls_back(void) { note_fall_back(fn[current].va); fn[current].lifted(); }

/* The registers and stack of the call at 0x000B2520, made up around a call of a
 * function whose ecx may be the race: for replay_capture.c they are the real ones. */
static int recapture(const FzReplayState *s, const char *folder)
{
    char set[MAX_PATH + 32];
    const uint32_t frame = s->esp - 0x50;
    _snprintf(set, sizeof set - 1, "FZ_REPLAY_CAPTURE=%s", folder);
    set[sizeof set - 1] = 0;
    _putenv(set);
    _putenv("FZ_REPLAY_CAPTURE_COUNT=1");
    g_xbox_total_ram = g_xbox_map_size = head.ram_size;
    g_xbox_contig_size = head.contig_size;
    g_xbox_stack_base = head.stack_lo;
    g_xbox_stack_size = head.stack_hi - head.stack_lo;
    cpu_set(s);
    MEM32(frame) = s->edi; MEM32(frame + 4) = s->esi; MEM32(frame + 8) = s->ebp; MEM32(frame + 12) = s->ebx;
    MEM32(frame + 0x18) = 1;                   /* a tick to run */
    MEM32(s->esp) = 0x000B2E69u;
    MEM32(s->ecx + 0x80) = 600;
    g_esp = frame - 0x10;
    MEM32(g_esp) = 0x000B2523u;
    g_ebx = g_esi = g_edi = g_ebp = 0;
    host_cw_set((uint16_t)s->host_control_word);
    FZ_REPLAY_CAPTURE_HOOK();
    host_cw_set(HARNESS_CW);
    printf("%s\n", fz_capture_armed ? "NOT CAPTURED" : "captured");
    return fz_capture_armed != 0;
}

int main(int argc, char **argv)
{
    const char *files[256], *xbe = NULL;
    char *only = NULL, *same = NULL;
    const char *folder = NULL;
    uint32_t root = 0, plant_va = 0, lifted_only = 0;
    int i, k, n = 0, test_self = 0;

    hold(0, ((uint32_t)RECOMP_ADDR_MASK & 0x7FFFFFFFu) + 1);       /* before anything else takes the place */
    hold(FZ_REPLAY_CONTIG, ((uint32_t)RECOMP_ADDR_MASK & 0x7FFFFFFFu) + 1);
    SetThreadAffinityMask(GetCurrentThread(), 1u << (GetCurrentProcessorNumber() & 31));
#define FN(va, native, returns) add(va, #native, native, returns);
#include "functions.def"
#undef FN
#define STUB(address, pop, result) { Function *f = add(address, "stub", NULL, "void"); f->is_stub = 1; f->wanted = 0; \
                                     f->stub_pop = pop; f->stub_eax = result; }
#include "stubs.def"
#undef STUB
    for (i = 1; i < argc; i++) {
        const char *a = argv[i], *v = i + 1 < argc ? argv[i + 1] : NULL;
        if (a[0] != '-') {
            if (n == 256)
                die("too many captures", "");
            files[n++] = a;
            continue;
        }
        if (!strcmp(a, "--some")) {
            some = 1;
            continue;
        }
        if (!strcmp(a, "--self-test")) {
            test_self = 1;
            continue;
        }
        if (!v)
            die("no value for ", a);
        i++;
        if (!strcmp(a, "--xbe")) xbe = v;
        else if (!strcmp(a, "--steps")) steps = atoi(v);
        else if (!strcmp(a, "--samples")) samples_wanted = strtoul(v, NULL, 0);
        else if (!strcmp(a, "--timeout")) timeout_ms = strtoul(v, NULL, 0) * 1000;
        else if (!strcmp(a, "--root")) root = strtoul(v, NULL, 0);
        else if (!strcmp(a, "--recapture")) folder = v;
        else if (!strcmp(a, "--only")) only = argv[i];
        else if (!strcmp(a, "--plant")) plant_va = strtoul(v, NULL, 0);
        else if (!strcmp(a, "--fall-back")) lifted_only = strtoul(v, NULL, 0);
        else if (!strcmp(a, "--precision") && (!strcmp(v, "24") || !strcmp(v, "53"))) precision = atoi(v);
        else if (!strcmp(a, "--identity")) same = argv[i];
        else if (!strcmp(a, "--mode") && !strcmp(v, "own")) ;
        else if (!strcmp(a, "--mode") && !strcmp(v, "tree")) mode_tree = 1;
        else if (!strcmp(a, "--mode") && !strcmp(v, "root")) mode_root = 1;
        else if (!strcmp(a, "--mode") && !strcmp(v, "faults")) { mode_faults = 1; timeout_ms = 1000; }
        else die("unknown option ", a);
    }
    if ((!n && !test_self) || !xbe) {
        fprintf(stderr, "usage: tree_replay --xbe <default.xbe> [--mode own|tree|root|faults] [--steps N] [--only A,B] "
                        "[--identity A,B|all] [--precision 24|53] [--plant A] [--fall-back A] [--root A] [--samples N] "
                        "[--timeout S] <capture.fzr>...\n");
        return 2;
    }
    if (only) {
        for (i = 0; i < fns; i++)
            fn[i].wanted = 0;
        each(only, want);
    }
    if (same && !strcmp(same, "all")) {
        for (i = 0; i < fns; i++)
            if (fn[i].wanted && !fn[i].is_stub)
                identity(fn[i].va);
    } else if (same)
        each(same, identity);
    if (lifted_only) {
        want(lifted_only);
        fn[find(lifted_only)].native = falls_back;
    }
    if (plant_va && (!mode_root || (plant_in = find(plant_va)) < 0))
        die("--plant wants --mode root and a function of functions.def", "");
    read_xbe(xbe);
    recomp_dispatch_init();
    if (follow())
        return 2;
    if (test_self)
        return self_test();

    {
        LARGE_INTEGER f, a, b;
        FzReplayState none;
        Result r;
        unsigned __int64 t;
        QueryPerformanceFrequency(&f);
        QueryPerformanceCounter(&a);
        t = __rdtsc();
        do QueryPerformanceCounter(&b); while (b.QuadPart - a.QuadPart < f.QuadPart / 50);
        cycles_per_ns = (double)(__int64)(__rdtsc() - t) / ((double)(b.QuadPart - a.QuadPart) * 1e9 / (double)f.QuadPart);
        memset(&none, 0, sizeof none);
        none.host_control_word = 0x007F;
        none.host_mxcsr = 0x1F80;
        empty_cycles = ~0ull;
        for (i = 0; i < 100; i++) {
            run(nothing, &none, &r);
            if (r.cycles < empty_cycles)
                empty_cycles = r.cycles;
        }
    }
    frame_result.name = "frame";
    frame_result.returns_set = 0;
    progress = GetTickCount();
    CloseHandle(CreateThread(NULL, 0, watch, NULL, 0, NULL));

    for (k = 0; k < n; k++) {
        const char *name = strrchr(files[k], '/'), *name2 = strrchr(files[k], '\\');
        uint32_t e;
        progress = GetTickCount();
        load(files[k]);
        if (folder)
            return recapture(&states[0], folder);
        capture_name = name2 && name2 > name ? name2 + 1 : name ? name + 1 : files[k];
        for (e = 0; e < head.entries; e++) {
            uint32_t args[16];
            FzReplayState at = states[e];
            if (root)
                at.root = root;
            for (i = 0; i < 16; i++)
                args[i] = MEM32(at.esp + 4 * i);
            for (i = 0; i < steps; i++) {
                int j;
                step_now = head.entries > 1 ? e : (uint32_t)i;
                for (j = 0; j < 16; j++)               /* the callee may have used them up */
                    if (MEM32(at.esp + 4 * j) != args[j])
                        MEM32(at.esp + 4 * j) = args[j];
                if (!(mode_root ? frame_native(&at) : frame_sampled(&at)))
                    break;
            }
            if (i < steps && head.entries > 1)
                load(files[k]);                        /* a frame that stopped leaves half its work */
        }
    }
    return report();
}
