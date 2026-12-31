/* render_state.c against the lifted code: states made up from a race image.
 *   render_replay --xbe X [--cases N] [--seed S] [--faults 1] [--only VA] <capture.fzr>...
 * The comparing, the registers and the timing are tree_replay.c's. */
#define main tree_replay_main
#include "../tree_replay/tree_replay.c"
#undef main

static uint64_t rs = 88172645463325252ull;
static uint32_t rnd(void) { rs ^= rs << 13; rs ^= rs >> 7; rs ^= rs << 17; return (uint32_t)(rs >> 16); }
static uint32_t below(uint32_t n) { return rnd() % n; }
static int pct(uint32_t p) { return below(100) < p; }
static uint32_t rfloat(void)
{
    static const uint32_t odd[] = { 0, 0x80000000u, 0x3F800000u, 0xBF800000u, 0x7F800000u, 0xFF800000u, 1, 0x80000001u, 0x7FC00001u, 0x7F800001u, 0xFFC12345u, 0x4F000000u, 0xCF000000u, 0x7F7FFFFFu };
    float f;
    uint32_t v;
    if (pct(6)) return odd[below(14)];
    f = ((float)(int32_t)rnd()) * (1.0f / 2147483648.0f) * (pct(50) ? 1.0f : 2000.0f);
    memcpy(&v, &f, 4);
    return v;
}
static uint32_t plain(void) { uint32_t v; do v = rfloat(); while ((v & 0x7F800000u) == 0x7F800000u || (v && !(v & 0x7F800000u))); return v; }

/* flavor: 0 anything; 1 usual and nothing to send; 2 usual and something to send */
static int flavor, use_real;
#define DEV 0x3C8A50u
static uint32_t pb_lo, scratch, base_esp;

/* what the library's variables and the words before put are at a call out */
static uint32_t library_now(void)
{
    uint32_t h = 2166136261u, a;
    const uint32_t put = MEM32(DEV);
    for (a = 0x3C85A8u; a < 0x3CB250u; a += 4) h = (h ^ MEM32(a)) * 16777619u;
    for (a = put - 0x100; a < put; a += 4) h = (h ^ MEM32(a)) * 16777619u;
    return h;
}
typedef struct { uint32_t va, pop; int regs; guest_fn real; uint32_t calls; } Out;
static Out out[] = {
    { 0x3BD6C0, 8 }, { 0x3BD370, 0, 1 }, { 0x3BBDF0, 4 }, { 0x3BD990, 4 }, { 0x3C4420, 0 }, { 0x3BD490, 4 }, { 0x3B80D0, 0, 3 },
    { 0x3B7D70, 8 }, { 0x3B7EF0, 8 }, { 0x3B7F30, 8 }, { 0x3B7E80, 12 },
    { 0x3B74D0, 4 }, { 0x3B7D20, 4 }, { 0x3B7880, 4 }, { 0x3B7BF0, 4 }, { 0x3B7C40, 4 }, { 0x3B7CA0, 4 }, { 0x3B7980, 4 }, { 0x3B87F0, 4 },
    { 0x3B8880, 4 }, { 0x3B8920, 4 }, { 0x3B7940, 4 }, { 0x3B78D0, 4 }, { 0x3B79C0, 4 }, { 0x3B7B10, 4 }, { 0x3B7B90, 4 }, { 0x3B7800, 4 },
    { 0x3B8B60, 4 }, { 0x3B8BE0, 4 }, { 0x3B8B00, 4 }, { 0x3B8B30, 4 }, { 0x3B7840, 4 }, { 0x3B7A20, 4 }, { 0x3B8C30, 4 }, { 0x3B7A90, 4 },
    { 0x3B8990, 4 }, { 0x3B89C0, 4 }, { 0x3B8A30, 4 }, { 0x3B8AA0, 4 }, { 0x3B8AC0, 4 }, { 0x3B8AE0, 4 },
};
#define OUTS ((int)(sizeof out / sizeof *out))
/* XGMatrixMultiply. Of two different NaNs the first operand's comes through, and the compiler turned some of the lifted
 * additions round. So either all NaNs of a state are the one the processor makes itself, and the lifted code runs, or they
 * differ (strict) and row_times_matrix runs, which adds its four products from the first to the last. */
