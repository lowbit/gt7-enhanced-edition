/* SPDX-License-Identifier: GPL-3.0-only
 * The list of the used and legend car dealers. Offline Mode (patches/offline_mode.S)
 * reads DEALERS_FILE every time a dealer opens. When there is none it takes the
 * list in the patch (tools/dealers.py), and writes it to that file.
 *
 * GT7 reaches /data only when somebody puts it into its folder, as ShadowMountPlus
 * does since 1.7 beta 4, when it was loaded before GT7. Without that it has the
 * list in the patch, from memory, and a list the player changed is copied to
 * where GT7 always gets: DEALERS_COPY. */
#pragma once
#include <stddef.h>
#ifndef DEALERS_FILE
#define DEALERS_FILE "/data/gt7offline/shop_catalog_1710.json"
#endif
#ifndef DEALERS_SANDBOX
#define DEALERS_SANDBOX "/mnt/sandbox"
#endif
#define DEALERS_COPY_FOLDER "/download0" /* as GT7 sees it */
#define DEALERS_COPY DEALERS_COPY_FOLDER "/shop_catalog_1710.json"

/* A start of GT7 begins: what is known of the one before is dropped. */
void dealers_forget(void);
/* Before GT7 runs, with Offline Mode or without: takes away a file that GT7
 * must not read. That is the list of GT7Patcher with its cheaper prices, and a
 * broken one, which is kept beside it (.invalid). A list the player changed
 * stays. Returns what was done, for the log, or NULL. */
const char *dealers_prepare(int offline_mode);
/* Once a second: sees after a start if GT7 reaches the file, and gives it the
 * player's list when it does not. Returns what came out, once for each start,
 * for the log, else NULL. lost: the player's list did not get there. */
const char *dealers_look(int *lost);
/* For the report, with the file as it is now. */
void dealers_report(char *out, size_t size);
