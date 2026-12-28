/* Test of the race tables of a Drivatar with more tracks than its file knows.
 *
 * The title's own lifted functions run (gen_test.py): the constructor of
 * CRaceTableCollection, ReadIndex behind the wrapper of recomp_manual.c, and
 * Save. Played here: heap, track list, file, signature. Names are made up.
 *
 *     track_stats_test        what Save writes is what was read, and zeroes
 *                             for the tracks the file did not know
 *     track_stats_test raw    without the wrapper: the test has to see Save
 *                             read past the end of the array
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "recomp_types.h"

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

void wrapper_00253880(void);
void sub_00253880_gen(void);
void sub_00253710(void);
void sub_002544B0(void);
void sub_00246B80(void);
void sub_00243AE0(void);

#define GUEST_SIZE  0x01000000u
#define TEXT_NAMES  0x004C9B70u     /* "savedTrackList" */
#define TEXT_STATS  0x004C9B64u     /* "trackStats" */
#define VT_POINTERS 0x004C9AD0u     /* vtables of the matrices of the class */
#define VT_STATS    0x004C8F74u
#define VT_CHARS    0x004C8CCCu
#define TRACKS      0x00700000u     /* track list: +0 count, +0x14 -> names */
#define NAMES       0x00701000u
#define NAME_TEXT   0x00702000u
#define SET         0x00710000u     /* CRaceTableCollection */
#define HEADER      0x00711000u     /* file: +0 records, +4 how many; a record: name, type, rows, columns, place */
#define RECORDS     0x00711100u
#define STREAM      0x00712000u
#define STREAM_VT   0x00712100u
#define TABLE       0x00713000u     /* a race table: only its address counts */
#define ESP         0x00E00000u
#define HEAP        0x00900000u
#define FAKE_RESIZE 0x000F0010u     /* addresses of the functions played here */
#define FAKE_SEEK   0x000F0020u
#define FAKE_READ   0x000F0030u
#define SIGNATURE   20u
#define MOST        64u

static uint8_t *guest;
static int failures, raw;
#define CHECK(c) do { if (!(c)) { failures++; printf("FAIL line %d: %s\n", __LINE__, #c); } } while (0)

static uint32_t arg(int n) { return MEM32(g_esp + 4u + 4u * (uint32_t)n); }
static void leave(uint32_t result, uint32_t popped)
{
    memset(guest + g_esp - 0x200, 0xEE, 0x200);
    g_eax = result; g_ecx = g_edx = 0xEEEEEEEEu; g_esp += 4u + popped;
}

/* ── Heap: what lies behind a block is never 0 ─────────────── */

static struct { uint32_t at, size; int live; } blocks[4096];
static uint32_t nblocks, heap_next, live;
void sub_000594D0(void)
{
    const uint32_t size = arg(0), at = heap_next;
    blocks[nblocks].at = at; blocks[nblocks].size = size; blocks[nblocks++].live = 1;
    live++;
    memset(guest + at, 0xCD, size + 64u);
    heap_next += (size + 79u) & ~15u;
    leave(at, 0);
}
void sub_00059560(void)
{
    uint32_t i;
    for (i = 0; i < nblocks && !(blocks[i].live && blocks[i].at == arg(0)); i++) { }
    CHECK(i < nblocks);
    if (i < nblocks) { blocks[i].live = 0; live--; memset(guest + blocks[i].at, 0xDD, blocks[i].size); }
    leave(0xEEEEEEEEu, 0);
}
static uint32_t room(uint32_t at)
{
    uint32_t i;
    for (i = 0; i < nblocks; i++)
        if (blocks[i].live && blocks[i].at == at)
            return blocks[i].size;
    return 0;
}

/* ── The file: names, numbers, signature ───────────────────── */

typedef struct { uint32_t tracks; uint8_t names[MOST * 40u]; uint32_t stats[MOST]; uint8_t sign[SIGNATURE]; } File;
static File in, out;
static uint32_t read_at, stats_room;

