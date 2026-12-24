/* SPDX-License-Identifier: GPL-3.0-only */
#include "career_files.h"
#include "save_image.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>

#define COPY_CHUNK (1u << 20)
#define SPACE_RESERVE (64ull << 20)

int is_file(const char *path, time_t *mtime, size_t *size)
{
    struct stat st;
    if (stat(path, &st) || !S_ISREG(st.st_mode))
        return 0;
    if (mtime)
        *mtime = st.st_mtime;
    if (size)
        *size = (size_t)st.st_size;
    return 1;
}

int is_dir(const char *path)
{
    struct stat st;
    return !stat(path, &st) && S_ISDIR(st.st_mode);
}

int make_dir(const char *path)
{
    if (career_fault("mkdir"))
        return -1;
    return mkdir(path, 0777) && errno != EEXIST ? -1 : 0;
}

static int write_all(int fd, const uint8_t *p, size_t n)
{
    if (career_fault("write"))
    {
        /* A full disk takes a part of the data first. */
        ssize_t part = write(fd, p, n / 2);
        (void)part;
        errno = ENOSPC;
        return -1;
    }
    while (n)
    {
        ssize_t w = write(fd, p, n);
        if (w < 0 && errno == EINTR)
            continue;
        if (w <= 0)
            return -1;
        p += w;
        n -= (size_t)w;
    }
    return 0;
}

static int close_synced(int fd)
{
    int rc = career_fault("fsync") || fsync(fd) ? -1 : 0;
    return close(fd) ? -1 : rc;
}

/* Saves can only be opened with the rights for it. */
static int open_file(const char *path, int flags, int mode)
{
    if (save_rights_begin())
    {
        errno = EPERM;
        return -1;
    }
    int fd = open(path, flags, mode), why = errno;
    save_rights_end();
    errno = why;
    return fd;
}

int lock_file(const char *path)
{
    int fd = open(path, O_RDWR | O_CREAT, 0644);
    if (fd < 0)
        return -2;
    if (!flock(fd, LOCK_EX | LOCK_NB))
        return fd;
    int busy = errno == EWOULDBLOCK;
    close(fd);
    return busy ? -1 : -2;
}

int save_unlink(const char *path)
{
    if (save_rights_begin())
        return -1;
    int rc = unlink(path);
    save_rights_end();
    return rc;
}

static int copy_file(const char *src, const char *dst, copy_progress progress)
{
    int in = open_file(src, O_RDONLY, 0);
    struct stat st;
    if (in < 0 || fstat(in, &st))
    {
        if (in >= 0)
            close(in);
        return -1;
    }
    int out = open_file(dst, O_WRONLY | O_CREAT | O_TRUNC, 0755);
    uint8_t *buf = malloc(COPY_CHUNK);
    int rc = out >= 0 && buf ? 0 : -1;
    uint64_t done = 0;
    while (!rc)
    {
        ssize_t n = read(in, buf, COPY_CHUNK);
        if (n < 0 && errno == EINTR)
            continue;
        if (n < 0)
            rc = -1;
        if (n <= 0)
            break;
        rc = write_all(out, buf, (size_t)n);
        done += (uint64_t)n;
        if (!rc && progress && progress(done, (uint64_t)st.st_size))
            rc = -1;
    }
    free(buf);
    if (out >= 0 && close_synced(out))
        rc = -1;
    close(in);
    return rc;
}

int same_file(const char *a, const char *b, copy_progress progress)
{
    int fa = open_file(a, O_RDONLY, 0), fb = open_file(b, O_RDONLY, 0);
    uint8_t *x = malloc(COPY_CHUNK), *y = malloc(COPY_CHUNK);
    int same = fa >= 0 && fb >= 0 && x && y;
    while (same)
    {
        ssize_t n = read(fa, x, COPY_CHUNK);
        ssize_t m = n > 0 ? read(fb, y, (size_t)n) : read(fb, y, 1);
        if (n < 0 || m != (n > 0 ? n : 0) || (progress && progress(1, 1)))
            same = 0;
        else if (!n)
            break;
        else if (memcmp(x, y, (size_t)n))
            same = 0;
    }
    free(x);
    free(y);
    if (fa >= 0)
        close(fa);
    if (fb >= 0)
        close(fb);
    return same;
}

uint64_t bytes_hash(uint64_t hash, const void *data, size_t n)
{
    for (const uint8_t *p = data; n--; p++)
        hash = (hash ^ *p) * 0x100000001b3ull;
    return hash;
}

int file_hash(const char *path, uint64_t *out)
{
    int fd = open_file(path, O_RDONLY, 0);
    uint8_t *buf = malloc(COPY_CHUNK);
    ssize_t n = fd >= 0 && buf ? 1 : -1;
    *out = FILE_HASH_START;
    while (n > 0)
        if ((n = read(fd, buf, COPY_CHUNK)) > 0)
            *out = bytes_hash(*out, buf, (size_t)n);
    free(buf);
    if (fd >= 0)
        close(fd);
    return n ? -1 : 0;
}

