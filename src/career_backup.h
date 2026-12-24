/* SPDX-License-Identifier: GPL-3.0-only
 *
 * Backups of the offline save: BACKUP_DIR/<uid>-<title>-<YYYYMMDD-HHMMSS>[-n]
 * with the save image, note.txt (a line for the user) and info.txt. A backup
 * is built in the work folder and renamed into place when it is complete.
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "career.h"

#define GT7_TITLE "PPSA01317"
#define OFFLINE_SAVE "sdimg_gt7offline"
#define ONLINE_SAVE "sdimg_sce_sdmemory"
#define NEW_BACKUP WORK_DIR "/backup"

/* Only these two kinds are ever deleted by the payload itself. Everything
 * else, and every backup without info.txt (GT7Patcher's), stays. */
#define BACKUP_AUTO "auto"
#define BACKUP_DAMAGED "damaged"
/* An automatic backup from before the career started over: stays. */
#define BACKUP_KEPT "kept"
#define BACKUP_MANUAL "manual"
#define BACKUP_IMPORT "import"
#define BACKUP_RESTORE "restore"
#define BACKUP_AUTO_MAX 10
#define BACKUP_DAMAGED_MAX 3

typedef struct
{
    char id[64];
    char kind[12];
    unsigned long seq; /* order of making; the console's clock can be set back */
    int readable;
    uint64_t hash;
    gt7_stats stats;
} backup;

typedef struct
{
    backup *items; /* newest first */
    size_t count;
} backup_list;

int backup_list_read(const char *uid, backup_list *out);
void backup_list_free(backup_list *list);

/* The newest readable one, or NULL. */
const backup *backup_newest(const backup_list *list);
/* The one made by the last import that reached the save, or NULL. */
const backup *backup_last_import(const backup_list *list);

/* The user a backup id belongs to and its folder. 0, or -1 when unknown. */
int backup_find(const char *id, char *uid, size_t uidlen, char *dir, size_t dirlen);

/* Finish the backup built in NEW_BACKUP: b's kind, readable, hash and stats go
 * into info.txt, and b->id and b->seq are set. */
int backup_finish(const char *uid, backup *b, const char *note);
/* Mark an import's backup right before the save is replaced. */
int backup_mark_replaced(const char *id);
/* Backup id is the save now: the imports from then on are undone. */
void backup_unmark_replaced(const char *uid, const char *id);
int backup_set_kind(const char *id, const char *kind);
int backup_delete(const char *id);
/* Delete the automatic and damaged ones past their number. */
void backup_prune(const char *uid);

int info_write(const char *dir, const backup *b);
int info_read(const char *dir, backup *b);
