/* Test of the bits of the unlocked cars with the title's own lifted functions
 * (gen_bits_test.py): the loops over the database, 0x79010 (career) and
 * 0x784D0 (new profile, arcade), and the rewards, 0x7AD40, with the wrappers of
 * recomp_manual.c. The database, the profile and the rewards are made up.
 *
 *     car_bits_test        a profile is, byte for byte, what the title writes
 *                          for a database and rewards that fit its bits
 *     car_bits_test raw    without the wrappers: the test has to see the title
 *                          write outside the bits
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "recomp_types.h"
#include "car_list.h"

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

/* The wrappers of recomp_manual.c, renamed by gen_bits_test.py. */
void wrapper_0016B0E0(void);
void wrapper_00058040(void);
void sub_0016B0E0_gen(void);
void sub_00058040_gen(void);
void sub_00079010(void);
void sub_000784D0(void);
void sub_0007AD40(void);

#define GUEST_SIZE 0x01000000u
#define DB         0x005BD608u      /* -> handle; handle +4 rows begin, +8 rows end (0xB0 a row: +0 ordinal, +4 model id) */
#define MODELS     0x005BD614u      /* -> rows of 0x68: +0 id, +0x5D + region: flags */
#define HANDLE     0x00700000u
#define ROWS       0x00710000u
#define MROWS      0x00780000u
#define PROFILE    0x00900000u
#define PROFILE_SIZE 0x1000u
#define ESP        0x00E00000u

static uint8_t *guest;
static int failures, raw;
static uint32_t g_this = PROFILE;
#define CHECK(c) do { if (!(c)) { failures++; printf("FAIL line %d: %s\n", __LINE__, #c); } } while (0)

static uint32_t arg(int n) { return MEM32(g_esp + 4u + 4u * (uint32_t)n); }
static void leave(uint32_t result, uint32_t popped)
{
    memset(guest + g_esp - 0x200, 0xEE, 0x200);
    g_eax = result; g_ecx = g_edx = 0xEEEEEEEEu; g_esp += 4u + popped;
}
void sub_00079CD0(void) { leave(0, 4); }
void sub_00079CA0(void) { leave(0, 0); }
void sub_0007B150(void) { leave(0, 8); }
void sub_00079B70(void) { leave(0, 0); }
void sub_00043330(void) { leave(0, 0); }
void sub_000570F0(void) { leave(0x12345678u, 0); }
void sub_0016C030(void) { leave(arg(0), 4); }                /* model id -> index: the same number here */

void sub_0016B0E0(void) { if (raw) sub_0016B0E0_gen(); else wrapper_0016B0E0(); }
void sub_00058040(void) { if (raw) sub_00058040_gen(); else wrapper_00058040(); }

/* What 0x7AD40 calls besides: the profile, money, a discount, the list of the reward screen. */
static uint32_t shown[64], shows, paid;
void sub_00077AC0(void) { leave(PROFILE, 0); }
void sub_000777F0(void) { leave(0, 0); }
void sub_00078D70(void) { paid += arg(0); leave(0, 4); }
void sub_00078940(void) { paid += arg(0); leave(0, 8); }
void sub_00077FD0(void) { paid += 1000u * arg(0); leave(0, 4); }
void sub_0018C280(void) { if (shows < 64u) shown[shows++] = MEM32(arg(0)); leave(0, 4); }

recomp_func_t recomp_lookup(uint32_t va) { (void)va; return 0; }
recomp_func_t recomp_lookup_manual(uint32_t va) { (void)va; return 0; }
recomp_func_t recomp_lookup_kernel(uint32_t va) { (void)va; return 0; }
void recomp_icall_fail_log(uint32_t va) { (void)va; CHECK(!"indirect call"); }
void recomp_icall_not_code_log(uint32_t va) { (void)va; CHECK(!"indirect call"); }
void xbox_GuestCpuPreempt(uint32_t va) { (void)va; }

