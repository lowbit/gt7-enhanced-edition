/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include <stdint.h>
#include <sys/types.h>

/* One system call in the name of another process, done by kstuff. The process is
 * not stopped and nobody debugs it. 0 with its result, the error of the call,
 * or -1 when kstuff does not answer: not loaded, or paused (ShadowMountPlus can
 * pause it while a game runs). */
int kstuff_remote_syscall(pid_t pid, int number, const uint64_t arguments[6], uint64_t *result);
