/* SPDX-License-Identifier: GPL-3.0-only
 * GT7-only launch engine. The physical copy method was adapted and
 * substantially modified from Apache-2.0 ps-patch-system/shared/proc_rw.c
 * (illusionyy and contributors).
 * FW12.40 icon registration offsets follow GPL-3.0 ShadowMountPlus.
 */
#include "engine.h"
#include "config.h"
#include "notify.h"
#include "career_start.h"
#include "dealers.h"
#include "hook_blob.h"
#include "icon.h"
#include "kernel_access.h"
#include "live_bridge.h"
#include "hud_tree.h"
#include "live_blob.h"
#include "overlay.h"
#include "paths.h"
#include "title.h"
#include "wheel_patch.h"
#include <ps5/kernel.h>
#include <ps5/mdbg.h>
#include <sys/sysctl.h>
#include <sys/user.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/stat.h>
#include <sys/mman.h>
#include <sys/ptrace.h>
#include <sys/wait.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <signal.h>
#include <time.h>
#include <errno.h>
#include <dlfcn.h>
typedef struct
{
    uint32_t app_id;
    uint64_t unknown1;
    char title_id[10];
    uint32_t apptype;
    char unknown2[0x36];
} AppInfo;
typedef struct __attribute__((packed))
{
    int pid;
    unsigned char final_attempt;
} PatchRequest;
extern int sceKernelGetAppInfo(pid_t, AppInfo *);
extern int sceSystemServiceKillApp(int app_id, int how, int reason, int core_dump);
extern int sceShellCoreUtilGetAppLaunchedParamString(uint32_t, const char *, char *, size_t);
extern int sceUserServiceInitialize(void *);
extern int sceUserServiceGetForegroundUser(uint32_t *);
typedef struct
{
    uint32_t structsize, user_id, app_opt;
    uint64_t crash_report;
    uint32_t check_flag;
} Gt7LaunchContext;
extern int sceSystemServiceLaunchApp(const char *, const char **, Gt7LaunchContext *);
/* SDK-private dynlib layout, same as ps-patch-system/shared/dynlib.h. */
typedef struct
{
    uintptr_t next, path, unknown0[2];
    unsigned refcount;
    uintptr_t handle;
    uintptr_t mapbase, mapsize, textsize, database, datasize, unknown1, unknown1size;
    uintptr_t entry, unknown2, vaddrbase;
    unsigned tlsindex;
    uintptr_t tlsinit, tlsinitsize, tlssize, tlsoffset, tlsalign, pltgot, unknown3[6];
    uintptr_t init, fini, eh_frame_hdr, eh_frame_hdr_size, eh_frame, eh_frame_size;
} Module;
static pid_t shell = -1;
static Module module;
static uintptr_t slot, original;
static _Atomic uintptr_t bridge;
static int service = -1;
static atomic_int active;  /* started: the service runs and hook_watch keeps the hook in */
static atomic_int damaged; /* ShellCore's code could not be put back (stopped_swap) */
static int user_service_ready;
static atomic_int live;   /* the launch hook reaches patch_service */
static atomic_int ending; /* patch_service is to end */
static atomic_uint launch_requests;
static atomic_int launch_pid;
static atomic_int launch_stage;
static pthread_t thread, watch;
static unsigned char expected_bridge[sizeof(hook_blob)];
static const char *state_root = DATA_DIR;
#define SERVICE_PORT 7211 /* also in hook.c */
enum
{
    LAUNCH_NONE,
    LAUNCH_REQUESTED,
    LAUNCH_NOT_GT7,
    LAUNCH_VERSION,
    LAUNCH_MODULE,
    LAUNCH_CONFIG,
    LAUNCH_PREPARE,
    LAUNCH_PATCH,
    LAUNCH_LIVE,
    LAUNCH_RUNTIME,
    LAUNCH_APPLIED,
    LAUNCH_UNCHANGED,
    LAUNCH_CLOSED,
    LAUNCH_OTHER_COPY,
    LAUNCH_OVERLAID,
    LAUNCH_CHANGED,
    LAUNCH_UNSEEN,
    LAUNCH_LOCKED
};
/* What did not go in at the last launch, "" when everything did. */
static pthread_mutex_t launch_failure_lock = PTHREAD_MUTEX_INITIALIZER;
static char launch_failure[PATCH_FAILURE_SIZE];
static void set_launch_failure(const char *text)
{
    pthread_mutex_lock(&launch_failure_lock);
    snprintf(launch_failure, sizeof(launch_failure), "%s", text);
    pthread_mutex_unlock(&launch_failure_lock);
}
/* What the check found at the last launch, for the report. */
static LaunchCheck launch_check;
static void set_launch_check(const LaunchCheck *check)
{
    pthread_mutex_lock(&launch_failure_lock);
    launch_check = *check;
    pthread_mutex_unlock(&launch_failure_lock);
}
void gt7_engine_launch_check(LaunchCheck *out)
{
    pthread_mutex_lock(&launch_failure_lock);
    *out = launch_check;
    pthread_mutex_unlock(&launch_failure_lock);
}
static const char *const launch_stages[] = {
    "waiting for a launch request", "launch request received", "not GT7",
    "unsupported game version", "game module unavailable", "saved configuration unavailable",
    "patch generation failed", "patch write failed", "runtime loader install failed",
    "installing split wheel offsets",
    "saved patches applied", "all patches disabled", "closed: patches only in part",
    "the other copy of GT7", "a backports folder keeps the patches out",
    STAGE_CHANGED, "closed: a drive did not answer",
    "GT7 is locked by the PS5"};
static unsigned firmware_version(void);
/* The public TitleDir registration entry point is available before firmware
 * 12.  On 12+ AppInstallAll must be bridged to ShellCore's internal TitleDir
 * handler.  These verified RVAs are from ShadowMountPlus's generated
 * per-firmware table. Keep the firmware exact: similar
 * ShellCore revisions can move the cave or dispatcher by a few hundred bytes. */
typedef struct
{
    unsigned firmware;
    uintptr_t title_dir, install_all, smp_cave;
} IconProfile;
static const IconProfile icon_profiles[] = {
    {0x1200, 0x2e0050, 0x2dd100, 0x1886360}, /* 12.00 */
    {0x1202, 0x2e0050, 0x2dd100, 0x1886360}, /* 12.02 */
    {0x1220, 0x2e0050, 0x2dd100, 0x1887200}, /* 12.20 */
    {0x1240, 0x2e0050, 0x2dd100, 0x1887200}, /* 12.40 */
    {0x1260, 0x2e0320, 0x2dd3d0, 0x188dfa0}, /* 12.60 */
    {0x1270, 0x2e0320, 0x2dd3d0, 0x188dfa0}, /* 12.70 */
    {0x1300, 0x31f6e0, 0x31c790, 0x1958090}, /* 13.00 */
    {0x1320, 0x31ff20, 0x31cfd0, 0x19619f0}, /* 13.20 */
    {0x1340, 0x3200a0, 0x31d150, 0x1961b70}, /* 13.40 */
    {0x1342, 0x3200a0, 0x31d150, 0x1961b70}, /* 13.42 */
    {0x1360, 0x320c40, 0x31dcf0, 0x1962700}, /* 13.60 */
    {0x1400, 0x31cf30, 0x31a1a0, 0x19844b0}, /* 14.00 */
    {0x1410, 0x31cf30, 0x31a1a0, 0x19844b0}, /* 14.10 */
    {0x1420, 0x31cd30, 0x319fa0, 0x19864f0}, /* 14.20 */
    {0x1422, 0x31cd30, 0x319fa0, 0x19864f0}, /* 14.22 */
    {0x1423, 0x31cd30, 0x319fa0, 0x19864f0}, /* 14.23 */
    {0x1440, 0x31cdc0, 0x31a030, 0x1986560}, /* 14.40 */
    {0x1442, 0x31cdc0, 0x31a030, 0x1986560}, /* 14.42 */
};
static const IconProfile *icon_profile(void)
{
    unsigned firmware = firmware_version();
    for (unsigned i = 0; i < sizeof(icon_profiles) / sizeof(icon_profiles[0]); i++)
        if (icon_profiles[i].firmware == firmware)
            return &icon_profiles[i];
    return NULL;
}
/* Below 12.00 the icon needs no place in ShellCore. */
int gt7_firmware_known(void) { return firmware_version() < 0x1200 || icon_profile(); }
/* Nobody has seen GT7 EE change ShellCore for its icon there. */
int gt7_icon_on_request(void) { return firmware_version() >= 0x1400; }
/* On the disk before anything else happens: when the PS5 switches itself off,
 * the last line says how far it came (startup-before.log at the next start). */
static void log_line(const char *line)
{
    FILE *f = fopen(DATA_DIR "/startup.log", "a");
    if (f)
    {
        fprintf(f, "%s\n", line);
        fflush(f);
        fsync(fileno(f));
        fclose(f);
    }
}
static void engine_log(const char *stage) { log_line(stage); }
static void engine_log_result(const char *stage, long result)
{
    char line[256];
    snprintf(line, sizeof(line), "%s: %ld (0x%lx)", stage, result, (unsigned long)result);
    log_line(line);
}
static int verified_write(pid_t pid, uintptr_t address, const void *data, size_t size);
static unsigned firmware_version(void) { return kernel_get_fw_version() >> 16; }
/* Stop ShellCore while replacing a multi-byte dispatcher instruction. */
static int stopped_swap(uintptr_t address, const void *expected, const void *data, size_t size)
{
    if (sdk_lock())
        return -1;
    if (sdk_ptrace(PT_ATTACH, shell))
    {
        sdk_unlock();
        return -1;
    }
    int status = 0;
    pid_t waited;
    do
    {
        waited = waitpid(shell, &status, 0);
    } while (waited < 0 && errno == EINTR);
    int r = -1;
    unsigned char current[12];
    if (size <= sizeof(current) && waited == shell && WIFSTOPPED(status) && !mdbg_copyout(shell, address, current, size) && !memcmp(current, expected, size))
    {
        r = verified_write(shell, address, data, size);
        if (r && verified_write(shell, address, expected, size))
            damaged = 1;
    }
    if (sdk_ptrace(PT_DETACH, shell))
    {
        damaged = 1;
        r = -1;
    }
    sdk_unlock();
    return r;
}
#define KEPT_BACK 1
/* 0, -1, or KEPT_BACK: from 14.00 on the console locks the code of a copy that Sony signed. Reading it then
 * says 0 and leaves the buffer as it was, or the rest of it, and touching it through the direct map takes the
 * console down. So GT7 is read over bytes that are known. When one of them is still there, it is read once more
 * over others, and that is what counts. data is written only when all of it came. */
static int read_mem(pid_t pid, uintptr_t address, void *data, size_t size)
{
    enum
    {
        FIRST = 0xd6, /* in no instruction, so seldom in the code */
        SECOND = 0x29
    };
    if (firmware_version() < 0x1400 || pid == shell)
        return mdbg_copyout(pid, address, data, size);
    unsigned char *first = malloc(2 * size), *second = first + size, *all = first;
    if (!first)
        return -1;
    memset(first, FIRST, size);
    int r = mdbg_copyout(pid, address, first, size) ? -1 : 0;
    if (!r && memchr(first, FIRST, size))
    {
        memset(all = second, SECOND, size);
        r = mdbg_copyout(pid, address, second, size) ? -1 : 0;
        for (size_t i = 0; !r && i < size; i++)
            if (second[i] == SECOND && first[i] != SECOND)
                r = KEPT_BACK;
    }
    if (!r)
        memcpy(data, all, size);
    free(first);
    return r;
}
/* From 14.00 on: does the console give GT7's code? Places from its first page to its last. */
static const uint32_t code_places[] = {0, 0x28bb20, 0x834048, 0x1f83bbc, 0x2a0e384, 0x3f0e000};
#define CODE_PLACES (sizeof(code_places) / sizeof(code_places[0]))
static atomic_int code_given; /* the GT7 whose code can be read */
static atomic_int code_kept;  /* the one that was found locked at its start: it stays alone for as long as it runs */
/* One look, 0 when all of it came, else as read_mem. */
static int code_look(pid_t pid, uintptr_t base, unsigned *read)
{
    unsigned char now[16];
    int result = 0;
    *read = 0;
    for (unsigned i = 0; i < CODE_PLACES; i++)
    {
        int r = read_mem(pid, base + code_places[i], now, sizeof(now));
        *read += !r;
        if (r && result != KEPT_BACK)
            result = r;
    }
    if (!result)
        atomic_store(&code_given, pid);
    return result;
}
/* For everybody who comes later than the launch, or without one. */
static int code_open(pid_t pid, uintptr_t base)
{
    unsigned read;
    return firmware_version() < 0x1400 || pid == atomic_load(&code_given) || (pid != atomic_load(&code_kept) && code_look(pid, base, &read) != KEPT_BACK);
}
/* Up to 13.60 kstuff has the console keep all of GT7's memory from its start on
 * (fix_app_wire_flag in kstuff-ng). Its builds for 14.x cannot, so there each
 * page is locked before it is written: one that is dropped comes back with the
 * game's own bytes, and Offline Mode in parts could spoil a save. Asked once a
 * page: the call goes through a thread of the game. With the lock held. 0, or -1. */
static struct
{
    pid_t pid;
    unsigned count;
    uint32_t page[1024];
} kept;
static int keep_pages(pid_t pid, uintptr_t address, size_t size)
{
    static int said;
    if (firmware_version() < 0x1400 || pid == shell)
        return 0;
    if (kept.pid != pid)
    {
        kept.pid = pid;
        kept.count = 0;
    }
    for (uintptr_t page = address >> 14; page <= (address + size - 1) >> 14; page++)
    {
        unsigned i = 0;
        while (i < kept.count && kept.page[i] != page)
            i++;
        if (i < kept.count)
            continue;
        int result = sdk_lock_memory(pid, page << 14, 1);
        if (result && result != said)
            engine_log_result("GT7: memory not locked, error", result);
        said = result;
        if (result)
            return -1;
        if (kept.count < sizeof(kept.page) / sizeof(kept.page[0]))
            kept.page[kept.count++] = (uint32_t)page;
    }
    return 0;
}
/* Fault target pages in, then copy through the direct map; mdbg_copyin cannot
 * write executable pages on this firmware. Handle large pages and boundaries. */
static int write_locked(pid_t pid, uintptr_t address, const void *data, size_t size)
{
    unsigned char *probe = malloc(size);
    if (!probe)
        return -1;
    int r = read_mem(pid, address, probe, size);
    free(probe);
    if (r || keep_pages(pid, address, size))
        return -1;
    uintptr_t proc = kernel_get_proc(pid);
    if (!proc)
        return -1;
    uintptr_t vm = kernel_getlong(proc + KERNEL_OFFSET_PROC_P_VMSPACE);
    if (!vm)
        return -1;
    /* The pmap member moved between the early and later PS5 kernels.  The
     * old fixed 0x2e8 offset made all writes fail on 5.00-5.50. */
    unsigned fw = kernel_get_fw_version() >> 16;
    uintptr_t pmap_offset = (fw >= 0x0100 && fw <= 0x0102) ? 0x2c0 : (fw <= 0x0550 ? 0x2e0 : 0x2e8);
    uint64_t paging[2];
    if (kernel_copyout(vm + pmap_offset + 32, paging, sizeof(paging)))
        return -1;
    if (!paging[1] || paging[0] <= paging[1])
        return -1;
    uint64_t dmap = paging[0] - paging[1];
    const unsigned char *p = data;
    while (size)
    {
        uint64_t table = paging[1] & 0x000ffffffffff000ULL, physical = 0, limit = 0;
        for (int shift = 39; shift >= 12; shift -= 9)
        {
            uint64_t entry = kernel_getlong(dmap + table + ((address >> shift) & 511) * 8);
            if (!(entry & 1))
                return -1;
            if ((entry & 128) || shift == 12)
            {
                uint64_t mask = (1ULL << shift) - 1;
                physical = (entry & (((1ULL << 52) - 1) & ~mask)) | (address & mask);
                limit = (physical | mask) + 1;
                break;
            }
            table = entry & 0x000ffffffffff000ULL;
        }
        size_t n = limit - physical;
        if (n > size)
            n = size;
        if (!n)
            return -1;
        if (kernel_copyin(p, dmap + physical, n))
            return -1;
        address += n;
        p += n;
        size -= n;
    }
    return 0;
}
static int write_mem(pid_t pid, uintptr_t address, const void *data, size_t size)
{
    if (sdk_lock())
        return -1;
    int r = write_locked(pid, address, data, size);
    sdk_unlock();
    return r;
}
static int verified_write(pid_t pid, uintptr_t address, const void *data, size_t size)
{
    unsigned char *check = malloc(size);
    if (!check)
        return -1;
    int r = -1;
    if (!sdk_lock())
    {
        r = write_locked(pid, address, data, size) || read_mem(pid, address, check, size) || memcmp(data, check, size);
        sdk_unlock();
    }
    free(check);
    return r ? -1 : 0;
}
/* Memory that code is written to and runs from. The SDK walks the memory map
 * of the process without the kernel's lock: when the process maps or unmaps
 * something just then, the walk can end early, with an error or with nothing
 * changed. So the rights are read back, and tried again (31 ms in all). 0, or
 * -1 when they are not there, or 1 when they could not even be read. */
static int make_rwx(pid_t pid, uintptr_t address, size_t size)
{
    uintptr_t start = address & ~(uintptr_t)0x3fff;
    size_t length = ((address + size + 0x3fff) & ~(uintptr_t)0x3fff) - start;
    for (unsigned n = 0;; n++)
    {
        int rights = kernel_get_vmem_protection(pid, start, length);
        if ((rights < 0 || (rights & 7) != 7) &&
            !kernel_mprotect(pid, start, length, PROT_READ | PROT_WRITE | PROT_EXEC))
            rights = kernel_get_vmem_protection(pid, start, length);
        /* An error is -1: every bit is set in it. */
        int in = rights >= 0 && (rights & 7) == 7;
        if (in && n)
            engine_log_result("Memory rights: in after failed tries", n);
        if (in)
            return 0;
        if (n == 5)
        {
            engine_log_result("Memory rights: not in, read as", rights);
            return rights < 0 ? 1 : -1;
        }
        usleep(1000u << n);
    }
}
static pid_t find_shell(void)
{
    int mib[] = {CTL_KERN, KERN_PROC, KERN_PROC_PROC, 0};
    size_t n = 0;
    if (sysctl(mib, 4, NULL, &n, NULL, 0))
        return -1;
    unsigned char *b = malloc(n);
    if (!b)
        return -1;
    if (sysctl(mib, 4, b, &n, NULL, 0))
    {
        free(b);
        return -1;
    }
    pid_t result = -1;
    for (size_t at = 0; at + sizeof(struct kinfo_proc) <= n;)
    {
        struct kinfo_proc *k = (void *)(b + at);
        if (k->ki_structsize < (int)sizeof(*k) || at + (size_t)k->ki_structsize > n)
            break;
        if (!strcmp(k->ki_comm, "SceShellCore"))
        {
            result = k->ki_pid;
            break;
        }
        at += k->ki_structsize;
    }
    free(b);
    return result;
}
static int main_module(pid_t pid, Module *out)
{
    uintptr_t proc = kernel_get_proc(pid), node = 0;
    if (!proc)
        return -1;
    if (kernel_copyout(proc + 0x3e8, &node, sizeof(node)))
        return -1;
    for (unsigned i = 0; i < 512 && node; i++)
    {
        if (kernel_copyout(node, &node, sizeof(node)) || !node)
            return -1;
        if (kernel_copyout(node, out, sizeof(*out)))
            return -1;
        if (!out->handle)
            return 0;
    }
    return -1;
}
/* Same module list as main_module, matched by path substring. Used to reach a
 * system library (libSceRtc) rather than the game executable. */
static int find_module(pid_t pid, const char *needle, Module *out)
{
    uintptr_t proc = kernel_get_proc(pid), node = 0;
    if (!proc)
        return -1;
    if (kernel_copyout(proc + 0x3e8, &node, sizeof(node)))
        return -1;
    for (unsigned i = 0; i < 512 && node; i++)
    {
        if (kernel_copyout(node, &node, sizeof(node)) || !node)
            return -1;
        if (kernel_copyout(node, out, sizeof(*out)))
            return -1;
        if (out->path)
        {
            char path[256] = {0};
            if (!kernel_copyout(out->path, path, sizeof(path) - 1) && strstr(path, needle))
                return 0;
        }
    }
    return -1;
}
/* Why nothing goes into this GT7 (overlay.h), or NULL. Settled once for each
 * start of the game: moving the files while it runs changes nothing about it.
 * The launch hook asks twice for a start. A no from the first time stays, so
 * that the start waits for a slow drive only once. */
enum
{
    ASKED_LATER,
    ASKED_FIRST,
    ASKED_AGAIN
};
static const char *process_overlaid(pid_t pid, const char *title, int when)
{
    static pthread_mutex_t settled = PTHREAD_MUTEX_INITIALIZER;
    static pid_t settled_pid;
    static const char *settled_reason;
    pthread_mutex_lock(&settled);
    int known = pid == settled_pid && when != ASKED_FIRST;
    const char *reason = known ? settled_reason : NULL;
    pthread_mutex_unlock(&settled);
    if (reason || (known && when == ASKED_LATER))
        return reason;
    /* The thread that looks keeps the name, longer than a caller's own text may last. */
    reason = overlay_look(strcmp(title, TITLE_EUROPE) ? TITLE_USUAL : TITLE_EUROPE, OVERLAY_LAUNCH);
    pthread_mutex_lock(&settled);
    /* Another thread may have asked meanwhile: a no stays. */
    if (pid != settled_pid || when == ASKED_FIRST || !settled_reason)
    {
        settled_pid = pid;
        settled_reason = reason;
    }
    reason = settled_reason;
    pthread_mutex_unlock(&settled);
    return reason;
}
/* The running, supported GT7 (01.710.000) and the base of its executable. */
static int game_process(pid_t *pid, uintptr_t *base)
{
    int mib[] = {CTL_KERN, KERN_PROC, KERN_PROC_PROC, 0};
    size_t n = 0;
    if (sysctl(mib, 4, NULL, &n, NULL, 0))
        return -1;
    unsigned char *data = malloc(n);
    if (!data)
        return -1;
    if (sysctl(mib, 4, data, &n, NULL, 0))
    {
        free(data);
        return -1;
    }
    int result = -1;
    char diag[112] = "no game process";
    for (size_t at = 0; at + sizeof(struct kinfo_proc) <= n;)
    {
        struct kinfo_proc *k = (void *)(data + at);
        if (k->ki_structsize < (int)sizeof(*k) || at + (size_t)k->ki_structsize > n)
            break;
        if (!strcmp(k->ki_comm, "eboot.bin"))
        {
            AppInfo app = {0};
            Module game;
            char version[32] = {0};
            int gai = sceKernelGetAppInfo(k->ki_pid, &app);
            /* Another game's modules are never looked at. */
            int other = gai || strcmp(app.title_id, title_id());
            int pvs = other ? 1 : sceShellCoreUtilGetAppLaunchedParamString(app.app_id, "CONTENT_VERSION", version, sizeof(version));
            int mm = pvs || strcmp(version, "01.710.000") || process_overlaid(k->ki_pid, app.title_id, ASKED_LATER) ? 1 : main_module(k->ki_pid, &game);
            if (!mm && !code_open(k->ki_pid, game.mapbase))
                mm = 2; /* locked */
            snprintf(diag, sizeof(diag), "pid=%d gai=%d title=%.9s pvs=%d ver=%.9s mm=%d base=%#lx size=%#lx",
                     (int)k->ki_pid, gai, gai ? "?" : app.title_id, pvs, pvs ? "?" : version, mm,
                     mm ? 0UL : (unsigned long)game.mapbase, mm ? 0UL : (unsigned long)game.mapsize);
            if (!mm && game.mapbase && game.mapsize > 0x066e9650)
            {
                *pid = k->ki_pid;
                *base = game.mapbase;
                result = 0;
                break;
            }
        }
        at += (size_t)k->ki_structsize;
    }
    if (result)
    {
        /* Several threads look all day: only what is new goes into the log. */
        static atomic_uint logged;
        unsigned hash = 2166136261u;
        for (const char *p = diag; *p; p++)
            hash = (hash ^ (unsigned char)*p) * 16777619u;
        if (atomic_exchange(&logged, hash) != hash)
        {
            char line[136];
            snprintf(line, sizeof(line), "Game lookup: %s", diag);
            engine_log(line);
        }
    }
    free(data);
    return result;
}
typedef struct
{
    uint64_t magic, original, map, allocation, heartbeat;
    uint32_t state, allocation_size;
    uint64_t entry;
} LiveBoot;
_Static_assert(sizeof(LiveBoot) == 56, "bootstrap ABI");
_Static_assert(sizeof(LiveMailbox) == 6288, "mailbox ABI");
_Static_assert(sizeof(live_boot_blob) <= LIVE_BOOT_RESERVED, "live bootstrap exceeds reserved region");
enum
{
    LIVE_SLOT_RVA = 0x051bee08,
    LIVE_ORIGINAL_RVA = 0x0028bb20
};
_Static_assert(sizeof(live_bridge_blob) <= LIVE_PROBE_LOG, "bridge overlaps the diagnostic areas");
static int live_boot_read(pid_t pid, uintptr_t base, LiveBoot *boot)
{
    return read_mem(pid, base + LIVE_BOOT_RVA + LIVE_BOOT_CONTROL, boot, sizeof(*boot)) ||
                   boot->magic != UINT64_C(0x31544f4f424c3747) ||
                   boot->allocation_size != LIVE_ALLOCATION
               ? -1
               : 0;
}
static int live_publish(pid_t pid, uintptr_t control, uintptr_t entry)
{
    uint32_t published = 3, observed = 0;
    if (verified_write(pid, control + offsetof(LiveBoot, entry), &entry, sizeof(entry)) ||
        write_mem(pid, control + offsetof(LiveBoot, state), &published, sizeof(published)) ||
        read_mem(pid, control + offsetof(LiveBoot, state), &observed, sizeof(observed)))
        return -1;
    /* The game can enter the published image before the verification read. */
    return observed == 3 || observed == 4 ? 0 : -1;
}
/* Whether the code the live bridge relies on is GT7's own and its place is
 * empty or already ours. Checked before any patch is written. */