static int strict;
static guest_fn real_multiply;
static uint32_t multiplies[2];
#pragma optimize("", off)       /* optimised, a product or a sum may be turned round; order_kept() looks */
static __declspec(noinline) void row_times_matrix(float *out, const float *const row[4], const float *matrix)
{
    __m128 sum = _mm_mul_ps(_mm_loadu_ps(row[0]), _mm_loadu_ps(matrix));
    int i;
    for (i = 1; i < 4; i++) {
        const __m128 product = _mm_mul_ps(_mm_loadu_ps(row[i]), _mm_loadu_ps(matrix + 4 * i));
        sum = _mm_add_ps(sum, product);
    }
    _mm_storeu_ps(out, sum);
}
#pragma optimize("", on)
/* row_times_matrix itself: with a NaN of its own in every word, the first operand of the first product comes through; without
 * that one the second, then the same for the next term. */
static int order_kept(void)
{
    uint32_t v[8][4], b[16], o[4], first, i, k;
    for (first = 0; first < 8; first++) {
        for (i = 0; i < 4; i++) for (k = 0; k < 4; k++) {          /* words 2i: the row, 2i + 1: b, in the order they win */
            v[i][k] = 2 * i >= first ? 0x7FC00000u + 0x100 * (2 * i) + k : 0x3F800000u;
            b[4 * i + k] = 2 * i + 1 >= first ? 0x7FC00000u + 0x100 * (2 * i + 1) + k : 0x3F800000u;
        }
        { const float *const row[4] = { (float *)v[0], (float *)v[1], (float *)v[2], (float *)v[3] };
          row_times_matrix((float *)o, row, (float *)b); }
        for (k = 0; k < 4; k++) if (o[k] != 0x7FC00000u + 0x100 * first + k) return 0;
    }
    return 1;
}
static void __cdecl multiply(int unused)
{
    const uint32_t e = g_esp;
    uint32_t in[2][16], o[16], t[4][4], i, j, k;
    (void)unused;
    multiplies[strict]++;
    if (!strict) { real_multiply(); return; }
    for (i = 0; i < 16; i++) in[0][i] = MEM32(MEM32(e + 8) + 4 * i), in[1][i] = MEM32(MEM32(e + 12) + 4 * i);
    for (i = 0; i < 4; i++) {
        for (j = 0; j < 4; j++) for (k = 0; k < 4; k++) t[j][k] = in[0][4 * i + j];
        { const float *const row[4] = { (float *)t[0], (float *)t[1], (float *)t[2], (float *)t[3] };
          row_times_matrix((float *)o + 4 * i, row, (float *)in[1]); }
    }
    for (i = 0; i < 16; i++) MEM32(MEM32(e + 4) + 4 * i) = o[i];
    g_eax = MEM32(e + 4);
    g_esp = e + 16;
}
static uint32_t lazy_empty;
static void __cdecl call_out(int i)
{
    Out *o = &out[i];
    const uint32_t e = g_esp;
    uint32_t r;
    /* nothing to send: the native D3DDevice_Begin does what it does then by itself. The real one shows that this is all it does. */
    if (o->va == 0x3C4420 && !(MEM32(0x3C85A8) & 0x00FF7F0Fu)) { lazy_empty++; o->real(); return; }
    o->calls++;
    /* where MakeRequestedSpace is called from differs: D3D_MakeSpace or D3DDevice_BeginStateBig, both inlined */
    note_exit(o->va, i ? MEM32(e) : 0, library_now(), o->pop ? MEM32(e + 4) : o->regs & 1 ? g_ecx : 0, o->pop > 4 ? MEM32(e + 8) : o->regs & 2 ? g_edx : 0);
    if (o->pop > 8) note_exit(o->va + 1, MEM32(e + 12), 0, 0, 0);
    if (i == 0) {                          /* room: another place in the pushbuffer */
        const uint32_t put = pb_lo + 0x100 + 0x40 * (exits.n % 8), wanted = MEM32(e + 8);
        MEM32(DEV) = put;
        MEM32(DEV + 4) = put + wanted - 0x204;
        r = put;
    } else if (use_real && i != 1 && i != 2) {
        o->real();
        return;
    } else {
        r = 0xAAAA0000u;
        if (o->va == 0x3B80D0) {
            r = g_edx + 8;
            MEM32(g_edx) = 0x40000; MEM32(g_edx + 4) = 0x1234;
        }
        if (o->va == 0x3C4420) MEM32(0x3C85A8) &= 0xC0000070u;
    }
    g_eax = r; g_ecx = 0xBBBB0000u; g_edx = 0xCCCC0000u;
    g_esp = e + 4 + o->pop;
}

