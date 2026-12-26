/* SPDX-License-Identifier: GPL-3.0-only */
#include "cleaner.h"

#include <ctype.h>
#include <dirent.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <ps5/kernel.h>

#include "career_files.h"
#include "mounts.h"
#include "notify.h"
#include "overlay.h"
#include "program.h"
#include "sha256.h"
#include "title.h"

#ifndef SYSTEM_ROOT
#define SYSTEM_ROOT "" /* tests have a folder of their own */
#endif
#ifndef CLEANER_POLL
#define CLEANER_POLL 500000u
#endif
/* ShadowMountPlus wants the folder of an image or folder game left alone for so
 * long before it uses it (stability_wait_seconds, its default). */
#ifndef CLEANER_SETTLE
#define CLEANER_SETTLE 11
#endif
#define RELEASE_POLLS 120
/* ms. GT7 opens the online save 8 to 9 seconds after its process begins. */
#ifndef CLEANER_APPEAR
#define CLEANER_APPEAR 10000
#define CLEANER_OPEN 5000
#endif
#define CLEANER_DIR DATA_DIR "/cleaner"
#define OLD_DIR CLEANER_DIR "/old"
#define NEW_DIR CLEANER_DIR "/new"
#define KEPT_FILES CLEANER_DIR "/kept"
#define RECORD CLEANER_DIR "/placed.txt"
#define HOME_ROOT "/data/homebrew"
#define BACKPORTS SYSTEM_ROOT HOME_ROOT "/backports"
#ifndef CHUNK
#define CHUNK (1u << 20)
#endif
#define PATH_SIZE 512

static const uint8_t mark_old[4] = {0x4f, 0x15, 0x3d, 0x1d}, mark_ps5[4] = {0x54, 0x14, 0xf5, 0xee};

typedef enum
{
    IDLE,
    COPYING, /* GT7 is started for it and closed again */
    READING,
    RESTORING,
    WAITING, /* for GT7 to be gone */
    PLACING,
    DONE,
    CLEAN, /* there was nothing to do */
    FAILED,
    UNDOING,
    UNDONE
} State;
static const char *const state_names[] = {"idle", "copying", "reading", "restoring", "waiting", "placing", "done", "clean", "failed", "undoing", "undone"};

typedef enum
{
    NOT_READ,
    IS_CLEAN,
    IS_OLD,
    IS_UNKNOWN,
    IS_MISSING
} Kind;
static const char *const kind_names[] = {"", "clean", "old", "unsupported", "missing"};
typedef struct
{
    Kind kind;
    uint32_t size;
    uint8_t sha256[32];
    const CleanInput *input;
    int other_mark; /* the input has the other mark than the file that was read */
} Found;

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static CleanerCalls calls;
static State state;
static int in_place; /* clean files of ours are in the folder */
static uint64_t done_bytes, all_bytes;
static char error[320], note_[160];
static Found found[CLEAN_FILES_MOST];
static pthread_t worker;
static int worker_created;

static int works(State s) { return s == COPYING || s == READING || s == RESTORING || s == WAITING || s == PLACING || s == UNDOING; }
static void set_state(State s)
{
    pthread_mutex_lock(&lock);
    state = s;
    pthread_mutex_unlock(&lock);
}
static int fail(const char *text)
{
    pthread_mutex_lock(&lock);
    snprintf(error, sizeof(error), "%s", text);
    state = FAILED;
    pthread_mutex_unlock(&lock);
    return -1;
}
static void progress(uint64_t bytes)
{
    pthread_mutex_lock(&lock);
    done_bytes += bytes;
    pthread_mutex_unlock(&lock);
}
static int join(char out[PATH_SIZE], const char *folder, const char *path)
{
    return snprintf(out, PATH_SIZE, "%s/%s", folder, path) >= PATH_SIZE ? -1 : 0;
}

/* Reading and restoring */

static int read_all(int fd, uint64_t at, uint8_t *data, size_t size)
{
    for (size_t got = 0; got < size;)
    {
        ssize_t n = pread(fd, data + got, size - got, (off_t)(at + got));
        if (n <= 0)
            return -1;
        got += (size_t)n;
    }
    return 0;
}
/* The four bytes at the start of a program file. Whoever makes a package writes
 * the PS5's over the older ones and leaves the rest as it is. 1 when they were changed. */
