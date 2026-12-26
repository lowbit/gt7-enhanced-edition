/* SPDX-License-Identifier: GPL-3.0-only
 *
 * The SDK's kernel access on the host, with the two properties that matter:
 * the address and the data go through one shared pipe in two steps, and reading
 * another process swaps the rights of the whole payload. It counts every moment
 * at which two threads are in it. "Physical memory" is one block; each process
 * has 1 GB of it, mapped with a real page table.
 */
#include "fake_sdk.h"
#include <dlfcn.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <sys/mman.h>
#include <sys/ptrace.h>
#include <sys/syscall.h>
#include "../src/kstuff.h"
#include <ps5/kernel.h>
#include <ps5/mdbg.h>
#include <sys/sysctl.h>
#include <sys/user.h>

#define GB (1ULL << 30)
#define OWN_AUTHID 0x1111111111111111ULL

atomic_uint fake_overlaps, fake_bad_rights;
atomic_int fake_rights_fail, fake_fail_after_attach, fake_stopped;
atomic_int fake_walks_fail, fake_walks_silent;
atomic_int fake_shell_pid = SHELL_PID, fake_shell_silent, fake_game_silent, fake_locks_fail, fake_no_kstuff, fake_lock_noise, fake_lock_calls;
uintptr_t fake_watched[2];
atomic_uint fake_watched_reads;
uintptr_t fake_kept[2];
atomic_int fake_kept_reads;
atomic_uint fake_kept_gives, fake_kept_takes, fake_direct, fake_reads;
void (*fake_shell_written)(uintptr_t);
atomic_int fake_game_pid, fake_write_fails, fake_write_fails_from, fake_writes;

static atomic_int inside;
static uint8_t *physical; /* page tables in the first GB, then ShellCore, GT7 */
static uint64_t authid = OWN_AUTHID;
static uint8_t caps[16] = {1, 2, 3};
static const uint8_t own_caps[16] = {1, 2, 3};

/* The module entry as engine.c reads it. */
typedef struct
{
    uintptr_t next, path, unknown0[2];
    unsigned refcount;
    uintptr_t handle, mapbase, mapsize, rest[32];
} FakeModule;
static struct
{
    uint8_t proc[0x400], vmspace[0x400];
    uintptr_t modules;
} process[2];
static FakeModule module[2];
#define PAGE 0x4000u
static atomic_uchar page_rights[2][GB / PAGE], page_locked[2][GB / PAGE];
static char module_path[2][256];

static void enter(void)
{
    if (atomic_fetch_add(&inside, 1))
        atomic_fetch_add(&fake_overlaps, 1);
    sched_yield();
}
static int leave(int result)
{
    sched_yield();
    atomic_fetch_sub(&inside, 1);
    return result;
}

