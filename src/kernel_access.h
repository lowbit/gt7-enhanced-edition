/* SPDX-License-Identifier: GPL-3.0-only
 *
 * One user at a time for the SDK's kernel access. kernel_*, mdbg_* and the
 * SDK's dlopen/dlsym share one pipe: the kernel address goes in with one call,
 * the data follows with the next. Two threads at once write to each other's
 * address, which can panic the console. mdbg_* also changes the rights of the
 * whole process for a moment.
 *
 * The build turns every such call in the payload's own object files into the
 * locked_ function of kernel_access.c (KERNEL_CALLS in the Makefile), so a
 * single call needs no lock of its own. Take the lock around calls that belong
 * together. The SDK's own calls stay as they are: its start code makes them
 * before pthread_self and the others are there, and what it does inside a
 * function we call is under our lock already.
 * tools/check_kernel_calls.py stops the build at a call that is not covered and
 * at a start code that reaches the lock.
 *
 * Order: this lock is the innermost one. Whoever holds it takes no other lock
 * of the payload, does not wait and does not copy files: a launch of GT7 waits
 * for it.
 */
#pragma once
#include <stdint.h>
#include <sys/types.h>

/* Recursive. 0, or -1 when another thread did not let go for 5 seconds: the
 * console hangs in one of its calls (seen when GT7 crashes during a read). From
 * then on it answers at once, until that call returns. */
int sdk_lock(void);
int sdk_lock_within(unsigned milliseconds);
void sdk_unlock(void);
/* Does a call hang right now? */
int sdk_hangs(void);
/* Does this thread hold the lock? */
int sdk_locked(void);

/* Other rights for the whole process, with the lock held until they are given
 * back. caps is added to the capabilities. Not nested. 0, or -1 with nothing
 * taken. rights_restore returns -1 when the old rights could not be set; that
 * goes to startup.log, and the next rights_restore sets them. */
int rights_raise(uint64_t authid, const uint8_t caps[16]);
int rights_restore(void);

/* ptrace with the rights of a debugger, and its result. */
int sdk_ptrace(int request, pid_t pid);

/* The pages of another process that hold these bytes stay in memory (mlock).
 * What we write goes past the kernel's bookkeeping: a page that is not locked
 * counts as unchanged, can be dropped when memory is short, and comes back from
 * its file with the old bytes. Lock first, then write. 0, the error the PS5
 * gave, or -1 when kstuff, which does it for us, does not answer. */
int sdk_lock_memory(pid_t pid, uintptr_t address, size_t size);
