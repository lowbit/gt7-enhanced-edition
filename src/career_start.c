/* SPDX-License-Identifier: GPL-3.0-only */
#include "career_start.h"
#include "title.h"
#include <dirent.h>
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#ifdef PS5
#include "engine.h"
#include "notify.h"
#endif

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static char folder[256];
typedef uint32_t user_list[CAREER_USERS]; /* oldest first, 0 after the last */
static user_list chosen; /* chose a new career */
static user_list wanted; /* chose on the page: import at the next start; until an offline save is there */
static CareerState last;
static int last_pid, over_pid, blocked_told, seen_closed;
/* "Start anyway once": the records that may be missing, for one user, and the
 * process that got it (0 = none yet). */
static struct
{
    uint32_t user;
    int pid;
    uint64_t records;
} allowed;
/* What was put into which GT7. The watch thread can see that GT7 before. */
static struct
{
    int pid;
    uint64_t records;
} given;
static uint64_t last_records; /* what the last start was allowed */

/* GT7's names, and what they are for a player where the name says it. */
static const struct
{
    const char *name, *words;
} records[CAREER_RECORDS] = {
    [0] = {"BRCRPLY", 0}, [1] = {"CARCOLIV", 0}, [4] = {"CARDICIV", 0}, [5] = {"CUSSTSIV", 0}, [7] = {"DATALOGGER", 0},
    [8] = {"ETMTIV", 0}, [10] = {"EVTRECIV", "event results"}, [12] = {"FVTDCAL", 0}, [13] = {"GAMECTX", 0},
    [14] = {"GMSTATS", "statistics"}, [16] = {"GARAGE", "cars"}, [17] = {"INVITEIV", "invitations"}, [19] = {"GIFTIV", "gifts"},
    [21] = {"LRDTINV", 0}, [23] = {"LCLRKG", 0}, [24] = {"LRTTINV", 0}, [26] = {"MLSTNACV", 0}, [27] = {"MISC", 0},
    [28] = {"OPTION", "settings"}, [29] = {"PAINTIV", "paints"}, [31] = {"PPRECIV", 0}, [33] = {"PROGRESS", "progress"},
    [34] = {"QSTARCIV", 0}, [37] = {"QUEST", "menu books"}, [38] = {"RACEASST", "driving assists"}, [39] = {"RESID", 0},
    [40] = {"SCAPES", "Scapes"}, [41] = {"STGDBK", 0}, [44] = {"STOCKPIV", 0}, [45] = {"DRIVERIV", "driver"},
    [46] = {"DRFILEIV", "driver file"}, [48] = {"LIVERYIV", "liveries"}, [51] = {"STYLEIV", "styles"}, [53] = {"VCIV", 0},
    [55] = {"WHEELIV", "wheels"}, [57] = {"BCWLIV", 0}, [58] = {"LCWLIV", 0}, [59] = {"UCWLIV", 0}};
static void record_words(unsigned index, char words[CAREER_WORDS])
{
    const char *name = index < CAREER_RECORDS && records[index].name ? records[index].name : "?";
    if (index < CAREER_RECORDS && records[index].words)
        snprintf(words, CAREER_WORDS, "%s (%s)", records[index].words, name);
    else
        snprintf(words, CAREER_WORDS, "a part named %s", name);
}
/* The record that ended this start, or -1. */
static int refused_record(const CareerState *s)
{
    unsigned index = s->load & 0xffff, reason = s->load >> 16;
    if ((s->step != CAREER_STEP_FAILED && s->step != CAREER_STEP_CLOSE) || !s->user || index >= CAREER_RECORDS ||
        !records[index].name)
        return -1;
    return reason == CAREER_READ_ERROR(CAREER_READ_REFUSED, 0) >> 16 || reason == CAREER_READ_ERROR(CAREER_READ_MISSING, 0) >> 16 ? (int)index : -1;
}

#ifndef PS5
/* Tests look at the last message. */
char career_start_message[256];
static void notify(const char *format, const char *text) { snprintf(career_start_message, sizeof(career_start_message), format, text); }
#endif

