/*
 * car_list.c - more than 300 cars.
 *
 * The title keeps the cars of carlist.xml in one static object with room for
 * 300, and its loader does not check: entry 301 lands on the table behind the
 * entries, which the menus read. With more cars than that, the entries and the
 * table go into one block of the title's heap here, and the few functions that
 * know the static place are answered from it. With 300 or fewer nothing
 * changes: the title's own code runs on its own object.
 *
 * Two more tables are sized by the ordinal of a car:
 *   - the profile has 256 bits of unlocked cars, 250 of which are read (a car
 *     from 250 on counts as unlocked), but two loops write one for every car of
 *     the database, and a reward the one of its car: car_list_bit() and
 *     car_list_reward() in the header;
 *   - the pictures come in five sheets of 64 cars. CarIcons6.xpr and on, when
 *     the game folder has them, are added behind. A profile keeps its own five
 *     sheets, signed; the new ones are never written there.
 *
 * FZ_CAR_LIST: 0 = the title's own list and its five sheets; unset or 1 = on.
 * 0 is for the original game folder. With more than 300 cars the list is then
 * cut, but the database is not: the title asks for cars the list lacks, and
 * mostly does not check the answer.
 *
 * A profile whose garage holds a car that the game folder lacks is not loaded:
 * the program ends with a message, and the profile stays as it is.
 *
 * The addresses are those of the v1.0 executable.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "recomp_types.h"
#include "recomp_manual_memory.h"
#include "car_list.h"

/* ── The title's functions ─────────────────────────────────── */

extern void sub_000594D0(void);   /* cdecl (size): allocate on the title's heap, 0 on failure */
extern void sub_0027A7B0(void);   /* XML element: text of an attribute (name) */
extern void sub_0027AF40(void);   /* XML element: number of an attribute (name), in st0 */
extern void sub_002F8078(void);   /* st0 to an integer in edx:eax */
extern void sub_0005BC00(void);   /* stdcall (path): attributes of a file, -1: there is none */
extern void sub_000644A0(void);   /* cdecl (on, name): what the next allocations are for */
extern void sub_00371F20(void);   /* pictures: constructor (profile or 0) */
extern void sub_001421C0(void);   /* cdecl (path, w, h, image list, images): load a sheet, add its images */
extern void sub_001C0010(void);   /* texture: free its memory */
extern void sub_001BF730(void);   /* texture: give a reference back */
extern void sub_0033B9F0(void);   /* car picture: draw it into an image (image) */

/* ── The title's data ──────────────────────────────────────── */

/* The static list: +0 cars, +4 entries, +0xA414 pairs {entry, ordinal}. */
#define LIST              0x0057D188u
#define LIST_MAP          0x00587EFCu   /* pointer: the list as the menus' choice (+0x20 pairs, +0x24 cars) */
#define LIST_CARS         300u
#define MOST_CARS         4096u         /* car_list_loaded() says why */
#define MAP_PAIRS         0x20u
#define MAP_CARS          0x24u
#define ENTRY_FIRST       0x04u
#define ENTRY_SIZE        0x8Cu
#define ENTRY_NAME        0x00u
#define ENTRY_SHORT_NAME  0x3Cu
#define ENTRY_ORDINAL     0x7Cu
#define NAME_ROOM         0x3Cu         /* of the name; the short name has 0x40 */
#define SHORT_NAME_ROOM   0x40u
#define PAIR_SIZE         8u

#define ROOT_FROM_LOADER  0x00044405u   /* return address: the loader asks for the root element */
#define XML_CHILD         0x14u         /* first element inside */
#define XML_NEXT          0x18u         /* the element after this one */
#define TEXT_NAME         0x0048CCFCu   /* "Name" */
#define TEXT_SHORT_NAME   0x0048CCF0u   /* "shortName" */
#define TEXT_ORDINAL      0x0048CCE8u   /* "Ordinal" */

#define NAMES_FROM_VIEWER 0x00366EDAu   /* return address: 0x366E60 takes the ordinal for a place */
#define VIEWER_CAR        0x005B8324u   /* ordinal of the car it shows */

/* The tables of the car database: +4 first row, +8 end; sorted by the first
 * dword, which is the ordinal in the table of models. */