/* 0, -1 when other bytes are there than the game's, 1 when that cannot be read. */
static int live_check(pid_t pid, uintptr_t base)
{
    static const unsigned char expected[] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x54, 0x53, 0x48, 0x83, 0xec, 0x10};
    unsigned char padding[LIVE_BOOT_RESERVED], code[sizeof(expected)];
    LiveBoot existing;
    if (read_mem(pid, base + LIVE_ORIGINAL_RVA, code, sizeof(code)) ||
        read_mem(pid, base + LIVE_BOOT_RVA, padding, sizeof(padding)))
    {
        engine_log("Live: read failed");
        return 1;
    }
    if (memcmp(code, expected, sizeof(expected)))
    {
        uint64_t head = 0;
        memcpy(&head, code, 8);
        engine_log_result("Live: prologue mismatch head", (long)head);
        return -1;
    }
    if (!live_boot_read(pid, base, &existing))
        return 0;
    for (unsigned i = 0; i < sizeof(padding); i++)
        if (padding[i])
        {
            engine_log_result("Live: padding not blank at", (long)i);
            return -1;
        }
    return 0;
}
/* After live_check() said yes. */
static int live_install(pid_t pid, uintptr_t base)
{
    uintptr_t current = 0;
    LiveBoot existing;
    if (read_mem(pid, base + LIVE_SLOT_RVA, &current, 8))
    {
        engine_log("Live: slot read failed");
        return -1;
    }
    engine_log_result("Live: slot current", (long)current);
    engine_log_result("Live: slot expected", (long)(base + LIVE_ORIGINAL_RVA));
    if (current != base + LIVE_ORIGINAL_RVA)
    {
        if (live_boot_read(pid, base, &existing))
        {
            engine_log("Live: reattach boot read failed");
            return -1;
        }
        if (current == base + LIVE_BOOT_RVA + LIVE_BOOT_ENTRY)
        {
            engine_log("Live: reattach ok (boot entry)");
            return 0;
        }
        if (existing.allocation && current == existing.allocation + LIVE_FRAME)
        {
            engine_log("Live: reattach ok (frame)");
            return 0;
        }
        engine_log("Live: reattach slot mismatch");
        return -1;
    }
    uintptr_t map = kernel_dynlib_dlsym(pid, 0x2001, "mmap");
    if (!map)
    {
        engine_log("Live: mmap dlsym failed");
        return -1;
    }
    LiveBoot boot = {
        .magic = UINT64_C(0x31544f4f424c3747),
        .original = base + LIVE_ORIGINAL_RVA,
        .map = map,
        .allocation_size = LIVE_ALLOCATION,
    };
    unsigned char blob[sizeof(live_boot_blob)];
    memcpy(blob, live_boot_blob, sizeof(blob));
    memcpy(blob + LIVE_BOOT_CONTROL, &boot, sizeof(boot));
    if (make_rwx(pid, base + LIVE_BOOT_RVA, LIVE_BOOT_RESERVED))
    {
        engine_log("Live: boot mprotect failed");
        return -1;
    }
    if (verified_write(pid, base + LIVE_BOOT_RVA, blob, sizeof(blob)))
    {
        engine_log("Live: boot write failed");
        return -1;
    }
    uintptr_t hook = base + LIVE_BOOT_RVA + LIVE_BOOT_ENTRY;
    if (verified_write(pid, base + LIVE_SLOT_RVA, &hook, sizeof(hook)))
    {
        engine_log("Live: slot write failed");
        return -1;
    }
    engine_log("Live: install complete");
    return 0;
}
/* With runtime_install_lock held. What fails before live_publish leaves nothing
 * behind that GT7 runs: the next call starts anew. */
static int live_resolve_impl(pid_t pid, uintptr_t base, uintptr_t *address, LiveMailbox *state)
{
    LiveBoot boot;
    uintptr_t slot = 0;
    if (live_boot_read(pid, base, &boot))
    {
        engine_log("Resolve: boot read failed");
        return -1;
    }
    if (boot.state < 2) /* GT7 has not come to its menus yet */
        return -1;
    if (boot.original != base + LIVE_ORIGINAL_RVA || boot.state > 4 ||
        boot.allocation < 0x10000 || boot.allocation > 0x00007fffffff8000ULL || (boot.allocation & 0x3fff))
    {
        engine_log("Resolve: boot fields invalid");
        return -1;
    }
    if (read_mem(pid, base + LIVE_SLOT_RVA, &slot, 8))
    {
        engine_log("Resolve: slot read failed");
        return -1;
    }
    uintptr_t mailbox = boot.allocation + LIVE_MAILBOX;
    if (slot != base + LIVE_BOOT_RVA + LIVE_BOOT_ENTRY)
    {
        engine_log("Resolve: slot != boot entry");
        return -1;
    }
    if (boot.state == 2)
    {
        LiveMailbox initial = {0};
        initial.magic = LIVE_MAGIC;
        initial.base = base;
        initial.original = boot.original;
        initial.allocation = boot.allocation;
        initial.enabled = 1;
        if (make_rwx(pid, boot.allocation, LIVE_ALLOCATION))
        {
            engine_log("Resolve: mailbox mprotect failed");
            return -1;
        }
        /* Written in three parts straight from the static image. Copying the
         * whole 62 KB bridge onto the stack first would not fit a 64 KB
         * worker-thread stack, and live_resolve is reachable from the pad and
         * patch-service threads. */
        {
            size_t head = LIVE_MAILBOX;
            size_t tail = sizeof(live_bridge_blob) - LIVE_MAILBOX - sizeof(LiveMailbox);
            if (head + sizeof(LiveMailbox) + tail != sizeof(live_bridge_blob))
            {
                engine_log("Resolve: bridge layout mismatch");
                return -1;
            }
            if (verified_write(pid, boot.allocation, live_bridge_blob, head))
            {
                engine_log("Resolve: bridge write failed");
                return -1;
            }
            if (verified_write(pid, boot.allocation + head, &initial, sizeof(initial)))
            {
                engine_log("Resolve: mailbox write failed");
                return -1;
            }
            if (tail && verified_write(pid, boot.allocation + head + sizeof(LiveMailbox), live_bridge_blob + head + sizeof(LiveMailbox), tail))
            {
                engine_log("Resolve: bridge cache write failed");
                return -1;
            }
        }
        uintptr_t entry = boot.allocation + LIVE_FRAME;
        uintptr_t control = base + LIVE_BOOT_RVA + LIVE_BOOT_CONTROL;
        if (live_publish(pid, control, entry))
            return -1;
    }
    else if (boot.entry != boot.allocation + LIVE_FRAME &&
             boot.entry != boot.allocation + WHEEL_RUNTIME_OFFSET + WHEEL_FRAME)
        return -1;
    if (read_mem(pid, mailbox, state, sizeof(*state)) || state->magic != LIVE_MAGIC || state->base != base || state->original != boot.original)
    {
        engine_log("Resolve: mailbox verify failed");
        return -1;
    }
    /* Verify executable bytes too, excluding the mutable mailbox. Read in
     * windows: the whole region does not fit a worker-thread stack. */
    {
        unsigned char code[1024];
        for (size_t at = 0; at < LIVE_MAILBOX; at += sizeof(code))
        {
            size_t n = LIVE_MAILBOX - at;
            if (n > sizeof(code))
                n = sizeof(code);
            if (read_mem(pid, boot.allocation + at, code, n) || memcmp(code, live_bridge_blob + at, n))
            {
                engine_log("Resolve: bridge code verify failed");
                return -1;
            }
        }
    }
    *address = mailbox;
    return 0;
}
static pthread_mutex_t runtime_install_lock = PTHREAD_MUTEX_INITIALIZER;
/* The GT7 whose player was told that Race Display is missing: it stays out. */
static atomic_int race_lost;
/* Everything else is in the game: it runs on. */
static void runtime_failed(int race, int wheels, int say)
{
    const char *what = !race    ? "More wheel offsets could not be installed"
                       : wheels ? "Race Display and More wheel offsets could not be installed"
                                : "Race Display could not be installed";
    set_launch_failure(what);
    /* The page takes the first text at the first stage as "only the wheels are missing". */
    atomic_store(&launch_stage, race ? LAUNCH_LIVE : LAUNCH_PATCH);
    if (say)
        notify("GT7 EE: %s. Everything else is in. To try again, close GT7 and start it again.", what);
}
/* Who asks again and again (hud_tick, once a second) repairs a failed
 * installation. After eight failures it stays out and the player is told. */
static int live_resolve(pid_t pid, uintptr_t base, uintptr_t *address, LiveMailbox *state)
{
    static pid_t failed_pid;
    static unsigned failures;
    int result = -1, given_up = 0;
    pthread_mutex_lock(&runtime_install_lock);
    if (atomic_load(&race_lost) != pid)
    {
        LiveBoot boot;
        result = live_resolve_impl(pid, base, address, state);
        /* While the wheels are being installed that thread counts and tells. */
        if (result && atomic_load(&launch_stage) != LAUNCH_RUNTIME && !live_boot_read(pid, base, &boot) && boot.state == 2)
        {
            failures = failed_pid == pid ? failures + 1 : 1;
            failed_pid = pid;
            given_up = failures == 8;
            if (given_up)
                atomic_store(&race_lost, pid);
        }
    }
    pthread_mutex_unlock(&runtime_install_lock);
    /* The wheels alone were given up before when this is the stage. */
    if (given_up && atomic_load(&launch_pid) == pid)
        runtime_failed(1, atomic_load(&launch_stage) == LAUNCH_PATCH, 1);
    return result;
}

/* The launch callback must return before GT7 can run the allocation bootstrap.
 * Finish installation after acknowledging launch, before accepting another job.
 * Engine shutdown joins this thread, so unloading cannot abandon a write. */
static struct
{
    pid_t pid;
    uintptr_t base;
    int race_info;
} pending_wheel;

/* With runtime_install_lock held. 0 when the wheels are in, 1 when GT7 has not
 * mapped the memory yet, -1 when it failed and can be tried again. */
static int wheel_install_try(int *race_missing)
{
    pid_t pid = pending_wheel.pid;
    uintptr_t base = pending_wheel.base;
    LiveBoot boot;
    *race_missing = 0;
    if (live_boot_read(pid, base, &boot))
        return -1;
    if (boot.state < 2)
        return 1;
    *race_missing = pending_wheel.race_info && boot.state == 2;
    if (boot.state > 4 || boot.original != base + LIVE_ORIGINAL_RVA ||
        boot.allocation < 0x10000 || boot.allocation > 0x00007fffffff8000ULL ||
        (boot.allocation & 0x3fff))
        return -1;
    uintptr_t target = boot.allocation + WHEEL_RUNTIME_OFFSET;
    if (boot.state >= 3 && boot.entry == target + WHEEL_FRAME)
    {
        WheelRuntime installed;
        return !read_mem(pid, target + WHEEL_RUNTIME, &installed, sizeof(installed)) &&
                       installed.magic == WHEEL_RUNTIME_MAGIC && installed.base == base && installed.enabled &&
                       (installed.original == boot.original || installed.original == boot.allocation + LIVE_FRAME)
                   ? 0
                   : -1;
    }
    uintptr_t next = boot.original;
    if (pending_wheel.race_info)
    {
        uintptr_t address;
        LiveMailbox state;
        if (live_resolve_impl(pid, base, &address, &state))
            return -1;
        *race_missing = 0;
        next = boot.allocation + LIVE_FRAME;
    }
    WheelRuntime initial = {
        .magic = WHEEL_RUNTIME_MAGIC,
        .base = base,
        .original = next,
        .enabled = 1,
    };
    _Static_assert(sizeof(wheel_patch_blob) <= WHEEL_RUNTIME_RESERVED, "wheel image size");
    _Static_assert(WHEEL_RUNTIME_OFFSET + WHEEL_RUNTIME_RESERVED <= LIVE_ALLOCATION, "wheel allocation size");
    if (make_rwx(pid, target, WHEEL_RUNTIME_RESERVED) ||
        verified_write(pid, target, wheel_patch_blob, sizeof(wheel_patch_blob)) ||
        verified_write(pid, target + WHEEL_RUNTIME, &initial, sizeof(initial)))
        return -1;
    return live_publish(pid, base + LIVE_BOOT_RVA + LIVE_BOOT_CONTROL, target + WHEEL_FRAME);
}
/* Waits up to 30 s for GT7's menus and tries for 6 s from there. Nobody else
 * waits for it meanwhile: the lock is held during a try only. 0, 1 when GT7 was
 * closed, or -1. */
static int wheel_install_finish(int *race_missing)
{
    AppInfo app;
    int result = -1;
    *race_missing = 0;
    for (unsigned waits = 0, failures = 0; !atomic_load(&ending);)
    {
        pthread_mutex_lock(&runtime_install_lock);
        result = wheel_install_try(race_missing);
        int last = result < 0 ? ++failures == 7 : result && ++waits == 300;
        if (last && *race_missing) /* before anybody else can bring it in */
            atomic_store(&race_lost, pending_wheel.pid);
        pthread_mutex_unlock(&runtime_install_lock);
        if (!result)
            break;
        if (sceKernelGetAppInfo(pending_wheel.pid, &app))
            return 1;
        if (result < 0)
            engine_log("Wheels: a try failed");
        if (last)
            break;
        usleep(result > 0 ? 100000 : 50000u << failures);
    }
    return result ? -1 : 0;
}

#ifdef GT7_DIAGNOSTICS
/* Optional live-memory inspection and instrumentation. */
/* ------------------------------------------------------------------------
 * Hook slots.
 *
 * Each slot owns one snapshot record and one detour stub inside the live
 * allocation, so several game functions can be observed at once. Slot 0 also
 * owns the shared log block used by the census modes (0,3,4,5,6,7,8).
 *
 * Mode 9 is the observation trace: the stub saves the integer argument
 * registers, calls live_trace() in the bridge and appends one fixed 64-byte
 * record to the trace ring. Unlike the census modes it never blocks and never
 * allocates, so it is safe to leave installed while the game runs.
 *
 * A stub replays the displaced prologue at its own address, so the displaced
 * byte range must contain no RIP-relative instruction: its disp32 would
 * resolve from the stub, and the stub sits several GiB away. work/sitelint.py
 * validates candidate sites offline; every default site below passes.
 *
 * Remove before release.
 * ---------------------------------------------------------------------- */
#define LIVE_PROBE_RING 0x00000100u
#define LIVE_PROBE_RING_COUNT 64u
#define LIVE_PROBE_RING_WORDS 26u
#define LIVE_PROBE_RECORD_STRIDE 0x00000080u
#define LIVE_PROBE_CODE_STRIDE 0x00000400u
#define LIVE_PROBE_SLOTS 8u
#define LIVE_PROBE_MODES 9
typedef struct
{
    uintptr_t target;
    uint32_t displaced;
    uint32_t mode;
    uint32_t active;
    uint32_t slot;
    uint64_t watch;
    unsigned char original[0x40];
} LiveProbeRecord;
_Static_assert(sizeof(LiveProbeRecord) <= LIVE_PROBE_RECORD_STRIDE, "probe record exceeds slot stride");
_Static_assert(LIVE_PROBE_RING + LIVE_PROBE_RING_COUNT * LIVE_PROBE_RING_WORDS * sizeof(uintptr_t) <= 0x4000u,
               "probe history overlaps census table");
_Static_assert(LIVE_PROBE_LOG + LIVE_PROBE_LOG_SIZE <= LIVE_PROBE_ADDR, "probe log overlaps records");
_Static_assert(LIVE_PROBE_ADDR + LIVE_PROBE_SLOTS * LIVE_PROBE_RECORD_STRIDE <= LIVE_PROBE_STUB,
               "probe records overlap detour stubs");
_Static_assert(LIVE_PROBE_STUB + LIVE_PROBE_SLOTS * LIVE_PROBE_CODE_STRIDE <= LIVE_TRACE_HEADER,
               "probe stubs overlap trace header");
_Static_assert(LIVE_TRACE_HEADER + sizeof(LiveTraceHeader) <= LIVE_TRACE_SAMPLE, "trace header overlaps sample counters");
_Static_assert(LIVE_TRACE_SAMPLE + 32u * sizeof(uint32_t) <= LIVE_TRACE_RING, "trace counters overlap trace ring");
_Static_assert(LIVE_TRACE_RING + LIVE_TRACE_COUNT * sizeof(LiveTraceRecord) <= LIVE_MENU_CLOSE_STUB,
               "trace ring overlaps menu close code");
_Static_assert(LIVE_MENU_CLOSE_STUB + LIVE_MENU_CLOSE_STUB_SIZE <= LIVE_MENU_CONTROL,
               "menu close code overlaps menu data");
_Static_assert(LIVE_MENU_CONTROL + sizeof(LiveMenuControl) <= LIVE_ALLOCATION,
               "menu data exceeds allocation");
static uintptr_t probe_stub(uintptr_t allocation, uint32_t slot) { return allocation + LIVE_PROBE_STUB + (uintptr_t)slot * LIVE_PROBE_CODE_STRIDE; }
static uintptr_t probe_record(uintptr_t allocation, uint32_t slot) { return allocation + LIVE_PROBE_ADDR + (uintptr_t)slot * LIVE_PROBE_RECORD_STRIDE; }
/* Default observation sites, as RVAs from the module image base. Each is the
 * smallest whole-instruction boundary >= 14 bytes that contains no
 * RIP-relative instruction, which is what a replayed prologue requires.
 *
 *   vm.invoke             script VM call chokepoint. rdi is the invoked
 *                         object, so the record carries its interned symbol
 *                         and bound native: the full script activity log.
 *   ui.pushFunctionEvent  UI event queue push
 *   ui.pushEvent          UI event queue push
 *   ui.filterEvent        UI event filter
 *
 * The event funnels run tens of thousands of times a second, so they are
 * recorded through a sample divider (one record in every 2^sample calls) and
 * without the rdi dereference. */
