/* SPDX-License-Identifier: GPL-3.0-only
 * See career_convert.h. The layouts were measured with GT7 01.710.000's own
 * readers. All numbers are big endian; a list has a u64 count in front. */
#include "career_convert.h"
#include "known_cars.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define LEVEL_AT 0x15a /* in PROGRESS */
#define LEVEL_MAX 70   /* the highest collector level of 1.71 */
#define FIRST_BOOK 11  /* the menu books of 1.71 have these numbers */
#define LAST_BOOK 84
#define SHEETS 10 /* setting sheets of each car */
#define NUMBERS 0x10000u

static uint64_t be(const uint8_t *p, unsigned bytes)
{
    uint64_t v = 0;
    while (bytes--)
        v = v << 8 | *p++;
    return v;
}
static void put(uint8_t *p, uint64_t v, unsigned bytes)
{
    while (bytes--)
    {
        p[bytes] = (uint8_t)v;
        v >>= 8;
    }
}

static int known_car(uint64_t code)
{
    for (size_t i = 0; i < sizeof(known_cars) / sizeof(known_cars[0]); i++)
        if (known_cars[i] == code)
            return 1;
    return 0;
}

static uint8_t *make(gt7_fit *fit, size_t size)
{
    if (fit->made_count == sizeof(fit->made) / sizeof(fit->made[0]))
        return NULL;
    uint8_t *body = calloc(1, size ? size : 1);
    if (body)
        fit->made[fit->made_count++] = body;
    return body;
}
void gt7_fit_free(gt7_fit *fit)
{
    while (fit->made_count)
        free(fit->made[--fit->made_count]);
    free(fit->first);
    fit->first = NULL;
}

static gt7_record *find(gt7_records *r, const char *name)
{
    return (gt7_record *)gt7_find(r, name);
}
static void take(gt7_record *rec, const uint8_t *body, size_t size)
{
    rec->body = body;
    rec->size = (uint32_t)size;
}

/* --- one structure ------------------------------------------------------ */

typedef struct
{
    const uint8_t *body;
    size_t size, at; /* at > size: it ran out */
} walk;

static void skip(walk *w, size_t n)
{
    w->at = w->at <= w->size && n <= w->size - w->at ? w->at + n : w->size + 1;
}
/* Behind a list with entries of so many bytes; returns their number. 0 bytes:
 * the entries are walked over by the caller. */
static uint64_t list(walk *w, unsigned entry)
{
    skip(w, 8);
    if (w->at > w->size)
        return 0;
    uint64_t count = be(w->body + w->at - 8, 8);
    if (entry && count > (w->size - w->at) / entry)
        w->at = w->size + 1;
    else
        skip(w, (size_t)count * entry);
    return count;
}

/* A body of its own: what the parts hold, filled up to 16, with this version. */
typedef struct
{
    const uint8_t *data;
    size_t size;
} part;
static int join(gt7_fit *fit, gt7_record *rec, unsigned version, const part *parts, size_t count)
{
    size_t size = 0, at = 0;
    for (size_t i = 0; i < count; i++)
        size += parts[i].size;
    size = (size + 15) & ~(size_t)15;
    uint8_t *body = make(fit, size);
    if (!body)
        return -1;
    for (size_t i = 0; i < count; i++)
    {
        memcpy(body + at, parts[i].data, parts[i].size);
        at += parts[i].size;
    }
    put(body + 4, version, 2);
    put(body + 6, size, 8);
    take(rec, body, size);
    return 0;
}

/* The layouts of 1.71: a number is that many bytes, a negative one a list
 * with entries of that size, 0 the end. */