#define MODELS            0x005BD610u
#define TABLE_BEGIN       4u
#define TABLE_END         8u
#define MODEL_ROW         0x68u
#define GARAGE_ROW        0xB0u         /* +0 slot, +4 ordinal */
#define GARAGE_ORDINAL    4u

/* The pictures object: +0xB0 image list (+4 first, +8 end), +0xC0 five
 * textures, +0xD4 a changed flag for each of 320 images. */
#define ICONS_SIZE        0x220u
#define ICONS_LIST        0xB0u
#define ICONS_BEGIN       0xB4u
#define ICONS_END         0xB8u
#define ICONS_TITLE       320u          /* the images of the five sheets */
#define ICONS_SHEET       64u
#define IMAGE_SIZE        0x18u
#define SHEETS_TITLE      5u
#define SHEETS_MORE       59u           /* 64 sheets: ordinals up to 4095 */
#define TEXT_THUMBNAILS   0x004B3B10u

/* ── State ─────────────────────────────────────────────────── */

static uint32_t cars;                   /* 0: the title's own list is in use */
static uint32_t entries;                /* the block: `cars` entries, then as many pairs */

static int car_list_on(void)
{
    static int on = -1;
    if (on < 0) {
        const char *e = getenv("FZ_CAR_LIST");
        on = !(e && !strcmp(e, "0"));
    }
    return on;
}

/* ── Calls into the title ──────────────────────────────────── */

static uint32_t arg(uint32_t n) { return MEM32(g_esp + 4u + 4u * n); }

/* Back to the caller of the wrapped function, which takes `popped` bytes of
 * arguments off the stack. */
static int done(uint32_t result, uint32_t popped)
{
    g_eax = result;
    g_esp += 4u + popped;
    return 1;
}

/* ebx, esi and edi are kept by every callee; the two copies of ebp are put
 * back, a lifted callee may leave its own frame in them. `popped` is what the
 * callee's ret takes off besides the return address (0: cdecl). */
static uint32_t guest_call(void (*fn)(void), uint32_t self, const uint32_t *a, uint32_t n, uint32_t popped)
{
    const uint32_t sp = g_esp, bp = g_ebp, seh_bp = g_seh_ebp;
    uint32_t i;
    for (i = n; i-- > 0; )
        PUSH32(g_esp, a[i]);
    PUSH32(g_esp, 0u);                  /* return address slot */
    g_ecx = self;
    fn();
    if (g_esp != sp - 4u * n + popped)
        fprintf(stderr, "[CARS] esp %08X after a call, expected %08X\n", g_esp, sp - 4u * n + popped);
    g_esp = sp;
    g_ebp = bp;
    g_seh_ebp = seh_bp;
    return g_eax;
}

#define THISCALL(fn, self, args)  guest_call(fn, self, args, (uint32_t)(sizeof(args) / 4), (uint32_t)sizeof(args))
#define CDECL(fn, args)           guest_call(fn, 0u, args, (uint32_t)(sizeof(args) / 4), 0u)

static uint32_t guest_alloc(uint32_t size)
{
    const uint32_t a[1] = { size };
    return CDECL(sub_000594D0, a);
}

/* ── The list ──────────────────────────────────────────────── */

static void copy_text(uint32_t to, uint32_t from, uint32_t room)
{
    uint32_t i = 0;
    if (from)
        for (; i + 1u < room && MEM8(from + i); i++)
            MEM8(to + i) = MEM8(from + i);
    if (from && MEM8(from + i))
        fprintf(stderr, "[CARS] a name of carlist.xml is too long, cut: %.*s\n",
                (int)room, (const char *)XBOX_PTR(from));
    MEM8(to + i) = 0;
}

/* What the loader does with each element, into the block. */
static void read_car(uint32_t element, uint32_t entry, uint32_t pair)
{
    const uint32_t name[1] = { TEXT_NAME }, short_name[1] = { TEXT_SHORT_NAME }, ordinal[1] = { TEXT_ORDINAL };
    uint32_t n;

    copy_text(entry + ENTRY_NAME, THISCALL(sub_0027A7B0, element, name), NAME_ROOM);
    copy_text(entry + ENTRY_SHORT_NAME, THISCALL(sub_0027A7B0, element, short_name), SHORT_NAME_ROOM);
    THISCALL(sub_0027AF40, element, ordinal);
    n = guest_call(sub_002F8078, 0u, NULL, 0u, 0u);
    MEM32(entry + ENTRY_ORDINAL) = n;
    MEM32(pair) = entry;
    MEM32(pair + 4u) = n;
}

