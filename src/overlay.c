/* SPDX-License-Identifier: GPL-3.0-only */
#include "overlay.h"

#include <dirent.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#include <ps5/kernel.h>

#include "engine.h"
#include "mounts.h"
#include "program.h"

#ifndef SYSTEM_ROOT
#define SYSTEM_ROOT "" /* tests have a folder of their own */
#endif
#define USB_DRIVES 8
#define EXTENDED USB_DRIVES /* extended storage, a USB drive as well */
#define ALL_DRIVES ((1u << (EXTENDED + 1)) - 1)
/* ms. The launch hook in ShellCore waits 10 s, and the patches still have to go in. */
#define LAUNCH_WAIT 5000
#ifndef START_WAIT
#define PAGE_WAIT 10000
#define START_WAIT 30000
#endif
#define KNOWN_WAIT 1000

enum
{
    INTERNAL,
    SECOND,
    USB,
    OWN,
    MOUNTED
};
#define PLACE(name) {name, OVERLAY_ANY(name), OVERLAY_CHANGED(name)}
static const struct
{
    const char *name, *any, *changed;
} places[] = {PLACE("internal drive"), PLACE("second drive"), PLACE("USB drive"), PLACE("own folder"), PLACE("over the game")};
_Static_assert(sizeof(OVERLAY_ANY("internal drive")) <= PATCH_FAILURE_SIZE && sizeof(OVERLAY_CHANGED("internal drive")) <= PATCH_FAILURE_SIZE &&
                   sizeof(OVERLAY_SLOW) <= PATCH_FAILURE_SIZE,
               "a reason that fits");

typedef struct
{
    char path[512]; /* "" when there is none */
    int place;
    struct stat file;
    int changed, readable;
    ProgramResult program;
    const char *reason; /* NULL when it is in nobody's way */
} Found;
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static Found last;
static Found read_before[4]; /* the files read last, the next one goes to read_next */
static unsigned read_next;
static unsigned usb_seen; /* bit n: usb_drive() n was looked at */
static int looked;
static unsigned wanted, answered, given_up; /* looks: asked for, made, and the last one that a caller did not wait for any longer */