static void words(uint32_t at, int n, uint32_t (*what)(void)) { int i; for (i = 0; i < n; i++) MEM32(at + 4 * i) = what(); }
static void copy(uint32_t to, uint32_t from, int n) { int i; for (i = 0; i < n; i++) MEM32(to + 4 * i) = MEM32(from + 4 * i); }
static void one_nan(uint32_t at, int n) { int i; if (!strict) for (i = 0; i < n; i++) if ((MEM32(at + 4 * i) << 1) > 0xFF000000u) MEM32(at + 4 * i) = 0xFFC00000u; }
static FzReplayState s;
static void arg(int n, uint32_t v) { MEM32(s.esp + 4 + 4 * n) = v; }

static void usual(void)
{
    int i;
    s = states[0];
    s.esp = base_esp - 4 * below(4);
    s.eax = rnd(); s.ecx = rnd(); s.edx = rnd(); s.ebx = rnd(); s.esi = rnd(); s.edi = rnd();
    s.ebp = s.seh_ebp = base_esp + 0x40;
    if (pct(20)) { s.fp_control_word = 0x003F; s.host_control_word = 0x007F; }
    for (i = 0; i < 32; i++) s.xmm[i / 4][i % 4] = plain();
    MEM32(s.esp) = 0x00012345u;
    words(s.esp + 4, 8, rnd);
    MEM32(0x3CB240) = flavor || pct(60) ? 0x8000 : 0x300 + 4 * below(0x400);
    MEM32(DEV) = pb_lo + 0x100 + 4 * below(0x1000);
    MEM32(DEV + 4) = flavor || pct(65) ? MEM32(DEV) + 0x2000 : MEM32(DEV) - 0x20 + 4 * below(0x20);
    MEM32(DEV + 8) = (MEM32(DEV + 8) & ~0x9806u) | (rnd() & 0x9802u);
}
static void matrix(uint32_t at)
{
    int i;
    if (pct(80) || flavor) words(at, 16, plain); else words(at, 16, rfloat);
    if (!flavor && pct(15)) for (i = 1 + below(12); i; i--) MEM32(at + 4 * below(16)) = 0x7F800000u | rnd();   /* NaNs, all different */
    if (pct(50)) { for (i = 0; i < 3; i++) MEM32(at + 12 + 16 * i) = 0; MEM32(at + 60) = 0x3F800000u; }
    one_nan(at, 16);
}
static void one_bit(uint32_t at, uint32_t n) { MEM32(at + 4 * below(n)) ^= 1u << below(32); }

