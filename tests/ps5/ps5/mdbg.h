/* SPDX-License-Identifier: GPL-3.0-only */
/* Host stand-in for the SDK's header, see tests/fake_sdk.c. */
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>
int mdbg_copyout(pid_t pid, intptr_t from, void *to, size_t size);
