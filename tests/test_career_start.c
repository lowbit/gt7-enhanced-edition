/* SPDX-License-Identifier: GPL-3.0-only
 * The payload's side of the career check: remembered choices, messages, when GT7 is closed. */
#include "career_start.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

extern char career_start_message[256];
static char dir[] = "/tmp/career-start-XXXXXX";

static int told(const char *part)
{
    int found = strstr(career_start_message, part) != NULL;
    career_start_message[0] = 0;
    return found;
}
static void put(const char *text)
{
    char path[320];
    snprintf(path, sizeof(path), "%s/import-choice.json", dir);
    FILE *f = fopen(path, "wb");
    assert(f && fputs(text, f) >= 0 && !fclose(f));
}
static unsigned users(uint32_t *first)
{
    CareerChoices choices;
    const uint32_t *all = choices.users;
    unsigned n = 0;
    career_start_choices(1, &choices);
    assert(!choices.import_users);
    assert(!choices.anyway_user && !choices.anyway_records);
    while (n < CAREER_USERS && all[n])
        n++;
    assert(choices.new_users == (1u << n) - 1 && !choices.had_users && !choices.restore_users);
    for (unsigned i = n; i < CAREER_USERS; i++)
        assert(!all[i]);
    *first = all[0];
    return n;
}

