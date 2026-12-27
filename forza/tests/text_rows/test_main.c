/* The rows of a wrapped text: CXBFont_DrawTextInRect (0x279720) and the height
 * of a wrapped text (0x278B00), lifted, with the lifted glyph cache below them
 * and the measure of recomp_manual.c between. Each case runs on the same memory
 * without the row measure (mode 0), with it (1), and with the comparison (2):
 * what is drawn, what is asked for, the results, and all memory but the stack
 * (so the order of the last used glyphs too) must be the same.
 *
 *     text_rows [random cases]      exit 0: all equal */
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "recomp_types.h"
#include "recomp_manual_memory.h"

RECOMP_TLS uint32_t g_eax, g_ecx, g_edx, g_esp, g_ebx, g_esi, g_edi, g_ebp, g_seh_ebp;
RECOMP_TLS double g_fp_stack[8];
RECOMP_TLS int g_fp_top;
RECOMP_TLS uint16_t g_fp_control_word = 0x007F;      /* single precision, as the title sets it */
RECOMP_TLS int g_fp_cmp;
RECOMP_TLS uint16_t g_fp_cc;
RECOMP_TLS uint32_t g_mxcsr = 0x1F80;
RECOMP_TLS int g_df;
RECOMP_TLS uint32_t g_eflags;
RECOMP_TLS uint32_t g_fs_base;
RECOMP_TLS RecompXmm g_xmm0, g_xmm1, g_xmm2, g_xmm3, g_xmm4, g_xmm5, g_xmm6, g_xmm7;
ptrdiff_t g_xbox_mem_offset;
int32_t g_xbox_guest_cpu_preempt;
void xbox_GuestCpuPreempt(uint32_t va) { (void)va; }
uint32_t g_xbox_code_lo, g_xbox_code_hi = 0x00480000u;
volatile uint32_t g_icall_trace[ICALL_TRACE_SIZE];
volatile uint32_t g_icall_trace_idx;
volatile uint64_t g_icall_count;

extern void sub_00279720(void), sub_00278B00(void), sub_00279220(void), sub_002788E0(void);
int hot_mode;                       /* 0 the title's way, 1 row by row, 2 both compared */

static int failures;
#define CHECK(c) do { if (!(c)) { if (failures++ < 20) printf("FAIL line %d: %s\n", __LINE__, #c); } } while (0)
static void unreachable(const char *what, uint32_t va)
{
    printf("reached %s (%08X): the test cannot follow it\n", what, (unsigned)va);
    exit(3);
}
void recomp_icall_fail_log(uint32_t va) { unreachable("an indirect call", va); }
void recomp_icall_not_code_log(uint32_t va) { unreachable("an indirect call", va); }
static recomp_func_t lookup(uint32_t va) { return va == 0x00279220u ? sub_00279220 : 0; }
recomp_func_t recomp_lookup(uint32_t va) { return lookup(va); }
recomp_func_t recomp_lookup_kernel(uint32_t va) { return lookup(va); }
recomp_func_t recomp_lookup_manual(uint32_t va) { return lookup(va); }

/* ---- memory ---- */
#define GUEST_SIZE 0x01000000u
#define STACK_LOW  0x00F00000u      /* from here on: the stack, not compared */
#define ESP        0x00F80000u
#define FONT       0x00900000u
#define CACHE      0x00900100u
#define SLOTS      0x00900200u      /* map: font slot -> faces and scales */
#define FACES      0x00900300u      /* map: face -> its line height at +8 */
#define STRING     0x00900400u
#define BUCKETS    0x00901000u
#define NODES      0x00910000u      /* 0x40 each: next, key at +8, glyph at +0xC, its place in the list at +0x1C */
#define PLACES     0x00930000u      /* 0x10 each: before, after, glyph */
#define END_NODE   0x00940000u
#define LETTERS    0x00950000u
#define HASH_SIZE  64u
static uint8_t *guest;
static uint32_t glyphs, room, evicted;      /* glyphs in the cache, and most; how many had to go */

static uint32_t rnd(void) { static uint32_t s = 12345; s = s * 1103515245u + 12345u; return s >> 16 & 0x7FFFu; }

