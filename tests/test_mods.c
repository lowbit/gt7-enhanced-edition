/* SPDX-License-Identifier: GPL-3.0-only
 * Host tests of mods.json: what is accepted, what the limits cut, and that
 * everything the limits allow stays fair. */
#include "../src/mods.c"
#include <assert.h>

static char root[] = "/tmp/gt7ee-mods-XXXXXX";
static char reply[32768];

#define ON "{\"balance_rates\":true,\"balance_events\":true,\"balance_roulette\":true,"
#define TICKET4 "\"roulette\":{\"4\":{\"values\":[100000,200000,500000,1000000,1,2,3,0,1,2,1,1],\"rates\":["

/* A body is only taken with the revision the settings have now. */
static void save(const char *body)
{
    static char with[32768];
    snprintf(with, sizeof(with), "{\"revision\":%u,%s", revision, body + 1);
    assert(mods_save(with) == 0);
    assert(mods_status_json(reply, sizeof(reply)) > 0);
}
static int cut(const char *text)
{
    for (int i = 0; i < config.cut_count && i < CUT_MAX; i++)
        if (!strcmp(config.cut[i], text))
            return 1;
    return 0;
}
static const uint32_t *race(uint32_t id)
{
    for (size_t i = 0; i < RACE_COUNT; i++)
        if (balance_races[i][0] == id)
            return balance_races[i];
    return NULL;
}
static uint32_t raised(void)
{
    uint32_t n = 0;
    for (size_t i = 0; i < RACE_COUNT; i++)
        n += balance_races[i][2] != balance_races[i][1];
    return n;
}
static void check_ticket(int r)
{
    int32_t value_max[ROULETTE_SLOTS], rate_max[ROULETTE_SLOTS];
    int rest = ticket_limits(r, value_max, rate_max), sum = 0;
    for (int s = 0; s < ROULETTE_SLOTS; s++)
    {
        int32_t rate = config.roulette_rate[r][s], value = config.roulette_value[r][s];
        sum += rate;
        assert(rate >= 0 && (s == rest || rate <= rate_max[s]));
        assert(!rate || (value >= slot_min(s) && value <= value_max[s]));
    }
    assert(sum == 100);
}

static void test_rates(void)
{
    save(ON "\"rates\":{\"CustomRace\":2,\"ArcadeSingle\":0.6,\"VS\":1.2}}");
    assert(config.rate[4] == 2 && config.rate[0] == 0.6 && config.rate[5] == 1.2 && !config.cut_count);
    assert(strstr(reply, "\"yours\":2,\"game\":0.6,\"balance\":1.5,\"max\":3,"));
    assert(strstr(reply, "\"cut\":[]}"));
    save(ON "\"rates\":{\"CustomRace\":10,\"ArcadeSingle\":0.1,\"VS\":1e999}}");
    assert(config.rate[4] == 3 && config.rate[0] == 0.6 && config.rate[5] == 1.2 && config.cut_count == 3);
    assert(cut("CustomRace: 10 to 3") && cut("ArcadeSingle: 0.1 to 0.6"));
    assert(strstr(reply, "\"CustomRace: 10 to 3\""));
    assert(mods_save(ON "\"rates\":{\"CustomRace\":-1}}") == -1);
    assert(config.rate[4] == 3); /* a refused body changes nothing */
}