static uint32_t ordinal_of(uint32_t i, uint32_t n)
{
    if (i + 3u >= n) {                                         /* the last three: edge values */
        static const uint32_t edge[3] = { 255u, 256u, 4095u };
        return edge[i + 3u - n];
    }
    return i < 231u ? i + i / 20u + 1u : 257u + i - 231u;
}
static void given(uint32_t n, int clamped)
{
    uint32_t i;
    memset(guest, 0, GUEST_SIZE);
    MEM32(DB) = HANDLE; MEM32(HANDLE + 4u) = ROWS; MEM32(HANDLE + 8u) = ROWS + n * 0xB0u; MEM32(MODELS) = MROWS;
    for (i = 0; i < n; i++) {
        uint32_t o = ordinal_of(i, n), r;
        MEM32(ROWS + i * 0xB0u) = clamped && o >= 256u ? 255u : o;
        MEM32(ROWS + i * 0xB0u + 4u) = i;
        MEM32(MROWS + i * 0x68u) = i;
        for (r = 0; r < 4; r++)                                /* region flags: a fixed pattern, both values */
            MEM8(MROWS + i * 0x68u + 0x5Du + r) = (uint8_t)(((i * 7u + r * 3u) % 5u) < 3u);
    }
    for (i = 0; i < PROFILE_SIZE; i += 4)
        MEM32(PROFILE + i) = 0xA5000000u + i;
    MEM32(PROFILE + 0x35Cu) = 0;                               /* no object behind +0x35C */
}
static void run(void (*fn)(void), const uint32_t *a, uint32_t n, uint32_t popped, uint8_t *image)
{
    uint32_t i;
    g_esp = ESP; g_ebx = 0xB1B1B1B1u; g_esi = 0x51515151u; g_edi = 0xD1D1D1D1u; g_ebp = g_seh_ebp = 0x00E12340u;
    for (i = n; i-- > 0; )
        PUSH32(g_esp, a[i]);
    PUSH32(g_esp, 0x00001111u);
    g_ecx = g_this;
    fn();
    CHECK(g_esp == ESP - 4u * n + popped);
    CHECK(g_ebx == 0xB1B1B1B1u && g_esi == 0x51515151u && g_edi == 0xD1D1D1D1u && g_ebp == 0x00E12340u);
    memcpy(image, guest + PROFILE - 0x100u, PROFILE_SIZE + 0x200u);
}
static void compare(const char *what, uint32_t n, void (*fn)(void), const uint32_t *a, uint32_t na, uint32_t popped, uint32_t bits)
{
    static uint8_t got[PROFILE_SIZE + 0x200u], want[PROFILE_SIZE + 0x200u];
    uint32_t i, differ = 0, first = 0, outside = 0;
    const int keep = raw;
    given(n, 1); raw = 1; run(fn, a, na, popped, want); raw = keep;      /* reference: clamped ordinals, title's code alone */
    given(n, 0); run(fn, a, na, popped, got);
    for (i = 0; i < sizeof got; i++)
        if (got[i] != want[i]) {
            if (!differ++) first = i;
            if (i < 0x100u + bits || i >= 0x100u + bits + 32u) outside++;
        }
    printf("%-34s %4u cars: %u bytes differ from the clamped reference (first at profile%+d), %u outside the 32 bytes\n",
           what, n, differ, (int)first - 0x100, outside);
    if (raw) CHECK(outside > 0 || n < 300u); else CHECK(differ == 0);
}

/* A reward of each kind for each ordinal, in every region. The reference has
 * no bit to set where the profile has none, and shows the same cars. */