static void upload_state(uint32_t mask, guest_fn lifted)
{
    Result r;
    int j, again = strict;
    static int made_strict;
    usual();
    MEM8(0x554904) = flavor || pct(88);
    if (!below(8) || flavor == 2 || again != made_strict) {
        made_strict = again;
        matrix(0x5DDA50); matrix(0x5DDA90); matrix(0x5DDAD0); matrix(0x5DDB10); matrix(0x5DDB50);
        words(0x55495C, 15, rfloat); words(0x5DA240, 4, rfloat);
        words(0x5DE190, 0x180, rfloat);
    }
    MEM32(0x5548FC) = flavor ? 0x43Fu & (mask | 0x43Fu) : (rnd() & 0x7FF) | (pct(10) ? rnd() << 11 : 0);
    MEM32(0x5DA1F4) = rnd() & 0x1F; MEM32(0x5548F8) = rnd() & 0x12;
    if (flavor == 1 || (!flavor && pct(60))) {      /* sent before: all or most of it is there */
        MEM32(0x5DA1F4) = 0;
        phase = P_LIFTED;
        run(lifted, &s, &r);
        MEM32(0x5DA1F4) = flavor ? 0 : rnd() & 0x1F;
        if (!flavor && pct(50)) one_bit(0x5DE190, 0x180);
        if (!flavor && pct(30)) for (j = 0; j < 5; j++) one_bit(0x5DE190 + 0x44 * 16, 0x1A * 4);
        if (!flavor && pct(20)) one_bit(0x5DDA50, 0x50), one_nan(0x5DDA50, 0x50);
        if (!flavor && pct(20)) MEM32(0x5548F8) = 0x12;
        MEM32(DEV) = pb_lo + 0x100 + 4 * below(0x1000);
        MEM32(DEV + 4) = flavor || pct(65) ? MEM32(DEV) + 0x2000 : MEM32(DEV) - 0x20 + 4 * below(0x20);
    }
    if (flavor == 2) { MEM32(0x5DA1F4) = 0; MEM32(0x5548F8) = 0x12; }
}

