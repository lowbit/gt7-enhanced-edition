/* SPDX-License-Identifier: GPL-3.0-only */
#include "career_backup.h"

#include <dirent.h>
#include <errno.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "career_files.h"
#include "title.h"

#define REPLACED_MARK "replaced"

int info_write(const char *dir, const backup *b)
{
    char path[320], temp[320], text[512];
    int n = snprintf(text, sizeof(text), "kind=%s\nseq=%lu\nreadable=%d\nhash=%016" PRIx64 "\n", b->kind, b->seq,
                     b->readable, b->hash);
    if (b->stats.has_garage)
        n += snprintf(text + n, sizeof(text) - (size_t)n, "cars=%" PRIu32 "\n", b->stats.cars);
    if (b->stats.has_stats)
        n += snprintf(text + n, sizeof(text) - (size_t)n,
                      "played=%" PRIu64 "\nearned=%" PRIu64 "\nspent=%" PRIu64 "\ndriven=%" PRIu64 "\n",
                      b->stats.play_seconds, b->stats.earned, b->stats.spent, b->stats.driven_metres);
    snprintf(path, sizeof(path), "%s/info.txt", dir);
    snprintf(temp, sizeof(temp), "%s/info.new", dir);
    return write_file(temp, text, (size_t)n) || rename_synced(temp, path) ? -1 : 0;
}

int info_read(const char *dir, backup *b)
{
    char path[320];
    uint8_t *raw;
    size_t len;
    snprintf(path, sizeof(path), "%s/info.txt", dir);
    if (read_file(path, &raw, &len))
        return -1;
    raw[len] = 0;
    for (char *save = NULL, *line = strtok_r((char *)raw, "\n", &save); line; line = strtok_r(NULL, "\n", &save))
    {
        char *value = strchr(line, '=');
        if (!value)
            continue;
        *value++ = 0;
        uint64_t v = strtoull(value, NULL, 10);
        if (!strcmp(line, "kind"))
            snprintf(b->kind, sizeof(b->kind), "%s", value);
        else if (!strcmp(line, "seq"))
            b->seq = (unsigned long)v;
        else if (!strcmp(line, "readable"))
            b->readable = v == 1;
        else if (!strcmp(line, "hash"))
            b->hash = strtoull(value, NULL, 16);
        else if (!strcmp(line, "cars"))
            b->stats.cars = (uint32_t)v, b->stats.has_garage = 1;
        else if (!strcmp(line, "played"))
            b->stats.play_seconds = v, b->stats.has_stats = 1;
        else if (!strcmp(line, "earned"))
            b->stats.earned = v;
        else if (!strcmp(line, "spent"))
            b->stats.spent = v;
        else if (!strcmp(line, "driven"))
            b->stats.driven_metres = v;
    }
    free(raw);
    return 0;
}

static int newer_first(const void *a, const void *b)
{
    const backup *x = a, *y = b;
    if (x->seq != y->seq)
        return x->seq < y->seq ? 1 : -1;
    return strcmp(y->id, x->id);
}

static int plain_name(const char *s)
{
    size_t n = strlen(s);
    return n && n < sizeof(((backup *)0)->id) &&
           strspn(s, "0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ-") == n;
}

int backup_list_read(const char *uid, backup_list *out)
{
    char prefix[40];
    snprintf(prefix, sizeof(prefix), "%s-%s-", uid, title_id());
    memset(out, 0, sizeof(*out));
    errno = 0;
    DIR *d = career_fault("opendir") ? NULL : opendir(BACKUP_DIR);
    struct dirent *e;
    size_t cap = 0;
    /* A list that cannot be read is not an empty one: the next backup would
     * count as the oldest. */
    if (!d && errno != ENOENT)
        return -1;
    while (d && (e = readdir(d)))
    {
        if (strncmp(e->d_name, prefix, strlen(prefix)) || !plain_name(e->d_name))
            continue;
        if (out->count == cap)
        {
            cap = cap ? cap * 2 : 16;
            backup *items = realloc(out->items, cap * sizeof(*items));
            if (!items)
            {
                closedir(d);
                backup_list_free(out);
                return -1;
            }
            out->items = items;
        }
        backup *b = &out->items[out->count++];
        char dir[256];
        memset(b, 0, sizeof(*b));
        memcpy(b->id, e->d_name, strlen(e->d_name));
        snprintf(dir, sizeof(dir), BACKUP_DIR "/%s", b->id);
        info_read(dir, b);
    }
    if (d)
        closedir(d);
    if (out->count)
        qsort(out->items, out->count, sizeof(*out->items), newer_first);
    return 0;
}

void backup_list_free(backup_list *list)
{
    free(list->items);
    memset(list, 0, sizeof(*list));
}