static void walk_over(walk *w, const short *layout)
{
    for (; *layout; layout++)
        if (*layout > 0)
            skip(w, (size_t)*layout);
        else
            list(w, (unsigned)-*layout);
}
static void walk_progress(walk *w)
{
    static const short start[] = {0x180, 0}, lists[] = {-8, 0}, rest[] = {12, -4, -4, -4, -4, -4, 15, 0};
    walk_over(w, start);
    for (uint64_t left = list(w, 0); left && w->at <= w->size; left--)
        walk_over(w, lists);
    walk_over(w, rest);
}
/* The buttons of one controller */
static void walk_buttons(walk *w)
{
    static const short own[] = {-2, -2, -2, -2, -2, -2, 0}, pairs[] = {-2, -2, -2, 0};
    walk_over(w, own);
    for (uint64_t left = list(w, 0); left && w->at <= w->size; left--)
        walk_over(w, pairs);
}
static void walk_option(walk *w)
{
    static const short start[] = {0x91, 0},
                       rest[] = {12, -3, -3, -3, 105, -4, 5, -1, 5, -1, -1, 43, -36, 3, -1, 2, -4, 22, -1, -1, -1, 10, 0};
    walk_over(w, start);
    for (int i = 0; i < 9; i++)
        walk_buttons(w);
    for (uint64_t left = list(w, 0); left && w->at <= w->size; left--)
        walk_buttons(w);
    walk_over(w, rest);
}
static void walk_racing(walk *w)
{
    static const short layout[] = {0x49, 0};
    walk_over(w, layout);
}
static void walk_music(walk *w)
{
    static const short layout[] = {0x2e, -1, -1, -1, -1, -4, -4, 0};
    walk_over(w, layout);
}

/* Cuts a record behind what 1.71 reads of it. */
static int convert_plain(gt7_fit *fit, gt7_record *rec, unsigned version, void (*over)(walk *))
{
    walk w = {rec->body, rec->size, 0};
    over(&w);
    return w.at > w.size ? -1 : join(fit, rec, version, &(part){rec->body, w.at}, 1);
}

/* A list of entries with a car code of so many bytes at this place: those of
 * the cars that 1.71 has. The count gets a body of its own. */
static int known_entries(gt7_fit *fit, const uint8_t *at, unsigned entry, unsigned place, unsigned code, part *out)
{
    uint64_t count = be(at, 8), kept = 0;
    uint8_t *body = make(fit, 8 + (size_t)count * entry);
    if (!body)
        return -1;
    for (uint64_t i = 0; i < count; i++)
        if (known_car(be(at + 8 + i * entry + place, code)))
            memcpy(body + 8 + kept++ * entry, at + 8 + i * entry, entry);
    put(body, kept, 8);
    *out = (part){body, 8 + (size_t)kept * entry};
    return 0;
}

static int convert_context(gt7_fit *fit, gt7_record *rec, unsigned version)
{
    static const short front[] = {0x83, -8, 24, 0}, middle[] = {12, -8, -8, 0}, rest[] = {4, -4, -40, 4, -4, -8, 236, -1, 33, -12, 236, 0};
    walk w = {rec->body, rec->size, 0};
    walk_over(&w, front);
    const size_t cars = w.at; /* the new cars */
    list(&w, 5);
    const size_t between = w.at;
    walk_over(&w, middle);
    const size_t dated = w.at; /* cars with a time */
    list(&w, 16);
    const size_t behind = w.at;
    walk_over(&w, rest);
    if (w.at > w.size)
        return -1;
    part parts[] = {{rec->body, cars}, {0}, {rec->body + between, dated - between}, {0}, {rec->body + behind, w.at - behind}};
    return known_entries(fit, rec->body + cars, 5, 0, 4, &parts[1]) || known_entries(fit, rec->body + dated, 16, 0, 4, &parts[3]) ||
           join(fit, rec, version, parts, 5);
}

/* Version 16 has four bytes more in the middle, at the end of the first inner
 * structure. Nobody has seen a 15: whichever of the two gives the two lists of
 * 24 that every save has. */
