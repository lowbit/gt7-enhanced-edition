/* SPDX-License-Identifier: GPL-3.0-only */
#include "career_import.h"

#include <dirent.h>
#include <inttypes.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "career.h"
#include "career_backup.h"
#include "career_convert.h"
#include "career_files.h"
#include "career_known.h"
#include "career_start.h"
#include "notify.h"
#include "save_image.h"
#include "title.h"

#define LOG_PATH CAREER_DIR "/career.log"
#define OFFLINE_FILE "gt7save.bin"
#define ONLINE_FILE "memory.dat"
#define TARGET_COPY WORK_DIR "/target.img"
#define NEW_KEPT WORK_DIR "/kept"
#define ONLINE_COPY "sdimg_sce_bu_sce_sdmemory" /* the system's own */
#define OFFLINE_COPY "sdimg_sce_bu_gt7offline"
#ifndef CAREER_SECOND
#define CAREER_SECOND 1000000u
#endif
/* Seconds without a change before a save counts as written. */
#define QUIET_SECONDS 5
#define QUIET_WAIT 60

static int not_started(void)
{
    return -1;
}
int (*career_game_running)(void) = not_started;

/* Text */

static void add_n(text *t, const char *s, size_t n)
{
    if (t->len + n + 1 > t->cap)
    {
        size_t cap = t->cap ? t->cap : 4096;
        while (cap < t->len + n + 1)
            cap *= 2;
        char *p = realloc(t->s, cap);
        if (!p)
            return;
        t->s = p;
        t->cap = cap;
    }
    memcpy(t->s + t->len, s, n);
    t->len += n;
    t->s[t->len] = 0;
}

void add(text *t, const char *s)
{
    add_n(t, s, strlen(s));
}

void addf(text *t, const char *fmt, ...)
{
    char tmp[512];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(tmp, sizeof(tmp), fmt, ap);
    va_end(ap);
    if (n > 0)
        add_n(t, tmp, (size_t)n < sizeof(tmp) ? (size_t)n : sizeof(tmp) - 1);
}

void add_str(text *t, const char *s)
{
    add(t, "\"");
    for (; *s; s++)
    {
        unsigned char c = (unsigned char)*s;
        if (c == '"' || c == '\\')
        {
            char e[2] = {'\\', (char)c};
            add_n(t, e, 2);
        }
        else if (c < 0x20)
            addf(t, "\\u%04x", c);
        else
            add_n(t, (const char *)&c, 1);
    }
    add(t, "\"");
}

void career_log(const char *fmt, ...)
{
    FILE *f = fopen(LOG_PATH, "a");
    if (!f)
        return;
    time_t now = time(NULL);
    struct tm tm;
    localtime_r(&now, &tm);
    char when[32];
    strftime(when, sizeof(when), "%Y-%m-%d %H:%M:%S", &tm);
    va_list ap;
    va_start(ap, fmt);
    fprintf(f, "%s ", when);
    vfprintf(f, fmt, ap);
    fputc('\n', f);
    va_end(ap);
    fclose(f);
}

__attribute__((format(printf, 3, 4))) static int fail(char *err, size_t errlen, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(err, errlen, fmt, ap);
    va_end(ap);
    return -1;
}

/* Names and places */

int career_uid(const char *s)
{
    size_t n = strlen(s);
    return n && n <= 16 && strspn(s, "0123456789abcdefABCDEF") == n;
}

int career_file_name(const char *s)
{
    size_t n = strlen(s);
    return n && n <= 64 && s[0] != '.' &&
           strspn(s, "0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ._-") == n;
}

int career_source_key(const char *key)
{
    /* Nobody knows which copy of GT7 a file without a player comes from: they are all taken for the usual one's. */
    return !strcmp(key, "live") || !strcmp(key, "bu") || !strcmp(key, "kept") ||
           (!strncmp(key, "add:", 4) && !*title_mark() && career_file_name(key + 4)) ||
           (!strncmp(key, "mine:", 5) && career_file_name(key + 5));
}

static void save_path(const char *uid, const char *name, char *out, size_t len)
{
    snprintf(out, len, USER_HOME "/%s/savedata_prospero/%s/%s", uid, title_id(), name);
}

static void source_path(const char *uid, const char *key, char *out, size_t len)
{
    if (!strcmp(key, "live"))
        save_path(uid, ONLINE_SAVE, out, len);
    else if (!strcmp(key, "bu"))
        save_path(uid, ONLINE_COPY, out, len);
    else if (!strcmp(key, "kept"))
        snprintf(out, len, KEPT_DIR "/%s%s/" ONLINE_SAVE, title_mark(), uid);
    else if (!strncmp(key, "mine:", 5))
        snprintf(out, len, ADDED_DIR "/%s%s/%s", title_mark(), uid, key + 5);
    else
        snprintf(out, len, ADDED_DIR "/%s", key + 4);
}

static void user_name(const char *uid, char *out, size_t len)
{
    char path[160];
    uint8_t *buf;
    size_t n, k = 0;
    snprintf(path, sizeof(path), USER_HOME "/%s/username.dat", uid);
    if (!read_file(path, &buf, &n))
    {
        for (; k < n && k + 1 < len && k < 16 && buf[k]; k++)
            out[k] = (char)buf[k];
        free(buf);
    }
    out[k] = 0;
    if (!k)
        snprintf(out, len, "User %s", uid);
}

int career_user_known(const char *uid)
{
    char dir[256];
    save_path(uid, "", dir, sizeof(dir));
    return career_uid(uid) && is_dir(dir);
}

/* Every user with a GT7 save folder. Returns the count. */
#define USERS_MAX 32
typedef char uid_name[20];
static int list_users(uid_name *uids)
{
    int count = 0;
    DIR *d = opendir(USER_HOME);
    struct dirent *e;
    while (d && (e = readdir(d)) && count < USERS_MAX)
    {
        if (career_user_known(e->d_name))
            snprintf(uids[count++], sizeof(uid_name), "%.16s", e->d_name);
    }
    if (d)
        closedir(d);
    return count;
}

static uint32_t user_of(const char *uid)
{
    return (uint32_t)strtoul(uid, NULL, 16);
}

/* Is an offline career to be expected? Yes from the first time a save was seen,
 * until the player goes on without it (career_start_expect). Nothing noted yet:
 * yes when there is a good backup. */
static void note_offline(const char *uid)
{
    char save[256];
    int noted = career_start_expected(user_of(uid));
    save_path(uid, OFFLINE_SAVE, save, sizeof(save));
    if (noted == 1)
        return;
    int expected = is_file(save, NULL, NULL);
    if (!expected && noted < 0)
    {
        backup_list list;
        if (backup_list_read(uid, &list))
            return;
        expected = backup_newest(&list) != NULL;
        backup_list_free(&list);
    }
    if (expected)
        career_start_expect(user_of(uid), 1);
}

int career_prepare(void)
{
    uid_name uids[USERS_MAX];
    save_unmount_stale();
    known_prune();
    remove_tree(WORK_DIR);
    remove_tree(TRASH_DIR);
    unlink(UPLOAD_PART);
    if (make_dir(CAREER_DIR) || make_dir(BACKUP_DIR) || make_dir(ADDED_DIR) || make_dir(KEPT_DIR) ||
        make_dir(WORK_DIR) || make_dir(MNT_DIR))
        return -1;
    int count = list_users(uids);
    for (int i = 0; i < count; i++)
    {
        char staged[256];
        save_path(uids[i], STAGED_NAME, staged, sizeof(staged));
        if (is_file(staged, NULL, NULL) && !save_unlink(staged))
            career_log("removed an unfinished %s", staged);
        note_offline(uids[i]);
    }
    return 0;
}

/* GT7's state */

static int game_closed(void)
{
    return !career_game_running() && !save_in_use();
}

static int still_closed(void)
{
    return game_closed() && !job_stopping() ? 0 : -1;
}

/* Asked right before a save is replaced or deleted: is it still the one that
 * was read or backed up? The system can write one after GT7 was closed. */
static struct
{
    const char *path;
    const file_id *id;
} seen_save;
static int still_as_seen(void)
{
    file_id now;
    return still_closed() || file_id_of(seen_save.path, &now) || !same_file_id(seen_save.id, &now) ? -1 : 0;
}
static int delete_seen(const char *path, const file_id *id)
{
    seen_save.path = path;
    seen_save.id = id;
    return save_remove(path, still_as_seen);
}

/* Wait until GT7 is closed, the console has let go of its save, and the file
 * has not changed for a while. 0, or 1 when that does not happen. */
static int wait_quiet(const char *path, int seconds)
{
    time_t before = 0, mtime = 0;
    size_t before_size = 0, size = 0;
    for (int waited = 0, quiet = 0; waited < QUIET_WAIT; waited++)
    {
        if (job_stopping() || career_game_running())
            return 1;
        int there = is_file(path, &mtime, &size);
        quiet = there && !save_in_use() && mtime == before && size == before_size ? quiet + 1 : 0;
        if (quiet >= seconds)
            return 0;
        before = mtime;
        before_size = size;
        usleep(CAREER_SECOND);
    }
    return 1;
}

