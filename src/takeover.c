/* SPDX-License-Identifier: GPL-3.0-only */
#include "takeover.h"
#include "config.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define DONE_FILE "migrated.txt"
#define RETRY_FILE "migrate-retry.txt"
#define NOTE_FILE "MOVED-TO-GT7-EE.txt"

/* GT7Patcher's features by mask bit (0.40 saved the mask as a number, newer
 * versions the names), and what each one is here. */
static const struct
{
    const char *source, *here, *dropped;
} old_features[] = {
    {"offline_mode", "offline_mode", NULL},
    {"debug_settings", NULL, "Debug Settings"},
    {"quick_store_rotation", "quick_store_rotation", NULL},
    {"unlock_power_pack", "unlock_power_pack", NULL},
    {"unlock_vehicle_dlcs", "unlock_vehicle_dlcs", NULL},
    {"wheel_offset_custom", "wheel_offset_custom", NULL},
    {"live_settings", "race_info_display", "credit editor"},
    {"opening_movie_skip", "opening_movie_skip", NULL},
    {"debug_environment", NULL, "Debug Environment"},
    {"clock_fix", "clock_fix", NULL},
    {"music_jingle_filter", "music_jingle_filter", NULL},
    {"free_photo_camera", "free_photo_camera", NULL},
};
enum
{
    OLD_COUNT = sizeof(old_features) / sizeof(old_features[0])
};

static void path_in(char *out, size_t size, const char *dir, const char *name)
{
    snprintf(out, size, "%s/%s", dir, name);
}
static int exists(const char *dir, const char *name)
{
    char path[512];
    struct stat info;
    path_in(path, sizeof(path), dir, name);
    return !stat(path, &info);
}
static void list_add(char *list, size_t size, const char *separator, const char *name)
{
    size_t used = strlen(list);
    snprintf(list + used, size - used, "%s%s", used ? separator : "", name);
}
/* Whether name is one of the lines of list. */
static int listed(const char *list, const char *name)
{
    size_t length = strlen(name);
    for (const char *p = list; (p = strstr(p, name)); p += length)
        if ((p == list || p[-1] == '\n') && (p[length] == '\n' || !p[length]))
            return 1;
    return 0;
}
static long read_text(const char *dir, const char *name, char *out, size_t size)
{
    char path[512];
    path_in(path, sizeof(path), dir, name);
    FILE *file = fopen(path, "rb");
    if (!file)
        return -1;
    size_t length = fread(out, 1, size - 1, file);
    int whole = !ferror(file) && fgetc(file) == EOF;
    fclose(file);
    out[length] = 0;
    return whole ? (long)length : -1;
}
static int write_text(const char *dir, const char *name, const char *text, size_t length)
{
    char path[512], temp[520];
    path_in(path, sizeof(path), dir, name);
    snprintf(temp, sizeof(temp), "%s.tmp", path);
    FILE *file = fopen(temp, "wb");
    if (!file)
        return -1;
    int bad = fwrite(text, 1, length, file) != length || fflush(file) || fsync(fileno(file));
    if (fclose(file) || bad || rename(temp, path))
    {
        unlink(temp);
        return -1;
    }
    return 0;
}

static int copy_text(const char *old, const char *root, const char *name)
{
    size_t capacity = 1u << 20;
    char *text = malloc(capacity);
    long length = text ? read_text(old, name, text, capacity) : -1;
    int result = length < 0 ? -1 : write_text(root, name, text, (size_t)length);
    free(text);
    return result;
}

/* The features of an old config.json as names used here. Names that never
 * existed in GT7Patcher are left out. Returns -1 when the file lists none of
 * the two forms. */
static int old_choices(const char *json, char *features, size_t size, char *dropped, size_t dropped_size)
{
    long mask = 0;
    const char *list = strstr(json, "\"patches\"");
    if (list)
    {
        const char *start = strchr(list + 9, '"'), *end = start ? strchr(start + 1, '"') : NULL;
        char names[1024], *state = NULL;
        if (!end || (size_t)(end - start) > sizeof(names))
            return -1;
        memcpy(names, start + 1, (size_t)(end - start - 1));
        names[end - start - 1] = 0;
        for (char *name = strtok_r(names, " ,", &state); name; name = strtok_r(NULL, " ,", &state))
            for (unsigned i = 0; i < OLD_COUNT; i++)
                if (!strcmp(name, old_features[i].source))
                    mask |= 1L << i;
    }
    else if (json_number(json, "mask", &mask) || mask < 0)
        return -1;
    for (unsigned i = 0; i < OLD_COUNT; i++)
        if (mask & (1L << i))
        {
            if (old_features[i].here)
                list_add(features, size, ",", old_features[i].here);
            if (old_features[i].dropped)
                list_add(dropped, dropped_size, ", ", old_features[i].dropped);
        }
    return 0;
}