static void prepare(uint32_t va, guest_fn lifted)
{
    static const uint32_t counts[] = { 1, 1, 2, 3, 4, 4, 4, 4, 5, 6, 8, 8, 12, 16, 17, 20, 30, 0, 40, 64, 90, 256, 257 };
    static const uint32_t formats[] = { 0x2A, 0x2B, 0x2C, 0x2D, 0x2E, 0x2F, 0x30, 0x31, 0x32, 0x33, 0, 0xFF, 0x24 };
    uint32_t n, reg, a, i;
    strict = !flavor && pct(50);
    switch (va) {
    case 0x1DA670: upload_state(0x1F, lifted); break;
    case 0x1DA830: upload_state(0x3E0, lifted); break;
    case 0x1DAA70: upload_state(0x400, lifted); break;
    case 0x1DAB10: upload_state(0x7FF, lifted); break;
    case 0x1DA100:
        usual();
        MEM8(0x554904) = flavor || pct(85) ? 1 + below(255) : 0;
        n = flavor ? 4 : counts[below(23)];
        reg = below(96);
        a = scratch + 4 * below(8);
        words(a, n * 4 + 4, rfloat);
        if (flavor == 1 || (!flavor && pct(65))) {
            copy(0x5DE190 + reg * 16, a, n * 4);
            if (!flavor && n && pct(60)) one_bit(a, n * 4);
            if (!flavor && n && pct(10)) { i = below(n * 4); MEM32(a + 4 * i) = 0x80000000u; MEM32(0x5DE190 + reg * 16 + 4 * i) = 0; }
        }
        if (!flavor && pct(3)) a = 0x5DE190 + reg * 16 + 4 * below(3);         /* over its own place */
        arg(0, reg); arg(1, a); arg(2, n);
        break;
    case 0x1D9EF0:
        usual();
        MEM8(0x5DA3C0) = flavor ? flavor == 2 : pct(50);
        if (pct(25)) words(0x5DA3C4, 4, flavor || pct(90) ? plain : rfloat);
        one_nan(0x5DA3C4, 4);
        matrix(scratch);
        a = scratch;
        if (!flavor && pct(10)) { static const uint32_t t[] = { 0x5DDA10, 0x5DDA50, 0x5DDA90, 0x5DDAD0 }; a = t[below(4)]; }
        else if (!flavor && pct(5) && !MEM8(0x5DA3C0)) a = 0x5DDA10 - 0x10 + 4 * below(24);
        else if (!MEM8(0x5DA3C0) && pct(30)) a += 4;
        one_nan(0x5DDA10, 0x50);        /* a may be one of these, left by the function before */
        MEM32(0x5DA1F4) = rnd(); MEM32(0x5548F8) = rnd();
        arg(0, a);
        break;
    case 0x1D8D80: case 0x1D8DC0: case 0x1D8E00: case 0x1D8E40:
        usual();
        matrix(scratch); matrix(0x5DDA90); matrix(0x5DDAD0);
        MEM32(0x5DA1F4) = rnd(); MEM32(0x5548F8) = rnd();
        a = scratch + 4 * below(4);
        if (!flavor && pct(10)) a = (va == 0x1D8D80 || va == 0x1D8E00 ? 0x5DDA90 : 0x5DDAD0) + (pct(50) ? 0 : 4 * below(8)) ;
        arg(0, a);
        break;
    case 0x1D8E80:
        usual();
        if (flavor == 1 || (!flavor && pct(50))) arg(0, MEM32(0x5DA1E8));
        else { arg(0, use_real ? 0 : scratch); if (use_real) MEM32(0x5DA1E8) = 1; }
        break;
    case 0x3BACA0: case 0x3BACE0: case 0x3BAD40:
        usual(); arg(0, pct(20) ? 0xFFFFFFFFu : below(16)); for (i = 1; i < 5; i++) arg(i, pct(50) ? rfloat() : rnd()); break;
    case 0x3BAD90: case 0x3BADD0:
        usual(); arg(0, 1 + below(10));
        MEM32(0x3C85A8) = flavor || pct(40) ? rnd() & 0xC0000070u : use_real ? rnd() & (pct(50) ? 0xC000007Fu : 0xC0FF7F7Fu) : rnd();
        if (flavor) MEM32(DEV + 8) &= ~0x1000u;
        break;
    case 0x3B7500:
        usual(); s.ecx = 0x40300 + 4 * below(0x100); s.edx = rnd(); break;
    case 0x25800:
        usual();
        arg(0, flavor == 1 ? below(0x5C) : flavor == 2 ? 0x5C + below(0x2C) : pct(5) ? 0xA6 + below(6) : below(0xA6));
        if (!flavor && pct(2)) arg(0, (uint32_t)-(int32_t)below(8));
        arg(1, pct(50) ? below(3) : rnd());
        MEM32(0x3C85A8) = rnd();
        break;
    case 0x32AB0:
        usual();
        arg(0, below(4)); arg(1, flavor ? below(0x16) : pct(95) ? below(0x20) : pct(50) ? 0x7FFFFFFF : 0u - below(4)); arg(2, pct(50) ? below(6) : rnd());
        MEM32(0x3C85A8) = rnd();
        break;
    case 0x3BB5D0:
        usual();
        reg = below(16);
        for (i = 0; i < 3; i++) { words(scratch + 0x20 * i, 4, rnd); if (pct(60)) MEM32(scratch + 0x20 * i) = (flavor || pct(70) ? 0x01080001u : 0x80000u) | (rnd() & 0x70000000u); }
        words(0x3CAF08 + reg * 12, 3, rnd);
        MEM32(0x3CAF08 + reg * 12) = 16 * below(4);
        MEM32(0x3CAF10 + reg * 12) = !flavor && pct(20) ? 0 : scratch + 0x20 * below(3);
        arg(0, reg); arg(1, !flavor && pct(15) ? 0 : scratch + 0x20 * below(3)); arg(2, 16 * below(4));
        MEM32(0x3C85A8) = rnd();
        break;
    case 0x3BD810:
        usual(); arg(0, flavor ? 0x4E : pct(50) ? below(0x200) : below(0x3000)); break;
    case 0x3B82C0:
        usual();
        MEM32(DEV + 0x1A08) = pct(20) ? 0 : scratch; words(scratch, 6, rnd); MEM8(scratch + 0xD) = (uint8_t)formats[below(13)];
        MEM32(0x3C8A30) = pct(50) ? 0 : rnd(); MEM32(0x3C89EC) = below(4);
        s.ecx = DEV; s.edx = MEM32(DEV);
        break;
    case 0x3BB080:
        usual();
        words(scratch, 64, rnd); words(scratch + 0x200, 8, rnd);
        MEM32(DEV + 0x794) = pct(50) ? 0x3CAFC8 : scratch + 0x200;
        MEM32(0x3CAFCC) = rnd();
        if (flavor == 1 || pct(50)) MEM32(scratch + 0x204) = MEM32(0x3CAFCC) ^ 0x100;
        a = !flavor && pct(20) ? 0 : scratch;
        if (!flavor && pct(5)) a = 0x3CAFDC;
        else if (!flavor && pct(3)) a = 0x3CAFDC + 4 * below(16);
        arg(0, a); arg(1, below(136)); MEM32(0x3C85A8) = rnd();
        break;
    case 0x3BB970:
        usual();
        s.ecx = DEV;
        MEM32(DEV + 0x794) = scratch; words(scratch, 4, rnd);
        if (flavor) MEM32(scratch + 4) = flavor == 1 ? 0 : 2; else if (pct(85)) MEM32(scratch + 4) |= 2;
        MEM32(0x3C8924) = pct(50); MEM32(0x3C89EC) = below(4); MEM32(0x3C8A10) = pct(50) ? 0 : rnd();
        MEM32(DEV + 0x944) = rfloat(); MEM32(DEV + 0x948) = rfloat(); MEM32(DEV + 0x95C) = rfloat(); MEM32(DEV + 0x960) = rfloat();
        MEM32(DEV + 0xEF8) = rfloat(); MEM32(DEV + 0xEFC) = rfloat();
        break;
    case 0x3C0290: usual(); arg(0, pct(20) ? rnd() : rfloat()); break;
    case 0x3BB4A0: usual(); s.ecx = below(192); s.edx = scratch; words(scratch, 4, rfloat); break;
    case 0x3BB4F0: usual(); s.ecx = below(192); s.edx = scratch + 4 * below(4); n = flavor ? 16 : counts[below(20)] * 4 + (pct(20) ? below(4) : 0);
        words(scratch, n + 4, rfloat); arg(0, n); break;
    /* lifted callers, with the native functions below them */
    case 0x3B87F0:
        usual(); arg(0, below(3)); MEM32(DEV + 0x794) = scratch; words(scratch, 4, rnd);
        MEM32(DEV + 0x1A08) = pct(20) ? 0 : scratch + 0x40; MEM8(scratch + 0x4D) = (uint8_t)formats[below(13)];
        break;
    case 0x3BB700:
        usual(); n = 1 + below(136); MEM32(scratch) = 0x2078 | n << 16; words(scratch + 4, n * 4, rnd);
        arg(0, scratch); arg(1, below(8));
        break;
    case 0x3B8750: case 0x3B7530: case 0x25A80:
        usual(); arg(0, below(0xA6)); arg(1, below(2)); if (va == 0x3B7530) arg(1, rnd()), s.ecx = 0x40300 + 4 * below(256), s.edx = rnd(); break;
    default: die("no states for a function", "");
    }
}