int overlay_any_counts(void) { return !gt7_firmware_known() || kernel_get_fw_version() >> 16 < OVERLAY_FIRMWARE; }
static int is_folder(const char *path)
{
    struct stat info;
    return !stat(path, &info) && S_ISDIR(info.st_mode);
}
static int same_file(const struct stat *a, const struct stat *b)
{
    return a->st_dev == b->st_dev && a->st_ino == b->st_ino && a->st_size == b->st_size &&
           !memcmp(&a->st_mtim, &b->st_mtim, sizeof(a->st_mtim)) && !memcmp(&a->st_ctim, &b->st_ctim, sizeof(a->st_ctim));
}
/* Is the file still the one that was read? Asks the drive: never with the lock held. */
static int is_same(const Found *f)
{
    struct stat now;
    return *f->path && !stat(f->path, &now) && same_file(&now, &f->file);
}
/* Is there an eboot.bin in the folder that keeps the patches out? Any other goes into out, too, when nothing is there yet. */
static int look_folder(const char *folder, int place, Found *out)
{
    Found f = {.path = ""};
    if (snprintf(f.path, sizeof(f.path), "%s/eboot.bin", folder) >= (int)sizeof(f.path) || stat(f.path, &f.file) || S_ISDIR(f.file.st_mode))
        return 0;
    int known = 0;
    pthread_mutex_lock(&lock);
    for (unsigned i = 0; !known && i < sizeof(read_before) / sizeof(read_before[0]); i++)
        if (!strcmp(read_before[i].path, f.path) && same_file(&read_before[i].file, &f.file))
        {
            f = read_before[i];
            known = 1;
        }
    pthread_mutex_unlock(&lock);
    if (!known)
    {
        f.readable = !program_compare(f.path, &f.program);
        f.changed = !f.readable || (f.program.differ && !f.program.original);
        pthread_mutex_lock(&lock);
        read_before[read_next++ % (sizeof(read_before) / sizeof(read_before[0]))] = f;
        pthread_mutex_unlock(&lock);
    }
    f.place = place;
    f.reason = overlay_any_counts() ? places[place].any : f.changed ? places[place].changed : NULL;
    if (f.reason || !*out->path)
        *out = f;
    return f.reason != NULL;
}
typedef struct
{
    const char *id;
    Found *out;
} Look;
static int look_root(const char *root, int place, void *to)
{
    const char *id = ((Look *)to)->id;
    Found *out = ((Look *)to)->out;
    char path[512];
    if (snprintf(path, sizeof(path), SYSTEM_ROOT "%s/backports/%s", root, id) >= (int)sizeof(path))
        return 0;
    if (look_folder(path, place, out))
        return 1;
    /* Kraken Mount also takes a folder whose name only begins with the title ID. */
    if (!is_folder(SYSTEM_ROOT "/data/krakenmount"))
        return 0;
    char *name = strrchr(path, '/');
    *name = 0;
    DIR *d = opendir(path);
    int found = 0;
    for (struct dirent *e; d && !found && (e = readdir(d));)
        if (!strncmp(e->d_name, id, strlen(id)) && snprintf(name, sizeof(path) - (size_t)(name - path), "/%s", e->d_name) < (int)(sizeof(path) - (size_t)(name - path)))
            found = look_folder(path, place, out);
    if (d)
        closedir(d);
    return found;
}
/* 0 to 7 for /mnt/usb0 to 7, EXTENDED for /mnt/ext0, also with a folder behind it; else -1. */
static int usb_drive(const char *path)
{
    if (!strncmp(path, "/mnt/ext0", 9) && (!path[9] || path[9] == '/'))
        return EXTENDED;
    return !strncmp(path, "/mnt/usb", 8) && path[8] >= '0' && path[8] < '0' + USB_DRIVES && (!path[9] || path[9] == '/') ? path[8] - '0' : -1;
}
/* The folders the player has set: scanpath= or path= of config.ini, scanpath = ["..."] of config.toml. */
static int config_roots(const char *file, unsigned usb, int (*look)(const char *root, int place, void *to), void *to)
{
    char line[1024];
    FILE *f = fopen(file, "rb");
    int found = 0;
    while (f && !found && fgets(line, sizeof(line), f))
    {
        char *key = line + strspn(line, " \t"), *at = strchr(key, '=');
        size_t length = strcspn(key, " \t=");
        if (!at || !((length == 8 && !strncasecmp(key, "scanpath", 8)) || (length == 4 && !strncasecmp(key, "path", 4))))
            continue;
        for (at++; !found && *(at += strspn(at, " \t\r\n[],"));)
        {
            char quote = *at == '"' || *at == '\'' ? *at++ : 0, *end = at + (quote ? strcspn(at, (char[]){quote, 0}) : strcspn(at, "\r\n#;"));
            int more = *end != 0;
            *end = 0;
            for (char *last_one = end; last_one > at && strchr(" \t/", last_one[-1]);)
                *--last_one = 0;
            int drive = usb_drive(at);
            if (*at == '/' && (drive < 0 || usb >> drive & 1))
                found = look(at, OWN, to);
            at = end + more;
        }
    }
    if (f)
        fclose(f);
    return found;
}
/* What lies over a game in a folder or an image. For an installed package the payloads redirect single files, which no list shows. */
static int look_mounted(const struct statfs *list, int count, const char *id, Found *out)
{
    char app[48], sandbox[48];
    snprintf(app, sizeof(app), "/system_ex/app/%s", id);
    snprintf(sandbox, sizeof(sandbox), "/mnt/sandbox/%s_", id);
    for (int i = 0; i < count; i++)
    {
        const char *on = list[i].f_mntonname, *from = list[i].f_mntfromname, *tail = strstr(on, "/app0");
        if (strcmp(list[i].f_fstypename, "unionfs") || (strcmp(on, app) && !(tail && !tail[5] && !strncmp(on, sandbox, strlen(sandbox)))))
            continue;
        char path[512];
        if (snprintf(path, sizeof(path), SYSTEM_ROOT "%s", !strncmp(from, "<above>:", 8) ? from + 8 : from) < (int)sizeof(path) &&
            look_folder(path, MOUNTED, out))
            return 1;
    }
    return 0;
}

int overlay_roots(unsigned usb, int (*look)(const char *root, int place, void *to), void *to)
{
    static const struct
    {
        const char *root;
        int place;
    } fixed[] = {
        {"/data/homebrew", INTERNAL}, {"/data/etaHEN/games", INTERNAL},
        {"/mnt/ext0/homebrew", SECOND}, {"/mnt/ext0/etaHEN/games", SECOND}, {"/mnt/ext0", SECOND},
        {"/mnt/ext1/homebrew", SECOND}, {"/mnt/ext1/etaHEN/games", SECOND}, {"/mnt/ext1", SECOND}};
    static const char *const on_usb[] = {"/homebrew", "/etaHEN/games", ""};
    for (size_t i = 0; i < sizeof(fixed) / sizeof(fixed[0]); i++)
        if ((usb_drive(fixed[i].root) < 0 || usb >> EXTENDED & 1) && look(fixed[i].root, fixed[i].place, to))
            return 1;
    for (unsigned i = 0; i < USB_DRIVES * 3; i++)
    {
        char root[32];
        snprintf(root, sizeof(root), "/mnt/usb%u%s", i / 3, on_usb[i % 3]);
        if (usb >> i / 3 & 1 && look(root, USB, to))
            return 1;
    }
    return config_roots(SYSTEM_ROOT "/data/shadowmount/config.ini", usb, look, to) || config_roots(SYSTEM_ROOT "/data/krakenmount/config.toml", usb, look, to);
}
static void look_now(const char *id, int everywhere)
{
    Found found = {.path = ""}, before;
    struct statfs *list = NULL;
    unsigned plugged = 0, usb, seen;
    int count = mount_list(&list), done;
    for (int i = 0; i < count; i++)
    {
        int drive = usb_drive(list[i].f_mntonname);
        plugged |= drive >= 0 ? 1u << drive : 0;
    }
    pthread_mutex_lock(&lock);
    before = last;
    seen = usb_seen;
    pthread_mutex_unlock(&lock);
    usb = everywhere || overlay_any_counts() ? ALL_DRIVES : plugged & ~seen;
    Look to = {id, &found};
    done = look_mounted(list, count, id, &found) || overlay_roots(usb, look_root, &to);
    /* On a USB drive this look went past. */
    if (!done && !everywhere && (before.reason || !*found.path) && is_same(&before))
    {
        found = before;
        done = found.reason != NULL;
    }
    if (count >= 0)
        free(list);
    pthread_mutex_lock(&lock);
    last = found;
    looked = 1;
    /* What it did not get to is still new. */
    usb_seen = (usb_seen | (done ? 0 : usb)) & plugged;
    pthread_mutex_unlock(&lock);
}

