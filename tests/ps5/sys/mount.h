/* SPDX-License-Identifier: GPL-3.0-only */
/* Host stand-in: the test that uses it has its own getfsstat. */
#pragma once
#define MNT_NOWAIT 2
struct statfs
{
    char f_fstypename[16], f_mntfromname[1024], f_mntonname[1024];
};
int getfsstat(struct statfs *list, long size, int flags);
