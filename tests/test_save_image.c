/* SPDX-License-Identifier: GPL-3.0-only
 *
 * Mounting a save, on a stand-in of the console: the unsealed key, a mount that
 * fails, one that the check does not see, and one that does not go away. And
 * who uses a save: both copies of GT7. */
#include <assert.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/param.h>
#include <sys/stat.h>
#include <unistd.h>

#include "career_files.h"

static int raised;
/* The console's mount list. */
#define MNT_NOWAIT 0
struct statfs
{
    char f_mntonname[128], f_mntfromname[128];
};
static int getfsstat(struct statfs *list, long size, int flags);
static int fake_ioctl(int fd, unsigned long request, void *data);
static int fake_stat(const char *path, struct stat *st);
static int fake_open(const char *path, int flags);
#define _SYS_MOUNT_H 1 /* Linux has another one */
#define ioctl fake_ioctl
#define open fake_open
#define stat(path, st) fake_stat(path, st)
#define usleep(us) assert(!raised)
#define setuid(uid) assert(raised && !(uid))
#include "../src/save_image.c"
#undef open
#undef stat

static int mounts, most, mount_calls, unmount_calls, logs;
static int mount_list_fails, blind, mount_fails, unmount_fails, key_fails; /* unmount_fails: so many next ones */
static char mount_name[] = MNT_DIR, logged[300];
static const char *other_on, *other_from; /* one more mount, of somebody else */

int rights_raise(uint64_t authid, const uint8_t caps[16])
{
    assert(!raised++ && authid == 0x4800000000000010ULL && caps[7] == 0x40);
    return 0;
}
int rights_restore(void)
{
    assert(raised--);
    return 0;
}
int make_dir(const char *path) { return strcmp(path, MNT_DIR); }
void career_log(const char *format, ...)
{
    va_list a;
    assert(!raised);
    va_start(a, format);
    vsnprintf(logged, sizeof(logged), format, a);
    va_end(a);
    logs++;
}
static int fake_open(const char *path, int flags)
{
    return open(strcmp(path, "/dev/pfsmgr") ? path : "/dev/null", flags);
}
static int fake_ioctl(int fd, unsigned long request, void *data)
{
    uint8_t *key = data;
    assert(fd >= 0 && raised && request == PFSMGR_UNSEAL);
    for (int i = 0; i < 0x60; i++)
        assert(key[i] == i + 1);
    memset(key + 0x60, 0x5a, 0x20);
    return key_fails ? -1 : 0;
}
static int fake_stat(const char *path, struct stat *st)
{
    memset(st, 0, sizeof(*st));
    st->st_dev = !strcmp(path, MNT_DIR) && mounts && !blind ? 2 : 1;
    return 0;
}
static int getfsstat(struct statfs *list, long size, int flags)
{
    (void)flags;
    for (int i = 0; list && i < mounts; i++)
    {
        assert((size_t)size >= (size_t)(i + 1) * sizeof(*list));
        memset(&list[i], 0, sizeof(list[i]));
        snprintf(list[i].f_mntonname, sizeof(list[i].f_mntonname), "/user%s", mount_name);
    }
    if (list && other_on)
    {
        assert((size_t)size >= (size_t)(mounts + 1) * sizeof(*list));
        snprintf(list[mounts].f_mntonname, sizeof(list[mounts].f_mntonname), "%s", other_on);
        snprintf(list[mounts].f_mntfromname, sizeof(list[mounts].f_mntfromname), "%s", other_from);
    }
    return mount_list_fails ? -1 : mounts + (other_on != NULL);
}
int sceFsInitMountSaveDataOpt(MountOpt *opt) { return opt->budgetid != NULL; }
int sceFsInitUmountSaveDataOpt(UmountOpt *opt) { return opt->dummy; }
int sceFsMountSaveData(MountOpt *opt, const char *path, const char *mount, uint8_t *key)
{
    assert(raised && !strcmp(opt->budgetid, "system") && !strcmp(mount, MNT_DIR) && strstr(path, "image"));
    for (int i = 0; i < 0x20; i++)
        assert(key[i] == 0x5a);
    mount_calls++;
    if (mount_fails)
        return -1;
    mounts++;
    most = mounts > most ? mounts : most;
    return 0;
}
int sceFsUmountSaveData(UmountOpt *opt, const char *mount, int handle, int ignore)
{
    assert(raised && opt && !strcmp(mount, MNT_DIR) && !handle && !ignore);
    unmount_calls++;
    if (unmount_fails || !mounts)
    {
        unmount_fails -= unmount_fails > 0;
        return -1;
    }
    mounts--;
    return 0;
}
static int not_ready;
static int ready(void)
{
    assert(raised);
    return not_ready;
}

