/* SPDX-License-Identifier: GPL-3.0-only
 *
 * Save images are mounted the way earthonion's Garlic SaveMgr does it: the
 * image keeps its sealed key at 0x800, /dev/pfsmgr unseals it, and
 * sceFsMountSaveData mounts the image with it. Mounting straight from
 * savedata_prospero fails, so only copies under DATA_DIR are mounted.
 */
#pragma once

/* The rights to open saves, for the whole process. They hold the lock of
 * kernel_access.h, so take them for single calls only (open, rename, mount) and
 * never for a copy: what is open can be read and written without them. begin
 * returns 0, or -1 with nothing taken. */
int save_rights_begin(void);
void save_rights_end(void);

/* Mount a copied image on MNT_DIR. ready() is asked right before, with the
 * rights taken; nonzero stops. */
int save_mount(const char *image, int (*ready)(void));
/* 0, or -1 when the image is still mounted: what was written may not be in the
 * file yet, and nothing else can be mounted. */
int save_unmount(void);

/* Unmount what a payload that was killed left on MNT_DIR. */
void save_unmount_stale(void);

/* Does the console still have GT7's folders or its offline save mounted?
 * 1 yes, 0 no, -1 unknown. */
int save_in_use(void);
