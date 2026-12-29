/* SPDX-License-Identifier: GPL-3.0-only */
#include "career.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint32_t le32(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static uint64_t le64(const uint8_t *p)
{
    return (uint64_t)le32(p) | (uint64_t)le32(p + 4) << 32;
}

static void put32(uint8_t *p, uint32_t v)
{
    for (int i = 0; i < 4; i++)
        p[i] = (uint8_t)(v >> (8 * i));
}

static void put64(uint8_t *p, uint64_t v)
{
    put32(p, (uint32_t)v);
    put32(p + 4, (uint32_t)(v >> 32));
}

static void fail(char *err, size_t errlen, const char *fmt, ...)
{
    if (!err || !errlen)
        return;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(err, errlen, fmt, ap);
    va_end(ap);
}

static int push(gt7_records *r, const gt7_record *rec)
{
    if (r->count == r->cap)
    {
        size_t cap = r->cap ? r->cap * 2 : 64;
        gt7_record *items = realloc(r->items, cap * sizeof(*items));
        if (!items)
            return -1;
        r->items = items;
        r->cap = cap;
    }
    r->items[r->count++] = *rec;
    return 0;
}

void gt7_records_free(gt7_records *r)
{
    free(r->items);
    memset(r, 0, sizeof(*r));
}

const gt7_record *gt7_find(const gt7_records *r, const char *name)
{
    for (size_t i = 0; i < r->count; i++)
        if (!strcmp(r->items[i].name, name))
            return &r->items[i];
    return NULL;
}

int gt7_record_version(const gt7_record *r)
{
    if (!r->body || r->size < 6)
        return -1;
    return r->body[4] << 8 | r->body[5];
}

size_t gt7_records_bytes(const gt7_records *r)
{
    size_t n = 0;
    for (size_t i = 0; i < r->count; i++)
        n += r->items[i].size;
    return n;
}

static uint64_t be(const uint8_t *p, unsigned bytes)
{
    uint64_t v = 0;
    while (bytes--)
        v = v << 8 | *p++;
    return v;
}

/* Bodies start with a 46-byte header (magic, version, size, 32-byte id). The
 * places were found in saves of version 01.710 (GARAGE 4, GMSTATS 13 and 14);
 * the names are the game's own (garage entries; totalPlayTime_,
 * totalEarnedCredits_, totalSpentCredits_, totalDrivingDistance_). */
static int read_garage(const gt7_record *r, uint32_t *cars)
{
    static const uint8_t magic[] = {0xd0, 0x06, 0xb5, 0xd7}, entry[] = {0xd0, 0x06, 0xb5, 0xd8, 0x00, 0x0c};
    if (r->size < 0x62 || memcmp(r->body, magic, 4) || gt7_record_version(r) != 4)
        return 0;
    uint32_t count = (uint32_t)be(r->body + 0x60, 2), found = 0;
    size_t at = 0x62 + (size_t)count * 2;
    if (at > r->size)
        return 0;
    for (uint32_t i = 1; i < count; i++)
        if (be(r->body + 0x62 + i * 2, 2) <= be(r->body + 0x60 + i * 2, 2))
            return 0;
    for (; at + sizeof(entry) <= r->size; at++)
        found += !memcmp(r->body + at, entry, sizeof(entry));
    *cars = count;
    return found == count;
}

void gt7_read_stats(const gt7_records *r, gt7_stats *out)
{
    memset(out, 0, sizeof(*out));
    const gt7_record *garage = gt7_find(r, "GARAGE"), *stats = gt7_find(r, "GMSTATS");
    if (garage)
        out->has_garage = read_garage(garage, &out->cars);
    if (!stats || stats->size < 0x62 || memcmp(stats->body, "GMST", 4) ||
        (gt7_record_version(stats) != 13 && gt7_record_version(stats) != 14))
        return;
    out->play_seconds = be(stats->body + 0x2e, 8);
    out->earned = be(stats->body + 0x36, 8);
    out->spent = be(stats->body + 0x3e, 8);
    out->driven_metres = be(stats->body + 0x5a, 8);
    out->has_stats = out->play_seconds < 1000000000 && out->earned < 1000000000000 && out->spent < 1000000000000 &&
                     out->driven_metres < 1000000000000;
}