static int check_quiet(const char *path, int seconds, char *err, size_t errlen)
{
    if (career_game_running())
        return fail(err, errlen, "GT7 is running. Close it first.");
    if (wait_quiet(path, seconds))
        return fail(err, errlen, "The console still has GT7's save open. Try again in a moment.");
    return 0;
}
static int check_closed(const char *path, char *err, size_t errlen)
{
    return check_quiet(path, 1, err, errlen);
}

/* Images */

/* A copy that reports no progress, but still stops when GT7 starts. */
static int copy_goes_on(uint64_t done, uint64_t total)
{
    (void)done;
    (void)total;
    return job_stopping() || career_game_running();
}

/* A failed copy or mount says nothing about the save. */
enum
{
    READ_NOT_NOW = -1,
    READ_DAMAGED = 1
};

/* Read one file out of a save image through a mounted copy of it. READ_DAMAGED
 * only when the image was open and the file is not in it. */
static int read_from_save(const char *image, const char *inner, uint8_t **buf, size_t *len, const char **why)
{
    const char *copy = WORK_DIR "/read.img";
    char path[256];
    *buf = NULL;
    *len = 0;
    if (copy_checked(image, copy, copy_goes_on))
    {
        *why = career_game_running() ? "GT7 was started" : "the save could not be copied";
        return READ_NOT_NOW;
    }
    snprintf(path, sizeof(path), MNT_DIR "/%s", inner);
    int mounted = !save_mount(copy, still_closed);
    if (!mounted && !still_closed())
    {
        usleep(CAREER_SECOND);
        mounted = !save_mount(copy, still_closed);
    }
    int rc = READ_NOT_NOW;
    *why = !strcmp(inner, ONLINE_FILE) ? "the console could not open this save (a save from another console cannot be opened)"
                                       : "the console could not open it";
    if (mounted)
    {
        int got = read_save(path, buf, len);
        *why = got < 0 ? "it could not be read" : !strcmp(inner, ONLINE_FILE) ? "it holds no " ONLINE_FILE : "it holds no " OFFLINE_FILE;
        rc = got > 0 ? READ_DAMAGED : got;
        if (save_unmount())
        {
            free(*buf);
            *buf = NULL;
            *len = 0;
            *why = "the console could not close its copy. Restart the console";
            rc = READ_NOT_NOW;
        }
    }
    else if (career_game_running())
        *why = "GT7 was started";
    unlink(copy);
    return rc;
}

/* A look at a save: like read_from_save, but what is known since the last look
 * is not mounted again. image is the save or a fresh copy of it; twin, if there
 * is one, is another save that often holds the same bytes. */
static int look_into(const char *save, const char *image, const char *twin, const char *inner, uint8_t **buf, size_t *len,
                     const char **why)
{
    file_id id, after;
    int rc, there = !file_id_of(save, &id);
    if (there && known_get(save, &id, strcmp(image, save) ? image : NULL, buf, len))
    {
        *why = !strcmp(inner, ONLINE_FILE) ? "it holds no " ONLINE_FILE : "it holds no " OFFLINE_FILE;
        return *buf ? 0 : READ_DAMAGED;
    }
    if (twin && same_file(twin, save, copy_goes_on))
        rc = look_into(twin, twin, NULL, inner, buf, len, why);
    else
        rc = read_from_save(image, inner, buf, len, why);
    if (rc != READ_NOT_NOW && there && !file_id_of(save, &after) && same_file_id(&id, &after))
        known_put(save, &id, image, rc ? NULL : *buf, *len);
    return rc;
}

/* An offline save, read and parsed. */
typedef struct
{
    uint8_t *raw;
    size_t len;
    gt7_records records;
    int usable;
    int damaged; /* proven; neither of the two: it could not be read right now */
    char error[200];
} offline_save;

/* image is the save or a copy of it. look: what an earlier look read is enough. */
static void offline_read(const char *save, const char *image, int look, offline_save *s)
{
    const char *why = "";
    char detail[128] = "";
    memset(s, 0, sizeof(*s));
    int rc = look ? look_into(save, image, NULL, OFFLINE_FILE, &s->raw, &s->len, &why)
                  : read_from_save(image, OFFLINE_FILE, &s->raw, &s->len, &why);
    s->damaged = rc != READ_NOT_NOW;
    if (rc)
        snprintf(s->error, sizeof(s->error), "%s", why);
    else if (gt7_parse_offline(s->raw, s->len, &s->records, detail, sizeof(detail)))
        snprintf(s->error, sizeof(s->error), "it is damaged (%s)", detail);
    else if (!gt7_find(&s->records, "GARAGE"))
        snprintf(s->error, sizeof(s->error), "it holds no career");
    else
        s->usable = 1;
    s->damaged = s->damaged && !s->usable;
}

static void offline_free(offline_save *s)
{
    gt7_records_free(&s->records);
    free(s->raw);
    memset(s, 0, sizeof(*s));
}

/* Backups */

static int image_size(const char *path, uint64_t *size)
{
    size_t n = 0;
    int there = is_file(path, NULL, &n);
    *size = n;
    return there ? 0 : -1;
}

/* Copy the save into NEW_BACKUP and read the copy into s and b. 1 when GT7 was
 * started or wrote the save meanwhile: the copy may be torn and is not opened. */
static int backup_begin(const char *save, int look, backup *b, offline_save *s, char *err, size_t errlen)
{
    const char *copy = NEW_BACKUP "/" OFFLINE_SAVE;
    time_t before, after;
    size_t size, after_size;
    memset(s, 0, sizeof(*s));
    if (!is_file(save, &before, &size) || !enough_space(CAREER_DIR, (uint64_t)size * 2, err, errlen))
        return -1;
    remove_tree(NEW_BACKUP);
    int copied = !make_dir(NEW_BACKUP) && !copy_checked(save, copy, job_copied);
    if (still_closed() || !is_file(save, &after, &after_size) || before != after || size != after_size)
    {
        remove_tree(NEW_BACKUP);
        fail(err, errlen, "GT7 was started. Nothing was changed.");
        return 1;
    }
    if (!copied)
    {
        remove_tree(NEW_BACKUP);
        return fail(err, errlen, "The offline save could not be backed up.");
    }
    offline_read(save, copy, look, s);
    b->readable = s->usable;
    b->hash = bytes_hash(FILE_HASH_START, s->raw, s->len); /* of a damaged one; its image changes at every mount */
    if (s->usable)
    {
        b->hash = gt7_content_hash(&s->records);
        gt7_read_stats(&s->records, &b->stats);
    }
    return 0;
}

static int backup_end(const char *uid, backup *b, const char *kind, const char *note, char *err, size_t errlen)
{
    snprintf(b->kind, sizeof(b->kind), "%s", kind);
    if (!backup_finish(uid, b, note))
    {
        career_log("backup: %s (%s)", b->id, kind);
        return 0;
    }
    remove_tree(NEW_BACKUP);
    return fail(err, errlen, "The backup could not be saved.");
}

static int same_image(const char *id, const char *image)
{
    char path[256];
    snprintf(path, sizeof(path), BACKUP_DIR "/%s/" OFFLINE_SAVE, id);
    return same_file(path, image, NULL);
}

/* The career of the last backup is not the one that goes on: when it only has
 * automatic backups, the last one must not run out of the ten. */
static int keep_last(const backup_list *list, char *err, size_t errlen)
{
    const backup *last = backup_newest(list);
    if (!last || strcmp(last->kind, BACKUP_AUTO) || !backup_set_kind(last->id, BACKUP_KEPT))
        return 0;
    return fail(err, errlen, "The backup of the earlier career could not be marked.");
}

/* Can now be the same career as at the last backup? Not with less played, nor
 * with more than there was time for. */
#define PLAY_SLACK 3600
static int goes_on(const backup *last, const gt7_stats *now)
{
    char path[256];
    time_t made;
    if (!now->has_stats || !last->stats.has_stats)
        return 1;
    if (now->play_seconds < last->stats.play_seconds || now->driven_metres < last->stats.driven_metres)
        return 0;
    snprintf(path, sizeof(path), BACKUP_DIR "/%s/info.txt", last->id);
    int64_t passed = is_file(path, &made, NULL) ? (int64_t)(time(NULL) - made) : INT64_MAX - PLAY_SLACK;
    return (int64_t)(now->play_seconds - last->stats.play_seconds) <= (passed > 0 ? passed : 0) + PLAY_SLACK;
}

static int check_backup(const char *image, char *err, size_t errlen);
static int put_back(const char *id, const char *uid, const char *image, const char *save, const file_id *seen, char *err, size_t errlen);

/* Was the career in this save, which holds something else now, backed up since
 * the player chose a backup to restore? Then it was played on. */
static int played_on(const char *uid, uint64_t now)
{
    char path[256];
    file_id chosen, made;
    backup_list list;
    int found = 0;
    snprintf(path, sizeof(path), CAREER_DIR "/%srestore-%08x", title_mark(), user_of(uid));
    if (file_id_of(path, &chosen) || backup_list_read(uid, &list))
        return 0;
    for (size_t i = 0; i < list.count && !found; i++)
    {
        const backup *b = &list.items[i];
        snprintf(path, sizeof(path), BACKUP_DIR "/%s/info.txt", b->id);
        found = !strcmp(b->kind, BACKUP_AUTO) && b->readable && b->hash != now && !file_id_of(path, &made) &&
                (made.written > chosen.written || (made.written == chosen.written && made.written_ns > chosen.written_ns));
    }
    backup_list_free(&list);
    return found;
}