/* The hash table of the cache from its nodes: a bucket runs to the start of the next one, sorted by key. */
static uint32_t bucket_of(uint32_t node) { return (MEM32(node + 8) & 0xFFFFFFu) & (HASH_SIZE - 1u); }
static void hash_glyphs(void)
{
    static uint32_t sorted[4096];
    uint32_t i, j, b;
    for (i = 0; i < glyphs; i++) {
        const uint32_t node = NODES + i * 0x40u;
        for (j = i; j && (bucket_of(sorted[j - 1]) > bucket_of(node) || (bucket_of(sorted[j - 1]) == bucket_of(node)
                          && MEM32(sorted[j - 1] + 8) > MEM32(node + 8))); j--)
            sorted[j] = sorted[j - 1];
        sorted[j] = node;
    }
    for (i = 0, b = 0; i < glyphs; i++) {
        for (; b <= bucket_of(sorted[i]); b++)
            MEM32(BUCKETS + b * 4u) = sorted[i];
        MEM32(sorted[i]) = i + 1u < glyphs ? sorted[i + 1u] : END_NODE;
    }
    for (; b <= HASH_SIZE; b++)
        MEM32(BUCKETS + b * 4u) = END_NODE;
}
static void glyph_size(uint32_t node)
{
    const uint32_t ch = MEM16(node + 8);
    MEM8(node + 0x16) = (uint8_t)(ch % 3u);                     /* before, width, after */
    MEM8(node + 0x17) = (uint8_t)(ch == 10 ? 0 : 4 + ch % 9u);
    MEM8(node + 0x18) = (uint8_t)(ch % 4u == 3u ? 0xFF : ch % 4u);
}
/* A new glyph: in a free node, or in place of the glyph not used for longest. */
static void add_glyph(uint32_t ch, int loaded)
{
    const uint32_t list = CACHE + 0x20u;
    uint32_t node, place;
    if (glyphs < room) {
        node = NODES + glyphs * 0x40u;
        place = PLACES + glyphs * 0x10u;
        glyphs++;
        MEM32(node + 0x1C) = place;
        MEM32(place + 8) = node + 0xC;
    } else {
        place = MEM32(list + 4);
        node = MEM32(place + 8) - 0xCu;
        evicted++;
        MEM32(list + 4) = MEM32(place);
        MEM32(MEM32(place) + 4) = 0;
    }
    MEM32(place) = 0;
    MEM32(place + 4) = MEM32(list);
    if (MEM32(list)) MEM32(MEM32(list)) = place; else MEM32(list + 4) = place;
    MEM32(list) = place;
    MEM32(node + 8) = (ch & 0xFFFFu) | (ch < 0x3000u ? 1u : 2u) << 16;
    MEM8(node + 0xC) = loaded ? 0 : 0xFF;
    glyph_size(node);
}