const backup *backup_newest(const backup_list *list)
{
    for (size_t i = 0; i < list->count; i++)
        if (list->items[i].readable)
            return &list->items[i];
    return NULL;
}

const backup *backup_last_import(const backup_list *list)
{
    char path[256];
    for (size_t i = 0; i < list->count; i++)
    {
        snprintf(path, sizeof(path), BACKUP_DIR "/%s/" REPLACED_MARK, list->items[i].id);
        if (!strcmp(list->items[i].kind, BACKUP_IMPORT) && is_file(path, NULL, NULL))
            return &list->items[i];
    }
    return NULL;
}

int backup_find(const char *id, char *uid, size_t uidlen, char *dir, size_t dirlen)
{
    const char *dash = strchr(id, '-');
    if (!plain_name(id) || !dash || dash == id || (size_t)(dash - id) >= uidlen ||
        strncmp(dash + 1, title_id(), strlen(title_id())) || dash[1 + strlen(title_id())] != '-')
        return -1;
    memcpy(uid, id, (size_t)(dash - id));
    uid[dash - id] = 0;
    if (strspn(uid, "0123456789abcdefABCDEF") != strlen(uid))
        return -1;
    snprintf(dir, dirlen, BACKUP_DIR "/%s", id);
    return is_dir(dir) ? 0 : -1;
}

int backup_finish(const char *uid, backup *b, const char *note)
{
    backup_list list;
    if (backup_list_read(uid, &list))
        return -1;
    b->seq = 1;
    for (size_t i = 0; i < list.count; i++)
        if (list.items[i].seq >= b->seq)
            b->seq = list.items[i].seq + 1;
    backup_list_free(&list);
    if (write_file(NEW_BACKUP "/note.txt", note, strlen(note)) || info_write(NEW_BACKUP, b))
        return -1;

    char stamp[24], path[256];
    time_t now = time(NULL);
    struct tm tm;
    localtime_r(&now, &tm);
    strftime(stamp, sizeof(stamp), "%Y%m%d-%H%M%S", &tm);
    for (int n = 1; n < 100; n++)
    {
        int len = snprintf(b->id, sizeof(b->id), "%s-%s-%s", uid, title_id(), stamp);
        if (n > 1)
            snprintf(b->id + len, sizeof(b->id) - (size_t)len, "-%d", n);
        snprintf(path, sizeof(path), BACKUP_DIR "/%s", b->id);
        if (access(path, F_OK))
            return rename_synced(NEW_BACKUP, path);
    }
    return -1;
}

int backup_mark_replaced(const char *id)
{
    char path[256];
    snprintf(path, sizeof(path), BACKUP_DIR "/%s/" REPLACED_MARK, id);
    return write_file(path, "", 0);
}

void backup_unmark_replaced(const char *uid, const char *id)
{
    backup_list list;
    char path[256];
    unsigned long seq = 0;
    if (backup_list_read(uid, &list))
        return;
    for (size_t i = 0; i < list.count; i++)
        if (!strcmp(list.items[i].id, id))
            seq = list.items[i].seq;
    for (size_t i = 0; i < list.count; i++)
    {
        snprintf(path, sizeof(path), BACKUP_DIR "/%s/" REPLACED_MARK, list.items[i].id);
        if (list.items[i].seq >= seq)
            unlink(path);
    }
    backup_list_free(&list);
}

int backup_set_kind(const char *id, const char *kind)
{
    char dir[256];
    backup b = {0};
    snprintf(dir, sizeof(dir), BACKUP_DIR "/%s", id);
    if (info_read(dir, &b))
        return -1;
    snprintf(b.kind, sizeof(b.kind), "%s", kind);
    return info_write(dir, &b);
}

/* Out of the list in one step, so a backup is there whole or not at all. */
int backup_delete(const char *id)
{
    char dir[256];
    snprintf(dir, sizeof(dir), BACKUP_DIR "/%s", id);
    remove_tree(TRASH_DIR);
    if (rename_synced(dir, TRASH_DIR))
        return -1;
    remove_tree(TRASH_DIR);
    return 0;
}

void backup_prune(const char *uid)
{
    backup_list list;
    unsigned autos = 0, damaged = 0;
    if (backup_list_read(uid, &list))
        return;
    for (size_t i = 0; i < list.count; i++)
    {
        const backup *b = &list.items[i];
        if ((!strcmp(b->kind, BACKUP_AUTO) && ++autos > BACKUP_AUTO_MAX) ||
            (!strcmp(b->kind, BACKUP_DAMAGED) && ++damaged > BACKUP_DAMAGED_MAX))
            backup_delete(b->id);
    }
    backup_list_free(&list);
}
