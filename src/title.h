/* SPDX-License-Identifier: GPL-3.0-only
 * Which copy of GT7 this payload works with. 01.710.000 comes with two title IDs, and the PS5 keeps the saves of each
 * apart, so everything the payload knows of a career belongs to one of them: it is chosen when the payload starts and
 * stays. The other copy, when there is one, starts without patches, and nothing of it is written. Only its program is
 * looked at: when it is not the known one, it is closed as well (close_changed_copy in engine.c). */
#pragma once
#define TITLE_USUAL "PPSA01317"
#define TITLE_EUROPE "PPSA01316"

/* Is this one of the two? */
int title_is_gt7(const char *id);
/* The copy this payload works with. */
const char *title_id(void);
/* What stands before the name of a file about a career: nothing for the usual copy, whose files keep the names that
 * 1.0.0 gave them, "PPSA01316-" for the other one. 1.0.0 passes over files with such names. */
const char *title_mark(void);
/* The one that was started last while the payload worked with the other (<root>/title.txt), else the one that is
 * installed, else the usual one. Call it before anything that uses the two above. */
void title_choose(const char *root);
/* From its next start on the payload works with this copy. 0, or -1 when that could not be saved. */
int title_next(const char *root, const char *id);