typedef struct
{
    uint32_t rva;
    uint32_t displaced;
    uint32_t slot;
    uint32_t sample;
    int deref;
    const char *label;
} LiveTraceSite;
static const LiveTraceSite trace_sites[] = {
    {0x0026d00u, 17u, 0, 0, 1, "vm.invoke"},
    {0x189b0c0u, 17u, 1, 6, 0, "ui.pushFunctionEvent"},
    {0x189ac50u, 15u, 2, 6, 0, "ui.pushEvent"},
    {0x18db940u, 17u, 3, 6, 0, "ui.filterEvent"},
};
#define LIVE_TRACE_SITE_COUNT ((uint32_t)(sizeof(trace_sites) / sizeof(trace_sites[0])))
int gt7_live_probe_install_slot(uintptr_t target, uint32_t displaced, int mode, uintptr_t watch, uint32_t slot, uint64_t cfg)
{
    pid_t pid;
    uintptr_t base, address;
    LiveMailbox state;
    if (game_process(&pid, &base) || live_resolve(pid, base, &address, &state) || !state.enabled || !state.allocation)
        return -1;
    if (displaced < 14 || displaced > 0x40 || mode < 0 || mode > LIVE_PROBE_MODES || mode == 8 || slot >= LIVE_PROBE_SLOTS)
        return -1;
    uintptr_t alloc = state.allocation;
    uintptr_t stub = probe_stub(alloc, slot), record = probe_record(alloc, slot), log = alloc + LIVE_PROBE_LOG;
    unsigned char orig[0x40];
    if (read_mem(pid, target, orig, displaced))
        return -1;
    if (orig[0] == 0xff && orig[1] == 0x25)
        return -1;
    unsigned char code[0x800];
    size_t n = 0;
    if (mode == 9)
    {
        /* Observation trace detour. Every integer register the hooked function may
         * be reading is pushed, the block is handed to live_trace() together with
         * the allocated base, and the registers are restored before the displaced
         * prologue runs. live_trace is built with -mgeneral-regs-only, so incoming
         * xmm argument values are left exactly as the caller set them. */
        {
            static const unsigned char pushes[] = {0x9C, 0x50, 0x51, 0x52, 0x56, 0x57, 0x41, 0x50, 0x41, 0x51, 0x41, 0x52, 0x41, 0x53};
            static const unsigned char pops[] = {0x41, 0x5B, 0x41, 0x5A, 0x41, 0x59, 0x41, 0x58, 0x5F, 0x5E, 0x5A, 0x59, 0x58, 0x9D};
            uint64_t fn = alloc + LIVE_TRACE;
            code[n++] = 0x48;
            code[n++] = 0x83;
            code[n++] = 0xEC;
            code[n++] = 0x08; /* sub rsp,8: keeps the call 16-byte aligned */
            memcpy(code + n, pushes, sizeof(pushes));
            n += sizeof(pushes);
            code[n++] = 0x48;
            code[n++] = 0x89;
            code[n++] = 0xE7; /* mov rdi,rsp */
            code[n++] = 0x48;
            code[n++] = 0xBE;
            memcpy(code + n, &cfg, 8);
            n += 8; /* mov rsi,cfg */
            code[n++] = 0x48;
            code[n++] = 0xBA;
            memcpy(code + n, &alloc, 8);
            n += 8; /* mov rdx,allocation */
            code[n++] = 0x48;
            code[n++] = 0xB8;
            memcpy(code + n, &fn, 8);
            n += 8; /* mov rax,live_trace */
            code[n++] = 0xFF;
            code[n++] = 0xD0; /* call rax */
            memcpy(code + n, pops, sizeof(pops));
            n += sizeof(pops);
            code[n++] = 0x48;
            code[n++] = 0x83;
            code[n++] = 0xC4;
            code[n++] = 0x08; /* add rsp,8 */
        }
    }
    else
    {
        if (mode != 1)
        {
            code[n++] = 0x49;
            code[n++] = 0xBB;
            memcpy(code + n, &log, 8);
            n += 8;
            static const unsigned char stores[7][3] = {{0x49, 0x89, 0x7B}, {0x49, 0x89, 0x73}, {0x49, 0x89, 0x53}, {0x49, 0x89, 0x4B}, {0x4D, 0x89, 0x43}, {0x4D, 0x89, 0x4B}, {0x49, 0x89, 0x63}};
            for (unsigned i = 0; i < 7; i++)
            {
                code[n++] = stores[i][0];
                code[n++] = stores[i][1];
                code[n++] = stores[i][2];
                code[n++] = (unsigned char)(i * 8);
            }
            code[n++] = 0x4C;
            code[n++] = 0x8B;
            code[n++] = 0x14;
            code[n++] = 0x24; /* mov r10,[rsp] */
            code[n++] = 0x4D;
            code[n++] = 0x89;
            code[n++] = 0x53;
            code[n++] = 0x40; /* mov [r11+0x40],r10 */
            code[n++] = 0x49;
            code[n++] = 0xFF;
            code[n++] = 0x43;
            code[n++] = 0x38; /* inc qword [r11+0x38] */
            code[n++] = 0x49;
            code[n++] = 0x89;
            code[n++] = 0x6B;
            code[n++] = 0x48; /* mov [r11+0x48],rbp */
            /* No memory dereferences in this stub: at the VM invoke chokepoint the
             * argument registers (notably rsi) may hold non-pointer values and a
             * stray dereference faults. Object identity is captured from the rdi
             * value alone (trace table below); contents are read later via peek. */
            if (mode == 0)
            {
                /* VM invoke trace: hash rdi into a 1024-bucket object table at log+0x4000. */
                {
                    uint32_t table = 0x4000u;
                    code[n++] = 0x50; /* push rax */
                    code[n++] = 0x49;
                    code[n++] = 0x8B;
                    code[n++] = 0x03; /* mov rax,[r11]     (rdi) */
                    code[n++] = 0x48;
                    code[n++] = 0xC1;
                    code[n++] = 0xE8;
                    code[n++] = 0x04; /* shr rax,4 */
                    code[n++] = 0x48;
                    code[n++] = 0x25;
                    code[n++] = 0xFF;
                    code[n++] = 0x03;
                    code[n++] = 0x00;
                    code[n++] = 0x00; /* and rax,0x3ff */
                    code[n++] = 0x48;
                    code[n++] = 0xC1;
                    code[n++] = 0xE0;
                    code[n++] = 0x04; /* shl rax,4 */
                    code[n++] = 0x4D;
                    code[n++] = 0x8D;
                    code[n++] = 0x93;
                    memcpy(code + n, &table, 4);
                    n += 4; /* lea r10,[r11+0x4000] */
                    code[n++] = 0x49;
                    code[n++] = 0x01;
                    code[n++] = 0xC2; /* add r10,rax */
                    code[n++] = 0x49;
                    code[n++] = 0x8B;
                    code[n++] = 0x03; /* mov rax,[r11] */
                    code[n++] = 0x49;
                    code[n++] = 0x89;
                    code[n++] = 0x02; /* mov [r10],rax */
                    code[n++] = 0x49;
                    code[n++] = 0xFF;
                    code[n++] = 0x42;
                    code[n++] = 0x08; /* inc qword [r10+8] */
                    code[n++] = 0x58; /* pop rax */
                }
            }
            if (mode == 5)
            {
                /* Symbol-keyed trace: hash the interned symbol at [rdi+0x28] (whose
                 * content is the invoked method/class path) into the 1024-bucket table.
                 * Interned symbols are stable, so a RARE method invocation keeps its own
                 * bucket instead of being overwritten by the ambient ~10k/s stream --
                 * unlike mode 0, which keys by the per-frame instance pointer rdi and
                 * therefore only ever remembers frequent occupants. The deref of rdi is
                 * exactly as safe as the target's own first instruction (mov rax,[rdi+0x20]).
                 * Bucket = {symbol, count, native}: we also record the native bound at
                 * [rdi+0x20] (stride 0x20), turning this into a symbol->native map -- the
                 * output of the load-time registration pass, readable at any time. */
                {
                    code[n++] = 0x50; /* push rax */
                    code[n++] = 0x52; /* push rdx */
                    code[n++] = 0x51; /* push rcx */
                    code[n++] = 0x49;
                    code[n++] = 0x8B;
                    code[n++] = 0x03; /* mov rax,[r11] (rdi) */
                    code[n++] = 0x48;
                    code[n++] = 0x85;
                    code[n++] = 0xC0; /* test rax,rax */
                    code[n++] = 0x74;
                    code[n++] = 0x37; /* jz skip */
                    code[n++] = 0x48;
                    code[n++] = 0x8B;
                    code[n++] = 0x40;
                    code[n++] = 0x28; /* mov rax,[rax+0x28] */
                    code[n++] = 0x48;
                    code[n++] = 0x85;
                    code[n++] = 0xC0; /* test rax,rax */
                    code[n++] = 0x74;
                    code[n++] = 0x2E; /* jz skip */
                    code[n++] = 0x48;
                    code[n++] = 0x89;
                    code[n++] = 0xC2; /* mov rdx,rax */
                    code[n++] = 0x48;
                    code[n++] = 0xC1;
                    code[n++] = 0xEA;
                    code[n++] = 0x04; /* shr rdx,4 */
                    code[n++] = 0x48;
                    code[n++] = 0x81;
                    code[n++] = 0xE2;
                    code[n++] = 0xFF;
                    code[n++] = 0x03;
                    code[n++] = 0x00;
                    code[n++] = 0x00; /* and rdx,0x3ff */
                    code[n++] = 0x48;
                    code[n++] = 0xC1;
                    code[n++] = 0xE2;
                    code[n++] = 0x05; /* shl rdx,5 (stride 0x20) */
                    {
                        uint32_t table5 = 0x4000u;
                        code[n++] = 0x49;
                        code[n++] = 0x8D;
                        code[n++] = 0x8B;
                        memcpy(code + n, &table5, 4);
                        n += 4; /* lea rcx,[r11+0x4000] */
                    }
                    code[n++] = 0x48;
                    code[n++] = 0x01;
                    code[n++] = 0xD1; /* add rcx,rdx */
                    code[n++] = 0x48;
                    code[n++] = 0x89;
                    code[n++] = 0x01; /* mov [rcx],rax (symbol) */
                    code[n++] = 0x48;
                    code[n++] = 0xFF;
                    code[n++] = 0x41;
                    code[n++] = 0x08; /* inc qword [rcx+8] */
                    code[n++] = 0x49;
                    code[n++] = 0x8B;
                    code[n++] = 0x03; /* mov rax,[r11] (rdi=record) */
                    code[n++] = 0x48;
                    code[n++] = 0x8B;
                    code[n++] = 0x40;
                    code[n++] = 0x20; /* mov rax,[rax+0x20] (native) */
                    code[n++] = 0x48;
                    code[n++] = 0x89;
                    code[n++] = 0x41;
                    code[n++] = 0x10; /* mov [rcx+0x10],rax */
                    code[n++] = 0x59; /* skip: pop rcx */
                    code[n++] = 0x5A; /* pop rdx */
                    code[n++] = 0x58; /* pop rax */
                }
            }
            if (mode == 6)
            {
                /* Symbol-watch: bump log+0x100 whenever the invoked object's interned
                 * symbol [rdi+0x28] equals the configured watch value. Used to detect a
                 * specific script method invocation (e.g. pushPage) by its stable symbol
                 * identity, independent of the per-frame instance pointer. rdi is
                 * dereferenced by the target itself, so the extra read is safe. */
                {
                    code[n++] = 0x50; /* push rax */
                    code[n++] = 0x51; /* push rcx */
                    code[n++] = 0x49;
                    code[n++] = 0x8B;
                    code[n++] = 0x03; /* mov rax,[r11] (rdi) */
                    code[n++] = 0x48;
                    code[n++] = 0x85;
                    code[n++] = 0xC0; /* test rax,rax */
                    code[n++] = 0x74;
                    code[n++] = 0x1A; /* jz skip */
                    code[n++] = 0x48;
                    code[n++] = 0x8B;
                    code[n++] = 0x40;
                    code[n++] = 0x28; /* mov rax,[rax+0x28] */
                    code[n++] = 0x48;
                    code[n++] = 0xB9;
                    memcpy(code + n, &watch, 8);
                    n += 8; /* mov rcx,watch */
                    code[n++] = 0x48;
                    code[n++] = 0x39;
                    code[n++] = 0xC8; /* cmp rax,rcx */
                    code[n++] = 0x75;
                    code[n++] = 0x07; /* jne skip */
                    code[n++] = 0x49;
                    code[n++] = 0xFF;
                    code[n++] = 0x83;
                    code[n++] = 0x00;
                    code[n++] = 0x01;
                    code[n++] = 0x00;
                    code[n++] = 0x00; /* inc qword [r11+0x100] */
                    code[n++] = 0x59; /* skip: pop rcx */
                    code[n++] = 0x58; /* pop rax */
                }
            }
        }
        if (mode == 3)
        {
            /* Argument snapshot (crash-safe): copy the rcx argument array, which
             * holds the pushed page object and the event-source string pointers,
             * into the log buffer while it is still live. rcx is only read after
             * a bounds check, and nothing it points to is dereferenced here. */
            {
                code[n++] = 0x4C;
                code[n++] = 0x8B;
                code[n++] = 0xD1; /* mov r10,rcx */
                code[n++] = 0x4C;
                code[n++] = 0x2B;
                code[n++] = 0xD4; /* sub r10,rsp */
                code[n++] = 0x49;
                code[n++] = 0x81;
                code[n++] = 0xFA;
                code[n++] = 0x00;
                code[n++] = 0x00;
                code[n++] = 0x01;
                code[n++] = 0x00; /* cmp r10,0x10000 */
                code[n++] = 0x72;
                code[n++] = 0x05; /* jb have */
                code[n++] = 0xE9;
                code[n++] = 0xAF;
                code[n++] = 0x00;
                code[n++] = 0x00;
                code[n++] = 0x00; /* jmp END */
                code[n++] = 0x4C;
                code[n++] = 0x8B;
                code[n++] = 0x11; /* mov r10,[rcx+0x0] */
                code[n++] = 0x4D;
                code[n++] = 0x89;
                code[n++] = 0x93;
                code[n++] = 0x00;
                code[n++] = 0x01;
                code[n++] = 0x00;
                code[n++] = 0x00; /* rcx[0] -> log+0x100 */
                code[n++] = 0x4C;
                code[n++] = 0x8B;
                code[n++] = 0x51;
                code[n++] = 0x08; /* mov r10,[rcx+0x8] */
                code[n++] = 0x4D;
                code[n++] = 0x89;
                code[n++] = 0x93;
                code[n++] = 0x08;
                code[n++] = 0x01;
                code[n++] = 0x00;
                code[n++] = 0x00; /* rcx[1] -> log+0x108 */
                code[n++] = 0x4C;
                code[n++] = 0x8B;
                code[n++] = 0x51;
                code[n++] = 0x10; /* mov r10,[rcx+0x10] */
                code[n++] = 0x4D;
                code[n++] = 0x89;
                code[n++] = 0x93;
                code[n++] = 0x10;
                code[n++] = 0x01;
                code[n++] = 0x00;
                code[n++] = 0x00; /* rcx[2] -> log+0x110 */
                code[n++] = 0x4C;
                code[n++] = 0x8B;
                code[n++] = 0x51;
                code[n++] = 0x18; /* mov r10,[rcx+0x18] */
                code[n++] = 0x4D;
                code[n++] = 0x89;
                code[n++] = 0x93;
                code[n++] = 0x18;
                code[n++] = 0x01;
                code[n++] = 0x00;
                code[n++] = 0x00; /* rcx[3] -> log+0x118 */
                code[n++] = 0x4C;
                code[n++] = 0x8B;
                code[n++] = 0x51;
                code[n++] = 0x20; /* mov r10,[rcx+0x20] */
                code[n++] = 0x4D;
                code[n++] = 0x89;
                code[n++] = 0x93;
                code[n++] = 0x20;
                code[n++] = 0x01;
                code[n++] = 0x00;
                code[n++] = 0x00; /* rcx[4] -> log+0x120 */
                code[n++] = 0x4C;
                code[n++] = 0x8B;
                code[n++] = 0x51;
                code[n++] = 0x28; /* mov r10,[rcx+0x28] */
                code[n++] = 0x4D;
                code[n++] = 0x89;
                code[n++] = 0x93;
                code[n++] = 0x28;
                code[n++] = 0x01;
                code[n++] = 0x00;
                code[n++] = 0x00; /* rcx[5] -> log+0x128 */
                code[n++] = 0x4C;
                code[n++] = 0x8B;
                code[n++] = 0x51;
                code[n++] = 0x30; /* mov r10,[rcx+0x30] */
                code[n++] = 0x4D;
                code[n++] = 0x89;
                code[n++] = 0x93;
                code[n++] = 0x30;
                code[n++] = 0x01;
                code[n++] = 0x00;
                code[n++] = 0x00; /* rcx[6] -> log+0x130 */
                code[n++] = 0x4C;
                code[n++] = 0x8B;
                code[n++] = 0x51;
                code[n++] = 0x38; /* mov r10,[rcx+0x38] */
                code[n++] = 0x4D;
                code[n++] = 0x89;
                code[n++] = 0x93;
                code[n++] = 0x38;
                code[n++] = 0x01;
                code[n++] = 0x00;
                code[n++] = 0x00; /* rcx[7] -> log+0x138 */
                code[n++] = 0x4C;
                code[n++] = 0x8B;
                code[n++] = 0x51;
                code[n++] = 0x40; /* mov r10,[rcx+0x40] */
                code[n++] = 0x4D;
                code[n++] = 0x89;
                code[n++] = 0x93;
                code[n++] = 0x40;
                code[n++] = 0x01;
                code[n++] = 0x00;
                code[n++] = 0x00; /* rcx[8] -> log+0x140 */
                code[n++] = 0x4C;
                code[n++] = 0x8B;
                code[n++] = 0x51;
                code[n++] = 0x48; /* mov r10,[rcx+0x48] */
                code[n++] = 0x4D;
                code[n++] = 0x89;
                code[n++] = 0x93;
                code[n++] = 0x48;
                code[n++] = 0x01;
                code[n++] = 0x00;
                code[n++] = 0x00; /* rcx[9] -> log+0x148 */
                code[n++] = 0x4C;
                code[n++] = 0x8B;
                code[n++] = 0x51;
                code[n++] = 0x50; /* mov r10,[rcx+0x50] */
                code[n++] = 0x4D;
                code[n++] = 0x89;
                code[n++] = 0x93;
                code[n++] = 0x50;
                code[n++] = 0x01;
                code[n++] = 0x00;
                code[n++] = 0x00; /* rcx[10] -> log+0x150 */
                code[n++] = 0x4C;
                code[n++] = 0x8B;
                code[n++] = 0x51;
                code[n++] = 0x58; /* mov r10,[rcx+0x58] */
                code[n++] = 0x4D;
                code[n++] = 0x89;
                code[n++] = 0x93;
                code[n++] = 0x58;
                code[n++] = 0x01;
                code[n++] = 0x00;
                code[n++] = 0x00; /* rcx[11] -> log+0x158 */
                code[n++] = 0x4C;
                code[n++] = 0x8B;
                code[n++] = 0x51;
                code[n++] = 0x60; /* mov r10,[rcx+0x60] */
                code[n++] = 0x4D;
                code[n++] = 0x89;
                code[n++] = 0x93;
                code[n++] = 0x60;
                code[n++] = 0x01;
                code[n++] = 0x00;
                code[n++] = 0x00; /* rcx[12] -> log+0x160 */
                code[n++] = 0x4C;
                code[n++] = 0x8B;
                code[n++] = 0x51;
                code[n++] = 0x68; /* mov r10,[rcx+0x68] */
                code[n++] = 0x4D;
                code[n++] = 0x89;
                code[n++] = 0x93;
                code[n++] = 0x68;
                code[n++] = 0x01;
                code[n++] = 0x00;
                code[n++] = 0x00; /* rcx[13] -> log+0x168 */
                code[n++] = 0x4C;
                code[n++] = 0x8B;
                code[n++] = 0x51;
                code[n++] = 0x70; /* mov r10,[rcx+0x70] */
                code[n++] = 0x4D;
                code[n++] = 0x89;
                code[n++] = 0x93;
                code[n++] = 0x70;
                code[n++] = 0x01;
                code[n++] = 0x00;
                code[n++] = 0x00; /* rcx[14] -> log+0x170 */
                code[n++] = 0x4C;
                code[n++] = 0x8B;
                code[n++] = 0x51;
                code[n++] = 0x78; /* mov r10,[rcx+0x78] */
                code[n++] = 0x4D;
                code[n++] = 0x89;
                code[n++] = 0x93;
                code[n++] = 0x78;
                code[n++] = 0x01;
                code[n++] = 0x00;
                code[n++] = 0x00; /* rcx[15] -> log+0x178 */
            }
        }
        if (mode == 4)
        {
            /* Invoke watch: bump log+0x100 whenever the invoked rdi equals the
             * configured watch address. Detects a specific VM object being invoked
             * at the chokepoint regardless of how its instance address changes. */
            {
                uintptr_t wv = watch;
                code[n++] = 0x50; /* push rax (preserve) */
                code[n++] = 0x49;
                code[n++] = 0xBA;
                memcpy(code + n, &wv, 8);
                n += 8; /* mov r10,watch */
                code[n++] = 0x4D;
                code[n++] = 0x39;
                code[n++] = 0x13; /* cmp [r11],r10 (rdi) */
                code[n++] = 0x0F;
                code[n++] = 0x94;
                code[n++] = 0xC0; /* sete al */
                code[n++] = 0x0F;
                code[n++] = 0xB6;
                code[n++] = 0xC0; /* movzx eax,al */
                code[n++] = 0x49;
                code[n++] = 0x01;
                code[n++] = 0x83;
                code[n++] = 0x00;
                code[n++] = 0x01;
                code[n++] = 0x00;
                code[n++] = 0x00; /* add [r11+0x100],rax */
                code[n++] = 0x58; /* pop rax */
            }
        }
        if (mode == 7)
        {
            /* Bind census: at the bind-native API the name arrives in rsi (log[8]).
             * Hash rsi into the 1024-bucket table so every distinct interned symbol
             * bound through this API is recorded, independent of the context pointer
             * rdi (constant here). rsi is only stored, never dereferenced. */
            {
                uint32_t table7 = 0x4000u;
                code[n++] = 0x50; /* push rax */
                code[n++] = 0x49;
                code[n++] = 0x8B;
                code[n++] = 0x43;
                code[n++] = 0x08; /* mov rax,[r11+8]  (rsi=name) */
                code[n++] = 0x48;
                code[n++] = 0xC1;
                code[n++] = 0xE8;
                code[n++] = 0x04; /* shr rax,4 */
                code[n++] = 0x48;
                code[n++] = 0x25;
                code[n++] = 0xFF;
                code[n++] = 0x03;
                code[n++] = 0x00;
                code[n++] = 0x00; /* and rax,0x3ff */
                code[n++] = 0x48;
                code[n++] = 0xC1;
                code[n++] = 0xE0;
                code[n++] = 0x04; /* shl rax,4 */
                code[n++] = 0x4D;
                code[n++] = 0x8D;
                code[n++] = 0x93;
                memcpy(code + n, &table7, 4);
                n += 4; /* lea r10,[r11+0x4000] */
                code[n++] = 0x49;
                code[n++] = 0x01;
                code[n++] = 0xC2; /* add r10,rax */
                code[n++] = 0x49;
                code[n++] = 0x8B;
                code[n++] = 0x43;
                code[n++] = 0x08; /* mov rax,[r11+8] */
                code[n++] = 0x49;
                code[n++] = 0x89;
                code[n++] = 0x02; /* mov [r10],rax */
                code[n++] = 0x49;
                code[n++] = 0xFF;
                code[n++] = 0x42;
                code[n++] = 0x08; /* inc qword [r10+8] */
                code[n++] = 0x58; /* pop rax */
            }
        }
    }
    memcpy(code + n, orig, displaced);
    n += displaced;
    code[n++] = 0x49;
    code[n++] = 0xBB;
    uintptr_t resume = target + displaced;
    memcpy(code + n, &resume, 8);
    n += 8;
    code[n++] = 0x41;
    code[n++] = 0xFF;
    code[n++] = 0xE3; /* jmp r11 */
    if (n > LIVE_PROBE_CODE_STRIDE)
        return -1;
    LiveProbeRecord snap;
    memset(&snap, 0, sizeof(snap));
    snap.target = target;
    snap.displaced = displaced;
    snap.mode = (uint32_t)mode;
    snap.slot = slot;
    snap.watch = watch;
    snap.active = 1;
    memcpy(snap.original, orig, displaced);
    unsigned char raw[LIVE_PROBE_RECORD_STRIDE];
    memset(raw, 0, sizeof(raw));
    memcpy(raw, &snap, sizeof(snap));
    if (verified_write(pid, record, raw, sizeof(raw)))
        return -1;
    if (verified_write(pid, stub, code, n))
        return -1;
    if (slot == 0 && mode != 9)
    {
        unsigned char zero[0x400];
        memset(zero, 0, sizeof(zero));
        if (verified_write(pid, log, zero, sizeof(zero)))
            return -1;
        static unsigned char zobj[LIVE_PROBE_LOG_SIZE - 0x4000u];
        if (verified_write(pid, log + 0x4000, zobj, sizeof(zobj)))
            return -1;
    }
    unsigned char patch[0x40];
    patch[0] = 0xFF;
    patch[1] = 0x25;
    patch[2] = 0;
    patch[3] = 0;
    patch[4] = 0;
    patch[5] = 0;
    memcpy(patch + 6, &stub, 8);
    for (uint32_t i = 14; i < displaced; i++)
        patch[i] = 0x90;
    if (make_rwx(pid, target, displaced))
        return -1;
    if (verified_write(pid, target, patch, displaced))
        return -1;
    return 0;
}
int gt7_live_probe_install(uintptr_t target, uint32_t displaced, int mode, uintptr_t watch)
{
    return gt7_live_probe_install_slot(target, displaced, mode, watch, 0, LIVE_TRACE_CFG(0, 1, 0));
}
int gt7_live_probe_remove_slot(uint32_t slot)
{
    pid_t pid;
    uintptr_t base, address;
    LiveMailbox state;
    if (slot >= LIVE_PROBE_SLOTS)
        return -1;
    if (game_process(&pid, &base) || live_resolve(pid, base, &address, &state) || !state.enabled || !state.allocation)
        return -1;
    LiveProbeRecord snap;
    if (read_mem(pid, probe_record(state.allocation, slot), &snap, sizeof(snap)))
        return -1;
    if (!snap.active || !snap.target || snap.displaced < 14 || snap.displaced > 0x40)
        return -1;
    if (make_rwx(pid, snap.target, snap.displaced))
        return -1;
    if (verified_write(pid, snap.target, snap.original, snap.displaced))
        return -1;
    uint64_t zero = 0;
    if (verified_write(pid, probe_record(state.allocation, slot), &zero, 8))
        return -1;
    return 0;
}
int gt7_live_probe_remove(void)
{
    unsigned removed = 0;
    for (uint32_t slot = 0; slot < LIVE_PROBE_SLOTS; slot++)
        if (!gt7_live_probe_remove_slot(slot))
            removed++;
    return removed ? 0 : -1;
}
/* Symbol names for the pointers the trace records reference. The chain is
 * symbol record +0x10 -> name record +0x00 -> NUL-terminated text. Pointers
 * are stable for the life of a game process, so the cache is keyed by pointer
 * and dropped when the game process changes. */