static int change_mark(uint8_t *start)
{
    if (!memcmp(start, mark_old, 4))
        memcpy(start, mark_ps5, 4);
    else if (!memcmp(start, mark_ps5, 4))
        memcpy(start, mark_old, 4);
    else
        return 0;
    return 1;
}
/* Its SHA-256 as it is and with the other mark. */
static int hash_marks(const char *path, uint8_t *buffer, uint8_t plain[32], uint8_t other[32], uint64_t *size)
{
    struct stat info;
    int fd = open(path, O_RDONLY), result = -1;
    if (fd < 0 || fstat(fd, &info) || !S_ISREG(info.st_mode))
        goto end;
    *size = (uint64_t)info.st_size;
    Sha256 a, b;
    sha256_start(&a);
    sha256_start(&b);
    for (uint64_t at = 0; at < *size; at += CHUNK)
    {
        size_t n = *size - at < CHUNK ? (size_t)(*size - at) : CHUNK;
        if (calls.stopping() || read_all(fd, at, buffer, n))
            goto end;
        sha256_add(&a, buffer, n);
        if (!at && n >= 4)
            change_mark(buffer);
        sha256_add(&b, buffer, n);
        progress(n);
    }
    sha256_end(&a, plain);
    sha256_end(&b, other);
    result = 0;
end:
    if (fd >= 0)
        close(fd);
    return result;
}
static void recognise(const CleanFile *file, uint64_t size, const uint8_t plain[32], const uint8_t other[32], Found *out)
{
    out->kind = IS_UNKNOWN;
    out->size = (uint32_t)size;
    memcpy(out->sha256, plain, 32);
    for (int marked = 0; marked < 2; marked++)
    {
        const uint8_t *sum = marked ? other : plain;
        if (size == file->size && !memcmp(sum, file->sha256, 32))
        {
            out->kind = IS_CLEAN;
            return;
        }
        for (unsigned i = 0; i < file->count; i++)
            if (size == file->inputs[i].size && !memcmp(sum, file->inputs[i].sha256, 32))
            {
                out->kind = IS_OLD;
                out->input = &file->inputs[i];
                out->other_mark = marked;
                return;
            }
    }
}
/* One piece of the clean file, from the old one and the corrections. */
static int make_piece(int in, const CleanInput *input, int other_mark, uint64_t at, uint8_t *piece, size_t size)
{
    uint64_t end = at + size, from = at > input->shift ? at - input->shift : 0, to = end > input->shift ? end - input->shift : 0;
    memset(piece, 0, size);
    if (to > input->size)
        to = input->size;
    if (to > from)
    {
        uint8_t *place = piece + (from + input->shift - at);
        if (read_all(in, from, place, (size_t)(to - from)))
            return -1;
        if (!from && to >= 4 && other_mark)
            change_mark(place);
    }
    for (unsigned i = 0; i < input->count; i++)
    {
        const CleanRecord *r = &input->records[i];
        uint64_t first = r->at > at ? r->at : at, last = (uint64_t)r->at + r->size < end ? (uint64_t)r->at + r->size : end;
        if (last > first)
            memcpy(piece + (first - at), input->data + r->from + (first - r->at), (size_t)(last - first));
    }
    return 0;
}
/* Is this file, byte for byte, the clean one? 1, 0 or -1: could not be read. */
static int is_ours(const char *path, const CleanFile *file, uint8_t *buffer)
{
    uint8_t plain[32], other[32];
    uint64_t size;
    if (hash_marks(path, buffer, plain, other, &size))
        return -1;
    return size == file->size && !memcmp(plain, file->sha256, 32);
}
static int make_folders(const char *folder, const char *path)
{
    char whole[PATH_SIZE];
    if (join(whole, folder, path))
        return -1;
    for (char *at = whole + strlen(folder); (at = strchr(at, '/')); *at++ = '/')
    {
        *at = 0;
        if (make_dir(whole))
            return -1;
        chmod(whole, 0777);
    }
    return 0;
}
static int restore(const char *game, const CleanFile *file, const Found *f, uint8_t *buffer)
{
    char from[PATH_SIZE], to[PATH_SIZE];
    uint8_t sum[32];
    Sha256 hash;
    if (join(from, game, file->path) || join(to, NEW_DIR, file->path) || make_folders(NEW_DIR, file->path))
        return -1;
    int in = open(from, O_RDONLY), out = open(to, O_WRONLY | O_CREAT | O_TRUNC, 0777), bad = in < 0 || out < 0;
    sha256_start(&hash);
    for (uint64_t at = 0; !bad && at < file->size; at += CHUNK)
    {
        size_t n = file->size - at < CHUNK ? (size_t)(file->size - at) : CHUNK;
        bad = calls.stopping() || make_piece(in, f->input, f->other_mark, at, buffer, n);
        if (bad)
            break;
        sha256_add(&hash, buffer, n);
        if (career_fault("write"))
            bad = 1;
        for (size_t put = 0; !bad && put < n;)
        {
            ssize_t w = write(out, buffer + put, n - put);
            bad = w <= 0;
            put += w > 0 ? (size_t)w : 0;
        }
        progress(n);
    }
    sha256_end(&hash, sum);
    if (in >= 0)
        close(in);
    if (out >= 0)
    {
        /* As ShadowMountPlus sets it: a library that cannot be executed stops the game. */
        bad |= fchmod(out, 0777) || career_fault("fsync") || fsync(out);
        bad |= close(out) != 0;
    }
    /* Read back, too. */
    return bad || memcmp(sum, file->sha256, 32) || is_ours(to, file, buffer) != 1 ? -1 : 0;
}

