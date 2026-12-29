/* SPDX-License-Identifier: GPL-3.0-only
 * A newer GT7's career for 1.71, and cars without a style of their own: src/career_convert.c with
 * made-up careers. What has to come out is built on its own by the same maker, without the cars
 * that 1.71 does not have. */
#include "career_convert.h"
#include "made_career.h"

#include <stdio.h>

static const char *phase = "";
#define CHECK(ok) \
    do \
        if (!(ok)) \
        { \
            fprintf(stderr, "FAIL (%s) line %d: %s\n", phase, __LINE__, #ok); \
            exit(1); \
        } \
    while (0)

#define KNOWN(i) (uint32_t[]){3503, 1470, 3452, 3383, 3370, 2026, 1523, 1778, 3356, 379}[i]
#define NEW 60001 /* no car of 1.71 */

static gt7_records parse(const bytes *b)
{
    gt7_records r;
    CHECK(gt7_parse_memory(b->data, b->len, NULL, &r) > 5 && !r.cut);
    return r;
}
/* The same names with the same bodies; the records that 1.71 does not have aside. */
static int equal(const gt7_records *have, const gt7_records *want)
{
    for (size_t i = 0; i < want->count; i++)
    {
        const gt7_record *a = gt7_find(have, want->items[i].name), *b = &want->items[i];
        if (!a || a->size != b->size || memcmp(a->body, b->body, b->size))
        {
            size_t at = 0;
            while (a && at < a->size && at < b->size && a->body[at] == b->body[at])
                at++;
            fprintf(stderr, "%s differs from byte %zx on, %u and %u bytes\n", b->name, at, a ? a->size : 0, b->size);
            return 0;
        }
    }
    return 1;
}

static int made_from_nothing(const gt7_fit *f)
{
    return !f->newer[0] && !f->made_count && !f->cars_out && !f->books_out && !f->level_from && !f->styles_first && !f->styles_plain;
}

/* The career as a newer GT7 wrote it becomes the one that 1.71 would have written. */
static void converts(const full_career *c, const made_versions *v)
{
    bytes from = full_memory(c, v, 1, 0), to = full_memory(c, &versions_171, 0, 0), before = {0};
    put(&before, from.data, from.len);
    gt7_records have = parse(&from), want = parse(&to);
    gt7_fit fit;
    char err[200] = "", list[200];
    unsigned out = 0;
    for (unsigned i = 0; i < c->count; i++)
        out += !!c->cars[i].out;
    int rc = gt7_fit_career(&have, NULL, &fit, err, sizeof(err));
    if (rc)
        fprintf(stderr, "refused: %s\n", err);
    CHECK(!rc && equal(&have, &want));
    CHECK(fit.newer[0] && fit.cars == c->count - out && fit.cars_out == out && fit.books_out == c->books_out);
    CHECK(fit.level_from == (c->level > 70 ? c->level : 0) && !fit.styles_first && !fit.styles_plain);
    gt7_too_new(&have, list, sizeof(list));
    CHECK(!list[0] && from.len == before.len && !memcmp(from.data, before.data, from.len)); /* what was read stays as it is */
    gt7_records_free(&have);
    /* The result is one that 1.71 wrote: nothing more to do. */
    have = parse(&to);
    gt7_fit_free(&fit);
    CHECK(!gt7_fit_career(&have, NULL, &fit, err, sizeof(err)) && made_from_nothing(&fit) && equal(&have, &want));
    CHECK(fit.cars == c->count - out);
    gt7_records_free(&have);
    gt7_records_free(&want);
    free(from.data);
    free(to.data);
    free(before.data);
}
/* It is not taken, and the reason names this record. */
static void refused(const bytes *b, const char *name)
{
    gt7_records r = parse(b);
    gt7_fit fit;
    char err[200] = "";
    CHECK(gt7_fit_career(&r, NULL, &fit, err, sizeof(err)) == -1);
    if (!strstr(err, name))
        fprintf(stderr, "%s, not %s\n", err, name);
    CHECK(strstr(err, name));
    gt7_fit_free(&fit);
    gt7_records_free(&r);
}

/* Some cars, a few of them unknown: gaps in the garage, styles in another order. */
static unsigned make_cars(made_car *cars, unsigned count, uint32_t seed, unsigned out_of_10)
{
    unsigned left = 0, place = 0;
    for (unsigned i = 0; i < count; i++)
    {
        seed = seed * 1103515245u + 12345u;
        const int out = (seed >> 16) % 10 < out_of_10;
        place += 1 + ((seed >> 20) % 8 == 0);
        cars[i] = (made_car){out ? NEW + i % 5 : KNOWN(i % 10), place - 1, (count - 1 - i) * 2 + 1, out};
        left += !out;
    }
    return left;
}

static void test_careers(void)
{
    static made_car cars[300];
    phase = "all kinds of careers";
    for (uint32_t seed = 1; seed <= 400; seed++)
    {
        const unsigned count = 1 + seed * 7 % (seed % 40 ? 25 : 300);
        if (!make_cars(cars, count, seed, seed % 5))
            continue;
        const full_career c = {seed, cars, count, seed % count, 1 + seed % 90, seed % 4};
        converts(&c, &versions_173);
    }
}

static void test_places(void)
{
    static const char *const outs[] = {"a....", "....a", "..a..", "aa...", "...aa", "a.a.a", "aaaa.", ".aaaa", "....."};
    phase = "cars that go out";
    for (unsigned i = 0; i < sizeof(outs) / sizeof(outs[0]); i++)
        for (unsigned current = 0; current < 5; current++)
        {
            made_car cars[5];
            for (unsigned k = 0; k < 5; k++)
                cars[k] = (made_car){outs[i][k] == 'a' ? NEW + k : KNOWN(k), k, k, outs[i][k] == 'a'};
            const full_career c = {50 + i, cars, 5, current, 90, 1};
            converts(&c, &versions_173);
        }
    phase = "no car is left";
    made_car one = {NEW, 0, 0, 1};
    bytes b = full_memory(&(full_career){9, &one, 1, 0, 5, 0}, &versions_173, 1, 0);
    refused(&b, "GARAGE");
    free(b.data);
}

static made_car plain_cars[4] = {{3503, 0, 0, 0}, {NEW, 1, 1, 1}, {1470, 2, 2, 0}, {3452, 5, 3, 0}};
static const full_career plain_career = {21, plain_cars, 4, 0, 90, 1};

static void test_versions(void)
{
    /* Each record alone, and every version between 1.71's and the newest one seen. */
    static const struct
    {
        const char *name;
        size_t at;
    } parts[] = {{"PROGRESS", offsetof(made_versions, progress)}, {"GAMECTX", offsetof(made_versions, context)}, {"GMSTATS", offsetof(made_versions, stats)},
                 {"MLSTNACV", offsetof(made_versions, music)}, {"OPTION", offsetof(made_versions, option)}, {"RACEASST", offsetof(made_versions, racing)},
                 {"CARDICIV", offsetof(made_versions, seen)}};
    phase = "versions";
    for (size_t i = 0; i < sizeof(parts) / sizeof(parts[0]); i++)
    {
        const unsigned own = *(const unsigned *)((const char *)&versions_171 + parts[i].at), newest = *(const unsigned *)((const char *)&versions_173 + parts[i].at);
        for (unsigned version = own + 1; version <= newest + 1; version++)
        {
            made_versions v = versions_171;
            *(unsigned *)((char *)&v + parts[i].at) = version;
            if (version <= newest)
            {
                full_career c = plain_career;
                c.level = v.progress > versions_171.progress ? 90 : 70; /* 1.71 goes no higher */
                converts(&c, &v);
                continue;
            }
            bytes b = full_memory(&plain_career, &v, 1, 0);
            refused(&b, parts[i].name); /* nobody has seen one */
            free(b.data);
        }
    }
    /* A 15 of the statistics with the four bytes in the middle, too. */
    bytes from = {0}, stats = full_stats(&plain_career, 15, 1, 1), want = full_stats(&plain_career, 14, 0, 0);
    bytes rest = full_memory(&plain_career, &versions_171, 1, 0);
    gt7_records r = parse(&rest);
    for (size_t i = 0; i < r.count; i++)
        if (strcmp(r.items[i].name, "GMSTATS"))
            put(&from, rest.data + r.items[i].offset, 12 + r.items[i].size);
    gt7_records_free(&r);
    put_memory(&from, "GMSTATS", stats);
    r = parse(&from);
    gt7_fit fit;
    CHECK(!gt7_fit_career(&r, NULL, &fit, NULL, 0));
    const gt7_record *made = gt7_find(&r, "GMSTATS");
    CHECK(made->size == want.len && !memcmp(made->body, want.data, want.len));
    gt7_fit_free(&fit);
    gt7_records_free(&r);
    free(from.data);
    free(rest.data);
    free(want.data);

    phase = "another record that is newer";
    static const char *const others[] = {"QUEST", "GARAGE", "STYLEIV", "STGDBK", "EVTRECIV", "STOCKPIV"};
    for (size_t i = 0; i < sizeof(others) / sizeof(others[0]); i++)
        for (int both = 0; both < 2; both++)
        {
            bytes b = full_memory(&plain_career, both ? &versions_173 : &versions_171, 1, 0);
            r = parse(&b);
            b.data[gt7_find(&r, others[i])->offset + 12 + 5] = 9;
            gt7_records_free(&r);
            refused(&b, others[i]);
            free(b.data);
        }
}

/* One of the seven records in a newer save, with another body. */
static bytes with_body(const bytes *b, const char *name, const uint8_t *body, size_t size)
{
    bytes out = {0};
    gt7_records r = parse(b);
    for (size_t i = 0; i < r.count; i++)
        if (strcmp(r.items[i].name, name))
            put(&out, b->data + r.items[i].offset, 12 + r.items[i].size);
    gt7_records_free(&r);
    bytes one = {0};
    put(&one, body, size);
    put_memory(&out, name, one);
    return out;
}

static const char *const touched[] = {"PROGRESS", "GAMECTX", "GMSTATS", "MLSTNACV", "OPTION", "RACEASST", "CARDICIV", "GARAGE", "STYLEIV", "STGDBK", "CARCOLIV", "STOCKPIV", "CUSSTSIV", "BCWLIV", "LCWLIV", "UCWLIV", "GIFTIV", "LCLRKG"};

static void test_cuts(void)
{
    phase = "cut records";
    bytes whole = full_memory(&plain_career, &versions_173, 1, 0), right = full_memory(&plain_career, &versions_171, 0, 0);
    gt7_records r = parse(&whole), want = parse(&right);
    unsigned good = 0, bad = 0;
    for (size_t i = 0; i < sizeof(touched) / sizeof(touched[0]); i++)
    {
        const gt7_record *rec = gt7_find(&r, touched[i]);
        for (size_t size = 46; size < rec->size; size++)
        {
            uint8_t *body = malloc(size); /* its end is the end of the memory: address sanitizer looks at it */
            memcpy(body, rec->body, size);
            gt7_records cut = parse(&whole);
            gt7_fit fit;
            gt7_record *it = (gt7_record *)gt7_find(&cut, touched[i]);
            it->body = body;
            it->size = (uint32_t)size;
            /* Only bytes that 1.71 does not read may be missing. */
            if (!gt7_fit_career(&cut, NULL, &fit, NULL, 0))
            {
                CHECK(equal(&cut, &want) && (i < 6 || !strcmp(touched[i], "LCLRKG")));
                good++;
            }
            else
                bad++;
            gt7_fit_free(&fit);
            gt7_records_free(&cut);
            free(body);
        }
    }
    CHECK(good && good < 7 * 50 && bad > 5000);
    gt7_records_free(&r);
    gt7_records_free(&want);
    free(whole.data);
    free(right.data);
}

static void test_random_changes(void)
{
    phase = "random changes";
    bytes whole = full_memory(&plain_career, &versions_173, 1, 0);
    gt7_records r = parse(&whole);
    uint32_t seed = 5;
    unsigned taken = 0;
    for (unsigned n = 0; n < 15000; n++)
    {
        seed = seed * 1103515245u + 12345u;
        const gt7_record *rec = gt7_find(&r, touched[(seed >> 16) % (sizeof(touched) / sizeof(touched[0]))]);
        uint8_t *body = malloc(rec->size);
        memcpy(body, rec->body, rec->size);
        for (unsigned k = 0; k <= n % 3; k++)
        {
            seed = seed * 1103515245u + 12345u;
            const size_t at = 6 + (seed >> 8) % (rec->size - 6);
            seed = seed * 1103515245u + 12345u;
            body[at] = n % 5 ? (uint8_t)(seed >> 16) : 0xff;
        }
        gt7_records some = parse(&whole);
        gt7_fit fit;
        ((gt7_record *)gt7_find(&some, rec->name))->body = body;
        if (!gt7_fit_career(&some, NULL, &fit, NULL, 0))
        {
            char list[200];
            gt7_too_new(&some, list, sizeof(list));
            CHECK(!list[0] && fit.cars && fit.cars + fit.cars_out == 4);
            taken++;
        }
        gt7_fit_free(&fit);
        gt7_records_free(&some);
        free(body);
    }
    CHECK(taken > 4000 && taken < 15000);
    gt7_records_free(&r);
    free(whole.data);
}

/* The style that a car has now: code and size, checked against the numbers. */
static const uint8_t *style_now(const gt7_records *r, unsigned number, size_t *size)
{
    const uint8_t *b = gt7_find(r, "STYLEIV")->body, *at = b + 48;
    const unsigned count = (unsigned)(at[0] << 8 | at[1]);
    const uint8_t *block = at + 2 + 2 * count;
    for (unsigned i = 0; i < count; i++)
    {
        *size = (size_t)(block[12] << 8 | block[13]);
        if ((unsigned)(at[2 + 2 * i] << 8 | at[3 + 2 * i]) == number)
            return block;
        block += *size;
    }
    return NULL;
}
static uint32_t code_at(const uint8_t *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }

static void test_styles(void)
{
    /* The online save at first: four cars. Then offline play sold the second car, bought another one
     * and wrote its styles into the online save; the online cars are the old ones. */
    static const made_car first_cars[] = {{3503, 0, 0, 0}, {1470, 1, 1, 0}, {3452, 2, 2, 0}, {3383, 3, 3, 0}}, later_cars[] = {{3503, 0, 0, 0}, {2026, 1, 1, 0}, {3452, 2, 2, 0}};
    const full_career first = {31, first_cars, 4, 0, 30, 0}, later = {32, later_cars, 3, 0, 30, 0};
    char err[200];
    gt7_fit fit;
    size_t size, old_size;
    for (int newer = 0; newer < 2; newer++)
    {
        const made_versions *v = newer ? &versions_173 : &versions_171;
        phase = newer ? "styles, newer save" : "styles";
        bytes a = full_memory(&first, v, 1, 0), styles = full_styles(&later, 1), old = full_memory(&first, &versions_171, 1, 0);
        bytes b = with_body(&a, "STYLEIV", styles.data, styles.len);
        gt7_records mixed = parse(&b), kept = parse(&old), before = parse(&b);
        /* From the first copy where the car is the same one. */
        CHECK(!gt7_fit_career(&mixed, &kept, &fit, err, sizeof(err)) && fit.styles_first == 2 && !fit.styles_plain && fit.cars == 4 && !fit.cars_out);
        for (unsigned i = 0; i < 4; i++)
        {
            const uint8_t *now = style_now(&mixed, i, &size), *own = style_now(i == 1 || i == 3 ? &kept : &before, i, &old_size);
            CHECK(now && own && size == old_size && !memcmp(now, own, size) && code_at(now + 0x37) == first_cars[i].code);
        }
        for (size_t i = 0; !newer && i < before.count; i++)
            if (strcmp(before.items[i].name, "STYLEIV")) /* nothing else is touched */
                CHECK(gt7_find(&mixed, before.items[i].name)->body == before.items[i].body);
        gt7_fit_free(&fit);
        gt7_records_free(&mixed);
        /* A plain one without the first copy, and when that has another car there. */
        for (int other = 0; other < 2; other++)
        {
            const full_career strange = {33, first_cars, 4, 0, 30, 0};
            bytes c = full_memory(&strange, &versions_171, 1, 0);
            gt7_records copy = parse(&c);
            if (other) /* the same codes, but cars that were bought at another time */
                for (unsigned i = 0; i < 4; i++)
                {
                    uint8_t *garage = (uint8_t *)gt7_find(&copy, "GARAGE")->body + 0x60 + 2 + 8;
                    for (unsigned k = 0; k < i; k++)
                        garage += (size_t)(garage[12] << 8 | garage[13]);
                    garage[0x3a]++;
                }
            mixed = parse(&b);
            CHECK(!gt7_fit_career(&mixed, other ? &copy : NULL, &fit, err, sizeof(err)) && !fit.styles_first && fit.styles_plain == 2);
            for (unsigned i = 1; i < 4; i += 2)
            {
                const uint8_t *now = style_now(&mixed, i, &size);
                CHECK(now && size == 352 && !memcmp(now, "STIT\0\13", 6) && code_at(now + 0x37) == first_cars[i].code && code_at(now + 0xf5) == first_cars[i].code);
                CHECK(!memcmp(now + 0x42, "\7default", 8));
            }
            gt7_fit_free(&fit);
            gt7_records_free(&mixed);
            gt7_records_free(&copy);
            free(c.data);
        }
        /* Nor from the first copy of another career, in which these numbers belong to other models. */
        static const made_car others[] = {{3503, 0, 0, 0}, {2026, 1, 1, 0}, {3452, 2, 2, 0}, {379, 3, 3, 0}};
        bytes o = full_memory(&(full_career){31, others, 4, 0, 30, 0}, &versions_171, 1, 0);
        gt7_records another = parse(&o);
        mixed = parse(&b);
        CHECK(!gt7_fit_career(&mixed, &another, &fit, err, sizeof(err)) && !fit.styles_first && fit.styles_plain == 2);
        gt7_fit_free(&fit);
        gt7_records_free(&mixed);
        gt7_records_free(&another);
        free(o.data);
        gt7_records_free(&kept);
        gt7_records_free(&before);
        free(b.data);

        /* Two cars with one number: the second cannot get another one. A newer save is refused, one of 1.71 goes as it always went. */
        phase = "two cars with one style";
        made_car twice[] = {{3503, 0, 0, 0}, {1470, 1, 0, 0}};
        bytes d = full_memory(&(full_career){34, twice, 2, 0, 30, 0}, v, 1, 0);
        twice[1].style = 1;
        bytes one = full_styles(&(full_career){34, twice, 1, 0, 30, 0}, 1), e = with_body(&d, "STYLEIV", one.data, one.len);
        mixed = parse(&e);
        const uint8_t *was = gt7_find(&mixed, "STYLEIV")->body;
        CHECK(gt7_fit_career(&mixed, NULL, &fit, err, sizeof(err)) == (newer ? -1 : 0));
        CHECK(newer ? !!strstr(err, "STYLEIV") : gt7_find(&mixed, "STYLEIV")->body == was && !fit.styles_plain && !fit.styles_first);
        gt7_fit_free(&fit);
        gt7_records_free(&mixed);
        free(d.data);
        free(e.data);
        free(one.data);
        free(a.data);
        free(old.data);
        free(styles.data);
    }
}

/* Records that are not what their name says, or hold more than they count. */
static void test_not_right(void)
{
    static const uint8_t huge[8] = {0x20}; /* times eight bytes: nothing, in 64 bits */
    phase = "records that do not add up";
    bytes whole = full_memory(&plain_career, &versions_173, 1, 0);
    gt7_records r = parse(&whole);
    for (size_t i = 0; i < sizeof(touched) / sizeof(touched[0]); i++)
    {
        const gt7_record *rec = gt7_find(&r, touched[i]);
        uint8_t *body = calloc(1, rec->size + 16);
        memcpy(body, rec->body, rec->size);
        if (i < 6 || !strcmp(touched[i], "CARDICIV"))
        {
            body[0] ^= 1;
            bytes b = with_body(&whole, touched[i], body, rec->size);
            refused(&b, touched[i]);
            free(b.data);
            body[0] ^= 1;
        }
        if (i >= 6)
        {
            bytes b = with_body(&whole, touched[i], body, rec->size + 16);
            refused(&b, !strcmp(touched[i], "STYLEIV") || !strcmp(touched[i], "STGDBK") ? "GARAGE" : touched[i]);
            free(b.data);
        }
        if (!strcmp(touched[i], "GAMECTX"))
        {
            memcpy(body + 0x83, huge, 8);
            bytes b = with_body(&whole, touched[i], body, rec->size);
            refused(&b, touched[i]);
            free(b.data);
        }
        free(body);
    }
    gt7_records_free(&r);
    free(whole.data);
}

/* A save of 1.71 that is laid out in a way nobody knows goes the old way. */
static void test_unknown(void)
{
    phase = "save of 1.71 with a garage nobody knows";
    static const made_career c = {.seed = 4, .cars = 7};
    bytes b = made_memory(&c, 1);
    gt7_records r = parse(&b), before = parse(&b);
    gt7_fit fit;
    CHECK(!gt7_fit_career(&r, NULL, &fit, NULL, 0) && made_from_nothing(&fit) && !fit.cars && equal(&r, &before));
    gt7_records_free(&r);
    gt7_records_free(&before);
    free(b.data);
    b = made_offline(&c); /* an offline save, too */
    CHECK(!gt7_parse_offline(b.data, b.len, &r, NULL, 0) && !gt7_fit_career(&r, NULL, &fit, NULL, 0) && made_from_nothing(&fit));
    gt7_records_free(&r);
    free(b.data);
}

int main(void)
{
    test_careers();
    test_places();
    test_versions();
    test_cuts();
    test_random_changes();
    test_styles();
    test_not_right();
    test_unknown();
    puts("careers of a newer GT7: converted, or refused");
    return 0;
}