/* ---- what the lifted functions call besides ---- */
static uint32_t asked[4096], asks, drawn, rows, checks;
static uint32_t shortened[2];                           /* rows measured alone, by loop: drawing, height */
static uint32_t arg(int n) { return MEM32(g_esp + 4u + 4u * (uint32_t)n); }
static void leave(uint32_t result, uint32_t popped)
{
    g_eax = result; g_ecx = g_edx = 0xEEEEEEEEu; g_esp += 4u + popped;
}
void sub_00282460(void)                                 /* GlyphCache: ask for a glyph */
{
    const uint32_t ch = MEM16(arg(0));
    if (asks < 4096u) asked[asks++] = ch;
    add_glyph(ch, 0);
    hash_glyphs();
    leave(0, 4);
}
void sub_001D9100(void)                                 /* the viewport: x, y, w, h */
{
    const uint32_t to = arg(0);
    MEM32(to) = 40; MEM32(to + 4) = 100; MEM32(to + 8) = 300; MEM32(to + 12) = 150;
    leave(0, 4);
}
static void measure(uint32_t text)
{
    uint32_t i, v[5];
    v[0] = text; v[1] = 0x00F00100u; v[2] = 0x00F00104u; v[3] = 0; v[4] = 0xFFFFFFFFu;
    for (i = 5; i-- > 0; )
        PUSH32(g_esp, v[i]);
    PUSH32(g_esp, 0x00001111u);
    g_ecx = FONT;
    sub_002788E0();
}
void sub_00279310(void)                                 /* CXBFont_DrawTextWithEffects: what comes, and its glyphs are used */
{
    const uint32_t text = arg(6);
    uint32_t i, at;
    for (i = 0; i < 8; i++)
        if (i != 6) drawn = drawn * 31u + arg(i);
    for (at = text; MEM16(at); at += 2)
        drawn = drawn * 31u + MEM16(at);
    rows++;
    measure(text);
    leave(0, 32);
}
void fz_hot_check(int k, int same) { (void)k; checks++; CHECK(same); }
/* What recomp_manual.c calls as sub_002788E0_gen: counts, then the lifted measure. */
void sub_002788E0_counted(void)
{
    if (hot_mode == 1 && MEM32(g_esp + 20u) != 0xFFFFFFFFu) {
        CHECK(MEM32(g_esp) == 0x00279A03u || MEM32(g_esp) == 0x00278BABu);
        shortened[MEM32(g_esp) == 0x00278BABu]++;
    }
    sub_002788E0_gen();
}
#define NEVER(va) void sub_##va(void) { unreachable("sub_" #va, 0); }
NEVER(00034180) NEVER(0026F964) NEVER(002FABDB) NEVER(002FDE44) NEVER(002FD95E) NEVER(002FDC02) NEVER(002FDDEF) NEVER(002FDE17)

/* ---- cases ---- */
static void map_of(uint32_t map, uint32_t key, uint32_t key2)
{   /* std::map: +4 the header, whose +4 is the root; a node: left, parent, right, key, value; +0x1D: nil */
    const uint32_t head = map + 0x20u, a = map + 0x40u, b = map + 0x60u;
    MEM32(map + 4) = head;
    MEM8(head + 0x1D) = 1; MEM32(head + 4) = a;
    MEM32(a) = head; MEM32(a + 8) = b; MEM32(a + 0xC) = key;
    MEM32(b) = MEM32(b + 8) = head; MEM32(b + 0xC) = key2;
}
static void given(uint32_t most)
{
    static const struct { uint32_t va, value; } constants[] = {     /* what the code reads of the title's data */
        { 0x486118u, 0x4F800000u }, { 0x486E64u, 0x3FF00000u }, { 0x486E7Cu, 0x3F800000u }, { 0x486E80u, 0x40000000u },
        { 0x486F24u, 0x3FC00000u }, { 0x486F60u, 0xBF800000u }, { 0x487264u, 0x3F000000u }, { 0x48800Cu, 0x3B808081u },
        { 0x48BCECu, 0x437F0000u }, { 0x56FCC0u, 1u }, { 0x5742F0u, 0x1B3Fu }, { 0x5E5FF8u, 0x00279220u } };
    uint32_t i;
    memset(guest, 0, STACK_LOW);
    for (i = 0; i < sizeof constants / sizeof *constants; i++)
        MEM32(constants[i].va) = constants[i].value;
    MEM32(0x5BD5D4) = CACHE; MEM32(0x5E5D84) = SLOTS; MEM32(0x5E5D88) = FACES;
    MEMF(FONT + 4) = 14.0f; MEMF(FONT + 0x14) = 2.0f; MEMF(FONT + 0x18) = 1.0f; MEMF(FONT + 0x6C) = 1.0f; MEM8(FONT + 0x70) = 9;
    map_of(SLOTS, 3, 9);
    MEM8(SLOTS + 0x71) = 1; MEM8(SLOTS + 0x72) = 2;             /* the slot: faces, scales */
    MEMF(SLOTS + 0x74) = 0.875f; MEMF(SLOTS + 0x78) = 0.75f;
    map_of(FACES, 1, 2);
    MEM8(FACES + 0x58) = 17; MEM8(FACES + 0x78) = 20;
    MEM32(CACHE + 0x34) = END_NODE;
    MEM32(CACHE + 0x40) = BUCKETS; MEM32(CACHE + 0x4C) = HASH_SIZE - 1u; MEM32(CACHE + 0x50) = HASH_SIZE;
    glyphs = 0; room = most;
    MEM32(STRING) = LETTERS;
}
static uint32_t put(uint32_t at, const char *s) { for (; *s; s++, at += 2) MEM16(at) = (uint16_t)(uint8_t)*s; return at; }