static uint32_t file_read(uint32_t to, uint32_t size)
{
    const uint32_t n = in.tracks * 40u, s = n + in.tracks * 4u;
    const uint8_t *from = read_at < n ? in.names + read_at
                        : read_at < s ? (const uint8_t *)in.stats + (read_at - n) : in.sign + (read_at - s);
    memcpy(guest + to, from, size);
    read_at += size;
    return size;
}
static void fake_seek(void) { read_at = 0; leave(0, 4); }                      /* only to the names */
static void fake_read(void) { leave(file_read(arg(0), arg(1)), 8); }
static void fake_resize(void)                                                  /* the pointers to the tables */
{
    const uint32_t m = g_ecx, n = arg(0), bytes = n * 4u;
    MEM32(m + 8u) = heap_next; MEM32(m + 0xCu) = n;
    blocks[nblocks].at = heap_next; blocks[nblocks].size = bytes; blocks[nblocks++].live = 1; live++;
    heap_next += (bytes + 79u) & ~15u;
    leave(0, 8);
}
void sub_00249DD0(void) { leave(MEM32(g_ecx) == TEXT_NAMES ? 1u : 4u, 0); }    /* size of an element */
void sub_00268BFA(void) { leave((uint32_t)strcmp((char *)guest + arg(0), (char *)guest + arg(1)), 8); }
void sub_0024A050(void)                                                       /* record (name, type, rows, columns, 0) */
{
    const uint32_t r = g_ecx;
    MEM32(r) = arg(0); MEM32(r + 8u) = arg(2); MEM32(r + 0xCu) = arg(3);
    leave(r, 20);
}
void sub_0024A570(void)                                                       /* writer: a record and its data */
{
    const uint32_t r = arg(0), from = arg(1), n = MEM32(r + 8u);
    if (MEM32(r) == TEXT_NAMES) {
        out.tracks = n;
        memcpy(out.names, guest + from, n * 40u);
    } else {
        stats_room = room(from);
        memcpy(out.stats, guest + from, n * 4u);
    }
    leave(1, 8);
}
/* The signature: how many tables went in. */
static uint32_t signed_tables;
void sub_00266CA9(void) { leave(SIGNATURE, 4); }
void sub_00266D0B(void) { signed_tables = 0; leave(0x51u, 4); }
void sub_00266D1F(void) { signed_tables++; leave(0, 12); }
void sub_00266D6D(void)
{
    memset(guest + arg(1), (int)(0x40u + signed_tables), SIGNATURE);
    memset(out.sign, (int)(0x40u + signed_tables), SIGNATURE);
    leave(0, 8);
}

/* ── The rest: strings, streams, tables ────────────────────── */

void sub_00259460(void) { leave(TRACKS, 0); }
void sub_00270670(void) { leave(g_ecx, 0); }
void sub_00270690(void) { leave(0, 0); }
void sub_002702B0(void) { leave(g_ecx, 4); }
void sub_00270720(void) { leave(g_ecx, 4); }
void sub_00270970(void) { leave(g_ecx, 4); }
void sub_00270D00(void) { leave(g_ecx, 4); }
void sub_000A5CB0(void) { leave(1, 0); }
void sub_000A5DF0(void) { leave(g_ecx, 0); }
void sub_000A5EF0(void) { leave(0, 0); }
void sub_0027F6B0(void) { leave(0, 12); }          /* the file is not opened: what counts went to 0x24A570 before */
void sub_0024A7F0(void) { leave(0, 8); }
void sub_0024AAF0(void) { leave(g_ecx, 0); }
void sub_0024AB00(void) { leave(0, 0); }
void sub_002753B0(void) { leave(0, 0); }
void sub_00325830(void) { leave(1, 0); }           /* a table writes its own file */
void sub_00323870(void) { leave(0, 8); }           /* a copy of its signature */
#define NEVER(va) void sub_##va(void) { CHECK(!"called: " #va); leave(0, 0); }
NEVER(0026FF20) NEVER(00231DF0) NEVER(00231E70) NEVER(002F81AA)     /* errors */
NEVER(00225A90) NEVER(0024AD60) NEVER(00243720) NEVER(00257E40) NEVER(00258F00) NEVER(00270A60)
NEVER(00323AB0) NEVER(00324BE0) NEVER(00325640)                     /* files of tables */

static recomp_func_t find(uint32_t va)
{
    switch (va) {
    case 0x00246B80u: return sub_00246B80;
    case 0x00243AE0u: return sub_00243AE0;
    case FAKE_RESIZE: return fake_resize;
    case FAKE_SEEK:   return fake_seek;
    case FAKE_READ:   return fake_read;
    }
    return 0;
}
recomp_func_t recomp_lookup(uint32_t va) { return find(va); }
recomp_func_t recomp_lookup_manual(uint32_t va) { return find(va); }
recomp_func_t recomp_lookup_kernel(uint32_t va) { (void)va; return 0; }
void recomp_icall_fail_log(uint32_t va) { printf("no function at %08X\n", va); CHECK(!"indirect call"); }
void recomp_icall_not_code_log(uint32_t va) { printf("no code at %08X\n", va); CHECK(!"indirect call"); }
void xbox_GuestCpuPreempt(uint32_t va) { (void)va; }
void sub_00253880(void) { if (raw) sub_00253880_gen(); else wrapper_00253880(); }

/* ── Test ──────────────────────────────────────────────────── */

