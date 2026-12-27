/*
 * car_list.h - more than 300 cars (car_list.c).
 *
 * One function per wrapper of recomp_manual.c, called at the entry of the
 * title's function with its registers and stack.
 *
 * int functions:  void sub_X(void) { if (!car_list_x()) sub_X_gen(); }
 *     0: the title's function is to run; registers and stack are as they were
 *        at the entry (car_list_entry_known and car_list_names change what the
 *        title's function will read, never a register).
 *     1: handled; esp is past the return address and the arguments, eax is
 *        the result, ecx and edx are lost as in any call.
 *
 * With 300 cars or fewer, and no sheet after CarIcons5.xpr, all of them leave
 * everything to the title.
 *
 * Return addresses tell the callers apart. cmake/check_lift.cmake holds the
 * same ones: the game does not build from a lift that has not all of them.
 */
#ifndef FORZA_CAR_LIST_H
#define FORZA_CAR_LIST_H

#include <stdint.h>

#include "recomp_types.h"

/* The list */
int  car_list_root(void);          /* 0x27A960: the loader has parsed carlist.xml */
void car_list_loaded(void);        /* 0x44340, after the title's function */
int  car_list_by_ordinal(void);    /* 0x52A00 */
int  car_list_by_name(void);       /* 0x1F2B10 */
int  car_list_entry_known(void);   /* 0x56A40, 0x56B40: they hold a copy of 0x52A00 */
int  car_list_names(void);         /* 0x21EBF0: the car viewer passes a wrong entry */

/* A profile that was played with more cars than this game folder has. The title
 * does not notice: for a car of the garage without a model it reads what lies
 * before its table of models, takes that for the car's number, and saves later.
 * Both end the program (car_list_stop) before that, whatever FZ_CAR_LIST is. */
#define GARAGE_OF_PROFILE   0x00057709u /* return addresses: a profile is loaded ... */
#define GARAGE_AFTER_RACE   0x00057BD9u /* ... and its garage again, after a race */
void car_list_garage(uint32_t table, uint32_t return_address);   /* 0x179C40, after the title's function */
void car_list_parts(void);         /* 0x550D0, before the title's function */

void car_list_stop(const char *text);   /* main.c: ends the program with a message */

/* The bits of the unlocked cars in a profile */
#define CAR_BITS            256u        /* a profile has room for these */
#define CAR_BIT_UNREAD      255u        /* the title reads bits 0..249 */
#define CAR_BIT_CAREER      0x000790C0u /* return addresses: the two loops which ... */
#define CAR_BIT_ARCADE      0x000786F3u /* ... set a bit for every car of the database */

/* 0x16B0E0, after the title's function: the ordinal of a row, or for those two
 * loops a bit nobody reads when the profile has none for the car. */
static inline uint32_t car_list_bit(uint32_t ordinal, uint32_t return_address)
{
    return ordinal >= CAR_BITS && (return_address == CAR_BIT_CAREER || return_address == CAR_BIT_ARCADE)
        ? CAR_BIT_UNREAD : ordinal;
}

/* 0x7AD40 grants the rewards of a race or a level: records of a kind (16 bits)
 * and a value (32 bits), read into its frame, the kind behind the value. Kinds
 * 4 to 7 set the bit of a car in the career, 9 in the arcade and adds the car
 * to the list of the reward screen, 3 (a car as a gift) only does the latter,
 * 1 does nothing there. */
#define CAR_REWARD_READ     0x0007ADA2u /* return address: the value has been read */
#define REWARD_NOTHING      1u
#define REWARD_SHOW         3u
#define REWARD_CAREER_FIRST 4u
#define REWARD_CAREER_LAST  7u
#define REWARD_ARCADE       9u

/* 0x58040 (to, size, unused), after the title's function. No bit at all for a
 * car the profile has none for: it counts as unlocked from the start, so the
 * bit would say nothing. The rest of the reward stays. */
static inline void car_list_reward(uint32_t to, uint32_t return_address)
{
    uint32_t kind;
    if (return_address != CAR_REWARD_READ || MEM32(to) < CAR_BITS)
        return;
    kind = MEM16(to + 4u);
    if (kind >= REWARD_CAREER_FIRST && kind <= REWARD_CAREER_LAST)
        MEM16(to + 4u) = REWARD_NOTHING;
    else if (kind == REWARD_ARCADE)
        MEM16(to + 4u) = REWARD_SHOW;
}

/* The pictures: 64 cars a sheet, CarIcons1..5.xpr; here CarIcons6.xpr and on */
int  car_icons_create(void);       /* 0x372280 */
void car_icons_destroy(void);      /* 0x371B70, before the title's function */
int  car_icons_get(void);          /* 0x371870 */
int  car_icons_draw(void);         /* 0x3718C0 */

#endif
