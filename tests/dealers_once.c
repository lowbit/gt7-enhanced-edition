/* SPDX-License-Identifier: GPL-3.0-only
 * One start of GT7 for tests/test_dealers.py, as src/dealers.c sees it. Prints
 * what goes into the log, each on a line, "lost" when the player is told, and at
 * the end the line of the report.
 * refuse: the PS5 refuses to delete and to rename. off: without Offline Mode.
 * pieces: a write takes 64 KB at most. full: the disk is full after 100 KB.
 * unmounted: GT7's download0 is only a folder. again: GT7 is started again while
 * the list is being given to it. A number: that many seconds after the start. */
#include "dealers.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int refuses, pieces, full, unmounted, again;
static size_t room = 100000;
/* The report comes while a file is worked on: it waits for no file. */
static void report_now(void)
{
    char report[192];
    dealers_report(report, sizeof(report));
}
int __real_unlink(const char *path);
int __wrap_unlink(const char *path)
{
    report_now();
    return refuses ? (errno = EROFS, -1) : __real_unlink(path);
}
int __real_rename(const char *from, const char *to);
int __wrap_rename(const char *from, const char *to)
{
    report_now();
    return refuses ? (errno = EROFS, -1) : __real_rename(from, to);
}
ssize_t __real_write(int file, const void *data, size_t size);
ssize_t __wrap_write(int file, const void *data, size_t size)
{
    report_now();
    if (again)
    {
        again = 0;
        dealers_prepare(1);
    }
    if (pieces && size > 65536)
        size = 65536;
    if (full && size > room)
        size = room;
    if (full && !size)
        return errno = ENOSPC, -1;
    ssize_t n = __real_write(file, data, size);
    if (full && n > 0)
        room -= (size_t)n;
    return n;
}
int __real_stat(const char *path, struct stat *st);
int __wrap_stat(const char *path, struct stat *st)
{
    const char *name = strrchr(path, '/');
    int result = __real_stat(path, st);
    if (!result && !unmounted && name && !strcmp(name, DEALERS_COPY_FOLDER))
        st->st_dev++; /* a disk of its own */
    return result;
}
int main(int argc, char **argv)
{
    int offline = 1, seconds = 0, lost;
    char report[192];
    for (int i = 1; i < argc; i++)
    {
        refuses |= !strcmp(argv[i], "refuse");
        pieces |= !strcmp(argv[i], "pieces");
        full |= !strcmp(argv[i], "full");
        unmounted |= !strcmp(argv[i], "unmounted");
        again |= !strcmp(argv[i], "again");
        offline &= strcmp(argv[i], "off") != 0;
        seconds += atoi(argv[i]);
    }
    dealers_report(report, sizeof(report));
    if (strncmp(report, "not looked at yet, ", 19) || dealers_look(&lost) || lost)
        return 1;
    const char *said = dealers_prepare(offline);
    if (said)
        puts(said);
    for (int i = 0; i < seconds; i++)
    {
        said = dealers_look(&lost);
        if (said)
            printf("%d %s%s\n", i + 1, said, lost ? " lost" : "");
    }
    dealers_report(report, sizeof(report));
    puts(report);
    return 0;
}
