/*
 * course_tyres.h - tyres for loose ground while a course is loaded (course_tyres.c).
 *
 * The title has no dirt or snow tyres and no course that is not asphalt. A
 * course that was added may carry a file tyres.txt beside its model
 * (D:\media\tracks\<folder>\tyres.txt) with one word: dirt, snow or ice. While
 * that course is loaded, every car, the player's and the computer's, has the
 * tyres for it. No such file: nothing is changed.
 *
 * The grip of a tyre is the product of its car's own numbers and the
 * FrictionScale of the surface under it (0xE32E0), so the factor of the tyre
 * goes into the surface table: the order between the cars stays, no code of the
 * physics changes, lifted or native, and a tick costs nothing more. No car and
 * no profile is touched. Courses without the file run on the title's bits.
 *
 * The computer's cars take the speed they try from a file of the course, which
 * is made with the grip that these tyres give (trackmake.py --tyres).
 */
#ifndef FORZA_COURSE_TYRES_H
#define FORZA_COURSE_TYRES_H

#include <stdint.h>
#include <string.h>

enum { COURSE_TYRES_NONE, COURSE_TYRES_DIRT, COURSE_TYRES_SNOW, COURSE_TYRES_ICE };

/* The surface table: one record for each kind of ground. */
#define CT_SURFACES        28u
#define CT_SURFACE_SIZE    0xA4u
#define CT_FRICTION_SCALE  0x44u    /* float */
#define CT_OFF_ROADNESS    0x4Cu    /* float, 0 on hard ground */
#define CT_DIRT            1u
#define CT_SNOW            25u      /* "SlowGrass": what snow and ice are made of; no course of the title has it */

/* From 0.95 on the title takes ground for its road: racing line, loss of grip
 * in a slide (0xE5CA0, 0xDFEB0). Loose ground stays below. */
#define CT_ROAD_FROM       0.95f

/* Factors on the title's tyres, from the tables of Gran Turismo 4, which fits
 * such tyres to every car by itself: grip at the slip where a road tyre grips
 * best, over that of the same car's road tyre on asphalt: dirt tyre on dirt
 * 0.95, snow tyre on snow or ice 0.83; on asphalt 1.00 and 0.81. Dirt has 0.80
 * in the title, for its road tyres; the rest is the tyre. Ice and snow are one
 * kind of ground with one tyre there. */
#define CT_LOOSE           1.18f
#define CT_SNOW_ON_HARD    0.81f

/* The colour of the dust behind a wheel, two kinds of it, times the light. */
#define CT_DUST_KINDS      2u
#define CT_DUST_TITLE      0x00FFEDC0u
#define CT_DUST_WHITE      0x00FFFFFFu

/* What was there before. */
typedef struct {
    int kind;                       /* COURSE_TYRES_NONE: nothing is changed */
    uint32_t friction[CT_SURFACES]; /* the bits */
    uint32_t dust[CT_DUST_KINDS];
} CourseTyres;

/* The word at the start of the file, n bytes. */
static __inline int course_tyres_word(const char *text, size_t n)
{
    static const char *const word[] = { "", "dirt", "snow", "ice" };
    size_t length = 0;
    int i;
    while (length < n && text[length] >= 'a' && text[length] <= 'z')
        length++;
    if (length < n && text[length] != ' ' && text[length] != '\t' && text[length] != '\r' && text[length] != '\n')
        return COURSE_TYRES_NONE;
    for (i = COURSE_TYRES_DIRT; i <= COURSE_TYRES_ICE; i++)
        if (length == strlen(word[i]) && !memcmp(text, word[i], length))
            return i;
    return COURSE_TYRES_NONE;
}

/* The title's own numbers again. table: the first record; dust: a colour of each kind. */
static __inline void course_tyres_off(CourseTyres *s, uint8_t *table, uint32_t *const *dust)
{
    unsigned i;
    if (s->kind == COURSE_TYRES_NONE)
        return;
    for (i = 0; i < CT_SURFACES; i++)
        memcpy(table + i * CT_SURFACE_SIZE + CT_FRICTION_SCALE, &s->friction[i], 4);
    for (i = 0; i < CT_DUST_KINDS; i++)
        *dust[i] = s->dust[i];
    s->kind = COURSE_TYRES_NONE;
}

static __inline void course_tyres_on(CourseTyres *s, int kind, uint8_t *table, uint32_t *const *dust)
{
    const int snow = kind == COURSE_TYRES_SNOW || kind == COURSE_TYRES_ICE;
    const unsigned loose = snow ? CT_SNOW : CT_DIRT;
    unsigned i;
    course_tyres_off(s, table, dust);
    if (kind == COURSE_TYRES_NONE)
        return;
    for (i = 0; i < CT_DUST_KINDS; i++) {
        s->dust[i] = *dust[i];
        if (snow && *dust[i] == CT_DUST_TITLE)
            *dust[i] = CT_DUST_WHITE;
    }
    for (i = 0; i < CT_SURFACES; i++) {
        uint8_t *const record = table + i * CT_SURFACE_SIZE;
        float scale, off_road;
        memcpy(&s->friction[i], record + CT_FRICTION_SCALE, 4);
        memcpy(&scale, record + CT_FRICTION_SCALE, 4);
        memcpy(&off_road, record + CT_OFF_ROADNESS, 4);
        if (i == loose && scale < CT_ROAD_FROM) {
            scale *= CT_LOOSE;
            if (!(scale < CT_ROAD_FROM))
                scale = 0.949f;
        } else if (snow && off_road == 0.0f) {
            scale *= CT_SNOW_ON_HARD;
        } else {
            continue;
        }
        memcpy(record + CT_FRICTION_SCALE, &scale, 4);
    }
    s->kind = kind;
}

/* recomp_manual.c, with the registers and stack of the title's function:
 * before a course is loaded (0x82260, 0x82940: the course is the argument), and
 * after one has been unloaded (0x82710). */
void course_tyres_load(uint32_t course);
void course_tyres_unload(void);

#endif