static int in_folder(char path[320], const char *name) { return snprintf(path, 320, "%s/%s", folder, name) >= 320 ? -1 : 0; }

/* The remembered choices, of this copy of GT7. */
static int choices_path(char path[320]) { return snprintf(path, 320, "%s/%simport-choice.json", folder, title_mark()) >= 320 ? -1 : 0; }

/* A file about one user, in the folder of the save code. */
static int user_path(char path[320], const char *name, uint32_t user) { return snprintf(path, 320, "%s/career/%s%s%08x", folder, title_mark(), name, user) >= 320 ? -1 : 0; }

/* All of it or nothing. */
static int put_file(const char *path, const char *text)
{
    char temp[330];
    snprintf(temp, sizeof(temp), "%s.tmp", path);
    FILE *f = fopen(temp, "wb");
    if (!f)
        return -1;
    int bad = fputs(text, f) < 0 || fflush(f) || fsync(fileno(f));
    if (fclose(f) || bad || rename(temp, path))
    {
        unlink(temp);
        return -1;
    }
    return 0;
}
static size_t get_file(const char *path, char *text, size_t size)
{
    FILE *f = fopen(path, "rb");
    size_t n = f ? fread(text, 1, size - 1, f) : 0;
    text[n] = 0;
    if (f)
        fclose(f);
    return n;
}
#define EXPECTED "offline-"
#define RESTORE "restore-"
int career_start_expect(uint32_t user, int expected)
{
    char path[320];
    return user_path(path, EXPECTED, user) || put_file(path, expected ? "1" : "0") ? -1 : 0;
}
int career_start_expected(uint32_t user)
{
    char path[320], text[4];
    return user_path(path, EXPECTED, user) || !get_file(path, text, sizeof(text)) ? -1 : text[0] == '1';
}
int career_start_restore(uint32_t user, const char *backup)
{
    char path[320];
    if (user_path(path, RESTORE, user))
        return -1;
    return backup ? put_file(path, backup) : unlink(path) && errno != ENOENT ? -1 : 0;
}
int career_start_restoring(uint32_t user, char *backup, size_t size)
{
    char path[320];
    return !user_path(path, RESTORE, user) && get_file(path, backup, size);
}

static int write_list(FILE *f, const char *name, const user_list list)
{
    int bad = fprintf(f, "\"%s\":[", name) < 0;
    for (unsigned i = 0; i < CAREER_USERS && list[i]; i++)
        bad |= fprintf(f, "%s\"%08x\"", i ? "," : "", list[i]) < 0;
    return bad | (fputs("]", f) < 0);
}
static int save_choices(void)
{
    char path[320], temp[330];
    if (choices_path(path))
        return -1;
    snprintf(temp, sizeof(temp), "%s.tmp", path);
    FILE *f = fopen(temp, "wb");
    if (!f)
        return -1;
    int bad = fputs("{", f) < 0;
    bad |= write_list(f, "new_career", chosen) | (fputs(",", f) < 0) | write_list(f, "import", wanted);
    bad |= fputs("}\n", f) < 0 || fflush(f) || fsync(fileno(f));
    if (fclose(f) || bad || rename(temp, path))
    {
        unlink(temp);
        return -1;
    }
    return 0;
}
/* Eight hex digits and nothing else before `end`; 0 when it is not a user. */
static uint32_t user_id(const char *text, char end)
{
    if (strspn(text, "0123456789abcdefABCDEF") != 8 || text[8] != end)
        return 0;
    return (uint32_t)strtoul(text, NULL, 16);
}
static void read_list(const char *text, const char *name, user_list list)
{
    const char *p = strstr(text, name), *end = p ? strchr(p, ']') : NULL;
    for (unsigned count = 0; end && count < CAREER_USERS && (p = strchr(p, '"')) && p < end;)
    {
        uint32_t user = user_id(++p, '"');
        if (user)
            list[count++] = user;
    }
}
/* A file that cannot be read means that the question comes again. */
static void load_choices(void)
{
    char path[320], text[1024] = "";
    memset(chosen, 0, sizeof(chosen));
    memset(wanted, 0, sizeof(wanted));
    if (choices_path(path))
        return;
    FILE *f = fopen(path, "rb");
    if (!f)
        return;
    text[fread(text, 1, sizeof(text) - 1, f)] = 0;
    fclose(f);
    read_list(text, "new_career\":[", chosen);
    read_list(text, "import\":[", wanted);
}
static int listed(const user_list list, uint32_t user)
{
    for (unsigned i = 0; i < CAREER_USERS; i++)
        if (user && list[i] == user)
            return 1;
    return 0;
}
static void take_out(user_list list, uint32_t user)
{
    unsigned kept = 0;
    for (unsigned i = 0; i < CAREER_USERS; i++)
        if (list[i] && list[i] != user)
            list[kept++] = list[i];
    memset(list + kept, 0, (CAREER_USERS - kept) * sizeof(list[0]));
}
static void forget(uint32_t user)
{
    take_out(chosen, user);
    take_out(wanted, user);
}
static int remember(user_list list, uint32_t user)
{
    if (!user)
        return -1;
    forget(user);
    if (list[CAREER_USERS - 1])
        take_out(list, list[0]);
    unsigned count = 0;
    while (list[count])
        count++;
    list[count] = user;
    return save_choices();
}