/* GT7 made a save, and a backup waits for it. 1 when that is settled, 0 when the
 * save is one like any other (what is in it is the player's), 2 not right now,
 * -1 failed. */
static int finish_restore(const char *uid, const char *save, char *err, size_t errlen)
{
    char id[80], dir[256], image[300], owner[20];
    const char *why = "";
    offline_save s = {0};
    gt7_stats stats = {0};
    file_id seen;
    backup waiting = {0};
    uint64_t hash = 0;
    if (!career_start_restoring(user_of(uid), id, sizeof(id)))
        return 0;
    int gone = backup_find(id, owner, sizeof(owner), dir, sizeof(dir)) || strcmp(owner, uid);
    file_id_of(save, &seen);
    int rc = read_from_save(save, OFFLINE_FILE, &s.raw, &s.len, &why);
    int nothing = rc == READ_DAMAGED, empty = nothing; /* GT7's part of the save is not in it */
    if (!rc && !gt7_parse_offline(s.raw, s.len, &s.records, NULL, 0))
    {
        gt7_read_stats(&s.records, &stats);
        hash = gt7_content_hash(&s.records);
        empty = stats.has_garage && !stats.cars;
    }
    offline_free(&s);
    if (rc == READ_NOT_NOW)
    {
        fail(err, errlen, "The save for the backup could not be opened right now: %s.", why);
        return 2;
    }
    if (!gone && hash && !info_read(dir, &waiting) && waiting.readable && waiting.hash == hash)
    {
        /* A stop right after it was put in place. */
        backup_unmark_replaced(uid, id);
        career_start_restore(user_of(uid), NULL);
        return 0;
    }
    if (!empty || (gone && !nothing))
    {
        if (gone || played_on(uid, hash))
            career_start_restore(user_of(uid), NULL);
        return 0;
    }
    if (!gone)
    {
        snprintf(image, sizeof(image), "%s/" OFFLINE_SAVE, dir);
        rc = check_backup(image, err, errlen);
        if (rc == READ_NOT_NOW)
            return 2;
        if (!rc)
        {
            if (put_back(id, uid, image, save, &seen, err, errlen))
                return -1;
            career_started_over(user_of(uid), 1); /* it goes on */
            career_log("restore: %s, into the save that GT7 made", id);
            career_scan_outdated();
            notify("GT7 EE: The backup is restored. Start GT7 to play it.");
            return 1;
        }
    }
    /* There is nothing to put in any more. A save with nothing in it would keep
     * GT7 from starting; without it the PS5 answers "not there". */
    if (nothing && delete_seen(save, &seen))
        return fail(err, errlen, "The empty save that GT7 made could not be deleted.");
    career_start_restore(user_of(uid), NULL);
    career_scan_outdated();
    career_log("the backup %s, which waited for %s, %s", id, uid, gone ? "is not there any more" : "is damaged");
    return fail(err, errlen, "The backup that was to be put back is %s. Choose another one.", gone ? "not there any more" : "damaged");
}

/* A backup was deleted. It does not wait any more; with a save there that is
 * for finish_restore, which looks into it. */
void career_backup_deleted(const char *id)
{
    char uid[20] = "", save[256], waits[80];
    size_t n = strcspn(id, "-");
    if (n >= sizeof(uid))
        return;
    memcpy(uid, id, n);
    save_path(uid, OFFLINE_SAVE, save, sizeof(save));
    if (career_start_restoring(user_of(uid), waits, sizeof(waits)) && !strcmp(waits, id) && !is_file(save, NULL, NULL))
        career_start_restore(user_of(uid), NULL);
}

/* 0 done or not needed, 1 later, 2 the save could not be read right now, -1 failed. */
static int backup_after_game(const char *uid, char *err, size_t errlen)
{
    char save[256];
    time_t before, after;
    size_t before_size, after_size;
    backup b = {0};
    offline_save s = {0};
    backup_list list = {0};
    uint32_t user = user_of(uid);
    int rc = 0, there;
    save_path(uid, OFFLINE_SAVE, save, sizeof(save));
    there = is_file(save, NULL, NULL);
    if (there && wait_quiet(save, QUIET_SECONDS))
        return 1;
    note_offline(uid);
    if (there && (rc = finish_restore(uid, save, err, errlen)))
        return rc == 1 ? 0 : rc;
    if (backup_list_read(uid, &list))
        return fail(err, errlen, "The backups could not be read.");
    if (!there || career_started_over(user, 0))
    {
        rc = keep_last(&list, err, errlen);
        if (!rc)
            career_started_over(user, 1);
    }
    if (rc || !there)
        goto done;
    rc = -1;
    if (!is_file(save, &before, &before_size))
    {
        fail(err, errlen, "The offline save could not be read.");
        goto done;
    }
    rc = backup_begin(save, 1, &b, &s, err, errlen);
    if (rc)
        goto done;
    if (still_closed() || !is_file(save, &after, &after_size) || before != after || before_size != after_size)
    {
        rc = 1;
        goto done;
    }
    if (!s.usable && !s.damaged)
    {
        fail(err, errlen, "The offline save could not be read right now: %s. This does not mean that it is damaged.", s.error);
        career_scan_outdated(); /* the page shall not go on with what was known before */
        rc = 2;
        goto done;
    }
    rc = 0;
    for (size_t i = 0; i < list.count; i++)
    {
        const backup *old = &list.items[i];
        if (b.readable ? old->readable && old->hash == b.hash
                       : !strcmp(old->kind, BACKUP_DAMAGED) && old->hash == b.hash)
            goto done;
    }
    const backup *last = backup_newest(&list);
    if (b.readable && last && !goes_on(last, &b.stats))
        rc = keep_last(&list, err, errlen);
    if (rc)
        goto done;
    rc = backup_end(uid, &b, b.readable ? BACKUP_AUTO : BACKUP_DAMAGED,
                    b.readable ? "Automatic backup\n" : "Automatic backup of a save that cannot be read\n",
                    err, errlen);
    if (rc)
        goto done;
    backup_prune(uid);
    career_scan_outdated();
    if (!b.readable)
        rc = fail(err, errlen, "The offline save cannot be read: %s. Restore a backup before you play on.", s.error);
done:
    remove_tree(NEW_BACKUP);
    offline_free(&s);
    backup_list_free(&list);
    return rc;
}

/* Written a while ago, and nothing has it open. */
static int settled(const char *path)
{
    time_t mtime;
    return !still_closed() && is_file(path, &mtime, NULL) && time(NULL) - mtime >= QUIET_SECONDS;
}

/* Offline play writes into the online save too, so its career is copied once.
 * no_game: GT7 did not run since the payload started. Returns the same as
 * backup_after_game. */
static int keep_online(const char *uid, int no_game, char *err, size_t errlen)
{
    static struct
    {
        uid_name uid;
        time_t mtime;
    } empty[USERS_MAX];
    static unsigned next;
    char save[256], offline[256], kept[256];
    time_t mtime, after;
    size_t size, after_size;
    save_path(uid, ONLINE_SAVE, save, sizeof(save));
    snprintf(kept, sizeof(kept), KEPT_DIR "/%s%s", title_mark(), uid);
    if (is_dir(kept) || !is_file(save, &mtime, &size))
        return 0;
    for (unsigned i = 0; i < USERS_MAX; i++)
        if (!strcmp(empty[i].uid, uid) && empty[i].mtime == mtime)
            return 0; /* looked at before: no career in it */
    if ((!(no_game && settled(save)) && wait_quiet(save, QUIET_SECONDS)) || !is_file(save, &mtime, &size))
        return 1;
    if (!enough_space(CAREER_DIR, (uint64_t)size * 2, err, errlen))
        return -1;
    remove_tree(NEW_KEPT);
    int copied = !make_dir(NEW_KEPT) && !copy_checked(save, NEW_KEPT "/" ONLINE_SAVE, job_copied);
    if (still_closed() || !is_file(save, &after, &after_size) || after != mtime || after_size != size)
    {
        remove_tree(NEW_KEPT);
        return 1;
    }
    if (!copied)
    {
        remove_tree(NEW_KEPT);
        return fail(err, errlen, "The online save could not be copied.");
    }
    uint8_t *mem;
    size_t len;
    const char *why = "";
    int rc = 0, career = 0, broken = 0;
    backup b = {.kind = "online"};
    int read = look_into(save, NEW_KEPT "/" ONLINE_SAVE, NULL, ONLINE_FILE, &mem, &len, &why);
    if (!read)
    {
        gt7_records online;
        offline_save s = {0};
        gt7_parse_memory(mem, len, NULL, &online);
        save_path(uid, OFFLINE_SAVE, offline, sizeof(offline));
        if (!gt7_find(&online, "GARAGE") && is_file(offline, NULL, NULL))
        {
            offline_read(offline, offline, 1, &s);
            if (!s.usable && !s.damaged)
                read = READ_NOT_NOW; /* without it nobody can tell */
            gt7_records_free(&online);
            gt7_parse_memory(mem, len, s.usable ? &s.records : NULL, &online);
        }
        career = gt7_has_career(&online);
        broken = gt7_broken_off(&online);
        b.readable = career;
        gt7_read_stats(&online, &b.stats);
        gt7_records_free(&online);
        offline_free(&s);
        free(mem);
    }
    if (still_closed() || !is_file(save, &after, &after_size) || after != mtime || after_size != size)
        rc = 1;
    else if (read == READ_NOT_NOW)
    {
        fail(err, errlen, "The online save could not be read right now%s%s.", *why ? ": " : "", why);
        rc = 2;
    }
    else if (career)
    {
        rc = info_write(NEW_KEPT, &b) || rename_synced(NEW_KEPT, kept)
                 ? fail(err, errlen, "The online save could not be copied.")
                 : 0;
        if (!rc)
        {
            career_log("kept a copy of the online save of %s", uid);
            if (broken) /* better than none: offline play writes into the save */
                career_log("the kept copy of %s broke off, its end is missing", uid);
            career_scan_outdated();
        }
    }
    else
    {
        snprintf(empty[next % USERS_MAX].uid, sizeof(uid_name), "%s", uid);
        empty[next++ % USERS_MAX].mtime = mtime;
    }
    remove_tree(NEW_KEPT);
    return rc;
}

