/* SPDX-License-Identifier: GPL-3.0-only */
#include "save_image.h"

#include <fcntl.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/param.h>
#include <sys/ioctl.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <unistd.h>

#include "career_files.h"
#include "career_import.h"
#include "kernel_access.h"

#define PFSMGR_UNSEAL 0xc0845302

typedef struct
{
    uint8_t reserved;
    char *budgetid;
} MountOpt;
typedef struct
{
    uint8_t dummy;
} UmountOpt;
int sceFsInitMountSaveDataOpt(MountOpt *opt);
int sceFsMountSaveData(MountOpt *opt, const char *path, const char *mount, uint8_t *key);
int sceFsInitUmountSaveDataOpt(UmountOpt *opt);
int sceFsUmountSaveData(UmountOpt *opt, const char *mount, int handle, int ignore);

/* Under the rights to open saves. */
static int mount_locked(const char *image)
{
    uint8_t *data = calloc(1, 0x100);
    if (!data)
        return -1;
    int fd = open(image, O_RDONLY);
    int ok = fd >= 0 && pread(fd, data, 0x60, 0x800) == 0x60;
    if (fd >= 0)
        close(fd);
    int pfs = ok ? open("/dev/pfsmgr", O_RDWR) : -1;
    ok = pfs >= 0 && ioctl(pfs, PFSMGR_UNSEAL, data) >= 0;
    if (pfs >= 0)
        close(pfs);
    uint8_t key[0x20];
    memcpy(key, data + 0x60, sizeof(key));
    free(data);
    if (!ok)
        return -1;
    MountOpt opt;
    memset(&opt, 0, sizeof(opt));
    sceFsInitMountSaveDataOpt(&opt);
    opt.budgetid = "system";
    return sceFsMountSaveData(&opt, image, MNT_DIR, key) < 0 ? -1 : 0;
}

int save_rights_begin(void)
{
    static const uint8_t caps[16] = {[7] = 0x40};
    if (rights_raise(0x4800000000000010ULL, caps))
        return -1;
    setuid(0);
    return 0;
}

void save_rights_end(void)
{
    rights_restore();
}

/* Something is mounted on MNT_DIR when it is on another device than its folder. */
static int mounted_locked(void)
{
    struct stat mnt, folder;
    return !stat(MNT_DIR, &mnt) && !stat(CAREER_DIR, &folder) && mnt.st_dev != folder.st_dev;
}

static int unmount_locked(void)
{
    UmountOpt opt;
    memset(&opt, 0, sizeof(opt));
    sceFsInitUmountSaveDataOpt(&opt);
    return sceFsUmountSaveData(&opt, MNT_DIR, 0, 0) < 0 ? -1 : 0;
}

int save_mount(const char *image, int (*ready)(void))
{
    static int unseen; /* a mount that mounted_locked did not see is still there */
    int rc = -1, seen = 1;
    make_dir(MNT_DIR);
    if (save_rights_begin())
        return -1;
    if (unseen)
        unseen = unmount_locked();
    if (!unseen && !ready() && !mounted_locked() && !mount_locked(image))
    {
        seen = mounted_locked();
        if (seen)
            rc = 0;
        else
            unseen = unmount_locked();
    }
    save_rights_end();
    if (!seen)
        career_log("the console mounted a save, but not where it was looked for; %s",
                   unseen ? "it could not be unmounted" : "it was unmounted again");
    return rc;
}

int save_unmount(void)
{
    int left = 1;
    for (int tries = 0; left && tries < 3; tries++)
    {
        if (tries)
            usleep(500000);
        if (save_rights_begin())
            continue;
        unmount_locked();
        left = mounted_locked();
        save_rights_end();
    }
    sync();
    return left ? -1 : 0;
}

/* The console's mount list, malloc'd. Returns the count, or -1. */
static int mount_list(struct statfs **out)
{
    int n = getfsstat(NULL, 0, MNT_NOWAIT);
    if (n < 0)
        return -1;
    size_t size = ((size_t)n + 16) * sizeof(struct statfs);
    *out = malloc(size);
    if (!*out)
        return -1;
    n = getfsstat(*out, (long)size, MNT_NOWAIT);
    if (n < 0)
        free(*out);
    return n;
}

void save_unmount_stale(void)
{
    struct statfs *list;
    int n = mount_list(&list);
    if (n < 0)
        return;
    for (int i = 0; i < n; i++)
        /* The console may name /data by its real path. */
        if (strstr(list[i].f_mntonname, &MNT_DIR[sizeof("/data") - 1]))
            save_unmount();
    free(list);
}

int save_in_use(void)
{
    static const char sandbox[] = "/mnt/sandbox/PPSA01317_";
    struct statfs *list;
    int n = mount_list(&list), used = 0;
    if (n < 0)
        return -1;
    for (int i = 0; i < n; i++)
        used |= !strncmp(list[i].f_mntonname, sandbox, sizeof(sandbox) - 1) ||
                strstr(list[i].f_mntonname, "gt7offline") || strstr(list[i].f_mntfromname, "gt7offline");
    free(list);
    return used;
}
