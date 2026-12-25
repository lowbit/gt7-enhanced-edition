/* SPDX-License-Identifier: GPL-3.0-only
 * An eboot.bin of GT7 that is not in the game itself. ShadowMountPlus and
 * Kraken Mount lay the files of <folder>/backports/<title ID> over a game while
 * it starts. A PS5 on 10.20 switched itself off at every start of GT7 with the
 * CLEAN eboot.bin there, over a changed package, and Offline Mode on; with the
 * same file built into the package all was well (gt7patcher issue 7). On 13.60
 * a player has run the first arrangement without trouble. What makes the
 * difference is not known. So:
 * - below OVERLAY_FIRMWARE any eboot.bin there keeps the patches out, and nobody
 *   touches GT7 at all;
 * - from there on only a changed one does. It can hold an old offline patch, which
 *   works by itself: so GT7 is looked at as at every start (apply_gt7 in engine.c),
 *   and closed when it does not fit. */
#pragma once
#include <stddef.h>

/* Who asks, and how long that one can wait. */
enum
{
    OVERLAY_LAUNCH, /* a start of GT7: 5 seconds */
    OVERLAY_PAGE,   /* the page gives up after 15 seconds: 10 */
    OVERLAY_START   /* the payload's own start: 30 */
};

#define OVERLAY_FIRMWARE 0x1300
/* where: a name of the place, one of those in overlay.c */
#define OVERLAY_ANY(where) "GT7's eboot.bin is in a backports folder (" where "). With patches the PS5 can switch off on this firmware. Put it into the game itself"
#define OVERLAY_CHANGED(where) "A backports folder (" where ") has an eboot.bin that GT7 EE does not know, so nothing goes in. Take it out or put the clean one there"
#define OVERLAY_SLOW "A drive took too long to answer, so a backports folder on it could not be checked. Close GT7 and wait a moment before the next start"

/* Is it a firmware on which any eboot.bin there counts? One that is not known is. */
int overlay_any_counts(void);
/* The folders with games in it that the two payloads search, the player's own ones, too: 1 as soon as look() says 1. usb: bit n for /mnt/usbn, bit 8 for /mnt/ext0. */
int overlay_roots(unsigned usb, int (*look)(const char *root, int place, void *to), void *to);

/* What keeps the patches out for this title ID: one of the texts above, NULL
 * when nothing does. id has to last as long as the payload. Remembers what it
 * found. A file is read once, as long as it stays the same.
 * After the time for that asker the answer is OVERLAY_SLOW. A start of GT7 leaves
 * out USB drives, extended storage too, that were looked at before, which can be
 * asleep, but not below OVERLAY_FIRMWARE. */
const char *overlay_look(const char *id, int who);
/* As the last look found it; looks again once that file is gone or another one.
 * Cheap enough for every look of the page. */
const char *overlay_known(const char *id);
/* For the report: none, or what it is and on which kind of drive. */
void overlay_report(char *out, size_t size);
