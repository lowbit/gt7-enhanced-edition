/* SPDX-License-Identifier: GPL-3.0-only
 *
 * Host test of the save code: move, backup, prune, restore, the kept online
 * copy and the worker thread, with made-up saves. Each job is also ended at
 * every single file operation, run with a disk that fills up at every one, and
 * with GT7 starting at every check. After each, the save must be the old one or
 * the new one, whole, and no earlier backup may be touched.
 *
 * An image here is a file that holds one inner file; mounting unpacks it.
 */
#include <dirent.h>
#include <fcntl.h>
#include <signal.h>
#include <stdarg.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include "career.h"
#include "career_backup.h"
#include "career_files.h"
#include "career_import.h"
#include "career_jobs.h"
#include "career_known.h"
#include "career_start.h"
#include "made_career.h"
#include "save_image.h"
#include "title.h"

#define UID "1a2b3c4d"
/* The whole test runs once for each copy of GT7, beside saves of the other one that nobody may touch. */
#ifndef EUROPE
#define TITLE TITLE_USUAL
#define MARK ""
#define OTHER_TITLE TITLE_EUROPE
#define OTHER_MARK TITLE_EUROPE "-"
#else
#define TITLE TITLE_EUROPE
#define MARK TITLE_EUROPE "-"
#define OTHER_TITLE TITLE_USUAL
#define OTHER_MARK ""
#endif
#define SAVES USER_HOME "/" UID "/savedata_prospero/" TITLE
#define OFFLINE SAVES "/sdimg_gt7offline"
#define ONLINE SAVES "/sdimg_sce_sdmemory"
#define ONLINE_COPY SAVES "/sdimg_sce_bu_sce_sdmemory"
#define OFFLINE_COPY SAVES "/sdimg_sce_bu_gt7offline"
#define KEPT KEPT_DIR "/" MARK UID "/" ONLINE_SAVE
#define TEMPLATE "build/saves-template"
#define IMAGE_SIZE (2500u << 10)
#define CRASHED 77