#define STARTED_OVER "started-over-"
/* This start found no offline save. The save code then keeps the last backup
 * of the career that was there (career_started_over). */
static void note_start_over(int pid, const CareerState *s)
{
    char path[320];
    if (pid == over_pid || !s->user || s->load != CAREER_NOT_FOUND || user_path(path, STARTED_OVER, s->user))
        return;
    FILE *f = fopen(path, "wb");
    if (f && !fclose(f))
        over_pid = pid;
}
int career_started_over(uint32_t user, int forget_it)
{
    char path[320];
    struct stat st;
    if (user_path(path, STARTED_OVER, user) || stat(path, &st))
        return 0;
    if (forget_it)
        unlink(path);
    return 1;
}

static void log_state(int pid, const CareerState *s)
{
    char path[320], when[32] = "";
    time_t now = time(NULL);
    struct tm tm;
    if (in_folder(path, "career-start.log"))
        return;
    FILE *f = fopen(path, "ab");
    if (!f)
        return;
    if (localtime_r(&now, &tm))
        strftime(when, sizeof(when), "%Y-%m-%d %H:%M:%S", &tm);
    fprintf(f, "%s pid=%d step=%u saving=%u user=%08x load=%#x online=%#x import=%#x answer=%u dialog=%#x "
               "loaded_ms=%u online_ms=%u answered_ms=%u done_ms=%u blocked=%u\n",
            when, pid, s->step, s->saving, s->user, s->load, s->online, s->import, s->answer, s->dialog,
            s->loaded_ms, s->online_ms, s->answered_ms, s->done_ms, s->blocked);
    fclose(f);
}
static int too_new(const CareerState *s) { return s->import >= CAREER_IMPORT_TOO_NEW && s->import < CAREER_IMPORT_CHANGED; }
/* What happened, for the page. */
static const char *outcome(const CareerState *s)
{
    if (s->step == CAREER_STEP_FAILED || s->step == CAREER_STEP_CLOSE)
        return s->answer == CAREER_ANSWER_MADE      ? "restore_ready"
               : s->load != CAREER_NOT_FOUND        ? "load_failed"
               : s->answer == CAREER_ANSWER_CLOSE   ? "save_gone"
                                                    : "import_failed";
    if (s->step != CAREER_STEP_DONE)
        return s->step == CAREER_STEP_ASKING ? "asking" : s->step ? "loading" : "none";
    if (s->load == CAREER_LOADED)
        return "loaded";
    if (s->import == CAREER_IMPORTED)
        return "imported";
    if (s->import == CAREER_IMPORT_BROKEN)
        return "online_broken";
    if (too_new(s))
        return "online_newer";
    return s->answer == CAREER_ANSWER_NOT_SHOWN ? "not_asked" : s->online != 2 && s->online != CAREER_ONLINE_NEWER && s->answer != CAREER_ANSWER_NEW ? "online_unreadable" : "new_career";
}
/* dropped: the import was chosen on the page, and that choice is gone now. */
static void tell_failure(const CareerState *s, int dropped)
{
    char text[240], words[CAREER_WORDS];
    const char *again = listed(wanted, s->user) ? " Change your choice on the GT7 EE page." : "";
    int record = refused_record(s);
    if (s->answer == CAREER_ANSWER_MADE)
        return; /* the next word is that the backup is in place */
    if (s->answer == CAREER_ANSWER_CLOSE)
        snprintf(text, sizeof(text), "The offline save is gone. Nothing else was changed. Restore a backup on the GT7 EE page.");
    else if (record >= 0)
    {
        record_words((unsigned)record, words);
        snprintf(text, sizeof(text), "GT7 cannot read a part of the offline save: %s. Nothing was changed. The GT7 EE page shows what you can do.", words);
    }
    else if (s->load == CAREER_BUSY)
        snprintf(text, sizeof(text), "The console was still busy with the offline save. Nothing was changed. Start GT7 again.");
    else if (s->load == CAREER_NO_SAVES)
        snprintf(text, sizeof(text), "GT7 cannot use saves at all (%#x). Your career is not damaged. Very likely the file sce_sys/keystone is missing in this copy of GT7.", s->load);
    else if (s->load != CAREER_NOT_FOUND)
        snprintf(text, sizeof(text), "The offline save could not be read (%#x). Nothing was changed. Restore a backup on the GT7 EE page.", s->load);
    else if (too_new(s))
        snprintf(text, sizeof(text), "The online save comes from a newer version of GT7 (record %u). Nothing was changed.%s", s->import - CAREER_IMPORT_TOO_NEW,
                 dropped ? " The next start begins a new career." : again);
    else if (s->import >= CAREER_IMPORT_MISSING && s->import < CAREER_IMPORT_MISSING + CAREER_RECORDS)
    {
        record_words(s->import - CAREER_IMPORT_MISSING, words);
        snprintf(text, sizeof(text), "The online save is not complete: %s is missing. Nothing was changed.%s", words, again);
    }
    else if (s->import == CAREER_IMPORT_BROKEN)
        snprintf(text, sizeof(text), "The online save broke off: its end is missing. It was not imported and stays as it is.%s", again);
    else
        snprintf(text, sizeof(text), "The online career could not be imported (%#x). Nothing was changed.%s", s->import, again);
    notify("GT7 EE: %s", text);
}