/* One user's trouble does not stop the others; GT7 does. */
static int for_all_users(int online, int no_game, char *err, size_t errlen)
{
    static int copy_failed; /* the last time; it is tried every minute and logged once */
    uid_name uids[USERS_MAX];
    int count = list_users(uids), worst = 0;
    for (int i = 0; i < count; i++)
    {
        char why[320] = "";
        int rc = online ? keep_online(uids[i], no_game, why, sizeof(why)) : backup_after_game(uids[i], why, sizeof(why));
        if (rc == 1)
            return 1;
        if (!rc)
            continue;
        if (!online || !copy_failed)
            career_log("%s, %s: %s", online ? "online copy" : "automatic backup", uids[i], why);
        if (worst != 2)
        {
            worst = rc;
            snprintf(err, errlen, "%s", why);
        }
    }
    if (online)
        copy_failed = worst == -1;
    return worst;
}

int career_keep_online(int no_game, char *err, size_t errlen)
{
    return for_all_users(1, no_game, err, errlen);
}

int career_after_game(char *err, size_t errlen)
{
    return for_all_users(0, 0, err, errlen);
}

int career_import_next(const char *uid, text *out, char *err, size_t errlen)
{
    char online[256], offline[256], missing[512], newer[512];
    const char *why = "";
    uint8_t *mem;
    size_t len;
    gt7_records records;
    save_path(uid, ONLINE_SAVE, online, sizeof(online));
    save_path(uid, OFFLINE_SAVE, offline, sizeof(offline));
    job_steps(2);
    job_step("Checking the online save");
    if (is_file(offline, NULL, NULL))
        return fail(err, errlen, "This user has an offline career already. Import into that one.");
    if (!is_file(online, NULL, NULL))
        return fail(err, errlen, "This user has no online save on this console.");
    if (check_closed(online, err, errlen))
        return -1;
    int rc = keep_online(uid, 0, err, errlen);
    if (rc)
        return rc == 1 ? fail(err, errlen, "GT7 was started. Nothing was changed.") : -1;
    job_step("Reading the online save");
    if (read_from_save(online, ONLINE_FILE, &mem, &len, &why))
        return fail(err, errlen, "The online save cannot be read: %s.", why);
    gt7_parse_memory(mem, len, NULL, &records);
    int career = gt7_has_career(&records), broken = gt7_broken_off(&records);
    gt7_too_new(&records, newer, sizeof(newer));
    gt7_missing(&records, NULL, missing, sizeof(missing));
    gt7_records_free(&records);
    free(mem);
    if (newer[0])
        return fail(err, errlen, "This online save is from a newer version of GT7 than 1.71 (%.120s). GT7 cannot read it. Start a new career, then import on this page.", newer);
    if (broken)
        return fail(err, errlen, "This online save broke off, its end is missing.");
    if (!career)
        return fail(err, errlen, "The online save on this console holds no career.");
    if (missing[0])
        return fail(err, errlen, "This online save is not complete: %.200s missing.", missing);
    if (still_closed())
        return fail(err, errlen, "GT7 was started. Nothing was changed.");
    if (career_start_import(user_of(uid)))
        return fail(err, errlen, "Your choice could not be saved.");
    career_log("import at the next start: %s", uid);
    add(out, "{}");
    return 0;
}

int career_backup(const char *uid, text *out, char *err, size_t errlen)
{
    char save[256];
    backup b = {0};
    offline_save s;
    save_path(uid, OFFLINE_SAVE, save, sizeof(save));
    job_steps(2);
    job_step("Checking the save");
    if (!is_file(save, NULL, NULL))
        return fail(err, errlen, "This user has no offline save yet.");
    if (check_closed(save, err, errlen))
        return -1;
    job_step("Backing up the offline save");
    if (backup_begin(save, 0, &b, &s, err, errlen))
        return -1;
    int rc = still_closed() ? fail(err, errlen, "GT7 was started. No backup was made.")
                            : backup_end(uid, &b, BACKUP_MANUAL, "Made by hand\n", err, errlen);
    remove_tree(NEW_BACKUP);
    offline_free(&s);
    if (rc)
        return -1;
    add(out, "{\"backup\":");
    add_str(out, b.id);
    addf(out, ",\"readable\":%s,\"damaged\":%s}", b.readable ? "true" : "false", s.damaged ? "true" : "false");
    return 0;
}

/* Records in the order of the file: nothing after a missing one means that the
 * file was cut there, and a cut save is never let through. */
static int cut_at(const gt7_records *r, uint32_t index)
{
    for (size_t i = 0; i < r->count; i++)
        if (r->items[i].index > index)
            return 0;
    return 1;
}

int career_start_anyway(const char *uid, text *out, char *err, size_t errlen)
{
    char save[256], kept[320], note[120], words[CAREER_WORDS];
    uint32_t user = user_of(uid), load = career_start_refused(user, words);
    backup b = {0};
    offline_save s;
    save_path(uid, OFFLINE_SAVE, save, sizeof(save));
    job_steps(2);
    job_step("Checking the save");
    if (!load)
        return fail(err, errlen, "The last start of GT7 did not end because of a part of this save.");
    if (check_closed(save, err, errlen))
        return -1;
    job_step("Backing up the offline save");
    if (backup_begin(save, 0, &b, &s, err, errlen))
        return -1;
    snprintf(note, sizeof(note), "Before GT7 was started without %s\n", words);
    int rc;
    if (still_closed())
        rc = fail(err, errlen, "GT7 was started. Nothing was changed.");
    else if (!s.records.count)
        rc = fail(err, errlen, "The backup could not be checked: %s. Nothing was changed.", s.error);
    else if (load >> 16 == CAREER_READ_ERROR(CAREER_READ_MISSING, 0) >> 16 && cut_at(&s.records, load & 0xffff))
        rc = fail(err, errlen, "The end of this save is missing. Restore a backup.");
    else
        rc = backup_end(uid, &b, BACKUP_KEPT, note, err, errlen);
    remove_tree(NEW_BACKUP);
    offline_free(&s);
    if (rc)
        return -1;
    snprintf(kept, sizeof(kept), BACKUP_DIR "/%s/" OFFLINE_SAVE, b.id);
    if (!same_file(kept, save, copy_goes_on))
        return fail(err, errlen, "The backup is not the same as the save. Nothing was changed.");
    if (still_closed() || career_start_allow(user, load))
        return fail(err, errlen, "GT7 was started. Nothing was changed.");
    career_log("start anyway: %s without %s, backup %s", uid, words, b.id);
    add(out, "{\"backup\":");
    add_str(out, b.id);
    add(out, ",\"without\":");
    add_str(out, words);
    add(out, "}");
    return 0;
}

/* Put image in place of the save, which is still the one with this id. The
 * rename is the only moment the save changes.
 * Only over a save that is there: the PS5 has a list of saves, does not open a
 * file that is not in it, and then takes its whole list for damaged. */
static int replace_save(const char *uid, const char *image, const char *save, const file_id *id, char *err, size_t errlen)
{
    uint64_t size;
    char dir[256];
    snprintf(dir, sizeof(dir), "%s", save);
    *strrchr(dir, '/') = 0;
    if (image_size(image, &size) || !enough_space(dir, size, err, errlen))
        return -1;
    seen_save.path = save;
    seen_save.id = id;
    if (!replace_file(image, save, job_copied, still_as_seen))
    {
        career_start_save_replaced(user_of(uid));
        return 0;
    }
    return fail(err, errlen, "%s Nothing was changed.",
                career_game_running() ? "GT7 was started." : "The new save could not be put in place.");
}

/* Nothing was replaced, so the backup made for it is not needed, as long as the
 * save really is what it was. */
static void drop_backup(const char *id, const char *save)
{
    if (same_image(id, save))
        backup_delete(id);
}

