/* Test of best_laps.c with the title's own lifted functions around its boards
 * (gen_laps_test.py): a result goes in through 0xA2340, as after a race, and a
 * board comes out through 0x32E1A0 and 0x9A4A0, as on the page of the records.
 * Played here: the list of boards, the heap, the texts of paths, the saved
 * profile, and its files, which are real files in the folder of the test.
 *
 *     best_laps_lifted_test <work folder> [folder with the files of a profile]
 *
 * Every step runs with the title's code alone as well ("raw"): that shows the
 * faults, and what has to stay byte for byte as it is.
 */
#include <windows.h>
#include <direct.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "recomp_types.h"
#include "best_laps.h"
#include "best_laps_file.h"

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
void xbox_GuestCpuPreempt(uint32_t va) { (void)va; }

void sub_0032E1A0_gen(void); void wrapper_0032E1A0(void);
void sub_0009A7A0_gen(void); void wrapper_0009A7A0(void);
void sub_0009AA60_gen(void); void wrapper_0009AA60(void);
void sub_000A2340_gen(void); void wrapper_000A2340(void);
void sub_0009A4A0(void);
void sub_0009AA30(void);

#define GUEST_SIZE 0x06000000u
#define BOARDS     0x00700000u      /* the list of boards: +0 its functions, +0x2E0 on */
#define BOARDS_VT  0x00700400u
#define PLAYERS    0x00700500u      /* what 0xCF090 gives */
#define STREAM_VT  0x00700600u
#define SIGN_VT    0x00700700u
#define SAVES      0x00701000u      /* the saved games with boards: one here */
#define TEXTS      0x00702000u
#define RECORDS    0x00710000u      /* of the courses */
#define ESP        0x007F0000u
#define HEAP       0x00800000u
#define LOCAL      100000u
#define NONE       0xFFFFFFFFu

static uint8_t *guest;
static int failures, raw;
static uint32_t heap;
static uint32_t refuse;                 /* 1: no memory for the next allocation, 2: for the one behind it .. */
static uint32_t refuse_size;            /* no memory for any of this size */
static struct { uint32_t at, size; } blocks[65536];
static uint32_t n_blocks;               /* in use */
#define CHECK(c) do { if (!(c)) { failures++; printf("FAIL line %d: %s\n", __LINE__, #c); } } while (0)

static uint32_t arg(int n) { return MEM32(g_esp + 4u + 4u * (uint32_t)n); }
/* A callee may do as it likes with ecx, edx and all below its stack. */
static void leave(uint32_t result, uint32_t popped)
{
    memset(guest + g_esp - 0x400, 0xEE, 0x400);
    g_eax = result; g_ecx = g_edx = 0xEEEEEEEEu; g_esp += 4u + popped;
}

/* ── Files ─────────────────────────────────────────────────── */

static char folder[MAX_PATH], save_folder[16] = "0123";
static uint8_t content[0x8000];
static uint32_t size, pos, number, writes;
static int profile = 1;                 /* 0: there is no saved game with boards */
static uint32_t refused_file;           /* the title does not take the signature of this one */

static const char *named(const char *name)
{
    static char p[4][MAX_PATH + 40];
    static int k;
    k = (k + 1) % 4;
    snprintf(p[k], sizeof p[k], strcmp(save_folder, "0123") ? "%s\\%s-%s" : "%s\\%s", folder,
             strcmp(save_folder, "0123") ? save_folder : name, name);
    return p[k];
}
static const char *board_file(uint32_t n) { char a[32]; snprintf(a, sizeof a, "Leaderboard%u", n); return named(a); }
static uint32_t load(const char *p, uint8_t *to, uint32_t room)
{
    FILE *f = fopen(p, "rb");
    uint32_t n = f ? (uint32_t)fread(to, 1, room, f) : 0;
    if (f) fclose(f);
    return n;
}
static void store(const char *p, const uint8_t *from, uint32_t n)
{
    FILE *f = fopen(p, "wb");
    if (!f) { CHECK(!"a file cannot be written"); return; }
    fwrite(from, 1, n, f); fclose(f);
}
BOOL xbox_translate_path(const char *path, wchar_t *host, DWORD room)
{
    CHECK(!strncmp(path, "U:\\", 3) && !strncmp(path + 3, save_folder, 4) && path[7] == '\\');
    return MultiByteToWideChar(CP_ACP, 0, named(path + 8), -1, host, (int)room) > 0;
}

/* The stream: read at +0x20 of both of its faces, size at +4, signature at +8 of the third. */
void sub_00055700(void)
{
    const uint32_t s = g_ecx;
    leave(s, 0);
    MEM32(s) = MEM32(s + 0xCu) = STREAM_VT; MEM32(s + 0x38u) = SIGN_VT;
}
void sub_00055810(void) { leave(0, 0); }
void sub_0027F6B0(void)                 /* (path, 2: to write, 0) */
{
    int good = 1;
    pos = 0;
    if (arg(1) != 2u)
        good = (size = load(board_file(number), content, sizeof content)) != 0 && number != refused_file;
    leave(0xAAAAAA00u | (uint32_t)good, 12);
}
static void stream_read(void)
{
    uint32_t n = arg(1), left = size - pos;
    if (n > left) n = left;             /* behind the end the rest of the room stays as it was */
    memcpy(guest + arg(0), content + pos, n);
    pos += n;
    leave(n, 8);
}
static void stream_size(void) { leave(size, 0); }
static void signature_size(void) { leave(20, 0); }
void sub_000A5EB0(void) { const uint32_t n = arg(0); if (n <= size - pos) pos += n; leave(0, 4); }
void sub_000A5CB0(void) { leave(0, 0); }
void sub_000A58E0(void)                 /* (data, size): with a signature, a made up one */
{
    uint8_t out[0x8000];
    uint32_t i, sum = 7;
    memcpy(out, guest + arg(0), arg(1));
    for (i = 0; i < arg(1); i++) sum = sum * 31u + out[i];
    for (i = 0; i < 5; i++, sum *= 77u) memcpy(out + arg(1) + 4u * i, &sum, 4);
    store(board_file(number), out, arg(1) + 20u);
    writes++;
    leave(1, 8);
}