static int convert_stats(gt7_fit *fit, gt7_record *rec, unsigned version)
{
    static const short front[] = {0x50, -4, 60, 0};
    const size_t first = 0x5a;
    const int from = gt7_record_version(rec);
    for (size_t more = from > 14 ? 4 : 0;; more = 0)
    {
        walk w = {rec->body, rec->size, 0};
        skip(&w, first + more);
        walk_over(&w, front);
        size_t cars = w.at; /* bought per model */
        list(&w, 4);
        size_t behind = w.at;
        skip(&w, 61);
        uint64_t a = list(&w, 8), b = list(&w, 4);
        skip(&w, 4);
        if (w.at <= w.size && a == 24 && b == 24)
        {
            part parts[] = {{rec->body, first}, {rec->body + first + more, cars - first - more}, {0}, {rec->body + behind, w.at - behind}};
            return known_entries(fit, rec->body + cars, 4, 0, 2, &parts[2]) || join(fit, rec, version, parts, 4);
        }
        if (!more || from > 15)
            return -1;
    }
}

/* Best laps, two lists, each with the car: its version is the same in both. */
static int filter_laps(gt7_fit *fit, gt7_record *rec)
{
    enum { VERSION = 5, CAR = 0x10, FIRST = 84, SECOND = 80 };
    if (!rec || gt7_record_version(rec) != VERSION)
        return 0;
    walk w = {rec->body, rec->size, 0};
    skip(&w, 0x2e);
    const size_t first = w.at;
    list(&w, FIRST);
    const size_t second = w.at;
    list(&w, SECOND);
    if (w.at > w.size || w.size - w.at >= 16)
        return -1;
    part parts[] = {{rec->body, first}, {0}, {0}};
    return known_entries(fit, rec->body + first, FIRST, CAR, 4, &parts[1]) || known_entries(fit, rec->body + second, SECOND, CAR, 4, &parts[2]) ||
           join(fit, rec, VERSION, parts, 3);
}

/* --- numbered blocks ---------------------------------------------------- */

/* A head, a count, the numbers of the blocks, then the blocks. In the garage and
 * the styles a number is a place that GT7 fills again after a sale, so there can
 * be gaps, and a sheet has its car's number. Wish lists have gaps, too, and GT7
 * takes them in the gifts. Elsewhere they just count up. */
typedef struct
{
    size_t head;
    unsigned wide; /* bytes of the count and of a number */
    uint32_t count;
    struct block
    {
        uint32_t number;
        const uint8_t *body;
        size_t size;
    } *blocks;
} table;

static int open_table(const gt7_record *rec, unsigned wide, size_t least, table *t)
{
    memset(t, 0, sizeof(*t));
    if (!rec || rec->size < 46 + wide)
        return -1;
    uint64_t head = be(rec->body + 6, 8);
    if (head < 46 || head > rec->size - wide)
        return -1;
    t->head = (size_t)head;
    t->wide = wide;
    t->count = (uint32_t)be(rec->body + head, wide);
    size_t at = t->head + wide;
    if (t->count > (rec->size - at) / wide)
        return -1;
    const uint8_t *numbers = rec->body + at;
    at += (size_t)t->count * wide;
    t->blocks = calloc(t->count ? t->count : 1, sizeof(*t->blocks));
    if (!t->blocks)
        return -1;
    for (uint32_t i = 0; i < t->count; i++)
    {
        uint64_t size = rec->size - at >= 14 ? be(rec->body + at + 6, 8) : 0;
        uint32_t number = (uint32_t)be(numbers + i * wide, wide);
        if (size < least || size > rec->size - at || (i && number <= t->blocks[i - 1].number))
        {
            free(t->blocks);
            t->blocks = NULL;
            return -1;
        }
        t->blocks[i] = (struct block){number, rec->body + at, (size_t)size};
        at += (size_t)size;
    }
    if (at == rec->size)
        return 0;
    free(t->blocks);
    t->blocks = NULL;
    return -1;
}