/* Where the files are and where they go */

/* The folder of the running game, with everything laid over it. */
static int game_folder(char out[PATH_SIZE])
{
    DIR *d = opendir(SYSTEM_ROOT "/mnt/sandbox");
    int result = -1;
    for (struct dirent *e; d && result && (e = readdir(d));)
    {
        size_t n = strlen(clean_files_title);
        const char *number = e->d_name + n + 1;
        char program[PATH_SIZE];
        if (strncmp(e->d_name, clean_files_title, n) || e->d_name[n] != '_' || !*number || number[strspn(number, "0123456789")])
            continue;
        if (snprintf(out, PATH_SIZE, SYSTEM_ROOT "/mnt/sandbox/%.32s/app0", e->d_name) < PATH_SIZE && !join(program, out, "eboot.bin") && is_file(program, NULL, NULL))
            result = 0;
    }
    if (d)
        closedir(d);
    return result;
}
/* The folder for GT7 in a backports folder, as ShadowMountPlus chooses it: the
 * exact name, else the first one that begins with the title ID. 1 when there is one. */
static int title_folder(const char *backports, char out[PATH_SIZE])
{
    if (join(out, backports, clean_files_title))
        return 0;
    if (is_dir(out))
        return 1;
    char best[256] = "";
    DIR *d = opendir(backports);
    for (struct dirent *e; d && (e = readdir(d));)
    {
        char path[PATH_SIZE];
        if (!strncmp(e->d_name, clean_files_title, strlen(clean_files_title)) && (!*best || strcmp(e->d_name, best) < 0) && !join(path, backports, e->d_name) && is_dir(path))
            snprintf(best, sizeof(best), "%s", e->d_name);
    }
    if (d)
        closedir(d);
    return *best && !join(out, backports, best);
}
/* A folder for GT7 that is not in /data/homebrew. Ours could hide it, or it ours. */
static int elsewhere(const char *root, int place, void *out)
{
    char backports[PATH_SIZE];
    (void)place;
    return strcmp(root, HOME_ROOT) && snprintf(backports, sizeof(backports), SYSTEM_ROOT "%s/backports", root) < (int)sizeof(backports) && title_folder(backports, out);
}
/* The version in ShadowMountPlus' log. Too old: before 1.7beta2 it lays nothing
 * over an installed package. Without a log nobody knows: it is tried. */
static int mounter_too_old(void)
{
    char line[512];
    int major = 0, minor = 0, read = 0, old = 0;
    FILE *f = fopen(SYSTEM_ROOT "/data/shadowmount/debug.log", "rb");
    for (int i = 0; f && i < 200 && !read && fgets(line, sizeof(line), f); i++)
    {
        const char *at = strstr(line, "ShadowMount+ v");
        if (!at || sscanf(at + 14, "%d.%d%n", &major, &minor, &read) != 2)
            continue;
        at += 14 + read;
        at += *at == '-';
        /* 1.17beta13b was a slip of the pen for 1.7, 1.15 is older than 1.5. */
        old = major == 1 && (minor < 7 || minor == 15 || (minor == 7 && (*at == 'a' || (!strncmp(at, "beta", 4) && atoi(at + 4) < 2))));
    }
    if (f)
        fclose(f);
    return old;
}
/* Is the folder still laid over the game? 1 also when that cannot be told. */
static int folder_in_use(const char *folder)
{
    struct statfs *list = NULL;
    int count = mount_list(&list), used = count < 0;
    for (int i = 0; i < count; i++)
    {
        const char *from = list[i].f_mntfromname;
        from += strncmp(from, "<above>:", 8) ? 0 : 8;
        used |= !strcmp(list[i].f_fstypename, "unionfs") && !strcmp(from, folder + sizeof(SYSTEM_ROOT) - 1);
    }
    if (count >= 0)
        free(list);
    return used;
}
static int same_drive(const char *a, const char *b)
{
    struct stat x, y;
    return !stat(a, &x) && !stat(b, &y) && x.st_dev == y.st_dev;
}