int copy_checked(const char *src, const char *dst, copy_progress progress)
{
    if (!copy_file(src, dst, progress) && same_file(src, dst, progress))
        return 0;
    save_unlink(dst);
    return -1;
}

static int read_open(int fd, uint8_t **buf, size_t *len)
{
    *buf = NULL;
    *len = 0;
    struct stat st;
    if (fd < 0 || fstat(fd, &st) || !S_ISREG(st.st_mode))
    {
        if (fd >= 0)
            close(fd);
        return -1;
    }
    size_t size = (size_t)st.st_size, got = 0;
    uint8_t *p = malloc(size + 1);
    while (p && got < size)
    {
        ssize_t n = read(fd, p + got, size - got);
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0)
            break;
        got += (size_t)n;
    }
    close(fd);
    if (!p || got != size)
    {
        free(p);
        return -1;
    }
    *buf = p;
    *len = size;
    return 0;
}

int read_file(const char *path, uint8_t **buf, size_t *len)
{
    return read_open(open(path, O_RDONLY), buf, len);
}

int read_save(const char *path, uint8_t **buf, size_t *len)
{
    int fd = open_file(path, O_RDONLY, 0), gone = fd < 0 && errno == ENOENT;
    return read_open(fd, buf, len) ? gone ? 1 : -1 : 0;
}

static int write_open(int fd, const void *buf, size_t len)
{
    if (fd < 0)
        return -1;
    int rc = write_all(fd, buf, len);
    return close_synced(fd) ? -1 : rc;
}

int write_file(const char *path, const void *buf, size_t len)
{
    return write_open(open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644), buf, len);
}

int write_save(const char *path, const void *buf, size_t len)
{
    return write_open(open_file(path, O_WRONLY | O_CREAT | O_TRUNC, 0644), buf, len);
}

/* The folder's entry reaches the drive too, not only the file. */
static void sync_folder_of(const char *path)
{
    char dir[512];
    snprintf(dir, sizeof(dir), "%s", path);
    char *slash = strrchr(dir, '/');
    if (slash)
    {
        *slash = 0;
        int fd = open_file(dir, O_RDONLY, 0);
        if (fd >= 0)
        {
            fsync(fd);
            close(fd);
        }
    }
}

int rename_synced(const char *from, const char *to)
{
    if (career_fault("rename") || rename(from, to))
        return -1;
    sync_folder_of(to);
    return 0;
}

void remove_tree(const char *path)
{
    DIR *d = opendir(path);
    struct dirent *e;
    while (d && (e = readdir(d)))
    {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, ".."))
            continue;
        char p[512];
        struct stat st;
        if ((size_t)snprintf(p, sizeof(p), "%s/%s", path, e->d_name) >= sizeof(p))
            continue;
        if (!lstat(p, &st) && S_ISDIR(st.st_mode))
            remove_tree(p);
        else if (!career_fault("unlink"))
            unlink(p);
    }
    if (d)
        closedir(d);
    if (d ? rmdir(path) : unlink(path))
        return;
}

int save_remove(const char *path, int (*ready)(void))
{
    if (save_rights_begin())
        return -1;
    int rc = ready() || career_fault("remove") ? -1 : unlink(path);
    (void)career_fault("removed");
    save_rights_end();
    if (!rc)
        sync_folder_of(path);
    return rc;
}

int replace_file(const char *image, const char *target, copy_progress progress, int (*ready)(void))
{
    char staged[512];
    struct stat st;
    const char *slash = strrchr(target, '/');
    if (!slash || stat(target, &st) ||
        (size_t)snprintf(staged, sizeof(staged), "%.*s/" STAGED_NAME, (int)(slash - target), target) >= sizeof(staged))
        return -1;
    if (copy_checked(image, staged, progress))
        return -1;
    int rc = -1;
    if (!save_rights_begin())
    {
        /* ready() under the rights: a launch that was waited for here counts.
         * The target is looked at again: never a file without its place in the
         * console's list of saves. */
        if (!stat(target, &st) && !chmod(staged, st.st_mode & 07777) && !chown(staged, st.st_uid, st.st_gid) && !ready() &&
            !career_fault("rename"))
            rc = rename(staged, target);
        (void)career_fault("replaced");
        save_rights_end();
    }
    if (rc)
        save_unlink(staged);
    else
        sync_folder_of(target);
    return rc;
}

int enough_space(const char *dir, uint64_t need, char *err, size_t errlen)
{
    struct statvfs fs;
    if (statvfs(dir, &fs))
    {
        snprintf(err, errlen, "The free space could not be checked.");
        return 0;
    }
    uint64_t avail = (uint64_t)fs.f_bavail * (fs.f_frsize ? fs.f_frsize : fs.f_bsize);
    if (career_fault("space"))
        avail = 0;
    need += SPACE_RESERVE;
    if (avail >= need)
        return 1;
    snprintf(err, errlen, "Not enough free space: %llu MB are needed, %llu MB are free.",
             (unsigned long long)((need + 0xfffff) >> 20), (unsigned long long)(avail >> 20));
    return 0;
}