/* The loader (0x44340) has parsed carlist.xml and asks for the root. With more
 * cars than it has room for, they are read here and the loader is told that
 * there is no root: it then counts no car, makes the map object and frees the
 * parser as always, and car_list_loaded() fills in what is missing. */
int car_list_root(void)
{
    uint32_t root, first, element, last = 0, n = 0, i, block;

    if (MEM32(g_esp) != ROOT_FROM_LOADER)
        return 0;
    cars = entries = 0;
    if ((int32_t)MEM32(g_ecx + 0xCu) <= 0)
        return 0;
    root = MEM32(MEM32(g_ecx + 4u));
    first = root ? MEM32(root + XML_CHILD) : 0u;
    for (element = first; element; element = MEM32(element + XML_NEXT))
        if (++n == LIST_CARS)
            last = element;
    if (n <= LIST_CARS)
        return 0;

    if (!car_list_on()) {
        /* The elements behind the cut stay unfreed if the parser frees along
         * the chain (not looked into): this is no way to play. */
        fprintf(stderr, "[CARS] FZ_CAR_LIST=0 is for the original game folder. carlist.xml has %u cars, the title's "
                "list holds %u: the rest is missing, and the game WILL FAIL where it needs one of them\n", n, LIST_CARS);
        MEM32(last + XML_NEXT) = 0;
        return 0;
    }
    if (n > MOST_CARS) {
        char text[96];
        snprintf(text, sizeof text, "carlist.xml has %u cars. The game can have %u at most.", n, MOST_CARS);
        car_list_stop(text);
        return done(0u, 0u);            /* not reached in the game */
    }
    block = guest_alloc(n * (ENTRY_SIZE + PAIR_SIZE));
    if (!block) {
        char text[160];
        snprintf(text, sizeof text, "Not enough memory for the list of %u cars (%u KB).\n"
                 "Try 128 MB of console memory: FZ_RAM_MB=128.", n, n * (ENTRY_SIZE + PAIR_SIZE) / 1024u);
        car_list_stop(text);
        return done(0u, 0u);            /* not reached in the game */
    }
    memset((void *)XBOX_PTR(block), 0, n * (ENTRY_SIZE + PAIR_SIZE));
    for (element = first, i = 0; i < n; i++, element = MEM32(element + XML_NEXT))
        read_car(element, block + i * ENTRY_SIZE, block + n * ENTRY_SIZE + i * PAIR_SIZE);
    entries = block;
    cars = n;
    return done(0u, 0u);
}

void car_list_loaded(void)
{
    const uint32_t map = MEM32(LIST_MAP);
    if (!cars)
        return;
    /* The number is for the "car n of m" of the viewer (0x366FA6). It looks for
     * its car in that many static entries, which is only reading: up to 0x609208
     * with MOST_CARS, inside the title's data. It does not find the car there,
     * or a chance match, so its n is wrong. */
    MEM32(LIST) = cars;
    if (map) {
        MEM32(map + MAP_PAIRS) = entries + cars * ENTRY_SIZE;
        MEM32(map + MAP_CARS) = cars;
    }
    fprintf(stderr, "[CARS] %u cars, list at %08X\n", cars, entries);
}

static uint32_t find_ordinal(uint32_t ordinal)
{
    uint32_t i, e = entries;
    for (i = 0; i < cars; i++, e += ENTRY_SIZE)
        if (MEM32(e + ENTRY_ORDINAL) == ordinal)
            return e;
    return 0;
}

/* The entry of a car in the list in use; 0: there is none. */
static uint32_t listed(uint32_t ordinal)
{
    uint32_t i, e = LIST + ENTRY_FIRST;
    if (cars)
        return find_ordinal(ordinal);
    for (i = 0; i < MEM32(LIST) && i < LIST_CARS; i++, e += ENTRY_SIZE)
        if (MEM32(e + ENTRY_ORDINAL) == ordinal)
            return e;
    return 0;
}

static int has_model(uint32_t ordinal)
{
    uint32_t row = MEM32(MODELS + TABLE_BEGIN);
    const uint32_t end = MEM32(MODELS + TABLE_END);
    for (; row < end; row += MODEL_ROW)
        if (MEM32(row) == ordinal)
            return 1;
    return 0;
}

