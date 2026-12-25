/* SPDX-License-Identifier: GPL-3.0-only
 *
 * main.c as the payload has it, with a launch engine that only counts: the copy
 * of GT7 is chosen at the start, and an eboot.bin in a backports folder keeps the
 * launch hook out and GT7 closed, at the payload's start and on the page. */
#include <stdarg.h>
#include <sys/syscall.h>
#define SYS_thr_set_name SYS_getpid /* only main uses it */
#include <sys/socket.h>
/* No other patch engine: on this machine the test of the real one may run beside this one, on the same port. */
static int no_engine(void) { return -1; }
#define connect(socket, address, size) ((void)(address), no_engine())
#define main payload_main
#include "../src/main.c"
#undef main
#undef connect
#include "made_program.h"
#include <sys/mount.h>
#include <sys/stat.h>
#include <time.h>

#define SYSTEM "build/main-test"
static const char eboot[] = SYSTEM "/data/homebrew/backports/PPSA01316/eboot.bin";
static uint32_t firmware;
static int hook_in, engine_starts, game_launches, mounter = 1, game_closes;
static const char *more_payloads[4];
static const char *last_stage = "";
static char notified[512];

uint32_t kernel_get_fw_version(void) { return firmware; }
int gt7_firmware_known(void) { return 1; }
int gt7_engine_start(void)
{
    engine_starts++;
    hook_in = 1;
    return ENGINE_STARTED;
}
int gt7_engine_stop(void) { return hook_in = 0; }
int gt7_engine_active(void) { return hook_in; }
int gt7_engine_ready(void) { return hook_in; }
void gt7_engine_hook(EngineHook *out) { *out = (EngineHook){.state = hook_in ? "in" : "out", .problem = "", .matches = -1}; }
static pid_t game;
int gt7_launch_game(void)
{
    game_launches++;
    game = 77;
    return 0;
}
int sysctl(const int *name, unsigned count, void *out, size_t *size, const void *in, size_t in_size)
{
    (void)name, (void)count, (void)in, (void)in_size;
    struct kinfo_proc all[7] = {{sizeof(all[0]), game ? game : 1, "eboot.bin", ""}, {sizeof(all[0]), 9, "", ""}, {sizeof(all[0]), getpid(), "gt7-ee.elf", ""}};
    strcpy(all[1].ki_comm, mounter ? "shadowmountplus.elf" : "x");
    for (int i = 0; i < 4; i++)
    {
        all[3 + i].ki_structsize = sizeof(all[0]);
        all[3 + i].ki_pid = 20 + i;
        snprintf(all[3 + i].ki_comm, sizeof(all[0].ki_comm), "%s", more_payloads[i] ? more_payloads[i] : "SceShellCore");
    }
    if (out)
        memcpy(out, all, sizeof(all));
    *size = sizeof(all);
    return 0;
}
int sceKernelGetAppInfo(pid_t pid, AppInfo *info)
{
    memset(info, 0, sizeof(*info));
    strcpy(info->title_id, pid == game ? title_id() : "NPXS40000");
    return 0;
}
int getfsstat(struct statfs *list, long size, int flags)
{
    (void)list, (void)size, (void)flags;
    return 0;
}
void notify(const char *format, ...)
{
    va_list a;
    va_start(a, format);
    vsnprintf(notified, sizeof(notified), format, a);
    va_end(a);
}
static int online_copied = 1;
int career_online_copied(char *why, size_t size)
{
    snprintf(why, size, "%s", online_copied < 0 ? "No space." : "");
    return online_copied;
}
int takeover_run(const char *old, const char *new_root, char *notice, size_t size)
{
    (void)old, (void)new_root, (void)size;
    *notice = 0;
    return 0;
}
void mods_start(const char *path) { (void)path; }
void career_start_begin(const char *path) { (void)path; }
void gt7_engine_launch_status(int running, unsigned *requests, int *pid, const char **stage, char failure[PATCH_FAILURE_SIZE])
{
    (void)running;
    if (requests)
        *requests = 0;
    if (pid)
        *pid = 0;
    *stage = last_stage, *failure = 0;
}
static int (*tell_cleaner)(unsigned);
void gt7_engine_before_close(int (*call)(unsigned)) { tell_cleaner = call; }
int gt7_engine_launch_fits(int running) { return running && !strcmp(last_stage, "saved patches applied"); }
int gt7_close_game(int pid)
{
    assert(pid == game);
    game_closes++;
    game = 0;
    return 0;
}
int career_start(int (*running)(void)) { return running == running_gt7 ? 0 : -1; }
int gt7_icon_on_request(void) { return 0; }
int career_fault(const char *operation) { return (void)operation, 0; }
int save_rights_begin(void) { return 0; }
void save_rights_end(void) {}
/* The rest of the payload: a call of it ends this test. */
#define NOT_HERE(name) __asm__(".globl " #name "\n" #name ": ud2");
NOT_HERE(career_download_path) NOT_HERE(career_job) NOT_HERE(career_post_action) NOT_HERE(career_start_ask_again)
NOT_HERE(career_start_json) NOT_HERE(career_start_new) NOT_HERE(career_start_report) NOT_HERE(career_state) NOT_HERE(career_stop)
NOT_HERE(career_upload_done) NOT_HERE(career_upload_path) NOT_HERE(gt7_engine_launch_check) NOT_HERE(gt7_engine_rescue) NOT_HERE(gt7_foreground_user)
NOT_HERE(gt7_free_camera_read) NOT_HERE(gt7_free_camera_set) NOT_HERE(gt7_hud_read) NOT_HERE(gt7_hud_set) NOT_HERE(gt7_install_icon)
NOT_HERE(gt7_live_configure) NOT_HERE(gt7_live_menu_acknowledge) NOT_HERE(gt7_live_menu_active) NOT_HERE(gt7_live_menu_sync) NOT_HERE(gt7_remove_icon)
NOT_HERE(mods_report) NOT_HERE(mods_save) NOT_HERE(mods_status_json) NOT_HERE(report_write) NOT_HERE(startup_run)