#define CHECK(c)                                                                                                        \
    do                                                                                                                  \
    {                                                                                                                   \
        if (!(c))                                                                                                       \
        {                                                                                                               \
            fprintf(stderr, "FAIL %s:%d (%s %d): %s [%s]\n", __FILE__, __LINE__, phase, fault_at, #c, err);             \
            exit(1);                                                                                                    \
        }                                                                                                               \
    } while (0)

static const char *phase = "";
static char err[320];
static char notified[600];
static _Atomic int notes;

void notify(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(notified, sizeof(notified), fmt, ap);
    va_end(ap);
    notes++;
}

/* Faults */

static enum { NO_FAULT, CRASH, DISK_FULL } fault_mode;
static int fault_at, fault_count;

static int rights;
static int asked; /* for GT7, since the rights were taken */
static _Atomic int disk_full, space_checks, folders;

int career_fault(const char *op)
{
    if (disk_full && !strcmp(op, "space"))
        return ++space_checks;
    folders += !strcmp(op, "mkdir");
    /* A launch of GT7 waits for the rights: nothing long while they are taken. */
    if (!strcmp(op, "write") || !strcmp(op, "fsync"))
        CHECK(!rights);
    /* A save changes only right after the question whether GT7 runs. */
    if (!strcmp(op, "remove") || (!strcmp(op, "rename") && rights))
        CHECK(rights && asked);
    if (!fault_mode)
        return 0;
    fault_count++;
    if (fault_mode == CRASH)
    {
        if (fault_count == fault_at)
            _exit(CRASHED);
        return 0;
    }
    if (!strcmp(op, "unlink") || !strcmp(op, "opendir"))
        return 0;
    return !strcmp(op, "rename") || !strcmp(op, "remove") || !strcmp(op, "space") ? fault_count == fault_at : fault_count >= fault_at;
}

static int game_checks, game_starts_at;
static _Atomic int game;
static int mounts, mounts_before_game;
static int mounts_fail; /* so many next ones; -1 all */
static int mounts_fail_after; /* that many good ones first */
static int unmount_fails_at; /* the nth from now */

static int system_writes_at; /* the nth question from now: the system writes the online save after GT7 was closed */
static void system_writes(void);

static int running(void)
{
    asked = 1;
    if (system_writes_at && !--system_writes_at)
        system_writes();
    if (game_starts_at && ++game_checks >= game_starts_at)
    {
        if (game_checks == game_starts_at)
            mounts_before_game = mounts;
        return 1;
    }
    return game;
}

/* The fake console */

static char mounted[300], inner_name[32];

int save_rights_begin(void)
{
    CHECK(!rights);
    rights = 1;
    asked = 0;
    return 0;
}
void save_rights_end(void)
{
    CHECK(rights);
    rights = 0;
}
int save_in_use(void) { return 0; }

static void put_file(const char *path, const void *data, size_t len)
{
    FILE *f = fopen(path, "wb");
    if (!f || fwrite(data, 1, len, f) != len || fclose(f))
        abort();
}

static void write_image(const char *path, const char *name, const uint8_t *data, size_t len)
{
    uint8_t *image = calloc(1, IMAGE_SIZE);
    if (!image || len + 64 > IMAGE_SIZE)
        abort();
    memcpy(image, "IMG1", 4);
    memcpy(image + 8, name, strlen(name));
    memcpy(image + 40, &len, sizeof(len));
    memcpy(image + 64, data, len);
    put_file(path, image, IMAGE_SIZE);
    free(image);
}

int save_mount(const char *image, int (*ready)(void))
{
    uint8_t *raw;
    size_t len, n;
    CHECK(!mounted[0] && !rights);
    if (ready())
        return -1;
    mounts++;
    CHECK(!strncmp(image, WORK_DIR, strlen(WORK_DIR))); /* never the save itself */
    if (mounts_fail && mounts_fail_after)
        mounts_fail_after--;
    else if (mounts_fail)
    {
        mounts_fail -= mounts_fail > 0;
        return -1;
    }
    if (read_file(image, &raw, &len))
        return -1;
    if (len != IMAGE_SIZE || memcmp(raw, "IMG1", 4))
    {
        free(raw);
        return -1;
    }
    memcpy(&n, raw + 40, sizeof(n));
    char path[300];
    snprintf(inner_name, sizeof(inner_name), "%s", (char *)raw + 8);
    snprintf(path, sizeof(path), MNT_DIR "/%s", inner_name);
    put_file(path, raw + 64, n);
    free(raw);
    snprintf(mounted, sizeof(mounted), "%s", image);
    return 0;
}

int save_unmount(void)
{
    char path[300];
    uint8_t *raw;
    size_t len;
    CHECK(mounted[0]);
    if (unmount_fails_at && !--unmount_fails_at)
    {
        save_unmount_stale(); /* what was written did not reach the image */
        make_dir(MNT_DIR);
        return -1;
    }
    snprintf(path, sizeof(path), MNT_DIR "/%s", inner_name);
    CHECK(!read_file(path, &raw, &len));
    write_image(mounted, inner_name, raw, len);
    free(raw);
    unlink(path);
    mounted[0] = 0;
    return 0;
}

void save_unmount_stale(void)
{
    mounted[0] = 0;
    remove_tree(MNT_DIR);
}

/* Fixtures */

static const made_career online_career = {.seed = 7, .cars = 40, .played = 700000, .earned = 60000000, .spent = 59000000, .driven = 24000000};
static const made_career offline_career = {.seed = 9, .cars = 3, .played = 10000, .earned = 150000, .spent = 14000, .driven = 119000, .stamp = 0x1000};

static void put_offline_save(const made_career *c)
{
    bytes b = made_offline(c);
    write_image(OFFLINE, "gt7save.bin", b.data, b.len);
    free(b.data);
}

/* Every online save gets a time of its own: a save without a career is known by it. */
static void write_online(const char *path, const bytes *b)
{
    static int count;
    struct timespec t[2] = {{.tv_sec = time(NULL) - 100000 + ++count}};
    t[1] = t[0];
    write_image(path, "memory.dat", b->data, b->len);
    CHECK(!utimensat(AT_FDCWD, path, t, 0));
}
static void put_online_save(const char *path, const made_career *c, int career)
{
    bytes b = made_memory(c, career);
    write_online(path, &b);
    free(b.data);
}

static void shell(const char *command)
{
    if (system(command))
        abort();
}

/* A career with the other copy of GT7: its saves, and everything the payload keeps about it. */
#define OTHER_SAVES USER_HOME "/" UID "/savedata_prospero/" OTHER_TITLE
#define OTHER_BACKUP BACKUP_DIR "/" UID "-" OTHER_TITLE "-20261201-120000"
static const char *const others[] = {
    OTHER_SAVES "/sdimg_gt7offline", OTHER_SAVES "/sdimg_sce_sdmemory", OTHER_SAVES "/sdimg_sce_bu_sce_sdmemory", OTHER_SAVES "/" STAGED_NAME,
    OTHER_BACKUP "/sdimg_gt7offline", OTHER_BACKUP "/info.txt", KEPT_DIR "/" OTHER_MARK UID "/" ONLINE_SAVE, ADDED_DIR "/" OTHER_MARK UID "/other_added",
    CAREER_DIR "/" OTHER_MARK "restore-" UID, CAREER_DIR "/" OTHER_MARK "offline-" UID, CAREER_DIR "/" OTHER_MARK "started-over-" UID,
    DATA_DIR "/" OTHER_MARK "import-choice.json"};
#define OTHERS (sizeof(others) / sizeof(others[0]))
static file_id other_files[OTHERS];
static int others_there;
static const char *other_text(unsigned i) { return strstr(others[i], "/" OTHER_MARK "offline-") ? "1" : strstr(others[i], "import-choice") ? "{\"new_career\":[],\"import\":[\"" UID "\"]}" : others[i]; }
static void others_untouched(void)
{
    for (unsigned i = 0; i < OTHERS && others_there; i++)
    {
        file_id now;
        uint8_t *data;
        size_t len;
        if (file_id_of(others[i], &now) || !same_file_id(&now, &other_files[i]) || read_file(others[i], &data, &len))
        {
            fprintf(stderr, "FAIL (%s): %s of the other copy was touched\n", phase, others[i]);
            exit(1);
        }
        CHECK(len == strlen(other_text(i)) && !memcmp(data, other_text(i), len));
        free(data);
    }
}
static void put_others(void)
{
    shell("mkdir -p " OTHER_SAVES " " OTHER_BACKUP " " KEPT_DIR "/" OTHER_MARK UID " " ADDED_DIR "/" OTHER_MARK UID);
    for (unsigned i = 0; i < OTHERS; i++)
    {
        put_file(others[i], other_text(i), strlen(other_text(i)));
        CHECK(!file_id_of(others[i], &other_files[i]));
    }
    others_there = 1;
}

static void fresh_root(void)
{
    others_untouched();
    shell("rm -rf " DATA_DIR " " USER_HOME " && mkdir -p " DATA_DIR " " SAVES);
    put_others();
    put_offline_save(&offline_career);
    put_online_save(ONLINE, &online_career, 1);
    put_file(USER_HOME "/" UID "/username.dat", "player\0\0", 8);
    game = 0;
    career_start_begin(DATA_DIR);
    CHECK(!career_prepare());
}

static void save_template(void)
{
    shell("rm -rf " TEMPLATE " && mkdir " TEMPLATE " && cp -a " DATA_DIR " " USER_HOME " " TEMPLATE);
}

static void load_template(void)
{
    others_untouched();
    shell("rm -rf " DATA_DIR " " USER_HOME " && cp -a " TEMPLATE "/* build/saves-test/");
    for (unsigned i = 0; i < OTHERS; i++)
        CHECK(!file_id_of(others[i], &other_files[i]));
}

static uint64_t image_hash(const char *path)
{
    uint8_t *raw;
    size_t len, n;
    gt7_records r;
    char err[128];
    if (read_file(path, &raw, &len))
        return 0;
    uint64_t hash = 0;
    if (len == IMAGE_SIZE && !memcmp(raw, "IMG1", 4))
    {
        memcpy(&n, raw + 40, sizeof(n));
        if (n < len && !gt7_parse_offline(raw + 64, n, &r, err, sizeof(err)))
        {
            hash = gt7_content_hash(&r);
            gt7_records_free(&r);
        }
    }
    free(raw);
    return hash;
}

static uint64_t backup_hash(const char *id)
{
    char path[300];
    snprintf(path, sizeof(path), BACKUP_DIR "/%s/" OFFLINE_SAVE, id);
    return image_hash(path);
}

static unsigned count_kind(const char *kind)
{
    backup_list l;
    unsigned n = 0;
    CHECK(!backup_list_read(UID, &l));
    for (size_t i = 0; i < l.count; i++)
        n += !strcmp(l.items[i].kind, kind);
    backup_list_free(&l);
    return n;
}

/* The operations under test. 0, -1 failed, 1 later. */
static char restore_id[64];
static int waits; /* the last restore waits for GT7 */

static int do_move(void)
{
    text out = {0};
    int rc = career_move(UID, "live", 0, &out, err, sizeof(err));
    free(out.s);
    return rc;
}

static int do_restore(void)
{
    text out = {0};
    int rc = career_restore(restore_id, &out, err, sizeof(err));
    waits = out.s && strstr(out.s, "\"waiting\":true");
    free(out.s);
    return rc;
}

static int do_backup(void)
{
    text out = {0};
    int rc = career_backup(UID, &out, err, sizeof(err));
    free(out.s);
    return rc;
}

static int do_next(void)
{
    text out = {0};
    int rc = career_import_next(UID, &out, err, sizeof(err));
    free(out.s);
    return rc;
}

static int do_after_game(void)
{
    err[0] = 0;
    int online = career_keep_online(1, err, sizeof(err));
    return online ? online : career_after_game(err, sizeof(err));
}

static void find_import(void)
{
    backup_list l;
    CHECK(!backup_list_read(UID, &l));
    const backup *b = backup_last_import(&l);
    CHECK(b && b->stats.cars == 3);
    snprintf(restore_id, sizeof(restore_id), "%s", b->id);
    backup_list_free(&l);
}

/* Tests */

static void test_records(void)
{
    phase = "records";
    bytes off = made_offline(&offline_career), mem = made_memory(&online_career, 1);
    gt7_records a, b, c;
    gt7_merge_report rep;
    gt7_stats s;
    uint8_t *merged;
    size_t len;
    char missing[200];
    CHECK(!gt7_parse_offline(off.data, off.len, &a, err, sizeof(err)) && a.count == 12);
    gt7_read_stats(&a, &s);
    CHECK(s.has_garage && s.cars == 3 && s.has_stats && s.play_seconds == 10000 && s.earned == 150000 &&
          s.spent == 14000 && s.driven_metres == 119000);
    CHECK(gt7_parse_memory(mem.data, mem.len, &a, &b) == 10 && !b.salvaged && !b.cut);
    CHECK(!gt7_merge(&b, &a, &merged, &len, &rep, err, sizeof(err)) && rep.carried == 9);
    CHECK(!strcmp(rep.dropped, "BATCHQUE") && !strcmp(rep.kept, "DATALOGGER") && !rep.newer[0]);
    gt7_missing(&b, &a, missing, sizeof(missing));
    CHECK(!missing[0]);
    CHECK(!gt7_parse_offline(merged, len, &c, err, sizeof(err)) && c.count == a.count);
    gt7_read_stats(&c, &s);
    CHECK(s.cars == 40 && s.earned == 60000000);
    gt7_records_free(&b);
    /* An offline start rewrote the beginning: the rest is still found. */
    memset(mem.data, 0, 12);
    CHECK(gt7_parse_memory(mem.data, mem.len, &a, &b) == 8 && b.salvaged);
    gt7_missing(&b, &a, missing, sizeof(missing));
    CHECK(!strcmp(missing, "DRIVERIV"));
    gt7_records_free(&b);
    gt7_records_free(&c);
    /* Another record version: the values are left out. */
    uint8_t *stats = (uint8_t *)gt7_find(&a, "GMSTATS")->body, *garage = (uint8_t *)gt7_find(&a, "GARAGE")->body;
    stats[5] = 15;
    garage[0x61] = 4;
    gt7_read_stats(&a, &s);
    CHECK(!s.has_stats && !s.has_garage);
    gt7_records_free(&a);
    free(merged);
    free(off.data);
    free(mem.data);
}

static uint64_t old_hash, new_hash;

static void test_move_and_back(void)
{
    phase = "move";
    fresh_root();
    text out = {0};
    old_hash = image_hash(OFFLINE);
    CHECK(!career_move(UID, "live", 1, &out, err, sizeof(err))); /* a test run changes nothing */
    CHECK(image_hash(OFFLINE) == old_hash && !count_kind(BACKUP_IMPORT));
    free(out.s);
    chmod(OFFLINE, 0640);
    CHECK(!do_move());
    new_hash = image_hash(OFFLINE);
    CHECK(new_hash && new_hash != old_hash);
    struct stat st;
    CHECK(!stat(OFFLINE, &st) && (st.st_mode & 0777) == 0640);
    CHECK(!is_file(SAVES "/" STAGED_NAME, NULL, NULL));
    find_import();
    CHECK(backup_hash(restore_id) == old_hash);
    CHECK(!do_restore() && image_hash(OFFLINE) == old_hash);
    CHECK(count_kind(BACKUP_IMPORT) == 1 && count_kind(BACKUP_RESTORE) == 1);

    put_online_save(ONLINE, &online_career, 0);
    CHECK(do_move() == -1 && image_hash(OFFLINE) == old_hash);
    put_file(ONLINE, "from another console", 20);
    CHECK(do_move() == -1 && image_hash(OFFLINE) == old_hash);
    game = 1;
    CHECK(do_move() == -1 && strstr(err, "running") && do_restore() == -1 && do_backup() == -1);
    CHECK(count_kind(BACKUP_IMPORT) == 1 && count_kind(BACKUP_RESTORE) == 1 && !count_kind(BACKUP_MANUAL));
    game = 0;
    /* A damaged backup is not put in place. */
    char path[300];
    snprintf(path, sizeof(path), BACKUP_DIR "/%s/" OFFLINE_SAVE, restore_id);
    put_file(path, "broken", 6);
    CHECK(do_restore() == -1 && image_hash(OFFLINE) == old_hash);
}

static void test_automatic(void)
{
    phase = "automatic";
    fresh_root();
    made_career c = offline_career;
    CHECK(!do_after_game() && count_kind(BACKUP_AUTO) == 1);
    CHECK(is_file(KEPT_DIR "/" MARK UID "/" ONLINE_SAVE, NULL, NULL));
    c.stamp += 4096; /* saved again, nothing happened */
    put_offline_save(&c);
    CHECK(!do_after_game() && count_kind(BACKUP_AUTO) == 1);
    CHECK(!do_backup() && count_kind(BACKUP_MANUAL) == 1);

    /* The first one gets a date in the future: the order of making counts. */
    backup_list l;
    CHECK(!backup_list_read(UID, &l) && l.count == 2);
    char from[300];
    snprintf(from, sizeof(from), BACKUP_DIR "/%s", l.items[1].id);
    backup_list_free(&l);
    const char *future = BACKUP_DIR "/" UID "-" TITLE "-20990101-000000";
    CHECK(!rename(from, future));
    for (int i = 0; i < 13; i++)
    {
        c.played += 600;
        put_offline_save(&c);
        CHECK(!do_after_game());
        CHECK(count_kind(BACKUP_AUTO) == (i < 9 ? (unsigned)i + 2 : BACKUP_AUTO_MAX));
    }
    CHECK(!is_dir(future) && count_kind(BACKUP_MANUAL) == 1);

    /* The online save changes later; the kept copy does not. */
    uint8_t *before, *after;
    size_t n, m;
    CHECK(!read_file(KEPT_DIR "/" MARK UID "/" ONLINE_SAVE, &before, &n));
    put_online_save(ONLINE, &offline_career, 1);
    CHECK(!do_after_game() && !read_file(KEPT_DIR "/" MARK UID "/" ONLINE_SAVE, &after, &m));
    CHECK(n == m && !memcmp(before, after, n));
    free(before);
    free(after);

    /* A new career replaced the old one: its last backup outlives the ten. */
    uint64_t last = image_hash(OFFLINE);
    c.seed = 77;
    c.played = 5;
    for (int i = 0; i < 12; i++, c.played += 60)
    {
        put_offline_save(&c);
        CHECK(!do_after_game());
    }
    CHECK(count_kind(BACKUP_KEPT) == 1 && count_kind(BACKUP_AUTO) == BACKUP_AUTO_MAX);
    CHECK(!backup_list_read(UID, &l));
    for (size_t i = 0; i < l.count; i++)
        CHECK(strcmp(l.items[i].kind, BACKUP_KEPT) || backup_hash(l.items[i].id) == last);
    backup_list_free(&l);

    /* Damaged saves never push out good ones. */
    for (int i = 0; i < 6; i++)
    {
        char broken[32];
        write_image(OFFLINE, "gt7save.bin", (uint8_t *)broken, (size_t)snprintf(broken, sizeof(broken), "broken %d", i));
        CHECK(do_after_game() == -1 && strstr(err, "cannot be read"));
        for (long at = 50; at < 53; at++) /* the same one again, and the console changed the image around it */
        {
            unsigned have = count_kind(BACKUP_DAMAGED);
            FILE *f = fopen(OFFLINE, "r+b");
            CHECK(f && !fseek(f, at, SEEK_SET) && fputc(i + 1, f) >= 0 && !fclose(f));
            CHECK(!do_after_game() && count_kind(BACKUP_DAMAGED) == have);
        }
    }
    CHECK(count_kind(BACKUP_AUTO) == BACKUP_AUTO_MAX && count_kind(BACKUP_DAMAGED) == BACKUP_DAMAGED_MAX);

    /* No career in the online save: no copy. */
    fresh_root();
    put_online_save(ONLINE, &online_career, 0);
    CHECK(!do_after_game() && !is_dir(KEPT_DIR "/" MARK UID));

    /* Too little space: a message, nothing made. */
    fresh_root();
    fault_mode = DISK_FULL;
    fault_at = 1;
    fault_count = 0;
    CHECK(do_backup() == -1);
    CHECK(strstr(err, "Not enough free space"));
    fault_mode = NO_FAULT;
    CHECK(!count_kind(BACKUP_MANUAL) && image_hash(OFFLINE) == old_hash);
}

static char *scanned(void)
{
    text t = {0};
    CHECK(!career_scan());
    career_users_json(&t);
    return t.s;
}
static int import_there(char id[64])
{
    backup_list l;
    CHECK(!backup_list_read(UID, &l));
    const backup *b = backup_last_import(&l);
    snprintf(id, 64, "%s", b ? b->id : "");
    backup_list_free(&l);
    return b != NULL;
}
/* An undo ends: the import it took back is not offered again, the one before it is. */
static void test_undo_ends(void)
{
    char first[64], second[64], now[64], automatic[64];
    phase = "undo";
    fresh_root();
    CHECK(!do_after_game() && !import_there(now));
    backup_list l;
    CHECK(!backup_list_read(UID, &l) && l.count == 1);
    snprintf(automatic, sizeof(automatic), "%s", l.items[0].id);
    backup_list_free(&l);
    CHECK(!do_move() && import_there(first) && !do_move() && import_there(second) && strcmp(first, second));
    snprintf(restore_id, sizeof(restore_id), "%s", second);
    CHECK(!do_restore() && image_hash(OFFLINE) == new_hash && import_there(now) && !strcmp(now, first));
    /* A restore that fails changes nothing about it. */
    snprintf(restore_id, sizeof(restore_id), "%s", first);
    mounts_fail = -1;
    CHECK(do_restore() == -1 && import_there(now) && !strcmp(now, first));
    mounts_fail = 0;
    CHECK(!do_restore() && image_hash(OFFLINE) == old_hash && !import_there(now));
    /* A backup from before the imports takes them back too, a later one does not. */
    CHECK(!do_move() && !do_backup() && !backup_list_read(UID, &l));
    snprintf(restore_id, sizeof(restore_id), "%s", l.items[0].id);
    backup_list_free(&l);
    CHECK(!do_restore() && import_there(now));
    snprintf(restore_id, sizeof(restore_id), "%s", automatic);
    CHECK(!do_restore() && image_hash(OFFLINE) == old_hash && !import_there(now));
}

/* How long a save could not be read, and which backups hold what is in the save now. */
static void test_shown(void)
{
    phase = "shown";
    fresh_root();
    made_career c = offline_career;
    CHECK(!do_after_game());
    char *s = scanned();
    CHECK(strstr(s, "\"unreadSeconds\":0") && strstr(s, "\"same\":true") && !strstr(s, "\"same\":false"));
    free(s);
    c.played += 60;
    put_offline_save(&c);
    CHECK(!do_after_game());
    s = scanned();
    const char *same = strstr(s, "\"same\":true"), *not = strstr(s, "\"same\":false"); /* newest first */
    CHECK(same && not && same < not && !strstr(same + 1, "\"same\":true"));
    free(s);
    mounts_fail = -1;
    s = scanned();
    CHECK(strstr(s, "\"usable\":null") && strstr(s, "\"unreadSeconds\":0") && !strstr(s, "\"same\":true"));
    free(s);
    usleep(2100000);
    s = scanned();
    CHECK(strstr(s, "\"unreadSeconds\":2") || strstr(s, "\"unreadSeconds\":3"));
    free(s);
    mounts_fail = 0;
    s = scanned();
    CHECK(strstr(s, "\"usable\":true") && strstr(s, "\"unreadSeconds\":0"));
    free(s);
    put_offline_save(&c); /* written again, so it has to be read again */
    mounts_fail = -1; /* it was read in between: counted anew */
    s = scanned();
    CHECK(strstr(s, "\"usable\":null") && strstr(s, "\"unreadSeconds\":0"));
    free(s);
    mounts_fail = 0;
    career_scan_outdated();
}

static int look(void)
{
    int before = mounts;
    CHECK(!do_after_game());
    free(scanned());
    return mounts - before;
}
/* A look mounts what was written since the last one, and nothing else. */
static void test_looks(void)
{
    static const char cars[] = "\"cars\":41";
    made_career c = offline_career;
    phase = "looks";
    fresh_root();
    shell("cp -a " ONLINE " " SAVES "/sdimg_sce_bu_sce_sdmemory"); /* the system's copy */
    usleep(2100000);
    CHECK(look() == 2 && is_dir(KEPT_DIR "/" MARK UID)); /* two files, though four are shown */
    CHECK(look() == 0);
    career_scan_outdated();
    CHECK(!career_prepare() && look() == 0); /* the payload was loaded again */
    c.cars = 41;
    put_offline_save(&c);
    usleep(2100000);
    CHECK(look() == 1);
    char *s = scanned();
    CHECK(strstr(s, cars) && strstr(s, "\"same\":true"));
    free(s);
    /* What was kept is damaged: the save counts, not the copy. */
    shell("for f in " CAREER_DIR "/known/*; do printf x | dd of=$f bs=1 seek=600 conv=notrunc 2>/dev/null; done");
    CHECK(look() == 2);
    /* A job reads for itself. */
    int before = mounts;
    CHECK(!do_backup() && mounts == before + 1);
    /* Another save under the same name, size and time. */
    c.cars = 42;
    shell("cp -a " OFFLINE " build/saves-test/time");
    put_offline_save(&c);
    shell("touch -r build/saves-test/time " OFFLINE);
    usleep(2100000);
    CHECK(look() == 1);
    s = scanned();
    CHECK(strstr(s, "\"cars\":42") && strstr(s, "\"cars\":42") < strstr(s, cars)); /* 41 only in the backups */
    free(s);
    /* Another career, and nothing about the file tells: a tool wrote through a
     * mount. The backup after a game has a copy of the save and sees it. */
    c.cars = 43;
    c.played += 60;
    put_offline_save(&c);
    usleep(2100000);
    file_id id;
    CHECK(!file_id_of(OFFLINE, &id));
    DIR *known = opendir(CAREER_DIR "/known");
    for (struct dirent *e; (e = readdir(known));)
    {
        char path[320], of[8 + sizeof(OFFLINE)] = "";
        snprintf(path, sizeof(path), CAREER_DIR "/known/%s", e->d_name);
        FILE *f = e->d_name[0] == '.' ? NULL : fopen(path, "r+b");
        if (f && fread(of, sizeof(of), 1, f) == 1 && !strcmp(of + 8, OFFLINE)) /* magic, name[320], file_id */
            CHECK(!fseek(f, 8 + 320, SEEK_SET) && fwrite(&id, sizeof(id), 1, f) == 1);
        if (f)
            fclose(f);
    }
    closedir(known);
    career_scan_outdated();
    before = mounts;
    s = scanned();
    CHECK(mounts == before && !strstr(s, "\"cars\":43")); /* the page alone cannot know */
    free(s);
    CHECK(look() == 1 && look() == 0);
    s = scanned();
    CHECK(strstr(s, "\"cars\":43") && strstr(s, "\"same\":true"));
    free(s);
    /* Nothing stays of a save that is gone. */
    CHECK(!unlink(OFFLINE) && !unlink(ONLINE) && !unlink(SAVES "/sdimg_sce_bu_sce_sdmemory"));
    shell("rm -r " KEPT_DIR "/" MARK UID);
    CHECK(!career_prepare() && !rmdir(CAREER_DIR "/known"));
}

/* An online save that an earlier version emptied: no career, and no reason to touch the copy. */
static void test_emptied(void)
{
    static const made_career nothing = {.seed = 11};
    char *s;
    phase = "emptied";
    fresh_root();
    put_online_save(ONLINE, &nothing, 1);
    CHECK(!do_after_game() && !is_dir(KEPT_DIR "/" MARK UID));
    s = scanned();
    CHECK(strstr(s, "\"hasCareer\":false") && !strstr(s, "\"hasCareer\":true"));
    free(s);
    CHECK(do_move() == -1 && strstr(err, "holds no career"));
    fresh_root();
    CHECK(!do_after_game() && is_dir(KEPT_DIR "/" MARK UID));
    shell("cp " KEPT_DIR "/" MARK UID "/" ONLINE_SAVE " build/saves-test/first");
    put_online_save(ONLINE, &nothing, 1);
    CHECK(!do_after_game() && same_file(KEPT_DIR "/" MARK UID "/" ONLINE_SAVE, "build/saves-test/first", NULL));
    s = scanned();
    const char *live = strstr(s, "\"key\":\"live\""), *kept = strstr(s, "\"key\":\"kept\"");
    CHECK(live && kept && live < kept && strstr(live, "\"hasCareer\":false") < kept && strstr(kept, "\"hasCareer\":true"));
    free(s);
    CHECK(!unlink(OFFLINE) && do_next() == -1 && strstr(err, "holds no career"));
}

static void write_unreadable(void)
{
    struct timespec t[2] = {{.tv_sec = time(NULL) - 50}, {.tv_sec = time(NULL) - 50}};
    put_file(OFFLINE, "no image", 8);
    CHECK(!utimensat(AT_FDCWD, OFFLINE, t, 0));
}
/* GT7 or a save manager changed a save after the last look: it is looked at again. */
static void test_changed_outside(void)
{
    phase = "changed outside";
    fresh_root();
    CHECK(!do_after_game());
    char *s = scanned();
    CHECK(career_scan_fresh() && strstr(s, "\"same\":true"));
    free(s);
    write_unreadable();
    text t = {0};
    career_users_json(&t);
    CHECK(!strstr(t.s, "\"same\":true") && !career_scan_fresh()); /* nobody knows any more what it holds */
    free(t.s);
    s = scanned();
    CHECK(career_scan_fresh() && strstr(s, "\"usable\":null") && !strstr(s, "\"same\":true"));
    free(s);
    CHECK(!unlink(OFFLINE) && !career_scan_fresh());
    s = scanned();
    CHECK(career_scan_fresh() && strstr(s, "\"found\":false"));
    free(s);
    put_online_save(ONLINE, &offline_career, 1);
    CHECK(!career_scan_fresh());
    free(scanned());
    CHECK(career_scan_fresh());
    shell("cp -a " USER_HOME "/" UID " " USER_HOME "/0a000000"); /* a new user */
    CHECK(!career_scan_fresh());
    /* The file is the same, but it cannot be read any more. */
    fresh_root();
    free(scanned());
    CHECK(career_scan_fresh());
    mounts_fail = -1;
    CHECK(career_after_game(err, sizeof(err)) == 2 && !career_scan_fresh());
    mounts_fail = 0;
}

/* An online save with one record header, or its first bytes, overwritten. */
static void put_broken_online(const char *record, const char *with)
{
    bytes b = made_memory(&online_career, 1);
    uint8_t *at = b.data;
    while (record && memcmp(at + 4, record, strlen(record)))
        at++;
    memcpy(at, with, 4);
    write_online(ONLINE, &b);
    free(b.data);
}

/* Only a whole online career of this GT7 moves in, in both ways. */
static void test_incomplete(void)
{
    static const struct
    {
        const char *record, *with, *says;
        int next; /* the import inside GT7 starts with the list itself */
    } cases[] = {
        {"QUEST", "\xff\xff\xff\xff", "PROGRESS, QUEST", 1}, /* the list ends after the cars */
        {"CARCOLIV", "\xff\xff\xff\xff", "CARCOLIV missing", 0}, /* cut, all others are there */
        {"QUEST", "\0\0\0\0", "QUEST", 1},
        {NULL, "\0\0\0\0", "DRIVERIV missing", 1}, /* the start is overwritten */
    };
    phase = "incomplete online save";
    fresh_root();
    for (unsigned i = 0; i < sizeof(cases) / sizeof(cases[0]); i++)
    {
        fault_at = (int)i;
        put_broken_online(cases[i].record, cases[i].with);
        CHECK(do_move() == -1 && strstr(err, "not complete") && strstr(err, cases[i].says));
        CHECK(image_hash(OFFLINE) == old_hash && !count_kind(BACKUP_IMPORT));
    }
    fault_at = 0;
    /* Newer records than the offline save has. */
    bytes b = made_memory(&online_career, 1);
    uint8_t *at = b.data;
    while (memcmp(at, "GMSTATS", 8))
        at++;
    at[8 + 5] = 15;
    write_online(ONLINE, &b);
    free(b.data);
    CHECK(do_move() == -1 && strstr(err, "newer version of GT7") && strstr(err, "GMSTATS"));
    CHECK(image_hash(OFFLINE) == old_hash && !count_kind(BACKUP_IMPORT));
}

static void set_version(bytes *b, const char *name, unsigned version, size_t body)
{
    uint8_t *at = b->data;
    while (memcmp(at, name, strlen(name) < 8 ? strlen(name) + 1 : 8))
        at++;
    at[body + 4] = (uint8_t)(version >> 8);
    at[body + 5] = (uint8_t)version;
}

static int import_next(void)
{
    CareerChoices c;
    career_start_choices(1, &c);
    return c.import_users == 1 && c.users[0] == 0x1a2b3c4d;
}

/* The import chosen on the page before there is an offline career. */
static void test_import_next(void)
{
    phase = "import at the next start";
    fresh_root();
    career_start_begin(DATA_DIR);
    CHECK(do_next() == -1 && strstr(err, "offline career already"));
    unlink(OFFLINE);
    put_broken_online("QUEST", "\0\0\0\0");
    CHECK(do_next() == -1 && strstr(err, "QUEST"));
    put_online_save(ONLINE, &online_career, 0);
    CHECK(do_next() == -1 && strstr(err, "no career"));
    put_online_save(ONLINE, &online_career, 1);
    mounts_fail = 2;
    CHECK(do_next() == -1 && strstr(err, "could not open"));
    game = 1;
    CHECK(do_next() == -1 && strstr(err, "running"));
    game = 0;
    for (int n = 1, rc = -1; rc; n++) /* GT7 starts in the middle */
    {
        CHECK(!import_next() && n < 200);
        game_checks = 0;
        game_starts_at = n;
        rc = do_next();
        game_starts_at = 0;
    }
    CHECK(import_next() && is_dir(KEPT_DIR "/" MARK UID));
    unlink(ONLINE);
    CHECK(do_next() == -1 && strstr(err, "no online save") && !career_start_ask_again("") && !import_next());
}

/* A mount that fails says nothing about the save. */
static void test_not_now(void)
{
    phase = "could not be read right now";
    fresh_root();
    CHECK(!do_after_game());
    made_career c = offline_career;
    c.played += 60;
    put_offline_save(&c);
    uint64_t now = image_hash(OFFLINE);
    mounts_fail = 2;
    CHECK(career_after_game(err, sizeof(err)) == 2 && strstr(err, "right now") && !strstr(err, "Restore"));
    CHECK(!count_kind(BACKUP_DAMAGED) && count_kind(BACKUP_AUTO) == 1);
    mounts_fail = 1; /* once is not even worth a word */
    CHECK(!career_after_game(err, sizeof(err)) && count_kind(BACKUP_AUTO) == 2);
    mounts_fail = -1;
    CHECK(do_move() == -1 && strstr(err, "right now") && image_hash(OFFLINE) == now);
    mounts_fail = 0;
    /* The one copy of the online save: tried again, not given up. */
    remove_tree(KEPT_DIR "/" MARK UID);
    mounts_fail = 2;
    CHECK(career_keep_online(1, err, sizeof(err)) == 2 && !is_dir(KEPT_DIR "/" MARK UID));
    CHECK(!career_keep_online(1, err, sizeof(err)) && is_dir(KEPT_DIR "/" MARK UID));
    /* Another user's save that cannot be read does not cost this one the backup. */
    shell("cp -a " USER_HOME "/" UID " " USER_HOME "/0a000000");
    c.played += 60;
    put_offline_save(&c);
    put_file(USER_HOME "/0a000000/savedata_prospero/" TITLE "/sdimg_gt7offline", "x", 1);
    put_file(USER_HOME "/0a000000/savedata_prospero/" TITLE "/sdimg_sce_sdmemory", "x", 1);
    CHECK(career_keep_online(1, err, sizeof(err)) == 2 && career_after_game(err, sizeof(err)) == 2);
    CHECK(count_kind(BACKUP_AUTO) == 3);
    /* An image that stays mounted: its file may lack the last writes. */
    fresh_root();
    for (int n = 1; n <= 4; n++)
    {
        fault_at = unmount_fails_at = n;
        CHECK(do_move() == -1 && image_hash(OFFLINE) == old_hash && !count_kind(BACKUP_IMPORT));
    }
    CHECK(!unmount_fails_at && !do_move() && image_hash(OFFLINE) == new_hash);
    fault_at = 0;
}

/* Another career took the place of one that only has automatic backups. */
static void other_career(const char *name, int seen, int hook, time_t age)
{
    phase = name;
    fresh_root();
    CHECK(!do_after_game() && count_kind(BACKUP_AUTO) == 1);
    if (age)
    {
        backup_list l;
        char path[300];
        CHECK(!backup_list_read(UID, &l));
        snprintf(path, sizeof(path), BACKUP_DIR "/%s/info.txt", l.items[0].id);
        backup_list_free(&l);
        struct timespec t[2] = {{.tv_sec = time(NULL) - age}, {.tv_sec = time(NULL) - age}};
        CHECK(!utimensat(AT_FDCWD, path, t, 0));
    }
    if (seen)
    {
        unlink(OFFLINE);
        CHECK(!do_after_game());
    }
    if (hook)
    {
        static int pid = 5000;
        CareerState s = {.step = CAREER_STEP_ONLINE, .user = 0x1a2b3c4d, .load = CAREER_NOT_FOUND};
        career_start_begin(DATA_DIR);
        career_start_closed();
        career_start_look(++pid, &s);
    }
    made_career c = online_career;
    for (int i = 0; i < 12; i++, c.played += 60)
    {
        put_offline_save(&c);
        CHECK(!do_after_game());
    }
    CHECK(count_kind(BACKUP_AUTO) == BACKUP_AUTO_MAX && count_kind(BACKUP_KEPT) == 1);
    backup_list l;
    CHECK(!backup_list_read(UID, &l));
    CHECK(!strcmp(l.items[l.count - 1].kind, BACKUP_KEPT) && backup_hash(l.items[l.count - 1].id) == old_hash);
    backup_list_free(&l);
}
static void test_other_career(void)
{
    const time_t year = 365 * 24 * 3600;
    other_career("other career, save seen missing", 1, 0, year);
    other_career("other career, GT7 found no save", 0, 1, year);
    other_career("other career, more played than possible", 0, 0, 0);
}

/* A backup list that cannot be read is not an empty one. */
static void test_unreadable_list(void)
{
    phase = "backup list";
    fresh_root();
    CHECK(!do_backup());
    chmod(BACKUP_DIR, 0);
    backup_list l;
    if (geteuid()) /* root reads it anyway */
        CHECK(backup_list_read(UID, &l) == -1 && do_backup() == -1);
    chmod(BACKUP_DIR, 0755);
    CHECK(!rename(BACKUP_DIR, BACKUP_DIR ".away"));
    put_file(BACKUP_DIR, "", 0); /* no folder: the open fails for everybody */
    CHECK(backup_list_read(UID, &l) == -1 && do_backup() == -1);
    CHECK(!unlink(BACKUP_DIR) && !backup_list_read(UID, &l) && !l.count);
    CHECK(!rename(BACKUP_DIR ".away", BACKUP_DIR));
}

/* Backups made before the job must all be there afterwards, whole. */
static backup_list earlier;
static uint64_t earlier_hash[64];

static void check_state(uint64_t before, uint64_t after, int rc)
{
    uint64_t now = image_hash(OFFLINE);
    CHECK(now && (now == before || now == after));
    if (rc == -1)
        CHECK(now == before);
    if (!rc)
        CHECK(now == after);
    backup_list l;
    CHECK(!backup_list_read(UID, &l));
    size_t kept = 0;
    int have_before = 0;
    for (size_t i = 0; i < l.count; i++)
    {
        uint64_t h = backup_hash(l.items[i].id);
        CHECK(h && l.items[i].kind[0]); /* a listed backup is complete */
        have_before |= h == before;
        for (size_t k = 0; k < earlier.count; k++)
            if (!strcmp(earlier.items[k].id, l.items[i].id))
            {
                CHECK(earlier_hash[k] == h);
                kept++;
            }
    }
    CHECK(kept == earlier.count);
    if (now != before)
        CHECK(have_before);
    backup_list_free(&l);
}

static unsigned interrupt_everywhere(const char *name, int (*job)(void), uint64_t before, uint64_t after)
{
    phase = name;
    CHECK(!backup_list_read(UID, &earlier) && earlier.count < 64);
    for (size_t i = 0; i < earlier.count; i++)
        earlier_hash[i] = backup_hash(earlier.items[i].id);
    unsigned rounds = 0;
    for (int mode = CRASH; mode <= DISK_FULL; mode++)
        for (int n = 1;; n++, rounds++)
        {
            int status;
            load_template();
            fault_at = n;
            pid_t child = fork();
            if (!child)
            {
                fault_mode = mode;
                fault_count = 0;
                int rc = job();
                _exit(fault_count < n && !rc ? 50 : rc == 0 ? 0 : rc == 1 ? 2 : 1);
            }
            CHECK(child > 0 && waitpid(child, &status, 0) == child && WIFEXITED(status));
            int code = WEXITSTATUS(status);
            CHECK(code == CRASHED || code == 50 || code <= 2);
            check_state(before, after, code == 1 ? -1 : code == 0 || code == 50 ? 0 : 1);
            if (code == 50)
                break;
            /* The next start cleans up and the job works again. */
            CHECK(!career_prepare() && !is_file(SAVES "/" STAGED_NAME, NULL, NULL));
            CHECK(!job());
            check_state(before, after, 0);
        }
    for (int n = 1;; n++, rounds++)
    {
        load_template();
        game_checks = 0;
        game_starts_at = fault_at = n;
        int rc = job();
        int reached = game_checks >= n;
        CHECK(!reached || mounts == mounts_before_game); /* nothing is mounted once GT7 runs */
        CHECK(!mounted[0]);
        game_starts_at = 0;
        check_state(before, after, rc);
        CHECK(!is_file(SAVES "/" STAGED_NAME, NULL, NULL));
        if (!reached)
            break;
    }
    backup_list_free(&earlier);
    fault_at = 0;
    return rounds;
}

static void test_interrupted(void)
{
    unsigned rounds;
    fresh_root();
    CHECK(!do_backup());
    save_template();
    rounds = interrupt_everywhere("move, interrupted", do_move, old_hash, new_hash);
    printf("move: %u interruptions\n", rounds);

    load_template();
    CHECK(!do_move());
    find_import();
    save_template();
    rounds = interrupt_everywhere("restore, interrupted", do_restore, new_hash, old_hash);
    printf("restore: %u interruptions\n", rounds);

    load_template();
    CHECK(!do_after_game());
    made_career c = online_career; /* less play time: marks the last one too */
    c.played = 3;
    c.stamp = 5;
    put_offline_save(&c);
    save_template();
    uint64_t now = image_hash(OFFLINE);
    rounds = interrupt_everywhere("automatic backup, interrupted", do_after_game, now, now);
    printf("automatic backup: %u interruptions\n", rounds);

    /* Pruning: ten there, one more comes. Only that one may be missing. */
    phase = "prune, interrupted";
    for (int i = 0; i < 12; i++)
    {
        c.played += 60;
        put_offline_save(&c);
        CHECK(!do_after_game());
    }
    c.played += 60;
    put_offline_save(&c);
    save_template();
    for (int n = 1;; n++)
    {
        int status;
        load_template();
        fault_at = n;
        pid_t child = fork();
        if (!child)
        {
            fault_mode = CRASH;
            fault_count = 0;
            _exit(do_after_game() ? 1 : 0);
        }
        CHECK(child > 0 && waitpid(child, &status, 0) == child && WIFEXITED(status));
        unsigned autos = count_kind(BACKUP_AUTO);
        CHECK(autos >= BACKUP_AUTO_MAX && autos <= BACKUP_AUTO_MAX + 1);
        backup_list l;
        CHECK(!backup_list_read(UID, &l));
        for (size_t i = 0; i < l.count; i++)
            CHECK(backup_hash(l.items[i].id));
        backup_list_free(&l);
        if (WEXITSTATUS(status) != CRASHED)
        {
            CHECK(!WEXITSTATUS(status) && autos == BACKUP_AUTO_MAX);
            break;
        }
    }
}

/* What career_start.c knows after a start that ended this way. */
static void ended(int pid, uint32_t load)
{
    CareerState s = {.step = CAREER_STEP_CLOSE, .user = 0x1a2b3c4d, .load = load};
    career_start_look(pid, &s);
}
static uint64_t let_through(int pid)
{
    CareerChoices c;
    career_start_choices(pid, &c);
    return c.anyway_user == 0x1a2b3c4d ? c.anyway_records : 0;
}
static int do_anyway(void)
{
    text out = {0};
    err[0] = 0;
    int rc = career_start_anyway(UID, &out, err, sizeof(err));
    CHECK(rc || strstr(out.s, "\"without\":\"menu books (QUEST)\""));
    free(out.s);
    return rc;
}

static void test_start_anyway(void)
{
    const uint32_t quest = CAREER_READ_ERROR(CAREER_READ_REFUSED, 37);
    phase = "start anyway";
    fresh_root();
    CHECK(do_anyway() == -1 && strstr(err, "did not end") && !count_kind(BACKUP_KEPT));
    ended(1, CAREER_READ_ERROR(CAREER_READ_BODY, 37));
    CHECK(do_anyway() == -1 && !let_through(2) && !count_kind(BACKUP_KEPT));
    /* Whatever goes wrong, the record only passes when the backup is there. */
    for (int mode = 0; mode < 2; mode++)
        for (int n = 1, rc = -1; rc; n++)
        {
            fresh_root();
            ended(10 + n, quest);
            fault_count = game_checks = 0;
            fault_mode = mode ? DISK_FULL : NO_FAULT;
            fault_at = mode ? n : 0;
            game_starts_at = mode ? 0 : n;
            rc = do_anyway();
            fault_mode = NO_FAULT;
            fault_at = game_starts_at = 0;
            CHECK(n < 500 && !let_through(1000 + n) == !!rc);
            CHECK(rc || (count_kind(BACKUP_KEPT) == 1 && !let_through(2000 + n)));
        }
    /* Also a record that is not there, unless the save ends at it. */
    ended(3000, CAREER_READ_ERROR(CAREER_READ_MISSING, 37));
    CHECK(!do_anyway() && let_through(3001) == 1ull << 37);
    ended(3002, CAREER_READ_ERROR(CAREER_READ_MISSING, 59));
    CHECK(do_anyway() == -1 && strstr(err, "Restore a backup") && !let_through(3003));
    write_image(OFFLINE, "gt7save.bin", (uint8_t *)"broken", 6);
    ended(3004, quest);
    CHECK(do_anyway() == -1 && strstr(err, "could not be checked") && !let_through(3005));
    game = 1;
    CHECK(do_anyway() == -1 && strstr(err, "running") && !let_through(3006));
    game = 0;
    /* An import that worked puts another save there: nothing is let through any more. One that failed changes nothing. */
    for (int works = 0; works < 2; works++)
    {
        fresh_root();
        ended(4000 + works, quest);
        CHECK(!do_anyway());
        game = !works;
        CHECK(do_move() == works - 1);
        game = 0;
        CHECK(let_through(4010 + works) == (works ? 0 : 1ull << 37));
    }
}

static char *wait_for(const char *what, int (*get)(char **))
{
    char *s = NULL;
    for (int i = 0; i < 2000; i++)
    {
        free(s);
        CHECK(get(&s) == 200);
        if (strstr(s, what))
            return s;
        usleep(5000);
    }
    fprintf(stderr, "FAIL: no %s in %s\n", what, s);
    exit(1);
}

static uint32_t plays;
static int get_state(char **out)
{
    return career_state(0, plays, out);
}

static int post(const char *action, const char *body)
{
    char *s = NULL;
    int code = career_post_action(action, body, &s);
    CHECK(s);
    snprintf(err, sizeof(err), "%s", s);
    free(s);
    return code;
}

/* Two payloads: the second waits until the first is gone. All online copies
 * come before the first backup, and before "you can start GT7". */
static void test_second_payload(void)
{
    phase = "second payload";
    char why[200], *s;
    int ready[2], status;
    fresh_root();
    shell("cp -a " USER_HOME "/" UID " " USER_HOME "/0a000000");
    CHECK(!pipe(ready));
    pid_t first = fork();
    if (!first)
    {
        char ok = lock_file(CAREER_DIR "/lock") >= 0;
        if (write(ready[1], &ok, 1) != 1)
            _exit(1);
        alarm(30); /* also when the test fails before it ends this one */
        pause();
        _exit(0);
    }
    char ok = 0;
    CHECK(first > 0 && read(ready[0], &ok, 1) == 1 && ok);
    put_file(WORK_DIR "/of-the-first", "x", 1);
    CHECK(!career_start(running));
    for (int i = 0; i < 1000 && !career_online_copied(why, sizeof(why)); i++)
        usleep(1000);
    CHECK(career_online_copied(why, sizeof(why)) == -1 && strstr(why, "still running"));
    usleep(50000);
    CHECK(post("backup", "uid=" UID) == 409 && strstr(err, "Another"));
    CHECK(is_file(WORK_DIR "/of-the-first", NULL, NULL) && !is_dir(KEPT_DIR "/" MARK UID) && !count_kind(BACKUP_AUTO));
    kill(first, SIGKILL);
    CHECK(waitpid(first, &status, 0) == first);
    int state = 0;
    for (int i = 0; i < 5000 && state != 1; i++)
    {
        state = career_online_copied(why, sizeof(why));
        /* No backup before every online save is copied. */
        CHECK(!count_kind(BACKUP_AUTO) || (is_dir(KEPT_DIR "/" MARK UID) && is_dir(KEPT_DIR "/" MARK "0a000000")));
        usleep(200);
    }
    CHECK(state == 1 && is_dir(KEPT_DIR "/" MARK UID) && is_dir(KEPT_DIR "/" MARK "0a000000"));
    CHECK(!is_file(WORK_DIR "/of-the-first", NULL, NULL));
    free(wait_for("\"kind\":\"auto\"", get_state));
    /* GT7 ran: the copies are looked at again. */
    game = 1;
    for (int i = 0; i < 5000 && career_online_copied(why, sizeof(why)); i++)
        usleep(1000);
    CHECK(!career_online_copied(why, sizeof(why)));
    game = 0;
    unlink(OFFLINE);
    CHECK(post("import-at-start", "uid=x") == 400 && post("import-at-start", "uid=" UID) == 200);
    free(wait_for("\"state\":\"done\"", career_job));
    CHECK(import_next());
    career_stop();
    career_start_ask_again("");
    /* A save that cannot be read: a few tries, then the player hears of it. */
    phase = "worker, not now";
    fresh_root();
    notified[0] = 0;
    mounts_fail = -1;
    CHECK(!career_start(running));
    s = wait_for("right now", get_state);
    CHECK(!strstr(s, "\"kind\":\"damaged\""));
    free(s);
    CHECK(career_online_copied(why, sizeof(why)) == -1 && strstr(why, "right now") && !notified[0]);
    for (int i = 0; i < 10000 && !notified[0]; i++)
        usleep(1000);
    career_stop();
    career_scan_outdated();
    mounts_fail = 0;
    CHECK(strstr(notified, "right now") && !count_kind(BACKUP_DAMAGED));
}

static unsigned in_log(const char *part)
{
    char line[600];
    unsigned count = 0;
    FILE *f = fopen(CAREER_DIR "/career.log", "r");
    CHECK(f);
    while (fgets(line, sizeof(line), f))
        count += strstr(line, part) != NULL;
    fclose(f);
    return count;
}
/* No room for the online copy: made as soon as there is, without GT7 in between. */
static void test_copy_later(void)
{
    char why[200];
    phase = "worker, disk full";
    fresh_root();
    disk_full = 1;
    notes = 0;
    CHECK(!career_start(running));
    for (int i = 0; i < 10000 && space_checks < 6; i++)
        usleep(1000);
    CHECK(space_checks >= 6 && career_online_copied(why, sizeof(why)) == -1 && strstr(why, "Not enough"));
    /* Said once, logged once, and the backup is not started anew each time. */
    CHECK(notes == 1 && in_log("online copy") == 1 && in_log("automatic backup") == 1);
    CHECK(!is_dir(KEPT_DIR "/" MARK UID) && !count_kind(BACKUP_AUTO));
    disk_full = 0;
    for (int i = 0; i < 10000 && (career_online_copied(why, sizeof(why)) != 1 || !count_kind(BACKUP_AUTO)); i++)
        usleep(1000);
    CHECK(career_online_copied(why, sizeof(why)) == 1 && is_dir(KEPT_DIR "/" MARK UID) && count_kind(BACKUP_AUTO) == 1);
    CHECK(notes == 1);
    career_stop();
}

/* Is key among the sources of this user? */
static int has_source(const char *uid, const char *key)
{
    char at[40], quoted[100];
    text t = {0};
    career_users_json(&t);
    snprintf(at, sizeof(at), "{\"uid\":\"%s\"", uid);
    snprintf(quoted, sizeof(quoted), "{\"key\":\"%s\"", key);
    char *user = strstr(t.s, at), *next = user ? strstr(user + 1, "{\"uid\":") : NULL;
    CHECK(user);
    if (next)
        *next = 0;
    int found = strstr(user, quoted) != NULL;
    free(t.s);
    return found;
}

/* An online save from a PC belongs to the player it was added for. */
#define OTHER "0a000000"
static void test_added(void)
{
    phase = "added files";
    const char *other = USER_HOME "/" OTHER "/savedata_prospero/" TITLE "/sdimg_gt7offline";
    const char *mine = ADDED_DIR "/" MARK UID "/" ONLINE_SAVE;
    char path[320], part[320];
    text out = {0};
    fresh_root();
    shell("cp -a " USER_HOME "/" UID " " USER_HOME "/" OTHER);
    CHECK(career_upload_path("name=" ONLINE_SAVE "&uid=0b000000", path, sizeof(path), part, sizeof(part)) && !is_dir(ADDED_DIR "/0b000000"));
    CHECK(!career_upload_path("name=" ONLINE_SAVE "&uid=" UID, path, sizeof(path), part, sizeof(part)) && !strcmp(path, mine));
    shell("cp " ONLINE " " ADDED_DIR "/" MARK UID "/" ONLINE_SAVE);
    shell("cp " ONLINE " " ADDED_DIR "/by_hand");
    CHECK(!career_scan());
    CHECK(!has_source(UID, "mine:other_added") && career_move(UID, "mine:other_added", 0, &out, err, sizeof(err)) && image_hash(OFFLINE) == old_hash);
#ifdef EUROPE
    /* Nobody knows which copy a file without a player comes from. */
    CHECK(has_source(UID, "mine:" ONLINE_SAVE) && !has_source(OTHER, "mine:" ONLINE_SAVE));
    CHECK(!has_source(UID, "add:by_hand") && !has_source(UID, "kept") && !career_source_key("add:by_hand") && post("move", "uid=" UID "&source=add:by_hand") == 400);
    CHECK(career_upload_path("name=by_hand", path, sizeof(path), part, sizeof(part)) && post("remove-added", "name=by_hand") == 400);
    CHECK(!career_move(UID, "mine:" ONLINE_SAVE, 0, &out, err, sizeof(err)) && image_hash(OFFLINE) == new_hash && image_hash(other) == old_hash);
    free(out.s);
    return;
#endif
    CHECK(has_source(UID, "mine:" ONLINE_SAVE) && !has_source(OTHER, "mine:" ONLINE_SAVE));
    CHECK(has_source(UID, "add:by_hand") && has_source(OTHER, "add:by_hand"));
    CHECK(!has_source(UID, "add:" UID) && !has_source(OTHER, "add:" UID)); /* the folder is no file */
    /* Whatever the page asks for, another player's file does not go in. */
    const char *const keys[] = {"mine:" ONLINE_SAVE, "add:" ONLINE_SAVE, "add:" UID};
    for (unsigned i = 0; i < sizeof(keys) / sizeof(keys[0]); i++)
        CHECK(career_move(OTHER, keys[i], 0, &out, err, sizeof(err)) && strstr(err, "not there") && image_hash(other) == old_hash);
    CHECK(!career_source_key("add:" UID "/" ONLINE_SAVE) && !career_source_key("mine:../" UID "/" ONLINE_SAVE));
    CHECK(!career_move(UID, "mine:" ONLINE_SAVE, 0, &out, err, sizeof(err)) && image_hash(OFFLINE) == new_hash && image_hash(other) == old_hash);
    CHECK(!career_move(OTHER, "add:by_hand", 0, &out, err, sizeof(err)) && image_hash(other) == new_hash);
    free(out.s);
}

/* tests/form_cases.txt: what the page sends, as it sends it, and what must be
 * refused. GT7 runs, so no job starts. */
static void test_forms(void)
{
    phase = "forms";
#ifdef EUROPE
    return; /* the cases name the usual copy */
#endif
    char line[1024], path[320], part[320], name[72], *end;
    int cases = 0;
    fresh_root();
    make_dir(CAREER_DIR);
    make_dir(BACKUP_DIR);
    make_dir(BACKUP_DIR "/" UID "-" TITLE "-0");
    make_dir(ADDED_DIR);
    make_dir(ADDED_DIR "/" MARK UID);
    put_file(ADDED_DIR "/" MARK UID "/old_copy", "x", 1);
    put_file(BACKUP_DIR "/" UID "-" TITLE "-0/sdimg_gt7offline", "x", 1);
    put_file(ADDED_DIR "/old_copy", "x", 1);
    game = 1;
    FILE *f = fopen("tests/form_cases.txt", "r");
    CHECK(f);
    while (fgets(line, sizeof(line), f))
    {
        if (strncmp(line, "career/", 7))
            continue;
        char *known = strstr(line, " | "), *body = known ? strstr(known + 3, " | ") : NULL;
        CHECK(body && (end = strstr(body + 3, " | ")));
        *known = *body = *end = 0;
        body += 3;
        const char *action = line + 7;
        int taken = !strcmp(action, "upload")     ? !career_upload_path(body, path, sizeof(path), part, sizeof(part))
                    : !strcmp(action, "download") ? !career_download_path(body, path, sizeof(path), name, sizeof(name))
                                                  : post(action, body) != 400;
        if (taken != !strcmp(known + 3, "yes"))
            snprintf(err, sizeof(err), "%.20s %.200s", action, body);
        CHECK(taken == !strcmp(known + 3, "yes"));
        cases++;
    }
    CHECK(feof(f) && cases > 50);
    fclose(f);
    /* The last cases took them away, and nothing before did. */
    CHECK(!is_file(ADDED_DIR "/old_copy", NULL, NULL) && !is_file(ADDED_DIR "/" MARK UID "/old_copy", NULL, NULL) && !is_dir(BACKUP_DIR "/" UID "-" TITLE "-0"));
    game = 0;
}

static void test_worker(void)
{
    phase = "worker";
    char restored[80];
    fresh_root();
    char *s;
    CHECK(post("move", "uid=" UID "&source=live") == 409); /* not started yet */
    CHECK(!career_start(running));
    s = wait_for("\"scanned\":true", get_state);
    CHECK(strstr(s, "\"cars\":40") && strstr(s, "\"cars\":3") && strstr(s, "\"name\":\"player\""));
    CHECK(strstr(s, "\"foreground\":\"\""));
    free(s);
    /* Who plays now, written as the folder of that user is. */
    plays = 0x0a1b2c3d;
    free(wait_for("\"foreground\":\"0a1b2c3d\"", get_state));
    free(wait_for("\"kind\":\"auto\"", get_state));
    backup_list l;
    CHECK(!backup_list_read(UID, &l) && l.count);
    snprintf(restored, sizeof(restored), "id=%s", l.items[0].id);
    backup_list_free(&l);
    CHECK(post("move", "uid=../x&source=live") == 400 && post("move", "uid=" UID "&source=../x") == 400);
    CHECK(post("restore", "id=" UID "-" TITLE "-1") == 400 && post("nothing", "") == 404);
    CHECK(post("move", "uid=" UID "&source=live") == 200);
    CHECK(post("move", "uid=" UID "&source=live") == 409);
    s = wait_for("\"state\":\"done\"", career_job);
    CHECK(strstr(s, "\"percent\":100") && strstr(s, "\"dropped\":\"BATCHQUE\"") && strstr(s, "\"step\":6,\"steps\":6"));
    free(s);
    CHECK(image_hash(OFFLINE) == new_hash && strstr(notified, "offline career"));
    game = 1;
    char undo[80] = "id=";
    CHECK(import_there(undo + 3) && post("restore", undo) == 409);
    s = NULL;
    CHECK(get_state(&s) == 200 && strstr(s, "\"gameRunning\":true") && strstr(s, "\"cars\":3"));
    free(s);
    game = 0;
    ended(5000, CAREER_READ_ERROR(CAREER_READ_REFUSED, 37)); /* the move before forgot the last one */
    CHECK(post("start-anyway", "uid=x") == 400 && post("start-anyway", "uid=" UID) == 200);
    free(wait_for("\"without\":\"menu books (QUEST)\"", career_job));
    CHECK(let_through(3007) == 1ull << 37);
    CHECK(post("restore", undo) == 200);
    free(wait_for("\"state\":\"done\"", career_job));
    CHECK(image_hash(OFFLINE) == old_hash && !let_through(5001));
    /* The same save as a file from a PC, asked for as the page does it. */
    make_dir(ADDED_DIR "/" MARK UID);
    shell("cp " ONLINE " " ADDED_DIR "/" MARK UID "/" ONLINE_SAVE);
    CHECK(post("move", "uid=" UID "&source=mine%3Asdimg_sce_sdmemory") == 200);
    free(wait_for("\"state\":\"done\"", career_job));
    CHECK(image_hash(OFFLINE) == new_hash);
    CHECK(post("restore", undo) == 200);
    free(wait_for("\"state\":\"done\"", career_job));
    CHECK(image_hash(OFFLINE) == old_hash && post("remove-added", "name=" ONLINE_SAVE "&uid=" UID) != 400);
    /* The worker looks again by itself when somebody else changed the save. */
    free(wait_for("\"scanned\":true", get_state));
    write_unreadable();
    free(wait_for("\"usable\":null,\"date\"", get_state));
    unlink(OFFLINE);
    free(wait_for("\"found\":false", get_state));
    /* A damaged save, and a backup in its place: the message about it goes too. */
    write_image(OFFLINE, "gt7save.bin", (const uint8_t *)"broken", 6);
    game = 1;
    usleep(100000);
    game = 0;
    free(wait_for("Restore a backup before you play on", get_state));
    CHECK(post("restore", restored) == 200);
    free(wait_for("\"state\":\"done\"", career_job));
    free(wait_for("\"error\":\"\"},\"foreground\"", get_state));
    CHECK(post("move", "uid=" UID "&source=live") == 200);
    career_stop(); /* wherever it is: old or new */
    uint64_t now = image_hash(OFFLINE);
    CHECK(now == old_hash || now == new_hash);
    CHECK(!is_file(SAVES "/" STAGED_NAME, NULL, NULL) && !mounted[0]);
}

/* Back to the online save */

static const char *back_from = "kept";
static int do_go_back(void)
{
    text out = {0};
    int rc = career_go_back(UID, back_from, &out, err, sizeof(err));
    free(out.s);
    return rc;
}
static int same(const char *a, const char *b)
{
    return same_file(a, b, NULL);
}
/* The one backup that this job makes. */
static void find_gone(void)
{
    backup_list l;
    CHECK(!backup_list_read(UID, &l));
    restore_id[0] = 0;
    for (size_t i = 0; i < l.count && !restore_id[0]; i++)
        if (!strcmp(l.items[i].kind, BACKUP_KEPT))
            snprintf(restore_id, sizeof(restore_id), "%s", l.items[i].id);
    backup_list_free(&l);
    CHECK(restore_id[0]);
}
static const char *in_backup(const char *file)
{
    static char path[300];
    snprintf(path, sizeof(path), BACKUP_DIR "/%s/%s", restore_id, file);
    return path;
}
static void offers(const char *what)
{
    char find[40], *s = scanned();
    snprintf(find, sizeof(find), "\"goBack\":\"%s\"", what);
    if (!strstr(s, find))
        fprintf(stderr, "not %s in %s\n", find, s);
    CHECK(strstr(s, find));
    free(s);
}
/* Offline play wrote its driver into the online save. */
static void put_other_driver(void)
{
    bytes b = made_memory(&online_career, 1);
    CHECK(!memcmp(b.data + 4, "DRIVERIV", 8));
    b.data[12 + 47]++;
    write_online(ONLINE, &b);
    free(b.data);
}
/* A player who has played offline: the online save was emptied, the copy made
 * before. The system's copies of both are other files. */
static void played_offline(void)
{
    static const made_career nothing = {.seed = 11};
    fresh_root();
    CHECK(!do_after_game() && is_file(KEPT, NULL, NULL));
    put_online_save(ONLINE, &nothing, 1);
    put_online_save(ONLINE_COPY, &nothing, 1);
    bytes b = made_offline(&online_career);
    write_image(OFFLINE_COPY, "gt7save.bin", b.data, b.len);
    free(b.data);
}

static const char *system_writes_what = ONLINE;
static void system_writes(void)
{
    static const made_career nothing = {.seed = 12};
    if (!strcmp(system_writes_what, ONLINE))
        put_online_save(ONLINE, &nothing, 1);
    else
        put_offline_save(&nothing);
    char command[300];
    snprintf(command, sizeof(command), "cp %s build/saves-test/late", system_writes_what);
    shell(command);
}

/* GT7 makes a save: without its file (the career check does, for a backup that
 * waits), with a career that has just begun, or with one that was played. */
static void gt7_makes(int cars, unsigned played)
{
    const made_career c = {.seed = 5, .cars = (unsigned)cars, .played = played};
    CHECK(!is_file(OFFLINE, NULL, NULL)); /* a file that GT7 did not make would be one that the PS5 does not know */
    if (cars < 0)
        write_image(OFFLINE, "nothing", (const uint8_t *)"", 0);
    else
        put_offline_save(&c);
}

/* A file is on the console or in one of the backups. */
static int somewhere(const char *what, const char *place, const char *name)
{
    backup_list l;
    int found = same(what, place);
    CHECK(!backup_list_read(UID, &l));
    for (size_t i = 0; i < l.count && !found; i++)
    {
        char path[300];
        snprintf(path, sizeof(path), BACKUP_DIR "/%s/%s", l.items[i].id, name);
        found = same(what, path);
    }
    backup_list_free(&l);
    return found;
}

/* A save that broke off so many bytes from the name of this record on, with zeros where the rest should be. */
static bytes broken_off(bytes b, const char *name, long from)
{
    size_t at = 0;
    while (at + 8 < b.len && memcmp(b.data + at, name, strlen(name)))
        at++;
    CHECK(at + 8 < b.len);
    at += (size_t)from;
    memset(b.data + at, 0, b.len - at);
    return b;
}
/* What offline play makes of an online save: driver and styles behind what is there. */
static bytes played_on(bytes b)
{
    gt7_records r;
    CHECK(gt7_parse_memory(b.data, b.len, NULL, &r) > 1 && !strcmp(r.items[0].name, "DRIVERIV"));
    bytes out = {0};
    put(&out, b.data + r.items[1].offset, r.end - r.items[1].offset); /* GT7 has the driver behind the career */
    gt7_records_free(&r);
    put_memory(&out, "DRIVERIV", made_other("DRIV", 5, 8));
    put_memory(&out, "STYLEIV", made_other("STYL", 6, 3000));
    while (out.len < b.len)
        put_le(&out, 0, 4);
    free(b.data);
    return out;
}
static void put_one_offline(void *to, const char *name, uint32_t index, bytes body) { put_offline(to, name, index, 0x1000 + index, body, 0); }
/* An offline career with the layouts of 1.71, and an online save. */
static void put_full_offline(const full_career *c)
{
    static const char *const more[] = {"DATALOGGER", "PPRECIV"};
    bytes b = {0}, none = {0};
    full_records(c, &versions_171, 1, put_one_offline, &b);
    put_offline(&b, more[0], 7, 5, made_other("DLOG", 3, 20), 0);
    put_offline(&b, more[1], 31, 6, made_other("PPRE", 4, 40), 0);
    put_offline(&b, "DRFILEIV", 46, 0, none, 1);
    put_offline(&b, "LIVERYIV", 48, 0, none, 1);
    write_image(OFFLINE, "gt7save.bin", b.data, b.len);
    free(b.data);
}
static void put_full_online(const full_career *c, const made_versions *v)
{
    bytes b = full_memory(c, v, 1, 300000);
    write_online(ONLINE, &b);
    free(b.data);
}
/* What the offline save holds, record by record: those of the wanted online save, styles aside, and the others as they were. */
static void offline_holds(const bytes *want, const uint8_t *styles, size_t styles_size, unsigned from_online)
{
    uint8_t *raw;
    size_t len, n;
    gt7_records have, wanted;
    unsigned found = 0;
    CHECK(!read_file(OFFLINE, &raw, &len));
    memcpy(&n, raw + 40, sizeof(n));
    CHECK(!gt7_parse_offline(raw + 64, n, &have, err, sizeof(err)) && gt7_parse_memory(want->data, want->len, NULL, &wanted));
    for (size_t i = 0; i < have.count; i++)
    {
        const gt7_record *w = gt7_find(&wanted, have.items[i].name);
        const int is_styles = styles && !strcmp(have.items[i].name, "STYLEIV");
        if (!w)
            continue;
        found++;
        CHECK(have.items[i].size == (is_styles ? styles_size : w->size) && !memcmp(have.items[i].body, is_styles ? styles : w->body, have.items[i].size));
    }
    CHECK(found == from_online);
    gt7_records_free(&have);
    gt7_records_free(&wanted);
    free(raw);
}
static char *moved(int dry) /* the answer of an import */
{
    text out = {0};
    CHECK(!career_move(UID, "live", dry, &out, err, sizeof(err)));
    return out.s;
}
static void says(char *answer, const char *what)
{
    if (!strstr(answer, what))
        fprintf(stderr, "not %s in %s\n", what, answer);
    CHECK(strstr(answer, what));
    free(answer);
}

/* The career of a newer GT7 on the page: what 1.71 can have of it comes over, the online save stays as it is. */
static void test_newer_career(void)
{
    static const made_car cars[] = {{3503, 0, 0, 0}, {60001, 1, 1, 1}, {1470, 2, 2, 0}, {60002, 3, 3, 1}, {3452, 4, 4, 0}}, own[] = {{2026, 0, 0, 0}};
    static const full_career online = {61, cars, 5, 1, 88, 2}, offline = {62, own, 1, 0, 3, 0};
    static const char fit[] = "\"fit\":{\"cars\":3,\"carsOut\":2,\"booksOut\":2,\"levelFrom\":88,\"stylesFirst\":0,\"stylesPlain\":0}";
    phase = "career of a newer GT7";
    fresh_root();
    put_full_online(&online, &versions_173);
    put_full_offline(&offline);
    shell("cp " ONLINE " build/saves-test/first");
    uint64_t before = image_hash(OFFLINE);
    says(scanned(), fit);
    says(scanned(), "\"career\":{\"cars\":5,\"playSeconds\":700000,"); /* read from what 1.71 gets */
    says(scanned(), "\"tooNew\":\"CARDICIV, GAMECTX, GMSTATS, MLSTNACV, OPTION, PROGRESS, RACEASST\"");
    says(moved(1), fit); /* a test run */
    CHECK(image_hash(OFFLINE) == before && !count_kind(BACKUP_IMPORT));
    says(moved(0), fit);
    bytes want = full_memory(&online, &versions_171, 0, 0);
    offline_holds(&want, NULL, 0, 21);
    CHECK(count_kind(BACKUP_IMPORT) == 1 && same(ONLINE, "build/saves-test/first"));
    /* What came of it is a save of 1.71 like any other. */
    err[0] = 0;
    CHECK(!do_backup() && !err[0]);
    char id[64];
    CHECK(import_there(id));
    snprintf(restore_id, sizeof(restore_id), "%s", id);
    CHECK(!do_restore() && image_hash(OFFLINE) == before && same(ONLINE, "build/saves-test/first"));
    /* One part that nobody has seen so far: not at all. */
    made_versions v = versions_173;
    v.option++;
    put_full_online(&online, &v);
    says(scanned(), "\"fit\":null");
    CHECK(do_move() == -1 && strstr(err, "newer version of GT7 than 1.71") && strstr(err, "OPTION") && image_hash(OFFLINE) == before);
    /* Not at the start of GT7: there is no room for it. The page says where. */
    put_full_online(&online, &versions_173);
    CHECK(!unlink(OFFLINE) && do_next() == -1 && strstr(err, "then import on this page") && !import_next());
    says(scanned(), fit);
    free(want.data);
}

/* Offline play sold a car and bought another one, and wrote its styles into the online save. The cars in there are the old
 * ones: those that lost their style get it back from the first copy. */
static void test_lost_styles(void)
{
    static const made_car cars[] = {{3503, 0, 0, 0}, {1470, 1, 1, 0}, {3452, 2, 2, 0}}, sold[] = {{3503, 0, 0, 0}, {2026, 1, 1, 0}, {3452, 2, 2, 0}};
    static const full_career online = {71, cars, 3, 0, 9, 0}, offline = {72, sold, 3, 0, 9, 0};
    phase = "styles of other cars in the online save";
    fresh_root();
    put_full_online(&online, &versions_171);
    CHECK(!do_after_game() && same(ONLINE, KEPT));
    bytes b = {0}, whole = full_memory(&online, &versions_171, 1, 0);
    gt7_records r;
    gt7_parse_memory(whole.data, whole.len, NULL, &r);
    for (size_t i = 0; i < r.count; i++)
        if (strcmp(r.items[i].name, "STYLEIV"))
            put(&b, whole.data + r.items[i].offset, 12 + r.items[i].size);
    put_memory(&b, "STYLEIV", full_styles(&offline, 1));
    while (b.len < 300000)
        put_le(&b, 0, 4);
    write_online(ONLINE, &b);
    put_full_offline(&offline);
    says(scanned(), "\"fit\":{\"cars\":3,\"carsOut\":0,\"booksOut\":0,\"levelFrom\":0,\"stylesFirst\":0,\"stylesPlain\":1}");
    says(moved(0), "\"stylesFirst\":1,\"stylesPlain\":0}");
    /* The two that fitted stay as they are now, the lost one is that of the first copy. */
    static const made_car mixed_cars[] = {{3503, 0, 0, 0}, {1470, 1, 1, 0}, {3452, 2, 2, 0}};
    bytes now = full_styles(&offline, 1), old = full_styles(&(full_career){71, mixed_cars, 3, 0, 9, 0}, 1);
    const size_t blocks = 48 + 2 + 3 * 2, first = 352, second = 368; /* the same sizes in both */
    CHECK(now.len == old.len && now.len == blocks + 2 * first + second);
    memcpy(now.data + blocks + first, old.data + blocks + first, second);
    offline_holds(&b, now.data, now.len, 21);
    /* Without the first copy: a plain one. */
    CHECK(!unlink(KEPT));
    says(moved(0), "\"stylesFirst\":0,\"stylesPlain\":1}");
    /* A save whose styles fit is not touched. */
    put_full_online(&online, &versions_171);
    says(scanned(), "\"tooNew\":\"\",\"fit\":null");
    says(moved(0), "\"fit\":null");
    offline_holds(&whole, NULL, 0, 21);
    gt7_records_free(&r);
    free(whole.data);
    free(b.data);
    free(now.data);
    free(old.data);
}

static void put_broken_offline(const char *path, const char *name, long from)
{
    bytes b = broken_off(made_offline(&offline_career), name, from);
    write_image(path, "gt7save.bin", b.data, b.len);
    free(b.data);
}

/* Written by a GT7 newer than 1.71: no way leads into this one, with an offline career or without. */
static void test_too_new(void)
{
    /* The version that 1.71 gives them. */
    static const struct
    {
        const char *name;
        unsigned version;
    } own[] = {{"GAMECTX", 24}, {"GMSTATS", 14}, {"PROGRESS", 27}, {"GARAGE", 4}, {"DRIVERIV", 1}};
    char list[512];
    gt7_records r;
    phase = "online save of a newer GT7";
    for (unsigned i = 0; i < 2 * sizeof(own) / sizeof(own[0]); i++)
    {
        const char *name = own[i / 2].name;
        unsigned version = own[i / 2].version + i % 2;
        fault_at = (int)i;
        bytes b = made_memory(&online_career, 1);
        set_version(&b, name, version, 8);
        gt7_parse_memory(b.data, b.len, NULL, &r);
        gt7_too_new(&r, list, sizeof(list));
        CHECK(!strcmp(list, i % 2 ? name : ""));
        gt7_records_free(&r);
        fresh_root();
        write_online(ONLINE, &b);
        free(b.data);
        shell("cp " ONLINE " build/saves-test/first");
        CHECK(!unlink(OFFLINE));
        char *said = scanned();
        snprintf(list, sizeof(list), "\"tooNew\":\"%s\"", i % 2 ? name : "");
        CHECK(strstr(said, list) && strstr(said, "\"hasCareer\":true"));
        free(said);
        if (!(i % 2))
        {
            CHECK(!do_next() && import_next());
            continue;
        }
        CHECK(do_next() == -1 && strstr(err, "newer version of GT7 than 1.71") && strstr(err, name) && !import_next());
        CHECK(same(ONLINE, "build/saves-test/first") && same(ONLINE, KEPT)); /* kept as it is, for the way back */
        /* The offline career has the same new version: still nothing for this GT7. */
        fresh_root();
        shell("cp build/saves-test/first " ONLINE);
        bytes offline = made_offline(&offline_career);
        set_version(&offline, name, version, 32);
        write_image(OFFLINE, "gt7save.bin", offline.data, offline.len);
        free(offline.data);
        uint64_t before = image_hash(OFFLINE);
        CHECK(do_move() == -1 && strstr(err, "newer version of GT7 than 1.71") && strstr(err, name));
        CHECK(image_hash(OFFLINE) == before && !count_kind(BACKUP_IMPORT) && same(ONLINE, "build/saves-test/first"));
        /* Such a backup does not come back. */
        CHECK(!do_backup());
        backup_list l;
        CHECK(!backup_list_read(UID, &l) && l.count == 1);
        snprintf(restore_id, sizeof(restore_id), "%s", l.items[0].id);
        backup_list_free(&l);
        CHECK(do_restore() == -1 && strstr(err, "This backup is from a newer version of GT7 than 1.71") && image_hash(OFFLINE) == before && !count_kind(BACKUP_RESTORE));
    }
    fault_at = 0;
}

static void test_broken_off(void)
{
    static const char *const records[] = {"GARAGE", "STGDBK", "CARCOLIV"}; /* behind the last one nothing important is missing */
    static const long into[] = {3000, 60, 60}; /* the first one between two cars */
    gt7_records r = {0};
    phase = "broke off";
    CHECK(!gt7_broken_off(&r));
    for (size_t zeros = 0; zeros < 300; zeros++) /* a whole save can end in some */
    {
        bytes b = {0};
        put_memory(&b, "GARAGE", made_garage(&online_career));
        memset(b.data + b.len - zeros, 0, zeros);
        b.data[b.len - zeros - 1] = 1;
        fault_at = (int)zeros;
        CHECK(gt7_parse_memory(b.data, b.len, NULL, &r) == 1 && gt7_broken_off(&r) == (zeros >= 128));
        gt7_records_free(&r);
        free(b.data);
    }
    /* A save goes on behind a record that ends in zeros. Only driver and styles behind it are from offline play. */
    static const struct
    {
        struct
        {
            const char *name;
            size_t zeros;
        } records[4];
        int broken;
    } lists[] = {
        {{{"GARAGE", 200}, {"GMSTATS", 2}}, 0},
        {{{"GARAGE", 200}, {"DRIVERIV", 2}, {"STYLEIV", 4}}, 1},
        {{{"GARAGE", 200}, {"STYLEIV", 4}, {"DRIVERIV", 2}}, 1},
        {{{"GARAGE", 200}, {"DRIVERIV", 2}}, 1},
        {{{"GARAGE", 127}, {"DRIVERIV", 2}, {"STYLEIV", 127}}, 0},
        {{{"GARAGE", 200}, {"GMSTATS", 2}, {"DRIVERIV", 2}, {"STYLEIV", 4}}, 0},
        {{{"GARAGE", 200}, {"DRIVERIV", 2}, {"STYLEIV", 4}, {"UCWLIV", 2}}, 0},
        {{{"GARAGE", 200}, {"STYLEIVX", 4}}, 0},
        {{{"GARAGE", 2}, {"DRIVERIV", 2}, {"STYLEIV", 200}}, 1},
        {{{"GARAGE", 2}, {"STYLEIV", 200}, {"DRIVERIV", 2}}, 1},
        {{{"GARAGE", 2}, {"STYLEIV", 200}, {"UCWLIV", 2}}, 0},
    };
    for (size_t i = 0; i < sizeof(lists) / sizeof(lists[0]); i++)
    {
        bytes b = {0};
        size_t n = 0;
        for (; n < 4 && lists[i].records[n].name; n++)
        {
            bytes one = made_other("MADE", 7, 300);
            memset(one.data + one.len - lists[i].records[n].zeros, 0, lists[i].records[n].zeros);
            one.data[one.len - lists[i].records[n].zeros - 1] = 1;
            put_memory(&b, lists[i].records[n].name, one);
        }
        fault_at = (int)i;
        CHECK(gt7_parse_memory(b.data, b.len, NULL, &r) == n && gt7_broken_off(&r) == lists[i].broken);
        gt7_records_free(&r);
        free(b.data);
    }

    /* An online save: nothing takes it, but it is kept: a copy without its end is better than none.
     * The same when offline play went on in it before GT7 EE saw it. */
    for (unsigned i = 0; i < 6; i++)
    {
        fault_at = (int)i;
        fresh_root();
        bytes b = broken_off(made_memory(&online_career, 1), records[i % 3], 8 + into[i % 3]);
        if (i >= 3)
            b = played_on(b);
        write_online(ONLINE, &b);
        free(b.data);
        shell("cp " ONLINE " build/saves-test/first");
        CHECK(!do_after_game() && same(ONLINE, KEPT) && in_log("broke off") == 1);
        offers(""); /* neither of both is one to go back to */
        char *said = scanned();
        CHECK(strstr(said, "\"key\":\"live\"") && strstr(said, "\"hasCareer\":true,\"broken\":true") && !strstr(said, "\"broken\":false"));
        free(said);
        CHECK(!career_keep_online(1, err, sizeof(err)) && in_log("broke off") == 1);
        CHECK(do_move() == -1 && strstr(err, "This online save broke off") && !count_kind(BACKUP_IMPORT));
        for (int kept = 0; kept < 2; kept++)
        {
            back_from = kept ? "kept" : "live";
            CHECK(do_go_back() == -1 && strstr(err, "This online save broke off") && !count_kind(BACKUP_KEPT));
        }
        CHECK(image_hash(OFFLINE) == old_hash && same(ONLINE, "build/saves-test/first"));
        CHECK(!unlink(OFFLINE) && do_next() == -1 && strstr(err, "This online save broke off") && !import_next());
    }
    /* It broke off after a whole copy was made: that one can go back into its place, also after more offline play. */
    for (int played = 0; played < 2; played++)
    {
        fresh_root();
        char *said = scanned();
        CHECK(strstr(said, "\"broken\":false") && !strstr(said, "\"broken\":true"));
        free(said);
        CHECK(!do_after_game() && !in_log("broke off"));
        bytes later = broken_off(made_memory(&online_career, 1), "STGDBK", 8 + 60);
        if (played)
            later = played_on(later);
        write_online(ONLINE, &later);
        free(later.data);
        offers("kept");
        back_from = "kept";
        CHECK(!do_go_back() && same(ONLINE, KEPT));
    }

    /* The offline save: a look at it says what it said before. Nothing is moved into it. */
    fresh_root();
    put_broken_offline(OFFLINE, "CARCOLIV", 32 + 10);
    uint64_t broken = image_hash(OFFLINE);
    char *s = scanned();
    CHECK(broken && strstr(s, "\"usable\":true"));
    free(s);
    CHECK(!do_after_game() && count_kind(BACKUP_AUTO) == 1 && !count_kind(BACKUP_DAMAGED));
    CHECK(do_move() == -1 && strstr(err, "The offline save is damaged: it broke off") && image_hash(OFFLINE) == broken && !count_kind(BACKUP_IMPORT));

    /* A backup of one does not come back, neither at once nor into the save that GT7 makes for it. */
    for (int there = 1; there >= 0; there--)
    {
        fresh_root();
        CHECK(!do_backup());
        backup_list l;
        CHECK(!backup_list_read(UID, &l) && l.count == 1);
        snprintf(restore_id, sizeof(restore_id), "%s", l.items[0].id);
        backup_list_free(&l);
        shell("cp " OFFLINE " build/saves-test/first");
        if (!there)
            unlink(OFFLINE);
        for (unsigned i = 0; i < 3; i++)
        {
            fault_at = (int)i;
            put_broken_offline(in_backup(OFFLINE_SAVE), records[i], 32 + 10);
            CHECK(do_restore() == -1 && strstr(err, "This backup is damaged: the save in it broke off") && !waits);
        }
        /* Between two records: the list ends well, but parts that no career is without are gone. */
        put_broken_offline(in_backup(OFFLINE_SAVE), "GAMECTX", -24);
        CHECK(do_restore() == -1 && strstr(err, "This backup is not complete: PROGRESS, GAMECTX, EVTRECIV, STGDBK missing") && !waits);
        CHECK(there ? image_hash(OFFLINE) == old_hash : !is_file(OFFLINE, NULL, NULL));
        CHECK(!count_kind(BACKUP_RESTORE));
        char command[400];
        snprintf(command, sizeof(command), "cp build/saves-test/first %s", in_backup(OFFLINE_SAVE));
        shell(command);
        CHECK(!do_restore() && waits == !there);
        if (there)
            continue;
        put_broken_offline(in_backup(OFFLINE_SAVE), "STGDBK", 32 + 10);
        gt7_makes(0, 90);
        CHECK(do_after_game() == -1 && strstr(err, "is damaged. Choose another one") && is_file(OFFLINE, NULL, NULL));
    }
    fault_at = 0;
}

static void test_go_back(void)
{
    struct stat st;
    char first[64];
    phase = "go back";
    played_offline();
    CHECK(!career_start_new("user=" UID));
    CHECK(!career_prepare()); /* there is a save, whatever was chosen */
    shell("cp " ONLINE " build/saves-test/emptied && cp " OFFLINE_COPY " build/saves-test/old && chmod 0640 " ONLINE);
    offers("kept");
    back_from = "live";
    CHECK(do_go_back() == -1 && strstr(err, "holds no career") && image_hash(OFFLINE) == old_hash && !count_kind(BACKUP_KEPT));
    back_from = "kept";
    CHECK(!do_go_back());
    CHECK(!is_file(OFFLINE, NULL, NULL) && !is_file(OFFLINE_COPY, NULL, NULL) && !is_file(ONLINE_COPY, NULL, NULL));
    CHECK(same(ONLINE, KEPT) && !stat(ONLINE, &st) && (st.st_mode & 0777) == 0640);
    find_gone();
    CHECK(backup_hash(restore_id) == old_hash && same(in_backup(ONLINE_SAVE), "build/saves-test/emptied") && same(in_backup("sdimg_sce_bu_gt7offline"), "build/saves-test/old"));
    CHECK(!is_file(in_backup("sdimg_sce_bu_sce_sdmemory"), NULL, NULL)); /* the same online save as the live one */
    CareerChoices c;
    career_start_choices(1, &c);
    CHECK(!c.new_users && !c.had_users && !c.restore_users); /* GT7 asks as it asks a new player */
    offers("done");
    CHECK(do_go_back() == -1 && strstr(err, "already") && count_kind(BACKUP_KEPT) == 1);
    CHECK(!do_after_game() && career_start_expected(0x1a2b3c4d) == 0);
    /* The offline career comes back, as soon as GT7 has made a save. */
    CHECK(!do_restore() && waits && !is_file(OFFLINE, NULL, NULL));
    gt7_makes(-1, 0);
    CHECK(!do_after_game() && image_hash(OFFLINE) == old_hash && !count_kind(BACKUP_RESTORE));
    offers("live"); /* the online save is the copy now */
    CHECK(!do_go_back() && same(ONLINE, KEPT) && !is_file(OFFLINE, NULL, NULL) && count_kind(BACKUP_KEPT) == 2);
    snprintf(first, sizeof(first), "%s", restore_id);
    find_gone();
    CHECK(!is_file(in_backup(ONLINE_SAVE), NULL, NULL)); /* nothing was replaced */

    phase = "go back, online save";
    fresh_root();
    CHECK(do_go_back() == -1 && strstr(err, "not there any more"));
    offers("live"); /* no copy yet */
    CHECK(!do_after_game());
    offers("live");
    put_other_driver();
    offers("kept");
    CHECK(!do_go_back() && same(ONLINE, KEPT));
    /* Played online after the copy was made. */
    fresh_root();
    CHECK(!do_after_game());
    made_career later = online_career;
    later.played += 3600;
    put_online_save(ONLINE, &later, 1);
    shell("cp " ONLINE " build/saves-test/later");
    offers("ask");
    back_from = "live";
    CHECK(!do_go_back() && same(ONLINE, "build/saves-test/later") && !is_file(OFFLINE, NULL, NULL));
    offers("done");
    /* The online save alone: closed before the new career was saved. */
    back_from = "kept";
    played_offline();
    unlink(OFFLINE);
    offers("kept");
    CHECK(!do_go_back() && same(ONLINE, KEPT));
    offers("done");
    find_gone();
    CHECK(do_restore() == -1 && strstr(err, "holds no offline save"));

    phase = "go back, the other choice";
    fresh_root();
    CHECK(!do_after_game());
    put_online_save(ONLINE, &later, 1);
    shell("cp " ONLINE " build/saves-test/later");
    CHECK(!do_go_back() && same(ONLINE, KEPT));
    find_gone();
    snprintf(first, sizeof(first), "%s", restore_id);
    back_from = first;
    CHECK(!do_go_back() && same(ONLINE, "build/saves-test/later"));
    find_gone();
    CHECK(strcmp(first, restore_id) && same(in_backup(ONLINE_SAVE), KEPT));
    char *s = scanned();
    CHECK(strstr(s, "The online save before another one took its place"));
    free(s);
    CHECK(do_go_back() == -1 && strstr(err, "already"));
    back_from = restore_id; /* and back again; with an offline save too */
    gt7_makes(3, 100);
    CHECK(!do_go_back() && same(ONLINE, KEPT) && !is_file(OFFLINE, NULL, NULL));
    back_from = "1a2b3c4e-" TITLE "-20261223-112000";
    CHECK(do_go_back() == -1 && strstr(err, "not there any more"));
    back_from = "kept";

    phase = "go back, the system's copy";
    /* The live save is broken, the system's copy holds the newest career: it is not lost. */
    fresh_root();
    CHECK(!do_after_game());
    put_file(ONLINE, "broken", 6);
    later.played += 360000;
    put_online_save(ONLINE_COPY, &later, 1);
    shell("cp " ONLINE_COPY " build/saves-test/later");
    CHECK(!do_go_back() && same(ONLINE, KEPT) && !is_file(ONLINE_COPY, NULL, NULL));
    find_gone();
    CHECK(same(in_backup("sdimg_sce_bu_sce_sdmemory"), "build/saves-test/later"));
    s = scanned();
    CHECK(strstr(s, "{\"name\":\"sdimg_sce_bu_sce_sdmemory\""));
    free(s);
    /* One that cannot be read at all goes into the backup too. */
    played_offline();
    put_file(ONLINE_COPY, "broken too", 10);
    CHECK(!do_go_back() && !is_file(ONLINE_COPY, NULL, NULL));
    find_gone();
    size_t size;
    CHECK(is_file(in_backup("sdimg_sce_bu_sce_sdmemory"), NULL, &size) && size == 10);

    /* The live save is the one that comes back already, the system's copy holds
     * another career, and GT7 starts at any moment or a delete fails: that
     * career is never only in a backup that is dropped. */
    phase = "go back, a third career";
    for (int faults = 0; faults < 2; faults++)
        for (int n = 1, reached = 1; reached; n++)
        {
            played_offline();
            shell("cp " KEPT " " ONLINE);
            put_online_save(ONLINE_COPY, &later, 1);
            shell("cp " ONLINE_COPY " build/saves-test/later");
            fault_at = n;
            fault_count = game_checks = 0;
            if (faults)
                fault_mode = DISK_FULL;
            else
                game_starts_at = n;
            int rc = do_go_back();
            fault_mode = NO_FAULT;
            reached = (faults ? fault_count : game_checks) >= n;
            game_starts_at = 0;
            CHECK(reached || !rc);
            CHECK(somewhere("build/saves-test/later", ONLINE_COPY, "sdimg_sce_bu_sce_sdmemory"));
            CHECK(is_file(OFFLINE, NULL, NULL) || !rc);
        }

    phase = "go back, no online save";
    /* Only GT7 can make a save, so nothing is put where none is. */
    played_offline();
    unlink(ONLINE);
    offers("start");
    CHECK(do_go_back() == -1 && strstr(err, "Start GT7 once") && !is_file(ONLINE, NULL, NULL) && image_hash(OFFLINE) == old_hash && !count_kind(BACKUP_KEPT));
    back_from = "live";
    CHECK(do_go_back() == -1 && strstr(err, "Start GT7 once") && !is_file(ONLINE, NULL, NULL));
    back_from = "kept";
    fresh_root();
    unlink(ONLINE);
    offers("");

    /* A save that is written meanwhile is not lost, whenever that is. */
    phase = "go back, written meanwhile";
    for (int offline = 0; offline < 2; offline++)
        for (int n = 1, reached = 1; reached; n++)
        {
            played_offline();
            system_writes_what = offline ? OFFLINE : ONLINE;
            system_writes_at = fault_at = n;
            int rc = do_go_back();
            reached = !system_writes_at;
            CHECK(reached || !rc);
            system_writes_at = 0;
            CHECK(!reached || somewhere("build/saves-test/late", system_writes_what, offline ? OFFLINE_SAVE : ONLINE_SAVE));
        }
    system_writes_what = ONLINE;

    phase = "go back, refused";
    played_offline();
    game = 1;
    CHECK(do_go_back() == -1 && strstr(err, "running"));
    game = 0;
    put_file(KEPT, "broken", 6);
    CHECK(do_go_back() == -1 && strstr(err, "cannot be read"));
    CHECK(image_hash(OFFLINE) == old_hash && !same(ONLINE, KEPT) && !count_kind(BACKUP_KEPT));
    /* Only a whole online career, and not one that was searched together. */
    played_offline();
    put_broken_online("QUEST", "\0\0\0\0");
    shell("cp " ONLINE " " KEPT);
    put_online_save(ONLINE, &(made_career){.seed = 11}, 1);
    offers("");
    CHECK(do_go_back() == -1 && strstr(err, "not complete") && image_hash(OFFLINE) == old_hash && !same(ONLINE, KEPT));
    put_broken_online(NULL, "\0\0\0\0"); /* the start is overwritten */
    offers("");
    /* Every record is found, but only by searching: what else is wrong with it is not known. */
    bytes b = made_memory(&online_career, 1);
    uint8_t *queue = b.data, *all = malloc(b.len);
    uint32_t n;
    while (memcmp(queue + 4, "BATCHQUE", 8))
        queue++;
    memcpy(&n, queue, 4);
    n += 12;
    memcpy(all, queue, n);
    memcpy(all + n, b.data, (size_t)(queue - b.data));
    memcpy(all + (queue - b.data) + n, queue + n, b.len - (size_t)(queue - b.data) - n);
    memset(all, 0, 4);
    free(b.data);
    b.data = all;
    write_online(ONLINE, &b);
    free(all);
    s = scanned();
    CHECK(strstr(s, "\"salvaged\":true") && strstr(s, "\"hasCareer\":true") && strstr(s, "\"missing\":\"\"") && strstr(s, "\"goBack\":\"\""));
    free(s);
    back_from = "live";
    CHECK(do_go_back() == -1 && strstr(err, "holds no career") && image_hash(OFFLINE) == old_hash);
    back_from = "kept";
    /* No room: said before anything is copied. */
    played_offline();
    unlink(OFFLINE);
    disk_full = 1;
    folders = 0;
    CHECK(do_go_back() == -1 && strstr(err, "Not enough free space") && !folders && !same(ONLINE, KEPT));
    disk_full = 0;
    /* A damaged offline save can go too. */
    played_offline();
    write_image(OFFLINE, "gt7save.bin", (const uint8_t *)"broken", 6);
    shell("cp " OFFLINE " build/saves-test/broken");
    CHECK(!do_go_back() && !is_file(OFFLINE, NULL, NULL));
    find_gone();
    CHECK(same(in_backup(OFFLINE_SAVE), "build/saves-test/broken"));
}

/* Whatever happens: both saves are whole, the online career is never worse than
 * before, and what is gone from the console is in the backup. */
static void check_going_back(int rc, int done)
{
    int there = is_file(OFFLINE, NULL, NULL), in_place = same(ONLINE, KEPT);
    CHECK(in_place || same(ONLINE, "build/saves-test/emptied"));
    CHECK(there ? image_hash(OFFLINE) == old_hash : in_place);
    if (rc == -1 && !done)
        CHECK(there);
    if (!rc)
        CHECK(!there && in_place && !is_file(OFFLINE_COPY, NULL, NULL) && (!done || !is_file(ONLINE_COPY, NULL, NULL))); /* else the next try takes it */
    CHECK(somewhere("build/saves-test/emptied", ONLINE, ONLINE_SAVE) && somewhere("build/saves-test/system", ONLINE_COPY, "sdimg_sce_bu_sce_sdmemory") &&
          somewhere("build/saves-test/old", OFFLINE_COPY, "sdimg_sce_bu_gt7offline"));
    backup_list l;
    CHECK(!backup_list_read(UID, &l));
    for (size_t i = 0; i < l.count; i++)
    {
        uint64_t hash = backup_hash(l.items[i].id);
        there |= hash == old_hash;
        CHECK(hash || strstr(l.items[i].kind, BACKUP_KEPT)); /* that one can hold online saves only */
    }
    CHECK(there);
    backup_list_free(&l);
}
/* What the payload does when it is loaded again. */
static void loaded_again(void)
{
    CHECK(!career_prepare() && !do_after_game() && !is_file(SAVES "/" STAGED_NAME, NULL, NULL));
}
/* The backup of restore_id is in the save, or it was not touched. */
static void check_restoring(int rc, int done)
{
    int there = is_file(OFFLINE, NULL, NULL);
    CHECK(backup_hash(restore_id) == old_hash);
    if (!there)
        return; /* before GT7 made a save: only the choice is written */
    CHECK(image_hash(OFFLINE) == old_hash || (rc && !done && same(OFFLINE, "build/saves-test/made")));
}
static void restore_again(void)
{
    char id[80];
    if (is_file(OFFLINE, NULL, NULL))
    {
        CHECK(!career_start_restoring(0x1a2b3c4d, id, sizeof(id))); /* it is in, so nothing waits */
        return;
    }
    CHECK(!do_restore() && career_start_restoring(0x1a2b3c4d, id, sizeof(id)) && !strcmp(id, restore_id));
}
static unsigned interrupted(int (*job)(void), void (*check)(int, int), void (*again)(void))
{
    unsigned rounds = 0;
    for (int mode = NO_FAULT; mode <= DISK_FULL; mode++)
        for (int n = 1;; n++, rounds++)
        {
            int status, code;
            load_template();
            fault_at = n;
            pid_t child = fork();
            if (!child)
            {
                fault_mode = mode;
                game_starts_at = mode ? 0 : n;
                int rc = job();
                CHECK(!mounted[0]);
                _exit((mode ? fault_count : game_checks) < n ? rc ? 60 : 50 : rc ? 1 : 0);
            }
            CHECK(child > 0 && waitpid(child, &status, 0) == child && WIFEXITED(status));
            code = WEXITSTATUS(status);
            CHECK(code == CRASHED || code == 50 || code == 1 || !code);
            check(code == 1 ? -1 : code == CRASHED ? 1 : 0, 0);
            loaded_again();
            check(1, 0);
            again();
            check(0, 1);
            if (code == 50)
                break;
        }
    fault_at = 0;
    return rounds;
}
static void go_back_again(void)
{
    /* Not "your save is gone" to a player who went back. */
    CHECK(career_start_expected(0x1a2b3c4d) == is_file(OFFLINE, NULL, NULL));
    CHECK(!do_go_back() || strstr(err, "already"));
}
static void test_go_back_interrupted(void)
{
    static const made_career other = {.seed = 13, .cars = 50, .played = 900000, .earned = 70000000};
    phase = "go back, interrupted";
    played_offline();
    put_online_save(ONLINE_COPY, &other, 1);
    shell("cp " ONLINE " build/saves-test/emptied && cp " OFFLINE_COPY " build/saves-test/old && cp " ONLINE_COPY " build/saves-test/system");
    save_template();
    printf("go back: %u interruptions\n", interrupted(do_go_back, check_going_back, go_back_again));
}

/* The PS5 deletes a save that it cannot open. */
static void test_gone(void)
{
    CareerChoices c;
    phase = "gone";
    fresh_root();
    char *s = scanned();
    CHECK(strstr(s, "\"gone\":false,\"restoring\":\"\""));
    free(s);
    career_start_choices(1, &c);
    CHECK(c.users[0] == 0x1a2b3c4d && c.had_users == 1 && !c.new_users);
    CHECK(!do_after_game());
    unlink(OFFLINE);
    s = scanned();
    CHECK(strstr(s, "\"found\":false") && strstr(s, "\"gone\":true"));
    free(s);
    CHECK(!career_prepare() && !do_after_game());
    career_start_choices(2, &c);
    CHECK(c.had_users == 1 && count_kind(BACKUP_AUTO) + count_kind(BACKUP_KEPT) == 1);
    /* The player goes on without it: the backup alone does not bring the question back. */
    CHECK(!career_start_let_go(0x1a2b3c4d) && !career_prepare() && !do_after_game());
    s = scanned();
    CHECK(strstr(s, "\"gone\":false"));
    free(s);
    career_start_choices(3, &c);
    CHECK(!c.had_users);
    /* A new one, and gone again. */
    gt7_makes(0, 10);
    CHECK(!do_after_game() && !unlink(OFFLINE));
    career_start_choices(4, &c);
    CHECK(c.had_users == 1);

    /* Nothing noted yet: a good backup tells. */
    fresh_root();
    CHECK(!do_after_game());
    unlink(OFFLINE);
    shell("rm " CAREER_DIR "/" MARK "offline-" UID);
    CHECK(!career_prepare() && career_start_expected(0x1a2b3c4d) == 1);
    /* None, or only a damaged one: a new player. */
    fresh_root();
    write_image(OFFLINE, "gt7save.bin", (const uint8_t *)"broken", 6);
    CHECK(do_after_game() == -1 && count_kind(BACKUP_DAMAGED) == 1);
    unlink(OFFLINE);
    shell("rm " CAREER_DIR "/" MARK "offline-" UID);
    CHECK(!career_prepare() && career_start_expected(0x1a2b3c4d) == -1);
    career_start_choices(5, &c);
    CHECK(!c.had_users);
}

/* A backup without a save to put it into. */
static void test_waiting(void)
{
    char id[80], first[64];
    phase = "waiting";
    fresh_root();
    CHECK(!do_after_game());
    backup_list l;
    CHECK(!backup_list_read(UID, &l) && l.count == 1);
    snprintf(restore_id, sizeof(restore_id), "%s", l.items[0].id);
    snprintf(first, sizeof(first), "%s", restore_id);
    backup_list_free(&l);
    unlink(OFFLINE);
    game = 1;
    CHECK(do_restore() == -1 && !career_start_restoring(0x1a2b3c4d, id, sizeof(id)));
    game = 0;
    CHECK(!do_restore() && waits && !is_file(OFFLINE, NULL, NULL) && !is_file(SAVES "/" STAGED_NAME, NULL, NULL));
    CHECK(count_kind(BACKUP_KEPT) == 1); /* never deleted by itself while it waits */
    char *s = scanned();
    CHECK(strstr(s, "\"restoring\":\"" UID "-" TITLE "-"));
    free(s);
    CareerChoices c;
    career_start_choices(1, &c);
    CHECK(c.users[0] == 0x1a2b3c4d && c.restore_users == 1);
    /* GT7 did not get there: nothing happens. */
    CHECK(!do_after_game() && !is_file(OFFLINE, NULL, NULL));
    /* It cannot be opened right now: not touched, later. */
    gt7_makes(-1, 0);
    mounts_fail = -1;
    CHECK(do_after_game() == 2 && image_hash(OFFLINE) != old_hash);
    mounts_fail = 0;
    notified[0] = 0;
    CHECK(!do_after_game() && image_hash(OFFLINE) == old_hash && strstr(notified, "restored"));
    CHECK(!career_start_restoring(0x1a2b3c4d, id, sizeof(id)) && !count_kind(BACKUP_DAMAGED) && career_start_expected(0x1a2b3c4d) == 1);

    /* The save can be opened, the backup cannot right now: it is not damaged, it waits on. */
    for (int cars = 0; cars >= -1; cars--)
    {
        unlink(OFFLINE);
        CHECK(!do_restore() && waits);
        gt7_makes(cars, cars ? 0 : 90);
        uint64_t empty = image_hash(OFFLINE);
        mounts_fail_after = 1;
        mounts_fail = 2; /* it is tried twice */
        CHECK(do_after_game() == 2 && strstr(err, "could not be read right now") && !mounts_fail);
        CHECK(is_file(OFFLINE, NULL, NULL) && image_hash(OFFLINE) == empty && career_start_restoring(0x1a2b3c4d, id, sizeof(id)));
        CHECK(!do_after_game() && image_hash(OFFLINE) == old_hash && !career_start_restoring(0x1a2b3c4d, id, sizeof(id)));
    }

    /* A career that has just begun: nobody misses it. */
    unlink(OFFLINE);
    CHECK(!do_restore() && waits);
    gt7_makes(0, 90);
    CHECK(!do_after_game() && image_hash(OFFLINE) == old_hash);
    /* One with a car, or a damaged one: the player decides, and it goes into a backup first. */
    for (int damaged = 0; damaged < 2; damaged++)
    {
        unlink(OFFLINE);
        CHECK(!do_restore() && waits);
        gt7_makes(1, 900);
        if (damaged)
            write_image(OFFLINE, "gt7save.bin", (const uint8_t *)"broken", 6);
        uint64_t played = image_hash(OFFLINE);
        CHECK(do_after_game() == (damaged ? -1 : 0) && image_hash(OFFLINE) == played && career_start_restoring(0x1a2b3c4d, id, sizeof(id)));
        CHECK(!do_restore() && !waits && image_hash(OFFLINE) == old_hash && !career_start_restoring(0x1a2b3c4d, id, sizeof(id)));
        CHECK(count_kind(BACKUP_RESTORE) == (unsigned)damaged + 1);
    }
    /* The backup is damaged or gone by then. */
    unlink(OFFLINE);
    CHECK(!do_restore() && waits);
    CHECK(!backup_delete(first));
    s = scanned();
    CHECK(strstr(s, "\"restoring\":\"\""));
    free(s);
    gt7_makes(0, 90);
    uint64_t made = image_hash(OFFLINE);
    CHECK(!do_after_game() && image_hash(OFFLINE) == made && !career_start_restoring(0x1a2b3c4d, id, sizeof(id)));
    for (int cars = 0; cars >= -1; cars--)
    {
        fresh_root();
        CHECK(!do_backup() && !backup_list_read(UID, &l));
        snprintf(restore_id, sizeof(restore_id), "%s", l.items[0].id);
        backup_list_free(&l);
        unlink(OFFLINE);
        CHECK(!do_restore() && waits);
        write_image(in_backup(OFFLINE_SAVE), "gt7save.bin", (const uint8_t *)"broken", 6);
        gt7_makes(cars, cars ? 0 : 90);
        made = image_hash(OFFLINE);
        CHECK(do_after_game() == -1 && strstr(err, "is damaged. Choose another one") && !career_start_restoring(0x1a2b3c4d, id, sizeof(id)));
        /* A career without a car stays: GT7 can go on with it. */
        if (!cars)
            CHECK(is_file(OFFLINE, NULL, NULL) && image_hash(OFFLINE) == made);
    }
    /* An empty save that nothing fills would keep GT7 from starting. */
    CHECK(!is_file(OFFLINE, NULL, NULL) && career_start_expected(0x1a2b3c4d) == 1);
    unlink(OFFLINE);
    CHECK(do_restore() == -1 && strstr(err, "This backup is damaged"));
}

/* A wait has an end. */
static void waits_for_first(void)
{
    backup_list l;
    fresh_root();
    CHECK(!do_after_game() && !backup_list_read(UID, &l) && l.count == 1);
    snprintf(restore_id, sizeof(restore_id), "%s", l.items[0].id);
    backup_list_free(&l);
    unlink(OFFLINE);
    CHECK(!do_restore() && waits);
}
static void test_waiting_ends(void)
{
    const uint32_t user = 0x1a2b3c4d;
    made_career c = {.seed = 5, .cars = 2, .played = 900};
    char id[80], *s;
    CareerChoices choices;
    phase = "waiting, backup deleted";
    waits_for_first();
    career_start_choices(1, &choices);
    CHECK(choices.restore_users == 1);
    career_backup_deleted("1a2b3c4d-" TITLE "-1"); /* another one */
    CHECK(career_start_restoring(user, id, sizeof(id)));
    CHECK(!backup_delete(restore_id));
    career_start_choices(2, &choices);
    CHECK(!choices.restore_users && choices.had_users == 1); /* no empty save for nothing */
    career_backup_deleted(restore_id);
    CHECK(!career_start_restoring(user, id, sizeof(id)) && career_can_go_on(UID));
    /* Deleted after GT7 made the empty save: that one goes too. */
    waits_for_first();
    gt7_makes(-1, 0);
    free(scanned());
    CHECK(!career_can_go_on(UID));
    CHECK(!backup_delete(restore_id));
    career_backup_deleted(restore_id);
    CHECK(career_start_restoring(user, id, sizeof(id)));
    CHECK(do_after_game() == -1 && strstr(err, "not there any more") && !is_file(OFFLINE, NULL, NULL) && !career_start_restoring(user, id, sizeof(id)));
    /* It could not be looked into, or not be deleted: later. */
    waits_for_first();
    gt7_makes(-1, 0);
    CHECK(!backup_delete(restore_id));
    mounts_fail = -1;
    CHECK(do_after_game() == 2 && is_file(OFFLINE, NULL, NULL) && career_start_restoring(user, id, sizeof(id)));
    mounts_fail = 0;
    CHECK(do_after_game() == -1 && !is_file(OFFLINE, NULL, NULL));

    phase = "waiting, played on";
    /* GT7 loads another career: the old backup does not come back when that save is gone one day. */
    waits_for_first();
    put_offline_save(&c);
    CHECK(!do_after_game() && career_start_restoring(user, id, sizeof(id)));
    CareerState loaded = {.step = CAREER_STEP_DONE, .user = user, .load = CAREER_LOADED, .online = 2, .saving = 1};
    career_start_look(7001, &loaded);
    CHECK(!career_start_restoring(user, id, sizeof(id)));
    unlink(OFFLINE);
    gt7_makes(-1, 0);
    CHECK(do_after_game() == -1 && image_hash(OFFLINE) != old_hash);
    /* The same without the check at the start, which tells nothing. Looking twice is not playing. */
    waits_for_first();
    put_offline_save(&c);
    CHECK(!do_after_game() && !do_after_game() && career_start_restoring(user, id, sizeof(id)));
    free(scanned());
    CHECK(career_can_go_on(UID));
    c.played += 5000;
    put_offline_save(&c);
    CHECK(!do_after_game() && !career_start_restoring(user, id, sizeof(id)));

    phase = "waiting, in place already";
    waits_for_first();
    gt7_makes(-1, 0);
    CHECK(!system("touch " CAREER_DIR "/" MARK "started-over-" UID));
    CHECK(!do_after_game() && image_hash(OFFLINE) == old_hash && !career_started_over(user, 0));
    CHECK(!career_start_restore(user, restore_id)); /* as after a power cut right behind the rename */
    CHECK(!do_after_game() && image_hash(OFFLINE) == old_hash && !career_start_restoring(user, id, sizeof(id)) && !count_kind(BACKUP_RESTORE));
    s = scanned();
    CHECK(strstr(s, "\"restoring\":\"\"") && strstr(s, "\"gone\":false"));
    free(s);
}

static void test_waiting_interrupted(void)
{
    phase = "waiting, interrupted";
    played_offline();
    CHECK(!do_go_back());
    find_gone();
    save_template();
    printf("restore without a save: %u interruptions\n", interrupted(do_restore, check_restoring, restore_again));
    phase = "GT7 made a save, interrupted";
    load_template();
    CHECK(!do_restore() && waits);
    gt7_makes(-1, 0);
    shell("cp " OFFLINE " build/saves-test/made");
    save_template();
    printf("backup into the save that GT7 made: %u interruptions\n", interrupted(do_after_game, check_restoring, restore_again));
}

static void test_go_back_worker(void)
{
    char body[80] = "id=", online[120];
    phase = "worker, go back";
    played_offline();
    CHECK(!career_start(running));
    free(wait_for("\"goBack\":\"kept\"", get_state));
    CHECK(post("go-back", "uid=x&source=kept") == 400 && post("go-back", "uid=" UID "&source=bu") == 400 && post("go-back", "uid=" UID) == 400);
    CHECK(post("go-back", "uid=" UID "&source=" UID "-" TITLE "-1") == 400);
    game = 1;
    CHECK(post("go-back", "uid=" UID "&source=kept") == 409);
    game = 0;
    CHECK(post("go-back", "uid=" UID "&source=kept") == 200);
    char *s = wait_for("\"state\":\"done\"", career_job);
    CHECK(strstr(s, "\"kind\":\"go-back\"") && strstr(s, "\"step\":4,\"steps\":4") && strstr(s, "\"replaced\":true") && strstr(notified, "Back to the online save"));
    free(s);
    s = wait_for("\"goBack\":\"done\"", get_state);
    CHECK(strstr(s, "\"found\":false") && strstr(s, "{\"name\":\"sdimg_sce_sdmemory\"") && strstr(s, "\"gone\":false"));
    free(s);
    find_gone();
    snprintf(online, sizeof(online), "uid=" UID "&source=%s", restore_id);
    CHECK(post("go-back", online) == 200); /* its online save holds no career */
    free(wait_for("holds no career", career_job));
    strcat(body, restore_id);
    CHECK(post("restore", body) == 200);
    s = wait_for("\"state\":\"done\"", career_job);
    CHECK(strstr(s, "\"backup\":\"\",\"waiting\":true") && strstr(notified, "Start GT7 now"));
    free(s);
    free(wait_for("\"restoring\":\"" UID, get_state));
    CHECK(post("cancel-restore", "uid=x") == 400 && post("let-go", "") == 400);
    while (post("cancel-restore", "uid=" UID) == 409) /* the saves are being read */
        usleep(10000);
    free(wait_for("\"restoring\":\"\"", get_state));
    CHECK(post("restore", body) == 200);
    free(wait_for("\"state\":\"done\"", career_job));
    free(wait_for("\"restoring\":\"" UID, get_state));
    game = 1;
    usleep(100000);
    gt7_makes(-1, 0);
    game = 0;
    s = wait_for("\"found\":true,\"usable\":true", get_state);
    CHECK(strstr(s, "\"restoring\":\"\"") && image_hash(OFFLINE) == old_hash);
    free(s);
    free(wait_for("\"error\":\"\"},\"foreground\"", get_state));
    game = 1;
    unlink(OFFLINE);
    free(wait_for("\"gone\":true", get_state));
    game = 0;
    usleep(100000);
    while (post("let-go", "uid=" UID) == 409)
        usleep(10000);
    free(wait_for("\"gone\":false", get_state));
    /* An empty save: GT7 cannot go on with it, so the wait cannot be ended by hand. */
    CHECK(post("restore", body) == 200);
    free(wait_for("\"state\":\"done\"", career_job));
    gt7_makes(-1, 0);
    free(wait_for("\"usable\":false", get_state));
    free(wait_for("\"scanned\":true", get_state));
    char *why = NULL;
    while (career_post_action("cancel-restore", "uid=" UID, &why) == 409 && !strstr(why, "Restore a backup"))
    {
        free(why);
        why = NULL;
        usleep(10000);
    }
    CHECK(strstr(why, "Restore a backup"));
    free(why);
    career_stop();
}

int main(void)
{
    career_game_running = running;
    shell("mkdir -p " DATA_DIR);
    CHECK(!title_next(DATA_DIR, TITLE));
    title_choose(DATA_DIR);
    CHECK(!strcmp(title_id(), TITLE) && !strcmp(title_mark(), MARK));
    test_records();
    test_move_and_back();
    test_undo_ends();
    test_shown();
    test_looks();
    test_emptied();
    test_changed_outside();
    test_automatic();
    test_incomplete();
    test_not_now();
    test_other_career();
    test_unreadable_list();
    test_interrupted();
    test_start_anyway();
    test_import_next();
    test_broken_off();
    test_too_new();
    test_newer_career();
    test_lost_styles();
    test_go_back();
    test_go_back_interrupted();
    test_gone();
    test_waiting();
    test_waiting_ends();
    test_waiting_interrupted();
    test_added();
    test_go_back_worker();
    test_second_payload();
    test_copy_later();
    test_forms();
    test_worker();
    others_untouched();
    shell("rm -rf build/saves-test " TEMPLATE);
    puts("saves: ok, " TITLE);
    return 0;
}