static uint32_t call(void (*fn)(void), uint32_t self, uint32_t a0, uint32_t a1, uint32_t args)
{
    const uint32_t sp = g_esp;
    if (args) { PUSH32(g_esp, a1); PUSH32(g_esp, a0); }
    PUSH32(g_esp, 0x00011000u);
    g_ecx = self; g_ebx = 0xB0B0B0B0u; g_esi = 0x51515151u; g_edi = 0xD1D1D1D1u;
    fn();
    CHECK(g_esp == sp);
    CHECK(g_ebx == 0xB0B0B0B0u && g_esi == 0x51515151u && g_edi == 0xD1D1D1D1u);
    g_esp = sp;
    return g_eax & 0xFFu;
}
static void name_of(uint32_t i, char *to) { sprintf(to, "track_%02u", i); }
/* A run of the title with this many tracks: a new, empty collection. */
static void start(uint32_t tracks)
{
    uint32_t i;
    memset(guest, 0, GUEST_SIZE);
    nblocks = live = 0; heap_next = HEAP; g_esp = ESP;
    strcpy((char *)guest + TEXT_NAMES, "savedTrackList");
    strcpy((char *)guest + TEXT_STATS, "trackStats");
    MEM32(VT_POINTERS + 0xCu) = FAKE_RESIZE;
    MEM32(VT_STATS + 0x10u) = 0x00246B80u;
    MEM32(VT_CHARS + 0x10u) = 0x00243AE0u;
    MEM32(TRACKS) = tracks; MEM32(TRACKS + 0x14u) = NAMES;
    for (i = 0; i < tracks; i++) {
        MEM32(NAMES + 4u * i) = NAME_TEXT + 32u * i;
        name_of(i, (char *)guest + NAME_TEXT + 32u * i);
    }
    call(sub_00253710, SET, 0, 0, 0);
    CHECK(MEM32(SET + 0x28u) == tracks && MEM32(SET + 0x20u) == tracks && room(MEM32(SET + 0x1Cu)) == 4u * tracks);
}
/* A file of a title with `tracks` tracks; `table`: this one has a race table, -1: none. */
static void made(uint32_t tracks, int table)
{
    uint32_t i;
    memset(&in, 0, sizeof in);
    in.tracks = tracks;
    for (i = 0; i < tracks; i++)
        in.stats[i] = 1000u + i;
    if (table >= 0) {
        char name[40];
        name_of((uint32_t)table, name);
        for (i = 0; name[i]; i++)
            in.names[(uint32_t)table + i * tracks] = (uint8_t)name[i];
    }
    memset(in.sign, table >= 0 ? 0x41 : 0x40, SIGNATURE);
}
static uint32_t load(void)
{
    MEM32(HEADER) = RECORDS; MEM32(HEADER + 4u) = 2u;
    MEM32(RECORDS) = TEXT_NAMES; MEM32(RECORDS + 8u) = in.tracks; MEM32(RECORDS + 0xCu) = 40u; MEM32(RECORDS + 0x10u) = 1u;
    MEM32(RECORDS + 0x14u) = TEXT_STATS; MEM32(RECORDS + 0x1Cu) = in.tracks; MEM32(RECORDS + 0x20u) = 1u;
    MEM32(RECORDS + 0x24u) = 1u;
    MEM32(STREAM) = STREAM_VT; MEM32(STREAM_VT + 0x14u) = FAKE_SEEK; MEM32(STREAM_VT + 0x20u) = FAKE_READ;
    return call(sub_00253880, SET, HEADER, STREAM, 2);
}
static void save(void)
{
    memset(&out, 0xAA, sizeof out);
    call(sub_002544B0, SET, 0, 0, 0);
}

/* Saved with `had` tracks, loaded and saved again with `now`. */
static void grows(uint32_t had, uint32_t now)
{
    const uint32_t most = had > now ? had : now;
    uint32_t i, wrong = 0, before;
    start(now);
    made(had, -1);
    before = live;
    CHECK(load() == 1);
    CHECK(live == before + 1u);                 /* the signature; no block lost */
    CHECK(MEM32(SET + 0x20u) == (raw ? had : most));
    CHECK(MEM16(SET + 0x26u) == (raw ? had : most) && MEM16(SET + 0x24u) == 1u);
    save();
    CHECK(out.tracks == now);
    for (i = 0; i < now; i++)
        wrong += out.stats[i] != (i < had ? 1000u + i : 0u);
    if (raw && had < now) {
        CHECK(stats_room == 4u * had);
        CHECK(wrong == now - had);              /* the heap went into the file */
    } else {
        CHECK(stats_room == 4u * most);
        CHECK(wrong == 0);
    }
    printf("saved with %u tracks, now %u: array %u bytes, written %u, %u wrong\n", had, now, stats_room, 4u * now, wrong);
}

int main(int argc, char **argv)
{
    uint32_t old;
    raw = argc > 1 && !strcmp(argv[1], "raw");
    guest = malloc(GUEST_SIZE);
    if (!guest)
        return 2;
    g_xbox_mem_offset = (ptrdiff_t)guest;
    grows(30, 30);
    grows(30, 32);
    grows(30, 40);
    grows(32, 40);
    grows(32, 32);

    /* The other way: a file of 32 tracks in a title with 30 (no wrapper there). */
    grows(32, 30);
    /* The same, with a race table for track 30, which the title does not
     * know: the signature is one over fewer tables, the file is refused. */
    start(30);
    made(32, 30);
    CHECK(load() == 0);

    /* The array is left alone where nothing is missing, and a file without it too. */
    start(32);
    made(32, -1);
    load();
    old = MEM32(SET + 0x1Cu);
    CHECK(room(old) == 128u);

    printf(failures ? "%d failures\n" : "all passed\n", failures);
    return failures != 0;
}
