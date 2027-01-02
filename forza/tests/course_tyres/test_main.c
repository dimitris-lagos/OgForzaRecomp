/* Test of course_tyres.c: which courses get which grip, that every other course
 * runs on untouched memory, and that everything is as before afterwards.
 *
 *     course_tyres_test [off]      exit 0: all passed. "off" expects FZ_COURSE_TYRES=0 */
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "recomp_types.h"
#include "kernel.h"
#include "course_tyres.h"

ptrdiff_t g_xbox_mem_offset;

static int failed;
#define CHECK(x) do { if (!(x)) { failed++; printf("line %d: %s\n", __LINE__, #x); } } while (0)

#define MEMORY    0x600000u
#define TABLE     0x520D48u
#define DUST      0x569824u
#define COURSE    0x300000u
#define FOLDER    (COURSE + 0xA96u)

/* the runtime's side: D:\media\tracks\<folder>\tyres.txt is <folder>.txt here */
BOOL xbox_translate_path(const char *xbox_path, xbox_host_char *host, DWORD size)
{
    static const char before[] = "D:\\media\\tracks\\", after[] = "\\tyres.txt";
    const size_t n = strlen(xbox_path), a = sizeof before - 1, b = sizeof after - 1;
    CHECK(n > a + b && !memcmp(xbox_path, before, a) && !strcmp(xbox_path + n - b, after));
    _snwprintf(host, size, L"%.*hs.txt", (int)(n - a - b), xbox_path + a);
    return TRUE;
}

static void file(const char *name, const char *text)
{
    FILE *f = fopen(name, "wb");
    if (!f) { printf("cannot write %s\n", name); exit(2); }
    fputs(text, f);
    fclose(f);
}

static uint8_t *memory, *before;
static float scale(unsigned surface) { return MEMF(TABLE + surface * 0xA4u + 0x44u); }
static int untouched(void) { return !memcmp(memory, before, MEMORY); }
static void load(const char *folder)
{
    memset(memory + FOLDER, 0, 64);
    memcpy(memory + FOLDER, folder, strlen(folder));
    memset(before + FOLDER, 0, 64);
    memcpy(before + FOLDER, folder, strlen(folder));
    course_tyres_load(COURSE);
}

/* how many bytes differ, outside FrictionScale and the two colours */
static unsigned elsewhere(void)
{
    unsigned i, n = 0;
    for (i = 0; i < MEMORY; i++)
        if (memory[i] != before[i]) {
            const unsigned t = i - TABLE;
            n += !(t < 28u * 0xA4u && t % 0xA4u >= 0x44u && t % 0xA4u < 0x48u) && !(i >= DUST && i < DUST + 4) && !(i >= DUST + 24 && i < DUST + 28);
        }
    return n;
}

int main(int argc, char **argv)
{
    const int off = argc > 1 && !strcmp(argv[1], "off");
    unsigned i;
    memory = malloc(MEMORY);
    before = malloc(MEMORY);
    if (!memory || !before)
        return 2;
    g_xbox_mem_offset = (ptrdiff_t)memory;
    for (i = 0; i < MEMORY; i++)
        memory[i] = (uint8_t)(i * 2654435761u >> 24);
    for (i = 0; i < 28; i++) {                                  /* hard ground but for 1 and 20 to 25 */
        MEMF(TABLE + i * 0xA4u + 0x44u) = i == 1 ? 0.8f : i == 25 ? 0.7f : i == 10 ? 0.95f : 1.0f;
        MEMF(TABLE + i * 0xA4u + 0x4Cu) = i == 1 || (i >= 20 && i <= 25) ? 1.0f : 0.0f;
    }
    MEM32(DUST) = MEM32(DUST + 24) = 0x00FFEDC0u;
    memcpy(before, memory, MEMORY);

    file("dirt_course.txt", "dirt\r\nmade by the converter\r\n");
    file("snow-course.txt", "snow");
    file("ice_course.txt", "ice \n");
    file("wrong_course.txt", "dirty\n");
    file("capital_course.txt", "Dirt\n");
    file("empty_course.txt", "");

    /* a course of the title, and files that say nothing: not one byte */
    load("Silverstone");        CHECK(untouched());
    load("wrong_course");       CHECK(untouched());
    load("capital_course");     CHECK(untouched());
    load("empty_course");       CHECK(untouched());
    load("");                   CHECK(untouched());
    load("..\\dirt_course");    CHECK(untouched());
    load("a_name_of_a_folder_that_has_no_end_within_the_sixty_four_bytes_x"); CHECK(untouched());
    course_tyres_unload();      CHECK(untouched());

    load("dirt_course");
    if (off) {
        CHECK(untouched());
        load("ice_course");     CHECK(untouched());
    } else {
        CHECK(scale(1) == 0.8f * 1.18f && scale(1) > 0.94f && scale(1) < 0.95f);
        CHECK(scale(0) == 1.0f && scale(20) == 1.0f && scale(25) == 0.7f && scale(10) == 0.95f);
        CHECK(MEM32(DUST) == 0x00FFEDC0u && MEM32(DUST + 24) == 0x00FFEDC0u && !elsewhere());
        load("dirt_course");                                    /* twice is once */
        CHECK(scale(1) == 0.8f * 1.18f);

        load("snow-course");                                    /* from one straight to the other */
        CHECK(scale(1) == 0.8f && scale(25) == 0.7f * 1.18f && scale(0) == 0.81f && scale(20) == 1.0f);
        CHECK(MEM32(DUST) == 0x00FFFFFFu && MEM32(DUST + 24) == 0x00FFFFFFu && !elsewhere());
        course_tyres_unload();  CHECK(untouched());
        load("ice_course");
        CHECK(scale(25) == 0.7f * 1.18f && scale(0) == 0.81f && MEM32(DUST) == 0x00FFFFFFu);
        load("Silverstone");    CHECK(untouched());             /* without an unload in between */

        MEMF(TABLE + 0xA4u + 0x44u) = 0.9f;                     /* loose ground never becomes the title's road */
        load("dirt_course");    CHECK(scale(1) < 0.95f && scale(1) > 0.9f);
        course_tyres_unload();  CHECK(scale(1) == 0.9f);
    }
    printf(failed ? "%d checks failed\n" : "all passed\n", failed);
    return failed != 0;
}
