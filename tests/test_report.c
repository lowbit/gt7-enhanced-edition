/* SPDX-License-Identifier: GPL-3.0-only
 * The report: what it says, that it stays short, and that nothing about the player gets in. */
#include "career_start.h"
#include "report.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "log_lines.h"

static char dir[] = "/tmp/report-XXXXXX", text[REPORT_SIZE + 1], career[160];

/* Made up: a player, the ids of the player, the console on the network, another game. */
static const char *const secrets[] = {
    "player_one", "Player One", "1a2b3c4d", "0x1a2b3c4d", "439041101", "0123456789abcdef", "192.168.0.44", "10.0.0.7", "CUSA12345", "player@example.com"};

static FILE *open_log(const char *name, const char *mode)
{
    char path[320];
    snprintf(path, sizeof(path), "%s/%s", dir, name);
    FILE *f = fopen(path, mode);
    assert(f);
    return f;
}
static void put(const char *name, const char *lines)
{
    FILE *f = open_log(name, "wb");
    assert(fputs(lines, f) >= 0 && !fclose(f));
}
static int has(const char *part) { return strstr(text, part) != NULL; }
static void none_of_them(void)
{
    for (size_t i = 0; i < sizeof(secrets) / sizeof(*secrets); i++)
        if (has(secrets[i]))
        {
            fprintf(stderr, "%s is in the report:\n%s", secrets[i], text);
            abort();
        }
}

static LaunchCheck check;
static EngineHook hook = {.state = "in", .problem = "", .locked = 1, .matches = 1, .older = -1, .pointers = 1};
static Config config;
static ReportFacts facts(void)
{
    career_start_report(career, sizeof(career));
    return (ReportFacts){.version = "1.0.0", .title = "PPSA01317", .hook = &hook, .overlay = "none", .payloads = "none; other payloads: 4", .firmware = 0x1300, .firmware_known = 1, .stage = "closed: places of GT7 do not fit", .launches = 2,
                         .failed = "This GT7 is not the copy that GT7 EE knows. It was closed to protect your online career",
                         .check = &check, .config = &config, .balance = "Balance: pay rates on\n", .career = career, .dealers = "usual list, GT7 reaches /data, file 183983 bytes", .root = dir};
}
static void write_report(ReportFacts f)
{
    size_t n = report_write(&f, text);
    assert(n == strlen(text) && n <= REPORT_SIZE);
}