/* One call from the state s, over and over: the registers, the pushbuffer and what the functions keep are put back
 * before each. The same with a function that only returns is taken off. Best of many rounds. */
static volatile int sink;
static uint32_t nothing_pop;
static void __cdecl only_returns(void) { g_esp += nothing_pop; }
static double loop_ns(guest_fn f, uint32_t va)
{
    const uint32_t put = MEM32(DEV), limit = MEM32(DEV + 4), flags = MEM32(DEV + 8), dirty = MEM32(0x3C85A8), valid = MEM32(0x5DA1F4), pending = MEM32(0x5548F8);
    const uint32_t shader = MEM32(DEV + 0x794), z = MEM32(0x3C89EC), ps = MEM32(0x5DA1E8);
    const uint32_t reg = va == 0x1DA100 ? MEM32(s.esp + 4) : 0x44, regs = va == 0x1DA100 ? 1 : va < 0x1DB000 && va > 0x1DA000 ? 26 : 0;
    unsigned __int64 best = ~0ull, t;
    int round, i;
    uint32_t c, args[8];
    for (c = 0; c < 8; c++) args[c] = MEM32(s.esp + 4 * c);
    for (round = 0; round < 60; round++) {
        t = __rdtsc();
        for (i = 0; i < 200; i++) {
            MEM32(DEV) = put; MEM32(DEV + 4) = limit; MEM32(DEV + 8) = flags; MEM32(0x3C85A8) = dirty; MEM32(0x5DA1F4) = valid; MEM32(0x5548F8) = pending;
            MEM32(DEV + 0x794) = shader; MEM32(0x3C89EC) = z; MEM32(0x5DA1E8) = ps;
            if (flavor == 2) for (c = 0; c < regs; c++) MEM32(0x5DE190 + (reg + c) * 16) ^= 0x00400000u;
            for (c = 0; c < 8; c++) MEM32(s.esp + 4 * c) = args[c];
            g_esp = s.esp; g_ecx = s.ecx; g_edx = s.edx; g_ebp = g_seh_ebp = s.ebp;
            exits.n = 0;
            f();
        }
        t = __rdtsc() - t;
        if (t < best) best = t;
    }
    return (double)(__int64)best / 200.0 / cycles_per_ns;
}