typedef struct { uint32_t eax, asks, drawn, rows, glyphs; double st0; } Result;
static uint8_t before[STACK_LOW], after[STACK_LOW];
static uint32_t given_glyphs;

static Result run(int which, float w, float h, uint32_t align, int scroll, float y)
{
    Result r;
    uint32_t v[14], n, i;
    union { float f; uint32_t u; } x;
#define F(value) (x.f = (value), x.u)
    if (which == 0) {
        v[0] = F(50.0f); v[1] = F(y); v[2] = F(w); v[3] = F(h); v[4] = STRING; v[5] = 0xFF102030u; v[6] = F(0.875f); v[7] = align;
        v[8] = 0; v[9] = 0x2FFFFFFFu; v[10] = 0x7F000000u; v[11] = (uint32_t)scroll; v[12] = 1; v[13] = F(0.0f);
        n = 14;
    } else {
        v[0] = STRING; v[1] = F(w);
        n = 2;
    }
    asks = drawn = rows = 0;
    glyphs = given_glyphs;
    g_esp = ESP; g_ebx = 0xB1B1B1B1u; g_esi = 0x51515151u; g_edi = 0xD1D1D1D1u; g_ebp = g_seh_ebp = 0x00E12340u; g_fp_top = 0;
    for (i = n; i-- > 0; )
        PUSH32(g_esp, v[i]);
    PUSH32(g_esp, 0x00002222u);
    g_ecx = FONT;
    if (which == 0) sub_00279720(); else sub_00278B00();
    CHECK(g_esp == ESP && g_ebx == 0xB1B1B1B1u && g_esi == 0x51515151u && g_edi == 0xD1D1D1D1u && g_ebp == 0x00E12340u);
    CHECK(g_fp_top == (which == 0 ? 0 : 7));
    r.eax = which == 0 ? g_eax : 0; r.asks = asks; r.drawn = drawn; r.rows = rows; r.glyphs = glyphs;
    r.st0 = which == 0 ? 0.0 : g_fp_stack[g_fp_top];
    return r;
}

/* The three ways on the same memory. Returns the rows drawn. */
static uint32_t compare(int which, float w, float h, uint32_t align, int scroll, float y)
{
    static uint32_t first[4096];
    Result title = { 0 }, r;
    hash_glyphs();
    given_glyphs = glyphs;
    memcpy(before, guest, STACK_LOW);
    for (hot_mode = 0; hot_mode < 3; hot_mode++) {
        memcpy(guest, before, STACK_LOW);
        r = run(which, w, h, align, scroll, y);
        if (!hot_mode) {
            title = r;
            memcpy(after, guest, STACK_LOW);
            memcpy(first, asked, sizeof first);
            continue;
        }
        CHECK(r.eax == title.eax && r.st0 == title.st0);
        CHECK(r.rows == title.rows && r.drawn == title.drawn);
        CHECK(r.glyphs == title.glyphs && r.asks == title.asks && !memcmp(first, asked, (asks < 4096u ? asks : 4096u) * 4u));
        CHECK(!memcmp(after, guest, STACK_LOW));
    }
    memcpy(guest, before, STACK_LOW);
    glyphs = given_glyphs;
    return title.rows;
}

