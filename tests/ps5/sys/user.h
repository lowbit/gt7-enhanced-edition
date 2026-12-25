/* SPDX-License-Identifier: GPL-3.0-only */
/* Host stand-in, see tests/fake_sdk.c. */
#pragma once
#include <sys/types.h>
struct kinfo_proc
{
    int ki_structsize;
    pid_t ki_pid;
    char ki_comm[20], ki_tdname[20];
};