/* take_config: the old file is damaged, trying again would not help. */
enum
{
    UNREADABLE = 1
};
static int take_config(const char *old, const char *root, char *dropped, size_t dropped_size)
{
    char json[4096], form[1024] = "patches=", features[512] = "", unknown[8] = "";
    Config config = defaults();
    if (read_text(old, "config.json", json, sizeof(json)) < 0)
        return -1;
    if (old_choices(json, features, sizeof(features), dropped, dropped_size))
        return UNREADABLE;
    /* The settings as they are, then the translated features over the names
     * GT7Patcher used. */
    list_add(form, sizeof(form), "", features);
    if (read_config_json(json, &config, unknown, sizeof(unknown)) || parse_config(form, &config))
        return UNREADABLE;
    return save_config(root, &config);
}

/* career/ here may be the empty folders of an earlier start. */
static int career_in_use(const char *root)
{
    static const char *const folders[] = {"career/backups", "career/online-saves", "career/work", "career/mnt", "career"};
    char path[512];
    for (unsigned i = 0; i < sizeof(folders) / sizeof(folders[0]); i++)
    {
        path_in(path, sizeof(path), root, folders[i]);
        rmdir(path);
    }
    return exists(root, "career");
}

int takeover_run(const char *old, const char *root, char *notice, size_t size)
{
    static const char *const files[] = {"config.json", "race-info-display.json", "mods.json"};
    char retry[256] = "", failed[256] = "", copied[256] = "", kept[256] = "", dropped[128] = "", text[1024];
    int damaged = 0, career_failed = 0, career_left = 0;
    notice[0] = 0;
    if (exists(root, DONE_FILE) || !exists(old, "config.json"))
        return 0;
    if (read_text(root, RETRY_FILE, retry, sizeof(retry)) < 0)
        retry[0] = 0;
    for (unsigned i = 0; i < sizeof(files) / sizeof(files[0]); i++)
    {
        if (!exists(old, files[i]))
            continue;
        if (exists(root, files[i]) && !listed(retry, files[i]))
            list_add(kept, sizeof(kept), ", ", files[i]);
        else
        {
            int result = i ? copy_text(old, root, files[i]) : take_config(old, root, dropped, sizeof(dropped));
            if (result == UNREADABLE)
                damaged = 1;
            else if (result)
                list_add(failed, sizeof(failed), "\n", files[i]);
            else
                list_add(copied, sizeof(copied), ", ", files[i]);
        }
    }
    if (exists(old, "career"))
    {
        if (career_in_use(root))
            career_left = 1;
        else
        {
            char from[512], to[512];
            path_in(from, sizeof(from), old, "career");
            path_in(to, sizeof(to), root, "career");
            if (rename(from, to))
                career_failed = 1;
            else
                list_add(copied, sizeof(copied), ", ", "career (moved)");
        }
    }

    if (failed[0] || career_failed)
        (void)write_text(root, RETRY_FILE, failed, strlen(failed));
    else
    {
        char path[512];
        snprintf(text, sizeof(text),
                 "Taken over from GT7Patcher (%s): %s.\nKept, already here: %s.\nNot in this edition: %s.\n"
                 "This file stops the takeover from running again.\n",
                 old, copied[0] ? copied : "nothing", kept[0] ? kept : "nothing", dropped[0] ? dropped : "nothing");
        if (!write_text(root, DONE_FILE, text, strlen(text)))
        {
            path_in(path, sizeof(path), root, RETRY_FILE);
            unlink(path);
        }
    }

    snprintf(text, sizeof(text),
             "GT7 Enhanced Edition took over the settings in this folder into %s.\nTaken over: %s.\n", root,
             copied[0] ? copied : "nothing");
    if (kept[0])
        list_add(text, sizeof(text), "Not copied, it already had its own: ", kept);
    if (kept[0])
        list_add(text, sizeof(text), "", ".\n");
    if (damaged)
        list_add(text, sizeof(text), "", "config.json is damaged, so the new edition starts with its own defaults.\n");
    if (career_left)
        list_add(text, sizeof(text), "", "career/ stays here: the new folder already has backups of its own.\n");
    if (failed[0] || career_failed)
        list_add(text, sizeof(text), "", "Something could not be copied; it is tried again at the next start.\n");
    else if (!career_left)
        list_add(text, sizeof(text), "", "Nothing here is read any more. GT7Patcher itself still uses this folder if you go back to it.\n");
    (void)write_text(old, NOTE_FILE, text, strlen(text));

    if (career_failed || career_left)
        snprintf(notice, size, "The save backups of GT7Patcher are still in %s/career. %s", old,
                 career_failed ? "They could not be moved; trying again at the next start." : "They are not shown on the GT7 EE page.");
    else if (failed[0])
        snprintf(notice, size, "Some GT7Patcher settings could not be taken over. Trying again at the next start.");
    else if (damaged)
        snprintf(notice, size, "GT7Patcher's settings are damaged and could not be taken over.");
    else if (copied[0])
        snprintf(notice, size, "Your GT7Patcher settings were taken over.%s%s%s", dropped[0] ? " Not in this edition: " : "",
                 dropped, dropped[0] ? "." : "");
    return failed[0] || career_failed ? -1 : copied[0] != 0;
}