static void test_content(void)
{
    check = (LaunchCheck){.version = "01.710.000", .count = 2, .features = {{.name = "Offline Mode", .checked = 700, .wrong = 13, .patched = 38, .address = {0x8ce14c, 0x8ce18d, 3, 4, 5, 6, 7, 8, 9, 10}, .size = {8, 2}, .found = {{0xe9, 0, 1, 2, 3, 4, 5, 0xff}, {0xb0, 1}}}, {.name = "Display units", .checked = 5}}};
    write_report(facts());
    assert(has("Version: 1.0.0\n") && has("Firmware: 13.00\n") && has("Game: PPSA01317 01.710.000\n") && has("Reason: This GT7 is not the copy"));
    assert(has("Places: 705 checked, 692 fit, 13 do not fit\nPatched already: 38 of those that fit\n"));
    assert(!has("SDK version"));
    check.original = 1;
    memcpy(check.sdk, "\x59\x13\x35\x00\x20\x13", SDK_BYTES);
    write_report(facts());
    assert(has("13 do not fit\nSDK version in GT7: 13.20, 591335002013, the code is an original copy's\nPatched already: 38"));
    check.original = 0;
    write_report(facts());
    assert(has("SDK version in GT7: 13.20, 591335002013\nPatched"));
    assert(has("- Offline Mode: 687 of 700 fit, not: 0x8ce14c=e9000102030405ff 0x8ce18d=b001 0x3 0x4 0x5 0x6 0x7 0x8 0x9 0xa 0 0 ...\n") && has("- Display units: 5 of 5 fit\n"));
    assert(has("Turned on: offline_mode ") && has(" clock_fix") && has(" career_check\n") && has("\nDealers: usual list, GT7 reaches /data, file 183983 bytes\n"));
    assert(has("Hook: in, locked, callback found 1 times, pointer 1 times\neboot.bin in a backports folder: none\nOther GT7 payloads: none; other payloads: 4\n") && !has("Address:"));
    ReportFacts f = facts();
    hook = (EngineHook){.state = "out", .problem = "The launch hook could not be set up on this firmware", .repairs = 2, .matches = 0, .older = -1};
    check.base = 0x119d8000;
    f.title = "PPSA01316";
    f.firmware = 0x1422;
    f.firmware_known = 0;
    f.running = -1;
    check.stopped = 1;
    strcpy(check.version, "01.720.000");
    write_report(f);
    assert(has("Firmware: 14.22, not in the tables\n") && has("Game: PPSA01316 01.720.000\n") && has("Address: 0x119d8000\n") && has("GT7 is running: not known\n") && has("could not be read\n"));
    assert(has("Hook: out, put in again 2 times, callback found 0 times, pointer 0 times. The launch hook could not be set up on this firmware\n"));
    assert(!has("Code of GT7"));
    check.code_places = 6;
    check.code_kept = 1;
    write_report(f);
    assert(has("Address: 0x119d8000\nCode of GT7: 0 of 6 places could be read, locked by the PS5 (disc or PS Store copy on firmware 14)\nPlaces: "));
    check.code_kept = 0;
    check.code_read = 6;
    write_report(f);
    assert(has("\nCode of GT7: 6 of 6 places could be read\nPlaces: "));
    hook = (EngineHook){.state = "out", .problem = "", .matches = 2, .older = 1, .pointers = 0};
    write_report(f);
    assert(has("Hook: out, callback found 2 times (1 like 4.00-10.00, 1 like 12.00+), pointer 0 times\n"));
    /* The version comes from the system: only a version gets in. */
    for (const char *const *odd = (const char *const[]){"Player One", "192.168.0.44", "10.0.0.7", "01.7 x", NULL}; *odd; odd++)
    {
        strcpy(check.version, *odd);
        write_report(facts());
        assert(has("Game: PPSA01317 unknown version\n"));
        none_of_them();
    }
    check = (LaunchCheck){0};
    write_report(facts());
    assert(has("version not seen yet") && has("Places: 0 checked"));
}

/* Which settings are on, never which language or flag. */
static void test_settings(void)
{
    char before[REPORT_SIZE + 1];
    config.language = 6;
    config.country = 12;
    write_report(facts());
    assert(has(" language") && has(" flag"));
    strcpy(before, text);
    config.language = 9;
    config.country = 30;
    write_report(facts());
    assert(!strcmp(before, text));
    config = defaults();
}

