/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>

#define GAME_BASE 0x400000ULL
#define SHELL_PID 10 /* the first ShellCore */

extern atomic_uint fake_overlaps;  /* two users of the kernel access at once */
extern atomic_uint fake_bad_rights; /* called with rights that were not expected */
extern atomic_int fake_rights_fail; /* so many next changes of the rights fail */
extern atomic_int fake_fail_after_attach; /* they do right after the debugger stopped ShellCore */
extern atomic_int fake_stopped;    /* ShellCore, by the debugger */
extern atomic_int fake_game_pid;   /* 0: GT7 is closed */
extern atomic_int fake_write_fails, fake_write_fails_from, fake_writes; /* that write, that one and all later ones */

extern atomic_int fake_walks_fail;  /* so many next walks through a memory map end early, -1: all */
extern atomic_int fake_walks_silent; /* so many next changes of rights do nothing and say 0 */

extern atomic_int fake_shell_pid;    /* 0: there is none */
extern atomic_int fake_shell_silent; /* ShellCore's memory cannot be read */
extern uintptr_t fake_unreadable;    /* the one address of GT7 that never can be read, 0: none */
extern atomic_int fake_game_silent;  /* so many of the next small reads of GT7 work, then none; 0: all do */
extern uintptr_t fake_kept[2];       /* from, to: memory of GT7 that the console keeps back: reading it says 0 and brings nothing */
extern atomic_int fake_kept_reads;   /* so many of the next reads there, -1: all */
extern atomic_uint fake_kept_gives;  /* the first bytes that come all the same */
extern atomic_uint fake_kept_takes;  /* us for each of these reads */
extern atomic_uint fake_direct;      /* touches of GT7's memory, or of its page table, past the debugger's call */
extern atomic_uint fake_reads;       /* by the debugger's call, of GT7 */
extern uintptr_t fake_watched[2];       /* from, to: small reads of GT7 in there are counted */
extern atomic_uint fake_watched_reads;
extern atomic_int fake_locks_fail;   /* so many next mlocks are refused, -1: all */
extern atomic_int fake_no_kstuff;
extern atomic_int fake_lock_noise;   /* so many next mlocks work, with a result that is not theirs */
extern atomic_int fake_lock_calls;
/* After every write to ShellCore, with its address there. */
extern void (*fake_shell_written)(uintptr_t address);

extern uint32_t fake_firmware;
void fake_start(void);
/* ShellCore's list of modules has this one entry (a Module of engine.c). */
void fake_shell_module(void *entry);
/* Is this page kept in memory? A new process has none. */
int fake_locked(int pid, uintptr_t address);
void fake_shell_reset(void);
/* All of GT7's pages as at its start: read and execute, not locked. */
void fake_rights_reset(void);
/* Of the page at an address. */
int fake_rights(int pid, uintptr_t address);
/* The memory of a process, at its virtual address. */
uint8_t *fake_memory(int pid, uintptr_t address);
void fake_module(int index, const char *path, uintptr_t handle, uintptr_t base, uintptr_t size);
/* kernel_copyout as the SDK has it: the build does not put the lock around this one. */
void fake_unlocked_copyout(intptr_t from, void *to, size_t size);
/* Are the payload's rights its own again? */
int fake_rights_ok(void);
