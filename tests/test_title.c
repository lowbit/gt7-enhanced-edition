/* SPDX-License-Identifier: GPL-3.0-only
 * Which copy of GT7 the payload works with: the installed one, the last one started when there are two, and the
 * usual one when nothing is known. */
#include "title.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define ROOT "build/title-test/data"
static void shell(const char *command) { assert(!system(command)); }
static const char *now(void)
{
    title_choose(ROOT);
    return title_id();
}
static void put(const char *text)
{
    FILE *f = fopen(ROOT "/title.txt", "wb");
    assert(f && fputs(text, f) >= 0 && !fclose(f));
}

int main(void)
{
    shell("rm -rf build/title-test && mkdir -p " ROOT);
    assert(title_is_gt7("PPSA01316") && title_is_gt7("PPSA01317") && !title_is_gt7("PPSA01318") && !title_is_gt7("PPSA013170") && !title_is_gt7(""));
    assert(!strcmp(now(), "PPSA01317") && !*title_mark());
    static const char *const places[] = {"user/app", "user/appmeta", "mnt/ext0/user/app", "mnt/ext1/user/app"};
    for (unsigned i = 0; i < 4; i++)
    {
        char command[160];
        snprintf(command, sizeof(command), "mkdir -p build/title-test/%s/PPSA01316", places[i]);
        shell(command);
        assert(!strcmp(now(), "PPSA01316") && !strcmp(title_mark(), "PPSA01316-"));
        snprintf(command, sizeof(command), "mkdir -p build/title-test/user/app/PPSA01317 && rm -r build/title-test/%s/PPSA01316", places[i]);
        shell(command);
        assert(!strcmp(now(), "PPSA01317") && !*title_mark());
        shell("rm -r build/title-test/user/app/PPSA01317");
    }
    /* Both: the usual one, as with 1.0.0, until the other one is started. */
    shell("mkdir -p build/title-test/user/app/PPSA01316 build/title-test/user/app/PPSA01317");
    assert(!strcmp(now(), "PPSA01317"));
    assert(!title_next(ROOT, "PPSA01316") && !strcmp(title_id(), "PPSA01317")); /* only from the next start on */
    assert(!strcmp(now(), "PPSA01316") && !strcmp(now(), "PPSA01316"));
    assert(!title_next(ROOT, "PPSA01317") && !strcmp(now(), "PPSA01317"));
    /* A file that says something else counts as none. */
    static const char *const odd[] = {"", "PPSA01318\n", "PPSA0131", "PPSA01316 x", "\n"};
    shell("rm -r build/title-test/user/app/PPSA01317");
    for (unsigned i = 0; i < sizeof(odd) / sizeof(odd[0]); i++)
    {
        put(odd[i]);
        assert(!strcmp(now(), "PPSA01316"));
    }
    put("PPSA01317\r\n");
    assert(!strcmp(now(), "PPSA01317"));
    assert(title_next("build/title-test/nowhere", "PPSA01316"));
    shell("rm -rf build/title-test");
    puts("title: ok");
    return 0;
}