static void test_events(void)
{
    char body[8192], *at = body;
    assert(RACE_COUNT == 272 && raised() == 232);
    assert(race(1001273)[1] == 7000 && race(1001273)[2] == 30000);
    save(ON "\"events\":{\"1001273\":40000,\"1001264\":0}}");
    assert(config.event_count == 1 && config.events[0].first == 40000 && !config.cut_count);
    save(ON "\"events\":{\"1001273\":900000,\"42\":5000}}");
    assert(config.event_count == 1 && config.events[0].first == 60000 && config.cut_count == 2);
    assert(cut("World Circuits 1001273: 900000 to 60000") && cut("World Circuits 42: no such race, left out"));
    save(ON "\"events\":{\"1001273\":1}}");
    assert(config.events[0].first == 7000);
    save(ON "\"events\":{\"1001273\":99999999999999999999999}}");
    assert(config.events[0].first == 60000);
    assert(mods_save(ON "\"events\":{\"1001273\":-1}}") == -1);
    assert(mods_save(ON "\"events\":{\"1001273\":8000,\"1001273\":9000}}") == -1);

    /* A race Balance leaves alone: up to twice the game's prize. Then every
     * race at once, far above the limit. */
    for (size_t i = 0; i < RACE_COUNT; i++)
        if (balance_races[i][1] == balance_races[i][2])
        {
            snprintf(body, sizeof(body), ON "\"events\":{\"%u\":2000000000}}", balance_races[i][0]);
            save(body);
            assert(config.events[0].first == 2 * balance_races[i][1]);
        }
    at += sprintf(at, "%s\"events\":{", ON);
    for (size_t i = 0; i < RACE_COUNT; i++)
        at += sprintf(at, "%s\"%u\":2000000000", i ? "," : "", balance_races[i][0]);
    strcpy(at, "}}");
    save(body);
    assert(config.event_count == RACE_COUNT && config.cut_count == (int)RACE_COUNT);
    assert(strstr(reply, "\"and 240 more\"]}"));
    for (size_t i = 0; i < RACE_COUNT; i++)
        assert(config.events[i].first == 2 * balance_races[i][2]);
}

static void test_tickets(void)
{
    int32_t value_max[ROULETTE_SLOTS], rate_max[ROULETTE_SLOTS];

    /* Balance's own tickets and the game's fit without a cut. */
    for (int own = 0; own < 2; own++)
        for (int r = 0; r < ROULETTE_ROWS; r++)
        {
            char body[1024], *at = body;
            const int32_t *fair = balance_ticket(r);
            if (own && !fair)
                continue;
            for (int part = 0; part < 2; part++)
            {
                at += part ? sprintf(at, "],\"rates\":[") : sprintf(at, "%s\"roulette\":{\"%d\":{\"values\":[", ON, r + 1);
                for (int s = 0; s < ROULETTE_SLOTS; s++)
                    at += sprintf(at, "%s%d", s ? "," : "", own ? fair[part * ROULETTE_SLOTS + s] : roulette_game[r][4 + 2 * s + part]);
            }
            strcpy(at, "]}}}");
            save(body);
            assert(config.roulette_set == 1u << r && !config.cut_count);
            check_ticket(r);
        }

    /* 4 star: only the 100,000 prize is free, so 2,000,000 every time is out. */
    assert(ticket_limits(3, value_max, rate_max) == 0);
    assert(value_max[0] == 200000 && value_max[3] == 2000000 && value_max[4] == 1 && value_max[6] == 3);
    assert(rate_max[0] == 100 && rate_max[3] == 4 && rate_max[6] == 8 && !rate_max[7]);
    save(ON "\"roulette\":{\"4\":{\"values\":[1,1,1,2000000,1,1,1,0,0,0,1,1],\"rates\":[0,0,0,100,0,0,0,0,0,0,0,0]}}}");
    check_ticket(3);
    assert(config.roulette_rate[3][3] == 4 && config.roulette_rate[3][0] == 96 && config.roulette_value[3][0] == 1);
    assert(cut("Ticket 4, prize 4: odds 100% to 4%") && cut("Ticket 4, prize 1: odds now 96%, the rest of 100"));

    /* Everything too large: values too, and a better car group in a lower slot. */
    save(ON "\"roulette\":{\"4\":{\"values\":[99999999999,999999999,1,1,3,2,3,0,1,2,9,1],"
            "\"rates\":[40,10,0,0,10,10,10,0,0,0,10,10]}}}");
    check_ticket(3);
    assert(config.roulette_value[3][0] == 200000 && config.roulette_value[3][1] == 400000);
    assert(config.roulette_value[3][4] == 1 && config.roulette_value[3][10] == 1);
    assert(config.roulette_rate[3][6] == 8 && config.roulette_rate[3][11] == 6 && config.roulette_rate[3][0] == 46);

    /* A sum that is not 100 goes to the smallest prize; one that cannot fit
     * leaves the ticket out, as does a ticket without credit prizes. */
    save(ON TICKET4 "0,0,0,0,0,0,0,0,0,0,0,0]}}}");
    assert(config.roulette_set == 8 && config.roulette_rate[3][0] == 100 && config.roulette_value[3][0] == 100000);
    save(ON TICKET4 "900,900,900,900,900,900,900,900,900,900,900,900]}}}");
    assert(!config.roulette_set && cut("Ticket 4: the odds do not add up to 100, left out"));
    save(ON "\"roulette\":{\"8\":{\"values\":[0,0,0,0,1,2,3,0,0,0,0,0],\"rates\":[0,0,0,0,0,0,100,0,0,0,0,0]}}}");
    assert(!config.roulette_set && config.cut_count == 2);

    assert(mods_save(ON TICKET4 "101,0,0,-1,0,0,0,0,0,0,0,0]}}}") == -1);
    assert(mods_save(ON TICKET4 "100,0,0,0,0,0,0,0,0,0,0]}}}") == -1);
    assert(mods_save(ON "\"roulette\":{\"4\":{\"values\":[0,0,0,0,0,0,0,0,0,0,0,0],\"rates\":[100,0,0,0,0,0,0,0,0,0,0,0]}}}") == -1);
    assert(mods_save(ON "\"roulette\":{\"14\":{}}}") == -1);
}

