/* SPDX-License-Identifier: GPL-3.0-only */
#include "career_jobs.h"

#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "career_backup.h"
#include "career_files.h"
#include "career_import.h"
#include "career_start.h"
#include "title.h"
#include "form.h"
#include "notify.h"

#ifndef POLL_MICROSECONDS
#define POLL_MICROSECONDS 250000u
#endif
/* Polls between two looks at the process list, and before a new try when the
 * console still has the save open. */
#define GAME_POLLS 8
#define RETRY_POLLS 240
/* New tries for a save that could not be read, before the player is told. */
#define READ_TRIES 3

typedef enum
{
    JOB_NONE,
    JOB_WAITING,
    JOB_RUNNING,
    JOB_DONE,
    JOB_FAILED
} job_status;

static struct
{
    unsigned id;
    job_status status;
    char kind[16]; /* move, restore, backup, start-anyway, import-at-start, go-back */
    char uid[20];
    char source[80]; /* or the backup's id */
    int dry;
    unsigned step, steps, percent;
    char name[48];
    char *result;
    char error[320];
} job;

static pthread_mutex_t job_lock = PTHREAD_MUTEX_INITIALIZER;
/* Held while anything works on saves or backups. */
static pthread_mutex_t work_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_t worker;
static int worker_created;
static atomic_int stopping, scan_wanted, scanning, backing_up;
static atomic_int other_payload; /* another one works on the saves */
static char auto_message[320], auto_date[24];
static int copied; /* career_online_copied */
static char copy_error[320];

/* Progress. The automatic work reports too; only a job shows it. */

void job_steps(unsigned total)
{
    pthread_mutex_lock(&job_lock);
    if (job.status == JOB_RUNNING)
    {
        job.steps = total;
        job.step = 0;
    }
    pthread_mutex_unlock(&job_lock);
}

void job_step(const char *name)
{
    pthread_mutex_lock(&job_lock);
    if (job.status == JOB_RUNNING)
    {
        job.step++;
        job.percent = job.steps ? (job.step - 1) * 100 / job.steps : 0;
        snprintf(job.name, sizeof(job.name), "%s", name);
    }
    pthread_mutex_unlock(&job_lock);
}

int job_stopping(void)
{
    return atomic_load(&stopping);
}

int job_copied(uint64_t done, uint64_t total)
{
    pthread_mutex_lock(&job_lock);
    if (job.status == JOB_RUNNING && job.steps && total)
        job.percent = (unsigned)(((job.step - 1) * 100 + done * 100 / total) / job.steps);
    pthread_mutex_unlock(&job_lock);
    return job_stopping() || career_game_running();
}

static void run_job(void)
{
    text out = {0};
    char err[320] = "", kind[sizeof(job.kind)], uid[20], source[80];
    pthread_mutex_lock(&job_lock);
    job.status = JOB_RUNNING;
    memcpy(kind, job.kind, sizeof(kind));
    memcpy(uid, job.uid, sizeof(uid));
    memcpy(source, job.source, sizeof(source));
    int dry = job.dry;
    pthread_mutex_unlock(&job_lock);

    int rc = !strcmp(kind, "move")           ? career_move(uid, source, dry, &out, err, sizeof(err))
             : !strcmp(kind, "restore")      ? career_restore(source, &out, err, sizeof(err))
             : !strcmp(kind, "import-at-start") ? career_import_next(uid, &out, err, sizeof(err))
             : !strcmp(kind, "go-back")      ? career_go_back(uid, source, &out, err, sizeof(err))
             : !strcmp(kind, "start-anyway") ? career_start_anyway(uid, &out, err, sizeof(err))
                                             : career_backup(uid, &out, err, sizeof(err));
    if (rc && rc != CAREER_CHANGED && job_stopping())
        snprintf(err, sizeof(err), "GT7 Enhanced Edition was stopped. Nothing was changed.");
    if (rc)
        career_log("%s: %s", kind, err);
    if (!dry)
        career_scan_outdated();

    int waits = !rc && !strcmp(kind, "restore") && strstr(out.s, "\"waiting\":true");
    pthread_mutex_lock(&job_lock);
    if (rc)
        snprintf(job.error, sizeof(job.error), "%s", err);
    else
    {
        job.result = out.s;
        out.s = NULL;
        job.percent = 100;
        /* What was wrong with the save before, if anything, was about that one. */
        if (!dry && (!strcmp(kind, "move") || !strcmp(kind, "restore") || !strcmp(kind, "go-back")))
            auto_message[0] = 0;
    }
    job.status = rc ? JOB_FAILED : JOB_DONE;
    pthread_mutex_unlock(&job_lock);
    free(out.s);
    if (!rc && !dry && !strcmp(kind, "move"))
        notify("GT7 EE: Your online career is now the offline career. Start GT7 to play it.");
    else if (!rc && !strcmp(kind, "restore"))
        notify(waits ? "GT7 EE: Start GT7 now. It makes room for the backup and closes again."
                     : "GT7 EE: The backup is restored. Start GT7 to play it.");
    else if (!rc && !strcmp(kind, "go-back"))
        notify("GT7 EE: Back to the online save. What was there before is in Backups.");
}

