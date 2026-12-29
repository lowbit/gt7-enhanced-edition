/* SPDX-License-Identifier: GPL-3.0-only
 *
 * A made-up career in the layouts that GT7 01.710.000 reads, and the same one as a newer GT7
 * writes it. Everything in it comes from a seed. A car that is "out" is left away together with
 * all that belongs to it: that is what a conversion has to make of the newer one.
 */
#pragma once

#include "made_saves.h"

typedef struct
{
    uint32_t code;
    unsigned place, style; /* the numbers in the garage and in the list of styles */
    int out;               /* 1.71 does not have it */
} made_car;

typedef struct
{
    uint32_t seed;
    const made_car *cars;
    unsigned count, current; /* row of the current car */
    unsigned level;
    unsigned books_out;
} full_career;

/* The versions of a record: 1.71's and the one it is written in. */
typedef struct
{
    unsigned progress, context, stats, music, option, racing, seen;
} made_versions;
static const made_versions versions_171 = {27, 24, 14, 1, 55, 9, 2};
static const made_versions versions_173 = {29, 30, 16, 2, 56, 11, 4};

/* Starts a body; end_body puts version and size in and fills up to 16. */
static bytes start_body(const char *magic, uint32_t *seed)
{
    bytes b = {0};
    put(&b, magic, 4);
    put_be(&b, 0, 2);
    put_be(&b, 0, 8);
    put_noise(&b, seed, 32);
    return b;
}
static bytes end_body(bytes b, unsigned version, unsigned own, uint32_t seed)
{
    if (version > own) /* what 1.71 does not read */
        put_noise(&b, &seed, 5 + (seed >> 4) % 30);
    while (b.len % 16)
        put_be(&b, 0, 1);
    b.data[4] = (uint8_t)(version >> 8);
    b.data[5] = (uint8_t)version;
    for (int i = 0; i < 8; i++)
        b.data[6 + i] = (uint8_t)((uint64_t)b.len >> (56 - 8 * i));
    return b;
}
static void put_until(bytes *b, uint32_t *seed, size_t at) { put_noise(b, seed, at - b->len); }
static void put_list(bytes *b, uint32_t *seed, unsigned count, unsigned entry)
{
    put_be(b, count, 8);
    put_noise(b, seed, (size_t)count * entry);
}
static unsigned some(uint32_t *seed, unsigned most) /* 0 comes up often */
{
    *seed = *seed * 1103515245u + 12345u;
    return *seed >> 30 ? (*seed >> 16) % (most + 1) : 0;
}