/* Chosen on the page: import at the next starts, or a new career. */
static unsigned imports(uint32_t *first)
{
    CareerChoices choices;
    career_start_choices(1, &choices);
    *first = choices.users[0];
    unsigned n = 0;
    while (choices.import_users >> n & 1)
        assert(choices.users[n++]);
    assert(!(choices.import_users >> n));
    return n;
}
static void test_page_choices(void)
{
    const uint32_t me = 0x1a2b3c4d, other = 0x22222222;
    CareerChoices c;
    char json[1024], path[320];
    uint32_t first;
    CareerState s = {.step = CAREER_STEP_DONE, .user = me, .load = CAREER_NOT_FOUND, .online = 2, .answer = CAREER_ANSWER_IMPORT, .import = CAREER_IMPORTED};
    assert(!career_start_ask_again("") && !career_start_new("user=22222222") && career_start_new("user=2") == -1 && career_start_new("") == -1);
    assert(!career_start_import(me) && career_start_import(0) == -1);
    career_start_choices(1, &c);
    assert(c.import_users == 1 && c.new_users == 2 && c.users[0] == me && c.users[1] == other && !c.users[2]);
    career_start_begin(dir); /* also after a restart */
    assert(imports(&first) == 1 && first == me);
    assert(career_start_json(1, json, sizeof(json)) > 0 && strstr(json, "\"import_next\":[\"1a2b3c4d\"],\"new_career\":[\"22222222\"]"));
    /* Kept until the career is in an offline save: this one was not saved yet. */
    snprintf(path, sizeof(path), "mkdir -p %s/career/online-original", dir);
    assert(!system(path));
    assert(!career_started_over(me, 0) && !career_start_look(400, &s) && told("imported") && imports(&first) == 1);
    /* No offline save was found: the save code hears of it, once. */
    assert(career_started_over(me, 0) && career_started_over(me, 1) && !career_started_over(me, 0) && !career_started_over(other, 0));
    assert(!career_start_look(400, &s) && !career_started_over(me, 0));
    s = (CareerState){.step = CAREER_STEP_FAILED, .user = me, .load = CAREER_NOT_FOUND, .online = 2, .import = CAREER_IMPORT_MISSING + 37, .answer = CAREER_ANSWER_IMPORT};
    assert(!career_start_look(401, &s) && imports(&first) == 1 && strstr(career_start_message, "Change your choice") && told("menu books (QUEST) is missing"));
    s = (CareerState){.step = CAREER_STEP_DONE, .user = other, .load = CAREER_LOADED, .online = 2};
    assert(!career_start_look(402, &s) && imports(&first) == 1);
    s.user = me;
    assert(!career_start_look(403, &s) && !imports(&first) && first == other);
    s.online = 0;
    assert(!career_start_look(410, &s) && told("liveries, driver and styles"));
    s.online = CAREER_ONLINE_NO_FILES; /* never played online: nothing to say */
    assert(!career_start_look(411, &s) && !told("GT7"));
    career_start_begin(dir);
    assert(!imports(&first));
    /* One choice for a user: the last. */
    assert(!career_start_import(other) && imports(&first) == 1 && first == other && !career_start_new("user=22222222") && users(&first) == 1);
    assert(!career_start_import(other) && !career_start_ask_again("user=22222222") && !users(&first) && !first);
    s = (CareerState){.step = CAREER_STEP_DONE, .user = me, .load = CAREER_NOT_FOUND, .online = 2, .answer = CAREER_ANSWER_NEW};
    assert(!career_start_look(404, &s) && told("still import"));
    /* Liveries, driver and styles are read last: a failure there is not one of the career. */
    s.online = 1;
    career_start_message[0] = 0;
    assert(!career_start_look(405, &s) && told("not saved until the next start"));
    assert(career_start_json(1, json, sizeof(json)) > 0 && strstr(json, "\"result\":\"new_career\""));
    s = (CareerState){.step = CAREER_STEP_DONE, .user = other, .load = CAREER_NOT_FOUND, .online = 2};
    assert(!career_start_look(406, &s) && told("no career in the online save"));
    /* The online save broke off: not offered, and said each time. Nothing is remembered, so that a whole one is offered. */
    s.import = CAREER_IMPORT_BROKEN;
    assert(!career_start_look(407, &s) && strstr(career_start_message, "broke off: its end is missing. It was not imported") && told("This is a new one"));
    assert(career_start_json(1, json, sizeof(json)) > 0 && strstr(json, "\"result\":\"online_broken\"") && strstr(json, "\"new_career\":[\"1a2b3c4d\"]"));
    s.answer = CAREER_ANSWER_GO_ON; /* the same after the message that the offline save is gone */
    assert(!career_start_look(412, &s) && told("broke off: its end is missing. It was not imported"));
    assert(career_start_json(1, json, sizeof(json)) > 0 && strstr(json, "\"result\":\"online_broken\""));
    s.answer = CAREER_ANSWER_NONE;
    s.load = CAREER_LOADED; /* the scripts load again: the career that was begun */
    assert(!career_start_look(408, &s) && !told("GT7") && career_start_json(1, json, sizeof(json)) > 0 && strstr(json, "\"result\":\"loaded\""));
    /* The import was chosen before: GT7 closes, and the choice can be changed. */
    assert(!career_start_import(other));
    s = (CareerState){.step = CAREER_STEP_CLOSE, .user = other, .load = CAREER_NOT_FOUND, .online = 2, .answer = CAREER_ANSWER_IMPORT, .import = CAREER_IMPORT_BROKEN};
    assert(career_start_look(409, &s) && strstr(career_start_message, "broke off: its end is missing. It was not imported and stays as it is") && told("Change your choice"));
    assert(career_start_json(1, json, sizeof(json)) > 0 && strstr(json, "\"result\":\"import_failed\"") && strstr(json, "\"import\":\"0x400\""));
    assert(imports(&first) == 1 && first == other);
    /* A newer GT7 wrote it. Chosen before: GT7 closes once and says why, then the choice is gone. */
    s.step = CAREER_STEP_IMPORTING;
    s.import = 0;
    assert(!career_start_look(413, &s) && !told("GT7"));
    s.step = CAREER_STEP_FAILED;
    s.import = CAREER_IMPORT_TOO_NEW + 14;
    assert(!career_start_look(413, &s) && strstr(career_start_message, "newer version of GT7 (record 14). Nothing was changed.") && told("The next start begins a new career.") && !imports(&first));
    s.step = CAREER_STEP_CLOSE;
    assert(career_start_look(413, &s) && !told("GT7"));
    career_start_begin(dir); /* also after a restart */
    assert(!imports(&first) && users(&first) == 1 && first == me);
    /* Then, and without a choice: not offered, a new career, and why. */
    for (int gone = 0; gone < 2; gone++)
    {
        s = (CareerState){.step = CAREER_STEP_DONE, .user = other, .load = CAREER_NOT_FOUND, .online = 2, .answer = gone ? CAREER_ANSWER_GO_ON : CAREER_ANSWER_NONE, .import = CAREER_IMPORT_TOO_NEW + 14};
        assert(!career_start_look(414 + gone, &s) && strstr(career_start_message, "newer version of GT7, so this is a new career") && told("then import on the GT7 EE page"));
        assert(career_start_json(1, json, sizeof(json)) > 0 && strstr(json, "\"result\":\"online_newer\"") && users(&first) == 1 && first == me);
    }
    /* Only liveries, driver or styles are newer: no word of an online save that could not be read. */
    for (int loaded = 0; loaded < 2; loaded++)
    {
        s = (CareerState){.step = CAREER_STEP_DONE, .user = other, .load = loaded ? CAREER_LOADED : CAREER_NOT_FOUND, .online = CAREER_ONLINE_NEWER};
        assert(!career_start_look(416 + loaded, &s) && strstr(career_start_message, "come from a newer version of GT7") && told("they stay as they are"));
        assert(career_start_json(1, json, sizeof(json)) > 0 && strstr(json, loaded ? "\"result\":\"loaded\"" : "\"result\":\"new_career\""));
    }
    career_start_ask_again("");
}