static void set_copied(int state, const char *why)
{
    pthread_mutex_lock(&job_lock);
    copied = state;
    snprintf(copy_error, sizeof(copy_error), "%s", why);
    pthread_mutex_unlock(&job_lock);
}

int career_online_copied(char *why, size_t len)
{
    pthread_mutex_lock(&job_lock);
    int state = copied;
    snprintf(why, len, "%s", copy_error);
    pthread_mutex_unlock(&job_lock);
    return state;
}

enum
{
    DONE,
    TRY_AGAIN,
    COPY_AGAIN /* an online copy failed, so the backups wait for the next one */
};
/* The online copies of all users come first: they cannot be made up for later. */
static int run_after_game(int no_game, int last_try, int copy_again)
{
    char err[320] = "", now[24];
    time_t t = time(NULL);
    struct tm tm;
    static char told[320]; /* the same trouble is told once */
    atomic_store(&backing_up, 1);
    int online = career_keep_online(no_game, err, sizeof(err));
    set_copied(online ? -1 : 1, online == 1 ? career_game_running() ? "GT7 was started." : "The console has GT7's save open." : err);
    int rc = online == 1 || (online && copy_again) ? online : career_after_game(err, sizeof(err));
    atomic_store(&backing_up, 0);
    if (rc != 1 && online)
        rc = rc == 2 ? 2 : online;
    if (rc == 1 || (rc == 2 && !last_try))
    {
        pthread_mutex_lock(&job_lock);
        if (rc == 2)
            snprintf(auto_message, sizeof(auto_message), "%s", err);
        else if (!career_game_running() && !job_stopping())
            snprintf(auto_message, sizeof(auto_message), "The console still has GT7's save open. The backup is tried again.");
        pthread_mutex_unlock(&job_lock);
        return TRY_AGAIN;
    }
    localtime_r(&t, &tm);
    strftime(now, sizeof(now), "%Y-%m-%d %H:%M", &tm);
    pthread_mutex_lock(&job_lock);
    memcpy(auto_date, now, sizeof(auto_date));
    memcpy(auto_message, err, sizeof(auto_message));
    pthread_mutex_unlock(&job_lock);
    if (rc && !(online && copy_again) && strcmp(told, err))
        notify("GT7 EE: No automatic backup. %s", err);
    snprintf(told, sizeof(told), "%s", rc ? err : "");
    return online == -1 ? COPY_AGAIN : DONE;
}