/* Putting in and taking out. The record is on the drive before the first file
 * moves, so that a power cut at any place can be undone. */

typedef struct
{
    int finished;
    char folder[PATH_SIZE];
    unsigned files;     /* bit n: clean_files[n] goes in */
    int made;           /* the folder itself is ours */
    unsigned made_subs; /* bit n: so is the folder clean_files[n] is in */
} Record;

static int write_record(const Record *r)
{
    char body[PATH_SIZE + 80];
    int n = snprintf(body, sizeof(body), "1 %s %x %d %x\n%s\n", r->finished ? "placed" : "placing", r->files, r->made, r->made_subs, r->folder);
    return n >= (int)sizeof(body) || write_file(RECORD ".tmp", body, (size_t)n) ? -1 : rename_synced(RECORD ".tmp", RECORD);
}
/* 1, 0 without one, -1 when it cannot be read. */
static int read_record(Record *r)
{
    char word[12], line[PATH_SIZE] = "";
    FILE *f = fopen(RECORD, "rb");
    if (!f)
        return is_file(RECORD, NULL, NULL) ? -1 : 0;
    memset(r, 0, sizeof(*r));
    int ok = fscanf(f, "1 %11s %x %d %x", word, &r->files, &r->made, &r->made_subs) == 4 && fgetc(f) == '\n' && fgets(line, sizeof(line), f) && strchr(line, '\n');
    fclose(f);
    line[strcspn(line, "\n")] = 0;
    memcpy(r->folder, line, sizeof(r->folder));
    r->finished = ok && !strcmp(word, "placed");
    return ok && !strncmp(r->folder, BACKPORTS "/", sizeof(BACKPORTS)) && !strncmp(r->folder + sizeof(BACKPORTS), clean_files_title, strlen(clean_files_title)) ? 1 : -1;
}
static int sub_folder(char out[PATH_SIZE], const char *folder, const char *path)
{
    const char *slash = strrchr(path, '/');
    return slash && snprintf(out, PATH_SIZE, "%s/%.*s", folder, (int)(slash - path), path) < PATH_SIZE;
}
/* Every file of ours goes, what was there before comes back. A file that somebody
 * has changed since stays. Can be repeated from any place. The number of those, or -1. */
static int take_out(const Record *r, uint8_t *buffer)
{
    int others = 0;
    for (unsigned i = clean_file_count; i--;)
    {
        char target[PATH_SIZE], kept[PATH_SIZE];
        if (!(r->files >> i & 1))
            continue;
        if (join(target, r->folder, clean_files[i].path) || join(kept, KEPT_FILES, clean_files[i].path))
            return -1;
        if (is_file(target, NULL, NULL))
        {
            int ours = is_ours(target, &clean_files[i], buffer);
            if (ours < 0 || (ours && (career_fault("take") || unlink(target))))
                return -1;
            others += !ours && (r->finished || is_file(kept, NULL, NULL));
        }
        if (is_file(kept, NULL, NULL) && !is_file(target, NULL, NULL) && (make_folders(r->folder, clean_files[i].path) || rename_synced(kept, target)))
            return -1;
    }
    char sub[PATH_SIZE];
    for (unsigned i = 0; i < clean_file_count; i++)
        if (r->made_subs >> i & 1 && sub_folder(sub, r->folder, clean_files[i].path))
            rmdir(sub); /* only when nothing else is in it */
    if (r->made)
        rmdir(r->folder);
    sync();
    if (career_fault("forget") || unlink(RECORD))
        return -1;
    remove_tree(NEW_DIR);
    if (!others)
        remove_tree(KEPT_FILES); /* only empty folders are left */
    pthread_mutex_lock(&lock);
    in_place = 0;
    pthread_mutex_unlock(&lock);
    return others;
}
static int put_in(Record *r, uint8_t *buffer)
{
    char target[PATH_SIZE], kept[PATH_SIZE], fresh[PATH_SIZE], sub[PATH_SIZE];
    r->made = !is_dir(r->folder);
    for (unsigned i = 0; i < clean_file_count; i++)
        if (r->files >> i & 1 && sub_folder(sub, r->folder, clean_files[i].path) && !is_dir(sub))
            r->made_subs |= 1u << i;
    if (write_record(r))
        return -1;
    int bad = make_dir(r->folder);
    chmod(r->folder, 0777);
    for (unsigned i = 0; !bad && i < clean_file_count; i++)
    {
        const char *path = clean_files[i].path;
        if (!(r->files >> i & 1))
            continue;
        bad = join(target, r->folder, path) || join(kept, KEPT_FILES, path) || join(fresh, NEW_DIR, path) || make_folders(r->folder, path) ||
              (is_file(target, NULL, NULL) && (make_dir(KEPT_FILES) || make_folders(KEPT_FILES, path) || rename_synced(target, kept))) || rename_synced(fresh, target);
    }
    sync();
    if (!bad)
    {
        r->finished = 1;
        if (!write_record(r))
            return 0;
        r->finished = 0;
    }
    return take_out(r, buffer) < 0 ? -2 : -1;
}

