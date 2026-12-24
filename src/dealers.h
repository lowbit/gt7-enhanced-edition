/* SPDX-License-Identifier: GPL-3.0-only
 * The list of the used and legend car dealers. Offline Mode writes the one in
 * patches/offline_mode.S (tools/dealers.py) to this file when there is none,
 * and reads the file every time a dealer opens. */
#pragma once
#ifndef DEALERS_FILE
#define DEALERS_FILE "/data/gt7offline/shop_catalog_1710.json"
#endif

/* Before GT7 runs: takes away a file that GT7 must not read, so that it writes
 * its list anew. That is the list of GT7Patcher with its cheaper prices, and a
 * broken one, which is kept beside it (.invalid): GT7 would show empty dealers
 * for as long as it is there. A list the player changed stays. Returns what was
 * done, for the log, or NULL. */
const char *dealers_prepare(void);