static void *work(void *unused)
{
    (void)unused;
    pthread_mutex_lock(&work_lock);
    make_dir(CAREER_DIR);
    int held;
    while ((held = lock_file(CAREER_DIR "/lock")) == -1 && !job_stopping())
    {
        if (!atomic_exchange(&other_payload, 1))
            set_copied(-1, "Another GT7 Enhanced Edition is still running.");
        usleep(POLL_MICROSECONDS);
    }
    if (held == -2)
        career_log("the saves could not be locked against another payload");
    if (atomic_exchange(&other_payload, 0))
        set_copied(0, "");
    int ready = held != -1 && !career_prepare();
    pthread_mutex_unlock(&work_lock);
    if (!ready && !job_stopping())
        career_log("the save folders could not be made");
    int after_game = TRY_AGAIN, closed = 0, no_game = 1, tries = 0;
    for (unsigned poll = 0, retry_at = 0; !job_stopping(); poll++)
    {
        if (poll % GAME_POLLS == 0)
        {
            int running = career_game_running();
            closed = !running;
            if (running)
            {
                after_game = TRY_AGAIN;
                no_game = tries = 0;
                retry_at = poll;
                set_copied(0, "");
            }
        }
        pthread_mutex_lock(&job_lock);
        int wanted = job.status == JOB_WAITING;
        pthread_mutex_unlock(&job_lock);
        if (wanted)
        {
            pthread_mutex_lock(&work_lock);
            run_job();
            pthread_mutex_unlock(&work_lock);
        }
        else if (closed && after_game && (int)(poll - retry_at) >= 0)
        {
            pthread_mutex_lock(&work_lock);
            after_game = run_after_game(no_game, tries >= READ_TRIES, after_game == COPY_AGAIN);
            tries = after_game == COPY_AGAIN ? 0 : tries + 1;
            pthread_mutex_unlock(&work_lock);
            retry_at = poll + RETRY_POLLS;
        }
        else if (closed && atomic_exchange(&scan_wanted, 0))
        {
            atomic_store(&scanning, 1);
            pthread_mutex_lock(&work_lock);
            career_scan();
            pthread_mutex_unlock(&work_lock);
            atomic_store(&scanning, 0);
        }
        else
            usleep(POLL_MICROSECONDS);
    }
    if (held >= 0)
        close(held);
    return NULL;
}

int career_start(int (*game_running)(void))
{
    pthread_attr_t attr;
    career_game_running = game_running;
    atomic_store(&stopping, 0);
    if (pthread_attr_init(&attr))
        return -1;
    pthread_attr_setstacksize(&attr, 1 << 20);
    set_copied(0, "");
    worker_created = !pthread_create(&worker, &attr, work, NULL);
    if (!worker_created)
        set_copied(-1, "The save worker could not be started.");
    pthread_attr_destroy(&attr);
    return worker_created ? 0 : -1;
}

void career_stop(void)
{
    atomic_store(&stopping, 1);
    if (worker_created)
        pthread_join(worker, NULL);
    worker_created = 0;
}

/* Replies */

static int reply(char **out, int code, const char *msg)
{
    *out = strdup(msg);
    return code;
}

/* The value of key in a form body or query string. Returns 1 when the key is not
 * there and -1, with out empty, for a value that is empty, not well encoded, too
 * long or, decoded, has anything but letters, digits and ".:_-". */
static int field(const char *form, const char *key, char *out, size_t len)
{
    size_t klen = strlen(key);
    out[0] = 0;
    for (const char *p = form; p && *p; p = strchr(p, '&'), p = p ? p + 1 : NULL)
    {
        if (strncmp(p, key, klen) || p[klen] != '=')
            continue;
        if (form_value(p + klen + 1, out, len) > 0 &&
            !out[strspn(out, "0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ.:_-")])
            return 0;
        out[0] = 0;
        return -1;
    }
    return 1;
}

/* Call with job_lock held. */
static void add_job(text *t)
{
    static const char *const names[] = {"none", "waiting", "running", "done", "failed"};
    if (job.status == JOB_NONE)
    {
        add(t, "null");
        return;
    }
    addf(t, "{\"id\":%u,\"kind\":\"%s\",\"dry\":%s,\"uid\":\"%s\",\"state\":\"%s\",\"step\":%u,\"steps\":%u,\"percent\":%u,\"name\":",
         job.id, job.kind, job.dry ? "true" : "false", job.uid, names[job.status], job.step, job.steps, job.percent);
    add_str(t, job.name);
    add(t, ",\"result\":");
    add(t, job.result ? job.result : "null");
    add(t, ",\"error\":");
    add_str(t, job.error);
    add(t, "}");
}

