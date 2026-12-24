/* SPDX-License-Identifier: GPL-3.0-only */
#include "dealers.h"
#include "config.h"
#include "paths.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

typedef struct
{
    size_t size;
    uint64_t checksum;
} List;
/* The one in patches/offline_mode.S; tests/test_dealers.py checks it. */
static const List present = {183983, 0x41d878d605a7002dull};
/* Lists that Offline Mode wrote earlier, all of them with other prices. */
static const List earlier[] = {
    {183925, 0xd34f7ac8d82c100dull}, /* GT7Patcher, every version */
};
#define LARGEST (4u << 20) /* a file beyond this is not looked at: no start waits for it */

/* Cut off, empty or full of zeros: no whole {...}. */
static int is_broken(const char *text, size_t size)
{
    unsigned depth = 0;
    int in_string = 0;
    for (size_t i = 0; i < size; i++)
    {
        char c = text[i];
        if (in_string)
        {
            if (c == '\\')
                i++;
            else if (c == '"')
                in_string = 0;
        }
        else if (c == '"')
            in_string = 1;
        else if (c == '{' || c == '[')
            depth++;
        else if (c == '}' || c == ']')
        {
            if (!depth)
                return 1;
            if (!--depth)
                return 0; /* what stands behind the end is up to GT7 */
        }
    }
    return 1;
}
static int is_list(const char *text, size_t size, const List *list)
{
    return size == list->size && site_checksum((const unsigned char *)text, size) == list->checksum;
}
/* The whole file, malloc'd, or NULL with errno. */
static char *read_list(const char *path, size_t *size)
{
    int file = open(path, O_RDONLY);
    if (file < 0)
        return NULL;
    struct stat st;
    char *text = !fstat(file, &st) && S_ISREG(st.st_mode) && st.st_size <= LARGEST ? malloc((size_t)st.st_size + 1) : NULL;
    ssize_t n = 1;
    *size = 0;
    while (text && *size < (size_t)st.st_size && (n = read(file, text + *size, (size_t)st.st_size - *size)) > 0)
        *size += (size_t)n;
    close(file);
    if (n <= 0)
    {
        free(text);
        text = NULL;
    }
    if (!text)
        errno = EIO;
    return text;
}

/* What is known of the last start. */
enum { NOT_STARTED, OFF, LOOKING, REACHED, MEMORY, GIVEN, NOT_GIVEN, NOT_KNOWN };
enum { USUAL, OF_PLAYER, UNREADABLE };
/* Only for these, never while a file is read or written: a start of GT7 and the report wait for it. */
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static int state, whose;
static unsigned looks, starts;
static void begin(int new_state, int new_whose)
{
    pthread_mutex_lock(&lock);
    state = new_state;
    whose = new_whose;
    looks = 0;
    starts++;
    pthread_mutex_unlock(&lock);
}
void dealers_forget(void) { begin(NOT_STARTED, USUAL); }

static const char *prepare(int *its)
{
    size_t size;
    char *text = read_list(DEALERS_FILE, &size);
    if (!text)
    {
        *its = errno == ENOENT ? USUAL : UNREADABLE;
        return *its == USUAL ? NULL : "Dealers: the list cannot be read";
    }
    int old = 0, broken = is_broken(text, size);
    for (size_t i = 0; i < sizeof(earlier) / sizeof(earlier[0]); i++)
        old |= is_list(text, size, &earlier[i]);
    *its = old || broken || is_list(text, size, &present) ? USUAL : OF_PLAYER;
    free(text);
    if (old)
        return unlink(DEALERS_FILE) ? "Dealers: the list with the old prices cannot be deleted" : "Dealers: list with the old prices deleted, GT7 has the new one";
    if (broken)
        return rename(DEALERS_FILE, DEALERS_FILE ".invalid") ? "Dealers: the broken list cannot be moved" : "Dealers: broken list moved to .invalid, GT7 has its own";
    return NULL;
}
const char *dealers_prepare(int offline_mode)
{
    int its = USUAL;
    const char *done = offline_mode ? prepare(&its) : NULL;
    begin(offline_mode ? LOOKING : OFF, its);
    return done;
}

/* The running GT7's own root folder, <SANDBOX>/PPSA01317_000. */
static int find_root(char *out, size_t size)
{
    static const char title[] = "PPSA01317";
    DIR *all = opendir(DEALERS_SANDBOX);
    int best = -1, number, end;
    for (struct dirent *one; all && (one = readdir(all));)
    {
        size_t n = strlen(title);
        if (strncmp(one->d_name, title, n) || sscanf(one->d_name + n, "_%d%n", &number, &end) != 1 || one->d_name[n + (size_t)end] || number <= best)
            continue;
        best = number;
        snprintf(out, size, DEALERS_SANDBOX "/%.32s", one->d_name);
    }
    if (all)
        closedir(all);
    return best < 0 ? -1 : 0;
}
/* The whole file, or the one before it stays. */
static int write_list(const char *path, const char *text, size_t size)
{
    char new_file[264];
    size_t done = 0;
    ssize_t n = 1;
    snprintf(new_file, sizeof(new_file), "%s.new", path);
    int file = open(new_file, O_WRONLY | O_CREAT | O_TRUNC, 0666);
    if (file < 0)
        return -1;
    while (done < size && (n = write(file, text + done, size - done)) > 0)
        done += (size_t)n;
    int whole = done == size && !fchmod(file, 0666) && !fsync(file);
    if (!close(file) && whole && !rename(new_file, path))
        return 0;
    unlink(new_file);
    return -1;
}
/* The player's list for a GT7 that cannot read it itself. When that fails, an
 * older copy goes as well: GT7 then has the usual list, as the player is told. */