/* ── The rest of the title ─────────────────────────────────── */

void sub_000594D0(void)
{
    const uint32_t n = (arg(0) + 15u) & ~15u, p = heap;
    if ((refuse && !--refuse) || arg(0) == refuse_size) { leave(0, 0); return; }
    CHECK(heap + n < GUEST_SIZE && n_blocks < 65536u);
    memset(guest + p, 0xCD, n);
    heap += n;
    blocks[n_blocks].at = p; blocks[n_blocks++].size = arg(0);
    leave(p, 0);
}
void sub_00059560(void)
{
    const uint32_t p = arg(0);
    uint32_t i;
    for (i = n_blocks; p && i-- > 0; )
        if (blocks[i].at == p) { memset(guest + p, 0xDD, blocks[i].size); blocks[i] = blocks[--n_blocks]; leave(0, 0); return; }
    CHECK(!p || p == SAVES || !"memory given back that is not in use");
    leave(0, 0);
}
void sub_0007B880(void)                 /* saved profiles */
{
    const uint32_t v = g_ecx;
    CHECK(arg(0) == 5u);
    leave(v, 4);
    MEM32(v + 4u) = profile ? SAVES : 0; MEM32(v + 8u) = profile ? SAVES + 0x348u : 0; MEM32(v + 0xCu) = MEM32(v + 8u);
}
static void opened(uint32_t popped) { const uint32_t p = g_ecx; leave(0xBBBBBB01u, popped); sprintf((char *)guest + p + 0x144u, "U:\\%s\\", save_folder); }
void sub_0007AEF0(void) { opened(0); }
void sub_0007B600(void) { opened(4); }
void sub_0007B230(void) { const uint32_t out = arg(0); leave(out, 8); MEM32(out + 0x18u) = 0; }
void sub_000C4180(void) { leave(0, 0); }
void sub_00270D00(void) { leave(0, 4); }
void sub_00270D20(void) { number = arg(0); leave(0, 4); }
void sub_002702D0(void) { leave(TEXTS, 0); }
void sub_002708E0(void) { leave(0, 4); }
void sub_00270690(void) { leave(0, 0); }
void sub_00265046(void) { leave(1234, 0); }
void sub_00265BDC(void) { uint32_t n = 0; while (MEM16(arg(0) + 2u * n)) n++; leave(n, 4); }
void sub_00034180(void) { CHECK(g_ecx == 0x5BAD28u && arg(0) == 77u); leave(TEXTS + 0x100u, 4); }
void sub_0009A5C0(void) { const uint32_t list = g_ecx, n = arg(0); leave(0, 4); MEM32(list + 8u) += n; }
void sub_002F881D(void) { leave(arg(0), 0); }
static uint32_t again;                  /* a result that comes in while 0xA2340 works on another: its row */
static uint32_t result_of(uint32_t mode, uint32_t row, uint32_t class, uint32_t ms, uint32_t car, const char *name, uint32_t a[9]);
void sub_000A2340(void);
void sub_000CF090(void)
{
    if (again) {
        const uint32_t sp = g_esp, row = again;
        uint32_t a[9], i;
        g_ecx = result_of(1, row, 1, 59000, 44, "TWO", a);
        again = 0;
        for (i = 9; i-- > 0; ) PUSH32(g_esp, a[i]);
        PUSH32(g_esp, 0x2222u);
        sub_000A2340();
        CHECK(g_esp == sp);
        g_esp = sp;
    }
    leave(PLAYERS, 0);
}
static void player(void) { leave(0, 4); }
void sub_000CC540(void) { CHECK(!"a player who is on Xbox Live"); leave(0, 0); }
void sub_000A5530(void) { CHECK(!"a time for Xbox Live"); leave(0, 0); }
void sub_00331220(void) { leave(BOARDS, 0); }

/* The list of boards. */
static struct { uint32_t key, board; } made[4096];
static uint32_t boards;
static void find(void)
{
    uint32_t i, found = 0;
    for (i = 0; i < boards; i++) if (made[i].key == arg(0)) found = made[i].board;
    leave(found, 4);
}
void sub_000C48A0(void)                 /* (where it is, pair) */
{
    CHECK(boards < 4096u);
    made[boards].key = MEM32(arg(1)); made[boards++].board = MEM32(arg(1) + 4u);
    leave(0, 8);
}
void sub_0032E010(void) { leave(0, 0); }
void sub_000A1390(void)                 /* a board of Xbox Live */
{
    const uint32_t b = g_ecx, a[4] = { arg(0), arg(1), arg(2), arg(3) };
    CHECK(a[1] == 0 && a[0] == a[2] + a[3]);
    leave(b, 16);
    MEM32(b + 4u) = a[1]; MEM32(b + 8u) = a[2]; MEM32(b + 0xCu) = a[3]; MEM32(b + 0x10u) = a[0];
}
static void board_kind(void) { leave(MEM32(g_ecx + 8u), 0); }