static bytes full_progress(const full_career *c, unsigned version, unsigned level)
{
    uint32_t s = c->seed + 1;
    bytes b = start_body("\x9c\x2b\x4a\xa9", &s);
    put_until(&b, &s, 0x15a);
    put_be(&b, level, 1);
    put_until(&b, &s, 0x180);
    unsigned rows = some(&s, 5);
    put_be(&b, rows, 8);
    while (rows--)
        put_list(&b, &s, some(&s, 20), 8);
    put_noise(&b, &s, 12);
    for (int i = 0; i < 5; i++)
        put_list(&b, &s, some(&s, 40), 4);
    put_noise(&b, &s, 15);
    return end_body(b, version, versions_171.progress, s);
}
static void put_buttons(bytes *b, uint32_t *s)
{
    for (int i = 0; i < 6; i++)
        put_list(b, s, some(s, 16), 2);
    unsigned pairs = some(s, 3);
    put_be(b, pairs, 8);
    while (pairs--)
        for (int i = 0; i < 3; i++)
            put_list(b, s, some(s, 4), 2);
}
static bytes full_option(const full_career *c, unsigned version)
{
    static const unsigned rest[][2] = {{12, 3}, {0, 3}, {0, 3}, {105, 4}, {5, 1}, {5, 1}, {0, 1}, {43, 36}, {3, 1}, {2, 4}, {22, 1}, {0, 1}, {0, 1}};
    uint32_t s = c->seed + 2;
    bytes b = start_body("\x71\x37\x1d\x34", &s);
    put_until(&b, &s, 0x91);
    for (int i = 0; i < 9; i++)
        put_buttons(&b, &s);
    unsigned more = some(&s, 4);
    put_be(&b, more, 8);
    while (more--)
        put_buttons(&b, &s);
    for (size_t i = 0; i < sizeof(rest) / sizeof(rest[0]); i++)
    {
        put_noise(&b, &s, rest[i][0]);
        put_list(&b, &s, some(&s, 8), rest[i][1]);
    }
    put_noise(&b, &s, 10);
    return end_body(b, version, versions_171.option, s);
}
static bytes full_music(const full_career *c, unsigned version)
{
    uint32_t s = c->seed + 3;
    bytes b = start_body("MLST", &s);
    for (int i = 0; i < 6; i++)
        put_list(&b, &s, some(&s, 9), i < 4 ? 1 : 4);
    return end_body(b, version, versions_171.music, s);
}
static bytes full_racing(const full_career *c, unsigned version)
{
    uint32_t s = c->seed + 4;
    bytes b = start_body("RAST", &s);
    put_until(&b, &s, 0x49);
    return end_body(b, version, versions_171.racing, s);
}
/* Rows for every second car: number, then what is noted about it, one number or also a time. */
static void put_cars(bytes *b, const full_career *c, int all, unsigned wide, unsigned more, int time)
{
    unsigned count = 0;
    for (unsigned i = 0; i < c->count; i += 2)
        count += all || !c->cars[i].out;
    put_be(b, count, 8);
    for (unsigned i = 0; i < c->count; i += 2)
        if (all || !c->cars[i].out)
        {
            put_be(b, c->cars[i].code, wide);
            put_be(b, i + 1, more);
            if (time)
                put_be(b, 1700000000ull + i, 8);
        }
}
static bytes full_context(const full_career *c, unsigned version, int all)
{
    static const unsigned rest[][2] = {{12, 8}, {0, 8}, {0, 0}, {4, 4}, {0, 40}, {4, 4}, {0, 8}, {236, 1}, {33, 12}};
    uint32_t s = c->seed + 5;
    bytes b = start_body("GCTX", &s);
    put_until(&b, &s, 0x83);
    put_list(&b, &s, some(&s, 40), 8);
    put_noise(&b, &s, 24);
    put_cars(&b, c, all, 4, 1, 0);
    for (size_t i = 0; i < sizeof(rest) / sizeof(rest[0]); i++)
    {
        put_noise(&b, &s, rest[i][0]);
        if (rest[i][1])
            put_list(&b, &s, some(&s, 9), rest[i][1]);
        else
            put_cars(&b, c, all, 4, 4, 1);
    }
    put_noise(&b, &s, 236);
    return end_body(b, version, versions_171.context, s);
}
/* middle: the four bytes that version 16 has in the first inner structure */
static bytes full_stats(const full_career *c, unsigned version, int all, int middle)
{
    uint32_t s = c->seed + 6;
    bytes b = start_body("GMST", &s);
    put_be(&b, 700000, 8);
    put_be(&b, 60000000, 8);
    put_be(&b, 59000000, 8);
    put_until(&b, &s, 0x5a);
    if (middle)
        put_be(&b, 0x01020304, 4);
    put_be(&b, 24000000, 8);
    put_noise(&b, &s, 0x48);
    put_list(&b, &s, some(&s, 20), 4);
    put_noise(&b, &s, 60);
    put_cars(&b, c, all, 2, 2, 0);
    put_noise(&b, &s, 61);
    put_list(&b, &s, 24, 8);
    put_list(&b, &s, 24, 4);
    put_noise(&b, &s, 4);
    return end_body(b, version, versions_171.stats, s);
}

