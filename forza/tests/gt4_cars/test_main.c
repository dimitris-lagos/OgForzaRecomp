/* Test of gt4_cars.c: a car without the marks is left alone, either choice
 * draws one of the two cars and never both or none, the pieces come in their
 * order and under the title's material for their kind, no alpha of a picture
 * gets into the frame, and every state and every byte is as before afterwards. Exit 0: passed. */
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "recomp_types.h"
#include "gt4_cars.h"

ptrdiff_t g_xbox_mem_offset;
RECOMP_TLS uint32_t g_eax, g_ebx, g_ecx, g_edx, g_esi, g_edi, g_esp, g_ebp, g_seh_ebp;

static int failed;
#define CHECK(x) do { if (!(x)) { failed++; printf("line %d: %s\n", __LINE__, #x); } } while (0)

#define MEMORY   0x600000u
#define CAR      0x300000u
#define PART     0x310000u
#define PIECES   0x320000u
#define LISTS    0x330000u
#define HEAP     0x340000u
#define STACK    0x3F0000u
#define DEFAULTS 0x5DA47Cu
#define GT4L     0x4C345447u
#define GT4F     0x46345447u
#define BODY     1u
#define GLASS    2u
#define CONSTANTS 0x5DE190u
#define SKY       (MEM32(CONSTANTS + 16u * 13u) == MEM32(CONSTANTS + 16u * 12u))

static uint8_t *memory, *before;
static char said[16384];
static uint32_t rs[0x60], cull = 0x901u, no_alpha, heap = HEAP, shaders_made;
static uint32_t a(unsigned n) { return MEM32(g_esp + 4u + 4u * n); }
static void back(unsigned popped) { g_esp += 4u + popped; g_eax = g_ecx = g_edx = 0xDEADu; }
static void say(const char *f, uint32_t x, uint32_t y)
{
    size_t n = strlen(said);
    snprintf(said + n, sizeof said - n, f, x, y);
}

/* the title */
void sub_00215140(void)
{
    const uint32_t material = a(0);
    CHECK(g_ecx == CAR && !no_alpha && cull == 0x901u);
    say("begin %u %X\n", material, a(1));
    MEM32(0x5DA1E8u) = material == BODY ? 0x1111u : 0x2000u + material;
    if (material == 25u)                                        /* as the title: lifted, tested, blended, no alpha */
        rs[0x51] = rs[0x3B] = rs[0x3C] = no_alpha = 1;
    back(8);
}
void sub_00215560(void)
{
    CHECK(g_ecx == CAR && cull == 0x901u && !SKY && (a(0) == 25u || !no_alpha));
    say("end %u %X\n", a(0), a(1));
    if (a(0) == 25u)
        no_alpha = 0;
    back(8);
}
void sub_001DA100(void)
{
    uint32_t i;
    CHECK(a(0) == 13u && a(2) == 1u && a(1) >= STACK - 0x100u && a(1) < STACK);
    for (i = 0; i < 4u; i++)
        MEM32(CONSTANTS + 16u * a(0) + 4u * i) = MEM32(a(1) + 4u * i);
    back(0);
}
void sub_00088BC0(void) { CHECK(g_ecx == 0xD0D0u); no_alpha = a(0); back(4); }
void sub_00216840(void) { MEM8(CAR + 0x97Cu) = 0; say("lists\n", 0, 0); back(0); }
void sub_002188A0(void) { say("picture\n", 0, 0); back(4); }
void sub_001F5C30(void) { say("matrix of a piece\n", 0, 0); back(4); }
void sub_001F5C70(void) { back(0); }
void sub_003BB5D0(void) { CHECK(a(0) == 0 && a(1) == PART + 0x28u && a(2) == 0x14u); back(12); }
void sub_001DAB10(void) { back(0); }
void sub_00025800(void) { CHECK(a(0) < 0x60u); rs[a(0)] = a(1); back(0); }
void sub_003B78D0(void) { cull = a(0); MEM32(0x3C89FCu) = cull; back(4); }
void sub_000594D0(void) { uint32_t at = heap; heap += (a(0) + 15u) & ~15u; back(0); g_eax = at; }
void sub_001D8EA0(void) { MEM32(a(1)) = 0x9000u + ++shaders_made; back(0); g_eax = 0; }
void sub_001D8E80(void) { MEM32(0x5DA1E8u) = a(0); back(0); }
void sub_003BAA40(void)
{
    say("draw %u", a(2), 0);
    say(rs[0x3C] ? " test %X/%X" : "", rs[0x3A], rs[0x3D]);
    say(rs[0x3B] ? " blend %X-%X" : "", rs[0x3E], rs[0x3F]);
    say(rs[0x40] ? "" : " nodepth", 0, 0);
    say(rs[0x51] ? " offset" : "", 0, 0);
    say(no_alpha ? " noalpha" : "", 0, 0);
    say(SKY ? " sky" : "", 0, 0);
    say(cull ? "\n" : " both\n", 0, 0);
    back(12);
}