void sub_0032E1A0(void) { if (raw) sub_0032E1A0_gen(); else wrapper_0032E1A0(); }
void sub_0009A7A0(void) { if (raw) sub_0009A7A0_gen(); else wrapper_0009A7A0(); }
void sub_0009AA60(void) { if (raw) sub_0009AA60_gen(); else wrapper_0009AA60(); }
void sub_000A2340(void) { if (raw) sub_000A2340_gen(); else wrapper_000A2340(); }

recomp_func_t recomp_lookup(uint32_t va)
{
    switch (va) {
    case 0x0032E1A0u: return sub_0032E1A0;
    case 0x0009AA60u: return sub_0009AA60;
    case 0x0009A4A0u: return sub_0009A4A0;
    case 0x0009AA30u: return sub_0009AA30;
    case 0x00059560u: return sub_00059560;
    case 0x000535B0u: return board_kind;
    case 0x00400010u: return find;
    case 0x00400020u: return player;
    case 0x00400030u: return stream_read;
    case 0x00400040u: return stream_size;
    case 0x00400050u: return signature_size;
    }
    return 0;
}
recomp_func_t recomp_lookup_manual(uint32_t va) { (void)va; return 0; }
recomp_func_t recomp_lookup_kernel(uint32_t va) { (void)va; return 0; }
void recomp_icall_fail_log(uint32_t va) { printf("no function %08X, called before %08X\n", va, MEM32(g_esp)); CHECK(!"indirect call"); }
void recomp_icall_not_code_log(uint32_t va) { printf("no code %08X\n", va); CHECK(!"indirect call"); }

/* ── What the test does ────────────────────────────────────── */

static uint32_t run(void (*fn)(void), uint32_t self, const uint32_t *a, uint32_t n, uint32_t popped)
{
    uint32_t i;
    g_esp = ESP; g_ebx = 0xB1B1B1B1u; g_esi = 0x51515151u; g_edi = 0xD1D1D1D1u; g_ebp = g_seh_ebp = 0x007F1234u;
    for (i = n; i-- > 0; ) PUSH32(g_esp, a[i]);
    PUSH32(g_esp, 0x1111u);
    g_ecx = self;
    fn();
    CHECK(g_esp == ESP - 4u * n + popped);
    CHECK(g_ebx == 0xB1B1B1B1u && g_esi == 0x51515151u && g_edi == 0xD1D1D1D1u);
    return g_eax;
}

static void text(uint32_t at, const char *s) { do MEM16(at) = (uint8_t)*s; while (at += 2u, *s++); }

/* The title forgets its boards: what comes next is read from the files. */
static void forget(void) { boards = 0; heap = HEAP; n_blocks = 0; }

static const char *const title_names[22] = { "FarmersLipShort", "t1", "t2", "t3", "t4", "t5", "Lagunaseca", "Tokyo", "SunsetSpeedWay",
    "RoadAtlanta", "Roaval", "FarmersLip", "Figjam", "t13", "Rio", "Silverstone", "NewYork", "RoadAmerica", "Nurburgring", "TestTrack",
    "TestTrackReverse", "TestOval" };
static const char *const added[16] = { "AsianSpringtime", "LagunasecaTrial", "gt4_canyon", "gt4_swissalps", "gt4_tahitimaze", "gt4_cathedral1",
    "gt4_cathedral2", "gt4_canyon_r", "gt4_swissalps_r", "gt4_tahitimaze_r", "gt4_cathedral1_r", "gt4_cathedral2_r", "gt4_chamonix",
    "gt4_chamonix_r", "gt4_icearena", "gt4_icearena_r" };
static uint32_t row_of[16];            /* 0: not in the list */
static const uint32_t kinds[6] = { 5300u, 5200u, 5100u, 5000u, 5400u, 5500u };

/* The courses, the last of them first; the added ones from row 22 on, `first` at the start, every `step`th. */
static void courses(uint32_t n, uint32_t first, uint32_t step)
{
    uint32_t i, at = RECORDS;
    forget();
    memset(row_of, 0, sizeof row_of);
    memset(guest + RECORDS, 0xFF, 64u * 0xDC4u);
    for (i = n; i-- > 0; at += 0xDC4u) {
        const uint32_t k = (first + i * step) % 16u;
        row_of[k] = 22u + i;
        MEM32(at + 4u) = 22u + i; strcpy((char *)guest + at + 0xA96u, added[k]);
    }
    for (i = 22; i-- > 0; at += 0xDC4u) { MEM32(at + 4u) = i; strcpy((char *)guest + at + 0xA96u, title_names[i]); }
    MEM32(0x590504u) = RECORDS; MEM32(0x59050Cu) = n + 22u;
}