#define LIVE_NAME_CACHE 256
typedef struct
{
    uintptr_t ptr;
    char name[48];
} LiveNameEntry;
static LiveNameEntry live_name_cache[LIVE_NAME_CACHE];
static pid_t live_name_pid;
static const char *live_name(pid_t pid, uintptr_t sym)
{
    if (!sym)
        return "";
    if (live_name_pid != pid)
    {
        memset(live_name_cache, 0, sizeof(live_name_cache));
        live_name_pid = pid;
    }
    uint32_t hash = (uint32_t)((sym >> 4) & (LIVE_NAME_CACHE - 1));
    for (uint32_t i = 0; i < LIVE_NAME_CACHE; i++)
    {
        LiveNameEntry *e = &live_name_cache[(hash + i) & (LIVE_NAME_CACHE - 1)];
        if (e->ptr == sym)
            return e->name;
        if (!e->ptr)
        {
            uintptr_t name_record = 0, string_ptr = 0;
            e->ptr = sym;
            e->name[0] = 0;
            if (!read_mem(pid, sym + 0x10, &name_record, 8) && name_record &&
                !read_mem(pid, name_record, &string_ptr, 8) && string_ptr)
            {
                unsigned char raw[47];
                if (!read_mem(pid, string_ptr, raw, sizeof(raw)))
                {
                    unsigned j = 0;
                    for (; j < sizeof(raw) && raw[j]; j++)
                        e->name[j] = (raw[j] >= 32 && raw[j] < 127) ? (char)raw[j] : '?';
                    e->name[j] = 0;
                }
            }
            return e->name;
        }
    }
    return "";
}
/* Initialise (or re-initialise) the trace ring. The epoch is bumped so records
 * still sitting in the ring from an earlier run are rejected instead of being
 * reported as new. */
int gt7_live_trace_init(void)
{
    pid_t pid;
    uintptr_t base, address;
    LiveMailbox state;
    if (game_process(&pid, &base) || live_resolve(pid, base, &address, &state) || !state.enabled || !state.allocation)
        return -1;
    uintptr_t hdr = state.allocation + LIVE_TRACE_HEADER;
    LiveTraceHeader old;
    uint32_t epoch = 0;
    if (!read_mem(pid, hdr, &old, sizeof(old)) && old.magic == LIVE_TRACE_MAGIC)
        epoch = old.epoch;
    LiveTraceHeader next;
    memset(&next, 0, sizeof(next));
    next.magic = LIVE_TRACE_MAGIC;
    next.mask = LIVE_TRACE_MASK;
    next.sites = LIVE_PROBE_SLOTS;
    next.epoch = epoch + 1;
    if (verified_write(pid, hdr, &next, sizeof(next)))
        return -1;
    return 0;
}
/* Compact JSON for every record written since *since. A symbol dictionary is
 * emitted alongside so a recurring pointer costs one string, not one per
 * event. *since is advanced past the batch. */
/* Copy a symbol name into a JSON string body. Names come from the game's
 * interned string table and are normally plain identifiers, but a stray
 * quote or control byte must not break the document. */
static uint32_t trace_json_name(char *dst, uint32_t size, const char *src)
{
    uint32_t at = 0;
    for (; src && *src; src++)
    {
        unsigned char c = (unsigned char)*src;
        const char *esc = 0;
        if (c == '"')
            esc = "\\\"";
        else if (c == '\\')
            esc = "\\\\";
        else if (c == '\n')
            esc = "\\n";
        else if (c == '\r')
            esc = "\\r";
        else if (c == '\t')
            esc = "\\t";
        else if (c < 32)
            esc = "?";
        if (esc)
        {
            uint32_t n = (uint32_t)strlen(esc);
            if (at + n >= size)
                break;
            memcpy(dst + at, esc, n);
            at += n;
        }
        else
        {
            if (at + 1 >= size)
                break;
            dst[at++] = (char)c;
        }
    }
    if (size)
        dst[at < size ? at : size - 1] = 0;
    return at;
}
int gt7_live_trace_report(char *out, uint32_t size, uint64_t *since, uint32_t max)
{
    pid_t pid;
    uintptr_t base, address;
    LiveMailbox state;
    if (!out || !since || size < 512)
        return -1;
    if (game_process(&pid, &base) || live_resolve(pid, base, &address, &state) || !state.enabled || !state.allocation)
        return -1;
    if (!max || max > LIVE_TRACE_MAX)
        max = LIVE_TRACE_MAX;
    uintptr_t hdr = state.allocation + LIVE_TRACE_HEADER;
    LiveTraceHeader h;
    if (read_mem(pid, hdr, &h, sizeof(h)))
        return -1;
    if (h.magic != LIVE_TRACE_MAGIC)
    {
        snprintf(out, size, "{\"ready\":false,\"count\":0,\"since\":%llu,\"next\":%llu,\"lost\":0,\"syms\":{},\"events\":[]}",
                 (unsigned long long)*since, (unsigned long long)*since);
        return 0;
    }
    uint64_t count = h.count, cur = *since, lost = 0;
    if (cur > count)
        cur = count;
    if (count - cur > LIVE_TRACE_COUNT)
    {
        lost = count - cur - LIVE_TRACE_COUNT;
        cur = count - LIVE_TRACE_COUNT;
    }
    uint64_t available = count - cur;
    uint32_t take = (uint32_t)(available < max ? available : max);
    static LiveTraceRecord records[LIVE_TRACE_MAX];
    if (take)
    {
        uintptr_t ring = state.allocation + LIVE_TRACE_RING;
        uint32_t first = (uint32_t)(cur & LIVE_TRACE_MASK);
        uint32_t head = (first + take > LIVE_TRACE_COUNT) ? (LIVE_TRACE_COUNT - first) : take;
        if (read_mem(pid, ring + (uintptr_t)first * sizeof(LiveTraceRecord), records, (size_t)head * sizeof(LiveTraceRecord)))
            return -1;
        if (take > head && read_mem(pid, ring, records + head, (size_t)(take - head) * sizeof(LiveTraceRecord)))
            return -1;
    }
    uintptr_t syms[128];
    uint32_t nsym = 0;
    for (uint32_t i = 0; i < take; i++)
    {
        const LiveTraceRecord *rec = &records[i];
        if (rec->seq != cur + i + 1 || rec->epoch != h.epoch)
        {
            lost++;
            continue;
        }
        if (!rec->sym)
            continue;
        int seen = 0;
        for (uint32_t k = 0; k < nsym; k++)
            if (syms[k] == rec->sym)
            {
                seen = 1;
                break;
            }
        if (!seen && nsym < 128)
            syms[nsym++] = rec->sym;
    }
    int at = snprintf(out, size, "{\"ready\":true,\"count\":%llu,\"since\":%llu,\"next\":%llu,\"lost\":%llu,\"epoch\":%u,\"syms\":{",
                      (unsigned long long)count, (unsigned long long)cur, (unsigned long long)(cur + take),
                      (unsigned long long)lost, (unsigned)h.epoch);
    for (uint32_t i = 0; i < nsym; i++)
    {
        if (at < 0 || (uint32_t)at >= size)
            break;
        char name[96];
        trace_json_name(name, sizeof(name), live_name(pid, syms[i]));
        at += snprintf(out + at, (size_t)(size - (uint32_t)at), "%s\"%s\"", i ? "," : "", name);
    }
    if (at >= 0 && (uint32_t)at < size)
        at += snprintf(out + at, (size_t)(size - (uint32_t)at), "},");
    if (at >= 0 && (uint32_t)at < size)
        at += snprintf(out + at, (size_t)(size - (uint32_t)at), "\"events\":[");
    uint32_t emitted = 0;
    for (uint32_t i = 0; i < take; i++)
    {
        const LiveTraceRecord *rec = &records[i];
        if (rec->seq != cur + i + 1 || rec->epoch != h.epoch)
            continue;
        if (at < 0 || (uint32_t)at >= size - 192)
            break;
        int idx = -1;
        if (rec->sym)
            for (uint32_t k = 0; k < nsym; k++)
                if (syms[k] == rec->sym)
                {
                    idx = (int)k;
                    break;
                }
        at += snprintf(out + at, (size_t)(size - (uint32_t)at), "%s[%u,%llu,%d,\"0x%llx\",\"0x%llx\",\"0x%llx\",\"0x%llx\"]",
                       emitted ? "," : "", (unsigned)rec->site, (unsigned long long)rec->tsc, idx,
                       (unsigned long long)rec->rdi, (unsigned long long)rec->rsi, (unsigned long long)rec->ret,
                       (unsigned long long)rec->native);
        emitted++;
    }
    if (at >= 0 && (uint32_t)at < size)
        at += snprintf(out + at, (size_t)(size - (uint32_t)at), "],\"emitted\":%u}", emitted);
    *since = cur + take;
    return 0;
}
/* Install the default observation set and initialise the ring. Sites are
 * addressed as RVAs from the module image base so the set survives a moving
 * base. A site whose slot is already hooked is restored first. */
int gt7_live_hooks_auto(void)
{
    pid_t pid;
    uintptr_t base, address;
    LiveMailbox state;
    if (game_process(&pid, &base) || live_resolve(pid, base, &address, &state) || !state.enabled || !state.allocation)
        return -1;
    if (gt7_live_trace_init())
        return -1;
    unsigned installed = 0;
    for (uint32_t i = 0; i < LIVE_TRACE_SITE_COUNT; i++)
    {
        const LiveTraceSite *site = &trace_sites[i];
        uint64_t cfg = LIVE_TRACE_CFG(site->slot, site->deref, site->sample);
        gt7_live_probe_remove_slot(site->slot);
        if (!gt7_live_probe_install_slot(base + site->rva, site->displaced, 9, 0, site->slot, cfg))
            installed++;
    }
    return installed ? 0 : -1;
}
int gt7_live_hooks_list(char *out, uint32_t size)
{
    pid_t pid;
    uintptr_t base, address;
    LiveMailbox state;
    if (!out || size < 128)
        return -1;
    if (game_process(&pid, &base) || live_resolve(pid, base, &address, &state) || !state.enabled || !state.allocation)
        return -1;
    LiveTraceHeader h;
    int trace_ready = !read_mem(pid, state.allocation + LIVE_TRACE_HEADER, &h, sizeof(h)) && h.magic == LIVE_TRACE_MAGIC;
    int at = snprintf(out, size, "{\"traceReady\":%s,\"count\":%llu,\"slots\":[",
                      trace_ready ? "true" : "false", (unsigned long long)(trace_ready ? h.count : 0));
    unsigned shown = 0;
    for (uint32_t slot = 0; slot < LIVE_PROBE_SLOTS; slot++)
    {
        LiveProbeRecord snap;
        if (read_mem(pid, probe_record(state.allocation, slot), &snap, sizeof(snap)))
            continue;
        if (!snap.active || !snap.target)
            continue;
        const char *label = "";
        uint32_t rva = (uint32_t)(snap.target - base);
        for (uint32_t i = 0; i < LIVE_TRACE_SITE_COUNT; i++)
            if (trace_sites[i].rva == rva)
                label = trace_sites[i].label;
        if (at < 0 || (uint32_t)at >= size - 192)
            break;
        at += snprintf(out + at, (size_t)(size - (uint32_t)at),
                       "%s{\"slot\":%u,\"rva\":\"0x%x\",\"target\":\"0x%llx\",\"len\":%u,\"mode\":%u,\"label\":\"%s\"}",
                       shown ? "," : "", (unsigned)slot, (unsigned)rva, (unsigned long long)snap.target,
                       (unsigned)snap.displaced, (unsigned)snap.mode, label);
        shown++;
    }
    if (at >= 0 && (uint32_t)at < size)
        at += snprintf(out + at, (size_t)(size - (uint32_t)at), "],\"installed\":%u}", shown);
    return 0;
}
int gt7_live_probe_read(uintptr_t *words, uint32_t count)
{
    pid_t pid;
    uintptr_t base, address;
    LiveMailbox state;
    if (!words || count < 9 || game_process(&pid, &base) || live_resolve(pid, base, &address, &state) || !state.enabled || !state.allocation)
        return -1;
    return read_mem(pid, state.allocation + LIVE_PROBE_LOG, words, count * 8) ? -1 : 0;
}
int gt7_live_probe_history(uintptr_t *words, uint32_t count, uint32_t *next)
{
    pid_t pid;
    uintptr_t base, address;
    LiveMailbox state;
    uint32_t cursor = 0;
    if (!words || count < LIVE_PROBE_RING_COUNT * LIVE_PROBE_RING_WORDS || game_process(&pid, &base) || live_resolve(pid, base, &address, &state) || !state.enabled || !state.allocation)
        return -1;
    if (read_mem(pid, state.allocation + LIVE_PROBE_LOG + 0x80, &cursor, sizeof(cursor)) ||
        read_mem(pid, state.allocation + LIVE_PROBE_LOG + LIVE_PROBE_RING, words, LIVE_PROBE_RING_COUNT * LIVE_PROBE_RING_WORDS * 8))
        return -1;
    if (next)
        *next = cursor;
    return 0;
}
#endif
static int menu_clone_name(pid_t pid, uintptr_t node, const char *expected)
{
    uintptr_t name;
    char actual[16];
    if (read_mem(pid, node + HUD_OFF_NAME, &name, sizeof(name)) ||
        !hud_ptr(name) || read_mem(pid, name, actual, sizeof(actual)))
        return 0;
    return !memcmp(actual, expected, strlen(expected) + 1);
}

static uintptr_t menu_clone_template(pid_t pid, uintptr_t option)
{
    uintptr_t type, parent, box, row, tail, source = 0;
    uint32_t stage, count;
    if (option < LIVE_ARENA_LOW || option >= LIVE_ARENA_HIGH - 0x408u ||
        read_mem(pid, option, &type, sizeof(type)) || type != LIVE_MENU_OPTION_VA ||
        read_mem(pid, option + 0x30, &parent, sizeof(parent)) ||
        !hud_ptr(parent) || !menu_clone_name(pid, parent, "RaceInfo") ||
        read_mem(pid, option + 0x400, &stage, sizeof(stage)) || stage ||
        read_mem(pid, option + 0x3c8, &box, sizeof(box)) ||
        !hud_ptr(box) || !menu_clone_name(pid, box, "VBox") ||
        read_mem(pid, box + 0x2ec, &count, sizeof(count)) ||
        count != LIVE_MENU_STOCK_ROWS ||
        read_mem(pid, box + 0x2c8, &row, sizeof(row)) ||
        read_mem(pid, box + 0x2d0, &tail, sizeof(tail)))
        return 0;

    /* The linked list exists before GT7 opens the popup and caches a vector. */
    for (unsigned i = 0; i < LIVE_MENU_STOCK_ROWS; i++)
    {
        uintptr_t origin, next;
        if (!hud_ptr(row) || read_mem(pid, row, &type, sizeof(type)) ||
            type != LIVE_MENU_ITEM_VA ||
            read_mem(pid, row + 0x30, &parent, sizeof(parent)) || parent != box ||
            read_mem(pid, row + 0x68, &origin, sizeof(origin)) || !hud_ptr(origin) ||
            (source && origin != source) ||
            read_mem(pid, row + 0xa8, &next, sizeof(next)) ||
            (i + 1 == LIVE_MENU_STOCK_ROWS && (row != tail || next)))
            return 0;
        source = origin;
        row = next;
    }

    if (source < LIVE_ARENA_LOW || source >= LIVE_ARENA_HIGH - 0x300u ||
        read_mem(pid, source, &type, sizeof(type)) || type != LIVE_MENU_ITEM_VA ||
        !menu_clone_name(pid, source, "PulldownItem") ||
        read_mem(pid, source + 0x30, &parent, sizeof(parent)) ||
        !hud_ptr(parent) || !menu_clone_name(pid, parent, "hidden"))
        return 0;
    return source;
}

static int menu_install_close(pid_t pid, uintptr_t allocation, uintptr_t mailbox)
{
    static const unsigned char original[] = {
        0x49,
        0x89,
        0xf6,
        0x48,
        0x89,
        0xfb,
        0x49,
        0x8b,
        0x07,
        0x48,
        0x89,
        0x45,
        0xe0,
        0x85,
        0xd2,
    };
    /* The stock prologue leaves RSP 16-byte aligned here. The ten pushes
     * preserve that alignment and match the saved register layout. */
    static const unsigned char save[] = {
        0x9c,
        0x50,
        0x51,
        0x52,
        0x56,
        0x57,
        0x41,
        0x50,
        0x41,
        0x51,
        0x41,
        0x52,
        0x41,
        0x53,
        0x48,
        0x89,
        0xe7, /* mov rdi, rsp */
        0x48,
        0xbe, /* movabs rsi, mailbox */
    };
    static const unsigned char handler_arg[] = {0x48, 0xb8}; /* movabs rax, handler */
    static const unsigned char dispatch[] = {
        0xff,
        0xd0, /* call rax */
        0x85,
        0xc0, /* test eax, eax */
        0x74,
        0x0b, /* jz restore */
        0x48,
        0x83,
        0xc4,
        0x78, /* add rsp, 80 + 0x28 */
        0x5b,
        0x41,
        0x5e,
        0x41,
        0x5f, /* pop rbx, r14, r15 */
        0x5d,
        0xc3, /* pop rbp; ret */
    };
    static const unsigned char restore[] = {
        0x41,
        0x5b,
        0x41,
        0x5a,
        0x41,
        0x59,
        0x41,
        0x58,
        0x5f,
        0x5e,
        0x5a,
        0x59,
        0x58,
        0x9d,
    };
    static const unsigned char jump[] = {0xff, 0x25, 0, 0, 0, 0};
    const uintptr_t site = LIVE_MENU_CLOSE_VA;
    const uintptr_t stub = allocation + LIVE_MENU_CLOSE_STUB;
    const uintptr_t handler = allocation + LIVE_MENU_CLOSE;
    const uintptr_t resume = site + sizeof(original);
    unsigned char patch[sizeof(original)], actual[sizeof(original)];
    memset(patch, 0x90, sizeof(patch));
    memcpy(patch, jump, sizeof(jump));
    memcpy(patch + sizeof(jump), &stub, sizeof(stub));
    if (read_mem(pid, site, actual, sizeof(actual)))
        return -1;
    if (!memcmp(actual, patch, sizeof(actual)))
        return 0;
    if (memcmp(actual, original, sizeof(actual)))
        return -1;

    unsigned char code[LIVE_MENU_CLOSE_STUB_SIZE];
    size_t at = 0;
    memcpy(code + at, save, sizeof(save));
    at += sizeof(save);
    memcpy(code + at, &mailbox, sizeof(mailbox));
    at += sizeof(mailbox);
    memcpy(code + at, handler_arg, sizeof(handler_arg));
    at += sizeof(handler_arg);
    memcpy(code + at, &handler, sizeof(handler));
    at += sizeof(handler);
    memcpy(code + at, dispatch, sizeof(dispatch));
    at += sizeof(dispatch);
    memcpy(code + at, restore, sizeof(restore));
    at += sizeof(restore);
    memcpy(code + at, original, sizeof(original));
    at += sizeof(original);
    memcpy(code + at, jump, sizeof(jump));
    at += sizeof(jump);
    memcpy(code + at, &resume, sizeof(resume));
    at += sizeof(resume);

    if (verified_write(pid, stub, code, at) ||
        make_rwx(pid, site, sizeof(patch)))
        return -1;
    if (verified_write(pid, site, patch, sizeof(patch)))
    {
        if (verified_write(pid, site, original, sizeof(original)))
            engine_log("Race Info Display: close code could not be restored");
        return -1;
    }
    return 0;
}

static int menu_copy_available(pid_t pid)
{
    static const unsigned char prologue[] = {
        0x55,
        0x48,
        0x89,
        0xe5,
        0x41,
        0x57,
        0x41,
        0x56,
        0x41,
        0x55,
        0x41,
        0x54,
        0x53,
        0x48,
        0x83,
        0xec,
        0x18,
    };
    unsigned char actual[sizeof(prologue)];
    return !read_mem(pid, LIVE_MENU_COPY_VA, actual, sizeof(actual)) &&
           !memcmp(actual, prologue, sizeof(actual));
}

static int menu_queue(pid_t pid, uintptr_t address, const LiveMailbox *state,
                      uintptr_t receiver, int attach)
{
    const uintptr_t target = LIVE_MENU_COPY_VA;
    if (state->base != LIVE_IMAGE_BASE || !state->enabled || !menu_copy_available(pid))
        return -1;
    if (state->menu_call_state == MENU_CALL_QUEUED || state->menu_call_state == MENU_CALL_RUNNING)
        return -2;
    if (attach && !state->menu_count)
        return -1;
    if (attach && state->menu_active_option && state->menu_active_option != receiver)
    {
        uintptr_t box, tail;
        if (!read_mem(pid, state->menu_active_option + 0x3c8, &box, sizeof(box)) &&
            box == state->menu_active_box &&
            !read_mem(pid, box + 0x2d0, &tail, sizeof(tail)) && tail == state->menu_active_row)
            return -2;
    }
    uintptr_t source = menu_clone_template(pid, receiver);
    if (!source)
        return -1;
    if (attach && menu_install_close(pid, state->allocation, address))
        return -1;
    uintptr_t option = attach ? receiver : 0;
    uint32_t zero = 0, queued = MENU_CALL_QUEUED;
    if (verified_write(pid, address + offsetof(LiveMailbox, menu_call_target), &target, 8) ||
        verified_write(pid, address + offsetof(LiveMailbox, menu_call_receiver), &source, 8) ||
        verified_write(pid, address + offsetof(LiveMailbox, menu_install_option), &option, 8) ||
        verified_write(pid, address + offsetof(LiveMailbox, menu_call_argc), &zero, 4) ||
        verified_write(pid, address + offsetof(LiveMailbox, menu_call_result), &zero, 4) ||
        verified_write(pid, address + offsetof(LiveMailbox, menu_call_state), &queued, 4))
        return -1;
    return 0;
}

#ifdef GT7_DIAGNOSTICS
int gt7_live_menu_call(uintptr_t target, uintptr_t receiver, unsigned argc,
                       uintptr_t args, unsigned *result)
{
    pid_t pid;
    uintptr_t base, address;
    LiveMailbox state;
    if (result)
        *result = 0;
    if (target != LIVE_MENU_COPY_VA || argc || args > 1 ||
        game_process(&pid, &base) || live_resolve(pid, base, &address, &state))
        return -1;
    int rc = menu_queue(pid, address, &state, receiver, args != 0);
    if (rc)
        return rc;
    for (unsigned i = 0; i < 150; i++)
    {
        usleep(10000);
        if (read_mem(pid, address, &state, sizeof(state)))
            return -3;
        if (result)
            *result = state.menu_call_result;
        if (state.menu_call_state >= MENU_CALL_DONE && state.menu_call_state <= MENU_CALL_FAILED)
            return state.menu_call_state == MENU_CALL_DONE ? 0 : -1;
    }
    return -3;
}
#endif

static int live_menu_active;

int gt7_live_menu_sync(int expected_pid, const char labels[][LIVE_MENU_LABEL],
                       const uint8_t *hidden, uint32_t count, uint32_t *acknowledged,
                       uint8_t events[LIVE_MENU_EVENTS], uint32_t *sequence)
{
    pid_t pid;
    uintptr_t base, address;
    LiveMailbox state;
    if (!count || count > LIVE_MENU_MAX || game_process(&pid, &base) || pid != expected_pid ||
        live_resolve(pid, base, &address, &state) || !state.enabled || !state.allocation)
        return -1;

    const uintptr_t control = state.allocation + LIVE_MENU_CONTROL;
    static LiveMenuControl current;
    if (read_mem(pid, control, &current, sizeof(current)))
        return -1;
    live_menu_active = state.menu_active_option != 0;
    if (!state.menu_count)
    {
        if (base != LIVE_IMAGE_BASE || !menu_copy_available(pid) ||
            menu_install_close(pid, state.allocation, address) ||
            verified_write(pid, control + offsetof(LiveMenuControl, labels),
                           labels, count * LIVE_MENU_LABEL) ||
            verified_write(pid, control + offsetof(LiveMenuControl, hidden), hidden, count) ||
            verified_write(pid, address + offsetof(LiveMailbox, menu_count), &count, sizeof(count)))
            return -1;
    }
    else if (state.menu_count != count || memcmp(current.labels, labels, count * LIVE_MENU_LABEL))
        return -1;
    else if (memcmp(current.hidden, hidden, count))
    {
        uint32_t revision = current.label_sequence + 1;
        if (verified_write(pid, control + offsetof(LiveMenuControl, hidden), hidden, count) ||
            verified_write(pid, control + offsetof(LiveMenuControl, label_sequence),
                           &revision, sizeof(revision)))
            return -1;
    }

    /* Read the producer's sequence before the ring. Unacknowledged slots
     * are never overwritten by the bridge. */
    *acknowledged = current.acknowledged;
    *sequence = state.menu_toggle_sequence;
    memcpy(events, current.events, LIVE_MENU_EVENTS);
    if (state.menu_candidate && state.menu_active_option &&
        state.menu_active_option != state.menu_candidate &&
        state.menu_call_state != MENU_CALL_RUNNING &&
        state.menu_call_state != MENU_CALL_QUEUED)
        (void)menu_queue(pid, address, &state, state.menu_candidate, 1);
    return 0;
}

