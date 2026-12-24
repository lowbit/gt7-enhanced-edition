/* SPDX-License-Identifier: GPL-3.0-only
 * Runs dealers_prepare once for tests/test_dealers.py and prints what it says.
 * With an argument the PS5 refuses to delete and to rename. */
#include "dealers.h"
#include <errno.h>
#include <stdio.h>

static int refuses;
int __real_unlink(const char *path);
int __wrap_unlink(const char *path) { return refuses ? (errno = EROFS, -1) : __real_unlink(path); }
int __real_rename(const char *from, const char *to);
int __wrap_rename(const char *from, const char *to) { return refuses ? (errno = EROFS, -1) : __real_rename(from, to); }
int main(int argc, char **argv)
{
    (void)argv;
    refuses = argc > 1;
    const char *said = dealers_prepare();
    puts(said ? said : "nothing");
    return 0;
}
