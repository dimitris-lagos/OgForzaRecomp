/* Unit test of car_list.c against a model of the title's functions.
 *
 * The model (section 2) does to guest memory what the title's functions do, as
 * far as car_list.c can see it: the loader writes past its 300 entries as the
 * title does, and every call overwrites the registers a callee may change. The
 * cars are made up.
 *
 *     car_list_test [off]      exit 0: all passed. "off" expects FZ_CAR_LIST=0 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "recomp_types.h"
#include "car_list.h"

/* ── 1. The runtime's side ─────────────────────────────────── */

RECOMP_TLS uint32_t g_eax, g_ecx, g_edx, g_esp, g_ebx, g_esi, g_edi, g_ebp, g_seh_ebp;
RECOMP_TLS double g_fp_stack[8];
RECOMP_TLS int g_fp_top;
RECOMP_TLS uint16_t g_fp_control_word = 0x027F;
RECOMP_TLS int g_fp_cmp;
RECOMP_TLS uint16_t g_fp_cc;
RECOMP_TLS uint32_t g_mxcsr = 0x1F80;
RECOMP_TLS int g_df;
RECOMP_TLS uint32_t g_eflags;
RECOMP_TLS uint32_t g_fs_base;
RECOMP_TLS RecompXmm g_xmm0, g_xmm1, g_xmm2, g_xmm3, g_xmm4, g_xmm5, g_xmm6, g_xmm7;
ptrdiff_t g_xbox_mem_offset;
int32_t g_xbox_guest_cpu_preempt;
uint32_t g_xbox_code_lo = 0x00011000u, g_xbox_code_hi = 0x00480000u;
volatile uint32_t g_icall_trace[ICALL_TRACE_SIZE];
volatile uint32_t g_icall_trace_idx;
volatile uint64_t g_icall_count;

#define GUEST_SIZE  0x01000000u
#define LIST        0x0057D188u
#define LIST_SIZE   0x0000AD78u
#define LIST_MAP    0x00587EFCu
#define VIEWER_CAR  0x005B8324u
#define XML         0x00700000u     /* parser: +4 -> array of roots, +0xC count */
#define NODES       0x00710000u     /* 0x80 bytes each: +0x14 child, +0x18 next, +0x20 name, +0x60 ordinal */
#define NODE_SIZE   0x80u
#define HEAP        0x00900000u
#define ESP         0x00E00000u
#define PROFILE     0x00E80000u
#define OUT         0x00EF0000u
#define MODELS      0x005BD610u     /* object: +4 first row, +8 end */
#define MODEL_ROWS  0x00C00000u
#define GARAGE      0x00EA0000u     /* object: the same */
#define GARAGE_ROWS 0x00EA1000u