static uint64_t allowed(int pid, uint32_t *user)
{
    CareerChoices choices;
    career_start_choices(pid, &choices);
    *user = choices.anyway_user;
    return choices.anyway_records;
}
/* Start anyway: one start of one user, never by itself. */
static void test_anyway(void)
{
    const uint32_t me = 0x1a2b3c4d, other = 0x22222222, garage = CAREER_READ_ERROR(CAREER_READ_REFUSED, 16);
    const uint32_t quest = CAREER_READ_ERROR(CAREER_READ_MISSING, 37);
    char words[CAREER_WORDS], json[1024];
    uint32_t user;
    CareerState s = {.step = CAREER_STEP_FAILED, .user = me, .load = garage};
    assert(!career_start_look(200, &s) && told("cars (GARAGE)"));
    assert(career_start_refused(me, words) == garage && !strcmp(words, "cars (GARAGE)"));
    assert(!career_start_refused(other, words) && !career_start_refused(0, words));
    assert(career_start_json(1, json, sizeof(json)) > 0 && strstr(json, "\"refused\":\"cars (GARAGE)\"}") && strstr(json, "\"anyway\":\"\",\"without\":\"\"}"));
    assert(!allowed(200, &user) && !user); /* asking changes nothing */
    assert(career_start_allow(other, garage) == -1 && career_start_allow(me, quest) == -1 && !allowed(200, &user));
    assert(!career_start_allow(me, garage));
    assert(career_start_json(1, json, sizeof(json)) > 0 && strstr(json, "\"anyway\":\"1a2b3c4d\""));
    /* Both launch attempts of one GT7 get the same. Another user's start does not use it up. */
    assert(allowed(201, &user) == 1ull << 16 && user == me && allowed(201, &user) == 1ull << 16);
    /* A GT7 that has it uses it up, so it is not shown as waiting any more. */
    assert(career_start_json(1, json, sizeof(json)) > 0 && strstr(json, "\"anyway\":\"\",\"without\":\"\"}"));
    s = (CareerState){.step = CAREER_STEP_LOADING, .user = other};
    career_start_look(201, &s);
    s = (CareerState){.step = CAREER_STEP_DONE, .user = other, .load = CAREER_LOADED, .online = 2};
    assert(!career_start_look(201, &s) && !told("GT7"));
    assert(career_start_json(1, json, sizeof(json)) > 0 && strstr(json, "\"anyway\":\"1a2b3c4d\",\"without\":\"cars (GARAGE)\"}"));
    assert(allowed(202, &user) == 1ull << 16 && user == me);
    /* The next record is refused: the second permission covers both. */
    s = (CareerState){.step = CAREER_STEP_FAILED, .user = me, .load = quest};
    assert(!career_start_look(202, &s) && told("menu books (QUEST)") && !allowed(203, &user) && !user);
    assert(!career_start_allow(me, quest) && allowed(204, &user) == (1ull << 16 | 1ull << 37));
    s = (CareerState){.step = CAREER_STEP_DONE, .user = me, .load = CAREER_LOADED, .online = 2};
    assert(!career_start_look(204, &s) && told("without the part") && !allowed(205, &user) && !user);
    assert(career_start_allow(me, quest) == -1);
    /* Given to a GT7 that nobody saw loading: used up too. */
    s = (CareerState){.step = CAREER_STEP_CLOSE, .user = me, .load = garage};
    assert(career_start_look(206, &s) && told("cars") && !career_start_allow(me, garage));
    assert(allowed(207, &user) && !allowed(208, &user) && !user);
    /* The watch thread sees the new GT7 before its choices are asked for. */
    assert(!career_start_allow(me, garage));
    s = (CareerState){0};
    assert(!career_start_look(210, &s) && allowed(210, &user) == 1ull << 16);
    s = (CareerState){.step = CAREER_STEP_FAILED, .user = me, .load = quest};
    assert(!career_start_look(210, &s) && !career_start_allow(me, quest));
    assert(career_start_json(1, json, sizeof(json)) > 0 && strstr(json, "\"without\":\"cars (GARAGE), menu books (QUEST)\"}")); /* the whole loss */
    assert(allowed(211, &user) == (1ull << 16 | 1ull << 37) && !allowed(212, &user));
    /* Another save took the place of this one: the refusal and the permission were for the old one. */
    s = (CareerState){.step = CAREER_STEP_CLOSE, .user = me, .load = garage};
    assert(career_start_look(240, &s) && !career_start_allow(me, garage));
    career_start_save_replaced(other);
    assert(career_start_refused(me, words) == garage && career_start_json(1, json, sizeof(json)) > 0 && strstr(json, "\"anyway\":\"1a2b3c4d\""));
    career_start_save_replaced(me);
    assert(!career_start_refused(me, words) && career_start_allow(me, garage) == -1 && !allowed(241, &user) && !user);
    assert(career_start_json(1, json, sizeof(json)) > 0 && strstr(json, "\"result\":\"none\"") && strstr(json, "\"anyway\":\"\""));
    /* A long list is cut, the reply stays whole. */
    for (int i = 0; i < CAREER_RECORDS; i++)
    {
        s = (CareerState){.step = CAREER_STEP_FAILED, .user = me, .load = CAREER_READ_ERROR(CAREER_READ_REFUSED, i)};
        career_start_look(250 + i, &s);
        if (!career_start_refused(me, words))
            continue;
        assert(!career_start_allow(me, s.load) && career_start_json(1, json, sizeof(json)) > 0 && json[strlen(json) - 1] == '}');
        allowed(251 + i, &user);
    }
    career_start_save_replaced(me);
    /* Damage is never let through. */
    const uint32_t never[] = {0x809f0003, 0x809f000f, CAREER_READ_ERROR(CAREER_READ_OPEN, 0), CAREER_READ_ERROR(CAREER_READ_HEADER, 0),
                              CAREER_READ_ERROR(CAREER_READ_FORMAT, 0), CAREER_READ_ERROR(CAREER_READ_BODY, 16),
                              CAREER_READ_ERROR(CAREER_READ_REFUSED, 2), CAREER_READ_ERROR(CAREER_READ_REFUSED, 60)};
    for (unsigned i = 0; i < sizeof(never) / sizeof(never[0]); i++)
    {
        s = (CareerState){.step = CAREER_STEP_FAILED, .user = me, .load = never[i]};
        career_start_look(400 + (int)i, &s);
        assert(!career_start_refused(me, words) && career_start_allow(me, never[i]) == -1 && !allowed(420 + (int)i, &user));
    }
    career_start_message[0] = 0;
}