/* The record anew from the blocks that still have a body. */
static int write_table(gt7_fit *fit, gt7_record *rec, const table *t)
{
    uint32_t count = 0;
    size_t size = t->head + t->wide;
    for (uint32_t i = 0; i < t->count; i++)
        if (t->blocks[i].body)
        {
            count++;
            size += t->wide + t->blocks[i].size;
        }
    uint8_t *body = make(fit, size);
    if (!body)
        return -1;
    memcpy(body, rec->body, t->head);
    put(body + t->head, count, t->wide);
    uint8_t *number = body + t->head + t->wide, *block = number + (size_t)count * t->wide;
    for (uint32_t i = 0; i < t->count; i++)
        if (t->blocks[i].body)
        {
            put(number, t->blocks[i].number, t->wide);
            number += t->wide;
            memcpy(block, t->blocks[i].body, t->blocks[i].size);
            block += t->blocks[i].size;
        }
    take(rec, body, size);
    return 0;
}

/* Leaves out the blocks that do not stay. least: the bytes that stays looks at.
 * gaps: the others keep their numbers, else they are counted anew. */
static int filter(gt7_fit *fit, gt7_record *rec, size_t least, int gaps, int (*stays)(const struct block *), unsigned *out)
{
    table t;
    if (!rec)
        return 0;
    if (open_table(rec, 2, least, &t))
        return -1;
    unsigned gone = 0;
    for (uint32_t i = 0; i < t.count; i++)
    {
        if (!gaps)
            t.blocks[i].number = i - gone;
        if (!stays(&t.blocks[i]))
        {
            t.blocks[i].body = NULL;
            gone++;
        }
    }
    int rc = gone ? write_table(fit, rec, &t) : 0;
    free(t.blocks);
    if (out)
        *out = gone;
    return rc;
}
static int book_stays(const struct block *b)
{
    const uint64_t book = be(b->body + 0x2f, 4);
    return book >= FIRST_BOOK && book <= LAST_BOOK;
}
static int sponsor_stays(const struct block *b) { return known_car(be(b->body + 0x2f, 4)); }
static int wish_stays(const struct block *b) { return known_car(be(b->body + 0x33, 4)); }
static int part_stays(const struct block *b) /* a part in store: for one car, or for all */
{
    return be(b->body + 0x33, 4) == 0xffffffff || wish_stays(b);
}
/* A gift that was not taken yet: a text in JSON. It names a car, or the car that
 * a part is for; -1 is none. */
static int gift_stays(const struct block *b)
{
    static const char key[] = "\"carCode_\":";
    const size_t length = sizeof(key) - 1;
    for (size_t at = 0; at + length < b->size; at++)
    {
        uint64_t car = 0;
        if (memcmp(b->body + at, key, length))
            continue;
        for (size_t i = at + length; i < b->size && b->body[i] >= '0' && b->body[i] <= '9' && car < NUMBERS; i++)
            car = car * 10 + b->body[i] - '0';
        if (car && !known_car(car))
            return 0;
    }
    return 1;
}
/* What names a car in the records whose version is the same in 1.71 and 1.73.
 * Returns the name of the one that does not add up, or NULL. */
static const char *filter_records(gt7_fit *fit, gt7_records *online)
{
    static const struct
    {
        char name[9];
        uint8_t least, gaps;
        int (*stays)(const struct block *);
    } tables[] = {{"STOCKPIV", 0x37, 0, part_stays}, {"CUSSTSIV", 0x33, 0, sponsor_stays}, {"CARCOLIV", 0x33, 0, book_stays},
                  {"BCWLIV", 0x37, 1, wish_stays}, {"LCWLIV", 0x37, 1, wish_stays}, {"UCWLIV", 0x37, 1, wish_stays}, {"GIFTIV", 0x2e, 1, gift_stays}};
    for (size_t i = 0; i < sizeof(tables) / sizeof(tables[0]); i++)
        if (filter(fit, find(online, tables[i].name), tables[i].least, tables[i].gaps, tables[i].stays, tables[i].stays == book_stays ? &fit->books_out : NULL))
            return tables[i].name;
    return filter_laps(fit, find(online, "LCLRKG")) ? "LCLRKG" : NULL;
}