int career_start_look(int pid, const CareerState *state)
{
    pthread_mutex_lock(&lock);
    note_start_over(pid, state);
    /* GT7 goes on with another save: an old backup must not come back later. */
    if (state->step == CAREER_STEP_DONE && state->load == CAREER_LOADED && (pid != last_pid || last.step != CAREER_STEP_DONE))
        career_start_restore(state->user, NULL);
    if (!last_pid && !seen_closed && state->step == CAREER_STEP_DONE)
    {
        /* The payload was started again while GT7 runs: all of it was said and remembered. */
        last = *state;
        last_pid = pid;
    }
    if (pid != last_pid)
    {
        memset(&last, 0, sizeof(last));
        last_pid = pid;
        blocked_told = 0;
    }
    if (allowed.pid == pid && state->user && state->user != allowed.user)
    {
        /* Somebody else's start: the permission waits for the next one. */
        allowed.pid = 0;
        given.records = 0;
    }
    last_records = given.pid == pid ? given.records : 0;
    if (allowed.pid == pid && state->step > CAREER_STEP_LOADING)
        memset(&allowed, 0, sizeof(allowed)); /* used, however it ended */
    CareerState before = last;
    last = *state;
    if (state->step != before.step || state->answer != before.answer)
        log_state(pid, state);
    if (state->answer == CAREER_ANSWER_NEW && before.answer != CAREER_ANSWER_NEW && remember(chosen, state->user))
        notify("GT7 EE: %s", "Your choice could not be saved, so the question comes again.");
    if (state->step == CAREER_STEP_DONE && before.step != CAREER_STEP_DONE)
    {
        const char *what = outcome(state);
        if (state->load == CAREER_NOT_FOUND)
            career_start_expect(state->user, 0); /* until there is one again */
        if (state->load == CAREER_LOADED && listed(wanted, state->user))
        {
            take_out(wanted, state->user); /* the import worked and was saved, or there was a career */
            (void)save_choices();
        }
        if (!strcmp(what, "loaded") && last_records)
            notify("GT7 EE: %s", "GT7 started without the part it could not read. The backup from before stays.");
        if (!strcmp(what, "imported"))
            notify("GT7 EE: %s", "Online career imported. GT7 saves it in the first minute.");
        else if (!strcmp(what, "not_asked"))
            notify("GT7 EE: %s", "Your online career was found, but the question could not be shown. Import it on the GT7 EE page.");
        else if (!strcmp(what, "online_unreadable"))
            notify("GT7 EE: %s", "No offline save and no complete online save found. This is a new career.");
        else if (!strcmp(what, "online_broken"))
            notify("GT7 EE: %s", "The online save broke off: its end is missing. It was not imported, and the career in it stays as it is. This is a new one. The GT7 EE page says what you can do.");
        else if (!strcmp(what, "online_newer"))
            notify("GT7 EE: %s", "The online save comes from a newer version of GT7, so this is a new career. Most of a career of 1.72 or 1.73 can be brought over: go to the world map, close GT7, then import on the GT7 EE page.");
        else if (!strcmp(what, "new_career") && state->answer == CAREER_ANSWER_NEW)
            notify("GT7 EE: %s", "New career. Your online career stays in the online save. You can still import it later on the GT7 EE page.");
        else if (!strcmp(what, "new_career") && !listed(chosen, state->user))
            notify("GT7 EE: %s", "No offline save found, and no career in the online save. This is a new career.");
        if (state->online == CAREER_ONLINE_NEWER)
            notify("GT7 EE: %s", "Your liveries, driver and styles in the online save come from a newer version of GT7. This one goes on without them, and they stay as they are.");
        else if (state->online != 2 && state->online != CAREER_ONLINE_NO_FILES && strcmp(what, "online_unreadable"))
            notify("GT7 EE: %s", "GT7 could not read your liveries, driver and styles at this start. They are safe, but changes to them are not saved until the next start.");
    }
    if (state->step >= CAREER_STEP_FAILED && before.step < CAREER_STEP_FAILED)
    {
        /* Such a save can never go in: chosen once, GT7 would close at every start. */
        int dropped = state->answer == CAREER_ANSWER_IMPORT && too_new(state) && listed(wanted, state->user);
        if (dropped)
        {
            take_out(wanted, state->user);
            (void)save_choices();
        }
        tell_failure(state, dropped);
    }
    if (state->blocked && state->step == CAREER_STEP_NONE && !blocked_told)
    {
        blocked_told = 1;
        log_state(pid, state);
        notify("GT7 EE: %s", "GT7 did not load the offline save, so nothing is saved. Close GT7 and start it again.");
    }
    pthread_mutex_unlock(&lock);
    return state->step == CAREER_STEP_CLOSE;
}