/* Every ticket pushed to its limits in random ways stays within them. */
static void test_random(void)
{
    srand(1);
    for (int n = 0; n < 200000; n++)
    {
        int r = rand() % ROULETTE_ROWS;
        defaults(&config);
        for (int s = 0; s < ROULETTE_SLOTS; s++)
        {
            config.roulette_rate[r][s] = rand() % 3 ? 0 : rand() % 120;
            config.roulette_value[r][s] = slot_min(s) + (s < CREDIT_SLOTS ? rand() : rand() % 5);
        }
        add_ticket(&config, r);
        if (config.roulette_set)
            check_ticket(r);
    }
}

/* Two pages are open: the one that read the settings before the other one saved is refused. */
static void test_two_pages(void)
{
    char body[200];
    save(ON "\"rates\":{}}");
    uint32_t seen = revision;
    snprintf(body, sizeof(body), "{\"revision\":%u,", seen);
    assert(strstr(reply, body));
    save(ON "\"events\":{\"1001273\":40000}}");
    assert(revision != seen);
    snprintf(body, sizeof(body), "{\"revision\":%u,%s", seen, &(ON "\"rates\":{\"CustomRace\":2}}")[1]);
    assert(mods_save(body) == -3 && mods_save(ON "\"rates\":{\"CustomRace\":2}}") == -3);
    assert(config.event_count == 1 && !config.rate[4]);
    snprintf(body, sizeof(body), "{\"revision\":%u,%s", revision, &(ON "\"rates\":{\"CustomRace\":2},\"events\":{\"1001273\":40000}}")[1]);
    assert(!mods_save(body) && config.event_count == 1 && config.rate[4] == 2);
}

static void put_file(const char *text)
{
    FILE *f = fopen(path_json, "w");
    assert(f && fputs(text, f) >= 0 && !fclose(f));
}
static void test_file(void)
{
    char path[300];
    ModsConfig before;
    save(ON "\"rates\":{\"CustomRace\":2.5},\"events\":{\"1001273\":40000}," TICKET4 "20,20,8,4,12,10,4,0,8,8,3,3]}}}");
    assert(!config.cut_count);
    before = config;
    mods_start(root);
    assert(!memcmp(&before, &config, sizeof(config)));

    /* A file with values above the limits is cut once and written back. */
    put_file(ON "\"rates\":{\"CustomRace\":9}}");
    mods_start(root);
    assert(config.rate[4] == 3 && config.cut_count == 1);
    mods_start(root);
    assert(config.rate[4] == 3 && !config.cut_count);

    /* A file with a typo is kept, not overwritten. */
    put_file(ON "\"events\":{\"1001273\" 40000}}");
    mods_start(root);
    assert(config.balance_events && !config.event_count);
    snprintf(path, sizeof(path), "%s/mods.invalid.json", root);
    assert(!access(path, F_OK) && !access(path_json, F_OK));
    put_file("{}");
    mods_start(root);
    assert(config.balance_rates && !config.event_count);
}

int main(void)
{
    char command[64];
    assert(mkdtemp(root));
    mods_start(root);
    assert(config.balance_rates && config.balance_events && config.balance_roulette && !access(path_json, F_OK));
    test_rates();
    test_events();
    test_tickets();
    test_random();
    test_two_pages();
    test_file();
    snprintf(command, sizeof(command), "rm -rf %s", root);
    assert(!system(command));
    puts("mods: ok");
}