static unsigned pieces;
static void piece(uint32_t list, uint32_t level, uint32_t mark, uint32_t state, uint32_t order)
{
    const uint32_t at = PIECES + 0x30u * pieces++, l = CAR + 0x980u + 16u * list;
    if (!MEM32(l + 4u))
        MEM32(l + 4u) = LISTS + 0x400u * list;
    MEM32(MEM32(l + 4u) + 4u * MEM32(l + 12u)++) = at;
    MEM32(at) = level; MEM32(at + 8u) = list; MEM32(at + 0x10u) = 3; MEM32(at + 0x14u) = 100u + order;
    MEM32(at + 0x18u) = 6; MEM32(at + 0x1Cu) = mark; MEM32(at + 0x20u) = state; MEM32(at + 0x24u) = order;
    MEM32(at + 0x2Cu) = PART;
}

/* What the title's own function would draw, then what ours adds. */
static unsigned title_drew;
static const char *pieces_of(uint32_t material, uint32_t pass)
{
    uint32_t i, n, sp = g_esp;
    int both;
    said[0] = 0;
    both = gt4_cars_before(CAR, material);
    title_drew = 0;
    n = material == 24u ? 0u : MEM32(CAR + 0x98Cu + 16u * material);
    for (i = 0; i < n; i++)
        title_drew += MEM32(MEM32(MEM32(CAR + 0x984u + 16u * material) + 4u * i)) == MEM32(CAR + 0x858u);
    if (both)
        gt4_cars_after(CAR, material, pass, 0);
    CHECK(g_esp == sp);
    return said;
}
static int expect(const char *got, const char *want)
{
    if (!strcmp(got, want))
        return 1;
    printf("got:\n%swanted:\n%s", got, want);
    return 0;
}
static void choose(const char *how) { _putenv_s("FZ_GT4_CARS", how); gt4_cars_read = -1; }

static void combiners(void)
{
    uint32_t d[60], was[60], k;
    int s;
    for (s = 0; s < GT4_SHADERS; s++)
        for (k = 0; k < 7; k++) {
            if (k == 3) continue;
            memset(d, 0, sizeof d);
            d[9] = s < 2 ? 0x00201C80u : 0x00001C80u;
            if (s < 2) { d[8] = 0x13030E0Du; d[39] = 0xCC38D4CBu; d[40] = 0xC8C438E4u; }
            else { d[8] = 0x13030C00u; d[34] = 0xC138C8D8u; }
            memcpy(was, d, sizeof d);
            CHECK(gt4_cars_combiners(d, s, k) == 1);
            CHECK((d[9] >> 8 & 0xFFu) == (k & GT4_ALPHA ? 0x18u : 0x1Cu));     /* what goes out as alpha */
            CHECK((d[s < 2 ? 39 : 34] >> 16 & 0xFFu) == 0);                    /* no paint */
            CHECK(!gt4_cars_combiners(d, s, k));                               /* changed once: not known any more */
            was[s < 2 ? 40 : 34] ^= 1u;
            memcpy(d, was, sizeof d);
            CHECK(!gt4_cars_combiners(d, s, k) && !memcmp(d, was, sizeof d));
        }
}