/* A read from a drive that does not answer cannot be called off, not even by
 * ending its thread. So one thread makes every look, and who asks waits only so
 * long. When the drive answers after all, the thread goes on with what was asked
 * last; while it hangs, everybody hears that. */
enum
{
    IF_GONE = 1, /* everywhere, when the file found last is not there any more */
    PLUGGED,
    EVERYWHERE
};
static const char *asked_id;
static int asked_how;
static pthread_cond_t asked = PTHREAD_COND_INITIALIZER;
static void *look_thread(void *unused)
{
    pthread_mutex_lock(&lock);
    for (;;)
    {
        while (wanted == answered)
            pthread_cond_wait(&asked, &lock);
        const char *id = asked_id;
        int how = asked_how;
        unsigned number = wanted;
        Found before = last;
        asked_how = 0;
        pthread_mutex_unlock(&lock);
        if (how != IF_GONE || !is_same(&before))
            look_now(id, how != PLUGGED);
        pthread_mutex_lock(&lock);
        answered = number;
    }
    return unused;
}
/* Both with the lock held */
static int is_answered(unsigned number) { return (int)(answered - number) >= 0; }
static int start_thread(void)
{
    static int runs;
    pthread_t thread;
    if (!runs && !pthread_create(&thread, NULL, look_thread, NULL))
        runs = !pthread_detach(thread);
    return runs;
}
/* 0, or -1 when there is no answer in that time. */
static int ask(const char *id, int how, unsigned milliseconds)
{
    pthread_mutex_lock(&lock);
    unsigned number = ++wanted, step;
    int done = 0;
    asked_id = id;
    asked_how = how > asked_how ? how : asked_how;
    if (!start_thread())
        milliseconds = 0;
    pthread_cond_signal(&asked);
    /* Sleeps are counted instead of the clock: it jumps after rest mode. */
    for (unsigned waited = 0; !(done = is_answered(number)) && waited < milliseconds; waited += step)
    {
        step = waited < 50 ? 1 : 10;
        pthread_mutex_unlock(&lock);
        usleep(step * 1000);
        pthread_mutex_lock(&lock);
    }
    if (!done && how != IF_GONE)
        given_up = number;
    pthread_mutex_unlock(&lock);
    return done ? 0 : -1;
}

const char *overlay_look(const char *id, int who)
{
    static const unsigned waits[] = {[OVERLAY_LAUNCH] = LAUNCH_WAIT, [OVERLAY_PAGE] = PAGE_WAIT, [OVERLAY_START] = START_WAIT};
    if (ask(id, who == OVERLAY_LAUNCH ? PLUGGED : EVERYWHERE, waits[who]))
        return OVERLAY_SLOW;
    pthread_mutex_lock(&lock);
    const char *reason = last.reason;
    pthread_mutex_unlock(&lock);
    return reason;
}

const char *overlay_known(const char *id)
{
    for (int again = 0;; again = 1)
    {
        pthread_mutex_lock(&lock);
        const char *reason = is_answered(given_up) ? last.reason : OVERLAY_SLOW;
        int busy = wanted != answered;
        pthread_mutex_unlock(&lock);
        if (again || busy || !reason || ask(id, IF_GONE, KNOWN_WAIT))
            return reason;
    }
}

void overlay_report(char *out, size_t size)
{
    pthread_mutex_lock(&lock);
    if (!is_answered(given_up))
        snprintf(out, size, "not known, a drive does not answer");
    else if (!looked)
        snprintf(out, size, "not looked for yet");
    else if (!*last.path)
        snprintf(out, size, "none");
    else if (!last.changed)
        snprintf(out, size, "%s, %s", last.program.original ? "original copy" : "clean", places[last.place].name);
    else if (!last.readable)
        snprintf(out, size, "another program, %s", places[last.place].name);
    else
        snprintf(out, size, "changed, %s, %u of %u blocks, first %#lx", places[last.place].name, last.program.differ, last.program.blocks, (unsigned long)last.program.first);
    pthread_mutex_unlock(&lock);
}
