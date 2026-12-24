/* SPDX-License-Identifier: GPL-3.0-only
 *
 * What was in a save when it was last read, in KNOWN_DIR, so that a look does
 * not mount a save again that nobody has written since. Only for looks: a job
 * that changes a save always reads it.
 */
#pragma once
#include <stddef.h>
#include <stdint.h>

typedef struct
{
    uint64_t size, inode;
    int64_t written, written_ns, changed, changed_ns;
} file_id;

/* 0, or -1 when there is no such file. */
int file_id_of(const char *path, file_id *out);
int same_file_id(const file_id *a, const file_id *b);

/* 1 when the save is still the file id and its content is known: *buf holds it,
 * or is NULL when the save had been opened and the file was not in it. A tool
 * that writes through a mount can leave the file's times alone, so whoever has
 * a copy of the save gives it: then every byte counts. Else copy is NULL. */
int known_get(const char *save, const file_id *id, const char *copy, uint8_t **buf, size_t *len);
/* image is the save or a copy of it; buf may be NULL, see above. A file that
 * was written a moment ago is left out: it could change once more without
 * another time. */
void known_put(const char *save, const file_id *id, const char *image, const uint8_t *buf, size_t len);
/* Drops what belongs to files that are gone. */
void known_prune(void);
