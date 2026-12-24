/* SPDX-License-Identifier: GPL-3.0-only
 * The payload's side of the career check (career_hook.h): remembers who chose
 * a new career, tells the player what happened and closes GT7 when the check
 * asks for it. Kept in <root>/import-choice.json, log in <root>/career-start.log. */
#pragma once
#include "career_hook.h"
#include <stddef.h>

/* Reads the remembered choices. On the PS5 also starts watching GT7. */
void career_start_begin(const char *root);
/* For the patch plan of this GT7. A permission to start anyway goes to one
 * process only; asking again for the same one gives the same answer. */
void career_start_choices(int pid, CareerChoices *out);
/* One look at the state in GT7. Returns 1 when GT7 is to be closed. */
int career_start_look(int pid, const CareerState *state);
/* No GT7 is running. */
void career_start_closed(void);
/* Choices made on the page, for a user without an offline save: a new career
 * ("user=1a2b3c4d"; -1 malformed, -2 not saved), or the import at the next
 * starts until an offline save is there (0, or -1 when it could not be saved). */
int career_start_new(const char *body);
int career_start_import(uint32_t user);
/* Did a start of this user find no offline save since this was last forgotten? */
int career_started_over(uint32_t user, int forget_it);
/* Does the payload know of an offline career of this user? When GT7 does not
 * find the save, it says that it is gone instead of starting a new career.
 * 1, 0, or -1 when nothing was noted yet. */
int career_start_expected(uint32_t user);
int career_start_expect(uint32_t user, int expected); /* 0, or -1 when it could not be saved */
/* The backup that waits until GT7 has made a save to put it into (NULL: none).
 * restoring returns 1 and the backup when there is one. */
int career_start_restore(uint32_t user, const char *backup);
int career_start_restoring(uint32_t user, char *backup, size_t size);
/* The player goes on without the offline save that was there: neither of both. */
int career_start_let_go(uint32_t user);
/* Forgets the choice of one user ("user=1a2b3c4d") or of all (empty body).
 * Returns 0, -1 for a malformed body, -2 when it could not be saved. */
int career_start_ask_again(const char *body);
/* Did the last start of this user end because GT7 refused a record or did not
 * find it? Returns CareerState.load, or 0; what is missing goes into words. */
#define CAREER_WORDS 48
uint32_t career_start_refused(uint32_t user, char words[CAREER_WORDS]);
/* Lets that record pass at this user's next start, once. Only after a backup
 * of the save. `load` is what career_start_refused returned; -1 when that is
 * not the last start any more. */
int career_start_allow(uint32_t user, uint32_t load);
/* A backup or an import took the place of this user's save: what the last start
 * refused is not in it, and a permission for the old save must not reach it. */
void career_start_save_replaced(uint32_t user);
/* The last start in one line for the report, without the user. */
void career_start_report(char *out, size_t size);
/* Writes the remembered users and the last start as JSON. Returns the length or -1. */
int career_start_json(int enabled, char *out, size_t size);