static int slot_of(int pid)
{
    return pid && pid == atomic_load(&fake_shell_pid) ? 0 : pid && pid == atomic_load(&fake_game_pid) ? 1 : -1;
}
uint8_t *fake_memory(int pid, uintptr_t address)
{
    return physical + (pid == SHELL_PID || pid == atomic_load(&fake_shell_pid) ? GB : 2 * GB) + address;
}
void fake_module(int index, const char *path, uintptr_t handle, uintptr_t base, uintptr_t size)
{
    snprintf(module_path[index], sizeof(module_path[index]), "%s", path);
    module[index].path = (uintptr_t)module_path[index];
    module[index].handle = handle;
    module[index].mapbase = base;
    module[index].mapsize = size;
}
void fake_start(void)
{
    physical = mmap(NULL, 3 * GB, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    if (physical == MAP_FAILED)
        abort();
    for (uint64_t i = 0; i < 2; i++)
    {
        uint64_t top = 0x10000 + i * 0x2000, next = top + 0x1000, first = next | 1, page = (i + 1) * GB | 129;
        uint64_t paging[2] = {(uint64_t)physical + top, top};
        memcpy(physical + top, &first, 8);
        memcpy(physical + next, &page, 8);
        uintptr_t vmspace = (uintptr_t)process[i].vmspace, list = (uintptr_t)&process[i].modules;
        memcpy(process[i].proc + KERNEL_OFFSET_PROC_P_VMSPACE, &vmspace, 8);
        memcpy(process[i].proc + 0x3e8, &list, 8);
        memcpy(process[i].vmspace + 0x2e8 + 32, paging, sizeof(paging));
    }
    process[1].modules = (uintptr_t)&module[0];
    module[0].next = (uintptr_t)&module[1];
}
int fake_rights_ok(void)
{
    return authid == OWN_AUTHID && !memcmp(caps, own_caps, sizeof(caps));
}

static void touched(intptr_t address)
{
    uint64_t at = (uint64_t)address - (uint64_t)physical;
    if ((at >= 2 * GB && at < 3 * GB) || (at >= 0x12000 && at < 0x14000))
        atomic_fetch_add(&fake_direct, 1);
}
uint32_t fake_firmware = 0x13000000;
uint32_t kernel_get_fw_version(void) { return fake_firmware; }
int32_t kernel_copyin(const void *from, intptr_t to, size_t size)
{
    enter();
    touched(to);
    int n = atomic_fetch_add(&fake_writes, 1) + 1, from_n = atomic_load(&fake_write_fails_from);
    if ((from_n && n >= from_n) || n == atomic_load(&fake_write_fails))
        return leave(-1);
    memcpy((void *)to, from, size);
    uint64_t at = (uint64_t)to - (uint64_t)physical;
    if (fake_shell_written && at >= GB && at < 2 * GB)
        fake_shell_written(at - GB);
    return leave(0);
}
int32_t kernel_copyout(intptr_t from, void *to, size_t size)
{
    enter();
    touched(from);
    memcpy(to, (void *)from, size);
    return leave(0);
}
void fake_unlocked_copyout(intptr_t from, void *to, size_t size) { kernel_copyout(from, to, size); }
uint64_t kernel_getlong(intptr_t address)
{
    uint64_t value;
    enter();
    touched(address);
    memcpy(&value, (void *)address, 8);
    leave(0);
    return value;
}
intptr_t kernel_get_proc(pid_t pid)
{
    enter();
    int slot = slot_of(pid);
    leave(0);
    return slot < 0 ? 0 : (intptr_t)process[slot].proc;
}
void fake_rights_reset(void)
{
    for (size_t i = 0; i < GB / PAGE; i++)
    {
        atomic_store(&page_rights[1][i], 5);
        atomic_store(&page_locked[1][i], 0);
    }
}
void fake_shell_module(void *entry) { process[0].modules = (uintptr_t)entry; }
void fake_shell_reset(void)
{
    for (size_t i = 0; i < GB / PAGE; i++)
    {
        atomic_store(&page_rights[0][i], 1);
        atomic_store(&page_locked[0][i], 0);
    }
}
int fake_locked(int pid, uintptr_t address) { return atomic_load(&page_locked[pid == atomic_load(&fake_shell_pid) ? 0 : 1][address / PAGE]); }
int kstuff_remote_syscall(pid_t pid, int number, const uint64_t arguments[6], uint64_t *result)
{
    enter();
    int slot = slot_of(pid), left = atomic_load(&fake_locks_fail);
    if (atomic_load(&fake_no_kstuff) || number != SYS_mlock || (arguments[0] | arguments[1]) % PAGE || !arguments[1])
        return leave(-1);
    atomic_fetch_add(&fake_lock_calls, 1);
    if (left > 0)
        atomic_fetch_sub(&fake_locks_fail, 1);
    if (left || slot < 0)
        return leave(12);
    for (uint64_t at = arguments[0]; at < arguments[0] + arguments[1]; at += PAGE)
        atomic_store(&page_locked[slot][at / PAGE], 1);
    *result = atomic_load(&fake_lock_noise) ? (uint64_t)atomic_fetch_sub(&fake_lock_noise, 1) : 0;
    return leave(0);
}
int fake_rights(int pid, uintptr_t address) { return atomic_load(&page_rights[pid == atomic_load(&fake_shell_pid) ? 0 : 1][address / PAGE]); }
/* The SDK follows the map while the process may be changing it. */
static int walk(pid_t pid)
{
    int left = atomic_load(&fake_walks_fail);
    if (left > 0)
        atomic_fetch_sub(&fake_walks_fail, 1);
    return left ? -1 : slot_of(pid);
}
int kernel_get_vmem_protection(pid_t pid, intptr_t address, size_t size)
{
    enter();
    int slot = walk(pid), all = -1;
    for (uintptr_t at = (uintptr_t)address & ~(uintptr_t)(PAGE - 1); slot >= 0 && at < (uintptr_t)address + size; at += PAGE)
    {
        int one = atomic_load(&page_rights[slot][at / PAGE]);
        if (all >= 0 && (all & one) != all)
            return leave(-1);
        all = all < 0 ? one : all;
    }
    return leave(all);
}
int kernel_mprotect(pid_t pid, intptr_t address, size_t size, int protection)
{
    enter();
    int slot = walk(pid);
    if (slot < 0)
        return leave(-1);
    if (atomic_load(&fake_walks_silent))
    {
        atomic_fetch_sub(&fake_walks_silent, 1);
        return leave(0);
    }
    for (uintptr_t at = (uintptr_t)address & ~(uintptr_t)(PAGE - 1); at < (uintptr_t)address + size; at += PAGE)
        atomic_store(&page_rights[slot][at / PAGE], (unsigned char)protection);
    return leave(0);
}
intptr_t kernel_dynlib_dlsym(pid_t pid, uint32_t library, const char *name)
{
    (void)library;
    (void)name;
    enter();
    leave(0);
    return slot_of(pid) < 0 ? 0 : 0x1000;
}
uint64_t kernel_get_ucred_authid(pid_t pid)
{
    (void)pid;
    enter();
    uint64_t value = authid;
    leave(0);
    return value;
}
static int rights_fail(void)
{
    if (!atomic_load(&fake_rights_fail))
        return 0;
    atomic_fetch_sub(&fake_rights_fail, 1);
    return 1;
}
int32_t kernel_set_ucred_authid(pid_t pid, uint64_t value)
{
    (void)pid;
    enter();
    if (rights_fail())
        return leave(-1);
    authid = value;
    return leave(0);
}
int32_t kernel_get_ucred_caps(pid_t pid, uint8_t out[16])
{
    (void)pid;
    enter();
    memcpy(out, caps, 16);
    return leave(0);
}
int32_t kernel_set_ucred_caps(pid_t pid, const uint8_t in[16])
{
    (void)pid;
    enter();
    if (rights_fail())
        return leave(-1);
    memcpy(caps, in, 16);
    return leave(0);
}
uintptr_t fake_unreadable;
int mdbg_copyout(pid_t pid, intptr_t from, void *to, size_t size)
{
    enter();
    uint64_t before = authid;
    uint8_t before_caps[16];
    memcpy(before_caps, caps, 16);
    authid = 0x4800000000000006ULL;
    memset(caps, 0xff, 16);
    sched_yield();
    int slot = slot_of(pid), ok = slot >= 0 && (slot || !atomic_load(&fake_shell_silent)) && from > 0 && (uint64_t)from + size < GB;
    if (slot > 0 && (uintptr_t)from >= fake_watched[0] && (uintptr_t)from < fake_watched[1])
        atomic_fetch_add(&fake_watched_reads, 1);
    if (ok && slot && atomic_load(&fake_game_silent))
        ok = atomic_load(&fake_game_silent) > 1 && atomic_fetch_sub(&fake_game_silent, 1);
    if (slot > 0 && (uintptr_t)from == fake_unreadable)
        ok = 0;
    if (slot > 0)
        atomic_fetch_add(&fake_reads, 1);
    if (ok && slot && (uintptr_t)from < fake_kept[1] && (uintptr_t)from + size > fake_kept[0] && atomic_load(&fake_kept_reads))
    {
        if (atomic_load(&fake_kept_reads) > 0)
            atomic_fetch_sub(&fake_kept_reads, 1);
        if (atomic_load(&fake_kept_takes))
            nanosleep(&(struct timespec){.tv_nsec = (long)atomic_load(&fake_kept_takes) * 1000}, NULL);
        if (size > atomic_load(&fake_kept_gives))
            size = atomic_load(&fake_kept_gives);
    }
    if (ok)
        memcpy(to, fake_memory(slot ? pid : SHELL_PID, (uintptr_t)from), size);
    sched_yield();
    authid = before;
    memcpy(caps, before_caps, 16);
    return leave(ok ? 0 : -1);
}
/* The debugger's call wants the debugger's rights and nobody else around. */
long __wrap_ptrace(int request, ...)
{
    enter();
    if (authid != 0x4800000000010003ULL || caps[15] != 0xff)
        atomic_fetch_add(&fake_bad_rights, 1);
    atomic_store(&fake_stopped, request == PT_ATTACH);
    if (request == PT_ATTACH)
        atomic_store(&fake_rights_fail, atomic_exchange(&fake_fail_after_attach, 0));
    return leave(0);
}

int sysctl(const int *name, unsigned count, void *out, size_t *size, const void *in, size_t in_size)
{
    (void)name;
    (void)count;
    (void)in;
    (void)in_size;
    int shell = atomic_load(&fake_shell_pid); /* without one its place is somebody else's */
    struct kinfo_proc list[2] = {{sizeof(list[0]), shell ? shell : 1, "init", ""}, {sizeof(list[0]), atomic_load(&fake_game_pid), "eboot.bin", ""}};
    if (shell)
        strcpy(list[0].ki_comm, "SceShellCore");
    size_t need = list[1].ki_pid ? sizeof(list) : sizeof(list[0]);
    if (out && *size < need)
        return -1;
    if (out)
        memcpy(out, list, need);
    *size = out ? need : sizeof(list);
    return 0;
}
