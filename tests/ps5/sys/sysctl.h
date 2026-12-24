/* SPDX-License-Identifier: GPL-3.0-only */
/* Host stand-in, see tests/fake_sdk.c. */
#pragma once
#include <stddef.h>
#define CTL_KERN 1
#define KERN_PROC 14
#define KERN_PROC_PROC 8
int sysctl(const int *name, unsigned count, void *out, size_t *size, const void *in, size_t in_size);