#define STREAM     0x00A00000u      /* +4 records, +0xC there are some */
#define RECORDS    0x00A00100u
static uint32_t records(const uint32_t *ordinals, uint32_t n, int fitting)
{
    uint32_t i, kind, at = RECORDS;
    for (i = 0; i < n; i++)
        for (kind = 1; kind <= 10u; kind++) {
            uint32_t k = kind;
            if (fitting && ordinals[i] >= CAR_BITS)
                k = kind >= 4u && kind <= 7u ? 1u : kind == 9u ? 3u : kind;
            MEM16(at) = (uint16_t)k;
            MEM8(at + 2u) = (uint8_t)ordinals[i];               /* unaligned from the second record on */
            MEM8(at + 3u) = (uint8_t)(ordinals[i] >> 8);
            MEM16(at + 4u) = 0;
            at += 6u;
        }
    MEM16(at) = 0;
    return at + 2u;
}
static void rewards(const char *what, const uint32_t *ordinals, uint32_t n, int with_list, int overflows)
{
    static uint8_t got[PROFILE_SIZE + 0x200u], want[PROFILE_SIZE + 0x200u], stream[0x1000];
    const uint32_t a[1] = { with_list ? 0x00B00000u : 0u };
    const int keep = raw;
    uint32_t region, i, differ, outside, end, list[64], listed, money;
    for (region = 0; region < 4u; region++) {
        given(1, 0);
        MEM32(PROFILE + 0x458u) = 0;                            /* the arcade series: kind 10 raises it */
        MEM16(PROFILE + 0x368u) = (uint16_t)region;
        MEM32(STREAM + 4u) = RECORDS; MEM32(STREAM + 0xCu) = 1;
        records(ordinals, n, 1);
        raw = 1; shows = paid = 0;
        g_this = STREAM; run(sub_0007AD40, a, 1, 4, want);
        raw = keep; listed = shows; money = paid; memcpy(list, shown, sizeof list);

        given(1, 0);
        MEM32(PROFILE + 0x458u) = 0;
        MEM16(PROFILE + 0x368u) = (uint16_t)region;
        MEM32(STREAM + 4u) = RECORDS; MEM32(STREAM + 0xCu) = 1;
        end = records(ordinals, n, 0) - RECORDS;
        memcpy(stream, guest + RECORDS, end);
        shows = paid = 0;
        g_this = STREAM; run(sub_0007AD40, a, 1, 4, got);
        CHECK(!memcmp(stream, guest + RECORDS, end));           /* the data of the event are as before */
        CHECK(shows == listed && paid == money && !memcmp(list, shown, listed * 4u));
        CHECK(listed == (with_list ? 2u * n : 0u));
        for (i = differ = outside = 0; i < sizeof got; i++)
            if (got[i] != want[i]) {
                const uint32_t at = i - 0x100u;
                differ++;
                outside += !((at >= 0x36Cu && at < 0x38Cu) || (at >= 0x438u && at < 0x458u));
            }
        printf("0x7AD40 rewards, %-22s region %u: %u bytes differ, %u outside the bits\n", what, region, differ, outside);
        if (raw && overflows) CHECK(outside > 0); else CHECK(differ == 0);
    }
    g_this = PROFILE;
}

int main(int argc, char **argv)
{
    static const uint32_t shipped[] = { 0u, 1u, 198u, 242u, 249u, 250u, 255u };
    static const uint32_t added[] = { 5u, 256u, 300u, 1118u, 4095u, 7u };
    static const uint32_t career[2] = { 2u, 1u }, arcade[1] = { 0u };
    static const uint32_t counts[] = { 231u, 234u, 300u, 1100u };
    uint32_t i;
    raw = argc > 1 && !strcmp(argv[1], "raw");
    guest = calloc(1, GUEST_SIZE);
    if (!guest) return 2;
    g_xbox_mem_offset = (ptrdiff_t)guest;
    for (i = 0; i < 4; i++) {
        compare("0x79010 (region 2, with the loop)", counts[i], sub_00079010, career, 2, 8, 0x36Cu);
        compare("0x784D0 (new profile)", counts[i], sub_000784D0, arcade, 1, 4, 0x438u);
    }
    rewards("cars that fit", shipped, 7, 1, 0);
    rewards("cars that fit, no list", shipped, 7, 0, 0);
    rewards("ordinals above 255", added, 6, 1, 1);
    printf("%s: %d failure(s)\n", raw ? "raw" : "wrapper", failures);
    return failures != 0;
}
