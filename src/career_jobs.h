/* SPDX-License-Identifier: GPL-3.0-only
 *
 * The worker thread for saves: one job at a time, automatic backups in
 * between, and the replies for the page. Calls that return an HTTP status set
 * *out to a malloc'd reply: JSON for 200, otherwise a sentence for the page.
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

int career_start(int (*game_running)(void));
/* Is the online save of every user copied? Offline play writes into it. 1 yes or
 * nothing to copy, 0 not yet, -1 it failed (the reason in why). */
int career_online_copied(char *why, size_t len);
/* Cancels a running job at its next safe point and waits for it. */
void career_stop(void);

/* GET /api/career and /api/career/job. foreground: who plays now, 0 when nobody is known. */
int career_state(int rescan, uint32_t foreground, char **out);
int career_job(char **out);
/* POST /api/career/<action> with a form body */
int career_post_action(const char *action, const char *body, char **out);

/* For streaming: the file a download names, and where an upload goes (name=, and
 * uid= for the player it is added for; the folder is made; write
 * it to part, then rename part to path and call career_upload_done). */
int career_download_path(const char *query, char *path, size_t len, char *name, size_t namelen);
int career_upload_path(const char *query, char *path, size_t len, char *part, size_t partlen);
void career_upload_done(const char *path, size_t size);