int main(int argc, char **argv)
{
    static const uint32_t callers[] = { 0x3B87F0, 0x3BB700, 0x25A80 };
    const char *files[16], *xbe = NULL;
    uint32_t cases = 3000, only = 0, seed = 1;
    int i, k, c, n = 0;
    hold(0, ((uint32_t)RECOMP_ADDR_MASK & 0x7FFFFFFFu) + 1);
    hold(FZ_REPLAY_CONTIG, ((uint32_t)RECOMP_ADDR_MASK & 0x7FFFFFFFu) + 1);
    SetThreadAffinityMask(GetCurrentThread(), 1u << (GetCurrentProcessorNumber() & 31));
    for (i = 1; i < argc; i++) {
        if (argv[i][0] != '-') { files[n++] = argv[i]; continue; }
        if (!strcmp(argv[i], "--xbe")) xbe = argv[++i];
        else if (!strcmp(argv[i], "--cases")) cases = strtoul(argv[++i], NULL, 0);
        else if (!strcmp(argv[i], "--seed")) seed = strtoul(argv[++i], NULL, 0);
        else if (!strcmp(argv[i], "--only")) only = strtoul(argv[++i], NULL, 0);
        else if (!strcmp(argv[i], "--faults")) { mode_faults = 1; timeout_ms = 1000; i++; }
    }
#define FN(va, native, returns) add(va, #native, native, returns);
#include "native_render_state.def"
#undef FN
    for (i = 0; i < 3; i++) add(callers[i], "(lifted caller)", NULL, "void");
    read_xbe(xbe);
    recomp_dispatch_init();
    if (!order_kept()) die("row_times_matrix does not keep the order of its operands", "");
    for (i = 0; i < fns; i++) fn[i].wanted = !only || fn[i].va == only;
    if (follow()) return 2;
    for (i = 0; i < OUTS; i++) {
        if ((k = find(out[i].va)) >= 0) { out[i].real = fn[k].lifted; continue; }   /* hooked already: a lifted caller above */
        out[i].real = follow_other(out[i].va, call_out, i);
        if (!out[i].real) { printf("0x%08X\n", out[i].va); die("cannot hook a callee", ""); }
    }
    real_multiply = follow_other(0x26DF2C, multiply, 0);
    if (!real_multiply) die("cannot hook the product", "");
    {   LARGE_INTEGER f, a, b; unsigned __int64 t; FzReplayState none; Result r;
        QueryPerformanceFrequency(&f); QueryPerformanceCounter(&a); t = __rdtsc();
        do QueryPerformanceCounter(&b); while (b.QuadPart - a.QuadPart < f.QuadPart / 20);
        cycles_per_ns = (double)(__int64)(__rdtsc() - t) / ((double)(b.QuadPart - a.QuadPart) * 1e9 / (double)f.QuadPart);
        memset(&none, 0, sizeof none); none.host_control_word = 0x7F; none.host_mxcsr = 0x1F80; empty_cycles = ~0ull;
        for (i = 0; i < 200; i++) { run(nothing, &none, &r); if (r.cycles < empty_cycles) empty_cycles = r.cycles; } }
    progress = GetTickCount();
    CloseHandle(CreateThread(NULL, 0, watch, NULL, 0, NULL));
    for (k = 0; k < n; k++) {
        load(files[k]);
        capture_name = files[k];
        if (MEM32(0x3C8A48) != DEV) die("the device is elsewhere in ", files[k]);
        pb_lo = MEM32(DEV + 0x24);
        base_esp = states[0].esp - 0x4000;
        scratch = base_esp + 0x800 & ~63u;
        printf("%s: pushbuffer %08X..%08X put %08X limit %08X flags %08X segment %X kick %X, stack %08X (%08X..%08X), cw %04X, cache %u wanted %03X valid %02X mirror %u\n", files[k], pb_lo, MEM32(DEV + 0x28),
               MEM32(DEV), MEM32(DEV + 4), MEM32(DEV + 8), MEM32(0x3CB240), MEM32(0x3CB244), states[0].esp, head.stack_lo, head.stack_hi, states[0].fp_control_word, MEM8(0x554904), MEM32(0x5548FC), MEM32(0x5DA1F4), MEM8(0x5DA3C0));
        for (i = 0; i < fns; i++) {
            Function *f = &fn[i];
            if (!f->wanted) continue;
            for (flavor = 1; flavor < 3 && !mode_faults && f->native; flavor++) {
                rs = 88172645463325252ull * (2 * seed + 1) + i;
                f->timed = 0; f->lifted_ns = f->native_ns = 0;
                for (c = 0; c < 16; c++) { use_real = 0; mode_tree = 0; prepare(f->va, f->lifted); f->calls++; sample(i, &s); }
                if (!k) {
                    double a = 0, b = 0, none;
                    for (c = 0; c < 8; c++) {
                        prepare(f->va, f->lifted); phase = P_LIFTED;
                        none = loop_ns(only_returns, f->va);
                        a += loop_ns(f->lifted, f->va) - none; prepare(f->va, f->lifted);
                        none = loop_ns(only_returns, f->va);
                        b += loop_ns(f->native, f->va) - none;
                    }
                    printf("0x%08X %-14s %s: lifted %7.1f ns, native %7.1f ns (one at a time %7.1f %7.1f)\n", f->va, f->name, flavor == 1 ? "same     " : "different", a / 8, b / 8,
                           f->lifted_ns / max(1, f->timed), f->native_ns / max(1, f->timed));
                }
            }
            flavor = 0;
            f->timed = 1000;                /* no more timing */
            for (c = 0; c < (int)(mode_faults ? 6 : cases); c++) {
                rs = 88172645463325252ull * (2 * (seed * 1000003ull + c * 31ull + k * 7) + 1) + i;
                rnd(); rnd();
                use_real = pct(50); mode_tree = !f->native || pct(50);
                step_now = c;
                prepare(f->va, f->lifted); f->calls++; sample(i, &s);
            }
            f->timed = 0;
        }
    }
    for (i = c = 0; i < OUTS; i++)
        if (!out[i].calls && find(out[i].va) < 0) { printf("callee 0x%08X was never called\n", out[i].va); c++; }
    printf("products in the lifted code: %u as lifted, %u with NaNs that differ in the title's order\n", multiplies[0], multiplies[1]);
    printf("LazySetState with nothing to send: %u calls\n", lazy_empty);
    frame_result.name = "frame";
    if (report()) return 1;
    if (!only && !mode_faults && (c || !multiplies[0] || !multiplies[1] || !lazy_empty)) { printf("FAILED: a way through the code that no state took\n"); return 1; }
    return 0;
}