int gt7_live_menu_active(void)
{
    return live_menu_active;
}

int gt7_live_menu_acknowledge(int expected_pid, uint32_t sequence,
                              const uint8_t *hidden, uint32_t count)
{
    pid_t pid;
    uintptr_t base, address;
    LiveMailbox state;
    if (!count || count > LIVE_MENU_MAX || game_process(&pid, &base) || pid != expected_pid ||
        live_resolve(pid, base, &address, &state) || !state.allocation ||
        state.menu_count != count)
        return -1;
    uintptr_t control = state.allocation + LIVE_MENU_CONTROL;
    uintptr_t label_sequence = control + offsetof(LiveMenuControl, label_sequence);
    uint32_t revision;
    if (read_mem(pid, label_sequence, &revision, sizeof(revision)) ||
        verified_write(pid, control + offsetof(LiveMenuControl, hidden), hidden, count))
        return -1;
    revision++;
    if (verified_write(pid, label_sequence, &revision, sizeof(revision)))
        return -1;
    return verified_write(pid, control + offsetof(LiveMenuControl, acknowledged),
                          &sequence, sizeof(sequence));
}
#ifdef GT7_DIAGNOSTICS
#define GT7_SNAPSHOT_MAX 0x20000000u
static unsigned char *snapshot_data;
static uintptr_t snapshot_address;
static unsigned snapshot_length;
int gt7_live_snapshot(uintptr_t address, unsigned length)
{
    pid_t pid;
    uintptr_t base;
    if (!length || length > GT7_SNAPSHOT_MAX || game_process(&pid, &base))
        return -2;
    unsigned char *buffer = malloc(length);
    if (!buffer)
        return -1;
    /* The save region is a set of mappings with holes; read in chunks and
     * zero-fill anything unmapped so the snapshot never spans a fault. */
    unsigned read_ok = 0;
    for (unsigned off = 0; off < length;)
    {
        unsigned want = length - off;
        if (want > 0x100000)
            want = 0x100000;
        if (read_mem(pid, address + off, buffer + off, want))
            memset(buffer + off, 0, want);
        else
            read_ok += want;
        off += want;
    }
    if (!read_ok)
    {
        free(buffer);
        return -2;
    }
    free(snapshot_data);
    snapshot_data = buffer;
    snapshot_address = address;
    snapshot_length = length;
    return 0;
}
void gt7_live_snapshot_clear(void)
{
    free(snapshot_data);
    snapshot_data = NULL;
    snapshot_address = 0;
    snapshot_length = 0;
}
static int snapshot_emit(pid_t pid, char *out, unsigned *used, unsigned size, uintptr_t base, const unsigned char *old, unsigned start, unsigned end, unsigned *runs, unsigned *bytes)
{
    static const char d[] = "0123456789abcdef";
    while (start < end)
    {
        unsigned len = end - start;
        if (len > 256)
            len = 256;
        unsigned need = len * 4 + 80;
        if (*used + need >= size)
            return -1;
        unsigned char fresh[256];
        if (read_mem(pid, base + start, fresh, len))
            return -1;
        *used += (unsigned)snprintf(out + *used, size - *used, "%s{\"off\":\"0x%x\",\"len\":%u,\"old\":\"", (*runs ? "," : ""), start, len);
        for (unsigned i = 0; i < len; i++)
        {
            out[(*used)++] = d[old[start + i] >> 4];
            out[(*used)++] = d[old[start + i] & 15];
        }
        memcpy(out + *used, "\",\"new\":\"", 9);
        *used += 9;
        for (unsigned i = 0; i < len; i++)
        {
            out[(*used)++] = d[fresh[i] >> 4];
            out[(*used)++] = d[fresh[i] & 15];
        }
        memcpy(out + *used, "\"}", 2);
        *used += 2;
        (*runs)++;
        *bytes += len;
        start += len;
    }
    return 0;
}
int gt7_live_snapshot_diff(char *out, unsigned size, unsigned *changed_bytes, unsigned *changed_runs)
{
    pid_t pid;
    uintptr_t base;
    if (!out || !size || !snapshot_data || game_process(&pid, &base))
        return -2;
    unsigned used = 0, runs = 0, bytes = 0;
    int truncated = 0;
    int n = snprintf(out, size, "{\"addr\":\"0x%llx\",\"len\":%u,\"windows\":[", (unsigned long long)snapshot_address, snapshot_length);
    if (n < 0 || (unsigned)n >= size)
        return -2;
    used = (unsigned)n;
    unsigned char chunk[65536];
    const unsigned GAP = 8, MAXWINDOWS = 2048;
    unsigned run_start = 0, run_end = 0;
    int in_run = 0;
    for (unsigned off = 0; off < snapshot_length && !truncated;)
    {
        unsigned want = snapshot_length - off;
        if (want > sizeof(chunk))
            want = (unsigned)sizeof(chunk);
        if (read_mem(pid, snapshot_address + off, chunk, want))
        {
            if (in_run)
            {
                if (runs >= MAXWINDOWS || snapshot_emit(pid, out, &used, size, snapshot_address, snapshot_data, run_start, run_end, &runs, &bytes))
                    truncated = 1;
                in_run = 0;
            }
            off += want;
            continue;
        }
        for (unsigned i = 0; i < want; i++)
        {
            unsigned p = off + i;
            if (chunk[i] != snapshot_data[p])
            {
                if (!in_run)
                {
                    run_start = p;
                    in_run = 1;
                }
                run_end = p + 1;
            }
            else if (in_run && p - run_end >= GAP)
            {
                if (runs >= MAXWINDOWS || snapshot_emit(pid, out, &used, size, snapshot_address, snapshot_data, run_start, run_end, &runs, &bytes))
                {
                    truncated = 1;
                    in_run = 0;
                    break;
                }
                in_run = 0;
            }
        }
        off += want;
    }
    if (!truncated && in_run && (runs >= MAXWINDOWS || snapshot_emit(pid, out, &used, size, snapshot_address, snapshot_data, run_start, run_end, &runs, &bytes)))
        truncated = 1;
    if (changed_runs)
        *changed_runs = runs;
    if (changed_bytes)
        *changed_bytes = bytes;
    if (used < size)
        used += (unsigned)snprintf(out + used, size - used, ",\"runs\":%u,\"changed\":%u,\"truncated\":%s}", runs, bytes, truncated ? "true" : "false");
    return (int)used;
}
int gt7_live_mapinfo(char *out, uint32_t size)
{
    pid_t pid;
    uintptr_t base;
    if (!out || !size || game_process(&pid, &base))
        return -1;
    int mib[] = {CTL_KERN, KERN_PROC, KERN_PROC_VMMAP, (int)pid};
    size_t need = 0;
    if (sysctl(mib, 4, NULL, &need, NULL, 0) || !need)
        return -2;
    unsigned char *data = malloc(need);
    if (!data)
        return -2;
    if (sysctl(mib, 4, data, &need, NULL, 0))
    {
        free(data);
        return -2;
    }
    uint32_t used = 0;
    for (size_t at = 0; at + offsetof(struct kinfo_vmentry, kve_path) <= need;)
    {
        struct kinfo_vmentry *v = (void *)(data + at);
        int record = v->kve_structsize;
        if (record < (int)offsetof(struct kinfo_vmentry, kve_path) || record <= 0 || at + (size_t)record > need)
            break;
        const char *path = (record > (int)offsetof(struct kinfo_vmentry, kve_path)) ? (const char *)v->kve_path : "";
        int n = snprintf(out + used, size - used, "%llx-%llx %c%c%c%s%s\n",
                         (unsigned long long)v->kve_start, (unsigned long long)v->kve_end,
                         (v->kve_protection & 1) ? 'r' : '-', (v->kve_protection & 2) ? 'w' : '-', (v->kve_protection & 4) ? 'x' : '-',
                         path[0] ? " " : "", path);
        if (n < 0 || (uint32_t)n >= size - used)
            break;
        used += (uint32_t)n;
        at += (size_t)record;
    }
    out[used] = 0;
    return used ? (int)used : -1;
}
int gt7_live_find(uintptr_t address, uint32_t length, const char *needle, uint32_t needle_length, uintptr_t *hits, uint32_t max_hits, uint32_t *out_count)
{
    pid_t pid;
    uintptr_t base;
    if (!needle || !needle_length || !hits || !out_count || !length || game_process(&pid, &base))
        return -1;
    uint32_t remaining = length, count = 0;
    uintptr_t a = address;
    unsigned char chunk[4096];
    while (remaining && count < max_hits)
    {
        uint32_t want = remaining < sizeof(chunk) ? remaining : (uint32_t)sizeof(chunk);
        if (read_mem(pid, a, chunk, want))
        {
            uintptr_t step = 0x1000 - (a & 0xfff);
            if (step > remaining)
                break;
            a += step;
            remaining -= (uint32_t)step;
            continue;
        }
        for (uint32_t i = 0; i + needle_length <= want && count < max_hits; i++)
            if (!memcmp(chunk + i, needle, needle_length))
                hits[count++] = a + i;
        a += want;
        remaining -= want;
    }
    *out_count = count;
    return 0;
}
int gt7_live_peek(uintptr_t address, void *buffer, uint32_t length)
{
    pid_t pid;
    uintptr_t base;
    if (!buffer || !length || game_process(&pid, &base))
        return -1;
    return read_mem(pid, address, buffer, length) ? -1 : 0;
}
#endif

int gt7_game_pid(int *pid, uintptr_t *base)
{
    pid_t p;
    if (!pid || !base || game_process(&p, base))
        return -1;
    *pid = (int)p;
    return 0;
}
int gt7_game_read(int pid, uintptr_t address, void *data, size_t size)
{
    return (data && size && !read_mem((pid_t)pid, address, data, size)) ? 0 : -1;
}
int gt7_game_write(int pid, uintptr_t address, const void *data, size_t size)
{
    int p;
    uintptr_t base;
    if (!data || !size || gt7_game_pid(&p, &base) || p != pid)
        return -1;
    /* Data only: the executable image starts at the base and ends before the read-only data. */
    if (address < base + GT7_CODE_SIZE && address + size > base)
        return -2;
    return verified_write((pid_t)pid, address, data, size) ? -1 : 0;
}
int gt7_game_patch_code(int pid, uintptr_t address, const void *expected, const void *replacement, size_t size)
{
    int p;
    uintptr_t base;
    unsigned char current[16];
    if (!expected || !replacement || !size || size > sizeof(current) || gt7_game_pid(&p, &base) || p != pid)
        return -1;
    if (address < base || address + size > base + GT7_CODE_SIZE)
        return -2;
    if (read_mem((pid_t)pid, address, current, size))
        return -1;
    if (!memcmp(current, replacement, size))
        return 0;
    if (memcmp(current, expected, size))
        return -3;
    return verified_write((pid_t)pid, address, replacement, size) ? -1 : 0;
}
int gt7_game_make_executable(int pid, uintptr_t address, size_t size)
{
    int p;
    uintptr_t base;
    /* A failed look at GT7 says nothing about the rights. */
    if (!size || gt7_game_pid(&p, &base) || p != pid)
        return 1;
    if (address < base + GT7_CODE_SIZE)
        return -2;
    return make_rwx((pid_t)pid, address, size);
}
void gt7_live_configure(int enabled)
{
    pid_t pid;
    uintptr_t base;
    LiveBoot boot;
    LiveMailbox state;
    if (game_process(&pid, &base) || live_boot_read(pid, base, &boot) || boot.state < 3 || boot.state > 4 ||
        boot.allocation < 0x10000 || boot.allocation > 0x00007fffffff8000ULL)
        return;
    uintptr_t address = boot.allocation + LIVE_MAILBOX;
    if (read_mem(pid, address, &state, sizeof(state)) || state.magic != LIVE_MAGIC || state.base != base)
        return;
    uint32_t value = enabled ? 1U : 0U;
    (void)verified_write(pid, address + offsetof(LiveMailbox, enabled), &value, sizeof(value));
}
#if defined(GT7_LIVE_TEST) && defined(GT7_DIAGNOSTICS)
int gt7_live_test_attach(void)
{
    pid_t pid;
    uintptr_t base;
    return game_process(&pid, &base) ? -1 : live_install(pid, base);
}
#endif
/* Replay free camera speed. */
#define GT7_FREE_CAMERA_NORMAL_ADDR UINT64_C(0x4af5c10)
#define GT7_FREE_CAMERA_FAST_ADDR UINT64_C(0x4af7568)
#define GT7_FREE_CAMERA_NORMAL_MIN 6u
#define GT7_FREE_CAMERA_FAST_MIN 12u
#define GT7_FREE_CAMERA_MAX 1000u
/* Aligned padding after the camera integrator's final unconditional jump. */
#define CAMERA_VERTICAL_SLOT 0x2a10124u
#define CAMERA_VERTICAL_NATIVE 0x4af5450u
#define CAMERA_VERTICAL_TEST 0x4af5710u

static const uintptr_t camera_vertical_loads[] = {0x2a0e384, 0x2a0e6ef};
static const uint32_t camera_vertical_opcodes[] = {0x0d10fac5, 0x1510fac5};

static int32_t camera_vertical_disp(unsigned index, uintptr_t target)
{
    return (int32_t)((int64_t)target - (int64_t)camera_vertical_loads[index] - 8);
}

static int camera_multiplier_valid(float value, unsigned minimum)
{
    return value >= (float)minimum && value <= (float)GT7_FREE_CAMERA_MAX &&
           (float)(uint32_t)value == value;
}

/* The stock horizontal constants are also used outside the camera. Redirect
 * only the two camera loads to the remaining words in the integrator padding. */
static const uintptr_t camera_horizontal_loads[] = {0x2a0df88, 0x2a0e02e};
static const uintptr_t camera_horizontal_native[] = {
    GT7_FREE_CAMERA_NORMAL_ADDR,
    GT7_FREE_CAMERA_FAST_ADDR,
};
static const unsigned camera_horizontal_min[] = {
    GT7_FREE_CAMERA_NORMAL_MIN,
    GT7_FREE_CAMERA_FAST_MIN,
};

static uintptr_t camera_horizontal_slot(unsigned index)
{
    return CAMERA_VERTICAL_SLOT + (index + 1) * sizeof(float);
}

static int32_t camera_horizontal_disp(unsigned index, uintptr_t target)
{
    return (int32_t)((int64_t)target - (int64_t)camera_horizontal_loads[index] - 8);
}

static int camera_horizontal_read(pid_t pid, unsigned index, int32_t *disp,
                                  uint32_t *slot, float *value)
{
    uint32_t instruction[2];
    unsigned minimum = camera_horizontal_min[index];
    if (read_mem(pid, camera_horizontal_loads[index], instruction, sizeof(instruction)) ||
        instruction[0] != UINT32_C(0x0d10fac5) ||
        read_mem(pid, camera_horizontal_slot(index), slot, sizeof(*slot)))
        return -1;
    *disp = (int32_t)instruction[1];
    if (*disp == camera_horizontal_disp(index, camera_horizontal_slot(index)))
    {
        memcpy(value, slot, sizeof(*value));
    }
    else if (*disp == camera_horizontal_disp(index, camera_horizontal_native[index]))
    {
        if (*slot != UINT32_C(0xcccccccc) ||
            read_mem(pid, camera_horizontal_native[index], value, sizeof(*value)) ||
            *value != (float)minimum)
            return -1;
    }
    else
    {
        return -1;
    }
    return camera_multiplier_valid(*value, minimum) ? 0 : -1;
}

static int camera_vertical_read(pid_t pid, int32_t displacements[2], float *value)
{
    uint32_t slot_bits;
    if (read_mem(pid, CAMERA_VERTICAL_SLOT, &slot_bits, sizeof(slot_bits)))
        return -1;
    float slot;
    memcpy(&slot, &slot_bits, sizeof(slot));
    if (slot_bits != UINT32_C(0xcccccccc) && !camera_multiplier_valid(slot, 1))
        return -1;

    float values[2];
    for (unsigned i = 0; i < 2; i++)
    {
        uint32_t instruction[2];
        if (read_mem(pid, camera_vertical_loads[i], instruction, sizeof(instruction)) ||
            instruction[0] != camera_vertical_opcodes[i])
            return -1;
        displacements[i] = (int32_t)instruction[1];
        if (displacements[i] == camera_vertical_disp(i, CAMERA_VERTICAL_NATIVE))
            values[i] = 1.0f;
        else if (displacements[i] == camera_vertical_disp(i, CAMERA_VERTICAL_TEST))
            values[i] = 8.0f;
        else if (displacements[i] == camera_vertical_disp(i, CAMERA_VERTICAL_SLOT) &&
                 camera_multiplier_valid(slot, 1))
            values[i] = slot;
        else
            return -1;
    }
    if (values[0] != values[1])
        return -1;
    *value = values[0];
    return 0;
}

int gt7_free_camera_read(Gt7FreeCamera *out)
{
    pid_t pid;
    uintptr_t base;
    float normal, fast, vertical;
    int32_t displacements[2], horizontal_disp;
    uint32_t horizontal_slot;
    /* The addresses above are for this place; anywhere else may be no memory of GT7 at all. */
    if (!out || game_process(&pid, &base) || base != LIVE_IMAGE_BASE ||
        camera_horizontal_read(pid, 0, &horizontal_disp, &horizontal_slot, &normal) ||
        camera_horizontal_read(pid, 1, &horizontal_disp, &horizontal_slot, &fast) ||
        camera_vertical_read(pid, displacements, &vertical))
        return -1;
    *out = (Gt7FreeCamera){pid, (uint32_t)normal, (uint32_t)fast, (uint32_t)vertical};
    return 0;
}

int gt7_free_camera_set(const Gt7FreeCamera *expected, uint32_t normal_multiplier,
                        uint32_t fast_multiplier, uint32_t vertical_multiplier)
{
    Gt7FreeCamera current;
    if (!expected || normal_multiplier < GT7_FREE_CAMERA_NORMAL_MIN ||
        normal_multiplier > GT7_FREE_CAMERA_MAX ||
        fast_multiplier < GT7_FREE_CAMERA_FAST_MIN ||
        fast_multiplier > GT7_FREE_CAMERA_MAX ||
        vertical_multiplier < 1 || vertical_multiplier > GT7_FREE_CAMERA_MAX ||
        gt7_free_camera_read(&current))
        return -1;
    if ((expected->pid && expected->pid != current.pid) ||
        expected->normal_multiplier != current.normal_multiplier ||
        expected->fast_multiplier != current.fast_multiplier ||
        expected->vertical_multiplier != current.vertical_multiplier)
        return -2;

    int32_t displacements[2], horizontal_disp[2];
    float vertical, horizontal;
    uint32_t old_slot, horizontal_slots[2];
    if (camera_vertical_read(current.pid, displacements, &vertical) ||
        read_mem(current.pid, CAMERA_VERTICAL_SLOT, &old_slot, sizeof(old_slot)) ||
        camera_horizontal_read(current.pid, 0, &horizontal_disp[0], &horizontal_slots[0], &horizontal) ||
        camera_horizontal_read(current.pid, 1, &horizontal_disp[1], &horizontal_slots[1], &horizontal))
        return -1;

    const float horizontal_values[] = {(float)normal_multiplier, (float)fast_multiplier};
    float new_vertical = (float)vertical_multiplier;
    unsigned horizontal_written = 0, horizontal_redirected = 0, vertical_redirected = 0;
    int restore_vertical_slot = 1;
    if (verified_write(current.pid, CAMERA_VERTICAL_SLOT, &new_vertical, sizeof(new_vertical)))
        goto restore;
    for (unsigned i = 0; i < 2; i++)
    {
        int32_t displacement = camera_vertical_disp(i, CAMERA_VERTICAL_SLOT);
        if (displacements[i] == displacement)
            continue;
        vertical_redirected |= 1u << i;
        if (verified_write(current.pid, camera_vertical_loads[i] + 4,
                           &displacement, sizeof(displacement)))
            goto restore;
    }
    for (unsigned i = 0; i < 2; i++)
    {
        uintptr_t slot = camera_horizontal_slot(i);
        int32_t displacement = camera_horizontal_disp(i, slot);
        horizontal_written |= 1u << i;
        if (verified_write(current.pid, slot, &horizontal_values[i], sizeof(float)))
            goto restore;
        if (horizontal_disp[i] == displacement)
            continue;
        horizontal_redirected |= 1u << i;
        if (verified_write(current.pid, camera_horizontal_loads[i] + 4,
                           &displacement, sizeof(displacement)))
            goto restore;
    }
    return 0;

restore:
    for (unsigned i = 0; i < 2; i++)
        if ((vertical_redirected & (1u << i)) &&
            verified_write(current.pid, camera_vertical_loads[i] + 4,
                           &displacements[i], sizeof(displacements[i])))
            restore_vertical_slot = 0;
    if (restore_vertical_slot)
        verified_write(current.pid, CAMERA_VERTICAL_SLOT, &old_slot, sizeof(old_slot));
    for (unsigned i = 0; i < 2; i++)
    {
        if ((horizontal_redirected & (1u << i)) &&
            verified_write(current.pid, camera_horizontal_loads[i] + 4,
                           &horizontal_disp[i], sizeof(horizontal_disp[i])))
            continue;
        if (horizontal_written & (1u << i))
            verified_write(current.pid, camera_horizontal_slot(i),
                           &horizontal_slots[i], sizeof(horizontal_slots[i]));
    }
    return -1;
}

/* HUD visibility: publish the set of MENU widget keys the bridge should hide.
 * The keys are written before hud_count is raised so the bridge never reads a
 * partial list, and hud_sequence is bumped so the caller can confirm the
 * generation that was applied. */
int gt7_hud_read(Gt7Hud *out)
{
    pid_t pid;
    uintptr_t base, address;
    LiveMailbox state;
    if (!out || game_process(&pid, &base) || live_resolve(pid, base, &address, &state) || !state.enabled || !state.heartbeat)
        return -1;
    memset(out, 0, sizeof(*out));
    out->pid = pid;
    out->count = state.hud_count;
    out->applied = state.hud_applied;
    out->sequence = state.hud_sequence;
    if (out->count > LIVE_HUD_MAX)
        out->count = LIVE_HUD_MAX;
    memcpy(out->entries, state.hud_entries, sizeof(out->entries));
    return 0;
}
int gt7_hud_set(const char (*entries)[LIVE_HUD_PATH], uint32_t count)
{
    pid_t pid;
    uintptr_t base, address;
    LiveMailbox state;
    if (count > LIVE_HUD_MAX || (!entries && count))
        return -1;
    if (game_process(&pid, &base) || live_resolve(pid, base, &address, &state) || !state.enabled || !state.heartbeat)
        return -1;
    /* Write the keys first and raise the count last: the bridge never reads a
     * half-updated list, and a transient count/key mismatch only delays a
     * change by one frame. */
    for (uint32_t i = 0; i < count; i++)
        if (verified_write(pid, address + offsetof(LiveMailbox, hud_entries) + i * LIVE_HUD_PATH, entries[i], LIVE_HUD_PATH))
            return -1;
    uint32_t sequence = state.hud_sequence + 1;
    if (verified_write(pid, address + offsetof(LiveMailbox, hud_count), &count, 4))
        return -1;
    if (verified_write(pid, address + offsetof(LiveMailbox, hud_sequence), &sequence, 4))
        return -1;
    return 0;
}
/* The launch hook. hook.c lies over the first bytes of ShellCore's .eh_frame
 * (`bridge`), and the pointer to ShellCore's callback for a new process (`slot`)
 * leads there instead of to the callback itself (`original`).
 *
 * .eh_frame is a page of a file, and what write_locked writes counts as
 * unchanged. Such a page was dropped when memory was short, and read from the
 * file again, while the pointer stayed: the next new process then jumps into
 * data, ShellCore crashes and the PS5 switches itself off. Every start of a
 * game or an app is one, and so is every payload (elfldr runs it as an app), so
 * nobody can repair that from outside. So both pages are locked before they are
 * written, the pointer goes in last, and hook_watch looks once a second. When the
 * code is not whole any more, the pointer is taken back before anything else.
 *
 * The place stays the same for as long as ShellCore lives: a thread that is
 * still inside returns into the same bytes after a repair. */