/* Put merged into a copy of the save and read it back from a second mount. */
static int build_target(const char *image, const uint8_t *merged, size_t len, char *err, size_t errlen)
{
    uint8_t *check = NULL;
    size_t check_len = 0;
    int ok = 0;
    if (copy_checked(image, TARGET_COPY, job_copied))
        return fail(err, errlen, "The offline save could not be copied. Nothing was changed.");
    if (!save_mount(TARGET_COPY, still_closed))
    {
        ok = !write_save(MNT_DIR "/" OFFLINE_FILE, merged, len);
        ok &= !save_unmount();
    }
    if (!ok)
        return fail(err, errlen, "The new save could not be written. Nothing was changed.");
    job_step("Checking the new save");
    ok = 0;
    if (!save_mount(TARGET_COPY, still_closed))
    {
        ok = !read_save(MNT_DIR "/" OFFLINE_FILE, &check, &check_len) && check_len == len && !memcmp(check, merged, len);
        ok &= !save_unmount();
    }
    free(check);
    return ok ? 0 : fail(err, errlen, "The new save did not read back the same. Nothing was changed.");
}

/* What GT7 1.71 gets of an online career that it could not take as it is:
 * null, or an object. */
static void add_fit(text *t, const gt7_fit *f)
{
    if (!f->newer[0] && !f->styles_first && !f->styles_plain)
    {
        add(t, "null");
        return;
    }
    addf(t, "{\"cars\":%u,\"carsOut\":%u,\"booksOut\":%u,\"levelFrom\":%u,\"stylesFirst\":%u,\"stylesPlain\":%u}", f->cars, f->cars_out,
         f->books_out, f->level_from, f->styles_first, f->styles_plain);
}

/* Makes the career of mem fit for GT7 1.71 (career_convert.h). The first copy
 * of the online save is only opened when a car has no style of its own. */
static int fit_online(const char *uid, const char *src, const uint8_t *mem, size_t len, const gt7_records *pattern, gt7_records *online,
                      gt7_fit *fit, char *err, size_t errlen)
{
    char kept[320], why[160] = "";
    const char *reason = "";
    uint8_t *old = NULL;
    size_t old_len;
    gt7_records first = {0};
    int rc = gt7_fit_career(online, NULL, fit, why, sizeof(why));
    source_path(uid, "kept", kept, sizeof(kept));
    if (!rc && fit->styles_plain && strcmp(kept, src) && is_file(kept, NULL, NULL) && !read_from_save(kept, ONLINE_FILE, &old, &old_len, &reason))
    {
        gt7_parse_memory(old, old_len, NULL, &first);
        gt7_records_free(online);
        gt7_fit_free(fit);
        gt7_parse_memory(mem, len, pattern, online);
        rc = gt7_fit_career(online, &first, fit, why, sizeof(why));
        gt7_records_free(&first);
    }
    if (rc)
    {
        free(old);
        return fail(err, errlen, "This online save is from a newer version of GT7 than 1.71, and this part of it cannot be converted: %.120s. Nothing was changed.", why);
    }
    fit->first = old;
    return 0;
}

int career_move(const char *uid, const char *source, int dry, text *out, char *err, size_t errlen)
{
    char save[256], src[320], why[160] = "", note[400], missing[512];
    const char *reason = "";
    uint8_t *mem = NULL, *merged = NULL;
    size_t mem_len = 0, merged_len = 0;
    gt7_records online = {0};
    gt7_fit fit = {0};
    offline_save s = {0};
    gt7_merge_report rep;
    backup b = {0};
    file_id seen;
    uint64_t size, src_size;
    int rc = -1;
    memset(&rep, 0, sizeof(rep));
    save_path(uid, OFFLINE_SAVE, save, sizeof(save));
    source_path(uid, source, src, sizeof(src));
    job_steps(dry ? 5 : 6);
    job_step("Checking the saves");
    if (image_size(save, &size))
        return fail(err, errlen, "This user has no offline save yet. Start GT7 once with Offline Mode on, get to the "
                                 "world map, close it and try again.");
    if (image_size(src, &src_size))
        return fail(err, errlen, "That online save is not there any more.");
    if (check_closed(save, err, errlen) ||
        !enough_space(CAREER_DIR, size * 2 + (src_size > size ? src_size : size), err, errlen))
        return -1;
    career_log("move: %s from %s%s", uid, src, dry ? ", test run" : "");

    job_step("Backing up the offline save");
    file_id_of(save, &seen);
    if (backup_begin(save, 0, &b, &s, err, errlen))
        goto done;
    if (!s.usable)
    {
        fail(err, errlen, "The offline save %s: %s. Nothing was changed.",
             s.damaged ? "is damaged" : "could not be read right now", s.error);
        goto done;
    }
    if (gt7_broken_off(&s.records))
    {
        fail(err, errlen, "The offline save is damaged: it broke off, its end is missing. Nothing was changed.");
        goto done;
    }
    job_step("Reading the online save");
    if (read_from_save(src, ONLINE_FILE, &mem, &mem_len, &reason))
    {
        fail(err, errlen, "The online save cannot be read: %s.", reason);
        goto done;
    }
    gt7_parse_memory(mem, mem_len, &s.records, &online);
    if (gt7_broken_off(&online))
    {
        fail(err, errlen, "This online save broke off, its end is missing. Nothing was changed.");
        goto done;
    }
    if (!gt7_has_career(&online))
    {
        fail(err, errlen, "This online save holds no career.");
        goto done;
    }
    gt7_missing(&online, &s.records, missing, sizeof(missing));
    if (missing[0])
    {
        fail(err, errlen, "This online save is not complete: %.200s missing. Nothing was changed.", missing);
        goto done;
    }
    if (fit_online(uid, src, mem, mem_len, &s.records, &online, &fit, err, errlen))
        goto done;
    if (gt7_merge(&online, &s.records, &merged, &merged_len, &rep, why, sizeof(why)))
    {
        fail(err, errlen, "The career could not be moved: %s.", why);
        goto done;
    }
    if (rep.newer[0])
    {
        fail(err, errlen, "This online save is from a newer version of GT7 than the offline save (%.120s). Nothing was changed. "
                          "After an import of an older save, start GT7 once, go to the world map and close it.", rep.newer);
        goto done;
    }
    job_step("Writing the new save");
    if (build_target(NEW_BACKUP "/" OFFLINE_SAVE, merged, merged_len, err, errlen))
        goto done;
    if (!dry)
    {
        job_step("Putting the new save in place");
        snprintf(note, sizeof(note), "Before the online career was moved in\nSource: %s\n", src);
        if (still_closed())
        {
            fail(err, errlen, "GT7 was started. Nothing was changed.");
            goto done;
        }
        if (backup_end(uid, &b, BACKUP_IMPORT, note, err, errlen))
            goto done;
        /* Marked first: a stop right after the rename must not hide the way back. */
        if (backup_mark_replaced(b.id))
        {
            fail(err, errlen, "The backup could not be saved. Nothing was changed.");
            goto done;
        }
        if (replace_save(uid, TARGET_COPY, save, &seen, err, errlen))
        {
            drop_backup(b.id, save);
            goto done;
        }
        career_start_restore(user_of(uid), NULL);
    }
    rc = 0;
    career_log("move: done, backup %s, %zu records, left out [%s], kept [%s], recovered %d", dry ? "none" : b.id,
               rep.carried, rep.dropped, rep.kept, online.salvaged);
    if (fit.newer[0])
        career_log("move: from a newer GT7 [%s]: %u cars, left out %u cars and %u menu books, collector level above the highest: %u", fit.newer,
                   fit.cars, fit.cars_out, fit.books_out, fit.level_from);
    if (fit.styles_first || fit.styles_plain)
        career_log("move: cars without a style of their own: %u from the first copy, %u plain", fit.styles_first, fit.styles_plain);
    addf(out, "{\"dry\":%s,\"carried\":%zu,\"salvaged\":%s,\"bytes\":%zu,\"backup\":", dry ? "true" : "false",
         rep.carried, online.salvaged ? "true" : "false", merged_len);
    add_str(out, dry ? "" : b.id);
    add(out, ",\"dropped\":");
    add_str(out, rep.dropped);
    add(out, ",\"kept\":");
    add_str(out, rep.kept);
    add(out, ",\"fit\":");
    add_fit(out, &fit);
    add(out, "}");
done:
    unlink(TARGET_COPY);
    remove_tree(NEW_BACKUP);
    gt7_records_free(&online);
    gt7_fit_free(&fit);
    offline_free(&s);
    free(mem);
    free(merged);
    return rc;
}

/* 0, READ_DAMAGED or READ_NOT_NOW. */
static int check_backup(const char *image, char *err, size_t errlen)
{
    offline_save s;
    char missing[512] = "", newer[512];
    job_step("Checking the backup");
    offline_read(image, image, 0, &s);
    int rc = s.usable ? 0 : s.damaged ? READ_DAMAGED : READ_NOT_NOW, broken = gt7_broken_off(&s.records);
    if (s.usable) /* every save that GT7 writes has them, also one of a career that has just begun */
        gt7_missing(&s.records, NULL, missing, sizeof(missing));
    gt7_too_new(&s.records, newer, sizeof(newer));
    if (rc)
        fail(err, errlen, "This backup %s: %s. Nothing was changed.", s.damaged ? "is damaged" : "could not be read right now", s.error);
    else if (broken)
        fail(err, errlen, "This backup is damaged: the save in it broke off, its end is missing. Nothing was changed.");
    else if (missing[0])
        fail(err, errlen, "This backup is not complete: %.200s missing. Nothing was changed.", missing);
    else if (newer[0])
        fail(err, errlen, "This backup is from a newer version of GT7 than 1.71 (%.120s). GT7 cannot read it. Nothing was changed.", newer);
    if (broken || missing[0] || newer[0])
        rc = READ_DAMAGED;
    offline_free(&s);
    return rc;
}

