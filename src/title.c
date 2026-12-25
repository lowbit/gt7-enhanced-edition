/* SPDX-License-Identifier: GPL-3.0-only */
#include "title.h"

#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#ifndef SYSTEM_ROOT
#define SYSTEM_ROOT "" /* tests have a folder of their own */
#endif

static const char *chosen = TITLE_USUAL;

int title_is_gt7(const char *id) { return !strcmp(id, TITLE_USUAL) || !strcmp(id, TITLE_EUROPE); }
const char *title_id(void) { return chosen; }
const char *title_mark(void) { return !strcmp(chosen, TITLE_USUAL) ? "" : TITLE_EUROPE "-"; }

static int installed(const char *id)
{
    static const char *const places[] = {"/user/app", "/user/appmeta", "/mnt/ext0/user/app", "/mnt/ext1/user/app"};
    for (unsigned i = 0; i < sizeof(places) / sizeof(places[0]); i++)
    {
        char path[320];
        struct stat info;
        snprintf(path, sizeof(path), SYSTEM_ROOT "%s/%s", places[i], id);
        if (!stat(path, &info))
            return 1;
    }
    return 0;
}

void title_choose(const char *root)
{
    char path[320], id[16] = "";
    snprintf(path, sizeof(path), "%s/title.txt", root);
    FILE *f = fopen(path, "rb");
    if (f)
    {
        id[fread(id, 1, sizeof(id) - 1, f)] = 0;
        id[strcspn(id, "\r\n")] = 0;
        fclose(f);
    }
    int europe = title_is_gt7(id) ? !strcmp(id, TITLE_EUROPE) : installed(TITLE_EUROPE) && !installed(TITLE_USUAL);
    chosen = europe ? TITLE_EUROPE : TITLE_USUAL;
}

int title_next(const char *root, const char *id)
{
    char path[320], temp[330];
    snprintf(path, sizeof(path), "%s/title.txt", root);
    snprintf(temp, sizeof(temp), "%s.tmp", path);
    FILE *f = fopen(temp, "wb");
    if (!f)
        return -1;
    int bad = fprintf(f, "%s\n", id) < 0 || fflush(f) || fsync(fileno(f));
    if (fclose(f) || bad || rename(temp, path))
    {
        unlink(temp);
        return -1;
    }
    return 0;
}