int gt7_has_career(const gt7_records *r)
{
    gt7_stats s;
    gt7_read_stats(r, &s);
    return gt7_find(r, "GARAGE") && (!s.has_garage || s.cars || (s.has_stats && (s.play_seconds || s.earned)));
}

static uint64_t hash_bytes(uint64_t h, const void *data, size_t n)
{
    const uint8_t *p = data;
    while (n--)
        h = (h ^ *p++) * 0x100000001b3ull;
    return h;
}

/* What offline play writes into the online save: what career_keep in
 * career_hook.c lets through, without the two that have a save of their own. */
static int offline_writes(const char *name)
{
    return !strcmp(name, "DRIVERIV") || !strcmp(name, "STYLEIV");
}

static uint64_t records_hash(const gt7_records *r, int all)
{
    uint64_t h = 0xcbf29ce484222325ull;
    for (size_t i = 0; i < r->count; i++)
    {
        const gt7_record *rec = &r->items[i];
        if (!all && offline_writes(rec->name))
            continue;
        h = hash_bytes(h, &rec->index, sizeof(rec->index));
        h = hash_bytes(h, &rec->kind, sizeof(rec->kind));
        h = hash_bytes(h, &rec->flag, sizeof(rec->flag));
        h = hash_bytes(h, &rec->size, sizeof(rec->size));
        h = hash_bytes(h, rec->name, sizeof(rec->name));
        h = hash_bytes(h, rec->body, rec->size);
    }
    return h;
}
uint64_t gt7_content_hash(const gt7_records *r)
{
    return records_hash(r, 1);
}
uint64_t gt7_online_hash(const gt7_records *r)
{
    return records_hash(r, 0);
}