int main(void)
{
    char image[] = "/tmp/gt7ee-image-XXXXXX";
    uint8_t head[0x860];
    for (int i = 0; i < 0x60; i++)
        head[0x800 + i] = (uint8_t)(i + 1);
    int fd = mkstemp(image);
    assert(fd >= 0 && write(fd, head, sizeof(head)) == sizeof(head) && !close(fd));

    /* As it should be. */
    assert(!save_mount(image, ready) && mounts == 1 && save_mount(image, ready) == -1 && mounts == 1);
    assert(!save_unmount() && !mounts && !logs);
    /* GT7 started, no key, no mount, no image: nothing to take back. */
    mount_calls = unmount_calls = 0;
    not_ready = 1;
    assert(save_mount(image, ready) == -1 && !mount_calls);
    not_ready = 0, key_fails = 1;
    assert(save_mount(image, ready) == -1 && !mount_calls);
    key_fails = 0, mount_fails = 1;
    assert(save_mount(image, ready) == -1 && mount_calls == 1);
    mount_fails = 0;
    assert(save_mount("/tmp/no-image", ready) == -1 && mount_calls == 1);
    assert(!unmount_calls && !logs && !raised);

    /* The mount point has the same device number as its folder. */
    blind = 1;
    for (int i = 1; i <= 3; i++)
        assert(save_mount(image, ready) == -1 && !mounts && logs == i && strstr(logged, "unmounted again"));
    /* The unmount fails as well: nothing is mounted on top, and it is tried first the next time. */
    unmount_fails = 3;
    assert(save_mount(image, ready) == -1 && mounts == 1 && strstr(logged, "could not be unmounted"));
    mount_calls = 0;
    assert(save_mount(image, ready) == -1 && save_mount(image, ready) == -1 && mounts == 1 && !mount_calls);
    assert(save_mount(image, ready) == -1 && !mounts && mount_calls == 1);
    assert(most == 1);
    blind = 0;
    assert(!save_mount(image, ready));

    /* Three tries, then the caller hears that it is still mounted. */
    unmount_fails = 2;
    assert(!save_unmount() && !mounts && !save_mount(image, ready));
    unmount_fails = 3;
    assert(save_unmount() == -1 && mounts == 1);
    /* What a killed payload left. */
    assert(!save_in_use());
    save_unmount_stale();
    assert(!mounts && !raised);
    unlink(image);

    /* A running GT7, either copy, or its save open anywhere. */
    static const struct
    {
        const char *on, *from;
        int used;
    } others[] = {{"/mnt/sandbox/PPSA01317_000/app0", "/dev/lvd2", 1}, {"/mnt/sandbox/PPSA01316_000/app0", "/dev/lvd2", 1}, {"/mnt/sandbox/PPSA01316_001/savedata0", "/dev/lvd3", 1},
                  {"/mnt/pfs/x", "/user/home/1a2b3c4d/savedata_prospero/PPSA01316/sdimg_gt7offline", 1}, {"/mnt/pfs/gt7offline", "/dev/lvd3", 1},
                  {"/mnt/sandbox/PPSA01318_000/app0", "/dev/lvd2", 0}, {"/user/app/PPSA01316", "/dev/lvd2", 0}, {"/mnt/sandbox/", "", 0}};
    for (unsigned i = 0; i < sizeof(others) / sizeof(others[0]); i++)
    {
        other_on = others[i].on;
        other_from = others[i].from;
        assert(save_in_use() == others[i].used);
    }
    mount_list_fails = 1;
    assert(save_in_use() == -1);
    puts("save image: ok");
    return 0;
}
