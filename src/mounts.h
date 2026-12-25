/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include <stdlib.h>
#include <sys/param.h>
#include <sys/mount.h>

/* The console's mount list, malloc'd. Returns the count, or -1. */
static inline int mount_list(struct statfs **out)
{
    int n = getfsstat(NULL, 0, MNT_NOWAIT);
    if (n < 0)
        return -1;
    size_t size = ((size_t)n + 16) * sizeof(struct statfs);
    *out = malloc(size);
    if (!*out)
        return -1;
    n = getfsstat(*out, (long)size, MNT_NOWAIT);
    if (n < 0)
        free(*out);
    return n;
}
