/* SPDX-License-Identifier: GPL-3.0-only
 *
 * The work on saves: scanning them, backing up, moving the online career into
 * the offline save, restoring. Everything here runs on the worker thread of
 * career_jobs.c, one thing at a time, except career_users_json.
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

/* A growable JSON text. */
typedef struct
{
    char *s;
    size_t len, cap;
} text;
void add(text *t, const char *s);
void addf(text *t, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
void add_str(text *t, const char *s);

void career_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

/* Implemented by career_jobs.c (and by the tests). */
extern int (*career_game_running)(void);
void job_steps(unsigned total);
void job_step(const char *name);
int job_copied(uint64_t done, uint64_t total); /* nonzero: stop, also when GT7 started */
int job_stopping(void);

int career_uid(const char *s);
/* "live", "bu", "kept", "mine:<file>" (added for the player who is asked about,
 * so it cannot name the file of another one) or "add:<file>" (for everybody). */
int career_source_key(const char *key);
int career_file_name(const char *s);
int career_user_known(const char *uid); /* has a GT7 save folder */

/* Make the folders and clear what an interrupted job left behind. */
int career_prepare(void);

/* The jobs. 0 and a JSON result in out, or -1 and a sentence in err. */
int career_move(const char *uid, const char *source, int dry, text *out, char *err, size_t errlen);
/* A backup that stays, then this user's next start may lack the record that
 * GT7 refused or did not find at the last one. */
int career_start_anyway(const char *uid, text *out, char *err, size_t errlen);
/* Without an offline save the backup waits: GT7 makes one at its next start,
 * and career_after_game puts the backup into it. */
int career_restore(const char *id, text *out, char *err, size_t errlen);
void career_backup_deleted(const char *id);
int career_can_go_on(const char *uid);
int career_backup(const char *uid, text *out, char *err, size_t errlen);

/* The console as it was before the first offline start: the offline save goes
 * into a backup and out of GT7's sight, the online save is the one from before.
 * source: "kept" puts our copy of it in place (unless it is the same), "live"
 * leaves the one on the console, a backup's id puts the online save in it back. */
#define CAREER_CHANGED -2 /* failed, but the online save was replaced; err says so */
int career_go_back(const char *uid, const char *source, text *out, char *err, size_t errlen);

/* GT7 imports the online save at this user's next start, without a question. */
int career_import_next(const char *uid, text *out, char *err, size_t errlen);

/* While GT7 is closed, for every user: the one kept copy of the online career
 * (no_game: GT7 did not run since the payload started), and a backup when the
 * offline save changed. 0 done, 1 GT7 came back or the payload stops, 2 a save
 * could not be read right now, -1 failed; 2 and -1 with a sentence in err. */
int career_keep_online(int no_game, char *err, size_t errlen);
int career_after_game(char *err, size_t errlen);

/* Read every user's saves and keep the result for career_users_json. */
int career_scan(void);
void career_scan_outdated(void);
int career_scan_fresh(void);

/* The users array. Mounts nothing, so it also works while GT7 runs. */
void career_users_json(text *t);