void career_start_closed(void)
{
    pthread_mutex_lock(&lock);
    seen_closed = 1;
    pthread_mutex_unlock(&lock);
}
/* The bit of this user in the lists; 0 when there is no room for another one. */
static uint16_t place(CareerChoices *out, uint32_t user)
{
    unsigned i = 0;
    while (i < CAREER_USERS && out->users[i] && out->users[i] != user)
        i++;
    if (i == CAREER_USERS)
        return 0;
    out->users[i] = user;
    return (uint16_t)(1u << i);
}
void career_start_choices(int pid, CareerChoices *out)
{
    memset(out, 0, sizeof(*out));
    pthread_mutex_lock(&lock);
    for (unsigned i = 0; i < CAREER_USERS && wanted[i]; i++)
        out->import_users |= place(out, wanted[i]);
    for (unsigned i = 0; i < CAREER_USERS && chosen[i]; i++)
        out->new_users |= place(out, chosen[i]);
    char path[320];
    DIR *d = snprintf(path, sizeof(path), "%s/career", folder) < (int)sizeof(path) ? opendir(path) : NULL;
    for (struct dirent *e; d && (e = readdir(d));)
    {
        char backup[80], image[420];
        struct stat st;
        /* The other copy's files are longer or shorter by the mark. */
        const char *name = !strncmp(e->d_name, title_mark(), strlen(title_mark())) ? e->d_name + strlen(title_mark()) : "";
        uint32_t user = strlen(name) == 16 ? user_id(name + 8, 0) : 0;
        if (user && !strncmp(name, EXPECTED, 8) && career_start_expected(user) == 1)
            out->had_users |= place(out, user);
        /* Only for a backup that is still there: nothing else would fill the empty save. */
        if (user && !strncmp(name, RESTORE, 8) && career_start_restoring(user, backup, sizeof(backup)) &&
            snprintf(image, sizeof(image), "%s/career/backups/%s/sdimg_gt7offline", folder, backup) < (int)sizeof(image) && !stat(image, &st))
            out->restore_users |= place(out, user);
    }
    if (d)
        closedir(d);
    if (allowed.pid && allowed.pid != pid)
        memset(&allowed, 0, sizeof(allowed)); /* one start only, also when nobody saw how it ended */
    allowed.pid = allowed.user ? pid : 0;
    out->anyway_user = allowed.user;
    out->anyway_records = allowed.records;
    given.pid = pid;
    given.records = allowed.records;
    pthread_mutex_unlock(&lock);
}
uint32_t career_start_refused(uint32_t user, char words[CAREER_WORDS])
{
    pthread_mutex_lock(&lock);
    int record = user && user == last.user ? refused_record(&last) : -1;
    uint32_t load = record < 0 ? 0 : last.load;
    if (load)
        record_words((unsigned)record, words);
    pthread_mutex_unlock(&lock);
    return load;
}
int career_start_allow(uint32_t user, uint32_t load)
{
    int result = -1;
    pthread_mutex_lock(&lock);
    int record = refused_record(&last);
    if (record >= 0 && last.user == user && last.load == load)
    {
        /* With the ones from before, or a save with two such records stays shut. */
        allowed.user = user;
        allowed.pid = 0;
        allowed.records = last_records | 1ull << record;
        result = 0;
    }
    pthread_mutex_unlock(&lock);
    return result;
}
void career_start_save_replaced(uint32_t user)
{
    pthread_mutex_lock(&lock);
    if (allowed.user == user)
        memset(&allowed, 0, sizeof(allowed));
    if (last.user == user && (last.step == CAREER_STEP_FAILED || last.step == CAREER_STEP_CLOSE))
        memset(&last, 0, sizeof(last));
    pthread_mutex_unlock(&lock);
}
static uint32_t body_user(const char *body) { return strncmp(body, "user=", 5) ? 0 : user_id(body + 5, 0); }
/* The player goes on without the save that was there. */
int career_start_let_go(uint32_t user)
{
    int failed = career_start_expect(user, 0) && errno != ENOENT; /* no folder yet: nothing was noted, and there is no backup */
    return failed | career_start_restore(user, NULL) ? -1 : 0;
}
int career_start_new(const char *body)
{
    uint32_t user = body_user(body);
    if (!user)
        return -1;
    pthread_mutex_lock(&lock);
    int result = remember(chosen, user) || career_start_let_go(user) ? -2 : 0;
    pthread_mutex_unlock(&lock);
    return result;
}
int career_start_import(uint32_t user)
{
    pthread_mutex_lock(&lock);
    int result = remember(wanted, user) || career_start_let_go(user) ? -1 : 0;
    pthread_mutex_unlock(&lock);
    return result;
}
int career_start_ask_again(const char *body)
{
    uint32_t user = body_user(body);
    if (*body && !user)
        return -1;
    pthread_mutex_lock(&lock);
    if (user)
        forget(user);
    else
    {
        memset(chosen, 0, sizeof(chosen));
        memset(wanted, 0, sizeof(wanted));
    }
    int result = save_choices() ? -2 : 0;
    pthread_mutex_unlock(&lock);
    return result;
}
void career_start_report(char *out, size_t size)
{
    char words[CAREER_WORDS] = "";
    pthread_mutex_lock(&lock);
    int record = refused_record(&last);
    if (record >= 0)
        record_words((unsigned)record, words);
    snprintf(out, size, "%s load=%#x online=%#x import=%#x%s%s", outcome(&last), last.load, last.online, last.import, *words ? " refused: " : "", words);
    pthread_mutex_unlock(&lock);
}
int career_start_json(int enabled, char *out, size_t size)
{
    size_t n = 0;
    char words[CAREER_WORDS] = "", anyway[12] = "", without[320] = "";
    pthread_mutex_lock(&lock);
    int record = refused_record(&last);
    if (record >= 0)
        record_words((unsigned)record, words);
    int waits = allowed.user && !allowed.pid; /* a GT7 that has it uses it up, however it ends */
    if (waits)
        snprintf(anyway, sizeof(anyway), "%08x", allowed.user);
    for (unsigned i = 0, count = 0; waits && i < CAREER_RECORDS; i++)
        if (allowed.records >> i & 1)
        {
            char part[CAREER_WORDS];
            size_t used = strlen(without);
            record_words(i, part);
            if (used + strlen(part) + 8 < sizeof(without))
                snprintf(without + used, sizeof(without) - used, "%s%s", count++ ? ", " : "", part);
            else
            {
                snprintf(without + used, sizeof(without) - used, ", more");
                break;
            }
        }
    n += (size_t)snprintf(out, size, "{\"enabled\":%s,\"import_next\":[", enabled ? "true" : "false");
    for (unsigned i = 0; i < CAREER_USERS && wanted[i] && n < size; i++)
        n += (size_t)snprintf(out + n, size - n, "%s\"%08x\"", i ? "," : "", wanted[i]);
    if (n < size)
        n += (size_t)snprintf(out + n, size - n, "],\"new_career\":[");
    for (unsigned i = 0; i < CAREER_USERS && chosen[i] && n < size; i++)
        n += (size_t)snprintf(out + n, size - n, "%s\"%08x\"", i ? "," : "", chosen[i]);
    if (n < size)
        n += (size_t)snprintf(out + n, size - n,
                              "],\"last\":{\"result\":\"%s\",\"user\":\"%08x\",\"load\":\"%#x\",\"online\":\"%#x\",\"import\":\"%#x\",\"refused\":\"%s\"},\"anyway\":\"%s\",\"without\":\"%s\"}",
                              outcome(&last), last.user, last.load, last.online, last.import, words, anyway, without);
    pthread_mutex_unlock(&lock);
    return n < size ? (int)n : -1;
}

#ifdef PS5
static void *watch(void *unused)
{
    (void)unused;
    for (;;)
    {
        CareerState state;
        int pid, wait = 1;
        uintptr_t base;
        if (gt7_game_pid(&pid, &base))
            career_start_closed();
        else if (!gt7_game_read(pid, base + CAREER_STATE_RVA, &state, sizeof(state)))
        {
            if (career_start_look(pid, &state) && gt7_close_game(pid))
                notify("GT7 EE: %s", "GT7 could not be closed. Close it from the home screen.");
            if (state.step == CAREER_STEP_DONE)
                wait = 5;
        }
        sleep((unsigned)wait);
    }
    return NULL;
}
#endif
void career_start_begin(const char *root)
{
    snprintf(folder, sizeof(folder), "%s", root);
    load_choices();
#ifdef PS5
    pthread_t thread;
    if (!pthread_create(&thread, NULL, watch, NULL))
        pthread_detach(thread);
#endif
}