/* The jobs */

static int wait_for_close(const char *folder)
{
    for (int polls = 0;; usleep(CLEANER_POLL))
    {
        if (calls.stopping())
            return -1;
        if (calls.game_running())
            polls = 0;
        else if (!folder_in_use(folder))
            return 0;
        else if (++polls > RELEASE_POLLS)
            return 1;
    }
}
static const char stopped[] = "GT7 Enhanced Edition was stopped. Nothing was changed.";
/* GT7 is open for this only as long as it has to be: an old patch in its files
 * works by itself, and can empty the online save once GT7 opens it. The launch
 * engine closes it, when the copy is done or the time is over, and not this
 * thread: a read that hangs must not keep GT7 open. */
typedef enum { NOT_ASKED, ASKED, BEGUN, COPIED, OVER } Copy;
static Copy copy; /* with the lock held */
static int opened; /* GT7 was, by this cleaning */
static int copy_is(Copy now, Copy next)
{
    pthread_mutex_lock(&lock);
    int is = copy == now;
    if (is)
        copy = next;
    pthread_mutex_unlock(&lock);
    return is;
}
int cleaner_before_close(unsigned milliseconds)
{
    if (!copy_is(ASKED, BEGUN))
        return 0;
    for (unsigned waited = 0; copy_is(BEGUN, BEGUN); waited += 10)
    {
        if (waited >= milliseconds && copy_is(BEGUN, OVER))
            break;
        usleep(10000);
    }
    return 1;
}
static int copy_file(const char *from, const char *to, uint8_t *buffer)
{
    int in = open(from, O_RDONLY), out = open(to, O_WRONLY | O_CREAT | O_TRUNC, 0666), bad = in < 0 || out < 0 || career_fault("copy");
    for (ssize_t n = 1; !bad && n > 0;)
    {
        n = read(in, buffer, CHUNK);
        bad = n < 0 || !copy_is(BEGUN, BEGUN);
        for (ssize_t put = 0, w; !bad && put < n; put += w)
            bad = (w = write(out, buffer + put, (size_t)(n - put))) <= 0;
    }
    if (in >= 0)
        close(in);
    if (out >= 0)
        bad |= close(out) != 0;
    return bad ? -1 : 0;
}
/* What GT7 really gets, with everything laid over it. */
static int copy_files(uint8_t *buffer)
{
    char game[PATH_SIZE], from[PATH_SIZE], to[PATH_SIZE];
    int bad = game_folder(game);
    for (unsigned i = clean_file_count; !bad && i--;)
        if (join(from, game, clean_files[i].path) || join(to, OLD_DIR, clean_files[i].path))
            bad = -1;
        else if (is_file(from, NULL, NULL))
            bad = make_folders(OLD_DIR, clean_files[i].path) || copy_file(from, to, buffer);
    /* A file that is missing is missing in the game, not because GT7 was closed meanwhile. */
    return bad || join(from, game, "eboot.bin") || !is_file(from, NULL, NULL) ? -1 : 0;
}
/* 1: the files are copied and GT7 is on its way out. 0: this GT7 fits, there is nothing to clean. */
static int start_and_copy(uint8_t *buffer)
{
    char text[320];
    const char *why = calls.refused();
    if (why)
    {
        snprintf(text, sizeof(text), "%s Nothing was changed.", why);
        return fail(text);
    }
    remove_tree(OLD_DIR);
    if (make_dir(OLD_DIR))
        return fail("The game files could not be copied. Nothing was changed.");
    pthread_mutex_lock(&lock);
    copy = ASKED;
    pthread_mutex_unlock(&lock);
    calls.start_game();
    int result = -1, seen = 0, bad;
    for (unsigned waited = 0; result < 0 && waited < (seen ? CLEANER_OPEN : CLEANER_APPEAR); waited += 50)
    {
        if (!copy_is(ASKED, ASKED))
            result = 1;
        else if (calls.game_fits())
            result = 0;
        else if (calls.game_running() == !seen)
        {
            if (seen)
                break; /* gone again */
            seen = 1;
            waited = 0;
        }
        usleep(50000);
    }
    /* From here on no start is ours any more. */
    if (result < 1 && !copy_is(ASKED, NOT_ASKED))
        result = 1;
    opened = seen || result > 0;
    if (result == 0)
        return 0;
    if (result < 0)
    {
        /* Without a word from the launch engine nobody knows what is in it: it does not stay open. */
        if (calls.game_running())
            seen = calls.close_game() ? -1 : 1;
        return fail(seen < 0 ? "GT7 did not start as it should and could not be closed. Close it now to protect your online career. No file was changed."
                    : seen   ? "GT7 did not start as it should and was closed again. The report says why. No file was changed."
                             : "GT7 could not be started. No file was changed. Try again.");
    }
    bad = copy_files(buffer);
    if (copy_is(BEGUN, COPIED))
        return bad ? fail("The PS5 does not let the game files be read. Nothing was changed. Use a PC.") : 1;
    return fail("Reading the game files took too long, and GT7 must not stay open meanwhile. Nothing was changed. Use a PC.");
}
static int read_files(uint8_t *buffer, unsigned *old)
{
    char text[256];
    int unknown = -1;
    uint64_t total = 0, sizes[CLEAN_FILES_MOST] = {0};
    for (unsigned i = 0; i < clean_file_count; i++)
    {
        char path[PATH_SIZE];
        size_t size = 0;
        if (!join(path, OLD_DIR, clean_files[i].path) && is_file(path, NULL, &size))
            total += sizes[i] = size;
    }
    pthread_mutex_lock(&lock);
    all_bytes = total * 3; /* read, written, read back */
    state = READING;
    pthread_mutex_unlock(&lock);
    for (unsigned i = 0; i < clean_file_count; i++)
    {
        char path[PATH_SIZE];
        uint8_t plain[32], other[32];
        uint64_t size = 0;
        Found f = {.kind = IS_MISSING};
        if (join(path, OLD_DIR, clean_files[i].path))
            return fail(stopped);
        if (is_file(path, NULL, NULL))
        {
            if (hash_marks(path, buffer, plain, other, &size))
                return fail(calls.stopping() ? stopped : "The copied game files cannot be read. Nothing was changed. Try again.");
            recognise(&clean_files[i], size, plain, other, &f);
        }
        if (f.kind == IS_UNKNOWN || (f.kind == IS_MISSING && i == clean_file_count - 1))
            unknown = (int)i;
        *old |= f.kind == IS_OLD ? 1u << i : 0;
        pthread_mutex_lock(&lock);
        found[i] = f;
        all_bytes -= f.kind == IS_OLD ? 0 : sizes[i] * 2;
        pthread_mutex_unlock(&lock);
    }
    if (unknown < 0)
        return 0;
    char path[PATH_SIZE];
    ProgramResult program;
    if (unknown == (int)clean_file_count - 1 && !join(path, OLD_DIR, clean_files[unknown].path) && !program_compare(path, &program) && program.original)
        return fail("This is an original copy, there is nothing to clean. Nothing was changed. The report says why it does not fit.");
    snprintf(text, sizeof(text), "The cleaner does not know this copy of GT7 yet (%s), so nothing was changed. Please send the report, then the copy can be added.", clean_files[unknown].path);
    return fail(text);
}
static int clean_copy(uint8_t *buffer)
{
    char other[PATH_SIZE], again[PATH_SIZE], text[256];
    Record r = {.finished = 0}, before;
    unsigned old = 0;
    uint64_t need = 0;
    if (mounter_too_old())
        return fail("Your ShadowMountPlus is too old for this. Update it to 1.7, then try again. Nothing was changed.");
    int recorded = read_record(&before);
    if (recorded)
        return fail(recorded > 0 && is_dir(before.folder)
                        ? "Clean files are in the backports folder already. When GT7 does not get them, restart the PS5, load ShadowMountPlus first and start GT7 again."
                        : "The clean files from before are not in their place any more. Take them out here, then try again.");
    if (overlay_roots(~0u, elsewhere, other))
    {
        for (char *c = other; *c; c++)
            if (*c == '"' || *c == '\\' || iscntrl((unsigned char)*c))
                *c = '?';
        snprintf(text, sizeof(text), "There is another backports folder for GT7, and only one can work: %.110s. Move it away, then try again. Nothing was changed.", other + sizeof(SYSTEM_ROOT) - 1);
        return fail(text);
    }
    if (make_dir(SYSTEM_ROOT HOME_ROOT) || make_dir(BACKPORTS) || !same_drive(BACKPORTS, CLEANER_DIR))
        return fail("/data/homebrew/backports cannot be used on this PS5. Nothing was changed. Use a PC.");
    if (!title_folder(BACKPORTS, r.folder))
        join(r.folder, BACKPORTS, clean_files_title);
    for (unsigned i = 0; i < clean_file_count; i++)
        need += 2 * (uint64_t)clean_files[i].size; /* the old and the clean ones */
    remove_tree(NEW_DIR);
    if (!enough_space(CLEANER_DIR, need, text, sizeof(text)))
        return fail(text);
    /* Files that could not go back to their place in an earlier undo. */
    if (is_dir(KEPT_FILES))
    {
        snprintf(text, sizeof(text), KEPT_FILES "-%lld", (long long)time(NULL));
        if (rename(KEPT_FILES, text))
            return fail("The files kept from before could not be put aside. Nothing was changed.");
    }
    int started = start_and_copy(buffer);
    if (started < 0 || (started && read_files(buffer, &old)))
        return -1;
    if (!old)
    {
        set_state(CLEAN);
        if (started) /* closed for not fitting; one that fits stays open, and the launch engine has said so */
            notify("GT7 EE: The files of GT7 are clean already. Another payload may have changed the game. The GT7 EE page says what to do.");
        return 0;
    }
    set_state(RESTORING);
    int bad = make_dir(NEW_DIR);
    for (unsigned i = 0; !bad && i < clean_file_count; i++)
        if (old >> i & 1)
            bad = restore(OLD_DIR, &clean_files[i], &found[i], buffer);
    if (bad)
    {
        remove_tree(NEW_DIR);
        return fail(calls.stopping() ? stopped : "The clean files could not be made. Nothing was changed. Try again.");
    }
    r.files = old;
    set_state(WAITING);
    if (calls.game_running())
        notify("GT7 EE: The clean files are ready. Close GT7 now, then they go in.");
    int waited = wait_for_close(r.folder);
    if (!waited)
    {
        set_state(PLACING);
        if (!title_folder(BACKPORTS, again))
            join(again, BACKPORTS, clean_files_title);
        waited = strcmp(again, r.folder) != 0;
    }
    if (waited)
    {
        remove_tree(NEW_DIR);
        return fail(waited < 0 ? stopped : "The backports folder is still in use. Restart the PS5, then try again. Nothing was changed.");
    }
    int put = put_in(&r, buffer);
    if (put)
        return fail(put == -1 ? "The clean files could not be put in, so everything is as before. Try again."
                              : "The clean files are only partly in. Do not start GT7. Load GT7 Enhanced Edition again, it takes them out.");
    remove_tree(NEW_DIR);
    pthread_mutex_lock(&lock);
    in_place = 1;
    pthread_mutex_unlock(&lock);
    for (int i = 0; i < CLEANER_SETTLE && !calls.stopping(); i++)
        sleep(1);
    set_state(DONE);
    notify("GT7 EE: The clean files are in. Start GT7 again.");
    return 0;
}
static int clean(uint8_t *buffer)
{
    opened = 0;
    int result = clean_copy(buffer);
    if (result && opened && !calls.stopping())
        notify("GT7 EE: The files could not be cleaned. The GT7 EE page says why.");
    remove_tree(OLD_DIR);
    return result;
}
/* After a power cut (finished 0), or because the player wants them out. */
static int undo(uint8_t *buffer)
{
    Record r;
    int recorded = read_record(&r);
    if (recorded < 0)
        return fail("The note about the clean files, " RECORD ", cannot be read. Take the files out of the backports folder by hand and delete that note.");
    if (!recorded)
        return fail("There are no clean files to take out.");
    int waited = wait_for_close(r.folder);
    if (waited)
        return fail(waited < 0 ? stopped : "The backports folder is still in use. Restart the PS5, then try again. Nothing was changed.");
    int finished = r.finished, others = take_out(&r, buffer);
    if (others < 0)
        return fail("The clean files could not all be taken out. Do not start GT7 before you have tried again.");
    if (!finished)
        return fail("The cleaning was interrupted, so everything was put back as before. Start again.");
    pthread_mutex_lock(&lock);
    if (others)
        snprintf(note_, sizeof(note_), "%d %s changed since then and stayed.", others, others == 1 ? "file was" : "files were");
    state = UNDONE;
    pthread_mutex_unlock(&lock);
    return 0;
}
static void *run(void *job)
{
    uint8_t *buffer = malloc(CHUNK);
    if (!buffer)
        fail("Not enough memory. Nothing was changed.");
    else
        ((int (*)(uint8_t *))(uintptr_t)job)(buffer);
    free(buffer);
    return NULL;
}
static const char *begin(int (*job)(uint8_t *), State first)
{
    pthread_attr_t attr;
    pthread_mutex_lock(&lock);
    if (works(state))
    {
        pthread_mutex_unlock(&lock);
        return "The game files are being worked on already.";
    }
    state = first;
    pthread_mutex_unlock(&lock);
    if (worker_created)
        pthread_join(worker, NULL);
    pthread_mutex_lock(&lock);
    done_bytes = all_bytes = 0;
    *error = *note_ = 0;
    if (first == COPYING)
        memset(found, 0, sizeof(found));
    pthread_mutex_unlock(&lock);
    worker_created = !pthread_attr_init(&attr);
    if (worker_created)
    {
        pthread_attr_setstacksize(&attr, 1 << 20);
        worker_created = !pthread_create(&worker, &attr, run, (void *)(uintptr_t)job);
        pthread_attr_destroy(&attr);
    }
    if (worker_created)
        return NULL;
    fail("The work could not be started. Nothing was changed.");
    return "The work could not be started. Nothing was changed.";
}