/* A save that is gone, and a backup that waits until GT7 has made one. */
static void test_gone(void)
{
    const uint32_t me = 0x44444444, other = 0x55555555;
    char json[1024], id[80];
    CareerChoices c;
    assert(career_start_expected(me) == -1 && !career_start_restoring(me, id, sizeof(id)));
    assert(!career_start_expect(me, 1) && career_start_expected(me) == 1 && career_start_expected(other) == -1);
    assert(!career_start_restore(other, "55555555-PPSA01317-20261223-112000") && career_start_restoring(other, id, sizeof(id)) && !strcmp(id, "55555555-PPSA01317-20261223-112000"));
    career_start_begin(dir); /* also after a restart */
    /* Without the backup GT7 is not told to make a save for it. */
    career_start_choices(599, &c);
    assert(c.had_users == 1 && !c.restore_users);
    char command[320];
    snprintf(command, sizeof(command), "mkdir -p %s/career/backups/%s && touch %s/career/backups/%s/sdimg_gt7offline", dir, id, dir, id);
    assert(!system(command));
    career_start_choices(600, &c);
    assert(c.had_users && c.restore_users && !(c.had_users & c.restore_users) && (c.had_users | c.restore_users) == 3 && !c.new_users && !c.import_users);
    assert(c.users[c.had_users - 1] == me && c.users[c.restore_users - 1] == other && !c.users[2]);
    /* The message, "Close GT7". */
    career_start_message[0] = 0;
    CareerState s = {.step = CAREER_STEP_ASKING, .user = me, .load = CAREER_NOT_FOUND};
    assert(!career_start_look(600, &s) && !told("GT7"));
    s.answer = CAREER_ANSWER_CLOSE;
    s.step = CAREER_STEP_CLOSE;
    assert(career_start_look(600, &s) && told("The offline save is gone"));
    assert(career_start_json(1, json, sizeof(json)) > 0 && strstr(json, "\"result\":\"save_gone\"") && career_start_expected(me) == 1);
    /* "Go on": not said again once the game goes on. */
    s = (CareerState){.step = CAREER_STEP_DONE, .user = me, .load = CAREER_NOT_FOUND, .online = 1, .answer = CAREER_ANSWER_GO_ON};
    assert(!career_start_look(601, &s) && career_start_expected(me) == 0);
    assert(career_start_json(1, json, sizeof(json)) > 0 && strstr(json, "\"result\":\"online_unreadable\""));
    /* The save for the backup is made: GT7 is closed after OK. A backup in it ends that. */
    career_start_message[0] = 0;
    s = (CareerState){.step = CAREER_STEP_FAILED, .user = other, .load = CAREER_NOT_FOUND, .answer = CAREER_ANSWER_MADE};
    assert(!career_start_look(602, &s) && !told("GT7"));
    s.step = CAREER_STEP_CLOSE;
    assert(career_start_look(602, &s) && career_start_json(1, json, sizeof(json)) > 0 && strstr(json, "\"result\":\"restore_ready\""));
    /* The same when the empty save was there already. */
    s = (CareerState){.step = CAREER_STEP_CLOSE, .user = other, .load = CAREER_READ_ERROR(CAREER_READ_OPEN, 0), .answer = CAREER_ANSWER_MADE};
    assert(career_start_look(603, &s) && !told("GT7") && career_start_json(1, json, sizeof(json)) > 0 && strstr(json, "\"result\":\"restore_ready\""));
    career_start_save_replaced(other);
    assert(career_start_json(1, json, sizeof(json)) > 0 && strstr(json, "\"result\":\"none\""));
    /* GT7 plays on with a save: the backup does not wait any more, that of another player does. */
    assert(career_start_restoring(other, id, sizeof(id)) && !career_start_restore(me, "x"));
    s = (CareerState){.step = CAREER_STEP_LOADING, .user = other, .load = CAREER_LOADED};
    career_start_look(604, &s);
    assert(career_start_restoring(other, id, sizeof(id)));
    s.step = CAREER_STEP_DONE;
    s.online = 2;
    career_start_look(604, &s);
    assert(!career_start_restoring(other, id, sizeof(id)) && career_start_restoring(me, id, sizeof(id)) && !career_start_restore(me, NULL));
    /* What the player chooses on the page counts more than the save that was there. */
    assert(!career_start_expect(other, 1) && !career_start_new("user=55555555") && career_start_expected(other) == 0 && !career_start_restoring(other, id, sizeof(id)));
    assert(!career_start_expect(other, 1) && !career_start_restore(other, "x") && !career_start_import(other) && career_start_expected(other) == 0 && !career_start_restoring(other, id, sizeof(id)));
    assert(!career_start_expect(other, 1) && !career_start_let_go(other) && career_start_expected(other) == 0);
    career_start_ask_again("");
    career_start_choices(603, &c);
    assert(!c.users[0]);
    /* More players than there is room for: the rest is asked. */
    for (uint32_t user = 1; user <= CAREER_USERS + 3; user++)
        assert(!career_start_expect(user, 1));
    career_start_choices(604, &c);
    assert(c.had_users == 0xffff);
    for (uint32_t user = 1; user <= CAREER_USERS + 3; user++)
        career_start_let_go(user);
}