static pthread_mutex_t hook_lock = PTHREAD_MUTEX_INITIALIZER; /* for shell, module, bridge, slot, original, expected_bridge */
/* Taken before the lock of kernel_access.h and after every other one. */
enum
{
    HOOK_OUT,
    HOOK_IN,
    HOOK_FOREIGN, /* the pointer leads to somebody else */
    HOOK_STUCK    /* it leads to our place, the code is gone and it cannot be taken back */
};
static atomic_int hook_state, hook_locked;
static atomic_int hook_matches = -1, hook_older = -1, hook_pointers = -1; /* what the last search found, -1 before the first */
static atomic_uint hook_repairs, hook_failures; /* failures: looks in a row that did not find it in */
static int hook_was_in; /* in this ShellCore or the one before */
static _Atomic(const char *) hook_problem = "";
static int hook_refused(const char *why)
{
    atomic_store(&hook_problem, why);
    return -1;
}
static const char kstuff_silent[] = "The launch hook is not in: kstuff does not answer. GT7 EE keeps trying",
                  step_refused[] = "The launch hook is not in: the PS5 refused it. GT7 EE keeps trying",
                  shell_silent[] = "The launch hook is not in: ShellCore does not answer. GT7 EE keeps trying",
                  not_found[] = "The launch hook could not be set up on this firmware",
                  other_engine[] = "Something else handles the start of games. Restart the PS5 and load only GT7 Enhanced Edition",
                  do_not_start[] = "Restart the PS5 now. Until then start no game, no app and no payload",
                  icon_left[] = "Setting up the home-screen icon went wrong. Restart the PS5";
/* ShellCore and its program; a new process has nothing of ours. */
static int shell_locate(void)
{
    Module now;
    pid_t pid = find_shell();
    if (pid < 0 || main_module(pid, &now))
        return -1;
    if (pid != shell || now.mapbase != module.mapbase)
        bridge = slot = original = 0;
    shell = pid;
    module = now;
    return 0;
}
static int lock_shell(uintptr_t address, size_t size)
{
    static int said;
    int result = sdk_lock_memory(shell, address, size);
    if (result && result != said)
        engine_log_result("Hook: memory not locked, error", result);
    said = result;
    if (!result)
        return 0;
    return hook_refused(result < 0 ? kstuff_silent : step_refused);
}
static int hook_point(uintptr_t to) { return verified_write(shell, slot, &to, sizeof(to)); }
/* The same code, whatever process it was made for. */
static int is_hook_code(const unsigned char *code, size_t size)
{
    enum
    {
        AFTER = HOOK_IMPORTS + 9 * sizeof(uintptr_t)
    };
    return !memcmp(code, hook_blob, size < HOOK_IMPORTS ? size : HOOK_IMPORTS) &&
           (size <= AFTER || !memcmp(code + AFTER, hook_blob + AFTER, size - AFTER));
}
/* What the page holds when it was dropped: ShellCore's own table again (its
 * first entry has the number 0, version 1 and the letters zR), or nothing. */
static int is_dropped(const unsigned char *code, size_t size)
{
    static const unsigned char table[] = {0, 0, 0, 0, 1, 'z', 'R', 0};
    size_t i = 0;
    while (i < size && !code[i])
        i++;
    return i == size || !memcmp(code + 4, table, sizeof(table));
}
enum
{
    FOUND,
    NOT_FOUND = -1,
    NOT_READ = -2, /* ShellCore does not answer */
    FOUND_OTHER = 1,
    FOUND_STUCK = 2
};
/* How ShellCore's callback begins. ps-patch-system tells three layouts apart:
 * 4.00-10.00, 11.xx and 12.00+. open: the bytes that differ between firmwares. */
typedef struct
{
    unsigned char size, open, open_size, bytes[36];
} Signature;
static const Signature signature_10 = {31, 19, 1, {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x53, 0x48, 0x83, 0xec, 0x18, 0x49, 0x89, 0x00, 0xbf, 0x18, 0, 0, 0, 0x49, 0x89, 0xd6, 0x49, 0x89, 0xf5}},
                       signature_11 = {33, 29, 4, {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x53, 0x50, 0x49, 0x89, 0xfd, 0xbf, 0x18, 0, 0, 0, 0x49, 0x89, 0xd7, 0x49, 0x89, 0xf4, 0xe8, 0, 0, 0, 0}},
                       signature_12 = {36, 32, 4, {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x53, 0x48, 0x83, 0xec, 0x18, 0x49, 0x89, 0xfd, 0xbf, 0x18, 0, 0, 0, 0x49, 0x89, 0xd6, 0x49, 0x89, 0xf4, 0xe8, 0, 0, 0, 0}};
static int signature_fits(const Signature *s, const unsigned char *at)
{
    unsigned after = s->open + s->open_size;
    return !memcmp(at, s->bytes, s->open) && !memcmp(at + after, s->bytes + after, s->size - after);
}
/* How often it is in ShellCore, and the last place. */
static unsigned signature_count(const Signature *s, const unsigned char *image, uintptr_t *callback)
{
    unsigned matches = 0;
    for (size_t i = 0; i + s->size <= module.mapsize; i++)
        if (signature_fits(s, image + i))
        {
            *callback = module.mapbase + i;
            matches++;
        }
    return matches;
}
/* One line for the report: the place, the pointers to it and its first bytes. */
#define SHOWN_BYTES 48
static unsigned pointers_to(const unsigned char *image, size_t place)
{
    unsigned pointers = 0;
    for (size_t i = 0; i + 8 <= module.mapsize; i += 8)
    {
        uintptr_t value;
        memcpy(&value, image + i, 8);
        pointers += value == module.mapbase + place;
    }
    return pointers;
}
static void hook_show(const char *what, const unsigned char *image, size_t place, unsigned pointers)
{
    char line[200];
    int n = snprintf(line, sizeof(line), "Hook: %s %#lx pointers=%u bytes", what, (unsigned long)place, pointers);
    for (unsigned i = 0; i < SHOWN_BYTES; i++)
        n += snprintf(line + n, sizeof(line) - (size_t)n, i % 8 ? "%02x" : " %02x", image[place + i]);
    log_line(line);
}
/* From 14.00 on: which place it was, or why it was none. More than five say that
 * the signature is no use there. */
static void hook_show_fits(const char *what, const Signature *s, const unsigned char *image)
{
    for (size_t i = 0, shown = 0; i + SHOWN_BYTES <= module.mapsize && shown < 5; i++)
        if (signature_fits(s, image + i))
        {
            hook_show(what, image, i, pointers_to(image, i));
            shown++;
        }
}
/* The callback was not found by its bytes. The report then gets what looks like
 * it, so that the next version can know it: a function that keeps its second and
 * third argument, asks for 0x18 bytes at once and is pointed to from ShellCore's
 * data. Once is enough. From 14.00 on what fits is in the report already. */
static int hook_described;
static void hook_describe(const unsigned char *image)
{
    static const unsigned char start[] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x53}, asks[] = {0xbf, 0x18, 0, 0, 0};
    if (hook_described)
        return;
    hook_described = 1;
    char line[200];
    snprintf(line, sizeof(line), "Hook: ShellCore size=%#lx table=%#lx size=%#lx", (unsigned long)module.mapsize, (unsigned long)(module.eh_frame - module.mapbase), (unsigned long)module.eh_frame_size);
    log_line(line);
    unsigned looked = 0, listed = 0;
    for (size_t i = 0; i + SHOWN_BYTES <= module.mapsize && looked < 32 && listed < 6; i++)
    {
        const unsigned char *at = image + i;
        if (at[0] != start[0] || memcmp(at, start, sizeof(start)))
            continue;
        int size = 0, second = 0, third = 0;
        for (unsigned j = sizeof(start); j + sizeof(asks) <= SHOWN_BYTES; j++)
        {
            size |= !memcmp(at + j, asks, sizeof(asks));
            second |= at[j] == 0x49 && at[j + 1] == 0x89 && (at[j + 2] & 0xf8) == 0xf0;
            third |= at[j] == 0x49 && at[j + 1] == 0x89 && (at[j + 2] & 0xf8) == 0xd0;
        }
        if (!size || !second || !third)
            continue;
        if (firmware_version() >= 0x1400 && (signature_fits(&signature_10, at) || signature_fits(&signature_12, at)))
            continue;
        looked++;
        unsigned pointers = pointers_to(image, i);
        if (!pointers)
            continue;
        listed++;
        hook_show("candidate", image, i, pointers);
    }
    engine_log_result("Hook: candidates looked at", looked);
}
/* Finds the callback and the pointer to it, and leaves the pointer at the
 * callback. A payload that is gone may have left it at its hook. That is taken
 * back when it is certain: the code there is ours (GT7Patcher 0.41 has the same)
 * or it is lost. Anything else stays as it is. A lost one is the exception: it
 * normally takes ShellCore down before a new payload gets here (see above), so
 * it was lost after this payload had been loaded. With only_lost a hook that is
 * whole stays, too: its payload may be alive. What is known of this ShellCore is
 * forgotten only for a better answer: stop must not leave a pointer behind. */
static int hook_find(int only_lost)
{
    if (shell_locate())
        return NOT_READ;
    if (!module.mapsize || module.mapsize > 128 * 1024 * 1024 || module.eh_frame_size < sizeof(hook_blob) ||
        module.eh_frame < module.mapbase || module.eh_frame + sizeof(hook_blob) > module.mapbase + module.mapsize)
        return NOT_FOUND;
    unsigned char *image = malloc(module.mapsize);
    if (!image)
        return NOT_FOUND;
    if (read_mem(shell, module.mapbase, image, module.mapsize))
    {
        free(image);
        return NOT_READ;
    }
    const Signature *signature = &signature_10;
    unsigned fw = firmware_version();
    if (fw >= 0x1100 && fw < 0x1200)
    {
        signature = &signature_11;
        engine_log("Bridge: using 11.xx signature");
    }
    else if (fw >= 0x1200)
    {
        signature = &signature_12;
        if (fw < 0x1400)
            engine_log("Bridge: using 12.00+ signature");
        else
            engine_log("Bridge: using 4.00-10.00 and 12.00+ signatures");
    }
    else
        engine_log("Bridge: using 4.00-10.00 signature");
    unsigned pointers = 0, leading = 0;
    uintptr_t callback = 0, place = 0, hooked = 0, entry = 0;
    unsigned matches = signature_count(signature, image, &callback);
    /* On 14.40 the callback has the bytes of 4.00-10.00 again. The other 14.x are
     * not known, so both count there, and only one place in all is taken. */
    int older = -1;
    if (fw >= 0x1400)
    {
        older = (int)signature_count(&signature_10, image, &callback);
        matches += (unsigned)older;
        if (older != atomic_load(&hook_older) || (int)matches != atomic_load(&hook_matches))
        {
            hook_show_fits("fits 4.00-10.00", &signature_10, image);
            hook_show_fits("fits 12.00+", &signature_12, image);
        }
    }
    /* A stopped payload leaves its code in .eh_frame, with the callback's
     * address in it: that is no pointer ShellCore uses. */
    if (matches == 1)
        for (size_t i = 0; i + 8 <= module.mapsize; i += 8)
        {
            uintptr_t address = module.mapbase + i, value;
            if (address >= module.eh_frame && address - module.eh_frame < module.eh_frame_size)
                continue;
            memcpy(&value, image + i, 8);
            if (value == callback)
            {
                place = address;
                pointers++;
            }
            else if (value >= module.eh_frame && value - module.eh_frame < sizeof(hook_blob))
            {
                hooked = address;
                entry = value;
                leading++;
            }
        }
    atomic_store(&hook_matches, (int)matches);
    atomic_store(&hook_older, older);
    atomic_store(&hook_pointers, (int)(pointers + leading));
    unsigned char code[sizeof(hook_blob)];
    memcpy(code, image + (module.eh_frame - module.mapbase), sizeof(code));
    if (matches != 1 || pointers > 1)
        hook_describe(image);
    free(image);
    if (matches != 1 || pointers > 1)
        return NOT_FOUND;
    const char *names[] = {"sceKernelGetAppInfo", "socket", "connect", "setsockopt", "send", "recv", "close"};
    uintptr_t imports[9] = {callback};
    for (unsigned i = 0; i < 7; i++)
        if (!(imports[i + 1] = kernel_dynlib_dlsym(shell, 0x2001, names[i])))
        {
            engine_log_result("Hook: a function that it calls is not in ShellCore, number", i);
            return NOT_FOUND;
        }
    /* The launch hook never calls this import, but the icon hook in the same
     * bridge does.  Select it by exact firmware when the profile is known. */
    const IconProfile *profile = icon_profile();
    imports[8] = module.mapbase + (profile ? profile->title_dir : 0x2e0050);
    memcpy(expected_bridge, hook_blob, sizeof(hook_blob));
    memcpy(expected_bridge + HOOK_IMPORTS, imports, sizeof(imports));
    if (!pointers)
    {
        /* The code can lie across two pages, and one of them can be lost. */
        size_t first = 0x4000 - (module.eh_frame & 0x3fff);
        first = first < sizeof(code) ? first : sizeof(code);
        uintptr_t leads_to;
        int same = is_hook_code(code, first), whole = same && is_hook_code(code, sizeof(code));
        memcpy(&leads_to, code + HOOK_IMPORTS, sizeof(leads_to));
        if (leading != 1 || entry != module.eh_frame + HOOK_LAUNCH || (!same && !is_dropped(code, first)) ||
            (whole && (only_lost || leads_to != callback)))
            return FOUND_OTHER;
        place = hooked;
        engine_log(whole ? "Hook: an earlier payload left its pointer" : "Hook: an earlier payload left a pointer to a lost hook");
    }
    original = callback;
    slot = place;
    bridge = module.eh_frame;
    if (pointers)
        return FOUND;
    (void)lock_shell(slot, 8); /* best effort: anything is better than this pointer */
    if (!hook_point(original))
        return FOUND;
    atomic_store(&hook_state, HOOK_STUCK); /* the next look finds it and tries again */
    return FOUND_STUCK;
}
/* The code, in memory that stays. The pointer must not lead there yet. */
static int bridge_write(void)
{
    if (make_rwx(shell, bridge, sizeof(expected_bridge)))
        return hook_refused(step_refused);
    if (lock_shell(bridge, sizeof(expected_bridge)))
        return -1;
    if (verified_write(shell, bridge, expected_bridge, sizeof(expected_bridge)))
    {
        engine_log("Hook: code not written");
        return hook_refused(step_refused);
    }
    return 0;
}
enum
{
    LOOK_NO_ANSWER,
    LOOK_IN,
    LOOK_OUT,
    LOOK_LOST,         /* our pointer, and the code is not whole */
    LOOK_FOREIGN,
    LOOK_FOREIGN_LOST, /* somebody else's pointer to another place; they may go on to our code */
    LOOK_NEW           /* another ShellCore */
};
static int hook_look(void)
{
    uintptr_t value = 0;
    unsigned char code[sizeof(expected_bridge)];
    if (!slot || !bridge)
        return LOOK_NEW;
    if (sdk_lock_within(200))
        return LOOK_NO_ANSWER;
    int unread = read_mem(shell, slot, &value, 8) || read_mem(shell, bridge, code, sizeof(code));
    sdk_unlock();
    int whole = !unread && !memcmp(code, expected_bridge, sizeof(code));
    if (!unread && value == bridge + HOOK_LAUNCH)
        return whole ? LOOK_IN : LOOK_LOST;
    pid_t now = find_shell();
    if (now >= 0 && now != shell)
        return LOOK_NEW;
    if (unread || now < 0)
        return LOOK_NO_ANSWER;
    /* A pointer into our place at another entry: the code there is theirs. */
    int theirs = value - bridge < sizeof(expected_bridge);
    return value == original ? LOOK_OUT : whole || theirs ? LOOK_FOREIGN : LOOK_FOREIGN_LOST;
}
static int hook_put_in(void)
{
    atomic_store(&hook_locked, 0);
    if (bridge_write() || lock_shell(slot, 8))
        return -1;
    atomic_store(&hook_locked, 1);
    int written = !hook_point(bridge + HOOK_LAUNCH);
    if (written && hook_look() != LOOK_LOST)
        return 0;
    engine_log(written ? "Hook: code lost at once" : "Hook: pointer not written");
    hook_refused(step_refused);
    if (hook_point(original))
    {
        atomic_store(&hook_state, HOOK_STUCK);
        hook_refused(do_not_start);
    }
    return -1;
}
/* With hook_lock held: looks, and repairs what is not as it should be. try: also
 * put the hook in when it is out. No answer changes nothing for ten looks. */
static void hook_tend(int try)
{
    static unsigned unanswered;
    int look = hook_look(), found;
    if (look == LOOK_NO_ANSWER && ++unanswered < 10)
        return;
    if (look == LOOK_NO_ANSWER && sdk_hangs())
        return;
    unanswered = 0;
    if (look == LOOK_IN)
    {
        atomic_store(&hook_problem, "");
        atomic_store(&hook_state, HOOK_IN);
        hook_was_in = 1;
        return;
    }
    if (look == LOOK_FOREIGN || look == LOOK_FOREIGN_LOST)
    {
        if (look == LOOK_FOREIGN_LOST)
            (void)bridge_write();
        hook_refused(other_engine);
        atomic_store(&hook_state, HOOK_FOREIGN);
        return;
    }
    if (look == LOOK_LOST && hook_point(original))
    {
        atomic_store(&hook_state, HOOK_STUCK);
        hook_refused(do_not_start);
        return;
    }
    atomic_store(&hook_state, HOOK_OUT);
    if (!try)
        return;
    if ((look == LOOK_NEW || look == LOOK_NO_ANSWER) && (found = hook_find(0)))
    {
        hook_refused(found == NOT_FOUND ? not_found : found == NOT_READ ? shell_silent : found == FOUND_OTHER ? other_engine : do_not_start);
        if (found == FOUND_OTHER)
            atomic_store(&hook_state, HOOK_FOREIGN);
        return;
    }
    if (hook_put_in())
        return;
    atomic_store(&hook_problem, "");
    atomic_store(&hook_state, HOOK_IN);
    if (!hook_was_in)
    {
        hook_was_in = 1;
        return;
    }
    unsigned repairs = atomic_fetch_add(&hook_repairs, 1) + 1;
    if (repairs > 20 && repairs % 100)
        return;
    if (look == LOOK_LOST)
        engine_log_result("Hook: ShellCore had dropped the code, pointer taken back, in again, repair", repairs);
    else if (look == LOOK_OUT)
        engine_log_result("Hook: the pointer was back at the callback, in again, repair", repairs);
    else
        engine_log_result("Hook: ShellCore was started anew, in again, repair", repairs);
}
/* A look that counts. After ten failures the expensive part follows every 30th. */
static int hook_step(void)
{
    unsigned failures = atomic_load(&hook_failures);
    hook_tend(failures < 10 || failures % 30 == 0);
    int in = atomic_load(&hook_state) == HOOK_IN;
    atomic_store(&hook_failures, in ? 0 : failures + 1);
    return in;
}
static atomic_int hook_told; /* what the player heard last: 0 nothing or "in", 1 "not in", 2 "do not start" */
static void hook_tell(void)
{
    unsigned failures = atomic_load(&hook_failures);
    int stuck = atomic_load(&hook_state) == HOOK_STUCK, news = stuck ? failures >= 2 ? 2 : 0 : failures >= 10;
    if (news > atomic_load(&hook_told))
    {
        atomic_store(&hook_told, news);
        notify("GT7 EE: %s.", atomic_load(&hook_problem));
    }
    else if (!failures && atomic_exchange(&hook_told, 0))
        notify("GT7 EE: The launch hook is in now.");
}
static void places_check(void);
static void dealers_tell(void)
{
    int lost;
    const char *done = dealers_look(&lost);
    if (done)
        engine_log(done);
    if (lost)
        notify("GT7 EE: The car list you changed cannot reach GT7, so the dealers have the usual one. Load ShadowMountPlus 1.7 beta 4 or newer before GT7.");
}
static void *hook_watch(void *unused)
{
    for (unsigned n = 1; !atomic_load(&ending); n++)
    {
        usleep(100000);
        if (n % 10 || pthread_mutex_trylock(&hook_lock))
            continue;
        if (atomic_load(&active))
            (void)hook_step();
        pthread_mutex_unlock(&hook_lock);
        hook_tell();
        dealers_tell();
        if (n % 300 == 0)
            places_check();
    }
    return unused;
}
/* GT7 draws the world-map clock from sceRtcGetCurrentTick, which libSceRtc
 * implements with clock_gettime(clock id 0x10). On this console that clock runs
 * ahead of the realtime clock the OS, gettimeofday and libSceRtc's own other
 * time getters use (+8m37s observed), so the in-game clock -- and every other
 * consumer of the tick -- reads the wrong time. The sibling getters pass clock
 * id 0 (CLOCK_REALTIME); retarget this one to match. The instruction
 * `bf 10 00 00 00` (mov edi,0x10) is at libSceRtc+0x5b5; a signature around it
 * is verified so an unexpected firmware layout is skipped, never corrupted.
 * The library's page can still have `bf 00 00 00 00` from an earlier GT7.
 * The syscall itself is fine, so no import or GOT surgery is needed. */