/* `table` is the garage that has just been read. Without a list or models yet
 * there is nothing to compare it with (the title loads both at its start). */
void car_list_garage(uint32_t table, uint32_t return_address)
{
    uint32_t row, end, unknown = 0, first = 0;
    char more[32] = "", text[320];

    if (return_address != GARAGE_OF_PROFILE && return_address != GARAGE_AFTER_RACE)
        return;                         /* the cars of the game folder themselves */
    if (!MEM32(LIST) || MEM32(MODELS + TABLE_BEGIN) == MEM32(MODELS + TABLE_END))
        return;
    end = MEM32(table + TABLE_END);
    for (row = MEM32(table + TABLE_BEGIN); row < end; row += GARAGE_ROW) {
        const uint32_t ordinal = MEM32(row + GARAGE_ORDINAL);
        if (listed(ordinal) && has_model(ordinal))
            continue;
        if (!unknown++)
            first = ordinal;
    }
    if (!unknown)
        return;
    if (unknown > 1u)
        snprintf(more, sizeof more, " (and %u more)", unknown - 1u);
    snprintf(text, sizeof text, "A profile owns car number %u%s, which this game folder does not have.\n\n"
             "The profile was played with a game folder with added cars. Start the game with that folder.\n\n"
             "Nothing was written now: the profile is as it was last saved.", first, more);
    car_list_stop(text);
}

/* 0x550D0 (this; ordinal, ...) fills the parts of a car, for the garage, a race
 * or a replay. For a number it does not know it returns with nothing filled. */
void car_list_parts(void)
{
    const uint32_t ordinal = arg(0);
    char text[320];
    if (!MEM32(LIST) || listed(ordinal))
        return;
    snprintf(text, sizeof text, "The game needs car number %u, which this game folder does not have.\n\n"
             "A profile, a replay or another player has it from a game folder with added cars. "
             "Start the game with that folder.\n\n"
             "Nothing was written now: the profile is as it was last saved.", ordinal);
    car_list_stop(text);
}

int car_list_by_ordinal(void)
{
    if (!cars || g_ecx != LIST)
        return 0;
    return done(find_ordinal(arg(0)), 4u);
}

int car_list_by_name(void)
{
    const char *name;
    uint32_t i, e = entries;
    if (!cars || g_ecx != LIST)
        return 0;
    name = (const char *)XBOX_PTR(arg(0));
    for (i = 0; i < cars; i++, e += ENTRY_SIZE)
        if (!strcmp(name, (const char *)XBOX_PTR(e + ENTRY_NAME)))
            return done(e, 4u);
    return done(0u, 4u);
}

/* 0x56A40 and 0x56B40 (a car for the garage, for a race) search the static
 * entries themselves and only ask whether there is one: the first entry gets
 * the ordinal, or none when the list has no such car.
 *
 * All guest threads share that entry. The title's search follows at once, and
 * with RECOMP_GUEST_LOCK=1 (main.c sets it) no other guest thread runs in
 * between; without the lock one could change it, and a car would seem missing. */
int car_list_entry_known(void)
{
    if (!cars)
        return 0;
    if (!find_ordinal(arg(0)))
        return done(0u, 16u);
    MEM32(LIST + ENTRY_FIRST + ENTRY_ORDINAL) = arg(0);
    return 0;
}

/* 0x21EBF0 (object, entry, 0) lists the liveries of a car. The viewer
 * (0x366E60) takes the ordinal for the place in the static entries. With the
 * title's own list that stays as it is (the entry of another car, where the
 * numbers have gaps), but from 300 on there is no entry at that place. */
int car_list_names(void)
{
    uint32_t e;
    if (MEM32(g_esp) != NAMES_FROM_VIEWER || !car_list_on() || (!cars && MEM32(VIEWER_CAR) < LIST_CARS))
        return 0;
    e = listed(MEM32(VIEWER_CAR));
    MEM32(g_esp + 4u) = e ? e : cars ? entries : LIST + ENTRY_FIRST;
    return 0;
}

/* ── The pictures ──────────────────────────────────────────── */

/* Behind the title's object: the textures of the further sheets. */
#define SHEET(object, i)  (ICONS_SIZE + (object) + 4u * (i))