/* A record name: upper-case letters, digits and '_', then only NUL bytes. */
static int read_name(const uint8_t *p, size_t n, char *out)
{
    size_t len = 0;
    while (len < n && p[len])
    {
        uint8_t c = p[len];
        if (!((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_'))
            return 0;
        out[len] = (char)c;
        len++;
    }
    out[len] = 0;
    for (size_t i = len; i < n; i++)
        if (p[i])
            return 0;
    return len > 0;
}

int gt7_parse_offline(const uint8_t *data, size_t len, gt7_records *out, char *err, size_t errlen)
{
    memset(out, 0, sizeof(*out));
    size_t off = 0;
    while (off + GT7_OFFLINE_HEADER <= len)
    {
        const uint8_t *h = data + off;
        gt7_record rec = {0};
        rec.index = le32(h);
        rec.kind = le32(h + 4);
        rec.flag = le32(h + 8);
        rec.size = le32(h + 12);
        rec.stamp = le64(h + 16);
        rec.offset = off;
        if (!rec.index && !rec.kind && !rec.flag && !rec.size && !rec.stamp && !h[24])
            break;
        if (!read_name(h + 24, GT7_NAME_MAX, rec.name))
        {
            fail(err, errlen, "unreadable record name at offset %zu", off);
            gt7_records_free(out);
            return -1;
        }
        if (rec.size > len - off - GT7_OFFLINE_HEADER)
        {
            fail(err, errlen, "record %s runs past the end of the file", rec.name);
            gt7_records_free(out);
            return -1;
        }
        rec.body = h + GT7_OFFLINE_HEADER;
        if (push(out, &rec))
        {
            fail(err, errlen, "out of memory");
            gt7_records_free(out);
            return -1;
        }
        off += GT7_OFFLINE_HEADER + rec.size;
    }
    out->end = off;
    for (size_t i = off; i < len; i++)
        if (data[i])
        {
            fail(err, errlen, "unexpected data after the last record (offset %zu)", off);
            gt7_records_free(out);
            return -1;
        }
    return 0;
}

static int memory_header(const uint8_t *data, size_t len, size_t off, gt7_record *rec)
{
    if (off + GT7_MEMORY_HEADER > len)
        return 0;
    uint32_t size = le32(data + off);
    if (!size || size >= GT7_MAX_BODY || size > len - off - GT7_MEMORY_HEADER)
        return 0;
    memset(rec, 0, sizeof(*rec));
    if (!read_name(data + off + 4, 8, rec->name))
        return 0;
    rec->size = size;
    rec->offset = off;
    rec->body = data + off + GT7_MEMORY_HEADER;
    return 1;
}

size_t gt7_parse_memory(const uint8_t *data, size_t len, const gt7_records *pattern, gt7_records *out)
{
    memset(out, 0, sizeof(*out));
    size_t off = 0;
    gt7_record rec;
    while (memory_header(data, len, off, &rec))
    {
        if (push(out, &rec))
            break;
        off += GT7_MEMORY_HEADER + rec.size;
    }
    out->end = off;
    out->cut = off + 4 <= len && le32(data + off) != 0;
    if (gt7_find(out, "GARAGE") || !pattern)
        return out->count;

    gt7_records found = {0};
    for (size_t at = off; at + GT7_MEMORY_HEADER <= len;)
    {
        const gt7_record *like;
        if (memory_header(data, len, at, &rec) && rec.size >= 4 && (like = gt7_find(pattern, rec.name)) &&
            like->flag != GT7_EXTERNAL && like->size >= 4 && !memcmp(like->body, rec.body, 4))
        {
            if (push(&found, &rec))
                break;
            at += GT7_MEMORY_HEADER + rec.size;
            continue;
        }
        at++;
    }
    if (!gt7_find(&found, "GARAGE"))
    {
        gt7_records_free(&found);
        return out->count;
    }
    gt7_records_free(out);
    *out = found;
    out->end = len;
    out->salvaged = 1;
    return out->count;
}

int gt7_broken_off(const gt7_records *r)
{
    static const uint8_t zeros[128];
    int broken = 0;
    for (size_t i = 0; i < r->count; i++)
    {
        const gt7_record *rec = &r->items[i];
        if (rec->size >= sizeof(zeros) && !memcmp(rec->body + rec->size - sizeof(zeros), zeros, sizeof(zeros)))
            broken = 1;
        else if (!offline_writes(rec->name))
            broken = 0;
    }
    return broken;
}

static void append_name(char *list, size_t cap, const char *name)
{
    size_t n = strlen(list);
    snprintf(list + n, cap - n, "%s%s", n ? ", " : "", name);
}

static int in(const char *const *names, size_t count, const char *name)
{
    while (count--)
        if (!strcmp(names[count], name))
            return 1;
    return 0;
}

/* The versions that GT7 01.710.000 itself gives its records: what its record
 * objects answer when they are asked (vtable +0x18), and what it writes. */
static const struct
{
    char name[12];
    int version;
} own[] = {{"BRCRPLY", 1}, {"CARCOLIV", 2}, {"CARDICIV", 2}, {"CUSSTSIV", 1}, {"DATALOGGER", 2}, {"ETMTIV", 1}, {"EVTRECIV", 3},
           {"FVTDCAL", 1}, {"GAMECTX", 24}, {"GMSTATS", 14}, {"GARAGE", 4}, {"INVITEIV", 3}, {"GIFTIV", 4}, {"LRDTINV", 1},
           {"LCLRKG", 5}, {"LRTTINV", 1}, {"MLSTNACV", 1}, {"MISC", 3}, {"OPTION", 55}, {"PAINTIV", 1}, {"PPRECIV", 12},
           {"PROGRESS", 27}, {"QSTARCIV", 1}, {"QUEST", 4}, {"RACEASST", 9}, {"RESID", 2}, {"SCAPES", 5}, {"STGDBK", 1},
           {"STOCKPIV", 3}, {"DRIVERIV", 1}, {"DRFILEIV", 1}, {"LIVERYIV", 3}, {"STYLEIV", 1}, {"VCIV", 1}, {"WHEELIV", 1},
           {"BCWLIV", 3}, {"LCWLIV", 3}, {"UCWLIV", 3}};

void gt7_too_new(const gt7_records *r, char *out, size_t len)
{
    out[0] = 0;
    for (size_t i = 0; i < sizeof(own) / sizeof(own[0]); i++)
    {
        const gt7_record *rec = gt7_find(r, own[i].name);
        if (rec && rec->flag != GT7_EXTERNAL && gt7_record_version(rec) > own[i].version)
            append_name(out, len, own[i].name);
    }
}

void gt7_missing(const gt7_records *online, const gt7_records *offline, char *out, size_t len)
{
    static const char *const needed[] = {"GARAGE", "PROGRESS", "QUEST", "GAMECTX", "GMSTATS", "EVTRECIV", "STGDBK"};
    /* Not in a whole online save either (seen in the one of 1.71). */
    static const char *const offline_only[] = {"DATALOGGER", "LRDTINV", "LRTTINV", "PPRECIV"};
    const size_t n = sizeof(needed) / sizeof(needed[0]);
    out[0] = 0;
    for (size_t i = 0; i < n; i++)
        if (!gt7_find(online, needed[i]))
            append_name(out, len, needed[i]);
    if (!offline || (!online->cut && !online->salvaged))
        return;
    for (size_t i = 0; i < offline->count; i++)
    {
        const gt7_record *r = &offline->items[i];
        if (r->flag != GT7_EXTERNAL && !gt7_find(online, r->name) && !in(needed, n, r->name) &&
            !in(offline_only, sizeof(offline_only) / sizeof(offline_only[0]), r->name))
            append_name(out, len, r->name);
    }
}

int gt7_merge(const gt7_records *online, const gt7_records *offline, uint8_t **out, size_t *outlen,
              gt7_merge_report *rep, char *err, size_t errlen)
{
    memset(rep, 0, sizeof(*rep));
    *out = NULL;
    *outlen = 0;
    if (offline->count > sizeof(rep->lines) / sizeof(rep->lines[0]))
    {
        fail(err, errlen, "the offline save has %zu records, more than expected", offline->count);
        return -1;
    }
    size_t total = 0;
    for (size_t i = 0; i < offline->count; i++)
    {
        const gt7_record *r = &offline->items[i];
        const gt7_record *o = r->flag == GT7_EXTERNAL ? NULL : gt7_find(online, r->name);
        total += GT7_OFFLINE_HEADER + (o ? o->size : r->size);
    }
    uint8_t *buf = malloc(total ? total : 1);
    if (!buf)
    {
        fail(err, errlen, "out of memory");
        return -1;
    }
    size_t at = 0;
    for (size_t i = 0; i < offline->count; i++)
    {
        const gt7_record *r = &offline->items[i];
        const gt7_record *o = r->flag == GT7_EXTERNAL ? NULL : gt7_find(online, r->name);
        const gt7_record *src = o ? o : r;
        if (r->flag != GT7_EXTERNAL && (r->index >= GT7_MAX_INDEX || src->size >= GT7_MAX_BODY))
        {
            fail(err, errlen, "record %s is outside the Offline Mode loader's limits", r->name);
            free(buf);
            return -1;
        }
        put32(buf + at, r->index);
        put32(buf + at + 4, r->kind);
        put32(buf + at + 8, r->flag);
        put32(buf + at + 12, src->size);
        put64(buf + at + 16, r->stamp);
        memset(buf + at + 24, 0, GT7_NAME_MAX);
        memcpy(buf + at + 24, r->name, strlen(r->name));
        memcpy(buf + at + GT7_OFFLINE_HEADER, src->body, src->size);
        at += GT7_OFFLINE_HEADER + src->size;

        gt7_merge_line *line = &rep->lines[rep->count++];
        snprintf(line->name, sizeof(line->name), "%s", r->name);
        line->from_online = o != NULL;
        line->size = src->size;
        line->offline_version = gt7_record_version(r);
        line->online_version = o ? gt7_record_version(o) : -1;
        if (o)
        {
            rep->carried++;
            if (line->online_version > line->offline_version && line->offline_version >= 0)
                append_name(rep->newer, sizeof(rep->newer), r->name);
        }
        else if (r->flag != GT7_EXTERNAL)
            append_name(rep->kept, sizeof(rep->kept), r->name);
    }
    for (size_t i = 0; i < online->count; i++)
    {
        const char *name = online->items[i].name;
        const gt7_record *r = gt7_find(offline, name);
        int listed = 0;
        for (size_t j = 0; j < i; j++)
            listed |= !strcmp(online->items[j].name, name);
        if ((!r || r->flag == GT7_EXTERNAL) && !listed)
            append_name(rep->dropped, sizeof(rep->dropped), name);
    }

    gt7_records check;
    char why[128] = "";
    if (gt7_parse_offline(buf, at, &check, why, sizeof(why)) || check.count != offline->count || check.end != at)
    {
        if (!why[0])
            snprintf(why, sizeof(why), "record count changed");
        fail(err, errlen, "the new save does not read back: %s", why);
        gt7_records_free(&check);
        free(buf);
        return -1;
    }
    gt7_records_free(&check);
    *out = buf;
    *outlen = at;
    return 0;
}