/* A checked backup in place of the save. */
static int put_back(const char *id, const char *uid, const char *image, const char *save, const file_id *seen, char *err, size_t errlen)
{
    if (replace_save(uid, image, save, seen, err, errlen))
        return -1;
    career_start_restore(user_of(uid), NULL);
    backup_unmark_replaced(uid, id);
    return 0;
}

int career_restore(const char *id, text *out, char *err, size_t errlen)
{
    char uid[20], dir[256], image[300], save[256], note[160];
    offline_save s;
    backup b = {0}, old = {0};
    file_id seen;
    job_steps(4);
    job_step("Checking the save");
    if (backup_find(id, uid, sizeof(uid), dir, sizeof(dir)))
        return fail(err, errlen, "This backup is not there any more.");
    snprintf(image, sizeof(image), "%s/" OFFLINE_SAVE, dir);
    save_path(uid, OFFLINE_SAVE, save, sizeof(save));
    if (!is_file(image, NULL, NULL))
        return fail(err, errlen, "This backup holds no offline save.");
    if (!is_file(save, NULL, NULL))
    {
        /* GT7 has to make one first (replace_save). The rest is done by finish_restore. */
        if (check_backup(image, err, errlen))
            return -1;
        if (!info_read(dir, &old) && !strcmp(old.kind, BACKUP_AUTO))
            backup_set_kind(id, BACKUP_KEPT); /* it must not run out of the ten */
        if (still_closed())
            return fail(err, errlen, "GT7 was started. Nothing was changed.");
        if (career_start_restore(user_of(uid), id))
            return fail(err, errlen, "Your choice could not be saved.");
        career_log("restore: %s waits until GT7 has made a save", id);
        add(out, "{\"backup\":\"\",\"waiting\":true}");
        return 0;
    }
    if (check_closed(save, err, errlen) || check_backup(image, err, errlen))
        return -1;
    job_step("Backing up the offline save");
    file_id_of(save, &seen);
    if (backup_begin(save, 0, &b, &s, err, errlen))
        return -1;
    offline_free(&s);
    snprintf(note, sizeof(note), "Before the backup %s was restored\n", id + strlen(uid) + strlen(title_id()) + 2);
    if (backup_end(uid, &b, BACKUP_RESTORE, note, err, errlen))
        return -1;
    job_step("Putting the backup in place");
    if (put_back(id, uid, image, save, &seen, err, errlen))
    {
        drop_backup(b.id, save);
        return -1;
    }
    career_log("restore: %s; the save before it is in %s", id, b.id);
    add(out, "{\"backup\":");
    add_str(out, b.id);
    add(out, ",\"waiting\":false}");
    return 0;
}

/* Back to the online save */

/* The online career in this image, for a console without the offline one: whole,
 * in the list that GT7 itself reads. 0, or -1 with the reason. */
static int read_online(const char *image, uint8_t **mem, size_t *len, char *err, size_t errlen)
{
    const char *why = "";
    char missing[512];
    gt7_records r;
    if (read_from_save(image, ONLINE_FILE, mem, len, &why))
        return fail(err, errlen, "The online save cannot be read: %s. Nothing was changed.", why);
    gt7_parse_memory(*mem, *len, NULL, &r);
    int career = gt7_has_career(&r), broken = gt7_broken_off(&r);
    gt7_missing(&r, NULL, missing, sizeof(missing));
    gt7_records_free(&r);
    if (career && !broken && !missing[0])
        return 0;
    free(*mem);
    *mem = NULL;
    if (broken)
        return fail(err, errlen, "This online save broke off, its end is missing. Nothing was changed.");
    return career ? fail(err, errlen, "This online save is not complete: %.200s missing. Nothing was changed.", missing)
                  : fail(err, errlen, "This online save holds no career. Nothing was changed.");
}

/* Does this image hold that online save? */
static int same_online(const char *image, const uint8_t *data, size_t data_len)
{
    const char *why;
    uint8_t *mem;
    size_t len;
    if (read_from_save(image, ONLINE_FILE, &mem, &len, &why))
        return 0;
    int same = data && data_len == len && !memcmp(data, mem, len);
    free(mem);
    return same;
}

int career_go_back(const char *uid, const char *source, text *out, char *err, size_t errlen)
{
    char save[256], live[256], from[300], copy[256], online_copy[256], who[20], owner[20], dir[256];
    uint64_t save_size = 0, live_size = 0, from_size = 0, copy_size = 0, online_copy_size = 0;
    uint8_t *mem = NULL, *now = NULL;
    size_t len = 0, now_len = 0;
    const char *why = "";
    file_id seen, seen_copy, seen_online, seen_online_copy;
    backup b = {0};
    offline_save s = {0};
    int replace = 0, rc = -1;
    save_path(uid, OFFLINE_SAVE, save, sizeof(save));
    save_path(uid, ONLINE_SAVE, live, sizeof(live));
    save_path(uid, OFFLINE_COPY, copy, sizeof(copy));
    save_path(uid, ONLINE_COPY, online_copy, sizeof(online_copy));
    job_steps(4);
    job_step("Checking the saves");
    if (career_source_key(source))
        source_path(uid, source, from, sizeof(from));
    else if (!backup_find(source, owner, sizeof(owner), dir, sizeof(dir)) && !strcmp(owner, uid))
        snprintf(from, sizeof(from), "%s/" ONLINE_SAVE, dir);
    else
        return fail(err, errlen, "This backup is not there any more.");
    int there = !image_size(save, &save_size), old_copy = !image_size(copy, &copy_size);
    if (image_size(live, &live_size))
        return fail(err, errlen, "There is no online save on this PS5 right now, and only GT7 can make one. Start GT7 once, close it and "
                                 "go back then. Nothing was changed.");
    if (image_size(from, &from_size))
        return fail(err, errlen, "That online save is not there any more.");
    /* The system writes the online save by itself, some seconds after GT7 was closed. */
    if (check_quiet(live, QUIET_SECONDS, err, errlen) || (there && check_closed(save, err, errlen)))
        return -1;
    file_id_of(live, &seen_online);
    file_id_of(online_copy, &seen_online_copy);
    file_id_of(save, &seen);
    file_id_of(copy, &seen_copy);
    if (read_online(from, &mem, &len, err, errlen))
        return -1;
    /* The copy goes in only when something in the save is different. */
    if (strcmp(source, "live"))
        replace = read_from_save(live, ONLINE_FILE, &now, &now_len, &why) || now_len != len || memcmp(now, mem, len);
    /* The system's copy goes, unless it is of the save that comes back. It can hold a third career. */
    int copy_leaves = strcmp(source, "live") && !image_size(online_copy, &online_copy_size) && !same_online(online_copy, mem, len);
    int copy_kept = copy_leaves && !(replace && same_online(online_copy, now, now_len));
    free(mem);
    free(now);
    if (!there && !replace && !copy_leaves)
        return fail(err, errlen, "The online save is in place already, and there is no offline career.");
    if (!enough_space(CAREER_DIR, save_size * 2 + copy_size + (copy_kept ? online_copy_size : 0) + (replace ? live_size + from_size : 0), err, errlen))
        return -1;

    job_step("Backing up the saves");
    if (there && backup_begin(save, 0, &b, &s, err, errlen))
        goto done;
    if (!there)
    {
        remove_tree(NEW_BACKUP);
        make_dir(NEW_BACKUP);
    }
    if ((replace && copy_checked(live, NEW_BACKUP "/" ONLINE_SAVE, job_copied)) ||
        (copy_kept && copy_checked(online_copy, NEW_BACKUP "/" ONLINE_COPY, job_copied)) ||
        (there && old_copy && copy_checked(copy, NEW_BACKUP "/" OFFLINE_COPY, job_copied)))
    {
        fail(err, errlen, "%s Nothing was changed.", career_game_running() ? "GT7 was started." : "The saves could not be backed up.");
        goto done;
    }
    if (still_closed())
    {
        fail(err, errlen, "GT7 was started. Nothing was changed.");
        goto done;
    }
    if (backup_end(uid, &b, BACKUP_KEPT, there ? "Before going back to the online save\n" : "The online save before another one took its place\n", err, errlen))
        goto done;
    /* Remembered choices are for a player who plays offline: the next start asks. */
    snprintf(who, sizeof(who), "user=%s", uid);
    if (career_start_ask_again(who))
        career_log("go back: the choice for the next start of %s could not be saved", uid);

    /* The online save first: whenever this ends, it is a good one, and the
     * offline save is still there or in the backup. */
    job_step("Putting the online save back");
    if (replace)
    {
        if (replace_save(uid, from, live, &seen_online, err, errlen))
        {
            if (there)
                drop_backup(b.id, save);
            else
                backup_delete(b.id);
            goto done;
        }
        rc = CAREER_CHANGED;
    }
    /* The system makes a new copy when GT7 is closed the next time. */
    if (copy_leaves && delete_seen(online_copy, &seen_online_copy))
        career_log("go back: the system's copy of the online save stays");
    job_step("Taking the offline career out");
    /* Only the file goes. GT7 is told "not there", and the PS5 clears its own
     * list. The system's copy first: with the save there, a second try works.
     * Before all of it, that the player goes on without: else a stop here ends
     * in "your save is gone" at the next start. A save that stays is noted again
     * by the next look. */
    int noted = !career_start_let_go(user_of(uid));
    if (there && (!noted || (old_copy && delete_seen(copy, &seen_copy)) || delete_seen(save, &seen)))
    {
        /* Not when it holds what was deleted: the system's copies. */
        if (!replace && !copy_kept && (!old_copy || is_file(copy, NULL, NULL)))
            drop_backup(b.id, save);
        fail(err, errlen, "%s%s The offline career is still there. Try again.",
             career_game_running() ? "GT7 was started." : job_stopping() ? "GT7 Enhanced Edition was stopped." : "The offline career could not be taken out.",
             replace ? " Your online save is back in place already." : "");
        goto done;
    }
    career_start_save_replaced(user_of(uid));
    career_log("go back: %s, online save %s%s, backup %s", uid, replace ? "from " : "as it was", replace ? from : "", b.id);
    add(out, "{\"backup\":");
    add_str(out, b.id);
    addf(out, ",\"replaced\":%s}", replace ? "true" : "false");
    rc = 0;
done:
    remove_tree(NEW_BACKUP);
    offline_free(&s);
    return rc;
}

