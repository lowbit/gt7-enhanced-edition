/* SPDX-License-Identifier: GPL-3.0-only
 *
 * First start after GT7Patcher (0.40 or newer): takes over its settings.
 *
 * Runs while <root>/migrated.txt does not exist and <old>/config.json does.
 * config.json is translated (dropped features are left out and named),
 * race-info-display.json and mods.json are copied, and career/ (backups and
 * added online saves, can be GBs) is moved with one rename. A file that
 * already exists in <root> is never replaced, except by a step that failed at
 * an earlier start. migrated.txt is written last, only when nothing failed, so
 * failed steps are tried again at the next start. The old folder is never
 * deleted; it gets a note that says what happened.
 */
#pragma once
#include <stddef.h>

/* Returns 0 when there was nothing to do, 1 when settings were taken over, -1
 * when a step failed. notice gets a short text for the player, dropped
 * features included ("" when there is nothing to say). */
int takeover_run(const char *old, const char *root, char *notice, size_t size);