int main(void)
{
    char json[1024];
    uint32_t first;
    assert(mkdtemp(dir));
    career_start_begin(dir);
    assert(!users(&first));

    /* The payload was started again in the middle of a game: nothing is said or remembered twice. */
    CareerState running = {.step = CAREER_STEP_DONE, .user = 0x33333333, .load = CAREER_NOT_FOUND, .online = 2,
                           .answer = CAREER_ANSWER_NEW, .import = CAREER_IMPORTED};
    assert(!career_start_look(9, &running) && !told("GT7") && !users(&first));
    assert(!career_start_look(9, &running) && !told("GT7") && !users(&first));
    career_start_closed();

    /* New career: remembered while the game goes on, told once, kept over a restart. */
    CareerState s = {.step = CAREER_STEP_LOADING, .user = 0x1a2b3c4d};
    assert(!career_start_look(10, &s));
    s = (CareerState){.step = CAREER_STEP_ASKING, .user = 0x1a2b3c4d, .load = CAREER_NOT_FOUND, .online = 2};
    assert(!career_start_look(10, &s) && !users(&first) && !told("GT7"));
    s.answer = CAREER_ANSWER_NEW;
    s.step = CAREER_STEP_DONE;
    assert(!career_start_look(10, &s) && told("New career") && users(&first) == 1 && first == 0x1a2b3c4d);
    assert(!career_start_look(10, &s) && !told("GT7"));
    career_start_begin(dir);
    assert(users(&first) == 1 && first == 0x1a2b3c4d);
    assert(career_start_json(1, json, sizeof(json)) > 0);
    assert(strstr(json, "\"new_career\":[\"1a2b3c4d\"]") && strstr(json, "\"result\":\"new_career\""));
    /* The next start of the same user is not asked: nothing to say. */
    s.answer = CAREER_ANSWER_NONE;
    assert(!career_start_look(11, &s) && !told("GT7"));

    /* Import remembers nothing. */
    s = (CareerState){.step = CAREER_STEP_DONE, .user = 0x22222222, .load = CAREER_NOT_FOUND, .online = 2,
                      .answer = CAREER_ANSWER_IMPORT, .import = CAREER_IMPORTED};
    assert(!career_start_look(12, &s) && told("imported") && users(&first) == 1);
    s = (CareerState){.step = CAREER_STEP_DONE, .user = 0x22222222, .load = CAREER_LOADED, .online = 2};
    assert(!career_start_look(13, &s) && !told("GT7"));

    /* Failures: told once, closed only after the player confirmed. */
    s = (CareerState){.step = CAREER_STEP_FAILED, .load = CAREER_READ_ERROR(CAREER_READ_BODY, 16)};
    assert(!career_start_look(14, &s) && told("0xe7040010"));
    s.step = CAREER_STEP_CLOSE;
    assert(career_start_look(14, &s) && !told("GT7"));
    s = (CareerState){.step = CAREER_STEP_FAILED, .load = CAREER_BUSY};
    assert(!career_start_look(140, &s) && told("Start GT7 again"));
    s = (CareerState){.step = CAREER_STEP_FAILED, .load = CAREER_NO_SAVES};
    assert(!career_start_look(142, &s) && told("(0x809f0001). Your career is not damaged. Very likely the file sce_sys/keystone is missing"));
    s = (CareerState){.step = CAREER_STEP_DONE, .load = CAREER_NOT_FOUND, .online = 0xffffffff};
    assert(!career_start_look(141, &s) && told("no complete online save"));
    s = (CareerState){.step = CAREER_STEP_CLOSE, .load = CAREER_NOT_FOUND, .import = CAREER_IMPORT_TOO_NEW + 13};
    assert(career_start_look(15, &s) && told("newer version of GT7 (record 13)"));
    assert(career_start_json(1, json, sizeof(json)) > 0 && strstr(json, "import_failed"));
    s = (CareerState){.step = CAREER_STEP_CLOSE, .load = CAREER_NOT_FOUND, .import = 0xffffffff};
    assert(career_start_look(16, &s) && told("0xffffffff"));
    s = (CareerState){.blocked = 1};
    assert(!career_start_look(17, &s) && told("nothing is saved") && !career_start_look(17, &s) && !told("GT7"));

    /* Ask me again: one user, all, and bodies that name nobody. */
    s = (CareerState){.step = CAREER_STEP_DONE, .user = 0x22222222, .load = CAREER_NOT_FOUND, .online = 2, .answer = CAREER_ANSWER_NEW};
    career_start_look(18, &s);
    assert(users(&first) == 2);
    assert(career_start_ask_again("user=1") == -1 && career_start_ask_again("user=1a2b3c4d0") == -1 &&
           career_start_ask_again("user=00000000") == -1 && career_start_ask_again("x") == -1 && users(&first) == 2);
    assert(!career_start_ask_again("user=1a2b3c4d") && users(&first) == 1 && first == 0x22222222);
    assert(!career_start_ask_again("") && !users(&first));
    career_start_begin(dir);
    assert(!users(&first));

    /* More users than places: the oldest is asked again. */
    for (uint32_t i = 1; i <= CAREER_USERS + 1; i++)
    {
        s.user = 0x10000000 + i;
        career_start_look(100 + (int)i, &s);
    }
    assert(users(&first) == CAREER_USERS && first == 0x10000002);
    career_start_begin(dir);
    assert(users(&first) == CAREER_USERS && first == 0x10000002);
    assert(career_start_json(0, json, sizeof(json)) > 0 && career_start_json(0, json, 40) == -1);

    /* A damaged file means asking again, never a crash or a made-up user. */
    const char *bad[] = {"", "[", "{\"new_career\":[\"", "{\"new_career\":[\"zz\",\"1234567\",\"123456789\"]}", "\"1a2b3c4d\"", "{\"new_career\":[],\"import\":[\"zz\"", "{\"import\":[\"1a2b3c4d\""};
    for (unsigned i = 0; i < sizeof(bad) / sizeof(bad[0]); i++)
    {
        put(bad[i]);
        career_start_begin(dir);
        assert(!users(&first));
    }

    test_page_choices();
    test_gone();
    test_anyway();
    char command[64];
    snprintf(command, sizeof(command), "rm -r %s", dir);
    assert(!system(command));
    puts("career start: ok");
    return 0;
}