/* --- numbered blocks */
typedef struct
{
    unsigned count, numbers[4096];
    bytes blocks;
} made_table;
static bytes start_block(const char *magic, uint32_t *seed) { return start_body(magic, seed); }
static void add_block(made_table *t, unsigned number, bytes block, unsigned version, size_t size)
{
    uint32_t s = 77 + (uint32_t)block.len;
    put_until(&block, &s, size);
    block.data[4] = (uint8_t)(version >> 8);
    block.data[5] = (uint8_t)version;
    for (int i = 0; i < 8; i++)
        block.data[6 + i] = (uint8_t)((uint64_t)block.len >> (56 - 8 * i));
    t->numbers[t->count++] = number;
    put(&t->blocks, block.data, block.len);
    free(block.data);
}
static bytes end_table(bytes head, unsigned version, unsigned wide, made_table *t)
{
    head.data[4] = (uint8_t)(version >> 8);
    head.data[5] = (uint8_t)version;
    for (int i = 0; i < 8; i++)
        head.data[6 + i] = (uint8_t)((uint64_t)head.len >> (56 - 8 * i));
    put_be(&head, t->count, wide);
    for (unsigned i = 0; i < t->count; i++)
        put_be(&head, t->numbers[i], wide);
    if (t->blocks.len)
        put(&head, t->blocks.data, t->blocks.len);
    free(t->blocks.data);
    return head;
}

