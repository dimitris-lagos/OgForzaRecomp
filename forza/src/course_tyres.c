/*
 * course_tyres.c - reads tyres.txt of a course and puts its tyres on
 * (course_tyres.h says what and why).
 *
 * FZ_COURSE_TYRES: 0 = never, the title's tyres on every ground; unset or 1 = on.
 *
 * Ghosts and replays are recorded input: the title drives the car again. One
 * that was recorded with other tyres leaves its line, so those of such a course
 * from before its tyres.txt are of no use any more, and the other way round.
 *
 * The addresses are those of the v1.0 executable.
 */
#include <windows.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "recomp_types.h"
#include "recomp_manual_memory.h"
#include "kernel.h"
#include "course_tyres.h"

#define SURFACE_TABLE   0x00520D48u
#define DUST_COLOUR     0x00569824u     /* of the first kind; */
#define DUST_SIZE       24u             /* the next one is so far on */
#define COURSE_FOLDER   0xA96u          /* in the record of a course: its folder's name */
#define FOLDER_MOST     64u

static CourseTyres worn;

static void course_tyres_wear(int kind)
{
    uint32_t *const dust[CT_DUST_KINDS] = { (uint32_t *)XBOX_PTR(DUST_COLOUR), (uint32_t *)XBOX_PTR(DUST_COLOUR + DUST_SIZE) };
    course_tyres_on(&worn, kind, (uint8_t *)XBOX_PTR(SURFACE_TABLE), dust);
}

static int course_tyres_read(const char *folder)
{
    char path[FOLDER_MOST + 40], text[64];
    wchar_t host[MAX_PATH];
    FILE *f;
    size_t n;
    snprintf(path, sizeof path, "D:\\media\\tracks\\%s\\tyres.txt", folder);
    if (!xbox_translate_path(path, host, MAX_PATH) || !(f = _wfopen(host, L"rb")))
        return COURSE_TYRES_NONE;
    n = fread(text, 1, sizeof text, f);
    fclose(f);
    if (course_tyres_word(text, n) == COURSE_TYRES_NONE)
        fprintf(stderr, "[TYRES] %s: tyres.txt does not start with dirt, snow or ice; the cars keep their own tyres\n", folder);
    return course_tyres_word(text, n);
}

void course_tyres_load(uint32_t course)
{
    static const char *const name[] = { "", "dirt", "snow", "snow" };   /* GT4 has no tyre for ice alone */
    const char *const set = getenv("FZ_COURSE_TYRES");
    char folder[FOLDER_MOST];
    unsigned n;
    int kind = COURSE_TYRES_NONE;
    for (n = 0; n < FOLDER_MOST - 1u; n++) {
        const char c = (char)MEM8(course + COURSE_FOLDER + n);
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-'))
            break;
        folder[n] = c;
    }
    folder[n] = 0;
    if (n && !MEM8(course + COURSE_FOLDER + n) && !(set && *set == '0'))
        kind = course_tyres_read(folder);
    course_tyres_wear(kind);
    if (worn.kind != COURSE_TYRES_NONE) {
        const uint32_t loose = SURFACE_TABLE + CT_FRICTION_SCALE + CT_SURFACE_SIZE * (kind == COURSE_TYRES_DIRT ? CT_DIRT : CT_SNOW);
        const uint32_t hard = SURFACE_TABLE + CT_FRICTION_SCALE;
        float was_loose, was_hard;
        memcpy(&was_loose, &worn.friction[kind == COURSE_TYRES_DIRT ? CT_DIRT : CT_SNOW], 4);
        memcpy(&was_hard, &worn.friction[0], 4);
        fprintf(stderr, "[TYRES] %s: %s tyres on every car; grip of the %s %.3f -> %.3f, of asphalt %.3f -> %.3f%s\n", folder, name[kind],
                kind == COURSE_TYRES_DIRT ? "dirt" : kind == COURSE_TYRES_SNOW ? "snow" : "ice", was_loose, MEMF(loose), was_hard, MEMF(hard),
                MEM32(DUST_COLOUR) == CT_DUST_WHITE ? "; white dust" : "");
    }
}

void course_tyres_unload(void)
{
    if (worn.kind == COURSE_TYRES_NONE)
        return;
    course_tyres_wear(COURSE_TYRES_NONE);
    fprintf(stderr, "[TYRES] the course is gone: the cars' own tyres again\n");
}