static int give(const char *root, const char *path)
{
    char folder[160];
    struct stat inside, outside;
    size_t size, there_size = 0;
    /* Until its own disk is mounted there, GT7 does not see what is written into this folder. */
    snprintf(folder, sizeof(folder), "%s" DEALERS_COPY_FOLDER, root);
    if (stat(folder, &inside) || stat(root, &outside) || inside.st_dev == outside.st_dev)
        return -1;
    char *text = read_list(DEALERS_FILE, &size), *there = text ? read_list(path, &there_size) : NULL;
    int given = (there && there_size == size && !memcmp(there, text, size)) || (text && !write_list(path, text, size));
    free(there);
    free(text);
    if (!given)
        unlink(path);
    return given ? 0 : -1;
}
/* ShadowMountPlus puts /data into GT7's folder just before GT7 begins. GT7 asks
 * for the list when it has loaded the career, about 18 s after its start, and at
 * every visit to a dealer. What gets there later counts from the next visit. */
#define WAIT_FOR_DATA 5
#define GIVE_UP 20
const char *dealers_look(int *lost)
{
    static const char *const said[] = {
        [REACHED] = "Dealers: GT7 reaches /data",
        [MEMORY] = "Dealers: GT7 has no /data, its list comes from memory",
        [GIVEN] = "Dealers: GT7 has no /data, the list of the player was given to it",
        [NOT_GIVEN] = "Dealers: GT7 has no /data, and the list of the player could not be given to it",
        [NOT_KNOWN] = "Dealers: the folder of the running GT7 was not found",
    };
    char root[128], path[256];
    struct stat st;
    pthread_mutex_lock(&lock);
    int looking = state == LOOKING, usual = whose == USUAL;
    unsigned start = starts, look = looking ? ++looks : 0;
    pthread_mutex_unlock(&lock);
    *lost = 0;
    if (!looking)
        return NULL;
    int last = look >= GIVE_UP, now = LOOKING;
    if (find_root(root, sizeof(root)))
        now = last ? NOT_KNOWN : LOOKING;
    else
    {
        snprintf(path, sizeof(path), "%s/" DATA_DIR, root);
        int reached = !stat(path, &st) && S_ISDIR(st.st_mode);
        snprintf(path, sizeof(path), "%s" DEALERS_COPY, root);
        if (reached || (look >= WAIT_FOR_DATA && usual))
        {
            unlink(path); /* one that was given earlier */
            now = reached ? REACHED : MEMORY;
        }
        else if (look >= WAIT_FOR_DATA)
            now = !give(root, path) ? GIVEN : last ? NOT_GIVEN : LOOKING;
    }
    pthread_mutex_lock(&lock);
    if (start == starts)
        state = now;
    else
        now = LOOKING; /* GT7 was started again meanwhile */
    pthread_mutex_unlock(&lock);
    *lost = now == NOT_GIVEN;
    return said[now];
}

/* What stands there now: after GT7 asked for the list it shows if GT7 could write it. */
static void file_report(char *out, size_t size)
{
    char folder[] = DEALERS_FILE;
    struct stat st;
    if (!stat(DEALERS_FILE, &st) && S_ISREG(st.st_mode))
    {
        snprintf(out, size, "file %lld bytes", (long long)st.st_size);
        return;
    }
    *strrchr(folder, '/') = 0;
    snprintf(out, size, "%s", stat(folder, &st) ? "no folder" : "no file");
}
void dealers_report(char *out, size_t size)
{
    static const char *const text[] = {
        [NOT_STARTED] = "not looked at yet", [OFF] = "Offline Mode was off at the last start",
        [LOOKING] = "not known yet if GT7 reaches /data", [REACHED] = "GT7 reaches /data",
        [MEMORY] = "GT7 has no /data, from memory", [GIVEN] = "GT7 has no /data, given to it",
        [NOT_GIVEN] = "GT7 has no /data, could not be given to it, so it has the usual one", [NOT_KNOWN] = "not known if GT7 reaches /data"};
    static const char *const list[] = {[USUAL] = "usual list, ", [OF_PLAYER] = "list changed by the player, ", [UNREADABLE] = "list that the payload cannot read, "};
    char file[48];
    file_report(file, sizeof(file));
    pthread_mutex_lock(&lock);
    snprintf(out, size, "%s%s, %s", state < LOOKING ? "" : list[whose], text[state], file);
    pthread_mutex_unlock(&lock);
}