int career_job(char **out)
{
    text t = {0};
    pthread_mutex_lock(&job_lock);
    add_job(&t);
    pthread_mutex_unlock(&job_lock);
    *out = t.s;
    return t.s ? 200 : 500;
}

int career_state(int rescan, uint32_t foreground, char **out)
{
    int running = career_game_running();
    if (rescan)
        career_scan_outdated();
    int fresh = career_scan_fresh();
    if (!fresh && !atomic_load(&scanning))
        atomic_store(&scan_wanted, 1);
    text t = {0};
    addf(&t, "{\"gameRunning\":%s,\"scanned\":%s,\"scanning\":%s,\"job\":", running ? "true" : "false",
         fresh ? "true" : "false", !fresh && !running ? "true" : "false");
    pthread_mutex_lock(&job_lock);
    add_job(&t);
    addf(&t, ",\"auto\":{\"running\":%s,\"checked\":\"%s\",\"error\":", atomic_load(&backing_up) ? "true" : "false",
         auto_date);
    add_str(&t, auto_message);
    pthread_mutex_unlock(&job_lock);
    char user[12] = "";
    if (foreground)
        snprintf(user, sizeof(user), "%08x", (unsigned)foreground);
    addf(&t, "},\"foreground\":\"%s\",\"users\":", user);
    career_users_json(&t);
    add(&t, "}");
    *out = t.s;
    return t.s ? 200 : 500;
}

static int queue(const char *kind, const char *uid, const char *source, int dry, char **out)
{
    if (career_game_running())
        return reply(out, 409, "GT7 is running. Close it first.");
    if (atomic_load(&other_payload))
        return reply(out, 409, "Another GT7 Enhanced Edition is still running and works on the saves.");
    pthread_mutex_lock(&job_lock);
    if (!worker_created || job.status == JOB_WAITING || job.status == JOB_RUNNING)
    {
        pthread_mutex_unlock(&job_lock);
        return reply(out, 409, worker_created ? "Another save job is still running." : "Save jobs are not available.");
    }
    free(job.result);
    unsigned id = job.id + 1;
    memset(&job, 0, sizeof(job));
    job.id = id;
    job.dry = dry;
    snprintf(job.kind, sizeof(job.kind), "%s", kind);
    snprintf(job.uid, sizeof(job.uid), "%s", uid);
    snprintf(job.source, sizeof(job.source), "%s", source);
    job.status = JOB_WAITING;
    pthread_mutex_unlock(&job_lock);
    return career_job(out);
}

/* The place of an added file: name, and uid when it belongs to a player. Makes no
 * folder. -1 when the request names no such file or a player who is not there. */
static int added_path(const char *form, char *uid, size_t uidlen, char *path, size_t len)
{
    char name[72];
    int owner = field(form, "uid", uid, uidlen);
    if (owner < 0 || (owner && *title_mark()) || (!owner && !career_user_known(uid)) || field(form, "name", name, sizeof(name)) || !career_file_name(name))
        return -1;
    snprintf(path, len, ADDED_DIR "/%s%s%s%s", title_mark(), uid, *uid ? "/" : "", name);
    return 0;
}

/* Small changes to the folders, done at once when the worker is idle: the backup
 * id goes, or the added file. */
static int remove_now(const char *id, const char *added, char **out)
{
    if (pthread_mutex_trylock(&work_lock))
        return reply(out, 409, "The saves are being worked on. Try again in a moment.");
    int rc = id ? backup_delete(id) : unlink(added);
    if (id && !rc)
        career_backup_deleted(id);
    pthread_mutex_unlock(&work_lock);
    if (rc)
        return reply(out, 409, id ? "The backup could not be deleted." : "The file could not be removed.");
    career_log("deleted %s", id ? id : added);
    if (added)
        career_scan_outdated();
    return reply(out, 200, "{}");
}

/* The player goes on without the offline save that is gone, or only without the
 * backup that waits. */