/* Scan. What needs a mount is kept as JSON; the rest is read on every request. */

typedef struct
{
    time_t mtime;
    size_t size; /* both 0: no such file */
} file_state;

static file_state save_state(const char *uid, const char *name)
{
    char path[256];
    file_state s = {0};
    save_path(uid, name, path, sizeof(path));
    is_file(path, &s.mtime, &s.size);
    return s;
}

typedef struct
{
    uid_name uid;
    char *offline;
    char *sources;
    const char *go_back;
    time_t unread_since; /* the first of the looks in a row that could not read the save; 0: it was read */
    int readable;
    uint64_t hash; /* of what is in the save, when it is readable */
    file_state offline_file, online_file; /* at that look */
} scanned_user;

static pthread_mutex_t scan_lock = PTHREAD_MUTEX_INITIALIZER;
static scanned_user scan[USERS_MAX];
static int scan_count, scan_fresh;

static void format_time(time_t t, char *out, size_t len)
{
    struct tm tm;
    localtime_r(&t, &tm);
    strftime(out, len, "%Y-%m-%d %H:%M", &tm);
}

/* Only the values that are known. */
static void add_career(text *t, const gt7_stats *s)
{
    if (!s->has_garage && !s->has_stats)
    {
        add(t, "null");
        return;
    }
    add(t, "{");
    if (s->has_garage)
        addf(t, "\"cars\":%" PRIu32, s->cars);
    if (s->has_stats)
        addf(t, "%s\"playSeconds\":%" PRIu64 ",\"earned\":%" PRIu64 ",\"spent\":%" PRIu64 ",\"drivenKm\":%" PRIu64,
             s->has_garage ? "," : "", s->play_seconds, s->earned, s->spent, s->driven_metres / 1000);
    add(t, "}");
}

static void add_offline(text *t, const char *path, const char *usable, const gt7_stats *stats, const char *from,
                        const char *error, long unread)
{
    char when[24] = "";
    time_t mtime;
    int found = is_file(path, &mtime, NULL);
    if (found)
        format_time(mtime, when, sizeof(when));
    addf(t, "{\"found\":%s,\"usable\":%s,\"date\":\"%s\",\"from\":\"%s\",\"career\":", found ? "true" : "false", usable,
         when, from);
    add_career(t, stats);
    add(t, ",\"error\":");
    add_str(t, error);
    addf(t, ",\"unreadSeconds\":%ld}", unread);
}

/* When the looks that could not read this user's save began. */
static time_t unread_since(const char *uid, time_t now)
{
    time_t since = now;
    pthread_mutex_lock(&scan_lock);
    for (int i = 0; i < scan_count; i++)
        if (!strcmp(scan[i].uid, uid) && scan[i].unread_since && scan[i].unread_since < now)
            since = scan[i].unread_since;
    pthread_mutex_unlock(&scan_lock);
    return since;
}

/* A whole online career that GT7 can go on with. */
typedef struct
{
    int there, whole;
    uint64_t all, career; /* hashes: everything, and without what offline play writes */
} online_seen;

/* What "Go back to the online save" can do: "kept" our copy goes in, "live" the
 * save on the console stays, "ask" both hold a career and not the same one,
 * "start" GT7 has to make an online save first, "done" there is nothing left to
 * do, "" there is no online career. */
static const char *go_back(const online_seen *live, const online_seen *kept, int offline)
{
    if (!live->there)
        return kept->whole ? "start" : "";
    const char *way = !live->whole ? kept->whole ? "kept" : ""
                      : !kept->whole || live->all == kept->all ? "live"
                      : live->career == kept->career           ? "kept"
                                                               : "ask";
    return !offline && (!strcmp(way, "live") || !strcmp(way, "ask")) ? "done" : way;
}

static void scan_source(const char *uid, const char *key, const offline_save *offline, text *t, online_seen *seen)
{
    char path[320], twin[320], when[24], label[96], err[160] = "", missing[512] = "", newer[512] = "";
    time_t mtime;
    const char *why = "";
    uint8_t *mem, *merged;
    size_t mem_len, merged_len;
    gt7_records online = {0};
    gt7_fit fit = {0};
    gt7_merge_report rep;
    gt7_stats stats = {0};
    source_path(uid, key, path, sizeof(path));
    if (seen)
        memset(seen, 0, sizeof(*seen));
    if (!is_file(path, &mtime, NULL))
        return;
    if (seen)
        seen->there = 1;
    memset(&rep, 0, sizeof(rep));
    int career = 0, broken = 0, fits = 0;
    if (strcmp(key, "bu") && strcmp(key, "kept"))
        twin[0] = 0;
    else
        source_path(uid, "live", twin, sizeof(twin));
    if (look_into(path, path, *twin && is_file(twin, NULL, NULL) ? twin : NULL, ONLINE_FILE, &mem, &mem_len, &why))
        snprintf(err, sizeof(err), "%s", why);
    else
    {
        const gt7_records *pattern = offline->usable ? &offline->records : NULL;
        gt7_parse_memory(mem, mem_len, pattern, &online);
        career = gt7_has_career(&online);
        broken = gt7_broken_off(&online);
        gt7_read_stats(&online, &stats);
        if (career)
        {
            gt7_missing(&online, pattern, missing, sizeof(missing));
            gt7_too_new(&online, newer, sizeof(newer));
        }
        if (seen)
        {
            seen->whole = career && !broken && !missing[0] && !online.salvaged;
            seen->all = gt7_content_hash(&online);
            seen->career = gt7_online_hash(&online);
        }
        fits = career && !broken && !missing[0] && !gt7_fit_career(&online, NULL, &fit, NULL, 0);
        if (fits && newer[0]) /* its statistics can be read now; the cars stay those of the save */
        {
            gt7_stats now;
            gt7_read_stats(&online, &now);
            now.has_garage = stats.has_garage;
            now.cars = stats.cars;
            stats = now;
        }
        if (fits && pattern && !gt7_merge(&online, pattern, &merged, &merged_len, &rep, err, sizeof(err)))
            free(merged);
        free(mem);
    }
    format_time(mtime, when, sizeof(when));
    if (!strcmp(key, "live"))
        snprintf(label, sizeof(label), "Online save on this console");
    else if (!strcmp(key, "bu"))
        snprintf(label, sizeof(label), "The system's copy of the online save");
    else if (!strcmp(key, "kept"))
        snprintf(label, sizeof(label), "Copy made by GT7 Enhanced Edition on %.10s", when);
    else if (!strncmp(key, "mine:", 5))
        snprintf(label, sizeof(label), "File you added: %s", key + 5);
    else
        snprintf(label, sizeof(label), "File without a player: %s", key + 4);
    add(t, t->len > 1 ? ",{\"key\":" : "{\"key\":");
    add_str(t, key);
    add(t, ",\"label\":");
    add_str(t, label);
    addf(t, ",\"date\":\"%s\",\"hasCareer\":%s,\"broken\":%s,\"salvaged\":%s,\"career\":", when, career ? "true" : "false",
         broken ? "true" : "false", online.salvaged ? "true" : "false");
    add_career(t, &stats);
    add(t, ",\"missing\":");
    add_str(t, missing);
    add(t, ",\"tooNew\":");
    add_str(t, newer);
    add(t, ",\"fit\":");
    if (fits)
        add_fit(t, &fit);
    else
        add(t, "null");
    add(t, ",\"newer\":");
    add_str(t, rep.newer);
    add(t, ",\"error\":");
    add_str(t, err);
    add(t, "}");
    gt7_records_free(&online);
    gt7_fit_free(&fit);
}