/* A result, as 0xA63C0 hands it over after a race. */
static uint32_t result_of(uint32_t mode, uint32_t row, uint32_t class, uint32_t ms, uint32_t car, const char *name, uint32_t a[9])
{
    const uint32_t object = heap, names = heap + 0x1000u;
    heap += 0x1100u;
    memset(guest + object, 0xCD, 0x1100);
    memset(guest + names, 0, 0x80);
    text(names + 0x20u, name); MEM32(names) = names + 0x20u;
    a[0] = mode; a[1] = names + 0x60u; a[2] = a[3] = names; a[4] = ~ms; a[5] = class; a[6] = car; a[7] = row; a[8] = 0;
    return object;
}
static void lap(uint32_t mode, uint32_t row, uint32_t class, uint32_t ms, uint32_t car, const char *name)
{
    uint32_t a[9];
    const uint32_t object = result_of(mode, row, class, ms, car, name, a);
    CHECK(run(sub_000A2340, object, a, 9, 36) == object);
    CHECK(MEM32(object) == 0x496764u);
    if (!raw && row >= 22u && row < 64u) CHECK(MEM8(object + 0xF40u) == 1);     /* nothing left to do */
}

static uint32_t board(uint32_t base, uint32_t kind, uint32_t row)
{
    const uint32_t a[3] = { base, kind, row };
    return run(sub_0032E1A0, BOARDS, a, 3, 12);
}
/* Entry `place` (from 1) of a board; its time in ms, NONE: there is none. */
static uint32_t shown(uint32_t row, uint32_t class, uint32_t place, uint32_t *car, char name[32])
{
    const uint32_t b = board(LOCAL, kinds[class], row), q = heap, e = heap + 0x80u;
    uint32_t a[2], i, t;
    CHECK(b && MEM32(b + 4u) == LOCAL && MEM32(b + 8u) == kinds[class] && MEM32(b + 0xCu) == row);
    heap += 0x500u;
    memset(guest + q, 0, 0x500);
    MEM32(q) = 1; MEM32(q + 8u) = place;
    a[0] = q; a[1] = e;
    if (place > MEM32(b + 0x20u)) return NONE;
    run(sub_0009A4A0, b, a, 2, 8);
    CHECK(MEM32(e + 4u) == place);
    if (car) *car = MEM32(e + 0x18u);
    t = MEM32(e + 0x1Cu);
    for (i = 0; name && i < 31; i++) if (!(name[i] = t ? (char)MEM16(t + 2u * i) : 0)) break;
    return ~MEM32(e + 0x14u);
}

/* The same after the title has forgotten its boards: what the file holds. */
static uint32_t kept(uint32_t row, uint32_t class, uint32_t place) { forget(); return shown(row, class, place, NULL, NULL); }

/* What our file holds: a score; the rows that are still to be taken over. */
static uint8_t our[0x20000];
static int in_file(uint32_t score)
{
    const uint32_t n = load(named("BestLapsByName"), our, sizeof our);
    uint32_t i;
    for (i = 20; i + 4u <= n; i += 2) if (!memcmp(our + i, &score, 4)) return 1;
    return 0;
}
static uint32_t still_to_come(void)
{
    uint32_t old = NONE;
    if (load(named("BestLapsByName"), our, sizeof our) >= 20u) memcpy(&old, our + 16, 4);
    return old;
}

static const uint32_t files[] = { 105000, 105100, 105200, 105300, 105400, 105500, 106500, 106900 };
enum { FILES = sizeof files / sizeof files[0] };
typedef struct { uint8_t b[FILES][0x3000]; uint32_t n[FILES]; } Folder;
static Folder given, now, other;
static void take(Folder *f)
{
    int i;
    memset(f, 0, sizeof *f);
    for (i = 0; i < FILES; i++) f->n[i] = load(board_file(files[i]), f->b[i], sizeof f->b[i]);
}
static int same(const Folder *a, const Folder *b) { return !memcmp(a, b, sizeof *a); }
static void back(const Folder *f)
{
    int i;
    forget();
    for (i = 0; i < FILES; i++) store(board_file(files[i]), f->b[i], f->n[i]);
    DeleteFileA(named("BestLapsByName")); DeleteFileA(named("BestLapsByName.bad")); DeleteFileA(named("BestLapsByName.new"));
    DeleteFileA(named("BestLapsByName.bad2"));
}
static HANDLE hold(const char *name, DWORD share)
{
    const HANDLE h = CreateFileA(named(name), GENERIC_READ, share, NULL, OPEN_EXISTING, 0, NULL);
    CHECK(h != INVALID_HANDLE_VALUE);
    return h;
}
static int there(const char *name) { return GetFileAttributesA(named(name)) != INVALID_FILE_ATTRIBUTES; }

static void made_up(void)               /* a profile with two to three times for some of the title's courses */
{
    uint32_t i, r, k, e;
    memset(&given, 0, sizeof given);
    for (i = 0; i < FILES; i++) {
        const uint32_t rows = i < 6 ? 27u : i == 6 ? 6u : 1u;
        given.n[i] = 1u + rows * BL_ROW + 20u;
        given.b[i][0] = 3;
        for (r = 0; i < 6 && r < 22; r++)
            for (e = 0; e < (r + i) % 4u; e++) {
                uint8_t *p = given.b[i] + 1u + r * BL_ROW + e * BL_ENTRY;
                const uint32_t score = ~(40000u + 1000u * r + 100u * e + i);
                memcpy(p, &score, 4); p[4] = (uint8_t)(r + 1); p[6] = 'M'; p[8] = 'E';
            }
        for (k = 0; k < 20; k++) given.b[i][given.n[i] - 20u + k] = (uint8_t)(0x80u + k);
    }
}