/* The cars seen: 16 bytes more at the end of the head (version 4) and of each
 * block (version 3). */
static int convert_seen_cars(gt7_fit *fit, gt7_record *rec, unsigned version)
{
    enum { HEAD = 0x30, BLOCK = 0x40, USED = 0x3c };
    table t;
    uint8_t *blocks;
    if (open_table(rec, 2, BLOCK, &t))
        return -1;
    uint32_t kept = 0;
    int bad = t.head < HEAD || !(blocks = make(fit, (size_t)t.count * BLOCK));
    for (uint32_t i = 0; !bad && i < t.count; i++)
    {
        const uint8_t *from = t.blocks[i].body;
        uint8_t *to = blocks + (size_t)i * BLOCK;
        if (be(from + 4, 2) < 2 || be(from + 4, 2) > 3)
            bad = 1;
        memcpy(to, from, USED);
        put(to + 4, 2, 2);
        put(to + 6, BLOCK, 8);
        const int stays = known_car(be(from + 0x2f, 4));
        t.blocks[i] = (struct block){kept, stays ? to : NULL, BLOCK};
        kept += (uint32_t)stays;
    }
    if (!bad)
    {
        t.head = HEAD;
        bad = write_table(fit, rec, &t);
    }
    free(t.blocks);
    if (bad)
        return -1;
    uint8_t *body = fit->made[fit->made_count - 1];
    put(body + 4, version, 2);
    put(body + 6, HEAD, 8);
    return 0;
}

/* --- cars and their styles ---------------------------------------------- */

enum
{
    CAR_ID = 0x39,       /* u64: never given again */
    CAR_STYLE = 0x45,    /* u16: number of its style */
    CAR_BLOCK = 0x47,
    CURRENT = 0x30,      /* in the head of the garage: u16 place and u32 code of the current car */
    SHEET_CAR = 0x2f,    /* u32 */
    SHEET_PLACE = 0x33,  /* u16 */
    STYLE_CAR = 0x37,    /* u32 */
    PLAIN_SIZE = 352
};

typedef struct
{
    table cars, styles, sheets;
    uint32_t *code;             /* of each car, by its row */
    const uint8_t **style;      /* by number */
    size_t *style_size;
} garage;

static void close_garage(garage *g)
{
    free(g->cars.blocks);
    free(g->styles.blocks);
    free(g->sheets.blocks);
    free(g->code);
    free(g->style);
    free(g->style_size);
    memset(g, 0, sizeof(*g));
}
static int right_kind(const gt7_record *rec, int version, unsigned block, const table *t)
{
    if (gt7_record_version(rec) != version)
        return 0;
    for (uint32_t i = 0; block && i < t->count; i++)
        if (be(t->blocks[i].body + 4, 2) != block)
            return 0;
    return 1;
}
/* Reads the three records that go together. Each car needs its ten sheets. */
static int open_garage(const gt7_records *r, garage *g)
{
    const gt7_record *cars = gt7_find(r, "GARAGE"), *styles = gt7_find(r, "STYLEIV"), *sheets = gt7_find(r, "STGDBK");
    memset(g, 0, sizeof(*g));
    if (open_table(cars, 2, CAR_BLOCK, &g->cars) || open_table(styles, 2, STYLE_CAR + 4, &g->styles) ||
        open_table(sheets, 4, SHEET_PLACE + 2, &g->sheets) || g->cars.head < CURRENT + 6 || !right_kind(cars, 4, 12, &g->cars) ||
        !right_kind(styles, 1, 11, &g->styles) || !right_kind(sheets, 1, 0, &g->sheets) ||
        g->sheets.count != (uint64_t)g->cars.count * SHEETS)
        goto bad;
    g->code = calloc(g->cars.count + 1, sizeof(*g->code));
    g->style = calloc(NUMBERS, sizeof(*g->style));
    g->style_size = calloc(NUMBERS, sizeof(*g->style_size));
    if (!g->code || !g->style || !g->style_size)
        goto bad;
    for (uint32_t i = 0; i < g->cars.count; i++)
        for (uint32_t k = 0; k < SHEETS; k++)
        {
            const struct block *sheet = &g->sheets.blocks[i * SHEETS + k];
            uint32_t code = (uint32_t)be(sheet->body + SHEET_CAR, 4);
            if (sheet->number != g->cars.blocks[i].number * SHEETS + k || be(sheet->body + SHEET_PLACE, 2) != g->cars.blocks[i].number ||
                (k && code != g->code[i]))
                goto bad;
            g->code[i] = code;
        }
    for (uint32_t i = 0; i < g->styles.count; i++)
    {
        g->style[g->styles.blocks[i].number] = g->styles.blocks[i].body;
        g->style_size[g->styles.blocks[i].number] = g->styles.blocks[i].size;
    }
    return 0;
bad:
    close_garage(g);
    return -1;
}
/* The number of its style. Not for a car that was taken out: that has no body. */
static unsigned style_of(const garage *g, uint32_t car)
{
    return (unsigned)be(g->cars.blocks[car].body + CAR_STYLE, 2);
}
static int style_fits(const garage *g, uint32_t car)
{
    if (!g->cars.blocks[car].body)
        return 1;
    const uint8_t *style = g->style[style_of(g, car)];
    return style && be(style + STYLE_CAR, 4) == g->code[car];
}