static int resolve_clock_fix(pid_t pid, uintptr_t *target_out)
{
    static const unsigned char signature[] = {
        0x48, 0x89, 0x45, 0xe8, 0x48, 0x85, 0xff, 0x74, 0x35, 0x48, 0x89, 0xfb, 0x48, 0x8d, 0x75, 0xd8,
        0xbf, 0x10, 0x00, 0x00, 0x00, 0xe8};
    const unsigned clock_id = 0x5b5; /* mov edi,0x10 at signature[16] */
    /* The library may still be loading when the launch request arrives. */
    for (unsigned attempt = 0; attempt < 40; attempt++)
    {
        Module rtc;
        if (!find_module(pid, "libSceRtc", &rtc) && rtc.mapbase)
        {
            unsigned char bytes[sizeof(signature)];
            if (!read_mem(pid, rtc.mapbase + 0x5a5, bytes, sizeof(bytes)))
            {
                if (!bytes[17]) /* the clock id */
                    bytes[17] = signature[17];
                if (memcmp(bytes, signature, sizeof(signature)))
                    return -1;
                *target_out = rtc.mapbase + clock_id;
                return 0;
            }
        }
        usleep(50000);
    }
    return -1;
}
typedef struct
{
    uintptr_t address;
    const unsigned char *replacement;
    unsigned char *original;
    size_t length;
    const char *name;
} PatchRecord;
static int transaction_record(pid_t pid, PatchRecord *record, uintptr_t address,
                              const unsigned char *replacement, size_t length, const char *name)
{
    if (!length || length > 8192 || !replacement)
        return -1;
    record->original = malloc(length);
    if (!record->original || read_mem(pid, address, record->original, length))
    {
        free(record->original);
        record->original = NULL;
        return -1;
    }
    record->address = address;
    record->replacement = replacement;
    record->length = length;
    record->name = name;
    return 0;
}
static void transaction_free(PatchRecord *records, size_t count)
{
    for (size_t i = 0; i < count; i++)
        free(records[i].original);
}
static int transaction_rollback(pid_t pid, PatchRecord *records, size_t count)
{
    int result = 0;
    while (count)
    {
        count--;
        if (verified_write(pid, records[count].address, records[count].original, records[count].length))
            result = -1;
    }
    return result;
}
/* Why a patch did not go in, for the player and startup.log. */
static void patch_failed(char *failed, size_t size, const char *name, const char *why, uintptr_t address)
{
    char line[192];
    snprintf(failed, size, "%s %s", name, why);
    snprintf(line, sizeof(line), "Patch failed: %s at %#lx", failed, (unsigned long)address);
    engine_log(line);
}
/* One more place of the game that was compared with the clean one; what is there, when that is known. */
static void count_place(LaunchCheck *check, const char *name, uintptr_t address, int fits, const unsigned char *found, size_t length)
{
    PlaceCheck *p = check->features;
    while (p < check->features + check->count && strcmp(p->name, name))
        p++;
    if (p == check->features + CHECK_FEATURES)
        return;
    if (p == check->features + check->count)
    {
        check->count++;
        p->name = name;
    }
    p->checked++;
    if (fits)
        return;
    if (p->wrong < CHECK_ADDRESSES)
    {
        p->address[p->wrong] = (uint32_t)address;
        p->size[p->wrong] = (unsigned char)(length < CHECK_BYTES ? length : CHECK_BYTES);
        memcpy(p->found[p->wrong], found, p->size[p->wrong]);
    }
    p->wrong++;
}
/* A place of the plan with the bytes that are there. 1 when it fits. A patch that is in it already came with the
 * game's files or from another payload: that is counted, for the report. An SDK version that nobody has seen is
 * left to check_sdk. */
static int check_place(LaunchCheck *check, const PatchPlan *plan, size_t index, const unsigned char *found)
{
    const PatchOperation *op = &plan->operations[index];
    int fits = patch_site_ready(plan, index, found), original = patch_site_original(plan, index, found);
    if (op->address - LIVE_IMAGE_BASE == ORIGINAL_SDK_RVA && op->length == SDK_BYTES)
        memcpy(check->sdk, found, SDK_BYTES);
    else
        check->original |= original;
    if (!fits && patch_site_other_sdk(plan, index, found))
    {
        check->sdk_of = op->name;
        return 1;
    }
    count_place(check, op->name, op->address - LIVE_IMAGE_BASE, fits, found, op->length);
    if (fits && !original && !patch_site_clean(plan, index, found))
        for (unsigned i = 0; i < check->count; i++)
            check->features[i].patched += !strcmp(check->features[i].name, op->name);
    return fits;
}
/* Once every place was looked at: does the SDK version that nobody has seen fit? Only in an original copy, where no
 * other place was changed and none holds a patch. When one could not be read, it is no reason to close GT7. */
static struct
{
    pid_t pid; /* the game it was said for: its places hold our own patches at a second attempt */
    unsigned char sdk[SDK_BYTES];
} sdk_fits;
_Static_assert(sizeof(((LaunchCheck *)0)->sdk) == SDK_BYTES, "room for the SDK version");
static int check_sdk(pid_t pid, LaunchCheck *check)
{
    if (!check->sdk_of)
        return 1;
    int fits = check->original || check->stopped;
    for (unsigned i = 0; i < check->count; i++)
        fits &= !check->features[i].wrong && !check->features[i].patched;
    fits |= sdk_fits.pid == pid && !memcmp(sdk_fits.sdk, check->sdk, SDK_BYTES);
    count_place(check, check->sdk_of, ORIGINAL_SDK_RVA, fits, check->sdk, SDK_BYTES);
    check->sdk_of = NULL;
    if (fits && !check->stopped)
    {
        sdk_fits.pid = pid;
        memcpy(sdk_fits.sdk, check->sdk, SDK_BYTES);
    }
    return fits;
}
enum
{
    HALF_PATCHED = -2,
    CHANGED_COPY = -3
};
/* What went into the code of the running GT7, for places_check. pid is 0 while
 * this is being written: who reads looks at it before and after. */
static struct
{
    atomic_int pid;
    uintptr_t base;
    unsigned count;
    struct
    {
        uint32_t address;
        unsigned char size, old[8];
    } place[PATCH_PLAN_MAX_OPERATIONS];
} places;
static void places_remember(uintptr_t base, const PatchRecord *records, size_t count)
{
    places.base = base;
    places.count = 0;
    for (size_t i = 0; i < count; i++)
    {
        const PatchRecord *p = &records[i];
        size_t at = 0;
        while (at < p->length && p->original[at] == p->replacement[at])
            at++;
        /* Only code: the game writes to its data. The camera's speed changes in the running game. */
        if (at == p->length || p->address < base || p->address >= base + GT7_CODE_SIZE ||
            !strcmp(p->name, feature_name(FEATURE_FREE_PHOTO_CAMERA)))
            continue;
        size_t size = p->length - at < 8 ? p->length - at : 8;
        places.place[places.count].address = (uint32_t)(p->address + at - base);
        places.place[places.count].size = (unsigned char)size;
        memcpy(places.place[places.count++].old, p->original + at, size);
    }
}
/* 0, -1 with the game as it was, CHANGED_COPY: the same, because a place holds
 * other bytes than it should, or HALF_PATCHED: writing failed and so did
 * putting the old bytes back. check: every place is counted, also after the
 * first one that does not fit.
 * The clock's place is `clock`, 0 when it was not found. Everything under one
 * hold of the lock, so nothing here may wait. */
static int apply_locked(pid_t pid, const Module *game, const PatchPlan *plan, uintptr_t clock,
                        char *failed, size_t failed_size, int *patched, LaunchCheck *check)
{
    static const unsigned char clock_bytes[] = {0xbf, 0, 0, 0, 0};
    static const char changed[] = "does not fit: other bytes are there than in the clean game", unread[] = "could not be checked";
    PatchRecord *records = calloc(PATCH_PLAN_MAX_OPERATIONS, sizeof(*records));
    size_t count = 0, applied = 0;
    int result = -1, fits = 1, stays = 0;
    atomic_store(&places.pid, 0);
    if (!records)
    {
        snprintf(failed, failed_size, "out of memory");
        return -1;
    }
    /* Every site is checked before anything is written. */
    if (plan->live_bridge || plan->wheel_runtime)
    {
        const char *name = plan->live_bridge ? "Race Display" : "More wheel offsets";
        int found = live_check(pid, game->mapbase);
        if (found > 0)
        {
            patch_failed(failed, failed_size, name, unread, game->mapbase + LIVE_BOOT_RVA);
            check->stopped = 1;
            goto done;
        }
        fits = !found;
        count_place(check, name, LIVE_BOOT_RVA, fits, (const unsigned char *)"", 0);
        if (!fits)
            patch_failed(failed, failed_size, name, changed, game->mapbase + LIVE_BOOT_RVA);
    }
    for (size_t i = 0; i < plan->count; i++)
    {
        const PatchOperation *op = &plan->operations[i];
        uintptr_t address = game->mapbase + op->address - LIVE_IMAGE_BASE;
        const unsigned char *replacement = op->replacement;
        size_t length = op->length;
        if (op->type == PATCH_OPERATION_CLOCK_FIX)
        {
            if (!clock)
                continue;
            address = clock;
            replacement = clock_bytes;
            length = sizeof(clock_bytes);
        }
        if (transaction_record(pid, &records[count], address, replacement, length, op->name))
        {
            if (fits)
                patch_failed(failed, failed_size, op->name, unread, address);
            check->stopped = 1;
            goto done;
        }
        count++;
        if (op->type != PATCH_OPERATION_BYTES)
            continue;
        int ready = check_place(check, plan, i, records[count - 1].original);
        if (!ready && fits)
            patch_failed(failed, failed_size, op->name, changed, address);
        fits &= ready;
        if (patch_site_stays(plan, i, records[count - 1].original))
        {
            free(records[--count].original);
            records[count].original = NULL;
            stays = 1;
        }
    }
    if (!check_sdk(pid, check))
    {
        if (fits)
            patch_failed(failed, failed_size, "Offline Mode", changed, game->mapbase + ORIGINAL_SDK_RVA);
        fits = 0;
    }
    if (!fits)
        goto done;
    if (stays)
        engine_log("GT7: an original copy, its SDK version stays");
    kept.pid = 0; /* another game, also with the number of the one before */
    for (size_t i = 0; i < count; i++)
        if (keep_pages(pid, records[i].address, records[i].length))
        {
            snprintf(failed, failed_size, "The PS5 did not lock the memory of GT7, so nothing went in");
            goto done;
        }
    if (kept.pid == pid)
        engine_log_result("Launch: pages of GT7 locked", kept.count);
    for (applied = 0; applied < count; applied++)
        if (verified_write(pid, records[applied].address, records[applied].replacement,
                           records[applied].length))
        {
            patch_failed(failed, failed_size, records[applied].name, "could not be written", records[applied].address);
            if (transaction_rollback(pid, records, applied + 1))
            {
                engine_log("The old bytes could not be put back");
                result = HALF_PATCHED;
            }
            goto done;
        }
    places_remember(game->mapbase, records, count);
    atomic_store(&places.pid, pid);
    *patched = count != 0;
    result = 0;
done:
    transaction_free(records, count);
    free(records);
    return fits ? result : CHANGED_COPY;
}
/* Can GT7's own pages come back with their old bytes, as ShellCore's did? A few
 * places every half minute, only read, said once for each game. */
static void places_check(void)
{
    static unsigned next;
    static int said;
    AppInfo app;
    int pid = atomic_load(&places.pid);
    if (!pid || pid == said || sceKernelGetAppInfo(pid, &app) || strcmp(app.title_id, title_id()))
        return;
    for (unsigned i = 0; i < 32 && places.count; i++, next++)
    {
        unsigned char now[8];
        uint32_t address = places.place[next % places.count].address;
        unsigned size = places.place[next % places.count].size;
        if (size > sizeof(now) || read_mem(pid, places.base + address, now, size))
            return;
        if (memcmp(now, places.place[next % places.count].old, size) || atomic_load(&places.pid) != pid)
            continue;
        engine_log_result("GT7: a patch is gone, the game's own bytes are back at", (long)address);
        said = pid;
        return;
    }
}
static int apply_patch_plan(pid_t pid, const Module *game, const PatchPlan *plan,
                            char *failed, size_t failed_size, int *patched, LaunchCheck *check)
{
    uintptr_t clock = 0;
    for (size_t i = 0; i < plan->count; i++)
        if (plan->operations[i].type == PATCH_OPERATION_CLOCK_FIX && resolve_clock_fix(pid, &clock))
        {
            clock = 0;
            engine_log_result("Clock fix result", -1);
        }
    if (sdk_lock())
    {
        snprintf(failed, failed_size, "The console does not answer. Restart the PS5");
        engine_log(failed);
        return -1;
    }
    int result = apply_locked(pid, game, plan, clock, failed, failed_size, patched, check);
    sdk_unlock();
    return result;
}
/* 0 when this GT7 is gone, -1 when the system did not take the order, 1 when it
 * did and GT7 is still there after that many quarters of a second. */
static int close_game(int pid, unsigned quarters)
{
    AppInfo app;
    for (unsigned i = 0; !sceKernelGetAppInfo(pid, &app) && title_is_gt7(app.title_id); i++)
    {
        if (!i && sceSystemServiceKillApp((int)app.app_id, -1, 0, 0))
            return -1;
        if (i == quarters)
            return 1;
        usleep(250000);
    }
    return 0;
}
int gt7_close_game(int pid) { return close_game(pid, 40) ? -1 : 0; }
/* Closes a GT7 that has only just started. The system may not know it yet, so it
 * is asked for 5 seconds. When GT7 is still there 5 seconds after the order, it
 * gets one more, and that was all. */
static int close_started(pid_t pid)
{
    int result = -1;
    for (int refused = 0, orders = 0; result && refused < 10 && orders < 2;)
    {
        result = close_game(pid, 20);
        orders += result > 0;
        if (result < 0)
        {
            refused++;
            usleep(500000);
        }
    }
    return result;
}
/* A GT7 with a part of its patches must not go on: Offline Mode could save
 * without its checks. */
static pid_t half_patched;
static void close_half_patched(void)
{
    int closed = !close_started(half_patched);
    half_patched = 0;
    if (!closed)
        set_launch_failure("The patches went in only in part. Close GT7 and start it again");
    notify(closed ? "GT7 EE: GT7 was closed because its patches went in only in part. Start it again."
                  : "GT7 EE: The patches went in only in part. Do not play: close GT7 and start it again.");
}
/* A GT7 with other bytes than the clean game's must not go on either. It can be
 * an old offline patch in the files, which works by itself and can empty the
 * online save; GT7 opens that 8 to 9 seconds after its process begins. It can be
 * another payload, too, that changed the game in memory, or a copy nobody here has
 * seen: from here they look the same. Every start that finds one comes here. */
static pid_t changed_copy;
static const struct
{
    const char *closed, *open; /* why, once it is gone, and when it could not be closed */
    int stage;
} closings[] = {
    {"This GT7 is not the copy that GT7 EE knows. It was closed to protect your online career",
     "This GT7 is not the copy that GT7 EE knows and could not be closed. Close it now to protect your online career", LAUNCH_CHANGED},
    {"The eboot.bin in a backports folder is not the one that GT7 EE knows. GT7 was closed to protect your online career",
     "The eboot.bin in a backports folder is not the one that GT7 EE knows. Close GT7 now to protect your online career", LAUNCH_CHANGED},
    {"A drive took too long to answer, so GT7 was not checked and was closed to protect your online career. Wait a moment, then start it again",
     "A drive took too long to answer, so GT7 was not checked. Close it now to protect your online career. Wait a moment, then start it again", LAUNCH_UNSEEN}};
enum
{
    IN_THE_GAME,
    IN_A_FOLDER,
    NOT_LOOKED
};
static int closing; /* why changed_copy is to be closed */
#define OPEN_MOST 5000 /* ms from the report of the start to the order to close */
static double reported;   /* when it came */
static _Atomic(uintptr_t) before_close;
void gt7_engine_before_close(int (*call)(unsigned milliseconds)) { atomic_store(&before_close, (uintptr_t)call); }
static double milliseconds_now(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)t.tv_sec * 1e3 + (double)t.tv_nsec / 1e6;
}
static int apply_gt7(pid_t pid, int final_attempt);
static void close_changed_copy(void)
{
    pid_t pid = changed_copy;
    changed_copy = 0;
    /* Looked at twice: a game that was not quite loaded yet is no changed one. */
    usleep(200000);
    (void)apply_gt7(pid, 1);
    if (!changed_copy)
        return;
    changed_copy = 0;
    if (closing == NOT_LOOKED)
        engine_log("Launch: a drive does not answer, GT7 was not checked and is to be closed");
    else
        engine_log("Launch: this GT7 is not the known copy, it is to be closed");
    int (*call)(unsigned) = (int (*)(unsigned))atomic_load(&before_close);
    double left = reported + OPEN_MOST - milliseconds_now();
    int expected = call && call(left > 0 ? (unsigned)left : 0);
    int closed = !close_started(pid);
    if (!closed)
        engine_log("Launch: GT7 could not be closed");
    const char *why = closed ? closings[closing].closed : closings[closing].open;
    set_launch_failure(why);
    atomic_store(&launch_stage, closings[closing].stage);
    if (!closed || !expected)
        notify("GT7 EE: %s.%s", why, closed && closing != NOT_LOOKED ? " The GT7 EE page says what to do." : "");
}
/* For a start whose patches are without Offline Mode, or that gets none: an old
 * patch works whatever is turned on here, and it is in Offline Mode's places that
 * it shows. Nothing is written. 1 when one of them holds bytes that no known game
 * has there; one that cannot be read says nothing about the others. */
static int offline_changed(pid_t pid, uintptr_t base, LaunchCheck *check)
{
    Config only = defaults();
    only.mask = FEATURE_BIT(FEATURE_OFFLINE_MODE);
    PatchPlan *plan = malloc(sizeof(*plan));
    int changed = 0;
    if (plan && !build_patch_plan(&only, plan))
        for (size_t i = 0; i < plan->count; i++)
        {
            const PatchOperation *op = &plan->operations[i];
            static unsigned char now[8192]; /* only the launch service comes here */
            if (op->length > sizeof(now) || read_mem(pid, base + op->address - LIVE_IMAGE_BASE, now, op->length))
            {
                check->stopped = 1;
                continue;
            }
            changed |= !check_place(check, plan, i, now);
        }
    changed |= !check_sdk(pid, check);
    free(plan);
    set_launch_check(check);
    if (!changed)
        return 0;
    changed_copy = pid;
    return 1;
}
/* Before anything of GT7 is compared: 1 when the console keeps its code back. At the start of the process it may
 * not be there yet, so the first question of the launch hook waits half a second for it, the last one 1.5 s. What
 * cannot be read for another reason is left to those who compare: they say which place it is. */
static int code_locked(pid_t pid, uintptr_t base, int final_attempt, LaunchCheck *check)
{
    double until = milliseconds_now() + (final_attempt ? 1500 : 500);
    int result = code_look(pid, base, &check->code_read), looks = 1;
    for (; result && milliseconds_now() < until && !sdk_hangs(); looks++)
    {
        usleep(20000);
        result = code_look(pid, base, &check->code_read);
    }
    if (!result && looks > 1)
        engine_log_result("GT7: its code came late, at look", looks);
    check->code_places = CODE_PLACES;
    check->code_kept = result == KEPT_BACK;
    set_launch_check(check);
    atomic_store(&code_given, check->code_kept ? 0 : pid);
    if (check->code_kept && final_attempt)
    {
        atomic_store(&code_kept, pid);
        engine_log_result("GT7: the PS5 keeps its code locked, places read", check->code_read);
    }
    return check->code_kept;
}
static int apply_gt7(pid_t pid, int final_attempt)
{
    AppInfo app = {0};
    char version[32] = {0}, failure[PATCH_FAILURE_SIZE] = "";
    Module game;
    LaunchCheck check = {0};
    set_launch_check(&check);
    dealers_forget();
    if (!final_attempt)
        sdk_fits.pid = 0; /* another game, also with the number of the one before */
    if (sceKernelGetAppInfo(pid, &app) || !title_is_gt7(app.title_id))
    {
        atomic_store(&launch_stage, LAUNCH_NOT_GT7);
        return 0;
    }
    int unknown = sceShellCoreUtilGetAppLaunchedParamString(app.app_id, "CONTENT_VERSION", version, sizeof(version));
    snprintf(check.version, sizeof(check.version), "%s", unknown ? "" : version);
    set_launch_check(&check);
    if (unknown || strcmp(version, "01.710.000"))
    {
        atomic_store(&launch_stage, LAUNCH_VERSION);
        if (final_attempt)
            notify("GT7 EE: patches skipped. This payload requires version 01.710.000.");
        return 0;
    }
    int other = strcmp(app.title_id, title_id()) != 0;
    const char *overlaid = process_overlaid(pid, app.title_id, final_attempt ? ASKED_AGAIN : ASKED_FIRST);
    /* Nothing goes in then, but GT7 must not go on with an old patch either. Below
     * OVERLAY_FIRMWARE its memory is not even read with a file in such a folder,
     * which a drive that does not answer can hide. */
    int slow = overlaid && !strcmp(overlaid, OVERLAY_SLOW), touch = !overlaid || !overlay_any_counts();
    closing = !touch ? NOT_LOOKED : overlaid && !slow ? IN_A_FOLDER : IN_THE_GAME;
    if (slow && !touch)
    {
        changed_copy = pid;
        return 1;
    }
    if (firmware_version() >= 0x1400 && !main_module(pid, &game) && game.mapbase)
    {
        check.base = game.mapbase;
        if (code_locked(pid, game.mapbase, final_attempt, &check))
        {
            if (!final_attempt)
                return 0; /* it is asked again: only the last answer counts */
            static const char locked[] = "This copy of GT7 is locked by the PS5 on firmware 14 (disc or PS Store copy). Nothing went in, so Offline Mode is not on";
            _Static_assert(sizeof(locked) <= PATCH_FAILURE_SIZE, "room for the whole text");
            atomic_store(&launch_stage, LAUNCH_LOCKED);
            set_launch_failure(locked);
            notify("GT7 EE: %s. GT7 runs unchanged.", locked);
            return 0;
        }
    }
    if ((other || overlaid) && touch && !main_module(pid, &game) && game.mapbase)
    {
        check.base = game.mapbase;
        if (offline_changed(pid, game.mapbase, &check))
            return 1;
    }
    if (other)
    {
        /* Its saves were not copied, and what the payload remembers is about the one it was started for. */
        atomic_store(&launch_stage, LAUNCH_OTHER_COPY);
        int kept = !title_next(state_root, app.title_id);
        snprintf(failure, sizeof(failure), "GT7 EE is set to %s, this is %s. %s", title_id(), app.title_id,
                 kept ? "Close GT7 and restart the PS5: then it takes this one" : "It could not be changed");
        set_launch_failure(failure);
        if (final_attempt)
            notify("GT7 EE: GT7 runs without patches. %s.", failure);
        return 0;
    }
    if (overlaid)
    {
        engine_log("Launch: a backports folder keeps the patches out");
        atomic_store(&launch_stage, LAUNCH_OVERLAID);
        set_launch_failure(overlaid);
        if (final_attempt)
            notify("GT7 EE: GT7 runs without patches. %s.", overlaid);
        return 0;
    }
    engine_log("Launch: GT7 is starting");
    if (main_module(pid, &game) || !game.mapbase)
    {
        atomic_store(&launch_stage, LAUNCH_MODULE);
        if (sdk_hangs())
            set_launch_failure("The console does not answer. Restart the PS5");
        if (final_attempt)
            notify(sdk_hangs() ? "GT7 EE: GT7 runs without patches. The console does not answer. Restart the PS5."
                               : "GT7 EE: could not locate the game executable. Close GT7 and retry.");
        return 0;
    }
    engine_log_result("Launch: GT7 is at", (long)game.mapbase);
    check.base = game.mapbase;
    set_launch_check(&check);
    Config config;
    if (load_config(state_root, &config))
    {
        if (offline_changed(pid, game.mapbase, &check))
            return 1;
        atomic_store(&launch_stage, LAUNCH_CONFIG);
        if (final_attempt)
            notify("GT7 EE: could not read saved patch choices. Close GT7 and save again.");
        return 0;
    }
    /* Firmware 14.x loads GT7 somewhere else at each start. These hold addresses for the usual place. */
    const unsigned fixed = FEATURE_BIT(FEATURE_RACE_INFO_DISPLAY) | FEATURE_BIT(FEATURE_WHEEL_OFFSETS);
    int left_out = game.mapbase != LIVE_IMAGE_BASE && ((config.mask & fixed) || config.country >= 0);
    if (left_out)
    {
        config.mask &= ~fixed;
        config.country = -1;
    }
    PatchPlan *plan = malloc(sizeof(*plan));
    if (!plan || build_patch_plan(&config, plan))
    {
        free(plan);
        if (offline_changed(pid, game.mapbase, &check))
            return 1;
        atomic_store(&launch_stage, LAUNCH_PREPARE);
        if (final_attempt)
            notify("GT7 EE: could not prepare patches.");
        return 0;
    }
    if (plan->career_data)
    {
        CareerChoices choices;
        career_start_choices(pid, &choices);
        memcpy(plan->career_data, &choices, sizeof(choices));
    }
    int patched = 0;
    int failed = apply_patch_plan(pid, &game, plan, failure, sizeof(failure), &patched, &check);
    set_launch_check(&check);
    if (failed == CHANGED_COPY)
        changed_copy = pid;
    if (failed && check.stopped)
    {
        check.count = 0; /* counted anew */
        check.sdk_of = NULL;
    }
    /* The patches are in first: nothing may hold them up. */
    if (failed == CHANGED_COPY || ((!(config.mask & FEATURE_BIT(FEATURE_OFFLINE_MODE)) || (failed && check.stopped)) && offline_changed(pid, game.mapbase, &check)))
    {
        /* Closed by patch_service once ShellCore has its answer. */
        free(plan);
        return 1;
    }
    if (!failed)
        engine_log("Launch: patches written");
    if (!failed && plan->skipped)
        strcpy(failure, "Race Display, More wheel offsets and Flag are left out while Car DLC is on");
    if (!failed && left_out)
        strcpy(failure, "Race Display, More wheel offsets and Flag are left out on this firmware: it loads GT7 at another address");
    int skipped = !failed && (plan->skipped || left_out);
    const char *dealers = dealers_prepare(!failed && config.mask & FEATURE_BIT(FEATURE_OFFLINE_MODE));
    if (dealers)
        engine_log(dealers);
    set_launch_failure(failure);
    atomic_store(&race_lost, 0);
    if (!failed && (plan->live_bridge || plan->wheel_runtime) && live_install(pid, game.mapbase))
    {
        runtime_failed(plan->live_bridge, plan->wheel_runtime, final_attempt);
        free(plan);
        return 0;
    }
    if (!failed && plan->wheel_runtime)
    {
        pending_wheel.pid = pid;
        pending_wheel.base = game.mapbase;
        pending_wheel.race_info = plan->live_bridge;
    }
    if (!failed && (plan->live_bridge || plan->wheel_runtime))
        patched = 1;
    free(plan);
    if (failed == HALF_PATCHED)
    {
        /* Closed by patch_service once ShellCore has its answer. No second attempt. */
        atomic_store(&launch_stage, LAUNCH_CLOSED);
        set_launch_failure("The patches went in only in part, so GT7 was closed. Start it again");
        half_patched = pid;
        return 1;
    }
    if (failed)
    {
        atomic_store(&launch_stage, LAUNCH_PATCH);
        if (final_attempt)
            notify("GT7 EE: GT7 runs without patches. %s.", failure);
        return 0;
    }
    else if (pending_wheel.pid)
    {
        atomic_store(&launch_stage, LAUNCH_RUNTIME);
    }
    else if (patched)
    {
        atomic_store(&launch_stage, LAUNCH_APPLIED);
        if (skipped)
            notify("GT7 EE: Saved patches applied. %s.", failure);
        else
            notify("GT7 EE: Saved patches applied.");
    }
    else
    {
        atomic_store(&launch_stage, LAUNCH_UNCHANGED);
        notify("GT7 EE: all patches are disabled. Launching without changes.");
    }
    return 1;
}
/* Where the launch hook reports a start of GT7. The socket, or -1. */
static int open_service(void)
{
    int s = socket(AF_INET, SOCK_STREAM, 0);
    if (s < 0)
        return -1;
    struct sockaddr_in addr = {0};
    addr.sin_len = sizeof(addr);
    addr.sin_family = AF_INET;
    addr.sin_port = htons(SERVICE_PORT);
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    int opt = 1;
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));
    if (bind(s, (void *)&addr, sizeof(addr)) || listen(s, 4))
    {
        int error = errno;
        close(s);
        errno = error;
        return -1;
    }
    return s;
}
/* The next launch request, or -1: look again. Rest mode can make the listening
 * socket unusable (open_listener in main.c); without a new one GT7 would start
 * without patches. Wakes up by itself, so that nobody has to shut down a socket
 * that this thread may be replacing. */