static void test_startup_log(void)
{
    /* Every text the engine writes gets in ... */
    for (size_t i = 0; i < sizeof(log_lines) / sizeof(*log_lines); i++)
    {
        char line[256], *number = NULL;
        snprintf(line, sizeof(line), "%s", log_lines[i]);
        if ((number = strstr(line, ": # (#)")))
            strcpy(number, ": -14 (0xfffffffffffffff2)");
        put("startup.log", line);
        write_report(facts());
        assert(has(line) && has("(0 more lines"));
        /* ... and with a word more it does not. */
        FILE *f = open_log("startup.log", "ab");
        assert(fputs(" player_one", f) >= 0 && !fclose(f));
        write_report(facts());
        assert(!has(line) && has("(1 more lines"));
        none_of_them();
    }
    put("startup.log", "GT7 Enhanced Edition 1.0.0 main reached; firmware=13000040; web socket listening on 7210\n"
                       "GT7 Enhanced Edition 1.1.0-test1 main reached; firmware=14100039; web socket listening on 7210\n"
                       "Hook: ShellCore size=0x21e4000 table=0x1828c0 size=0x40000\n"
                       "Hook: candidate 0x11190 pointers=1 bytes 554889e541574156 41554154534883ec 1849892fbf180000 004989d64989f4e8 0909090900000000 0000000000000000\n"
                       "Game lookup: pid=94 gai=0 title=PPSA01317 pvs=0 ver=01.710.00 mm=0 base=0x400000 size=0x7158000\n"
                       "Game lookup: pid=94 gai=0 title=PPSA01316 pvs=0 ver=01.710.00 mm=0 base=0x119d8000 size=0x7158000\n"
                       "Resolve: boot fields invalid\nResolve: boot fields invalid\nResolve: boot fields invalid\n"
                       "Icon: registration result 0x80b21104\n");
    write_report(facts());
    assert(has("ShellCore size=0x21e4000 table=0x1828c0") && has("candidate 0x11190 pointers=1 bytes 554889e541574156 ") && has("firmware=13000040") && has("1.1.0-test1 main") && has("title=PPSA01316") && has("size=0x7158000\n") && has("Resolve: boot fields invalid (3 times)\n") && has("0x80b21104\n") && has("(0 more lines"));

    /* The rest never does, also when it looks nearly right. */
    static const char *const frames[] = {
        "%s\n", "User %s signed in\n", "Launch service: listening again %s\n", "%s Launch service: listening again\n", "Launch service: listener lost, errno: %s\n",
        "Launch service: listener lost, errno: 5 (%s)x\n", "Game lookup: pid=94 gai=0 title=%s pvs=0 ver=01.710.00 mm=0 base=0x400000 size=0x7158000\n",
        "Game lookup: pid=94 gai=0 title=PPSA01317 pvs=0 ver=%s mm=0 base=0x400000 size=0x7158000\n", "GT7 Enhanced Edition %s main reached; firmware=13000040; web socket listening on 7210\n",
        "Patch failed: %s could not be written at 0x400000\n", "/user/home/%s/savedata_prospero\n", "\t%s", "Icon: checking installation\r%s\n"};
    for (size_t i = 0; i < sizeof(frames) / sizeof(*frames); i++)
        for (size_t j = 0; j < sizeof(secrets) / sizeof(*secrets); j++)
        {
            char line[320];
            int hex = strspn(secrets[j], "0123456789abcdefx") == strlen(secrets[j]);
            /* The error number is one whatever it looks like: the payload has nothing else for that place. */
            if (hex && strstr(frames[i], "errno: %s"))
                continue;
            snprintf(line, sizeof(line), frames[i], secrets[j]);
            put("startup.log", line);
            write_report(facts());
            none_of_them();
            assert(has("(1 more lines"));
        }
}

/* The most that a search on 14.x writes has room, with what comes from the time before: what fits is at the top of it. */
static void test_search(void)
{
    char lines[8192];
    size_t n = (size_t)snprintf(lines, sizeof(lines), "GT7 Enhanced Edition 1.1.1-test1 main reached; firmware=14400005; web socket listening on 7210\nIcon: checking installation\n"
                                                      "Icon: only on request on this firmware\nBridge: using 4.00-10.00 and 12.00+ signatures\n");
    for (unsigned i = 0; i < 16; i++)
    {
        n += (size_t)snprintf(lines + n, sizeof(lines) - n, "Hook: %s 0x12f46%02x pointers=12 bytes", i < 5 ? "fits 4.00-10.00" : i < 10 ? "fits 12.00+" : "candidate", i);
        for (unsigned j = 0; j < 6; j++)
            n += (size_t)snprintf(lines + n, sizeof(lines) - n, " 554889e5415741%02x", j);
        n += (size_t)snprintf(lines + n, sizeof(lines) - n, "\n%s", i == 9 ? "Hook: ShellCore size=0x22dc000 table=0x1a3f7c8 size=0x30de94\n" : "");
    }
    snprintf(lines + n, sizeof(lines) - n, "Hook: candidates looked at: 32 (0x20)\n");
    put("startup.log", lines);
    put("startup-before.log", lines);
    write_report(facts());
    char *log = strstr(text, "\nLog, last lines (0 more");
    assert(log && strstr(log, "\nHook: fits 4.00-10.00 0x12f4600 pointers=12 bytes 554889e541574100 ") && strstr(log, "\nHook: fits 12.00+ 0x12f4609 ") && strstr(log, "\nHook: candidate 0x12f460f ") && strstr(log, "candidates looked at: 32"));
    put("startup-before.log", "");
}

/* What the payload wrote before the console was started anew: a few lines, only the known ones. */
static void test_log_before(void)
{
    char lines[4096] = "";
    for (int i = 0; i < 60; i++)
        snprintf(lines + strlen(lines), sizeof(lines) - strlen(lines), "Launch: GT7 is at: %d (0x%x)\nplayer_one\n", 1000 + i, 1000 + i);
    put("startup-before.log", lines);
    put("startup.log", "Launch service: listening again\n");
    write_report(facts());
    none_of_them();
    const char *before = strstr(text, "Log of the time before, last lines (60 more"), *after = strstr(text, "\nLog, last lines (0 more");
    assert(before && after && before < after && after - before < 800);
    assert(has("Launch: GT7 is at: 1059 (0x423)\n") && !has("1030 ("));
    put("startup-before.log", "player_one\n");
    write_report(facts());
    assert(!has("time before"));
    put("startup-before.log", "");
}