/* The style that GT7 gives a car as new. */
static const uint8_t *plain_style(gt7_fit *fit, uint8_t **room, uint32_t count, uint32_t code)
{
    static const uint8_t id[] = {0x7c, 0x3c, 0xb1, 0x89, 0x14, 0x43, 0xe0, 0x64, 0xfa, 0xb0, 0xf7, 0x83, 0x4e, 0x59, 0x64, 0x8d,
                                 0xb1, 0x7e, 0x95, 0x2e, 0x9f, 0x29, 0xb7, 0x9d, 0xcc, 0x64, 0xba, 0x48, 0x07, 0xff, 0x70, 0xef};
    static const struct
    {
        uint16_t at;
        uint8_t value, times;
    } fill[] = {{0x2e, 1, 1}, {0x52, 8, 1}, {0x53, 0xff, 8}, {0x5e, 0xff, 8}, {0x69, 0xff, 8}, {0x74, 0xff, 8}, {0x7f, 0xff, 8},
                {0x8a, 0xff, 8}, {0x95, 0xff, 8}, {0xa0, 0xff, 8}, {0xaf, 1, 1}, {0xb0, 0xff, 8}, {0xf2, 0x50, 1}, {0xf4, 0x70, 1},
                {0xfa, 3, 1}, {0xfb, 0xff, 1}, {0x114, 0xff, 9}, {0x11e, 0xff, 11}, {0x12a, 0xff, 3}, {0x15b, 1, 1}};
    if (!*room && !(*room = make(fit, (size_t)count * PLAIN_SIZE)))
        return NULL;
    uint8_t *to = *room;
    *room += PLAIN_SIZE;
    memcpy(to, "STIT", 4);
    put(to + 4, 11, 2);
    put(to + 6, PLAIN_SIZE, 8);
    memcpy(to + 14, id, sizeof(id));
    memcpy(to + 0x42, "\7default", 8);
    put(to + STYLE_CAR, code, 4);
    put(to + 0xf5, code, 4);
    for (size_t i = 0; i < sizeof(fill) / sizeof(fill[0]); i++)
        memset(to + fill[i].at, fill[i].value, fill[i].times);
    return to;
}

