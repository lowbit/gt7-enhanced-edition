/* SPDX-License-Identifier: GPL-3.0-only
 *
 * Made-up saves for the tests: records with the same layout as GT7's, filled
 * from a seed. Nothing in them comes from a real save.
 */
#pragma once

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct
{
    uint32_t seed;
    unsigned cars;
    uint64_t played, earned, spent, driven;
    uint64_t stamp; /* offline saves: differs at every save of the game */
} made_career;

typedef struct
{
    uint8_t *data;
    size_t len, cap;
} bytes;

static void put(bytes *b, const void *p, size_t n)
{
    if (b->len + n > b->cap)
    {
        b->cap = (b->len + n) * 2;
        b->data = realloc(b->data, b->cap);
        if (!b->data)
            abort();
    }
    memcpy(b->data + b->len, p, n);
    b->len += n;
}

static void put_le(bytes *b, uint64_t v, unsigned n)
{
    while (n--)
    {
        uint8_t c = (uint8_t)v;
        put(b, &c, 1);
        v >>= 8;
    }
}

static void put_be(bytes *b, uint64_t v, unsigned n)
{
    while (n--)
    {
        uint8_t c = (uint8_t)(v >> (8 * n));
        put(b, &c, 1);
    }
}

/* Filler that never looks like a record or a car. */
static void put_noise(bytes *b, uint32_t *seed, size_t n)
{
    while (n--)
    {
        *seed = *seed * 1103515245u + 12345u;
        put_be(b, (*seed >> 16) % 0xc0, 1);
    }
}

static void body_header(bytes *b, const void *magic, unsigned version, uint32_t *seed)
{
    put(b, magic, 4);
    put_be(b, version, 2);
    put_be(b, 0x60, 8);
    put_noise(b, seed, 32);
}

static bytes made_garage(const made_career *c)
{
    bytes b = {0};
    uint32_t seed = c->seed;
    body_header(&b, "\xd0\x06\xb5\xd7", 4, &seed);
    put_noise(&b, &seed, 0x60 - b.len);
    put_be(&b, c->cars, 2);
    for (unsigned i = 0; i < c->cars; i++)
        put_be(&b, i, 2);
    for (unsigned i = 0; i < c->cars; i++)
    {
        put(&b, "\xd0\x06\xb5\xd8\x00\x0c", 6);
        put_noise(&b, &seed, 490);
    }
    return b;
}

static bytes made_stats(const made_career *c, unsigned version)
{
    bytes b = {0};
    uint32_t seed = c->seed + 1;
    body_header(&b, "GMST", version, &seed);
    put_be(&b, c->played, 8);
    put_be(&b, c->earned, 8);
    put_be(&b, c->spent, 8);
    put_be(&b, 0, 8);
    put_be(&b, 7, 4);
    put_be(&b, 0, 8);
    put_be(&b, c->driven, 8);
    put_noise(&b, &seed, 600);
    return b;
}

static bytes made_other(const char *magic, uint32_t seed, size_t size)
{
    bytes b = {0};
    body_header(&b, magic, 1, &seed); /* no record of this GT7 has an older one */
    put_noise(&b, &seed, size);
    return b;
}

static void put_memory(bytes *out, const char *name, bytes body)
{
    char field[8] = {0};
    memcpy(field, name, strlen(name));
    put_le(out, body.len, 4);
    put(out, field, 8);
    put(out, body.data, body.len);
    free(body.data);
}

/* With GARAGE, GMSTATS and QUEST: what no career is without. */
static const char *const made_needed[4] = {"GAMECTX", "EVTRECIV", "PROGRESS", "STGDBK"};

/* memory.dat of the online game. Without a career it holds what an offline
 * start writes: the driver only. */
static bytes made_memory(const made_career *c, int career)
{
    bytes b = {0};
    put_memory(&b, "DRIVERIV", made_other("DRIV", c->seed, 8));
    if (career)
    {
        put_memory(&b, "GARAGE", made_garage(c));
        put_memory(&b, "GMSTATS", made_stats(c, 13));
        put_memory(&b, "QUEST", made_other("QUES", c->seed, 9000));
        for (unsigned i = 0; i < 4; i++)
            put_memory(&b, made_needed[i], made_other(made_needed[i], c->seed + i, 400));
        put_memory(&b, "CARCOLIV", made_other("CCOL", c->seed, 200));
        put_memory(&b, "BATCHQUE", made_other("BTCH", c->seed, 300));
    }
    while (b.len < 300000)
        put_le(&b, 0, 4);
    return b;
}

static void put_offline(bytes *out, const char *name, uint32_t index, uint64_t stamp, bytes body, int external)
{
    char field[32] = {0};
    memcpy(field, name, strlen(name));
    put_le(out, index, 4);
    put_le(out, external ? 2 : 0, 4); /* as GT7 writes DRFILEIV and LIVERYIV */
    put_le(out, external ? 0xFFFFFFFFu : 1, 4);
    put_le(out, external ? 0 : body.len, 4);
    put_le(out, external ? 0 : stamp, 8);
    put(out, field, 32);
    if (!external)
        put(out, body.data, body.len);
    free(body.data);
}

/* gt7save.bin of Offline Mode. */
static bytes made_offline(const made_career *c)
{
    bytes b = {0}, none = {0};
    put_offline(&b, "GARAGE", 16, c->stamp, made_garage(c), 0);
    put_offline(&b, "GMSTATS", 14, c->stamp + 64, made_stats(c, 14), 0);
    put_offline(&b, "QUEST", 37, c->stamp + 128, made_other("QUES", c->seed, 7000), 0);
    for (unsigned i = 0; i < 4; i++)
        put_offline(&b, made_needed[i], 50 + i, c->stamp + 700, made_other(made_needed[i], c->seed + i, 300), 0);
    put_offline(&b, "CARCOLIV", 1, c->stamp + 900, made_other("CCOL", c->seed, 100), 0);
    put_offline(&b, "DATALOGGER", 7, c->stamp + 256, made_other("DLOG", c->seed, 20), 0);
    put_offline(&b, "DRIVERIV", 45, c->stamp + 512, made_other("DRIV", c->seed, 8), 0);
    put_offline(&b, "DRFILEIV", 46, 0, none, 1);
    put_offline(&b, "LIVERYIV", 48, 0, none, 1);
    return b;
}
