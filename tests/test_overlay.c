/* SPDX-License-Identifier: GPL-3.0-only
 * An eboot.bin of GT7 outside the game: every place it can be in, a clean one, a changed one, a file that changes, the
 * firmware it counts for, and a drive that does not answer. */
#include "made_program.h"
#include "engine.h"
#include "overlay.h"
#include <fcntl.h>
#include <ps5/kernel.h>
#include <pthread.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define ID "PPSA01317"
#define ROOT "build/overlay-test"
#define CHANGED(where) "changed, " where ", 1 of 4 blocks, first 0x30000"

static uint32_t firmware = 0x13000000;
uint32_t kernel_get_fw_version(void) { return firmware; }
static int firmware_known = 1;
int gt7_firmware_known(void) { return firmware_known; }

static struct statfs mounts[4];
static int mounted;
int getfsstat(struct statfs *list, long size, int flags)
{
    assert(flags == MNT_NOWAIT && mounted <= 4);
    if (mounted < 0)
        return -1;
    if (list)
    {
        assert((size_t)size >= (size_t)mounted * sizeof(*list));
        memcpy(list, mounts, (size_t)mounted * sizeof(*list));
    }
    return mounted;
}
static void mount_is(int i, const char *type, const char *from, const char *on)
{
    snprintf(mounts[i].f_fstypename, sizeof(mounts[i].f_fstypename), "%s", type);
    snprintf(mounts[i].f_mntfromname, sizeof(mounts[i].f_mntfromname), "%s", from);
    snprintf(mounts[i].f_mntonname, sizeof(mounts[i].f_mntonname), "%s", on);
}
static void run(const char *command) { assert(!system(command)); }
static void put(const char *path, const char *text)
{
    char command[600];
    snprintf(command, sizeof(command), "mkdir -p \"$(dirname '" ROOT "%s')\"", path);
    run(command);
    snprintf(command, sizeof(command), ROOT "%s", path);
    unlink(command); /* a new file: written over within one tick of the clock it would look like the old one */
    FILE *f = fopen(command, "wb");
    assert(f && fputs(text, f) >= 0 && !fclose(f));
}
/* An eboot.bin that is changed at one place, or the clean one. */
static void put_changed(const char *path)
{
    put(path, "");
    char full[600];
    snprintf(full, sizeof(full), ROOT "%s", path);
    made_program(full, MADE_FAKE, 0x30005, 0);
}
static void put_clean(const char *path, uint32_t magic)
{
    put(path, "");
    char full[600];
    snprintf(full, sizeof(full), ROOT "%s", path);
    made_program(full, magic, -1, 0);
}
static void fresh(void)
{
    run("rm -rf " ROOT " && mkdir -p " ROOT);
    mounted = 0;
    assert(!overlay_look(ID, OVERLAY_PAGE) && !overlay_known(ID));
}
static const char *report(void)
{
    static char text[64];
    overlay_report(text, sizeof(text));
    return text;
}