static bytes full_garage(const full_career *c, int all)
{
    static made_table t;
    uint32_t s = c->seed + 7;
    const made_car *now = &c->cars[c->current];
    memset(&t, 0, sizeof(t));
    for (unsigned i = 0; !all && now->out && i < c->count; i++)
        if (!c->cars[i].out)
            now = &c->cars[i];
    bytes head = start_body("\xd0\x06\xb5\xd7", &s);
    put_be(&head, 2000, 2);
    put_be(&head, now->place, 2);
    put_be(&head, now->code, 4);
    put_until(&head, &s, 0x60);
    for (unsigned i = 0; i < c->count; i++)
    {
        uint32_t own = c->seed * 31 + i;
        if (!all && c->cars[i].out)
            continue;
        bytes b = start_block("\xd0\x06\xb5\xd8", &own);
        put_until(&b, &own, 0x39);
        put_be(&b, 1000 + 3 * i, 8);
        put_be(&b, 0, 4);
        put_be(&b, c->cars[i].style, 2);
        add_block(&t, c->cars[i].place, b, 12, 200 + 16 * (i % 3));
    }
    return end_table(head, 4, 2, &t);
}
static bytes style_block(uint32_t seed, uint32_t code, size_t size)
{
    bytes b = start_block("STIT", &seed);
    put_until(&b, &seed, 0x37);
    put_be(&b, code, 4);
    put_until(&b, &seed, size);
    return b;
}
static bytes full_styles(const full_career *c, int all)
{
    static made_table t;
    uint32_t s = c->seed + 8;
    memset(&t, 0, sizeof(t));
    bytes head = start_body("STIV", &s);
    put_be(&head, 2000, 2);
    for (unsigned number = 0; number < 4096; number++)
        for (unsigned i = 0; i < c->count; i++)
            if (c->cars[i].style == number && (all || !c->cars[i].out))
                add_block(&t, number, style_block(c->seed * 37 + i, c->cars[i].code, 352 + 16 * (i % 2)), 11, 352 + 16 * (i % 2));
    return end_table(head, 1, 2, &t);
}
static bytes full_sheets(const full_career *c, int all)
{
    static made_table t;
    uint32_t s = c->seed + 9;
    memset(&t, 0, sizeof(t));
    bytes head = start_body("STBK", &s);
    put_noise(&head, &s, 2);
    for (unsigned i = 0; i < c->count; i++)
        for (unsigned k = 0; k < 10 && (all || !c->cars[i].out); k++)
        {
            uint32_t own = c->seed * 41 + i * 10 + k;
            bytes b = start_block("STSH", &own);
            put_until(&b, &own, 0x2f);
            put_be(&b, c->cars[i].code, 4);
            put_be(&b, c->cars[i].place, 2);
            put_be(&b, c->cars[i].place * 10 + k, 4);
            add_block(&t, c->cars[i].place * 10 + k, b, 1, 96);
        }
    return end_table(head, 1, 4, &t);
}
/* Cars seen, parts, sponsor cars and menu books: a code at some place of each block, numbers that count up. */
static bytes full_seen(const full_career *c, unsigned version, int all)
{
    static made_table t;
    uint32_t s = c->seed + 10;
    memset(&t, 0, sizeof(t));
    bytes head = start_body("\x31\x69\x44\x43", &s);
    put_noise(&head, &s, 2);
    if (version > versions_171.seen)
        put_noise(&head, &s, 16);
    for (unsigned i = 0; i < c->count; i++)
    {
        uint32_t own = c->seed * 43 + i;
        if (!all && c->cars[i].out)
            continue;
        bytes b = start_block("CDIC", &own);
        put_until(&b, &own, 0x2f);
        put_be(&b, c->cars[i].code, 4);
        put_until(&b, &own, 0x3c);
        put_be(&b, 0, 4);
        if (version > versions_171.seen)
            put_noise(&b, &own, 16);
        add_block(&t, t.count, b, version > versions_171.seen ? 3 : 2, b.len);
    }
    return end_table(head, version, 2, &t);
}
static bytes full_codes(const full_career *c, const char *magic, unsigned version, size_t at, int all, int everybody)
{
    static made_table t;
    uint32_t s = c->seed + 11 + (uint32_t)at;
    memset(&t, 0, sizeof(t));
    bytes head = start_body(magic, &s);
    put_noise(&head, &s, 2);
    for (unsigned i = 0; i < c->count; i++)
    {
        uint32_t own = c->seed * 47 + i;
        const int one = everybody && i % 3 == 2; /* a part that fits every car */
        if (!all && c->cars[i].out && !one)
            continue;
        bytes b = start_block("BLCK", &own);
        put_until(&b, &own, at);
        put_be(&b, one ? 0xffffffff : c->cars[i].code, 4);
        add_block(&t, t.count, b, 1, 82);
    }
    return end_table(head, version, 2, &t);
}
/* Wish lists: every second car, and numbers with gaps. */
static bytes full_wishes(const full_career *c, const char *magic, int all)
{
    static made_table t;
    uint32_t s = c->seed + 13;
    memset(&t, 0, sizeof(t));
    bytes head = start_body(magic, &s);
    put_noise(&head, &s, 2);
    for (unsigned i = magic[3] == 'U'; i < c->count; i += 2)
    {
        uint32_t own = c->seed * 59 + i;
        if (!all && c->cars[i].out)
            continue;
        bytes b = start_block("WISH", &own);
        put_until(&b, &own, 0x33);
        put_be(&b, c->cars[i].code, 4);
        add_block(&t, 3 * i + 1, b, 1, 64);
    }
    return end_table(head, 3, 2, &t);
}
/* Gifts: every third car, a part for the next one, and a ticket. */
static bytes full_gifts(const full_career *c, int all)
{
    static made_table t;
    uint32_t s = c->seed + 14;
    memset(&t, 0, sizeof(t));
    bytes head = start_body("GFTL", &s);
    put_noise(&head, &s, 18);
    for (unsigned i = 0; i < c->count; i++)
    {
        const int car = i % 3 == 0 ? (int)c->cars[i].code : -1, part = i % 3 == 1 ? (int)c->cars[i].code : -1;
        uint32_t own = c->seed * 61 + i;
        char text[200];
        if (!all && c->cars[i].out && i % 3 != 2)
            continue;
        bytes b = start_block("GIFT", &own);
        put_until(&b, &own, 0x39);
        const int length = snprintf(text, sizeof(text), "{\"car_\":{\"carCode_\":%d,\"styleid_\":0},\"count_\":1,\"parts_\":{\"carCode_\":%d,\"category_\":-1},\"version_\":6}", car, part);
        put_be(&b, (uint64_t)length, 4);
        put(&b, text, (size_t)length);
        add_block(&t, i, b, 6, b.len + 20);
    }
    return end_table(head, 4, 2, &t);
}
/* Best laps: two lists that note the car. */
static bytes full_laps(const full_career *c, int all)
{
    static const unsigned entry[] = {84, 80};
    uint32_t s = c->seed + 15;
    bytes b = start_body("LCLR", &s);
    for (unsigned k = 0; k < 2; k++)
    {
        unsigned count = 0;
        for (unsigned i = k; i < c->count; i += 3)
            count += all || !c->cars[i].out;
        put_be(&b, count, 8);
        for (unsigned i = k; i < c->count; i += 3)
        {
            uint32_t own = c->seed * 67 + i;
            if (!all && c->cars[i].out)
                continue;
            put_noise(&b, &own, 0x10);
            put_be(&b, c->cars[i].code, 4);
            put_noise(&b, &own, entry[k] - 0x14);
        }
    }
    return end_body(b, 5, 5, s);
}
static bytes full_books(const full_career *c, int all)
{
    static const unsigned later[] = {85, 10371, 10, 86};
    static made_table t;
    uint32_t s = c->seed + 12;
    memset(&t, 0, sizeof(t));
    bytes head = start_body("CCOL", &s);
    put_noise(&head, &s, 2);
    for (unsigned i = 0, book = 11; book <= 84; i++)
    {
        const int extra = i % 20 == 5 && i / 20 < c->books_out;
        const unsigned number = extra ? later[i / 20] : book++;
        uint32_t own = c->seed * 53 + number;
        if (extra && !all)
            continue;
        bytes b = start_block("CLOK", &own);
        put_until(&b, &own, 0x2f);
        put_be(&b, number, 4);
        add_block(&t, t.count, b, 2, 64);
    }
    return end_table(head, 2, 2, &t);
}