/* The files in dir that were added; prefix: the start of their keys. */
static void scan_added(const char *uid, const char *dir, const char *prefix, const offline_save *offline, text *t)
{
    DIR *d = opendir(dir);
    struct dirent *e;
    while (d && (e = readdir(d)))
    {
        char key[80];
        if (!career_file_name(e->d_name))
            continue;
        snprintf(key, sizeof(key), "%s%.64s", prefix, e->d_name);
        scan_source(uid, key, offline, t, NULL);
    }
    if (d)
        closedir(d);
}

int career_scan(void)
{
    uid_name uids[USERS_MAX];
    scanned_user found[USERS_MAX];
    int count = list_users(uids), done = 0;
    for (; done < count && !still_closed(); done++)
    {
        char path[256];
        text offline = {0}, sources = {0};
        offline_save s = {0};
        gt7_stats stats = {0};
        scanned_user *u = &found[done];
        memset(u, 0, sizeof(*u));
        memcpy(u->uid, uids[done], sizeof(uid_name));
        /* Before the look: what is written during it counts as changed. */
        u->offline_file = save_state(u->uid, OFFLINE_SAVE);
        u->online_file = save_state(u->uid, ONLINE_SAVE);
        note_offline(u->uid);
        save_path(uids[done], OFFLINE_SAVE, path, sizeof(path));
        if (is_file(path, NULL, NULL))
            offline_read(path, path, 1, &s);
        u->readable = s.usable;
        if (s.usable)
        {
            gt7_read_stats(&s.records, &stats);
            u->hash = gt7_content_hash(&s.records);
        }
        int unread = !s.usable && !s.damaged && s.error[0];
        time_t now = time(NULL);
        if (unread)
            u->unread_since = unread_since(u->uid, now);
        add_offline(&offline, path, s.usable ? "true" : unread ? "null" : "false", &stats, s.usable ? "save" : "", s.error,
                    unread ? (long)(now - u->unread_since) : 0);
        add(&sources, "[");
        online_seen live, kept;
        scan_source(uids[done], "live", &s, &sources, &live);
        scan_source(uids[done], "kept", &s, &sources, &kept);
        scan_source(uids[done], "bu", &s, &sources, NULL);
        u->go_back = go_back(&live, &kept, u->offline_file.size != 0);
        snprintf(path, sizeof(path), ADDED_DIR "/%s%s", title_mark(), uids[done]);
        scan_added(uids[done], path, "mine:", &s, &sources);
        if (!*title_mark())
            scan_added(uids[done], ADDED_DIR, "add:", &s, &sources);
        add(&sources, "]");
        offline_free(&s);
        u->offline = offline.s;
        u->sources = sources.s;
    }
    int complete = done == count && !still_closed();
    pthread_mutex_lock(&scan_lock);
    if (complete)
    {
        for (int i = 0; i < scan_count; i++)
        {
            free(scan[i].offline);
            free(scan[i].sources);
        }
        memcpy(scan, found, sizeof(found[0]) * (size_t)count);
        scan_count = count;
        scan_fresh = 1;
    }
    pthread_mutex_unlock(&scan_lock);
    for (int i = 0; !complete && i < done; i++)
    {
        free(found[i].offline);
        free(found[i].sources);
    }
    return complete ? 0 : -1;
}

static int same_state(file_state a, file_state b)
{
    return a.mtime == b.mtime && a.size == b.size;
}

/* The user's save as it was last read. NULL when it was not read, or when GT7,
 * a save manager or anybody else changed it since. Call with scan_lock held. */
static const scanned_user *still_known(const char *uid)
{
    for (int i = 0; i < scan_count; i++)
        if (!strcmp(scan[i].uid, uid))
            return same_state(scan[i].offline_file, save_state(uid, OFFLINE_SAVE)) &&
                           same_state(scan[i].online_file, save_state(uid, ONLINE_SAVE))
                       ? &scan[i]
                       : NULL;
    return NULL;
}

/* Can GT7 go on with what is there, without the backup that waits? Not with the
 * empty save that was made for it. */
int career_can_go_on(const char *uid)
{
    char save[256];
    save_path(uid, OFFLINE_SAVE, save, sizeof(save));
    if (!is_file(save, NULL, NULL))
        return 1;
    pthread_mutex_lock(&scan_lock);
    const scanned_user *known = still_known(uid);
    int good = known && known->readable;
    pthread_mutex_unlock(&scan_lock);
    return good;
}

void career_scan_outdated(void)
{
    pthread_mutex_lock(&scan_lock);
    scan_fresh = 0;
    pthread_mutex_unlock(&scan_lock);
}

int career_scan_fresh(void)
{
    uid_name uids[USERS_MAX];
    int count = list_users(uids);
    pthread_mutex_lock(&scan_lock);
    for (int i = 0; i < count && scan_fresh; i++)
        scan_fresh = still_known(uids[i]) != NULL;
    int fresh = scan_fresh;
    pthread_mutex_unlock(&scan_lock);
    return fresh;
}

/* now: the user's save as it is, or NULL when that is not known. */
static void add_backups(const backup_list *list, const scanned_user *now, text *t)
{
    static const char *const files[] = {OFFLINE_SAVE, ONLINE_SAVE, OFFLINE_COPY, ONLINE_COPY, "gt7save.before.bin", "gt7save.after.bin"};
    add(t, ",\"backups\":[");
    for (size_t i = 0; i < list->count; i++)
    {
        const backup *b = &list->items[i];
        char path[256], note[200] = "";
        uint8_t *raw;
        size_t n;
        snprintf(path, sizeof(path), BACKUP_DIR "/%s/note.txt", b->id);
        if (!read_file(path, &raw, &n))
        {
            raw[n] = 0;
            snprintf(note, sizeof(note), "%.*s", (int)strcspn((char *)raw, "\n"), (char *)raw);
            free(raw);
        }
        const char *s = strstr(b->id, title_id()) + strlen(title_id()) + 1; /* YYYYMMDD-HHMMSS */
        add(t, i ? ",{\"id\":" : "{\"id\":");
        add_str(t, b->id);
        if (strlen(s) >= 15)
            addf(t, ",\"date\":\"%.4s-%.2s-%.2s %.2s:%.2s:%.2s\"", s, s + 4, s + 6, s + 9, s + 11, s + 13);
        else
            add(t, ",\"date\":\"\"");
        add(t, ",\"kind\":");
        add_str(t, b->kind);
        add(t, ",\"note\":");
        add_str(t, note);
        add(t, ",\"career\":");
        add_career(t, &b->stats);
        addf(t, ",\"same\":%s,\"files\":[", now && now->readable && b->readable && b->hash == now->hash ? "true" : "false");
        int first = 1;
        for (size_t f = 0; f < sizeof(files) / sizeof(files[0]); f++)
        {
            size_t size;
            snprintf(path, sizeof(path), BACKUP_DIR "/%s/%s", b->id, files[f]);
            if (!is_file(path, NULL, &size))
                continue;
            addf(t, "%s{\"name\":\"%s\",\"size\":%zu}", first ? "" : ",", files[f], size);
            first = 0;
        }
        add(t, "]}");
    }
    add(t, "]");
}

void career_users_json(text *t)
{
    uid_name uids[USERS_MAX];
    int count = list_users(uids);
    add(t, "[");
    pthread_mutex_lock(&scan_lock);
    for (int i = 0; i < count; i++)
    {
        char name[40];
        backup_list list;
        const scanned_user *known = NULL;
        if (backup_list_read(uids[i], &list))
            continue;
        for (int k = 0; k < scan_count; k++)
            if (!strcmp(scan[k].uid, uids[i]))
                known = &scan[k];
        user_name(uids[i], name, sizeof(name));
        addf(t, "%s{\"uid\":\"%s\",\"name\":", t->s[t->len - 1] == '[' ? "" : ",", uids[i]);
        add_str(t, name);
        add(t, ",\"offline\":");
        if (known && known->offline)
            add(t, known->offline);
        else
        {
            /* Not read yet: the newest backup tells what was in it. */
            char path[256];
            const gt7_stats none = {0};
            const backup *last = backup_newest(&list);
            save_path(uids[i], OFFLINE_SAVE, path, sizeof(path));
            add_offline(t, path, "null", last ? &last->stats : &none, last ? "backup" : "", "", 0);
        }
        add(t, ",\"sources\":");
        add(t, known && known->sources ? known->sources : "[]");
        addf(t, ",\"goBack\":\"%s\"", known ? known->go_back : "");
        /* Read now: a start of GT7 can change both. */
        char save[256], waits[80] = "", owner[20], dir[256];
        save_path(uids[i], OFFLINE_SAVE, save, sizeof(save));
        addf(t, ",\"gone\":%s,\"restoring\":", !is_file(save, NULL, NULL) && career_start_expected(user_of(uids[i])) == 1 ? "true" : "false");
        if (career_start_restoring(user_of(uids[i]), waits, sizeof(waits)) && backup_find(waits, owner, sizeof(owner), dir, sizeof(dir)))
            waits[0] = 0;
        add_str(t, waits);
        const backup *import = backup_last_import(&list);
        add(t, ",\"lastImport\":");
        add_str(t, import ? import->id : "");
        add_backups(&list, still_known(uids[i]), t);
        add(t, "}");
        backup_list_free(&list);
    }
    pthread_mutex_unlock(&scan_lock);
    add(t, "]");
}