static int next_request(void)
{
    fd_set set;
    struct timeval timeout = {0, 250000};
    FD_ZERO(&set);
    FD_SET(service, &set);
    int ready = select(service + 1, &set, NULL, NULL, &timeout), fd = ready > 0 ? accept(service, NULL, NULL) : -1;
    if (!ready || fd >= 0)
    {
        /* A new socket counts once it has worked. */
        if (!atomic_load(&live))
            engine_log("Launch service: listening again");
        atomic_store(&live, 1);
        return fd;
    }
    if (errno == EINTR)
        return -1;
    int error = errno;
    if (atomic_exchange(&live, 0))
        engine_log_result("Launch service: listener lost, errno", error);
    close(service);
    /* The next socket may fail at once, too: never without a pause. */
    do
        usleep(100000);
    while ((service = open_service()) < 0 && !atomic_load(&ending));
    return -1;
}
static void *patch_service(void *unused)
{
    (void)unused;
    while (!atomic_load(&ending))
    {
        int fd = next_request();
        if (fd < 0)
            continue;
        struct timeval timeout = {10, 0};
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
        setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout));
        PatchRequest request = {0};
        size_t n = 0;
        while (n < sizeof(request))
        {
            ssize_t r = recv(fd, (char *)&request + n, sizeof(request) - n, 0);
            if (r <= 0)
                break;
            n += (size_t)r;
        }
        if (n == sizeof(request) && request.pid > 0)
        {
            reported = milliseconds_now();
            atomic_store(&launch_pid, request.pid);
            atomic_store(&launch_stage, LAUNCH_REQUESTED);
            atomic_fetch_add(&launch_requests, 1); /* last: who sees it does not see the stage before */
            unsigned char ack = apply_gt7(request.pid, request.final_attempt) ? 1 : 0;
            send(fd, &ack, 1, 0);
        }
        close(fd);
        if (changed_copy)
            close_changed_copy();
        if (half_patched)
            close_half_patched();
        if (pending_wheel.pid)
        {
            int race_missing, result = wheel_install_finish(&race_missing);
            pending_wheel.pid = 0;
            if (result < 0)
                runtime_failed(race_missing, 1, 1);
            else
            {
                atomic_store(&launch_stage, LAUNCH_APPLIED);
                if (!result) /* else GT7 is closed already */
                    notify("GT7 EE: Saved patches applied.");
            }
        }
    }
    return NULL;
}
static void end_service(void)
{
    atomic_store(&ending, 1);
    pthread_join(thread, NULL);
    pthread_join(watch, NULL);
    atomic_store(&live, 0);
    if (service >= 0)
        close(service);
    service = -1;
}
/* As hook_watch saw it last, at most a second ago. */
int gt7_engine_ready(void)
{
    return atomic_load(&active) && !atomic_load(&damaged) && atomic_load(&hook_state) == HOOK_IN && atomic_load(&live) && !sdk_hangs();
}
int gt7_engine_active(void) { return atomic_load(&active) && !atomic_load(&damaged); }
void gt7_engine_hook(EngineHook *out)
{
    static const char *const states[] = {"out", "in", "foreign", "stuck"};
    int state = atomic_load(&hook_state), on = atomic_load(&active);
    out->state = states[state];
    out->address = on && state == HOOK_IN ? bridge : 0;
    out->locked = out->address && atomic_load(&hook_locked);
    out->repairs = atomic_load(&hook_repairs);
    out->matches = atomic_load(&hook_matches);
    out->older = atomic_load(&hook_older);
    out->pointers = atomic_load(&hook_pointers);
    out->damaged = atomic_load(&damaged);
    if (sdk_hangs())
        out->problem = "The console does not answer. Restart the PS5";
    else if (out->damaged && !(on && state == HOOK_STUCK))
        out->problem = icon_left;
    else if (on && (state == HOOK_FOREIGN || state == HOOK_STUCK || atomic_load(&hook_failures) >= 3))
        out->problem = atomic_load(&hook_problem);
    else /* what is over in a moment is no problem */
    {
        const char *overlaid = !on || state == HOOK_IN ? overlay_known(title_id()) : NULL; /* why nothing goes in */
        out->problem = overlaid ? overlaid : "";
    }
}
/* A GT7 that the launch hook did not report runs unchanged, and what is known is
 * about the start before it. A report that comes in meanwhile wins. */
static void forget_other_start(int running)
{
    int pid = atomic_load(&launch_pid), stage = atomic_load(&launch_stage);
    if (pid && running > 0 && running != pid && atomic_compare_exchange_strong(&launch_pid, &pid, 0) &&
        atomic_compare_exchange_strong(&launch_stage, &stage, LAUNCH_NONE))
        set_launch_failure("");
}
void gt7_engine_launch_status(int running, unsigned *requests, int *pid, const char **stage, char failure[PATCH_FAILURE_SIZE])
{
    forget_other_start(running);
    pthread_mutex_lock(&launch_failure_lock);
    memcpy(failure, launch_failure, sizeof(launch_failure));
    pthread_mutex_unlock(&launch_failure_lock);
    unsigned count = atomic_load(&launch_requests), state = (unsigned)atomic_load(&launch_stage);
    if (state >= sizeof(launch_stages) / sizeof(launch_stages[0]))
        state = LAUNCH_NONE;
    if (requests)
        *requests = count;
    if (pid)
        *pid = atomic_load(&launch_pid);
    if (stage)
        *stage = launch_stages[state];
}
int gt7_engine_launch_fits(int running)
{
    int stage = atomic_load(&launch_stage);
    return running > 0 && atomic_load(&launch_pid) == running && (stage == LAUNCH_RUNTIME || stage == LAUNCH_APPLIED || stage == LAUNCH_UNCHANGED);
}
int gt7_engine_start(void)
{
    if (atomic_load(&damaged))
        return ENGINE_FAILED;
    if (!atomic_load(&active))
    {
        /* First the port: whoever has it is another engine, and its hook stays. */
        service = open_service();
        if (service < 0)
            return errno == EADDRINUSE ? ENGINE_OTHER : ENGINE_FAILED;
        atomic_store(&ending, 0);
        atomic_store(&live, 1);
        int threads = !pthread_create(&thread, NULL, patch_service, NULL);
        threads += threads && !pthread_create(&watch, NULL, hook_watch, NULL);
        if (threads < 2)
        {
            atomic_store(&ending, 1);
            if (threads)
                pthread_join(thread, NULL);
            atomic_store(&live, 0);
            close(service);
            service = -1;
            return ENGINE_FAILED;
        }
        pthread_mutex_lock(&hook_lock);
        hook_was_in = 0;
        atomic_store(&hook_told, 0);
        atomic_store(&hook_failures, 0);
        for (int i = 0; i < 3 && !hook_step() && atomic_load(&hook_state) != HOOK_FOREIGN; i++)
            usleep(200000);
        const char *why = atomic_load(&hook_problem);
        int state = atomic_load(&hook_state), nothing = state == HOOK_FOREIGN || (state == HOOK_OUT && why == not_found);
        atomic_store(&active, !nothing);
        pthread_mutex_unlock(&hook_lock);
        if (nothing)
        {
            end_service();
            return state == HOOK_FOREIGN ? ENGINE_OTHER : ENGINE_FAILED;
        }
        if (state != HOOK_IN)
            atomic_store(&hook_told, state == HOOK_STUCK ? 2 : 1); /* by the caller */
    }
    else
    {
        pthread_mutex_lock(&hook_lock);
        (void)hook_step();
        pthread_mutex_unlock(&hook_lock);
    }
    if (atomic_load(&hook_state) != HOOK_IN)
        return ENGINE_REFUSED;
    /* The listener may be on its way back. */
    for (int i = 0; i < 20 && !atomic_load(&live); i++)
        usleep(100000);
    return atomic_load(&live) ? ENGINE_STARTED : ENGINE_LATER;
}
int gt7_engine_stop(void)
{
    int out = 0;
    pthread_mutex_lock(&hook_lock); /* a start that is under way ends first */
    if (!atomic_load(&active))
    {
        pthread_mutex_unlock(&hook_lock);
        return atomic_load(&damaged) ? -1 : 0;
    }
    for (int i = 0; i < 10 && !out; i++)
    {
        if (i)
            usleep(100000);
        int look = hook_look();
        /* Somebody else's pointer stays, and our code with it: they may go on
         * to it. It does nothing when nobody answers. */
        if (look == LOOK_FOREIGN_LOST)
            (void)bridge_write();
        out = look == LOOK_IN || look == LOOK_LOST ? !hook_point(original) : look != LOOK_NO_ANSWER;
    }
    if (out)
    {
        atomic_store(&active, 0);
        atomic_store(&hook_state, HOOK_OUT);
    }
    pthread_mutex_unlock(&hook_lock);
    if (!out)
        return -1;
    end_service();
    /* The code stays where it is, and locked: another ShellCore thread may still
     * return through it. The restored pointer prevents new calls. */
    return 0;
}
/* Another engine has the port. Its hook stays, unless it has come apart since
 * this payload was loaded (hook_find). */
int gt7_engine_rescue(void)
{
    if (atomic_load(&active))
        return 0;
    pthread_mutex_lock(&hook_lock);
    int result = hook_find(1);
    pthread_mutex_unlock(&hook_lock);
    return result == FOUND_STUCK ? -1 : 0;
}
int gt7_foreground_user(uint32_t *user)
{
    *user = 0;
    if (!user_service_ready)
    {
        int result = sceUserServiceInitialize(NULL);
        if (result)
            return result;
        user_service_ready = 1;
    }
    if (sceUserServiceGetForegroundUser(user) || *user == 0xffffffffU)
        *user = 0;
    return 0;
}
int gt7_launch_game(void)
{
    uint32_t user;
    const char *argv[] = {NULL};
    Gt7LaunchContext context = {0};
    int result = gt7_foreground_user(&user);
    if (result)
        return result;
    if (user)
    {
        context.structsize = sizeof(context);
        context.user_id = user;
        return sceSystemServiceLaunchApp(title_id(), argv, &context);
    }
    return sceSystemServiceLaunchApp(title_id(), argv, NULL);
}
/* ShadowMountPlus may already own AppInstallAll. Its bridge deliberately
 * exposes one-shot title/base-directory immediates. Reuse it only after
 * verifying the exact firmware cave and bridge ABI; otherwise leave another
 * payload's hook untouched. */
static int install_with_shadowmount_bridge(const IconProfile *profile, int (*install_all)(void *), int *handled)
{
    *handled = 0;
    const uintptr_t cave = module.mapbase + profile->smp_cave;
    const uintptr_t hook = cave + 0x260;
    const uintptr_t target = module.mapbase + profile->install_all;
    unsigned char target_bytes[12], marker[2], hook_head[4];
    if (read_mem(shell, target, target_bytes, sizeof(target_bytes)) || read_mem(shell, cave, marker, sizeof(marker)) || read_mem(shell, hook, hook_head, sizeof(hook_head)))
        return -1;
    uintptr_t destination = 0;
    memcpy(&destination, target_bytes + 2, sizeof(destination));
    if (target_bytes[0] != 0x48 || target_bytes[1] != 0xb8 || target_bytes[10] != 0xff || target_bytes[11] != 0xe0 || destination != hook || marker[0] != 0x66 || marker[1] != 0x90 || hook_head[0] != 0xb0 || hook_head[2] != 0x84 || hook_head[3] != 0xc0)
        return 0;
    *handled = 1;
    engine_log("Icon: reusing existing ShadowMountPlus registration bridge");
    unsigned char title[16] = {0}, directory[16] = {0}, armed = 1, disarmed = 0;
    memcpy(title, "GTPS00001", 9);
    memcpy(directory, "/user/app/", 10);
    if (verified_write(shell, cave + 0x26c, title, 8) || verified_write(shell, cave + 0x27a, title + 8, 8) ||
        verified_write(shell, cave + 0x289, directory, 8) || verified_write(shell, cave + 0x298, directory + 8, 8) ||
        verified_write(shell, cave + 0x261, &armed, 1))
        return -1;
    int result = install_all(NULL);
    if (verified_write(shell, cave + 0x261, &disarmed, 1))
    {
        damaged = 1;
        return -1;
    }
    engine_log_result("Icon: ShadowMountPlus registration result", result);
    return (result == 0 || (uint32_t)result == 0x80990002U) ? 1 : -1;
}
static void mark_icon_installed(void)
{
    FILE *f = fopen(DATA_DIR "/icon-installed", "w");
    if (f)
    {
        fputs("GTPS00001\n", f);
        fflush(f);
        fsync(fileno(f));
        fclose(f);
    }
}
/* stat, not access: access reported the installed icon's param.json missing
 * while the file was there (access checks the real uid, likely not raised for a
 * payload), so starts reinstalled the icon; one reinstall hung in dlopen on
 * 2026-11-23 and left the payload unkillable. */
static int file_exists(const char *path)
{
    struct stat info;
    return stat(path, &info) == 0;
}
/* AppInstUtil, ready for use, or NULL. It requires UserService to be loaded
 * first on 12.40. Both are optional so shortcut setup cannot prevent the
 * payload from starting. */
static void *app_inst_util(void)
{
    void *user_library, *install_library;
    engine_log("Icon: loading UserService prerequisite");
    user_library = dlopen("/system/common/lib/libSceUserService.sprx", RTLD_LAZY);
    if (!user_library)
    {
        engine_log("Icon: UserService load failed");
        return NULL;
    }
    engine_log("Icon: loading AppInstUtil");
    install_library = dlopen("/system/common/lib/libSceAppInstUtil.sprx", RTLD_LAZY);
    if (!install_library)
    {
        engine_log("Icon: AppInstUtil load failed");
        return NULL;
    }
    int (*initialize)(void) = (int (*)(void))dlsym(install_library, "sceAppInstUtilInitialize");
    if (!initialize || initialize())
    {
        engine_log("Icon: AppInstUtil initialization failed");
        return NULL;
    }
    return install_library;
}
/* The system's own uninstall, as for any game. The next start of the payload
 * puts the icon back. */
int gt7_remove_icon(void)
{
    unlink(DATA_DIR "/icon-installed");
    if (!file_exists("/user/app/GTPS00001/sce_sys/param.json"))
        return 0;
    void *library = app_inst_util();
    int (*uninstall)(const char *) = library ? (int (*)(const char *))dlsym(library, "sceAppInstUtilAppUnInstall") : NULL;
    if (!uninstall)
        return -1;
    int result = uninstall("GTPS00001");
    engine_log_result("Icon: removal result", result);
    return result ? -1 : 0;
}
/* With hook_lock held: the hook's place in ShellCore is used. */
static int register_icon(const IconProfile *profile, int (*install_all)(void *))
{
    if (shell_locate())
    {
        engine_log("Icon: ShellCore lookup failed");
        return -1;
    }
    int handled = 0, shared = install_with_shadowmount_bridge(profile, install_all, &handled);
    if (handled)
    {
        if (shared > 0)
        {
            mark_icon_installed();
            return 0;
        }
        return -1;
    }
    int ready;
    if (atomic_load(&active))
        ready = hook_step();
    else
    {
        /* The hook of another engine that is alive stays. */
        int port = open_service();
        if (port >= 0)
            close(port);
        ready = !hook_find(port < 0) && !bridge_write();
    }
    if (!ready)
    {
        engine_log("Icon: bridge preparation failed");
        return -1;
    }
    /* Firmware 12 removed the public TitleDir RPC. Temporarily redirect the
     * internal AppInstallAll dispatcher to our fixed-title registration call.
     * Restore and verify its bytes regardless of registration result. */
    uintptr_t target = module.mapbase + profile->install_all, destination = bridge + HOOK_ICON;
    unsigned char original_bytes[12], jump[12] = {0x48, 0xb8};
    const unsigned char prologue[] = {0x55, 0x48, 0x89, 0xe5};
    if (read_mem(shell, target, original_bytes, sizeof(original_bytes)) || memcmp(original_bytes, prologue, 4))
    {
        engine_log("Icon: AppInstallAll target prologue mismatch");
        return -1;
    }
    unsigned char install_prologue[4];
    if (read_mem(shell, module.mapbase + profile->title_dir, install_prologue, 4) || memcmp(install_prologue, prologue, 4))
    {
        engine_log("Icon: TitleDir target prologue mismatch");
        return -1;
    }
    memcpy(jump + 2, &destination, 8);
    jump[10] = 0xff;
    jump[11] = 0xe0;
    engine_log("Icon: redirecting fixed-title registration call");
    if (stopped_swap(target, original_bytes, jump, sizeof(jump)))
    {
        engine_log("Icon: redirect swap failed");
        return -1;
    }
    int result = install_all(NULL);
    if (stopped_swap(target, jump, original_bytes, sizeof(original_bytes)))
    {
        damaged = 1;
        return -1;
    }
    FILE *log = fopen(DATA_DIR "/startup.log", "a");
    if (log)
    {
        fprintf(log, "Icon: registration result 0x%08x\n", (unsigned)result);
        fclose(log);
    }
    if (result == 0 || (uint32_t)result == 0x80990002U)
    {
        mark_icon_installed();
        return 0;
    }
    return -1;
}
int gt7_install_icon(int asked)
{
    engine_log("Icon: checking installation");
    const char *marker = DATA_DIR "/icon-installed";
    const char *metadata = "/user/app/GTPS00001/sce_sys/param.json";
    if (file_exists(marker))
    {
        if (file_exists(metadata))
            return 0;
        engine_log("Icon: stale installation marker removed");
        unlink(marker);
    }
    /* Before anything of an icon that is there is taken away. */
    const IconProfile *profile = icon_profile();
    if (!gt7_firmware_known())
    {
        engine_log("Icon: unsupported firmware profile");
        return -1;
    }
    if (gt7_icon_on_request() && !asked)
    {
        engine_log("Icon: only on request on this firmware");
        return 1;
    }
    void *install_library = app_inst_util();
    if (!install_library)
        return -1;
    int (*install_all)(void *) = (int (*)(void *))dlsym(install_library, "sceAppInstUtilAppInstallAll");
    int (*install_title_dir)(const char *, const char *, void *) = (int (*)(const char *, const char *, void *))dlsym(install_library, "sceAppInstUtilAppInstallTitleDir");
    int (*uninstall)(const char *) = (int (*)(const char *))dlsym(install_library, "sceAppInstUtilAppUnInstall");
    if ((!install_all && firmware_version() >= 0x1200) || (!install_title_dir && firmware_version() < 0x1200))
    {
        engine_log("Icon: registration API resolution failed");
        return -1;
    }
    /* Remove an existing GTPS00001 once (GT7Patcher's shortcut) to put this
     * edition's name and icon in its place: the registration call does not
     * replace the cached metadata of an installed title. */
    if (file_exists("/user/app/GTPS00001/sce_sys/param.json") && uninstall)
    {
        int result = uninstall("GTPS00001");
        engine_log_result("Icon: previous registration removal result", result);
    }
    if (mkdir("/user/app/GTPS00001", 0755) && errno != EEXIST)
        return -1;
    if (mkdir("/user/app/GTPS00001/sce_sys", 0755) && errno != EEXIST)
        return -1;
    const char *paths[] = {"/user/app/GTPS00001/sce_sys/param.json", "/user/app/GTPS00001/sce_sys/icon0.png"};
    const unsigned char *assets[] = {icon_param, icon_png};
    size_t sizes[] = {sizeof(icon_param) - 1, sizeof(icon_png)};
    for (unsigned i = 0; i < 2; i++)
    {
        FILE *f = fopen(paths[i], "wb");
        if (!f)
            return -1;
        int bad = fwrite(assets[i], 1, sizes[i], f) != sizes[i];
        if (fflush(f) || fsync(fileno(f)))
            bad = 1;
        if (fclose(f))
            bad = 1;
        if (bad)
            return -1;
    }
    /* Firmware before 12.00 still exposes the public TitleDir API. */
    if (firmware_version() < 0x1200)
    {
        if (!install_title_dir)
        {
            engine_log("Icon: TitleDir registration API unavailable");
            return -1;
        }
        int result = install_title_dir("GTPS00001", "/user/app/", NULL);
        engine_log_result("Icon: TitleDir registration result", result);
        if (result == 0 || (uint32_t)result == 0x80990002U)
        {
            mark_icon_installed();
            return 0;
        }
        return -1;
    }
    pthread_mutex_lock(&hook_lock);
    int result = register_icon(profile, install_all);
    pthread_mutex_unlock(&hook_lock);
    return result;
}