static uint8_t *guest;
static int failures;
static const char *test_name;
#define CHECK(c) do { if (!(c)) { failures++; \
    printf("FAIL %s, line %d: %s\n", test_name, __LINE__, #c); } } while (0)

static uint32_t stopped;
static char message[512];
void car_list_stop(const char *text) { strncpy(message, text, sizeof message - 1u); stopped++; }

/* ── 2. The model of the title ─────────────────────────────── */

static uint32_t heap_next, heap_calls, heap_fail_at, sheets_on_disc, textures_alive, drawn, named_entry;

static uint32_t arg(int n) { return MEM32(g_esp + 4u + 4u * (uint32_t)n); }
static void leave(uint32_t result, uint32_t popped)
{
    memset(guest + g_esp - 0x400, 0xEE, 0x400);
    g_eax = result;
    g_ecx = g_edx = 0xEEEEEEEEu;
    g_esp += 4u + popped;
}
static uint32_t call(void (*fn)(void), uint32_t from, uint32_t self, const uint32_t *a, uint32_t n)
{
    uint32_t i;
    for (i = n; i-- > 0; )
        PUSH32(g_esp, a[i]);
    PUSH32(g_esp, from);
    g_ecx = self;
    fn();
    return g_eax;
}

void sub_000594D0(void)
{
    const uint32_t p = heap_next, size = arg(0);
    if (++heap_calls == heap_fail_at) {
        leave(0, 0);
        return;
    }
    memset(guest + p, 0xCD, size);
    heap_next += (size + 0x1Fu) & ~0xFu;
    leave(p, 0);
}
void sub_0027A7B0(void)
{
    const uint32_t node = g_ecx, which = arg(0);
    CHECK(which == 0x0048CCFCu || which == 0x0048CCF0u);
    leave(MEM8(node + 0x20u) == '?' ? 0u : node + (which == 0x0048CCFCu ? 0x20u : 0x40u), 4);
}
void sub_0027AF40(void)
{
    const double v = MEM32(g_ecx + 0x60u);
    CHECK(arg(0) == 0x0048CCE8u);
    g_fp_top = (g_fp_top - 1) & 7;
    g_fp_stack[g_fp_top] = v;
    leave(0xEEEEEEEEu, 4);
}
void sub_002F8078(void)
{
    const uint32_t v = (uint32_t)g_fp_stack[g_fp_top];
    g_fp_top = (g_fp_top + 1) & 7;
    leave(v, 0);
}

static void sub_0027A960_gen(void)
{
    leave((int32_t)MEM32(g_ecx + 0xCu) > 0 ? MEM32(MEM32(g_ecx + 4u)) : 0u, 0);
}
void sub_0027A960(void) { if (!car_list_root()) sub_0027A960_gen(); }

static void model_loader(int original)
{
    const uint32_t list = g_ecx, sp = g_esp;
    uint32_t root, node, n = 0, a[1] = { 0x28u }, map;
    g_esp -= 0x6Cu;
    root = call(original ? sub_0027A960_gen : sub_0027A960, 0x00044405u, XML, NULL, 0);
    if (root)
        for (node = MEM32(root + 0x14u); node; node = MEM32(node + 0x18u), n++) {
            const uint32_t e = list + 4u + n * 0x8Cu;
            strcpy((char *)guest + e, (char *)guest + node + 0x20u);
            strcpy((char *)guest + e + 0x3Cu, (char *)guest + node + 0x40u);
            MEM32(list + 0xA414u + n * 8u) = e;
            MEM32(e + 0x7Cu) = MEM32(node + 0x60u);
            MEM32(list + 0xA418u + n * 8u) = MEM32(node + 0x60u);
        }
    MEM32(list) = n;
    map = call(sub_000594D0, 0, 0, a, 1);
    if (map) {
        MEM32(map + 0x20u) = list + 0xA414u;
        MEM32(map + 0x24u) = n;
    }
    MEM32(list + 0xAD74u) = map;
    g_esp = sp;
    leave(0xEEEEEEEEu, 0);
}
static void sub_00044340_gen(void) { model_loader(0); }
static void original_loader(void) { model_loader(1); }
void sub_00044340(void) { sub_00044340_gen(); car_list_loaded(); }

static uint32_t static_find(uint32_t ordinal)
{
    uint32_t i;
    for (i = 0; i < MEM32(LIST); i++)
        if (MEM32(LIST + 0x80u + i * 0x8Cu) == ordinal)
            return LIST + 4u + i * 0x8Cu;
    return 0;
}
static void sub_00052A00_gen(void) { leave(static_find(arg(0)), 4); }
void sub_00052A00(void) { if (!car_list_by_ordinal()) sub_00052A00_gen(); }
static void sub_001F2B10_gen(void)
{
    uint32_t i, e = LIST + 4u, found = 0;
    for (i = 0; i < MEM32(LIST) && !found; i++, e += 0x8Cu)
        if (!strcmp((char *)guest + arg(0), (char *)guest + e))
            found = e;
    leave(found, 4);
}
void sub_001F2B10(void) { if (!car_list_by_name()) sub_001F2B10_gen(); }
static void sub_00056A40_gen(void) { leave(static_find(arg(0)) ? 0x600D0000u + arg(0) : 0u, 16); }
void sub_00056A40(void) { if (!car_list_entry_known()) sub_00056A40_gen(); }
static void sub_0021EBF0_gen(void) { named_entry = arg(0); leave(0, 8); }
void sub_0021EBF0(void) { if (!car_list_names()) sub_0021EBF0_gen(); }

/* A profile's garage is read (here: is there already), and the parts of a car. */
static uint32_t garage_ok, parts_for;
static void sub_00179C40_gen(void) { leave(0xEEEEEE00u + garage_ok, 8); }
void sub_00179C40(void)
{
    const uint32_t from = MEM32(g_esp), table = MEM32(g_ecx);
    sub_00179C40_gen();
    if (g_eax & 0xFFu)
        car_list_garage(table, from);
}
static void sub_000550D0_gen(void) { parts_for = arg(0); leave(0, 4); }
void sub_000550D0(void) { car_list_parts(); sub_000550D0_gen(); }

static uint32_t row_ordinal;
static void sub_0016B0E0_gen(void) { leave(row_ordinal, 0); }
void sub_0016B0E0(void)
{
    const uint32_t from = MEM32(g_esp);
    sub_0016B0E0_gen();
    g_eax = car_list_bit(g_eax, from);
}

/* The pictures: a texture is a block whose +0x110 counts its references. */
void sub_0005BC00(void)
{
    const char *path = (const char *)guest + arg(0);
    unsigned n = 0;
    CHECK(sscanf(path, "D:\\MEDIA\\CarIcons%u.xpr", &n) == 1);
    leave(n <= sheets_on_disc ? 0x20u : 0xFFFFFFFFu, 4);
}
void sub_000644A0(void) { MEM8(0x0058DC10u) = (uint8_t)arg(0); MEM32(0x0058DC14u) = arg(1); leave(0, 0); }
void sub_001421C0(void)
{
    const uint32_t list = arg(3), n = arg(4), sp = g_esp, a[1] = { 0x20u };
    uint32_t i, from = MEM32(list + 4u), to, had = from ? (MEM32(list + 8u) - from) / 0x18u : 0u, sheet = 0;
    const uint32_t b[1] = { (had + n) * 0x18u };
    CHECK(arg(1) == 0x80u && arg(2) == 0x40u && n == 64u);
    CHECK(sscanf((const char *)guest + arg(0), "D:\\MEDIA\\CarIcons%u.xpr", &sheet) == 1 && sheet == had / 64u + 1u);
    CHECK(MEM8(0x0058DC10u) == 1);
    g_esp -= 0x100u;
    to = call(sub_000594D0, 0, 0, b, 1);
    memcpy(guest + to, guest + from, had * 0x18u);
    g_esp = sp - 0x100u;
    from = call(sub_000594D0, 0, 0, a, 1);
    MEM32(from) = 0x7E7E7E7Eu;
    for (i = 0; i < n; i++) {
        MEM32(to + (had + i) * 0x18u) = 0x0049DFE0u;
        MEM32(to + (had + i) * 0x18u + 4u) = sheet;
        MEM32(to + (had + i) * 0x18u + 8u) = i;
    }
    MEM32(list + 4u) = to;
    MEM32(list + 8u) = MEM32(list + 12u) = to + (had + n) * 0x18u;
    textures_alive++;
    g_esp = sp;
    leave(from, 0);
}
void sub_001C0010(void) { CHECK(MEM32(g_ecx) == 0x7E7E7E7Eu); leave(0, 0); }
void sub_001BF730(void) { CHECK(MEM32(g_ecx) == 0x7E7E7E7Eu); MEM32(g_ecx) = 0; textures_alive--; leave(0, 0); }
void sub_0033B9F0(void) { drawn = MEM32(arg(0) + 4u) * 1000u + MEM32(arg(0) + 8u); leave(0, 4); }
void sub_00371F20(void)
{
    const uint32_t object = g_ecx, sp = g_esp;
    uint32_t i;
    memset(guest + object, 0, 0x220);
    MEM32(object + 4u) = arg(0);
    MEM8(0x0058DC10u) = 1;
    g_esp -= 0x400u;
    for (i = 0; i < 5; i++) {
        const uint32_t keep = g_esp;
        uint32_t a[5] = { OUT, 0x80u, 0x40u, object + 0xB0u, 64u };
        sprintf((char *)guest + OUT, "D:\\MEDIA\\CarIcons%u.xpr", i + 1u);
        MEM32(object + 0xC0u + 4u * i) = call(sub_001421C0, 0, 0, a, 5);
        g_esp = keep;
    }
    MEM8(0x0058DC10u) = 0;
    g_esp = sp;
    leave(object, 4);
}
static void sub_00372280_gen(void)
{
    const uint32_t sp = g_esp, profile = arg(0);
    uint32_t a[1] = { 0x220u }, object = call(sub_000594D0, 0, 0, a, 1);
    g_esp = sp;
    if (object) {
        a[0] = profile;
        object = call(sub_00371F20, 0, object, a, 1);
    }
    g_esp = sp;
    leave(object, 0);
}
void sub_00372280(void) { if (!car_icons_create()) sub_00372280_gen(); }
static void sub_00371B70_gen(void)
{
    const uint32_t object = g_ecx, sp = g_esp;
    uint32_t i;
    for (i = 0; i < 5; i++) {
        call(sub_001C0010, 0, MEM32(object + 0xC0u + 4u * i), NULL, 0);
        call(sub_001BF730, 0, MEM32(object + 0xC0u + 4u * i), NULL, 0);
    }
    g_esp = sp;
    leave(0, 0);
}
void sub_00371B70(void) { car_icons_destroy(); sub_00371B70_gen(); }
static void sub_00371870_gen(void)
{
    const uint32_t out = arg(0);
    memcpy(guest + out, guest + MEM32(g_ecx + 0xB4u) + arg(1) * 0x18u, 0x18);
    leave(out, 8);
}
void sub_00371870(void) { if (!car_icons_get()) sub_00371870_gen(); }
static void sub_003718C0_gen(void)
{
    const uint32_t object = g_ecx, sp = g_esp, i = arg(0);
    const uint32_t a[1] = { MEM32(object + 0xB4u) + i * 0x18u };
    call(sub_0033B9F0, 0, arg(1), a, 1);
    MEM8(object + 0xD4u + i) = 1;
    MEM8(object + 0x214u) = 1;
    g_esp = sp;
    leave(1, 8);
}
void sub_003718C0(void) { if (!car_icons_draw()) sub_003718C0_gen(); }

/* ── 3. Testing language ───────────────────────────────────── */

/* Calls a function of the title as the title does. It has to keep ebx, esi,
 * edi, ebp and the caller's stack, and to take `popped` bytes off. */
static uint32_t title(void (*fn)(void), uint32_t from, uint32_t self, const uint32_t *a, uint32_t n, uint32_t popped)
{
    static uint8_t above[0x1000];
    uint32_t sp, result;
    g_esp = ESP;
    g_ebx = 0xB1B1B1B1u; g_esi = 0x51515151u; g_edi = 0xD1D1D1D1u; g_ebp = g_seh_ebp = 0x00E12340u; g_fp_top = 5;
    memcpy(above, guest + ESP, sizeof above);
    sp = ESP - 4u * n + popped;
    result = call(fn, from, self, a, n);
    CHECK(g_esp == sp);
    CHECK(g_ebx == 0xB1B1B1B1u && g_esi == 0x51515151u && g_edi == 0xD1D1D1D1u);
    CHECK(g_ebp == 0x00E12340u && g_seh_ebp == 0x00E12340u);
    CHECK(g_fp_top == 5 && !memcmp(above, guest + ESP, sizeof above));
    return result;
}
static uint32_t find(uint32_t ordinal) { return title(sub_00052A00, 0x1111u, LIST, &ordinal, 1, 4); }
static uint32_t garage_car(uint32_t ordinal)
{
    const uint32_t a[4] = { ordinal, 0, 0, 0 };
    return title(sub_00056A40, 0x1111u, 0, a, 4, 16);
}
static uint32_t find_name(const char *name)
{
    const uint32_t a[1] = { OUT };
    strcpy((char *)guest + OUT, name);
    return title(sub_001F2B10, 0x1111u, LIST, a, 1, 4);
}

/* Ordinals as in the title's list, with gaps, and from 250 on without. */
static uint32_t ordinal_of(uint32_t i) { return i < 231 ? i + i / 20u + 1u : 250u + i - 231u; }

static void given_cars(uint32_t n)
{
    uint32_t i;
    memset(guest, 0, GUEST_SIZE);
    heap_next = HEAP;
    heap_calls = heap_fail_at = 0;
    MEM32(XML + 4u) = XML + 0x20u;
    MEM32(XML + 0xCu) = 1;
    MEM32(XML + 0x20u) = XML + 0x40u;
    MEM32(XML + 0x40u + 0x14u) = n ? NODES : 0u;
    for (i = 0; i < n; i++) {
        const uint32_t node = NODES + i * NODE_SIZE;
        MEM32(node + 0x18u) = i + 1u < n ? node + NODE_SIZE : 0u;
        sprintf((char *)guest + node + 0x20u, "Car%u", i);
        sprintf((char *)guest + node + 0x40u, "Short%u", i);
        MEM32(node + 0x60u) = ordinal_of(i);
    }
    MEM32(LIST + LIST_SIZE) = 0x5AFE5AFEu;      /* the next global */
    MEM32(MODELS + 4u) = MODEL_ROWS;
    MEM32(MODELS + 8u) = MODEL_ROWS + n * 0x68u;
    for (i = 0; i < n; i++)
        MEM32(MODEL_ROWS + i * 0x68u) = ordinal_of(i);
    stopped = 0;
}

static void list_answers(uint32_t n)
{
    uint32_t i, e, map = MEM32(LIST_MAP);
    char name[32];
    CHECK(MEM32(LIST) == n && MEM32(map + 0x24u) == n);
    CHECK(MEM32(LIST + LIST_SIZE) == 0x5AFE5AFEu);
    for (i = 0; i < n; i++) {
        e = find(ordinal_of(i));
        sprintf(name, "Car%u", i);
        CHECK(e && !strcmp((char *)guest + e, name) && MEM32(e + 0x7Cu) == ordinal_of(i));
        CHECK(!MEM32(e + 0x80u) && !MEM32(e + 0x84u) && !MEM32(e + 0x88u));
        CHECK(find_name(name) == e);
        sprintf(name, "Short%u", i);
        CHECK(!strcmp((char *)guest + e + 0x3Cu, name));
        CHECK(MEM32(MEM32(map + 0x20u) + i * 8u) == e && MEM32(MEM32(map + 0x20u) + i * 8u + 4u) == ordinal_of(i));
        CHECK(garage_car(ordinal_of(i)) == 0x600D0000u + ordinal_of(i));
        if (failures > 20)
            return;
    }
    CHECK(!find(0) && !find(21) && !find(ordinal_of(n)) && !find(0xFFFFFFFFu));
    CHECK(!find_name("Car") && !find_name("") && !find_name("car1"));
    CHECK(!garage_car(0) && !garage_car(ordinal_of(n)));
}

/* ── 4. Tests ──────────────────────────────────────────────── */

/* Up to 300 cars: the memory is, byte for byte, what the title's loader leaves. */
static void small_list(uint32_t n)
{
    static uint8_t want[0x100000];
    uint32_t a[2] = { 0x00123456u, 0 };
    given_cars(n);
    title(original_loader, 0, LIST, NULL, 0, 0);
    memcpy(want, guest + 0x00500000u, sizeof want);
    given_cars(n);
    title(sub_00044340, 0, LIST, NULL, 0, 0);
    CHECK(!memcmp(want, guest + 0x00500000u, sizeof want));
    CHECK(heap_calls == 1);
    list_answers(n);
    title(sub_0021EBF0, 0x00366EDAu, OUT, a, 2, 8);
    CHECK(named_entry == a[0]);
    CHECK(!stopped);
}

/* 291 cars, numbers up to 309: below 300 the viewer's entry is the title's (the place `ordinal`), from there on the
 * car's own. */
static void small_list_in_viewer(int off)
{
    uint32_t a[2] = { 0x00123456u, 0 }, i;
    given_cars(291);
    title(sub_00044340, 0, LIST, NULL, 0, 0);
    CHECK(ordinal_of(290) == 309u);
    for (i = 0; i < 291u; i++) {
        MEM32(VIEWER_CAR) = ordinal_of(i);
        title(sub_0021EBF0, 0x00366EDAu, OUT, a, 2, 8);
        CHECK(named_entry == (off || ordinal_of(i) < 300u ? a[0] : LIST + 4u + i * 0x8Cu));
    }
    MEM32(VIEWER_CAR) = 310u;                                           /* no such car */
    title(sub_0021EBF0, 0x00366EDAu, OUT, a, 2, 8);
    CHECK(named_entry == (off ? a[0] : LIST + 4u));
}

static void given_garage(uint32_t rows)
{
    uint32_t i;
    memset(guest + GARAGE_ROWS, 0, 301u * 0xB0u);
    MEM32(GARAGE + 4u) = GARAGE_ROWS;
    MEM32(GARAGE + 8u) = GARAGE_ROWS + rows * 0xB0u;
    for (i = 0; i < rows; i++) {
        MEM32(GARAGE_ROWS + i * 0xB0u) = i;
        MEM32(GARAGE_ROWS + i * 0xB0u + 4u) = ordinal_of(i % MEM32(XML + 0x10u));
    }
    MEM32(GARAGE_ROWS + rows * 0xB0u + 4u) = 9999u;                     /* behind the garage: not looked at */
    MEM32(OUT) = GARAGE;
}
static uint32_t stops(uint32_t from)
{
    uint32_t a[2] = { 0x00123456u, 1u };
    const uint32_t before = stopped;
    CHECK((title(sub_00179C40, from, OUT, a, 2, 8) & 0xFFu) == garage_ok);
    return stopped - before;
}

/* A garage with a car which the game folder lacks ends the program, with the number in the message. */
static void garages(uint32_t n)
{
    static const uint32_t load[2] = { 0x00057709u, 0x00057BD9u };
    uint32_t i, k, a[1];
    given_cars(n);
    title(sub_00044340, 0, LIST, NULL, 0, 0);
    MEM32(XML + 0x10u) = MEM32(LIST);                                   /* cars of the list in use */
    garage_ok = 1;
    for (k = 0; k < 2u; k++) {
        given_garage(0);
        CHECK(!stops(load[k]));
        given_garage(300);
        CHECK(!stops(load[k]));
        for (i = 0; i < 300u; i += 23u) {                               /* one, at every place; the first and the last too */
            given_garage(300);
            MEM32(GARAGE_ROWS + (i ? i + 0u : 299u) * 0xB0u + 4u) = 3000u + i;
            CHECK(stops(load[k]) == 1);
            sprintf((char *)guest + OUT + 0x100u, "car number %u,", 3000u + i);
            CHECK(strstr(message, (char *)guest + OUT + 0x100u) && strstr(message, "profile is as it was"));
        }
        given_garage(300);
        MEM32(GARAGE_ROWS + 4u) = 3500u;
        MEM32(GARAGE_ROWS + 7u * 0xB0u + 4u) = 0xFFFFFFFFu;
        MEM32(GARAGE_ROWS + 9u * 0xB0u + 4u) = 21u;                     /* a gap in the numbers */
        CHECK(stops(load[k]) == 1 && strstr(message, "car number 3500 (and 2 more),"));
        CHECK(!stops(0x00063FD5u));                                     /* gamecars.dat */
        garage_ok = 0;
        CHECK(!stops(load[k]));                                         /* could not be read: the title's matter */
        garage_ok = 1;
    }
    given_garage(5);
    MEM32(MODEL_ROWS + 3u * 0x68u) = 3001u;                             /* in the list, but without a model */
    CHECK(stops(load[0]) == 1 && strstr(message, "car number 4,"));
    MEM32(MODELS + 8u) = MODEL_ROWS;                                    /* no models read yet */
    CHECK(!stops(load[0]));

    stopped = 0;
    for (i = 0; i < MEM32(LIST); i++) {
        a[0] = ordinal_of(i);
        title(sub_000550D0, 0x1111u, PROFILE, a, 1, 4);
        CHECK(!stopped && parts_for == a[0]);
    }
    for (i = 0; i < 3u; i++) {
        a[0] = i == 0 ? 3000u : i == 1u ? 0xFFFFFFFFu : 21u;
        title(sub_000550D0, 0x1111u, PROFILE, a, 1, 4);
        CHECK(stopped == i + 1u && strstr(message, "The game needs car number"));
    }
    MEM32(LIST) = 0;                                                    /* no list yet */
    title(sub_000550D0, 0x1111u, PROFILE, a, 1, 4);
    CHECK(stopped == 3u);
}

/* The reason for all this: car 301 of the title's loader. */
static void title_overflows(void)
{
    given_cars(301);
    title(original_loader, 0, LIST, NULL, 0, 0);
    CHECK(MEM32(LIST + 0xA414u) != LIST + 4u);
}

static void large_list(uint32_t n)
{
    uint32_t a[2] = { 0x00123456u, 0 }, i;
    given_cars(n);
    title(sub_00044340, 0, LIST, NULL, 0, 0);
    list_answers(n);
    for (i = 0; i < n; i += 7) {
        MEM32(VIEWER_CAR) = ordinal_of(i);
        title(sub_0021EBF0, 0x00366EDAu, OUT, a, 2, 8);
        CHECK(named_entry == find(ordinal_of(i)));
        title(sub_0021EBF0, 0x001336F9u, OUT, a, 2, 8);
        CHECK(named_entry == a[0]);
    }
}

/* Names which do not fit are cut, a car without names keeps empty ones; its neighbours stay whole. */
static void odd_names(void)
{
    uint32_t e, next;
    given_cars(301);
    memset(guest + NODES + 5u * NODE_SIZE + 0x20u, 'x', 0x3Fu);         /* 63 characters, the last 31 also the short name; the name takes 59 */
    MEM8(NODES + 9u * NODE_SIZE + 0x20u) = '?';                         /* no attributes */
    title(sub_00044340, 0, LIST, NULL, 0, 0);
    e = find(ordinal_of(5));
    CHECK(strlen((char *)guest + e) == 59u && strlen((char *)guest + e + 0x3Cu) == 31u);
    e = find(ordinal_of(9));
    CHECK(e && !MEM8(e) && !MEM8(e + 0x3Cu));
    next = find(ordinal_of(10));
    CHECK(next == e + 0x8Cu && !strcmp((char *)guest + next, "Car10"));
}

/* Switched off: the list is cut, not written past its end. */
static void cut_list(uint32_t n)
{
    given_cars(n);
    title(sub_00044340, 0, LIST, NULL, 0, 0);
    list_answers(300);
}

/* No memory for the list: the program is ended, and nothing has been written. */
static void no_memory(uint32_t n)
{
    given_cars(n);
    heap_fail_at = 1u;
    stopped = 0;
    title(sub_00044340, 0, LIST, NULL, 0, 0);
    CHECK(stopped == 1 && strstr(message, "Not enough memory"));
    CHECK(!MEM32(LIST) && !MEM32(LIST + 0x80u) && MEM32(LIST + LIST_SIZE) == 0x5AFE5AFEu);
}

/* 4,096 cars and no more: the static entries which the viewer scans end inside the title's data. */
static void most_cars(void)
{
    given_cars(4096);
    title(sub_00044340, 0, LIST, NULL, 0, 0);
    CHECK(!stopped && MEM32(LIST) == 4096u && find(ordinal_of(4095)));
    given_cars(4097);
    title(sub_00044340, 0, LIST, NULL, 0, 0);
    CHECK(stopped == 1 && strstr(message, "4097 cars") && !MEM32(LIST) && MEM32(LIST + LIST_SIZE) == 0x5AFE5AFEu);
}

/* The two loops: a bit for each car of the database in 8 words of the profile.
 * bits_main.c has the title's own loops. */
static void unlock_bits(uint32_t from, uint32_t n)
{
    uint32_t i, bit, want[8] = { 0 };
    memset(guest + PROFILE, 0, 0x400);
    for (i = 0; i < n; i++) {
        row_ordinal = ordinal_of(i);
        bit = title(sub_0016B0E0, from, 0, NULL, 0, 0);
        MEM32(PROFILE + (bit >> 5) * 4u) |= 1u << (bit & 31u);
        if (row_ordinal < 256u)
            want[row_ordinal >> 5] |= 1u << (row_ordinal & 31u);
        CHECK(title(sub_0016B0E0, 0x00120EF8u, 0, NULL, 0, 0) == row_ordinal);
    }
    if (n > 237u)
        want[7] |= 0x80000000u;
    CHECK(!memcmp(want, guest + PROFILE, sizeof want));
    for (i = 8; i < 0x100; i++)
        CHECK(!MEM32(PROFILE + i * 4u));
}

/* The object of a profile keeps to its five sheets, whatever is on the disc. */
static void pictures(uint32_t on_disc, uint32_t profile)
{
    const uint32_t sheets = profile ? 5u : on_disc, images = sheets * 64u;
    uint32_t object, i, a[2] = { profile, 0 };
    object = title(sub_00372280, 0, 0, a, 1, 0);
    CHECK(object && MEM32(object + 4u) == a[0] && textures_alive == sheets && !MEM8(0x0058DC10u));
    CHECK((MEM32(object + 0xB8u) - MEM32(object + 0xB4u)) / 0x18u == images);
    for (i = 0; i < images + 100u; i++) {
        const uint32_t shown = i < images ? i : 0u;
        a[0] = OUT + 0x100u; a[1] = i;
        CHECK(title(sub_00371870, 0, object, a, 2, 8) == a[0]);
        CHECK(MEM32(a[0] + 4u) == shown / 64u + 1u && MEM32(a[0] + 8u) == shown % 64u);
        MEM8(object + 0x214u) = 0;
        drawn = 0;
        a[0] = i; a[1] = 0x00AAAA00u;
        CHECK((title(sub_003718C0, 0, object, a, 2, 8) & 0xFFu) == 1u);
        CHECK(drawn == (i < images ? (i / 64u + 1u) * 1000u + i % 64u : 0u));
        CHECK(MEM8(object + 0x214u) == (i < 320u));
    }
    CHECK(MEM32(object + 0x218u) == 0 && MEM8(object + 0xD4u + 319u) == 1);
    title(sub_00371B70, 0, object, NULL, 0, 0);
    CHECK(!textures_alive);
}

/* No memory for the object: 0, as from the title. */
static void no_pictures(void)
{
    const uint32_t a[1] = { 0 };
    heap_calls = 0;
    heap_fail_at = 1;
    CHECK(!title(sub_00372280, 0, 0, a, 1, 0) && !textures_alive);
    heap_fail_at = 0;
}

int main(int argc, char **argv)
{
    const int off = argc > 1 && !strcmp(argv[1], "off");
    guest = calloc(1, GUEST_SIZE);
    if (!guest)
        return 2;
    g_xbox_mem_offset = (ptrdiff_t)guest;
    sheets_on_disc = argc > 1 && !strcmp(argv[1], "five") ? 5u : 18u;

#define RUN(t) do { test_name = #t; t; } while (0)
    RUN(small_list(0));
    RUN(small_list(1));
    RUN(small_list(231));
    RUN(small_list(300));
    RUN(title_overflows());
    if (off) {
        RUN(cut_list(301));
        RUN(cut_list(1100));
        RUN(small_list_in_viewer(1));
        RUN(garages(231));
        RUN(garages(1100));             /* cut at 300: the garage has 300 of these */
        RUN(pictures(5, 0));
        RUN(pictures(5, 0x00ABCDE0u));
    } else {
        RUN(no_memory(1100));
        RUN(large_list(301));
        RUN(large_list(1100));
        RUN(small_list(231));       /* after a large one */
        RUN(small_list_in_viewer(0));
        RUN(garages(231));
        RUN(garages(300));
        RUN(garages(1100));
        RUN(most_cars());
        RUN(odd_names());
        RUN(unlock_bits(CAR_BIT_CAREER, 231));
        RUN(unlock_bits(CAR_BIT_CAREER, 1100));
        RUN(unlock_bits(CAR_BIT_ARCADE, 1100));
        RUN(pictures(sheets_on_disc, 0));
        RUN(pictures(sheets_on_disc, 0x00ABCDE0u));
        RUN(no_pictures());
    }
    printf("%s: %d failure(s)\n", off ? "FZ_CAR_LIST=0" : "on", failures);
    return failures != 0;
}
