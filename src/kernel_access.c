/* SPDX-License-Identifier: GPL-3.0-only */
#include "kernel_access.h"

#include <dlfcn.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include <sys/ptrace.h>
#include <sys/syscall.h>
#include <unistd.h>

#include <ps5/kernel.h>
#include <ps5/mdbg.h>

#include "kstuff.h"
#include "paths.h"

#define LOCK_WAIT 5000 /* ms; the launch hook in ShellCore waits 10 s */
#define DEBUGGER_AUTHID 0x4800000000010003ULL

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static _Atomic uintptr_t owner; /* 0 is nobody */
static unsigned depth;          /* the owner's */
static atomic_int hangs;

int sdk_locked(void)
{
    return atomic_load(&owner) == (uintptr_t)pthread_self();
}

int sdk_lock_within(unsigned milliseconds)
{
    if (sdk_locked())
    {
        depth++;
        return 0;
    }
    /* Sleeps are counted instead of the clock: it jumps after rest mode. */
    for (unsigned waited = 0; pthread_mutex_trylock(&lock); waited++)
    {
        if (waited >= milliseconds)
            return -1;
        usleep(1000);
    }
    atomic_store(&owner, (uintptr_t)pthread_self());
    atomic_store(&hangs, 0);
    depth = 1;
    return 0;
}

int sdk_lock(void)
{
    if (!sdk_lock_within(sdk_hangs() ? 0 : LOCK_WAIT))
        return 0;
    atomic_store(&hangs, 1);
    return -1;
}

void sdk_unlock(void)
{
    if (--depth)
        return;
    atomic_store(&owner, 0);
    pthread_mutex_unlock(&lock);
}

int sdk_hangs(void)
{
    return atomic_load(&hangs);
}

/* Rights */

/* To be given back; own_authid is 0 when they are. */
static uint64_t own_authid;
static uint8_t own_caps[16];
static int raised;

static int set_own_rights(void)
{
    pid_t self = getpid();
    for (int i = 0; i < 3; i++)
    {
        int authid = kernel_set_ucred_authid(self, own_authid);
        if (!kernel_set_ucred_caps(self, own_caps) && !authid)
            return 0;
    }
    return -1;
}

int rights_raise(uint64_t authid, const uint8_t caps[16])
{
    pid_t self = getpid();
    uint8_t all[16];
    uint64_t before;
    if (sdk_lock())
        return -1;
    /* When they could not be given back the last time, the present ones are not ours. */
    if (raised || (!own_authid && (!(before = kernel_get_ucred_authid(self)) || kernel_get_ucred_caps(self, own_caps))))
    {
        sdk_unlock();
        return -1;
    }
    if (!own_authid)
        own_authid = before;
    raised = 1;
    for (int i = 0; i < 16; i++)
        all[i] = own_caps[i] | caps[i];
    if (!kernel_set_ucred_authid(self, authid) && !kernel_set_ucred_caps(self, all))
        return 0;
    rights_restore();
    return -1;
}

int rights_restore(void)
{
    int rc = set_own_rights();
    raised = 0;
    if (!rc)
        own_authid = 0;
    sdk_unlock();
    FILE *log = rc ? fopen(DATA_DIR "/startup.log", "a") : NULL;
    if (log)
    {
        fputs("Rights: could not be given back, tried again at the next change\n", log);
        fclose(log);
    }
    return rc;
}

int sdk_ptrace(int request, pid_t pid)
{
    uint8_t all[16];
    memset(all, 0xff, sizeof(all));
    if (rights_raise(DEBUGGER_AUTHID, all))
        return -1;
    int rc = (int)ptrace(request, pid, NULL, 0);
    /* Only what ptrace did counts: a process it stopped must be let go again. */
    rights_restore();
    return rc;
}

int sdk_lock_memory(pid_t pid, uintptr_t address, size_t size)
{
    const uint64_t page = 0x4000, start = address & ~(page - 1);
    const uint64_t arguments[6] = {start, ((address + size + page - 1) & ~(page - 1)) - start};
    uint64_t result = 1;
    int rc = 0;
    if (sdk_lock())
        return -1;
    /* A refusal is an error. No error and a number: kstuff read the result of a
     * call of the process's own, or it was paused since it was asked whether it
     * is there. Asked again, as a second lock changes nothing. */
    for (int i = 0; i < 2 && !rc && result; i++)
        rc = kstuff_remote_syscall(pid, SYS_mlock, arguments, &result);
    sdk_unlock();
    return rc ? rc : result ? -1 : 0;
}

/* What the payload's calls go to; the names are changed in the object files. */

#define LOCKED(type, name, busy, parameters, arguments) \
    type locked_##name parameters;                      \
    type locked_##name parameters                       \
    {                                                   \
        if (sdk_lock())                                 \
            return busy;                                \
        type result = name arguments;                   \
        sdk_unlock();                                   \
        return result;                                  \
    }

LOCKED(int32_t, kernel_copyin, -1, (const void *from, intptr_t to, size_t size), (from, to, size))
LOCKED(int32_t, kernel_copyout, -1, (intptr_t from, void *to, size_t size), (from, to, size))
LOCKED(uint64_t, kernel_getlong, 0, (intptr_t address), (address))
LOCKED(intptr_t, kernel_get_proc, 0, (pid_t pid), (pid))
LOCKED(int, kernel_get_vmem_protection, -1, (pid_t pid, intptr_t address, size_t size), (pid, address, size))
LOCKED(int, kernel_mprotect, -1, (pid_t pid, intptr_t address, size_t size, int protection), (pid, address, size, protection))
LOCKED(intptr_t, kernel_dynlib_dlsym, 0, (pid_t pid, uint32_t library, const char *name), (pid, library, name))
LOCKED(int, mdbg_copyout, -1, (pid_t pid, intptr_t from, void *to, size_t size), (pid, from, to, size))
LOCKED(void *, dlopen, NULL, (const char *path, int mode), (path, mode))
LOCKED(void *, dlsym, NULL, (void *library, const char *name), (library, name))