static double now(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)t.tv_sec + (double)t.tv_nsec / 1e9;
}
static int is(const char *reason, const char *expected) { return reason && !strcmp(reason, expected); }
/* Below 13.00, and when nobody knows, any eboot.bin counts. */
static void test_firmware(void)
{
    static const struct
    {
        uint32_t version;
        int known, below;
    } all[] = {{0x05000000, 1, 1}, {0x09600000, 1, 1}, {0x10200000, 1, 1}, {0x11600000, 1, 1}, {0x12000000, 1, 1}, {0x12700038, 1, 1}, {0, 1, 1}, {0x13500000, 0, 1},
               {0x13000000, 1, 0}, {0x13200000, 1, 0}, {0x13600040, 1, 0}, {0x14100000, 1, 0}, {0x14230000, 1, 0}};
    static const char file[] = "/data/homebrew/backports/" ID "/eboot.bin", other[] = "/mnt/ext1/backports/" ID "/eboot.bin";
    for (unsigned i = 0; i < sizeof(all) / sizeof(all[0]); i++)
        for (int everywhere = 0; everywhere < 2; everywhere++)
        {
            firmware = all[i].version;
            firmware_known = all[i].known;
            fresh();
            put("/data/homebrew/backports/" ID "/fakelib/libSceAgc.sprx", "");
            assert(!overlay_look(ID, everywhere));
            put_clean(file, MADE_FAKE);
            const char *reason = overlay_look(ID, everywhere);
            assert(all[i].below ? is(reason, OVERLAY_ANY("internal drive")) && is(overlay_known(ID), reason) : !reason && !overlay_known(ID));
            assert(!strcmp(report(), "clean, internal drive")); /* what it is, on any firmware */
            /* The one of an original copy is in nobody's way where a clean one is not. */
            const char *clean_says = overlay_look(ID, OVERLAY_PAGE);
            made_other = 10;
            put_clean(file, MADE_FAKE);
            assert(overlay_look(ID, OVERLAY_PAGE) == clean_says && !strcmp(report(), "original copy, internal drive"));
            made_other = 0;
            put_clean(file, MADE_FAKE);
            assert(overlay_look(ID, OVERLAY_PAGE) == clean_says && !strcmp(report(), "clean, internal drive"));
            put_changed(file);
            assert(is(overlay_look(ID, everywhere), all[i].below ? OVERLAY_ANY("internal drive") : OVERLAY_CHANGED("internal drive")));
            /* With two of them the message is about the one that is in the way. */
            put_clean(file, MADE_FAKE);
            put_changed(other);
            assert(is(overlay_look(ID, everywhere), all[i].below ? OVERLAY_ANY("internal drive") : OVERLAY_CHANGED("second drive")));
            run("rm " ROOT "/data/homebrew/backports/" ID "/eboot.bin");
            assert(is(overlay_look(ID, everywhere), all[i].below ? OVERLAY_ANY("second drive") : OVERLAY_CHANGED("second drive")));
            run("rm " ROOT "/mnt/ext1/backports/" ID "/eboot.bin");
            assert(!overlay_known(ID) && !strcmp(report(), "none"));
        }
    firmware = 0x13000000;
    firmware_known = 1;
}
/* Put on a USB drive or extended storage that was there at the payload's start: below 13.00 the next start of GT7 finds it, wherever it was
 * started from. From 13.00 on the page does, a start does not wait for a drive that may be asleep. */
static void test_usb(void)
{
    static const uint32_t versions[] = {0x09600000, 0x10200000, 0x11600000, 0x12700000, 0x13000000};
    static const char *const files[] = {"/mnt/usb0/homebrew/backports/" ID "/eboot.bin", "/mnt/ext0/homebrew/backports/" ID "/eboot.bin"};
    for (unsigned i = 0; i < sizeof(versions) / sizeof(versions[0]); i++)
        for (int way = 0; way < 4; way++)
        {
            int changed = way & 1, drive = way >> 1;
            int below = versions[i] < 0x13000000;
            const char *file = files[drive], *any = drive ? OVERLAY_ANY("second drive") : OVERLAY_ANY("USB drive"), *other = drive ? OVERLAY_CHANGED("second drive") : OVERLAY_CHANGED("USB drive");
            firmware = versions[i];
            fresh();
            mount_is(0, "exfatfs", "/dev/da0", drive ? "/mnt/ext0" : "/mnt/usb0");
            mounted = 1;
            assert(!overlay_look(ID, OVERLAY_PAGE) && !overlay_look(ID, OVERLAY_LAUNCH));
            changed ? put_changed(file) : put_clean(file, MADE_FAKE);
            const char *found = overlay_look(ID, OVERLAY_LAUNCH);
            assert(below ? is(found, any) : !found);
            found = overlay_look(ID, OVERLAY_PAGE);
            assert(below ? is(found, any) : changed ? is(found, other) : !found);
        }
    firmware = 0x13000000;
}
/* A file whose opening does not come back: a pipe without a writer. */
static void hang(const char *path)
{
    put(path, "");
    char full[600];
    snprintf(full, sizeof(full), ROOT "%s", path);
    assert(!unlink(full) && !mkfifo(full, 0600));
}
static void let_go(const char *path)
{
    char full[600];
    snprintf(full, sizeof(full), ROOT "%s", path);
    int fd = open(full, O_WRONLY);
    assert(fd >= 0 && !close(fd));
}
static void test_hang(void)
{
    static const char file[] = "/mnt/ext1/backports/" ID "/eboot.bin";
    for (int who = OVERLAY_LAUNCH; who <= OVERLAY_START; who++)
    {
        double limit = who == OVERLAY_LAUNCH ? 5 : who, before; /* LAUNCH_WAIT, and PAGE_WAIT and START_WAIT of this test */
        fresh();
        hang(file);
        for (int again = 0; again < 2; again++) /* also while the first look still hangs */
        {
            before = now();
            assert(is(overlay_look(ID, who), OVERLAY_SLOW));
            assert(now() - before >= limit * 0.9 && now() - before < limit * 1.4);
        }
        before = now();
        assert(is(overlay_known(ID), OVERLAY_SLOW) && !strcmp(report(), "not known, a drive does not answer"));
        assert(now() - before < 0.1); /* the page does not wait */
        /* It answers after all: then that counts. The look that was asked for meanwhile finds the clean one. */
        char full[600];
        snprintf(full, sizeof(full), ROOT "%s", file);
        int fd = open(full, O_WRONLY); /* the reader has it open now */
        assert(fd >= 0);
        put_clean("/new", MADE_FAKE);
        assert(!rename(ROOT "/new", full) && !close(fd));
        for (before = now(); overlay_known(ID);)
            assert(now() - before < 2);
        assert(!strcmp(report(), "clean, second drive") && !overlay_look(ID, who));
    }
    /* The page asks while the drive with the file found last hangs: it hears the last answer, and waits for it once. */
    fresh();
    put_changed(file);
    const char *reason = overlay_look(ID, OVERLAY_LAUNCH);
    assert(is(reason, OVERLAY_CHANGED("second drive")));
    hang(file);
    double before = now();
    assert(is(overlay_known(ID), reason) && now() - before < 1.5);
    before = now();
    assert(is(overlay_known(ID), reason) && now() - before < 0.1);
    let_go(file);
    for (before = now(); strcmp(report(), "another program, second drive");)
        assert(now() - before < 2);
    fresh();
}