/* The records of the career, each through put_one. With all, everything a newer GT7 has in it. */
static void full_records(const full_career *c, const made_versions *v, int all, void (*put_one)(void *, const char *, uint32_t, bytes), void *to)
{
    put_one(to, "DRIVERIV", 45, made_other("DRIV", c->seed, 8));
    put_one(to, "CARCOLIV", 1, full_books(c, all));
    put_one(to, "CARDICIV", 4, full_seen(c, v->seen, all));
    put_one(to, "CUSSTSIV", 5, full_codes(c, "CUSS", 1, 0x2f, all, 0));
    put_one(to, "EVTRECIV", 10, made_other("EVTR", c->seed, 400));
    put_one(to, "GAMECTX", 13, full_context(c, v->context, all));
    put_one(to, "GMSTATS", 14, full_stats(c, v->stats, all, v->stats > 15));
    put_one(to, "GARAGE", 16, full_garage(c, all));
    put_one(to, "GIFTIV", 19, full_gifts(c, all));
    put_one(to, "LCLRKG", 23, full_laps(c, all));
    put_one(to, "MLSTNACV", 26, full_music(c, v->music));
    put_one(to, "OPTION", 28, full_option(c, v->option));
    put_one(to, "PROGRESS", 33, full_progress(c, v->progress, !all && c->level > 70 ? 70 : c->level));
    put_one(to, "QUEST", 37, made_other("QUES", c->seed, 9000));
    put_one(to, "RACEASST", 38, full_racing(c, v->racing));
    put_one(to, "STGDBK", 41, full_sheets(c, all));
    put_one(to, "STOCKPIV", 44, full_codes(c, "STOK", 3, 0x33, all, 1));
    put_one(to, "STYLEIV", 51, full_styles(c, all));
    put_one(to, "BCWLIV", 57, full_wishes(c, "LWCB", all));
    put_one(to, "LCWLIV", 58, full_wishes(c, "LWCL", all));
    put_one(to, "UCWLIV", 59, full_wishes(c, "LWCU", all));
}
static void put_one_online(void *to, const char *name, uint32_t index, bytes body)
{
    (void)index;
    put_memory(to, name, body);
}
/* memory.dat, or without the filler behind it when room is 0 */
static bytes full_memory(const full_career *c, const made_versions *v, int all, size_t room)
{
    bytes b = {0};
    full_records(c, v, all, put_one_online, &b);
    if (all && v->option > versions_171.option) /* records that 1.71 does not have */
        put_memory(&b, "FMEVTREC", made_other("FMEV", c->seed, 20));
    while (b.len < room)
        put_le(&b, 0, 4);
    return b;
}