static const char *const word[] = { "Test", "GT-R", "'99", "(J)", "a", "Skyline", "Trueno", "M3", "XJ220", "1.8", "of", "the", "Civic" };
static uint32_t random_text(uint32_t names, int east)
{
    uint32_t i, k, at = LETTERS;
    for (i = 0; i < names; i++) {
        for (k = rnd() % 5u; k-- > 0; ) {
            at = put(at, word[rnd() % (sizeof word / sizeof *word)]);
            if (east && !(rnd() % 3u))
                MEM16(at) = (uint16_t)(0x3041u + rnd() % 40u), at += 2;
            if (rnd() % 4u) at = put(at, rnd() % 9u ? " " : "  ");
        }
        if (i + 1u < names || !(rnd() % 3u)) at = put(at, "\n");
    }
    MEM16(at) = 0;
    return (at - LETTERS) / 2u;
}

/* Every glyph is in the cache, in a random order; or some are missing, or not loaded. */
static void random_cases(uint32_t n)
{
    uint32_t i, k, drawn_rows = 0, missing = 0, full = 0;
    for (i = 0; i < n; i++) {
        const uint32_t state = rnd() % 3u, most = rnd() % 2u ? 140u + rnd() % 60u : 300u + rnd() % 100u;
        const int east = rnd() % 4u == 0;
        given(most);
        for (k = 0; k < 200u && state != 2u; k++)               /* others, from before */
            add_glyph(0x400u + k, 1);
        for (k = 0; k < 95u + 40u + 1u; k++) {
            const uint32_t ch = k == 0 ? 10u : k <= 95u ? 31u + (k * 37u + i) % 95u + 1u : 0x3041u + k - 96u;
            if (state == 0 || rnd() % 8u)
                add_glyph(ch, state == 0 || rnd() % 20u != 0);
        }
        missing += state != 0;
        random_text(1u + rnd() % 30u, east);
        k = evicted;
        drawn_rows += compare(0, 40.0f + rnd() % 200u, 20.0f + rnd() % 300u, rnd() % 2u ? 5u : 10u, rnd() % 4u != 0, 260.0f - rnd() % 500u);
        compare(1, 40.0f + rnd() % 200u, 0, 0, 0, 0);
        full += evicted != k;
    }
    printf("%u random texts, %u of them with glyphs that are not there, %u where glyphs had to go: %u rows drawn\n",
           n, missing, full, drawn_rows);
    CHECK(drawn_rows > n && full > n / 10u);
}

static double time_of(uint32_t names, const char *name)
{
    LARGE_INTEGER f, a, b;
    double ms[2];
    uint32_t i, k, at = LETTERS, reps;
    char s[64];
    given(300);
    add_glyph(10, 1);
    for (i = 32; i < 127; i++)
        add_glyph(i, 1);
    for (i = 0; i < names; i++) {
        sprintf(s, "%s%s %u", i ? "\n" : "", name, 250u + i);
        at = put(at, s);
    }
    hash_glyphs();
    given_glyphs = glyphs;
    QueryPerformanceFrequency(&f);
    for (k = 0; k < 2; k++) {
        hot_mode = (int)k;
        reps = k ? 20 : names > 500 ? 2 : 10;
        QueryPerformanceCounter(&a);
        for (i = 0; i < reps; i++)
            run(0, 250.0f, names * 20.0f, 5, 1, -500.0f);
        QueryPerformanceCounter(&b);
        ms[k] = (double)(b.QuadPart - a.QuadPart) * 1000.0 / (double)f.QuadPart / reps;
    }
    printf("%4u names like \"%s 250\": %8.2f ms a frame the title's way, %6.2f row by row\n", names, name, ms[0], ms[1]);
    return ms[0] / ms[1];
}

int main(int argc, char **argv)
{
    guest = calloc(1, GUEST_SIZE);
    if (!guest) return 2;
    g_xbox_mem_offset = (ptrdiff_t)guest;
    random_cases(argc > 1 ? (uint32_t)atoi(argv[1]) : 1000u);
    printf("%u rows measured both ways; alone: %u while drawing, %u for the height\n", checks, shortened[0], shortened[1]);
    CHECK(checks == shortened[0] + shortened[1] && shortened[0] > 1000u && shortened[1] > 1000u);
    CHECK(time_of(871, "Test") > 10.0);
    time_of(130, "Skyline GT-R V-spec");
    time_of(30, "Skyline GT-R V-spec");
    printf("%d failure(s)\n", failures);
    return failures != 0;
}