/* Gives each car whose style is not its own one that is. */
static int mend_styles(gt7_fit *fit, garage *g, const gt7_records *first)
{
    garage old = {0};
    uint8_t *room = NULL;
    int have_old = -1, rc = 0; /* -1: not looked at */
    uint32_t wrong = 0;
    for (uint32_t i = 0; i < g->cars.count; i++)
        wrong += !style_fits(g, i);
    if (!wrong)
        return 0;
    /* A number that another car has rightly stays with that car. */
    uint8_t *taken = calloc(NUMBERS, 1);
    if (!taken)
        return -1;
    for (uint32_t i = 0; i < g->cars.count; i++)
        if (g->cars.blocks[i].body && style_fits(g, i))
            taken[style_of(g, i)] = 1;
    for (uint32_t i = 0; !rc && i < g->cars.count; i++)
    {
        if (style_fits(g, i))
            continue;
        const unsigned number = style_of(g, i);
        if (taken[number]++)
        {
            rc = -1;
            break;
        }
        if (have_old < 0)
            have_old = first && !open_garage(first, &old);
        const uint8_t *style = NULL;
        size_t size = PLAIN_SIZE;
        for (uint32_t k = 0; have_old && !style && k < old.cars.count; k++)
            if (old.code[k] == g->code[i] && !memcmp(old.cars.blocks[k].body + CAR_ID, g->cars.blocks[i].body + CAR_ID, 8) &&
                style_fits(&old, k))
            {
                style = old.style[style_of(&old, k)];
                size = old.style_size[style_of(&old, k)];
            }
        if (style)
            fit->styles_first++;
        else if ((style = plain_style(fit, &room, wrong, g->code[i])))
            fit->styles_plain++;
        else
            rc = -1;
        g->style[number] = style;
        g->style_size[number] = size;
    }
    free(taken);
    close_garage(&old);
    return rc;
}

static int write_styles(gt7_fit *fit, gt7_record *rec, garage *g)
{
    table t = {.head = g->styles.head, .wide = 2};
    t.blocks = calloc(NUMBERS, sizeof(*t.blocks));
    if (!t.blocks)
        return -1;
    for (uint32_t i = 0; i < NUMBERS; i++)
        if (g->style[i])
            t.blocks[t.count++] = (struct block){i, g->style[i], g->style_size[i]};
    int rc = write_table(fit, rec, &t);
    free(t.blocks);
    return rc;
}

/* Takes the cars that 1.71 does not have out of the garage, with their sheets
 * and styles. Nothing gets another number: the next new car fills the gap. */
static int take_out_cars(gt7_fit *fit, gt7_records *online, garage *g)
{
    gt7_record *cars = find(online, "GARAGE");
    const unsigned current = (unsigned)be(cars->body + CURRENT, 2);
    uint32_t next = g->cars.count;
    int current_stays = 0;
    for (uint32_t i = 0; i < g->cars.count; i++)
    {
        if (known_car(g->code[i]))
        {
            current_stays |= g->cars.blocks[i].number == current;
            if (next == g->cars.count)
                next = i;
            continue;
        }
        g->cars.blocks[i].body = NULL;
        for (uint32_t k = 0; k < SHEETS; k++)
            g->sheets.blocks[i * SHEETS + k].body = NULL;
        fit->cars_out++;
    }
    for (uint32_t i = 0; i < NUMBERS; i++)
        if (g->style[i] && !known_car(be(g->style[i] + STYLE_CAR, 4)))
            g->style[i] = NULL;
    if (next == g->cars.count) /* no car is left */
        return -1;
    if (!fit->cars_out)
        return 0;
    if (write_table(fit, cars, &g->cars))
        return -1;
    if (!current_stays)
    {
        uint8_t *body = fit->made[fit->made_count - 1];
        put(body + CURRENT, g->cars.blocks[next].number, 2);
        put(body + CURRENT + 2, g->code[next], 4);
    }
    return write_table(fit, find(online, "STGDBK"), &g->sheets);
}

/* --- all of it ---------------------------------------------------------- */

