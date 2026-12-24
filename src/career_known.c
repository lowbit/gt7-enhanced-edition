/* SPDX-License-Identifier: GPL-3.0-only */
#include "career_known.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "career_files.h"

#define KNOWN_DIR CAREER_DIR "/known"
#define KNOWN_MAX (8u << 20) /* without the zeros at its end */
#define KNOWN_MAGIC "GT7KNOW2"
/* Seconds: some file systems keep no finer time. */
#define TIME_STEP 2

typedef struct
{
    char magic[8];
    char save[320];
    file_id id;
    uint64_t len;    /* of the content, zeros at the end included; the file holds the rest */
    uint64_t hash;   /* of what the file holds */
    uint64_t missing; /* the save was open and the file not in it */
    uint64_t image;   /* hash of the save file itself */
} known;

static void known_path(const char *save, char *out, size_t len)
{
    snprintf(out, len, KNOWN_DIR "/%016llx.bin", (unsigned long long)bytes_hash(FILE_HASH_START, save, strlen(save)));
}

int file_id_of(const char *path, file_id *out)
{
    struct stat st;
    memset(out, 0, sizeof(*out));
    if (stat(path, &st) || !S_ISREG(st.st_mode))
        return -1;
    out->size = (uint64_t)st.st_size;
    out->inode = (uint64_t)st.st_ino;
    out->written = st.st_mtim.tv_sec;
    out->written_ns = st.st_mtim.tv_nsec;
    out->changed = st.st_ctim.tv_sec;
    out->changed_ns = st.st_ctim.tv_nsec;
    return 0;
}

int same_file_id(const file_id *a, const file_id *b)
{
    return !memcmp(a, b, sizeof(*a));
}

int known_get(const char *save, const file_id *id, const char *copy, uint8_t **buf, size_t *len)
{
    char path[320];
    uint8_t *raw;
    size_t size;
    uint64_t image;
    known k;
    *buf = NULL;
    *len = 0;
    known_path(save, path, sizeof(path));
    if (read_file(path, &raw, &size))
        return 0;
    int good = size >= sizeof(k);
    if (good)
        memcpy(&k, raw, sizeof(k));
    size -= good ? sizeof(k) : 0;
    good = good && !memcmp(k.magic, KNOWN_MAGIC, 8) && !strncmp(k.save, save, sizeof(k.save)) && same_file_id(&k.id, id) &&
           k.len >= size && k.len <= SIZE_MAX - 1 && k.hash == bytes_hash(FILE_HASH_START, raw + sizeof(k), size) &&
           (!copy || (!file_hash(copy, &image) && image == k.image));
    if (good && !k.missing)
    {
        *buf = calloc(1, (size_t)k.len + 1);
        good = *buf != NULL;
        if (good)
        {
            memcpy(*buf, raw + sizeof(k), size);
            *len = (size_t)k.len;
        }
    }
    free(raw);
    return good;
}

void known_put(const char *save, const file_id *id, const char *image, const uint8_t *buf, size_t len)
{
    char path[320];
    known k = {.id = *id, .len = len, .missing = !buf};
    time_t now = time(NULL);
    size_t used = buf ? len : 0;
    while (used && !buf[used - 1])
        used--;
    if (used > KNOWN_MAX || now - id->written < TIME_STEP || now - id->changed < TIME_STEP ||
        (size_t)snprintf(k.save, sizeof(k.save), "%s", save) >= sizeof(k.save) || file_hash(image, &k.image) ||
        make_dir(KNOWN_DIR))
        return;
    uint8_t *out = malloc(sizeof(k) + used);
    if (!out)
        return;
    if (used)
        memcpy(out + sizeof(k), buf, used);
    k.hash = bytes_hash(FILE_HASH_START, out + sizeof(k), used);
    memcpy(k.magic, KNOWN_MAGIC, 8);
    memcpy(out, &k, sizeof(k));
    known_path(save, path, sizeof(path));
    if (write_file(path, out, sizeof(k) + used))
        unlink(path);
    free(out);
}

void known_prune(void)
{
    DIR *d = opendir(KNOWN_DIR);
    struct dirent *e;
    while (d && (e = readdir(d)))
    {
        char path[320];
        known k = {0};
        if (e->d_name[0] == '.' || (size_t)snprintf(path, sizeof(path), KNOWN_DIR "/%s", e->d_name) >= sizeof(path))
            continue;
        FILE *f = fopen(path, "rb");
        int read = f && fread(&k, sizeof(k), 1, f) == 1;
        if (f)
            fclose(f);
        k.save[sizeof(k.save) - 1] = 0;
        if (!read || !is_file(k.save, NULL, NULL))
            unlink(path);
    }
    if (d)
        closedir(d);
}