/* The logs that hold names, ids and places of saves are never read. */
static void test_other_logs(void)
{
    put("startup.log", "Launch service: listening again\n");
    for (const char *const *name = (const char *const[]){"career.log", "mods.log", "config.json", "import-choice.json", NULL}; *name; name++)
    {
        FILE *f = open_log(*name, "wb");
        for (size_t j = 0; j < sizeof(secrets) / sizeof(*secrets); j++)
            fprintf(f, "Launch service: listening again\n%s\n", secrets[j]);
        assert(!fclose(f));
    }
    write_report(facts());
    none_of_them();
    assert(has("listening again\n") && !has("times)") && has("(0 more lines"));
}

/* career-start.log as the payload writes it, with the user in every line. */
static void test_starts(void)
{
    CareerState s = {.step = CAREER_STEP_DONE, .user = 0x1a2b3c4d, .load = CAREER_LOADED, .online = 2, .loaded_ms = 18189, .done_ms = 18302};
    char line[64], stamp[32];
    for (unsigned i = 0; i < 9; i++)
    {
        s.done_ms = 18300 + i;
        career_start_closed();
        career_start_look(500 + (int)i, &s);
    }
    FILE *f = open_log("career-start.log", "rb");
    char all[4096];
    size_t n = fread(all, 1, sizeof(all) - 1, f);
    fclose(f);
    all[n] = 0;
    assert(strstr(all, "user=1a2b3c4d"));
    f = open_log("career-start.log", "ab");
    assert(fputs("2026-12-23 10:00:00 pid=1 player_one\nplayer_one\n", f) >= 0 && !fclose(f));
    write_report(facts());
    none_of_them();
    time_t now = time(NULL);
    strftime(stamp, sizeof(stamp), "%Y-%m-%d", localtime(&now));
    snprintf(line, sizeof(line), "\n%s ", stamp);
    assert(has("Career: loaded load=0x1 online=0x2 import=0") && has(line) && has("step=") && has("ms=18189/0/0/18308"));
    assert(has("ms=18189/0/0/18303") && !has("ms=18189/0/0/18302"));
}

/* Long logs: short all the same, and the newest lines stay. */
static void test_length(void)
{
    FILE *f = open_log("startup.log", "wb");
    for (unsigned i = 0; i < 4000; i++)
        fprintf(f, "Game lookup: pid=%u gai=0 title=PPSA01317 pvs=0 ver=01.710.00 mm=0 base=0x400000 size=0x7158000\nplayer_one %u\n", i, i);
    fputs("Launch service: listening again\n", f);
    fclose(f);
    check = (LaunchCheck){.version = "01.710.000", .count = CHECK_FEATURES};
    for (unsigned i = 0; i < CHECK_FEATURES; i++)
    {
        check.features[i] = (PlaceCheck){.name = "Offline Mode (network waits)", .checked = 999, .wrong = 999};
        for (unsigned j = 0; j < CHECK_ADDRESSES; j++)
        {
            check.features[i].address[j] = 0x7157fff;
            check.features[i].size[j] = CHECK_BYTES;
        }
    }
    config.mask = (1u << PATCH_COUNT) - 1;
    write_report(facts());
    assert(has("Launch service: listening again\n") && has("pid=3999") && !has("pid=3900 "));
    none_of_them();
    check.count = 1;
    write_report(facts());
    assert(has("pid=3975 ") && has("pid=3999 ") && text[strlen(text) - 1] == '\n');
}

int main(void)
{
    assert(mkdtemp(dir));
    career_start_begin(dir);
    config = defaults();
    test_content();
    test_settings();
    test_startup_log();
    test_search();
    test_log_before();
    test_other_logs();
    test_starts();
    test_length();
    char command[64];
    snprintf(command, sizeof(command), "rm -r %s", dir);
    assert(!system(command));
    puts("report: ok");
    return 0;
}