static const struct
{
    char name[9];
    char magic[5];
    int own, newest; /* the version of 1.71, and the newest one that was looked at (1.73) */
    int cars;        /* names cars: those that 1.71 does not have go, whatever the version */
} looked_at[] = {{"PROGRESS", "\x9c\x2b\x4a\xa9", 27, 29, 0}, {"GAMECTX", "GCTX", 24, 30, 1}, {"GMSTATS", "GMST", 14, 16, 1}, {"MLSTNACV", "MLST", 1, 2, 0},
                 {"OPTION", "\x71\x37\x1d\x34", 55, 56, 0}, {"RACEASST", "RAST", 9, 11, 0}, {"CARDICIV", "\x31\x69\x44\x43", 2, 4, 1}};

static int convert_record(gt7_fit *fit, gt7_record *rec, int which)
{
    const unsigned version = (unsigned)looked_at[which].own;
    switch (which)
    {
    case 0:
        if (convert_plain(fit, rec, version, walk_progress))
            return -1;
        uint8_t *body = fit->made[fit->made_count - 1];
        if (body[LEVEL_AT] > LEVEL_MAX)
        {
            fit->level_from = body[LEVEL_AT];
            body[LEVEL_AT] = LEVEL_MAX;
        }
        return 0;
    case 1:
        return convert_context(fit, rec, version);
    case 2:
        return convert_stats(fit, rec, version);
    case 3:
        return convert_plain(fit, rec, version, walk_music);
    case 4:
        return convert_plain(fit, rec, version, walk_option);
    case 5:
        return convert_plain(fit, rec, version, walk_racing);
    default:
        return convert_seen_cars(fit, rec, version);
    }
}

static int refuse(char *err, size_t errlen, const char *name)
{
    if (err && errlen)
        snprintf(err, errlen, "%s", name);
    return -1;
}

int gt7_fit_career(gt7_records *online, const gt7_records *first, gt7_fit *fit, char *err, size_t errlen)
{
    garage g;
    memset(fit, 0, sizeof(*fit));
    gt7_too_new(online, fit->newer, sizeof(fit->newer));
    if (fit->newer[0])
    {
        for (int i = 0; i < (int)(sizeof(looked_at) / sizeof(looked_at[0])); i++)
        {
            gt7_record *rec = find(online, looked_at[i].name);
            const int version = rec ? gt7_record_version(rec) : 0;
            if (version < looked_at[i].own + !looked_at[i].cars)
                continue;
            if (version > looked_at[i].newest || memcmp(rec->body, looked_at[i].magic, 4) || convert_record(fit, rec, i))
                return refuse(err, errlen, looked_at[i].name);
        }
        char others[128];
        gt7_too_new(online, others, sizeof(others));
        if (others[0])
            return refuse(err, errlen, others);
    }
    if (open_garage(online, &g))
        return fit->newer[0] ? refuse(err, errlen, "GARAGE") : 0;
    int rc = -1;
    const char *part = "GARAGE";
    gt7_record *styles = find(online, "STYLEIV");
    const gt7_record before = *styles;
    if (fit->newer[0] && take_out_cars(fit, online, &g))
        goto done;
    fit->cars = g.cars.count - fit->cars_out;
    part = "STYLEIV";
    if (mend_styles(fit, &g, first))
        goto done;
    if ((fit->cars_out || fit->styles_first || fit->styles_plain) && write_styles(fit, styles, &g))
        goto done;
    if (fit->newer[0])
    {
        const char *wrong = filter_records(fit, online);
        if (wrong)
        {
            part = wrong;
            goto done;
        }
    }
    /* Read it once more: every car has its sheets and its style. */
    if (fit->made_count)
    {
        const unsigned cars = fit->cars;
        close_garage(&g);
        part = "GARAGE";
        if (open_garage(online, &g) || g.cars.count != cars)
            goto done;
        for (uint32_t i = 0; i < cars; i++)
            if (!style_fits(&g, i))
                goto done;
    }
    rc = 0;
done:
    close_garage(&g);
    if (!rc)
        return 0;
    if (!fit->newer[0]) /* then only the styles were touched: they stay as they were */
    {
        *styles = before;
        fit->styles_first = fit->styles_plain = 0;
        return 0;
    }
    return refuse(err, errlen, part);
}