int main(void)
{
    unsigned i, m;
    memory = calloc(1, MEMORY);
    before = malloc(MEMORY);
    if (!memory || !before)
        return 2;
    g_xbox_mem_offset = (ptrdiff_t)memory;
    g_esp = STACK;
    combiners();

    for (i = 0x39; i < 0x60; i++)
        rs[i] = MEM32(DEFAULTS + 4u * i) = i == 0x40u ? 1u : i == 0x3Au ? 0x207u : i == 0x3Eu ? 1u : 0u;
    MEM32(0x3C89FCu) = cull;
    MEM32(0x5D6560u + 4u * 0x53u) = 0x1111u;
    MEM32(0x5DA1E8u) = 0x1111u;
    MEM32(0x54BD30u + 32u) = 0x13030E0Du; MEM32(0x54BD30u + 36u) = 0x00201C80u;
    MEM32(0x54BD30u + 156u) = 0xCC38D4CBu; MEM32(0x54BD30u + 160u) = 0xC8C438E4u;
    MEM32(0x5D9D38u) = 0xD0D0u;
    MEM8(0x554904u) = 1;
    for (i = 0; i < 4; i++) {
        MEM32(CONSTANTS + 16u * 12u + 4u * i) = 0x3F000000u + i;
        MEM32(CONSTANTS + 16u * 13u + 4u * i) = 0x3E000000u + i;
    }
    MEM32(CAR + 0x858u) = 1;
    MEM32(CAR + 0x150u) = 0x777u;
    MEM32(CAR + 0x154u) = 0x888u;
    MEM32(PART + 0x2Cu) = 1;

    /* a car of the title, with pieces of its own in material 24 too */
    piece(BODY, 1, 0, 0, 0); piece(BODY, 2, 0, 0, 0); piece(24, 1, 0, 0, 0);
    memcpy(before, memory, MEMORY);
    choose("gt4");
    for (m = 0; m < 0x24; m++) {
        CHECK(!*pieces_of(m, 0));
        CHECK(title_drew == (m == BODY));
    }
    CHECK(!memcmp(memory, before, MEMORY));

    /* a car with both */
    pieces = 0;
    MEM32(CAR + 0x98Cu + 16u * BODY) = MEM32(CAR + 0x98Cu + 16u * 24u) = 0;
    piece(BODY, 1, GT4F, 0, 0); piece(BODY, 2, GT4F, 0, 0); piece(GLASS, 1, GT4F, 0, 0); piece(7, 1, 0, 0, 0);
    piece(24, 1, GT4L, 0x200u | 0x400u | 0x1000u, 4);           /* a sticker */
    piece(24, 1, GT4L, 1u << 13, 0);                            /* paint that mirrors */
    piece(24, 1, GT4L, 0x100u | 0x40u | 0x800u, 2);             /* a grille with holes, both sides */
    piece(24, 1, GT4L, 1u << 18, 6);                            /* late */
    piece(24, 1, GT4L, 0x200u | 2u << 13, 5);                   /* a pane, writes depth */
    piece(24, 1, GT4L, 0x200u | 0x400u | 0x100u | 0x10000u | 0xE0u, 3);
    piece(24, 1, GT4L, 3u << 19 | 0x800u | 1u << 13, 1);        /* a tail lamp, both sides */
    piece(24, 1, GT4L, 5u << 19, 7);                            /* a reversing lamp */
    piece(24, 1, GT4L, 4u << 19 | 0x100u | 0x40u, 8);           /* a lamp with holes: no material of a lamp tests */
    memcpy(before, memory, MEMORY);

    for (i = 0; i < 2; i++) {
        choose(i ? "" : "gt4");
        CHECK(!*pieces_of(BODY, 0) && title_drew == 0);
        CHECK(!*pieces_of(GLASS, 0) && title_drew == 0);
        CHECK(!*pieces_of(7, 0) && title_drew == 1);            /* not marked: the title's */
        CHECK(expect(pieces_of(0x23, 0), "picture\nbegin 1 0\ndraw 100\ndraw 102 test 204/40 noalpha sky both\n"
            "draw 108 test 204/40 noalpha sky\nend 1 0\npicture\nbegin 3 0\ndraw 101 both\nend 3 0\n"
            "picture\nbegin 5 0\ndraw 107\nend 5 0\n"));
        CHECK(MEM32(CAR + 0x150u) == 0x777u && cull == 0x901u);
        MEM32(0x5DA1E8u) = 0x1111u;
        CHECK(expect(pieces_of(0x19, 0), "picture\nbegin 25 0\ndraw 103 test 203/E0 blend 302-303 nodepth noalpha\n"
            "draw 104 blend 302-303 nodepth offset noalpha\ndraw 105 blend 302-303 noalpha\nend 25 0\n"
            "picture\nbegin 1 0\ndraw 106 sky\nend 1 0\n"));
        for (m = 0x39; m < 0x60; m++)
            CHECK(rs[m] == MEM32(DEFAULTS + 4u * m));
        MEM32(0x5DA1E8u) = 0x1111u;
        CHECK(expect(pieces_of(0x23, 0x1000000u), "begin 1 1000000\ndraw 100\ndraw 101 both\ndraw 106\ndraw 107\nend 1 1000000\n"));
        CHECK(!*pieces_of(0x19, 0x1000000u));
        MEM8(CAR + 0x14Au) = 1;
        CHECK(expect(pieces_of(0x23, 0), "picture\nbegin 1 0\ndraw 100\ndraw 101 both\ndraw 102 both\ndraw 103\ndraw 104\n"
            "draw 105\ndraw 106\ndraw 107\ndraw 108\nend 1 0\n"));
        CHECK(!*pieces_of(0x19, 0));
        MEM8(CAR + 0x14Au) = 0;
        MEM32(CAR + 0x858u) = 5;                                /* too far: nothing, as the title */
        CHECK(!*pieces_of(0x23, 0) && !*pieces_of(0x19, 0));
        MEM32(CAR + 0x858u) = 1;
        memset(memory + HEAP, 0, 0x10000);
        memset(memory + STACK - 0x100, 0, 0x100);
        MEM32(0x5DA1E8u) = 0x1111u;
        CHECK(!memcmp(memory, before, MEMORY));
    }
    CHECK(shaders_made == 3);                                   /* each once */

    choose("forza");
    CHECK(!*pieces_of(BODY, 0) && title_drew == 1);
    CHECK(!*pieces_of(GLASS, 0) && title_drew == 1);
    CHECK(!*pieces_of(0x23, 0) && !*pieces_of(0x19, 0));
    memset(memory + STACK - 0x100, 0, 0x100);
    CHECK(!memcmp(memory, before, MEMORY));

    choose("gt4");                                              /* a level without pieces of GT4: the converted car */
    MEM32(CAR + 0x858u) = 5;
    CHECK(!gt4_cars_before(CAR, BODY) && !gt4_cars_before(CAR, 0x23u));
    CHECK(!*pieces_of(0x23, 0) && !*pieces_of(0x19, 0));
    MEM32(CAR + 0x858u) = 1;

    choose("gt4");                                              /* changed while it runs */
    MEM8(CAR + 0x97Cu) = 1;
    CHECK(expect(pieces_of(BODY, 0), "lists\n") && title_drew == 0);
    printf("gt4_cars: %s\n", failed ? "FAILED" : "passed");
    return failed != 0;
}