/* Laps of a course and class: most have one, some more than a board keeps. */
static uint32_t laps_of(uint32_t k, uint32_t class) { return (k * 6u + class) % 13u ? 1u : 12u; }
static uint32_t time_of(uint32_t k, uint32_t class, uint32_t lap_no) { return 60000u + 1000u * k + 100u * class + lap_no; }

int main(int argc, char **argv)
{
    uint32_t k, c, i, car, foreign = 0, b;
    char name[32];

    if (argc < 2) return 2;
    snprintf(folder, sizeof folder, "%s", argv[1]);
    _mkdir(folder);
    guest = (uint8_t *)VirtualAlloc(NULL, GUEST_SIZE, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!guest) return 2;
    g_xbox_mem_offset = (ptrdiff_t)guest;
    MEM32(BOARDS) = BOARDS_VT; MEM8(BOARDS + 0x2E0u) = 1;
    MEM32(BOARDS_VT + 4u) = 0x0032E1A0u; MEM32(BOARDS_VT + 8u) = 0x00400010u;
    MEM32(PLAYERS) = PLAYERS + 0x40u; MEM32(PLAYERS + 0x40u + 0x14u) = 0x00400020u;
    MEM32(STREAM_VT + 4u) = 0x00400040u; MEM32(STREAM_VT + 0x20u) = 0x00400030u; MEM32(SIGN_VT + 8u) = 0x00400050u;
    MEM32(0x495EF0u) = 0x0009AA60u; MEM32(0x495EF4u) = 0x0009A4A0u; MEM32(0x495EFCu) = 0x000535B0u; MEM32(0x495F20u) = 0x0009AA30u;
    MEM32(0xA2B54u) = 0xA290Au; MEM32(0xA2B58u) = 0xA29C2u; MEM32(0xA2B5Cu) = 0xA2A1Bu; MEM32(0xA2B60u) = 0xA2966u;  /* a jump table read from memory */
    text(TEXTS + 0x100u, "Player");

    if (argc > 2) {                     /* the files of a profile: read, never written */
        snprintf(folder, sizeof folder, "%s", argv[2]);
        take(&given);
        snprintf(folder, sizeof folder, "%s", argv[1]);
        for (i = 0; i < 6; i++) CHECK(given.n[i] == BL_TITLE_SIZE);
    } else
        made_up();

    /* 1. The title's courses, with added ones in the list: the same files, byte for byte, as from the title's code alone. */
    for (raw = 1; raw >= 0; raw--) {
        back(&given); courses(16, 0, 1);
        for (i = 0; i < 22; i++) { lap(1, i, i % 6u, 50000u + 10u * i, 100u + i, "ME"); lap(1, i, (i + 1u) % 6u, 90000u - i, 7, "YOU"); }
        for (i = 0; i < 22; i++) CHECK(shown(i, i % 6u, 1, NULL, NULL) <= 50000u + 10u * i);
        take(raw ? &other : &now);
    }
    raw = 0;
    CHECK(same(&other, &now) && !same(&given, &now) && !there("BestLapsByName"));

    /* 2. Without added courses nothing is done, whatever row is asked for. */
    back(&given); courses(0, 0, 1); raw = 1; lap(1, 3, 2, 44444, 9, "ME"); b = boards; take(&other);
    back(&given); courses(0, 0, 1); raw = 0; lap(1, 3, 2, 44444, 9, "ME"); take(&now);
    CHECK(same(&other, &now) && b == boards && !there("BestLapsByName"));
    lap(1, 24, 0, 33333, 9, "ME"); take(&now);      /* row 24 without a course: not the title's all the same, and no time of anyone */
    CHECK(same(&other, &now) && shown(24, 0, 1, NULL, NULL) == NONE);

    /* 3. The title's code alone with added courses: the faults. */
    back(&given); courses(16, 0, 1); raw = 1;
    for (i = 28; i < 38; i++) for (c = 0; c < 6; c++) foreign += shown(i, c, 1, NULL, NULL) != NONE;
    CHECK(foreign > 0);
    lap(1, 30, 0, 61000, 5, "ME"); take(&now); CHECK(same(&given, &now));       /* and no time is kept */
    raw = 0;

    /* 4. Nothing driven yet: nothing is shown but what the title's file held in rows 22 to 26. */
    back(&given); courses(16, 0, 1);
    for (k = 0; k < 16; k++) for (c = 0; c < 6; c++) {
        uint32_t want = NONE;
        static const uint32_t order[6] = { 3, 2, 1, 0, 4, 5 };                  /* class -> place in files[] */
        if (k < 5) { memcpy(&want, given.b[order[c]] + 1u + (22u + k) * BL_ROW, 4); want = want ? ~want : NONE; }
        CHECK(shown(22u + k, c, 1, NULL, NULL) == want);
        if (want != NONE) printf("taken over: %s, class %c, %u:%02u.%03u\n", added[k], "ABCDSR"[c], want / 60000u, want / 1000u % 60u, want % 1000u);
    }
    CHECK(there("BestLapsByName") && !there("BestLapsByName.new"));

    /* 5. Laps on every added course in every class, twelve on some: the ten best are kept, sorted, each at its own course. */
    for (i = 0; i < FILES; i++) if (i < 6) memset(given.b[i] + 1u + 22u * BL_ROW, 0, 5u * BL_ROW);
    back(&given); writes = 0;
    for (i = 0; i < 12; i++) for (k = 0; k < 16; k++) for (c = 0; c < 6; c++) {
        char who[32];
        snprintf(who, sizeof who, "P%u-%u-%u", k, c, (i * 5u) % 12u);
        if (!(k | c)) forget();
        if (i < laps_of(k, c)) lap(1, row_of[k], c, time_of(k, c, (i * 5u) % 12u), 200u + k, who);
    }
    take(&now); CHECK(same(&given, &now) && writes == 0);                       /* the title's files: not written at all */
    for (b = 0; b < 4; b++) {           /* at once, from the file, in two other orders */
        if (b == 1) forget();
        if (b == 2) courses(16, 5, 3);
        if (b == 3) courses(9, 11, 7);
        for (k = 0; k < 16; k++) for (c = 0; c < 6; c++) {
            char who[32];
            if (!row_of[k]) continue;                                             /* not in this list */
            if (heap > GUEST_SIZE - 0x100000u) forget();
            for (i = 0; i < 10 && i < laps_of(k, c); i++) {
                uint32_t ms;
                snprintf(who, sizeof who, "P%u-%u-%u", k, c, i);
                ms = shown(row_of[k], c, i + 1u, &car, name);
                if (ms != time_of(k, c, i) || car != 200u + k || strcmp(name, who)) {
                    failures++; printf("FAIL order %u, course %u, class %u, place %u: %u car %u %s\n", b, k, c, i + 1u, ms, car, name);
                }
            }
            CHECK(shown(row_of[k], c, i + 1u, NULL, NULL) == NONE);
        }
    }
    forget();
    for (i = 31; i < 45; i++) CHECK(shown(i, 0, 1, NULL, NULL) == NONE);        /* rows without a course: empty */

    /* 6. The totals of a class count the title's rows, as before. */
    back(&given); courses(16, 0, 1); raw = 1; lap(1, 2, 0, 44000, 9, "ME"); take(&other);
    back(&given); courses(16, 0, 1); raw = 0; lap(1, 22, 0, 62000, 9, "ME"); shown(22, 0, 1, NULL, NULL); lap(1, 2, 0, 44000, 9, "ME"); take(&now);
    CHECK(same(&other, &now));

    /* 7. Xbox Live and the other kinds of races: the title's own keys. */
    forget();
    CHECK(board(0, 5000, 30) && made[boards - 1].key == 5030u);
    CHECK(board(LOCAL, 5600, 3) && made[boards - 1].key == 105603u);
    lap(4, 30, 0, 1000, 1, "ME"); take(&now); CHECK(same(&other, &now));

    /* 8. Our file is damaged: empty, and the next lap makes a good one. The damaged one stays beside it, the next one too. */
    for (i = 0; i < 2; i++) {
        static uint8_t all[0x10000], kept_one[0x10000];
        const uint32_t n = load(named("BestLapsByName"), all, sizeof all);
        CHECK(n > 400 && n < sizeof all);
        if (n <= 400 || n >= sizeof all) break;
        all[n - 50u] ^= 1;
        store(named("BestLapsByName"), all, n);
        CHECK(kept(22, 0, 1) == NONE && !there(i ? "BestLapsByName.bad2" : "BestLapsByName.bad"));
        lap(1, 37, 5, 71000, 3, "A name that is too long for it"); forget();
        CHECK(shown(37, 5, 1, &car, name) == 71000u && car == 3 && !strcmp(name, "A name that is "));
        CHECK(load(named(i ? "BestLapsByName.bad2" : "BestLapsByName.bad"), kept_one, sizeof kept_one) == n && !memcmp(all, kept_one, n));
        take(&now); CHECK(same(&other, &now));
    }

    /* 9. Times of an older program: taken over once, and then they stay with the course. */
    for (i = 0; i < 5; i++) { uint32_t score = ~(80000u + i); memcpy(given.b[3] + 1u + (22u + i) * BL_ROW, &score, 4); given.b[3][1u + (22u + i) * BL_ROW + 6u] = 'X'; }
    back(&given); courses(16, 0, 1);
    for (i = 0; i < 16; i++) CHECK(shown(22u + i, 0, 1, NULL, name) == (i < 5 ? 80000u + i : NONE) && (i >= 5 || !strcmp(name, "X")));
    lap(1, 23, 0, 79000, 3, "ME");
    courses(16, 4, 1);                  /* another course has row 22 now */
    for (k = 0; k < 16; k++) CHECK(shown(row_of[k], 0, 1, NULL, NULL) == (k == 1 ? 79000u : k < 5 ? 80000u + k : NONE));
    CHECK(shown(row_of[1], 0, 2, NULL, NULL) == 80001u);
    take(&now); CHECK(same(&given, &now));

    /* 10. No saved game with boards: nothing is written, and the time waits until there is one. */
    back(&given); courses(16, 0, 1); profile = 0;
    CHECK(shown(30, 0, 1, NULL, NULL) == NONE); lap(1, 30, 0, 61000, 5, "ME");
    CHECK(!there("BestLapsByName"));
    profile = 1;
    CHECK(kept(30, 0, 1) == 61000u && there("BestLapsByName"));

    /* 11. The file cannot be read when the board is made, but when the next time comes: nothing of it is lost. */
    for (i = 0; i < 2; i++) {
        HANDLE h = INVALID_HANDLE_VALUE;
        back(&given); courses(16, 0, 1);
        for (k = 0; k < 10; k++) lap(1, 30, 0, 61000u + 10u * k, k, "ME");
        forget();
        if (i) profile = 0; else h = hold("BestLapsByName", 0);
        CHECK(shown(30, 0, 1, NULL, NULL) == NONE);
        if (i) profile = 1; else CloseHandle(h);
        lap(1, 30, 0, 61005, 77, "ME");
        CHECK(kept(30, 0, 1) == 61000u && kept(30, 0, 2) == 61005u && kept(30, 0, 10) == 61080u && !there("BestLapsByName.bad"));
    }

    /* 12. It cannot be read, or written, when the time comes: that waits, the file stays, and then it has both. */
    for (i = 0; i < 2; i++) {
        const HANDLE h = hold("BestLapsByName", i ? FILE_SHARE_READ : 0);
        lap(1, 30, 0, 60990u - i, 78, "ME"); lap(1, 31, 2, 50000u - i, 79, "ME");
        CHECK(kept(30, 0, 1) == 60990u - i && kept(31, 2, 1) == 50000u - i && !there("BestLapsByName.bad") && !there("BestLapsByName.new"));
        CloseHandle(h);
        CHECK(kept(22, 0, 1) == (given.b[3][1u + 22u * BL_ROW] ? 80000u : NONE));        /* any board sends them out */
        CHECK(kept(30, 0, 1) == 60990u - i && kept(30, 0, 2 + i) == 61000u && kept(31, 2, 1) == 50000u - i && !there("BestLapsByName.bad"));
    }

    /* 13. Another saved game, and then another list of courses, with the title's boards as they were. */
    back(&given); courses(16, 0, 1);
    strcpy(save_folder, "4567"); back(&given); lap(1, 30, 0, 70000, 2, "B"); lap(1, 30, 0, 70002, 2, "B");
    strcpy(save_folder, "0123"); forget(); lap(1, 30, 0, 65000, 1, "A"); lap(1, 30, 0, 65002, 1, "A");
    strcpy(save_folder, "4567"); lap(1, 30, 0, 70001, 2, "B");
    CHECK(kept(30, 0, 1) == 70000u && kept(30, 0, 2) == 70001u && kept(30, 0, 3) == 70002u && kept(30, 0, 4) == NONE);
    strcpy(save_folder, "0123");
    CHECK(kept(30, 0, 1) == 65000u && kept(30, 0, 2) == 65002u && kept(30, 0, 3) == NONE);
    {
        const uint32_t old = 22u + 8u;
        shown(old, 0, 1, NULL, NULL);
        for (i = 0; i < 38; i++) {      /* the record with this row gets the name of another course */
            char *const course = (char *)guest + RECORDS + i * 0xDC4u;
            if (*(uint32_t *)(course + 4) == old) strcpy(course + 0xA96, added[12]);
            else if (*(uint32_t *)(course + 4) == 22u + 12u) strcpy(course + 0xA96, added[8]);
        }
        lap(1, old, 0, 66000, 3, "C");
        CHECK(kept(old, 0, 1) == 66000u && kept(old, 0, 2) == NONE && kept(34, 0, 1) == 65000u && kept(34, 0, 3) == NONE);
    }

    /* 14. The list of courses is not there yet, or has two with one row: no time of anyone, none kept. */
    back(&given); courses(16, 0, 1); b = MEM32(0x590504u); MEM32(0x590504u) = 0; MEM32(0x59050Cu) = 0;
    CHECK(shown(23, 0, 1, NULL, NULL) == NONE); lap(1, 23, 0, 40000, 5, "ME");
    take(&now); CHECK(same(&given, &now) && !there("BestLapsByName"));
    MEM32(0x590504u) = b; MEM32(0x59050Cu) = 38;
    CHECK(kept(23, 0, 1) == 80001u && there("BestLapsByName"));
    back(&given); courses(16, 0, 1); MEM32(RECORDS + 4u) = 23;  /* the last one has row 23 too */
    CHECK(shown(23, 0, 1, NULL, NULL) == NONE); lap(1, 23, 0, 40000, 5, "ME");
    CHECK(shown(22, 0, 1, NULL, NULL) == 80000u && still_to_come() == 2u);
    take(&now); CHECK(same(&given, &now));
    courses(16, 0, 1); CHECK(shown(23, 0, 1, NULL, NULL) == 80001u && still_to_come() == 0);

    /* Two courses with one name: what the older program wrote for one of them is not given to either. */
    back(&given); courses(16, 0, 1);
    for (i = 0; i < 38; i++)
        if (MEM32(RECORDS + i * 0xDC4u + 4u) == 23u) strcpy((char *)guest + RECORDS + i * 0xDC4u + 0xA96u, added[0]);
    CHECK(shown(22, 0, 1, NULL, NULL) == NONE && shown(24, 0, 1, NULL, NULL) == 80002u && still_to_come() == 3u);
    courses(16, 0, 1); CHECK(shown(22, 0, 1, NULL, NULL) == 80000u && shown(23, 0, 1, NULL, NULL) == 80001u && still_to_come() == 0);

    /* 15. Times of an older program that cannot be read, or have no course today: our file is made all the same and has
     * the new times, and says which rows are still to come. They come when they can, once, and to the right course. */
    for (i = 0; i < 4; i++) {
        HANDLE h = INVALID_HANDLE_VALUE;
        uint8_t spoiled[BL_TITLE_SIZE];
        uint32_t left;
        back(&given); courses(i == 2 ? 3 : 16, 0, 1);
        if (i == 0) h = hold("Leaderboard105300", 0);           /* in use */
        if (i == 1) { refused_file = 105300; DeleteFileA(board_file(105400)); }     /* the title refuses its signature; there is none */
        if (i == 3) { memcpy(spoiled, given.b[3], BL_TITLE_SIZE); store(board_file(105300), spoiled, BL_TITLE_SIZE - 1u); }
        for (b = 0; b < 3; b++) {                               /* each time as at a new start */
            CHECK(kept(22, 0, 1) == (i == 2 ? 80000u : NONE) && there("BestLapsByName"));
            lap(1, 24, 0, 79000u + b, 5, "ME"); lap(1, 22, 3, 70000u + b, 6, "ME");
            CHECK(in_file(~(79000u + b)) && in_file(~(70000u + b)));
            left = still_to_come();
            CHECK(left == (i == 2 ? 0x18u : 0x1Fu));            /* class A: rows 25 and 26, or all five */
        }
        if (i == 0) CloseHandle(h);
        refused_file = 0;
        if (i == 2) courses(16, 0, 1);
        if (i == 3) store(board_file(105300), spoiled, BL_TITLE_SIZE);
        for (k = 0; k < 5; k++) CHECK(kept(22u + k, 0, 1) == (k == 2 ? 79000u : 80000u + k));
        CHECK(kept(24, 0, 3) == 79002u && kept(24, 0, 4) == 80002u && kept(24, 0, 5) == NONE && kept(22, 0, 2) == NONE);
        CHECK(kept(22, 3, 3) == 70002u && still_to_come() == 0);
        courses(16, 4, 1);                                      /* and with another order they are not read again */
        for (k = 0; k < 5; k++) CHECK(shown(row_of[k], 0, 1, NULL, NULL) == (k == 2 ? 79000u : 80000u + k));
        CHECK(shown(row_of[4], 0, 2, NULL, NULL) == NONE && shown(row_of[5], 0, 1, NULL, NULL) == NONE);
    }

    /* 16. A result comes in while another one is worked on: each at its own course. */
    for (i = 0; i < 2; i++) {
        back(&given); courses(16, 0, 1);
        again = i ? 5u : 31u; lap(1, 30, 1, 58000, 43, "ONE"); CHECK(!again);
        CHECK(kept(30, 1, 1) == 58000u && kept(30, 1, 2) == NONE && kept(31, 1, 1) == (i ? NONE : 59000u));
        if (i) { const uint32_t ms = kept(5, 1, 1); CHECK(ms && ms <= 59000u); }
    }

    /* 17. No memory, at every place where the title or we ask for it. */
    {
        uint32_t no_board = 0;
        back(&given); courses(16, 0, 1);
        for (k = 0; k < 10; k++) lap(1, 30, 0, 61000u + 10u * k, k, "ME");
        forget(); refuse_size = 0x380u;                         /* none for the head of a list */
        k = n_blocks;
        CHECK(board(LOCAL, 5000, 30) == 0 && n_blocks == k);
        lap(1, 30, 0, 60000, 9, "ME");
        refuse_size = 0;
        CHECK(kept(30, 0, 1) == 60000u && kept(30, 0, 2) == 61000u && kept(30, 0, 10) == 61080u);
        for (i = 1; i < 40; i++) {
            forget(); refuse = i;
            b = board(LOCAL, 5000, 30);
            no_board += !b;
            if (b) CHECK(MEM32(b + 0x1Cu) && MEM32(b + 0x20u) <= 10u);
            refuse = 0;
        }
        CHECK(no_board == 2);                                   /* the board itself, its head */
        forget(); CHECK(board(LOCAL, 5000, 30)); refuse_size = 0x380u; lap(1, 30, 0, 59999, 9, "ME"); refuse_size = 0;
        CHECK(kept(30, 0, 1) == 59999u && kept(30, 0, 2) == 60000u && kept(30, 0, 3) == 61000u);
    }

    /* 18. However many times come in, a board has its list and the texts of ten, and the title can give all of it back. */
    {
        const uint32_t result = ESP + 0x1000u, one = 1;
        uint32_t before = 0;
        back(&given); courses(16, 0, 1);
        b = board(LOCAL, 5300, 24);
        memset(guest + result, 0, 0x400);
        text(result + 0x300u, "ME"); MEM32(result + 0x208u) = result + 0x300u;
        for (k = 0; k < 40; k++) {
            MEM32(result + 0x18u) = ~(62000u - k); MEM32(result + 0x20u) = k;
            run(sub_0009AA60, b, &result, 1, 4);
            if (k == 12) before = n_blocks;
        }
        CHECK(n_blocks == before && MEM32(b + 0x20u) == 10u && MEM32(b + 0xCu) == 24u);
        run(sub_0009AA30, b, &one, 1, 4);
        for (k = 0; k < n_blocks; k++) printf("not given back: %u bytes\n", blocks[k].size);
        CHECK(n_blocks == 0);
        CHECK(kept(24, 0, 1) == 61961u && kept(24, 0, 10) == 61970u);
    }

    printf("best laps with the title's functions: %s\n", failures ? "FAILED" : "ok");
    return failures != 0;
}