static int change_now(const char *uid, int let_go, char **out)
{
    uint32_t user = (uint32_t)strtoul(uid, NULL, 16);
    if (pthread_mutex_trylock(&work_lock))
        return reply(out, 409, "The saves are being worked on. Try again in a moment.");
    int can = career_can_go_on(uid), rc = !can ? 0 : let_go ? career_start_let_go(user) : career_start_restore(user, NULL);
    pthread_mutex_unlock(&work_lock);
    if (!can)
        return reply(out, 409, "The save that is there holds no career that GT7 can open. Restore a backup.");
    if (rc)
        return reply(out, 500, "Your choice could not be saved.");
    career_log(let_go ? "%s goes on without the offline save" : "%s: the backup does not wait any more", uid);
    return reply(out, 200, "{}");
}

int career_post_action(const char *action, const char *body, char **out)
{
    char uid[20], source[80], id[80], dir[256], dry[4];
    if (!strcmp(action, "move"))
    {
        if (field(body, "uid", uid, sizeof(uid)) || !career_uid(uid) || field(body, "source", source, sizeof(source)) ||
            !career_source_key(source))
            return reply(out, 400, "Unknown user or online save.");
        if (field(body, "dry", dry, sizeof(dry)) < 0 || (*dry && strcmp(dry, "0") && strcmp(dry, "1")))
            return reply(out, 400, "Invalid request");
        return queue("move", uid, source, !strcmp(dry, "1"), out);
    }
    if (!strcmp(action, "go-back"))
        return field(body, "uid", uid, sizeof(uid)) || !career_uid(uid) || field(body, "source", source, sizeof(source)) ||
                       (strcmp(source, "live") && strcmp(source, "kept") && backup_find(source, id, sizeof(id), dir, sizeof(dir)))
                   ? reply(out, 400, "Unknown user or online save.")
                   : queue("go-back", uid, source, 0, out);
    if (!strcmp(action, "backup"))
        return field(body, "uid", uid, sizeof(uid)) || !career_uid(uid) ? reply(out, 400, "Unknown user.")
                                                                        : queue("backup", uid, "", 0, out);
    if (!strcmp(action, "start-anyway") || !strcmp(action, "import-at-start"))
        return field(body, "uid", uid, sizeof(uid)) || !career_uid(uid) ? reply(out, 400, "Unknown user.")
                                                                        : queue(action, uid, "", 0, out);
    if (!strcmp(action, "restore") || !strcmp(action, "delete"))
    {
        if (field(body, "id", id, sizeof(id)) || backup_find(id, uid, sizeof(uid), dir, sizeof(dir)))
            return reply(out, 400, "Unknown backup.");
        return !strcmp(action, "restore") ? queue("restore", uid, id, 0, out) : remove_now(id, NULL, out);
    }
    if (!strcmp(action, "let-go") || !strcmp(action, "cancel-restore"))
        return field(body, "uid", uid, sizeof(uid)) || !career_uid(uid) ? reply(out, 400, "Unknown user.")
                                                                        : change_now(uid, !strcmp(action, "let-go"), out);
    if (!strcmp(action, "remove-added"))
        return added_path(body, uid, sizeof(uid), dir, sizeof(dir)) ? reply(out, 400, "Unknown file.") : remove_now(NULL, dir, out);
    return reply(out, 404, "Not found");
}

int career_download_path(const char *query, char *path, size_t len, char *name, size_t namelen)
{
    char id[80], uid[20], dir[256];
    if (field(query, "id", id, sizeof(id)) || field(query, "file", name, namelen) || !career_file_name(name) ||
        backup_find(id, uid, sizeof(uid), dir, sizeof(dir)))
        return -1;
    snprintf(path, len, "%s/%s", dir, name);
    return is_file(path, NULL, NULL) ? 0 : -1;
}

int career_upload_path(const char *query, char *path, size_t len, char *part, size_t partlen)
{
    char uid[20], folder[256];
    if (added_path(query, uid, sizeof(uid), path, len))
        return -1;
    snprintf(folder, sizeof(folder), ADDED_DIR "/%s%s", title_mark(), uid);
    if (*uid && make_dir(folder))
        return -1;
    snprintf(part, partlen, UPLOAD_PART);
    return 0;
}

void career_upload_done(const char *path, size_t size)
{
    career_log("added the online save %s (%zu bytes)", path, size);
    career_scan_outdated();
}