void cleaner_begin(const CleanerCalls *with)
{
    Record r;
    calls = *with;
    make_dir(CLEANER_DIR);
    remove_tree(OLD_DIR);
    int recorded = read_record(&r);
    if (!recorded)
        remove_tree(NEW_DIR);
    in_place = recorded != 0;
    state = IDLE;
    if (recorded > 0 && !r.finished)
        begin(undo, UNDOING);
}
void cleaner_end(void)
{
    if (worker_created)
        pthread_join(worker, NULL);
    worker_created = 0;
}
/* Why this PS5 or this copy of GT7 is not for the button, NULL when it is. */
static const char *blocked(void)
{
    if (overlay_any_counts())
        return "Below firmware 13.00, and on one that GT7 EE does not know, GT7 must not have its eboot.bin in a backports folder: a PS5 switched itself off with it. Clean the files on a PC and put them into the game itself.";
    if (kernel_get_fw_version() >> 16 >= 0x1400) /* goes once GT7 has been seen there with a file in that folder */
        return "On firmware 14 nobody has tried this yet. Clean the files on a PC and put them into the game itself.";
    if (strcmp(title_id(), clean_files_title))
        return "The clean files are known for PPSA01317 only. Nobody has shown yet that they fit PPSA01316. Please send a report.";
    return NULL;
}
const char *cleaner_start(void)
{
    const char *why = blocked();
    if (why)
        return why;
    if (calls.game_running())
        return "Close GT7 first. It is started for a moment and closed again by itself.";
    if (calls.mounter_running() != 1)
        return "ShadowMountPlus is not running. The clean files need it: load it, or clean the files on a PC.";
    return begin(clean, COPYING);
}
const char *cleaner_undo(void)
{
    if (calls.game_running())
        return "GT7 is running. Close it first.";
    return begin(undo, UNDOING);
}
int cleaner_works(void)
{
    pthread_mutex_lock(&lock);
    int busy = works(state);
    pthread_mutex_unlock(&lock);
    return busy;
}
int cleaner_done(void)
{
    pthread_mutex_lock(&lock);
    int done = state == DONE;
    pthread_mutex_unlock(&lock);
    return done;
}
void cleaner_game_runs(void)
{
    pthread_mutex_lock(&lock);
    if (state == DONE || state == UNDONE)
        state = IDLE;
    pthread_mutex_unlock(&lock);
}
int cleaner_json(char *out, size_t size)
{
    int mounter = calls.mounter_running();
    const char *why = blocked();
    pthread_mutex_lock(&lock);
    unsigned percent = state == DONE || state == WAITING || state == PLACING ? 100 : all_bytes ? (unsigned)(done_bytes * 100 / all_bytes) : 0;
    int n = snprintf(out, size, "{\"state\":\"%s\",\"percent\":%u,\"shadowmount\":%d,\"inPlace\":%s,\"blocked\":\"%s\",\"error\":\"%s\",\"note\":\"%s\",\"files\":[", state_names[state],
                     percent > 100 ? 100 : percent, mounter, in_place ? "true" : "false", why ? why : "", error, note_);
    for (unsigned i = 0, listed = 0; i < clean_file_count && n > 0 && (size_t)n < size; i++)
    {
        char sum[65] = "";
        if (found[i].kind == NOT_READ)
            continue;
        for (unsigned b = 0; b < 32; b++)
            snprintf(sum + 2 * b, 3, "%02x", found[i].sha256[b]);
        n += snprintf(out + n, size - (size_t)n, "%s{\"path\":\"%s\",\"kind\":\"%s\",\"size\":%u,\"sha256\":\"%s\"}", listed++ ? "," : "", clean_files[i].path, kind_names[found[i].kind],
                      found[i].size, sum);
    }
    pthread_mutex_unlock(&lock);
    if (n > 0 && (size_t)n < size)
        n += snprintf(out + n, size - (size_t)n, "]}");
    return n > 0 && (size_t)n < size ? n : -1;
}