/* The path of sheet n (6 and on) on the guest stack. */
static uint32_t sheet_path(uint32_t n)
{
    char text[32];
    const int length = snprintf(text, sizeof text, "D:\\MEDIA\\CarIcons%u.xpr", n);
    g_esp = (g_esp - sizeof text) & ~3u;
    memcpy((void *)XBOX_PTR(g_esp), text, (size_t)length + 1u);
    return g_esp;
}

/* Sheets after CarIcons5.xpr, numbered without a gap; looked up once. */
static uint32_t more_sheets(void)
{
    static uint32_t found = UINT32_MAX;
    if (found == UINT32_MAX) {
        const uint32_t sp = g_esp;
        uint32_t n = 0;
        while (car_list_on() && n < SHEETS_MORE) {
            const uint32_t path[1] = { sheet_path(SHEETS_TITLE + 1u + n) };
            const uint32_t attributes = guest_call(sub_0005BC00, 0u, path, 1u, 4u);
            g_esp = sp;
            if (attributes == UINT32_MAX)
                break;
            n++;
        }
        found = n;
        if (n)
            fprintf(stderr, "[CARS] %u more picture sheets, ordinals up to %u\n", n,
                    (SHEETS_TITLE + n) * ICONS_SHEET - 1u);
    }
    return found;
}

/* 0x372280, cdecl (profile or 0): new pictures object. That of a profile has the
 * profile's own five sheets, an image for each place of the garage (300), not
 * for each car: no further sheets, only empty places for them. */
int car_icons_create(void)
{
    const uint32_t c = g_ecx, d = g_edx, more = more_sheets(), sp = g_esp;
    const uint32_t profile[1] = { arg(0) };
    uint32_t object, i;

    if (!more) {
        g_ecx = c;
        g_edx = d;
        return 0;
    }
    object = guest_alloc(ICONS_SIZE + 4u * more);
    if (!object)
        return done(0u, 0u);
    THISCALL(sub_00371F20, object, profile);
    memset((void *)XBOX_PTR(SHEET(object, 0u)), 0, 4u * more);
    if (!profile[0]) {
        const uint32_t on[2] = { 1u, TEXT_THUMBNAILS }, off[2] = { 0u, 0u };
        CDECL(sub_000644A0, on);
        for (i = 0; i < more; i++) {
            const uint32_t sheet[5] = { sheet_path(SHEETS_TITLE + 1u + i), 0x80u, 0x40u, object + ICONS_LIST,
                                        ICONS_SHEET };
            MEM32(SHEET(object, i)) = CDECL(sub_001421C0, sheet);
            g_esp = sp;
        }
        CDECL(sub_000644A0, off);
    }
    return done(object, 0u);
}

/* 0x371B70 (this): every object comes from car_icons_create. */
void car_icons_destroy(void)
{
    const uint32_t object = g_ecx, more = more_sheets();
    uint32_t i;
    for (i = 0; i < more; i++) {
        const uint32_t texture = MEM32(SHEET(object, i));
        if (!texture)
            continue;
        guest_call(sub_001C0010, texture, NULL, 0u, 0u);
        guest_call(sub_001BF730, texture, NULL, 0u, 0u);
        MEM32(SHEET(object, i)) = 0;
    }
    g_ecx = object;
}

static uint32_t images(uint32_t object)
{
    const uint32_t first = MEM32(object + ICONS_BEGIN);
    return first ? (MEM32(object + ICONS_END) - first) / IMAGE_SIZE : 0u;
}

/* 0x371870 (this; out, ordinal or place in the garage): the image of a car. One
 * without a picture gets the first image, not what lies behind the list. */
int car_icons_get(void)
{
    if (arg(1) >= ICONS_TITLE && arg(1) >= images(g_ecx))
        MEM32(g_esp + 8u) = 0;
    return 0;
}

/* 0x3718C0 (this; place, car picture): draws the player's own car into its image
 * and marks it and its sheet for the profile. The place is that in the garage,
 * below 300. The marks are 320: an image of a further sheet, should it be asked
 * for, is drawn but not marked, and one that does not exist is not drawn. */
int car_icons_draw(void)
{
    const uint32_t place = arg(0);
    if (place < ICONS_TITLE)
        return 0;
    if (place < images(g_ecx)) {
        const uint32_t image[1] = { MEM32(g_ecx + ICONS_BEGIN) + place * IMAGE_SIZE };
        THISCALL(sub_0033B9F0, arg(1), image);
    }
    return done(1u, 8u);
}