/* A file that was read before: a look asks the drive for it once, before it takes the lock. A second question could hang
 * with everybody waiting. */
static int asked_for;
static const char *volatile asleep; /* the drive that does not answer now */
int __real_stat(const char *path, struct stat *info);
int __wrap_stat(const char *path, struct stat *info);
int __wrap_stat(const char *path, struct stat *info)
{
    asked_for += strstr(path, "/data/homebrew/backports/" ID "/eboot.bin") != NULL;
    for (const char *drive; (drive = asleep) && strstr(path, drive);)
        usleep(1000);
    return __real_stat(path, info);
}
/* No eboot.bin anywhere, and a drive that was looked at before does not answer: from 13.00 on a start of GT7 does not even ask it. */
static void test_asleep(void)
{
    static const char *const drives[] = {"/mnt/ext0", "/mnt/usb0"};
    for (int i = 0; i < 4; i++)
    {
        int below = i > 1;
        firmware = below ? 0x12700000 : 0x13000000;
        fresh();
        mount_is(0, "exfatfs", "/dev/da0", drives[i % 2]);
        mounted = 1;
        run("mkdir -p " ROOT "/data/homebrew " ROOT "/mnt/ext0/homebrew " ROOT "/mnt/usb0/homebrew");
        assert(!overlay_look(ID, OVERLAY_START));
        asleep = drives[i % 2];
        double before = now();
        const char *found = overlay_look(ID, OVERLAY_LAUNCH);
        assert(below ? is(found, OVERLAY_SLOW) : !found && now() - before < 1);
        asleep = NULL;
        for (before = now(); overlay_known(ID);)
            assert(now() - before < 2);
        assert(!overlay_look(ID, OVERLAY_LAUNCH));
    }
    firmware = 0x13000000;
}
static void test_once(void)
{
    fresh();
    put_changed("/data/homebrew/backports/" ID "/eboot.bin");
    for (int i = 0; i < 3; i++)
    {
        asked_for = 0;
        assert(overlay_look(ID, OVERLAY_LAUNCH) && asked_for == 1);
    }
    fresh();
}
int main(void)
{
    made_checksums();
    assert(!strcmp(report(), "not looked for yet"));
    fresh();
    assert(!strcmp(report(), "none"));

    /* The program itself, however it is packed. */
    static const char file[] = ROOT "/eboot.bin";
    ProgramResult r;
    static const uint32_t kinds[] = {MADE_PLAIN, MADE_RETAIL, MADE_FAKE};
    for (unsigned i = 0; i < 3; i++)
    {
        made_program(file, kinds[i], -1, 0);
        assert(!program_compare(file, &r) && r.blocks == 4 && !r.differ);
        made_program(file, kinds[i], 0x20000 + 76, 0);
        assert(!program_compare(file, &r) && r.differ == 1 && r.first == 0x20000);
        made_program(file, kinds[i], 0x30000, 0);
        assert(!program_compare(file, &r) && r.differ == 1 && r.first == 0x30000);
    }
    /* An original copy: exactly its blocks. */
    for (made_other = 0; made_other < 16; made_other++)
    {
        made_program(file, MADE_FAKE, -1, 0);
        assert(!program_compare(file, &r) && r.differ == (unsigned)__builtin_popcount(made_other) && r.original == (made_other == 10));
    }
    made_other = 0;
    made_program(file, MADE_FAKE, -1, 2); /* encrypted */
    assert(program_compare(file, &r) && !r.original);
    made_program(file, MADE_FAKE, -1, 8); /* compressed */
    assert(program_compare(file, &r));
    made_program(file, MADE_FAKE, -1, 0);
    run("truncate -s -1 " ROOT "/eboot.bin");
    assert(program_compare(file, &r));
    run("truncate -s 5000 " ROOT "/eboot.bin");
    assert(program_compare(file, &r) && program_compare(ROOT "/none", &r));
    /* Offsets that lead out of the head. */
    for (unsigned at = 0x18; at < 0x118; at++)
    {
        made_program(file, MADE_FAKE, -1, 0);
        FILE *f = fopen(file, "r+b");
        assert(f && !fseek(f, at, SEEK_SET) && fwrite("\xff\xff\xff\xff\xff\xff\xff\xff", 8, 1, f) == 1 && !fclose(f));
        (void)program_compare(file, &r);
    }

    /* What a folder may hold: everything but a changed eboot.bin. */
    static const char folder[] = "/data/homebrew/backports/" ID "/eboot.bin";
    put("/data/homebrew/backports/" ID "/fakelib/libSceAgc.sprx", "");
    put("/data/homebrew/backports/" ID "/fakelib/eboot.bin", "");
    put("/data/homebrew/backports/" ID "/sce_module/libc.prx", "");
    put("/data/homebrew/backports/" ID "/ampr_emu.index", "");
    put_changed("/data/homebrew/backports/PPSA01316/eboot.bin"); /* the other copy's */
    put_changed("/data/homebrew/" ID "-app0/eboot.bin");         /* the game itself */
    put_changed("/data/homebrew/backports/" ID "_off/eboot.bin"); /* put aside: ShadowMountPlus wants the exact name */
    assert(!overlay_look(ID, OVERLAY_PAGE) && !strcmp(report(), "none"));
    assert(overlay_look("PPSA01316", OVERLAY_PAGE) && !overlay_look(ID, OVERLAY_PAGE));
    put_clean(folder, MADE_FAKE);
    assert(!overlay_look(ID, OVERLAY_LAUNCH) && !overlay_look(ID, OVERLAY_PAGE) && !overlay_known(ID) && !strcmp(report(), "clean, internal drive"));
    put_clean(folder, MADE_RETAIL);
    assert(!overlay_look(ID, OVERLAY_LAUNCH) && !strcmp(report(), "clean, internal drive"));
    /* Another one in its place is noticed, and that it is gone, too. */
    put_changed(folder);
    assert(overlay_look(ID, OVERLAY_LAUNCH) && overlay_known(ID) && overlay_look(ID, OVERLAY_PAGE) && !strcmp(report(), "changed, internal drive, 1 of 4 blocks, first 0x30000"));
    put_clean(folder, MADE_FAKE);
    assert(!overlay_known(ID) && !strcmp(report(), "clean, internal drive"));
    put(folder, "old");
    assert(overlay_look(ID, OVERLAY_LAUNCH) && !strcmp(report(), "another program, internal drive"));
    run("rm " ROOT "/data/homebrew/backports/" ID "/eboot.bin");
    assert(!overlay_known(ID) && !strcmp(report(), "none"));
    /* A clean one does not hide a changed one. */
    put_clean(folder, MADE_FAKE);
    put_changed("/mnt/ext1/backports/" ID "/eboot.bin");
    assert(overlay_look(ID, OVERLAY_LAUNCH));
    run("rm -r " ROOT "/mnt " ROOT "/data/homebrew/backports/" ID);
    assert(!overlay_look(ID, OVERLAY_LAUNCH));
    /* Kraken Mount takes the name with something behind it, too. */
    put("/data/krakenmount/config.toml", "");
    assert(overlay_look(ID, OVERLAY_LAUNCH));
    fresh();

    /* Every folder the two search by themselves. */
    char path[600];
    static const char *const drives[] = {"/data", "/mnt/ext0", "/mnt/ext1", "/mnt/usb0", "/mnt/usb7"}, *const folders[] = {"/homebrew", "/etaHEN/games", ""};
    for (unsigned i = 1; i < 15; i++)
    {
        if (i == 2)
            continue; /* not /data itself */
        int usb = i / 3 > 2, left_out = usb || i / 3 == 1;
        snprintf(path, sizeof(path), "%s%s/backports/" ID "/eboot.bin", drives[i / 3], folders[i % 3]);
        if (left_out)
        {
            snprintf(mounts[0].f_mntonname, sizeof(mounts[0].f_mntonname), "%s", drives[i / 3]);
            mounted = 1;
            assert(!overlay_look(ID, OVERLAY_PAGE)); /* seen, and empty */
        }
        put_changed(path);
        assert((overlay_look(ID, OVERLAY_LAUNCH) == NULL) == left_out); /* no start waits for a drive that may be asleep */
        assert(overlay_look(ID, OVERLAY_PAGE) && overlay_look(ID, OVERLAY_LAUNCH) && overlay_known(ID)); /* what was found counts */
        assert(!strcmp(report(), usb ? CHANGED("USB drive") : i < 3 ? CHANGED("internal drive") : CHANGED("second drive")));
        fresh();
    }
    /* A drive that was plugged in later is looked at once, also after another one was found. */
    put_changed("/mnt/usb3/homebrew/backports/" ID "/eboot.bin");
    mount_is(0, "exfatfs", "/dev/da0", "/mnt/usb3");
    assert(!overlay_look(ID, OVERLAY_LAUNCH));
    mounted = 1;
    put_changed("/data/homebrew/backports/" ID "/eboot.bin");
    assert(overlay_look(ID, OVERLAY_LAUNCH) && !strcmp(report(), CHANGED("internal drive")));
    run("rm -r " ROOT "/data");
    assert(overlay_look(ID, OVERLAY_LAUNCH) && !strcmp(report(), CHANGED("USB drive")));
    run("rm -r " ROOT "/mnt");
    assert(!overlay_look(ID, OVERLAY_LAUNCH));
    fresh();

    /* The player's own folders, in the three ways to write them. */
    static const char *const configs[][2] = {
        {"/data/shadowmount/config.ini", "debug=1\n# scanpath=/data/no\n  scanpath=/data/games two/\r\nscanpath=/x\n"},
        {"/data/shadowmount/config.ini", "[config]\nversion = 2\n[scan]\n# path = /data/no\npath = /x ; other\npath = \"/data/games two\"\n[smb:NAS]\npath = smb://192.168.1.10/data/no\n"},
        {"/data/krakenmount/config.toml", "scan_depth = 2\nscanpath = [\"/x\", '/y', \"/data/games two\"]\n"}};
    for (unsigned i = 0; i < 3; i++)
    {
        put(configs[i][0], configs[i][1]);
        put_changed("/data/no/backports/" ID "/eboot.bin");
        put("/data/games two/backports/" ID "/fakelib/a.prx", "");
        assert(!overlay_look(ID, OVERLAY_PAGE));
        put_changed("/data/games two/backports/" ID "/eboot.bin");
        assert(overlay_look(ID, OVERLAY_LAUNCH) && !strcmp(report(), CHANGED("own folder")));
        fresh();
    }

    /* What lies over the game already, from wherever. */
    put_changed("/data/deep/down/backports/" ID "/eboot.bin");
    mounted = 2;
    mount_is(0, "nullfs", "/data/deep/down/backports/" ID, "/system_ex/app/" ID); /* a game folder */
    mount_is(1, "unionfs", "<above>:/data/deep/down/backports/" ID, "/system_ex/app/PPSA01316");
    assert(!overlay_look(ID, OVERLAY_PAGE));
    mount_is(1, "unionfs", "/data/deep/down/backports/" ID, "/mnt/sandbox/" ID "_000/common/lib");
    assert(!overlay_look(ID, OVERLAY_PAGE));
    mount_is(1, "unionfs", "<above>:/data/deep/down/backports/" ID, "/system_ex/app/" ID);
    assert(overlay_look(ID, OVERLAY_LAUNCH) && !strcmp(report(), CHANGED("over the game")));
    mount_is(1, "unionfs", "/data/deep/down/backports/" ID, "/mnt/sandbox/" ID "_000/app0");
    assert(overlay_look(ID, OVERLAY_LAUNCH));
    run("rm " ROOT "/data/deep/down/backports/" ID "/eboot.bin");
    assert(!overlay_known(ID));
    /* No mount list: the folders still count. */
    fresh();
    mounted = -1;
    put_changed("/data/homebrew/backports/" ID "/eboot.bin");
    assert(overlay_look(ID, OVERLAY_LAUNCH));
    test_firmware();
    test_usb();
    test_asleep();
    test_once();
    test_hang();
    run("rm -rf " ROOT);
    puts("overlay: ok");
    return 0;
}
