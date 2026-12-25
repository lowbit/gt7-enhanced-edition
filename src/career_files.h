/* SPDX-License-Identifier: GPL-3.0-only
 *
 * File helpers for the save code. Every copy is read back and compared before
 * it is used, and a save is only ever replaced by a rename.
 */
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <time.h>

#include "paths.h"

#ifndef USER_HOME
#define USER_HOME "/user/home"
#endif
#define CAREER_DIR DATA_DIR "/career"
#define WORK_DIR CAREER_DIR "/work"
#define MNT_DIR CAREER_DIR "/mnt"
#define BACKUP_DIR CAREER_DIR "/backups"
/* Online saves from a phone or PC: <uid>/<file> for the player they were added
 * for. A file that lies here itself was put there by hand or by an older build
 * and counts for everybody. What belongs to a player of the other copy of GT7
 * has title_mark (title.h) before <uid>, here and in KEPT_DIR. */
#define ADDED_DIR CAREER_DIR "/online-saves"
#define KEPT_DIR CAREER_DIR "/online-original"
#define TRASH_DIR CAREER_DIR "/trash"
#define UPLOAD_PART CAREER_DIR "/upload.part"

/* Tests make single operations fail, or end the process at them. */
#ifdef CAREER_TEST
int career_fault(const char *operation);
#else
#define career_fault(operation) 0
#endif

/* Told how many bytes of a copy are done, then (1, 1) while it is compared; a
 * nonzero return cancels it. */
typedef int (*copy_progress)(uint64_t done, uint64_t total);

int is_file(const char *path, time_t *mtime, size_t *size);
int is_dir(const char *path);
int make_dir(const char *path);
int read_file(const char *path, uint8_t **buf, size_t *len);
int write_file(const char *path, const void *buf, size_t len);
/* The same with the rights to open saves, for what is in a mounted save. */
/* read_save: 0, -1 failed, 1 when there is no such file. */
int read_save(const char *path, uint8_t **buf, size_t *len);
int write_save(const char *path, const void *buf, size_t len);
/* The copies and the compare open their files with those rights too. */
int copy_checked(const char *src, const char *dst, copy_progress progress);
int same_file(const char *a, const char *b, copy_progress progress);
/* FNV-1a. Pass FILE_HASH_START, or what an earlier part gave. */
#define FILE_HASH_START 0xcbf29ce484222325ull
uint64_t bytes_hash(uint64_t hash, const void *data, size_t n);
int file_hash(const char *path, uint64_t *out);
/* Hold path for as long as this process lives, against another payload. The
 * descriptor, -1 when another process holds it, -2 when it cannot be held. */
int lock_file(const char *path);
int save_unlink(const char *path);
int rename_synced(const char *from, const char *to);
void remove_tree(const char *path);

/* Put a checked copy of image in place of target: copied next to it first,
 * then renamed over it, so target is the old file or the new one, never a
 * part of either. Fails when there is no target. ready() is asked right before
 * the rename, with the rights taken; nonzero stops. */
#define STAGED_NAME "gt7ee-new.tmp"
int replace_file(const char *image, const char *target, copy_progress progress, int (*ready)(void));
/* Delete a save; ready() as above. */
int save_remove(const char *path, int (*ready)(void));

/* Is there room for need bytes (plus a reserve) on the drive of dir? When not,
 * err says how much is missing. */
int enough_space(const char *dir, uint64_t need, char *err, size_t errlen);