static void run(const char *command) { assert(!system(command)); }
static double now(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)t.tv_sec + (double)t.tv_nsec / 1e9;
}
/* A press on the page. The answer is one line of text or the status. */
static int post(const char *path, char answer[8192])
{
    int pair[2], code = 0;
    char request[300];
    assert(!socketpair(AF_UNIX, SOCK_STREAM, 0, pair));
    int n = snprintf(request, sizeof(request), "POST %s HTTP/1.1\r\nHost: 127.0.0.1:7210\r\nX-GT7-Token: %s\r\nContent-Length: 0\r\n\r\n", path, token);
    assert(write(pair[0], request, (size_t)n) == n && !shutdown(pair[0], SHUT_WR));
    serve(pair[1]);
    close(pair[1]);
    size_t used = 0;
    for (ssize_t r; (r = read(pair[0], answer + used, 8191 - used)) > 0;)
        used += (size_t)r;
    answer[used] = 0;
    close(pair[0]);
    assert(sscanf(answer, "HTTP/1.1 %d", &code) == 1);
    return code;
}

/* The button that cleans the game files, with the real cleaner behind it. */
static int cleaner_ends(const char *word, const char *text)
{
    char body[2048];
    while (cleaner_works())
        usleep(1000);
    return cleaner_json(body, sizeof(body)) > 0 && !strncmp(body + 10, word, strlen(word)) && strstr(body, text);
}
static void test_cleaner_button(void)
{
    static char answer[8192];
    run("rm -rf " SYSTEM " && mkdir -p " SYSTEM "/user/app/PPSA01317 " SYSTEM "/data/homebrew " DATA_DIR);
    hook_in = 1;
    game = game_launches = game_closes = 0;
    start_saves();
    assert(tell_cleaner == cleaner_before_close);
    /* Not for PPSA01316, which the payload works with here, */
    firmware = 0x13000000;
    assert(!strcmp(title_id(), "PPSA01316") && post("/api/cleaner/start", answer) == 409 && strstr(answer, "PPSA01316"));
    title_choose(DATA_DIR);
    assert(!strcmp(title_id(), "PPSA01317"));
    /* not below 13.00, not without ShadowMountPlus, not while GT7 runs. */
    firmware = 0x12700000;
    assert(post("/api/cleaner/start", answer) == 409 && strstr(answer, "Below firmware 13.00"));
    firmware = 0x14000000;
    assert(post("/api/cleaner/start", answer) == 409 && strstr(answer, "On firmware 14 nobody has tried this yet. Clean the files on a PC"));
    firmware = 0x13000000;
    mounter = 0;
    assert(post("/api/cleaner/start", answer) == 409 && strstr(answer, "ShadowMountPlus is not running"));
    mounter = 1;
    game = 5;
    assert(post("/api/cleaner/start", answer) == 409 && strstr(answer, "Close GT7 first"));
    game = 0;
    /* GT7 is not started for it without a copy of the online save, without the hook that closes it, and with a changed
     * program in a backports folder, which would not be closed. */
    online_copied = -1;
    assert(post("/api/cleaner/start", answer) == 200 && cleaner_ends("failed", "no copy of it yet. No space. Nothing was changed."));
    online_copied = 0;
    assert(post("/api/cleaner/start", answer) == 200 && cleaner_ends("failed", "is being copied first"));
    online_copied = 1;
    hook_in = 0;
    assert(post("/api/cleaner/start", answer) == 200 && cleaner_ends("failed", "patch engine"));
    hook_in = 1;
    run("mkdir -p " SYSTEM "/data/homebrew/backports/PPSA01317");
    made_program(SYSTEM "/data/homebrew/backports/PPSA01317/eboot.bin", MADE_FAKE, 0x30005, 0);
    assert(post("/api/cleaner/start", answer) == 200 && cleaner_ends("failed", "has an eboot.bin that GT7 EE does not know"));
    run("rm -rf " SYSTEM "/data/homebrew/backports");
    assert(!game_launches);
    /* The page starts a refused copy only with that copy of the save, too. */
    last_stage = STAGE_CHANGED;
    online_copied = 0;
    assert(post("/api/game/start", answer) == 409 && strstr(answer, "is being copied first") && !game_launches);
    online_copied = 1;
    /* Nobody reports the start: GT7 is closed again. Meanwhile nobody else starts it. */
    assert(post("/api/cleaner/start", answer) == 200 && post("/api/game/start", answer) == 409 && cleaner_works());
    assert(cleaner_ends("failed", "was closed again") && game_launches == 1 && game_closes == 1 && !game);
    /* It fits: it stays open. */
    last_stage = "saved patches applied";
    assert(post("/api/cleaner/start", answer) == 200 && cleaner_ends("clean", "") && game_launches == 2 && game_closes == 1 && game);
    cleaner_end();
}
/* Who else is loaded: two names, everything else is only counted. */
static int payloads_are(const char *a, const char *b, const char *c, const char *d, const char *expected)
{
    char out[64];
    more_payloads[0] = a, more_payloads[1] = b, more_payloads[2] = c, more_payloads[3] = d;
    payloads_report(out, sizeof(out));
    return !strcmp(out, expected);
}
static void test_payloads(void)
{
    assert(payloads_are(NULL, NULL, NULL, NULL, "none; other payloads: 1"));
    assert(payloads_are("gt7patcher.elf", NULL, "gt7-server-0.2.2.elf", "payload.elf", "GT7Patcher, gt7-server; other payloads: 2"));
    assert(payloads_are("private_name_v1.elf", "private_name_v1.0.elf", "private_name", "a.bin", "none; other payloads: 3"));
    assert(payloads_are("GT7Patcher.elf", "gt7patcher-mods.elf", NULL, NULL, "GT7Patcher; other payloads: 1"));
    /* Programs of the PS5 itself are none. */
    assert(payloads_are("fs_cleaner.elf", "SceSysAvControl.elf", "orbis_audiod.elf", "payload.elf", "none; other payloads: 2"));
    assert(payloads_are("AgcCompositor.elf", "SceSysCore.elf", "mini-syscore.elf", NULL, "none; other payloads: 1"));
    more_payloads[0] = more_payloads[1] = more_payloads[2] = NULL;
}
int main(void)
{
    static const struct
    {
        uint32_t version;
        int in;
    } firmwares[] = {{0x09600000, 0}, {0x10200000, 0}, {0x11600000, 0}, {0x12700000, 0}, {0x13000000, 1}, {0x13600000, 1}, {0x14100000, 1}};
    static char answer[8192];
    made_checksums();
    run("rm -rf " SYSTEM " && mkdir -p " SYSTEM "/user/app/PPSA01316 " SYSTEM "/data/homebrew/backports/PPSA01316");
    /* The only copy on this PS5 is the one the payload works with. */
    assert(!initialize() && !strcmp(title_id(), "PPSA01316"));

    for (unsigned i = 0; i < 2 * sizeof(firmwares) / sizeof(firmwares[0]); i++)
    {
        /* From 13.00 on the hook goes in with an unknown file, too: it looks if GT7 has to be closed. */
        int clean = i % 2, hook = firmwares[i / 2].in, in = clean && hook;
        const char *why = firmwares[i / 2].in ? OVERLAY_CHANGED("internal drive") : OVERLAY_ANY("internal drive");
        firmware = firmwares[i / 2].version;
        unlink(eboot); /* a new file: written over within one tick of the clock it would look like the old one */
        made_program(eboot, MADE_FAKE, clean ? -1 : 0x30005, 0);
        hook_in = engine_starts = game_launches = game = 0;
        *notified = 0;
        /* As the payload's start does it. */
        assert(start_engine() == (hook ? 0 : -1) && engine_starts == hook && hook_in == hook);
        if (hook)
        {
            assert(!*notified);
            tell_ready(1, "");
            assert(in ? strstr(notified, "You can launch GT7 now") && strstr(message, "You can launch GT7 now") : !strstr(notified, "You can launch"));
        }
        assert(in || (strstr(notified, "without patches") && strstr(notified, why) && !strncmp(message, why, strlen(why))));
        /* On the page: the engine alone, */
        hook_in = engine_starts = 0;
        assert(post("/api/start", answer) == (hook ? 200 : 409) && engine_starts == hook && (hook || strstr(answer, why)));
        /* and GT7, also with the hook in from before the file was there. */
        hook_in = 1;
        engine_starts = 0;
        assert(post("/api/game/start", answer) == (in ? 200 : 409) && game_launches == in && engine_starts == in && (in || strstr(answer, why)));
    }
    /* Moved away: all goes on without a restart. */
    assert(!unlink(eboot));
    firmware = 0x10200000;
    hook_in = engine_starts = game_launches = game = 0;
    assert(post("/api/start", answer) == 200 && post("/api/game/start", answer) == 200 && engine_starts == 2 && game_launches == 1);
    /* A drive that hangs: the page hears it before it gives up, the payload's own start waits longer. */
    assert(!mkfifo(eboot, 0600));
    hook_in = engine_starts = game_launches = game = 0;
    double began = now();
    assert(post("/api/start", answer) == 409 && strstr(answer, "took too long") && now() - began < 1);
    began = now();
    assert(post("/api/game/start", answer) == 409 && strstr(answer, "took too long") && now() - began < 1);
    began = now();
    assert(start_engine() == -1 && strstr(notified, "took too long") && now() - began > 1.4);
    assert(!engine_starts && !game_launches);
    /* From 13.00 on the hook goes in all the same, GT7 is still not started from the page. */
    firmware = 0x13000000;
    assert(!start_engine() && engine_starts == 1 && hook_in);
    *notified = 0;
    tell_ready(-1, "No space.");
    assert(strstr(notified, "your online save is not copied yet. No space.") && !strstr(notified, "is ready"));
    assert(!strcmp(message, "The online save is not copied yet. No space."));
    tell_ready(1, "");
    assert(strstr(notified, "without patches") && strstr(notified, "took too long"));
    assert(post("/api/game/start", answer) == 409 && strstr(answer, "took too long") && !game_launches);
    test_payloads();
    test_cleaner_button();
    run("rm -rf " SYSTEM);
    puts("main: ok");
    return 0;
}
