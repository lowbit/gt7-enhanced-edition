/* SPDX-License-Identifier: GPL-3.0-only
 *
 * The real launch engine, career watch and rights code against the stand-in of
 * tests/fake_sdk.c: launches are patched while every other thread of the
 * payload works. Fails when two threads are in the SDK's kernel access at once,
 * when rights are left behind, when another lock is taken or somebody waits
 * under the lock, and when a launch differs from an undisturbed one.
 */
#include <netinet/in.h>
#define sin_len sin_port /* the console's field; the port is set after it */
/* A free port instead of the payload's, so that two copies of this test can run side by side. */
static in_port_t own_port;
#undef htons
#define htons(port) own_port
#include "../src/engine.c"
#undef sin_len
#include "fake_sdk.h"
#include "../src/event_hook.h"
#include "../src/mods.h"
#include "made_program.h"
#include <sys/mount.h>
#include <sys/stat.h>
#include <stdarg.h>

#define CHECK(c)                                                        \
    do                                                                  \
    {                                                                   \
        if (!(c))                                                       \
        {                                                               \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); \
            exit(1);                                                    \
        }                                                               \
    } while (0)

/* The console's other functions. */
static char notified[512];
static atomic_uint notices, hook_notices; /* the second: about the launch hook */
void notify(const char *format, ...)
{
    va_list a;
    va_start(a, format);
    vsnprintf(notified, sizeof(notified), format, a);
    va_end(a);
    atomic_fetch_add(&notices, 1);
    if (strstr(notified, "launch hook") || strstr(notified, "start no game") || strstr(notified, "Something else"))
        atomic_fetch_add(&hook_notices, 1);
}
static const char *fake_title = "PPSA01317", *fake_version = "01.710.000", *launched_title;
int sceKernelGetAppInfo(pid_t pid, AppInfo *info)
{
    memset(info, 0, sizeof(*info));
    if (!pid || pid != atomic_load(&fake_game_pid))
        return -1;
    strcpy(info->title_id, fake_title);
    info->app_id = 1;
    return 0;
}
int sceShellCoreUtilGetAppLaunchedParamString(uint32_t app, const char *name, char *out, size_t size)
{
    (void)app;
    (void)name;
    snprintf(out, size, "%s", fake_version);
    return 0;
}
/* So many of the next orders are refused, or taken without anything happening. */
static atomic_int kill_refused, kill_ignored, kills;
int sceSystemServiceKillApp(int app, int how, int reason, int core)
{
    (void)app;
    (void)how;
    (void)reason;
    (void)core;
    atomic_fetch_add(&kills, 1);
    if (atomic_load(&kill_refused))
    {
        atomic_fetch_sub(&kill_refused, 1);
        return -1;
    }
    if (atomic_load(&kill_ignored))
    {
        atomic_fetch_sub(&kill_ignored, 1);
        return 0;
    }
    atomic_store(&fake_game_pid, 0);
    return 0;
}
static uint32_t launched_for;
int sceSystemServiceLaunchApp(const char *id, const char **argv, Gt7LaunchContext *context)
{
    launched_title = id;
    (void)argv;
    launched_for = context ? context->user_id : 0;
    return -1;
}
static uint32_t front = 0x1a2b3c4d;
static int no_service, no_answer;
int sceUserServiceInitialize(void *p) { return p || no_service ? -5 : 0; }
int sceUserServiceGetForegroundUser(uint32_t *user)
{
    *user = front;
    return no_answer;
}
static void test_foreground(void)
{
    uint32_t user = 1;
    no_service = 1;
    CHECK(gt7_foreground_user(&user) == -5 && !user && gt7_launch_game() == -5);
    no_service = 0;
    CHECK(!gt7_foreground_user(&user) && user == front && gt7_launch_game() == -1 && launched_for == front);
    no_answer = -1; /* what it left behind is not a user */
    CHECK(!gt7_foreground_user(&user) && !user && gt7_launch_game() == -1 && !launched_for);
    no_answer = 0;
    front = 0xffffffffU; /* nobody is signed in */
    CHECK(!gt7_foreground_user(&user) && !user && gt7_launch_game() == -1 && !launched_for);
}

/* There are no game bytes here: every place counts as clean, or each 50th as changed. */
#define ORIGINAL_CODE 0x834048u
enum
{
    CHANGED_ALL = 1,
    CHANGED_OFFLINE, /* only Offline Mode's, as with an old patch */
    CHANGED_OTHERS,
    CHANGED_FIRST, /* at the first look only: the game was not quite loaded */
    AS_ORIGINAL    /* the two places where an original copy differs are looked at for real */
};
static atomic_int changed_places, looks, patched_place = -1; /* AS_ORIGINAL: this one holds our patch already */
int __real_patch_site_ready(const PatchPlan *plan, size_t index, const unsigned char *current);
int __real_patch_site_clean(const PatchPlan *plan, size_t index, const unsigned char *current);
int __wrap_patch_site_ready(const PatchPlan *plan, size_t index, const unsigned char *current)
{
    int kind = atomic_load(&changed_places), offline = !strncmp(plan->operations[index].name, "Offline Mode", 12);
    uintptr_t rva = plan->operations[index].address - LIVE_IMAGE_BASE;
    if (!index)
        atomic_fetch_add(&looks, 1);
    if (kind == AS_ORIGINAL && (rva == ORIGINAL_CODE || rva == ORIGINAL_SDK_RVA))
        return __real_patch_site_ready(plan, index, current);
    if (!kind || kind == AS_ORIGINAL || (kind == CHANGED_OFFLINE && !offline) || (kind == CHANGED_OTHERS && offline) || (kind == CHANGED_FIRST && atomic_load(&looks) > 1))
        return 1;
    return kind == CHANGED_OTHERS ? 0 : index % 50 != 7;
}
int __wrap_patch_site_clean(const PatchPlan *plan, size_t index, const unsigned char *current)
{
    uintptr_t rva = plan->operations[index].address - LIVE_IMAGE_BASE;
    if (atomic_load(&changed_places) != AS_ORIGINAL || rva == ORIGINAL_CODE || rva == ORIGINAL_SDK_RVA)
        return __real_patch_site_clean(plan, index, current);
    return (int)index != atomic_load(&patched_place);
}

/* The rules of kernel_access.h. */
int __real_pthread_mutex_lock(pthread_mutex_t *m);
int __wrap_pthread_mutex_lock(pthread_mutex_t *m)
{
    CHECK(!sdk_locked());
    return __real_pthread_mutex_lock(m);
}
int __real_usleep(unsigned us);
static atomic_int hurry; /* the long pauses are ten times shorter */
int __wrap_usleep(unsigned us)
{
    CHECK(!sdk_locked());
    return __real_usleep(us >= 100000 && atomic_load(&hurry) ? us / 10 : us);
}
static atomic_int dead_sockets, dead_looks; /* the console's network is not awake yet */
int __real_select(int n, fd_set *r, fd_set *w, fd_set *e, struct timeval *t);
int __wrap_select(int n, fd_set *r, fd_set *w, fd_set *e, struct timeval *t)
{
    if (!atomic_load(&dead_sockets))
        return __real_select(n, r, w, e, t);
    dead_looks++;
    errno = EBADF;
    return -1;
}
unsigned __real_sleep(unsigned s);
unsigned __wrap_sleep(unsigned s)
{
    CHECK(!sdk_locked());
    (void)s;
    __real_usleep(3000); /* the watch thread looks more often here */
    return 0;
}

/* ShellCore, stopped by the debugger. */
pid_t __wrap_waitpid(pid_t pid, int *status, int options)
{
    CHECK(pid == SHELL_PID && !options && atomic_load(&fake_stopped));
    *status = 0x137f;
    return pid;
}

static double now(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)t.tv_sec + (double)t.tv_nsec / 1e9;
}

/* A GT7 that was just started. */
#define RTC_BASE 0x20000000ULL
static int next_pid = 100;
static pthread_mutex_t game_lock = PTHREAD_MUTEX_INITIALIZER; /* frame_thread against the next game */
static int start_game(void)
{
    static const unsigned char rtc[] = {0x48, 0x89, 0x45, 0xe8, 0x48, 0x85, 0xff, 0x74, 0x35, 0x48, 0x89, 0xfb, 0x48, 0x8d, 0x75, 0xd8,
                                        0xbf, 0x10, 0x00, 0x00, 0x00, 0xe8};
    static const unsigned char frame[] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x54, 0x53, 0x48, 0x83, 0xec, 0x10};
    uintptr_t original = GAME_BASE + LIVE_ORIGINAL_RVA;
    pthread_mutex_lock(&game_lock);
    atomic_store(&fake_game_pid, 0);
    __real_usleep(2000);
    fake_rights_reset();
    CHECK(!madvise(fake_memory(1, 0), 1 << 30, MADV_DONTNEED));
    memcpy(fake_memory(1, RTC_BASE + 0x5a5), rtc, sizeof(rtc));
    memcpy(fake_memory(1, original), frame, sizeof(frame));
    memcpy(fake_memory(1, GAME_BASE + LIVE_SLOT_RVA), &original, 8);
    atomic_store(&fake_game_pid, ++next_pid);
    pthread_mutex_unlock(&game_lock);
    return next_pid;
}
/* The clock's place: the library's own bytes, or ours from an earlier GT7, and nothing else. */
static void test_clock(void)
{
    pid_t pid = start_game();
    unsigned char *place = fake_memory(1, RTC_BASE + 0x5b5);
    uintptr_t clock = 0;
    CHECK(!resolve_clock_fix(pid, &clock) && clock == RTC_BASE + 0x5b5);
    clock = 0;
    place[1] = 0;
    CHECK(!resolve_clock_fix(pid, &clock) && clock == RTC_BASE + 0x5b5);
    place[1] = 1;
    CHECK(resolve_clock_fix(pid, &clock));
    place[1] = 0;
    for (int i = -16; i < 6; i++)
        if (i != 1)
        {
            place[i] ^= 4;
            CHECK(resolve_clock_fix(pid, &clock));
            place[i] ^= 4;
        }
    CHECK(!resolve_clock_fix(pid, &clock));
    atomic_store(&fake_game_pid, 0);
}
static uint64_t image_hash(void)
{
    uint64_t h = 14695981039346656037ULL;
    for (size_t i = 0; i < 0x7158000; i += 8)
    {
        uint64_t v;
        memcpy(&v, fake_memory(1, GAME_BASE + i), 8);
        h = (h ^ v) * 1099511628211ULL;
    }
    return h;
}

static atomic_int done;
static atomic_uint reads, statuses, saves, traces, writes;

static void *balance_thread(void *unused)
{
    int pid;
    uintptr_t base;
    unsigned char data[256];
    while (!atomic_load(&done))
    {
        if (!gt7_game_pid(&pid, &base) && !gt7_game_read(pid, base + 0x6000000, data, sizeof(data)))
        {
            atomic_fetch_add(&reads, 1);
            /* Outside the image, so that it does not count as a patch. */
            if (!gt7_game_make_executable(pid, base + 0x8000000, 64) && !gt7_game_write(pid, base + 0x8000000, data, sizeof(data)))
                atomic_fetch_add(&writes, 1);
        }
    }
    return unused;
}
static void *page_thread(void *unused)
{
    while (!atomic_load(&done))
    {
        double before = now();
        CHECK(gt7_engine_ready());
        CHECK(now() - before < 1);
        atomic_fetch_add(&statuses, 1);
        __real_usleep(200);
    }
    return unused;
}
static void *save_thread(void *unused)
{
    static const uint8_t caps[16] = {[7] = 0x40};
    while (!atomic_load(&done))
    {
        CHECK(!rights_raise(0x4800000000000010ULL, caps));
        CHECK(rights_raise(1, caps) == -1); /* not nested, and nothing lost by asking */
        CHECK(sdk_locked());
        CHECK(!rights_restore());
        CHECK(!sdk_locked());
        atomic_fetch_add(&saves, 1);
        __real_usleep(100);
    }
    return unused;
}
static void *trace_thread(void *unused)
{
    while (!atomic_load(&done))
    {
        CHECK(!sdk_ptrace(PT_ATTACH, SHELL_PID));
        atomic_fetch_add(&traces, 1);
        __real_usleep(300);
    }
    return unused;
}

/* The stand-in must see it when nobody locks. */
static void *unlocked_thread(void *unused)
{
    char from[8] = "", to[8];
    for (int i = 0; i < 200000 && !atomic_load(&fake_overlaps); i++)
        fake_unlocked_copyout((intptr_t)from, to, sizeof(to));
    return unused;
}
static void test_stand_in(void)
{
    pthread_t t[2];
    for (int i = 0; i < 2; i++)
        CHECK(!pthread_create(&t[i], NULL, unlocked_thread, NULL));
    for (int i = 0; i < 2; i++)
        pthread_join(t[i], NULL);
    CHECK(atomic_exchange(&fake_overlaps, 0));
}

static uint64_t clean_launch;

static void test_threads(int launches)
{
    void *(*const run[])(void *) = {balance_thread, page_thread, save_thread, trace_thread, page_thread, save_thread};
    pthread_t t[sizeof(run) / sizeof(run[0])];
    CHECK(apply_gt7(start_game(), 1));
    CHECK(!strcmp(notified, "GT7 EE: Saved patches applied."));
    clean_launch = image_hash();
    career_start_begin(state_root); /* the real watch thread, from here on */
    for (unsigned i = 0; i < sizeof(run) / sizeof(run[0]); i++)
        CHECK(!pthread_create(&t[i], NULL, run[i], NULL));
    double longest = 0;
    for (int i = 0; i < launches; i++)
    {
        int pid = start_game();
        double before = now();
        CHECK(apply_gt7(pid, 0));
        double took = now() - before;
        longest = took > longest ? took : longest;
        CHECK(image_hash() == clean_launch);
    }
    atomic_store(&done, 1);
    for (unsigned i = 0; i < sizeof(run) / sizeof(run[0]); i++)
        pthread_join(t[i], NULL);
    printf("%d launches, the longest %.2f s, beside %u game reads, %u writes, %u status questions, %u rights changes, %u debugger calls\n",
           launches, longest, reads, writes, statuses, saves, traces);
    CHECK(reads && writes && statuses && saves && traces);
    CHECK(!atomic_load(&fake_overlaps) && !atomic_load(&fake_bad_rights));
}

/* Writing fails half way, and then the way back too. */
static void test_half_patched(void)
{
    int pid = start_game();
    uint64_t clean = image_hash();
    atomic_store(&fake_writes, 0);
    atomic_store(&fake_write_fails, 300); /* this one only */
    CHECK(!apply_gt7(pid, 1) && image_hash() == clean && !half_patched);
    CHECK(strstr(notified, "GT7 runs without patches"));
    atomic_store(&fake_writes, 0);
    atomic_store(&fake_write_fails_from, 300);
    CHECK(apply_gt7(pid, 0) == 1 && half_patched == pid && image_hash() != clean);
    atomic_store(&fake_write_fails, 0);
    atomic_store(&fake_write_fails_from, 0);
    close_half_patched();
    CHECK(!atomic_load(&fake_game_pid) && !half_patched && strstr(notified, "GT7 was closed"));
    /* Closing is refused: say what to do. */
    pid = start_game();
    atomic_store(&kill_refused, 1000);
    half_patched = pid;
    close_half_patched();
    atomic_store(&kill_refused, 0);
    CHECK(strstr(notified, "Do not play") && strstr(launch_failure, "Close GT7"));
    CHECK(apply_gt7(start_game(), 0) == 1 && image_hash() == clean_launch && !launch_failure[0]);
}

static int stage_text(const char *text)
{
    const char *stage;
    char failure[PATCH_FAILURE_SIZE];
    gt7_engine_launch_status(0, NULL, NULL, &stage, failure);
    return !strcmp(stage, text);
}
static int logged(const char *text)
{
    char line[200];
    int count = 0;
    FILE *f = fopen(DATA_DIR "/startup.log", "r");
    while (f && fgets(line, sizeof(line), f))
        count += strstr(line, text) != NULL;
    if (f)
        fclose(f);
    return count;
}

static const unsigned char original_code[] = {0xc1, 0xe1, 0x05}, our_code[] = {0x31, 0xc9, 0x90},
                           original_sdk[] = {0x59, 0x13, 0x35, 0x00, 0x00, 0x13}, newer_sdk[] = {0x70, 0x13, 0x36, 0x00, 0x20, 0x13};
/* What is at the two places where an original copy differs. */
static void set_places(int pid, const unsigned char *code, const unsigned char *sdk)
{
    memcpy(fake_memory(pid, GAME_BASE + ORIGINAL_CODE), code, sizeof(original_code));
    memcpy(fake_memory(pid, GAME_BASE + ORIGINAL_SDK_RVA), sdk, SDK_BYTES);
}
static int start_original(const unsigned char *code, const unsigned char *sdk)
{
    int pid = start_game();
    set_places(pid, code, sdk);
    return pid;
}
/* One look at the start: everything goes in but the SDK version, or nothing, and GT7 is to be closed. */
static void original_goes(int pid, int whole)
{
    LaunchCheck check;
    unsigned char *sdk = fake_memory(pid, GAME_BASE + ORIGINAL_SDK_RVA), was[SDK_BYTES];
    unsigned misfits = 0, patched = 0;
    uint64_t before = image_hash();
    memcpy(was, sdk, SDK_BYTES);
    changed_copy = 0;
    CHECK(apply_gt7(pid, 1) == 1 && changed_copy == (whole ? 0 : pid) && !memcmp(sdk, was, SDK_BYTES));
    changed_copy = 0;
    gt7_engine_launch_check(&check);
    for (unsigned i = 0; i < check.count; i++)
        misfits += check.features[i].wrong, patched += check.features[i].patched;
    CHECK((misfits == 0) == whole && patched == (atomic_load(&patched_place) >= 0) && !memcmp(check.sdk, was, SDK_BYTES) && !check.sdk_of);
    if (!whole)
    {
        CHECK(image_hash() == before && misfits <= 2);
        return;
    }
    /* The rest is what every other copy gets. */
    memcpy(sdk, "\x09\x12\x40\x00\x00\x10", SDK_BYTES);
    CHECK(image_hash() == clean_launch && !memcmp(fake_memory(pid, GAME_BASE + ORIGINAL_CODE), our_code, sizeof(our_code)));
    memcpy(sdk, was, SDK_BYTES);
}
/* An original copy, from disc or store: everything goes in, only its SDK version stays. With
 * any other byte at one of the two places nothing goes in. */
static void test_original(void)
{
    static const char stays[] = "an original copy, its SDK version stays";
    unsigned char code[sizeof(original_code)], sdk[SDK_BYTES];
    int said = logged(stays), pid;
    atomic_store(&changed_places, AS_ORIGINAL);
    for (size_t wrong = 0; wrong < sizeof(code) + sizeof(sdk); wrong++)
    {
        memcpy(code, original_code, sizeof(code));
        memcpy(sdk, original_sdk, sizeof(sdk));
        *(wrong < sizeof(code) ? &code[wrong] : &sdk[wrong - sizeof(code)]) ^= 0x80;
        original_goes(start_original(code, sdk), wrong == sizeof(code) + 4); /* 13.80 */
        CHECK(launch_check.features[0].wrong <= 1);
    }
    CHECK(logged(stays) == said + 1);
    original_goes(pid = start_original(original_code, original_sdk), 1);
    /* Looked at later: its own old bytes, and nothing at the place that stays. */
    unsigned seen = 0;
    for (unsigned i = 0; i < places.count; i++)
    {
        CHECK(places.place[i].address != ORIGINAL_SDK_RVA);
        seen += places.place[i].address == ORIGINAL_CODE && !memcmp(places.place[i].old, original_code, sizeof(original_code));
    }
    CHECK(seen == 1);
    /* A second attempt in the same game. */
    original_goes(pid, 1);
    CHECK(logged(stays) == said + 3);
    /* A write fails: everything is as it was, and the next attempt goes in. */
    for (int fails = 1; fails < 500; fails += 71)
        for (int newer = 0; newer < 2; newer++)
        {
            pid = start_original(original_code, newer ? newer_sdk : original_sdk);
            uint64_t before = image_hash();
            atomic_store(&fake_writes, 0);
            atomic_store(&fake_write_fails, fails); /* this one only */
            CHECK(!apply_gt7(pid, 0) && image_hash() == before && !half_patched && !changed_copy && !atomic_load(&places.pid));
            atomic_store(&fake_write_fails, 0);
            original_goes(pid, 1);
        }
    atomic_store(&changed_places, 0);
}
/* An original copy with an SDK version that nobody has seen: taken when it is another 13.xx and every other place is an original
 * copy's. Never with an older one, with a patch anywhere, or with the code of a backport or of Offline Mode. */
static void test_other_sdk(void)
{
    static const struct
    {
        unsigned char sdk[SDK_BYTES];
        int fits;
    } versions[] = {
        {{0x70, 0x13, 0x36, 0x00, 0x20, 0x13}, 1}, {{0x99, 0x13, 0x01, 0x00, 0x60, 0x13}, 1},
        {{0x09, 0x13, 0x41, 0x00, 0x00, 0x12}, 0}, {{0x59, 0x13, 0x35, 0x00, 0x00, 0x12}, 0}, {{0x59, 0x12, 0x35, 0x00, 0x00, 0x13}, 0},
        {{0x09, 0x12, 0x41, 0x00, 0x00, 0x10}, 0}, {{0x09, 0x14, 0x35, 0x00, 0x00, 0x14}, 0}, {{0x59, 0x13, 0x35, 0x01, 0x00, 0x13}, 0},
        {{0x5a, 0x13, 0x35, 0x00, 0x00, 0x13}, 0}, {{0x59, 0x13, 0x3f, 0x00, 0x00, 0x13}, 0}, {{0x59, 0x13, 0x35, 0x00, 0x0a, 0x13}, 0},
        {{0xa0, 0x13, 0x35, 0x00, 0x00, 0x13}, 0}, {{0, 0, 0, 0, 0, 0}, 0}};
    static const unsigned char no_code[] = {0xc1, 0xe1, 0x04};
    static PatchPlan plan;
    Config was, c;
    int pid;
    CHECK(!load_config(state_root, &was));
    atomic_store(&changed_places, AS_ORIGINAL);
    for (unsigned i = 0; i < sizeof(versions) / sizeof(versions[0]); i++)
        original_goes(start_original(original_code, versions[i].sdk), versions[i].fits);
    /* With Offline Mode off the look afterwards says the same. */
    c = was;
    c.mask = 0;
    CHECK(!save_config(state_root, &c));
    for (unsigned i = 0; i < sizeof(versions) / sizeof(versions[0]); i++)
    {
        pid = start_original(original_code, versions[i].sdk);
        CHECK(apply_gt7(pid, 1) == 1 && (changed_copy == pid) == !versions[i].fits && !memcmp(launch_check.sdk, versions[i].sdk, SDK_BYTES));
        changed_copy = 0;
    }
    CHECK(!save_config(state_root, &was));
    /* The code of a backport, which is also Offline Mode's and an old patch's, and code of nobody. */
    original_goes(start_original(our_code, newer_sdk), 0);
    original_goes(start_original(no_code, newer_sdk), 0);
    /* Half patched: a single place, wherever it is. With the version that is known such a copy fits as ever. */
    c.mask = FEATURE_BIT(FEATURE_OFFLINE_MODE);
    CHECK(!build_patch_plan(&c, &plan) && plan.count > 400);
    for (int i = 0; i < 400; i += 57)
    {
        CHECK(plan.operations[i].address - LIVE_IMAGE_BASE != ORIGINAL_SDK_RVA && plan.operations[i].address - LIVE_IMAGE_BASE != ORIGINAL_CODE);
        atomic_store(&patched_place, i);
        original_goes(start_original(original_code, newer_sdk), 0);
        original_goes(start_original(original_code, original_sdk), 1);
    }
    atomic_store(&patched_place, -1);
    /* A second attempt finds our own patches, and only in the game that was looked at: not in the next one with its number. */
    original_goes(pid = start_original(original_code, newer_sdk), 1);
    original_goes(pid, 1);
    next_pid--;
    CHECK(start_original(our_code, newer_sdk) == pid && apply_gt7(pid, 0) == 1 && changed_copy == pid);
    changed_copy = 0;
    atomic_store(&changed_places, 0);
}

/* A copy of the game that was changed: nothing goes in, every place is counted, and it is to be closed. */
static void test_misfit(void)
{
    LaunchCheck check;
    unsigned checked = 0, wrong = 0, seen = 0;
    int pid = start_game();
    CHECK(apply_gt7(pid, 1));
    gt7_engine_launch_check(&check);
    CHECK(!strcmp(check.version, "01.710.000") && !check.stopped);
    for (unsigned i = 0; i < check.count; i++)
        checked += check.features[i].checked, wrong += check.features[i].wrong;
    CHECK(checked > 500 && !wrong);
    atomic_store(&changed_places, 1);
    pid = start_game();
    memset(fake_memory(1, GAME_BASE + 0x100000), 0x5a, 0x3e00000); /* so that what is found can be told from nothing */
    uint64_t before = image_hash();
    CHECK(apply_gt7(pid, 1) == 1 && image_hash() == before && changed_copy == pid);
    changed_copy = 0;
    atomic_store(&changed_places, 0);
    gt7_engine_launch_check(&check);
    for (unsigned i = 0; i < check.count; i++)
    {
        const PlaceCheck *p = &check.features[i];
        CHECK(*p->name && p->wrong <= p->checked && (!p->wrong || p->address[0]));
        /* What is there goes along. */
        for (unsigned j = 0; j < p->wrong && j < CHECK_ADDRESSES; j++)
            seen += p->size[j] && p->found[j][0] == 0x5a;
        for (unsigned j = 0; j < p->wrong && j < CHECK_ADDRESSES; j++)
            CHECK(p->size[j] <= CHECK_BYTES && !memcmp(p->found[j], fake_memory(1, GAME_BASE + p->address[j]), p->size[j]) && (p->size[j] || !strcmp(p->name, "Race Display")));
        checked -= p->checked, wrong += p->wrong;
        /* Where the made-up game is empty the caves fit as they are, everything else counts as patched already. */
        if (!strcmp(p->name, "Offline Mode"))
            CHECK(p->patched > 100 && p->patched + p->wrong < p->checked);
    }
    CHECK(!checked && wrong > 10 && seen > 2);
}
/* GT7 with its other title ID: refused, with nothing written, until the payload is started for it. */
static void clean_title(void)
{
    char path[300];
    snprintf(path, sizeof(path), "%s/title.txt", state_root);
    unlink(path);
    title_choose(state_root);
}
static void test_other_copy(void)
{
    static const char *const ids[] = {"PPSA01317", "PPSA01316", "PPSA01317"};
    clean_title();
    CHECK(!strcmp(title_id(), ids[0]));
    for (int i = 0; i < 2; i++)
    {
        fake_title = ids[i];
        CHECK(apply_gt7(start_game(), 1) == 1 && image_hash() == clean_launch && !launch_failure[0]); /* the same bytes for both */
        int pid = start_game(), now;
        uintptr_t base;
        CHECK(!gt7_game_pid(&now, &base) && now == pid);
        gt7_launch_game();
        CHECK(!strcmp(launched_title, ids[i]));
        fake_title = ids[i + 1];
        uint64_t before = image_hash();
        CHECK(!apply_gt7(pid, 0) && !apply_gt7(pid, 1) && image_hash() == before);
        CHECK(stage_text("the other copy of GT7") && strstr(launch_failure, ids[i + 1]) && strstr(launch_failure, "restart the PS5"));
        CHECK(strstr(notified, "without patches") && !strcmp(title_id(), ids[i]));
        CHECK(gt7_game_pid(&now, &base) == -1); /* nobody looks into it either */
        title_choose(state_root);
        CHECK(!strcmp(title_id(), ids[i + 1]));
    }
    /* Another version changes nothing about the choice. */
    fake_title = ids[1];
    fake_version = "01.720.000";
    CHECK(!apply_gt7(start_game(), 1) && stage_text("unsupported game version"));
    title_choose(state_root);
    CHECK(!strcmp(title_id(), ids[0]));
    fake_version = "01.710.000";
    fake_title = "CUSA12345";
    CHECK(!apply_gt7(start_game(), 1) && stage_text("not GT7"));
    fake_title = ids[0];
    clean_title();
}
int getfsstat(struct statfs *list, long size, int flags)
{
    (void)list;
    (void)size;
    (void)flags;
    return 0;
}
/* Nothing went into this start, and nobody gets at it later, for as long as it runs. */
static void stays_out(int pid, uint64_t before, const char *why)
{
    int was;
    uintptr_t base;
    CHECK(image_hash() == before && stage_text("a backports folder keeps the patches out") && !strcmp(launch_failure, why));
    CHECK(strstr(notified, "without patches") && strstr(notified, why));
    CHECK(gt7_game_pid(&was, &base) && gt7_game_write(pid, GAME_BASE, &before, 8) && gt7_game_make_executable(pid, GAME_BASE, 8) && image_hash() == before);
}
/* An eboot.bin in a backports folder: with a changed one nothing goes in, neither at the start nor from Balance and the others later.
 * With a clean one all goes in as ever, but nothing below 13.00. */
static void test_overlay(void)
{
    static const char put[] = "mkdir -p build/overlay/data/homebrew/backports/PPSA01317 && echo old > build/overlay/data/homebrew/backports/PPSA01317/eboot.bin";
    int was;
    uintptr_t base;
    made_checksums();
    CHECK(!system("rm -rf build/overlay && mkdir -p build/overlay/data/homebrew/backports/PPSA01317/fakelib"));
    CHECK(apply_gt7(start_game(), 1) == 1 && image_hash() == clean_launch); /* libraries only */
    made_program("build/overlay/data/homebrew/backports/PPSA01317/eboot.bin", MADE_FAKE, -1, 0);
    CHECK(apply_gt7(start_game(), 1) == 1 && image_hash() == clean_launch && !launch_failure[0]);
    made_other = 10; /* an original copy's: no changed one either */
    made_program("build/overlay/data/homebrew/backports/PPSA01317/eboot.bin", MADE_FAKE, -1, 0);
    CHECK(apply_gt7(start_game(), 1) == 1 && image_hash() == clean_launch && !launch_failure[0]);
    static const struct
    {
        uint32_t version;
        int in;
    } firmwares[] = {{0x09600000, 0}, {0x10200000, 0}, {0x11600000, 0}, {0x12700000, 0}, {0, 0}, {0x13000000, 1}, {0x13600000, 1}, {0x14100000, 1}};
    int pid;
    uint64_t before;
    for (unsigned i = 0; i < sizeof(firmwares) / sizeof(firmwares[0]); i++)
    {
        fake_firmware = firmwares[i].version;
        CHECK((overlay_look(title_id(), OVERLAY_START) == NULL) == firmwares[i].in); /* as at the payload's start */
        pid = start_game();
        before = image_hash();
        CHECK(apply_gt7(pid, 0) == firmwares[i].in);
        if (firmwares[i].in)
            CHECK(image_hash() == clean_launch && !launch_failure[0] && !gt7_game_pid(&was, &base) && was == pid);
        else
        {
            CHECK(!apply_gt7(pid, 1));
            stays_out(pid, before, OVERLAY_ANY("internal drive"));
        }
    }
    fake_firmware = 0x13000000;
    made_other = 0;
    CHECK(!system(put));
    pid = start_game();
    before = image_hash();
    CHECK(!apply_gt7(pid, 0) && !apply_gt7(pid, 1));
    stays_out(pid, before, OVERLAY_CHANGED("internal drive"));
    /* Moved while the game runs: it is still the one that was started. */
    CHECK(!system("rm -rf build/overlay"));
    stays_out(pid, before, OVERLAY_CHANGED("internal drive"));
    /* The next one is looked at anew, also with the same process number. */
    next_pid--;
    CHECK(start_game() == pid && apply_gt7(pid, 0) == 1 && image_hash() == clean_launch && !gt7_game_pid(&was, &base) && was == pid);
    /* GT7 ran before the payload did: no start was reported. */
    CHECK(!system(put));
    start_game();
    CHECK(gt7_game_pid(&was, &base));
    CHECK(!system("rm -rf build/overlay"));
    CHECK(apply_gt7(start_game(), 1) == 1 && image_hash() == clean_launch);
    /* A drive that does not answer: both questions of the launch hook together wait 5 seconds, and that start stays without
     * patches also when the drive answers then. */
    static const char pipe[] = "build/overlay/data/homebrew/backports/PPSA01317/eboot.bin";
    CHECK(!system("mkdir -p build/overlay/data/homebrew/backports/PPSA01317") && !mkfifo(pipe, 0600));
    pid = start_game();
    before = image_hash();
    double start = now();
    CHECK(!apply_gt7(pid, 0) && !apply_gt7(pid, 1) && now() - start > 4.5 && now() - start < 7);
    stays_out(pid, before, OVERLAY_SLOW);
    int writer = open(pipe, O_WRONLY);
    CHECK(writer >= 0 && !close(writer) && !system("rm -rf build/overlay"));
    while (overlay_look(title_id(), OVERLAY_LAUNCH))
        CHECK(now() - start < 10);
    stays_out(pid, before, OVERLAY_SLOW);
    CHECK(apply_gt7(start_game(), 1) == 1 && image_hash() == clean_launch && !launch_failure[0]);
}
/* The console loaded GT7 at another place, as firmware 14.x does: the same bytes go in there, but for the parts that
 * know the usual place, and those are left out with a word about it. */
static void test_elsewhere(void)
{
    static const uintptr_t bases[] = {0x119d8000, 0xc0000};
    unsigned char *usual = malloc(0x7158000);
    Config was, c;
    CHECK(usual && !load_config(state_root, &was));
    c = was;
    c.mask = (1u << PATCH_COUNT) - 1;
    c.mask &= ~(FEATURE_BIT(FEATURE_RACE_INFO_DISPLAY) | FEATURE_BIT(FEATURE_WHEEL_OFFSETS) | FEATURE_BIT(FEATURE_UNLOCK_VEHICLE_DLCS));
    c.units = 1;
    c.aspect = 3;
    CHECK(!save_config(state_root, &c) && apply_gt7(start_game(), 1) == 1 && !launch_failure[0]);
    memcpy(usual, fake_memory(1, GAME_BASE), 0x7158000);
    memset(usual + LIVE_ORIGINAL_RVA, 0, 15); /* put there by start_game, at the usual place only */
    memset(usual + LIVE_SLOT_RVA, 0, 8);
    for (int i = 0; i < 6; i++)
    {
        uintptr_t base = bases[i % 2], at;
        LaunchCheck check;
        Gt7FreeCamera camera;
        int pid = start_game(), now;
        c.country = i / 2 == 1 ? 43 : -1;
        c.mask &= ~(FEATURE_BIT(FEATURE_RACE_INFO_DISPLAY) | FEATURE_BIT(FEATURE_WHEEL_OFFSETS));
        c.mask |= i / 2 == 2 ? FEATURE_BIT(FEATURE_RACE_INFO_DISPLAY) | FEATURE_BIT(FEATURE_WHEEL_OFFSETS) : 0;
        CHECK(!save_config(state_root, &c));
        CHECK(!madvise(fake_memory(1, 0), 0x1c000000, MADV_DONTNEED)); /* what start_game put at the usual place */
        fake_module(1, "eboot.bin", 0, base, 0x7158000);
        CHECK(apply_gt7(pid, 1) == 1 && !gt7_game_pid(&now, &at) && at == base);
        CHECK(!memcmp(usual, fake_memory(1, base), 0x7158000));
        CHECK(stage_text("saved patches applied") && !*launch_failure == (i < 2) && (i < 2 || strstr(launch_failure, " left out ")));
        gt7_engine_launch_check(&check);
        CHECK(check.base == base);
        /* The camera's addresses are for the usual place: not one read there, it may be no memory of the game. */
        if (base > GAME_BASE + 0x7158000)
        {
            fake_watched[1] = base;
            CHECK(gt7_free_camera_read(&camera) == -1 && !atomic_load(&fake_watched_reads));
            fake_watched[1] = 0;
        }
        CHECK(gt7_free_camera_read(&camera) == -1);
        /* Nothing outside the game. */
        for (uintptr_t p = 0; p < 0x1c000000; p += 8)
        {
            uint64_t v;
            memcpy(&v, fake_memory(1, p), 8);
            CHECK(!v || (p >= base && p < base + 0x7158000));
        }
    }
    fake_module(1, "eboot.bin", 0, GAME_BASE, 0x7158000);
    free(usual);
    CHECK(!save_config(state_root, &was) && apply_gt7(start_game(), 1) == 1 && image_hash() == clean_launch);
}
/* On 14.x every page of the game that is written is locked first, once, and without that nothing is written. Below
 * nobody is asked. */
static void test_kept(void)
{
    PatchPlan *plan = malloc(sizeof(*plan));
    Config config;
    int calls = atomic_load(&fake_lock_calls), pid = start_game();
    uint64_t before = image_hash();
    CHECK(plan && !load_config(state_root, &config) && !build_patch_plan(&config, plan));
    CHECK(apply_gt7(pid, 1) == 1 && image_hash() == clean_launch && atomic_load(&fake_lock_calls) == calls);
    fake_firmware = 0x14230000;
    atomic_store(&fake_locks_fail, -1);
    pid = start_game();
    CHECK(!apply_gt7(pid, 1) && image_hash() == before && stage_text("patch write failed") && strstr(launch_failure, "did not lock the memory"));
    CHECK(gt7_game_write(pid, GAME_BASE + CAREER_DATA_RVA, &before, 8) && image_hash() == before);
    atomic_store(&fake_locks_fail, 0);
    calls = atomic_load(&fake_lock_calls);
    CHECK(apply_gt7(pid = start_game(), 1) == 1 && image_hash() == clean_launch && !launch_failure[0]);
    for (size_t i = 0; i < plan->count; i++)
        if (plan->operations[i].type != PATCH_OPERATION_CLOCK_FIX)
            CHECK(fake_locked(pid, plan->operations[i].address) && fake_locked(pid, plan->operations[i].address + plan->operations[i].length - 1));
    CHECK(atomic_load(&fake_lock_calls) - calls == (int)kept.count && kept.count > 10 && kept.count < 1024);
    /* A new GT7 with the same process number has none of them locked yet. */
    next_pid--;
    CHECK(start_game() == pid && !fake_locked(pid, plan->operations[0].address) && apply_gt7(pid, 1) == 1);
    for (size_t i = 0; i < plan->count; i++)
        if (plan->operations[i].type != PATCH_OPERATION_CLOCK_FIX)
            CHECK(fake_locked(pid, plan->operations[i].address));
    /* What is written later, by Balance, is locked, too. */
    uintptr_t later = GAME_BASE + 0x7100000;
    CHECK(!fake_locked(pid, later) && !gt7_game_write(pid, later, &before, 8) && fake_locked(pid, later));
    calls = atomic_load(&fake_lock_calls);
    CHECK(!gt7_game_write(pid, later + 8, &before, 8) && atomic_load(&fake_lock_calls) == calls);
    fake_firmware = 0x13000000;
    free(plan);
    CHECK(apply_gt7(start_game(), 1) == 1 && image_hash() == clean_launch);
}
/* The rights cannot be given back while ShellCore is stopped: it goes on. */
static void test_rights_stuck(void)
{
    uint64_t before = 1, after = 2, value;
    uintptr_t address = 0x300000;
    memcpy(fake_memory(SHELL_PID, address), &before, 8);
    int said = logged("Rights: could not be given back");
    atomic_store(&fake_fail_after_attach, 6);
    CHECK(!stopped_swap(address, &before, &after, sizeof(after)));
    memcpy(&value, fake_memory(SHELL_PID, address), 8);
    CHECK(value == after && !atomic_load(&fake_stopped) && !damaged);
    /* Seen, and made good at the next change. */
    CHECK(fake_rights_ok() && !sdk_locked() && !atomic_load(&fake_rights_fail));
    CHECK(logged("Rights: could not be given back") == said + 1);
}

static void wait_logged(const char *text, int count)
{
    for (int i = 0; logged(text) < count; i++)
    {
        CHECK(i < 1000);
        __real_usleep(10000);
    }
}
/* The dealers' list is looked at only when GT7 got Offline Mode, before and after (what is done with it: test_dealers.py). */
static void test_dealers(void)
{
    Config was, c;
    char report[192];
    CHECK(!load_config(state_root, &was));
    for (int way = 0; way < 3; way++)
    {
        int offline = way != 1, fits = way != 2;
        FILE *f = fopen(DEALERS_FILE, "w");
        CHECK(f && fputs("{\"cut", f) >= 0 && !fclose(f));
        c = was;
        c.mask = offline ? c.mask | FEATURE_BIT(FEATURE_OFFLINE_MODE) : c.mask & ~FEATURE_BIT(FEATURE_OFFLINE_MODE);
        CHECK(!save_config(state_root, &c));
        atomic_store(&changed_places, !fits);
        CHECK(apply_gt7(start_game(), 1) == 1 && (changed_copy == 0) == fits);
        changed_copy = 0;
        atomic_store(&changed_places, 0);
        CHECK(!access(DEALERS_FILE, F_OK) == (way != 0) && !access(DEALERS_FILE ".invalid", F_OK) == !way);
        dealers_report(report, sizeof(report));
        /* A copy that is to be closed gets no list, and its report claims nothing about one. */
        CHECK(!strstr(report, "Offline Mode was off") == (way != 1) && !strncmp(report, "not looked at yet, ", 19) == (way == 2));
        unlink(DEALERS_FILE);
        unlink(DEALERS_FILE ".invalid");
    }
    /* The watch looks after the start, and a list that does not get there is told once. */
    c = was;
    c.mask |= FEATURE_BIT(FEATURE_OFFLINE_MODE);
    CHECK(!save_config(state_root, &c) && !mkdir(DEALERS_SANDBOX, 0777));
    CHECK(!mkdir(DEALERS_SANDBOX "/PPSA01317_000", 0777) && !mkdir(DEALERS_SANDBOX "/PPSA01317_000/" DATA_DIR, 0777));
    int before = logged("Dealers: GT7 reaches /data");
    CHECK(apply_gt7(start_game(), 1));
    wait_logged("Dealers: GT7 reaches /data", before + 1);
    CHECK(!rmdir(DEALERS_SANDBOX "/PPSA01317_000/" DATA_DIR));
    FILE *f = fopen(DEALERS_FILE, "w");
    CHECK(f && fputs("{}", f) >= 0 && !fclose(f));
    atomic_store(&hurry, 1);
    CHECK(apply_gt7(start_game(), 1));
    wait_logged("could not be given to it", 1);
    __real_usleep(300000);
    atomic_store(&hurry, 0);
    CHECK(strstr(notified, "cannot reach GT7") && logged("could not be given to it") == 1);
    CHECK(!rmdir(DEALERS_SANDBOX "/PPSA01317_000") && !rmdir(DEALERS_SANDBOX) && !unlink(DEALERS_FILE));
    /* A start that ends early says nothing about the list of the one before. */
    fake_version = "01.720.000";
    CHECK(!apply_gt7(start_game(), 1));
    fake_version = "01.710.000";
    dealers_report(report, sizeof(report));
    CHECK(!strncmp(report, "not looked at yet, ", 19));
    CHECK(!save_config(state_root, &was));
}

/* What the launch hook in ShellCore does (hook.c). 1 patched, 0 not, -1 nobody answers. */
static int launch(int pid)
{
    struct sockaddr_in to = {.sin_family = AF_INET, .sin_port = htons(SERVICE_PORT), .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
    PatchRequest request = {pid, 0};
    unsigned char ack = 0;
    int fd = socket(AF_INET, SOCK_STREAM, 0), result = -1;
    CHECK(fd >= 0);
    if (!connect(fd, (void *)&to, sizeof(to)) && send(fd, &request, sizeof(request), MSG_NOSIGNAL) == sizeof(request) &&
        recv(fd, &ack, 1, 0) == 1)
        result = ack;
    close(fd);
    return result;
}
static void launch_is_patched(void)
{
    int pid = start_game(), result;
    double before = now();
    while ((result = launch(pid)) < 0)
    {
        CHECK(now() - before < 2);
        __real_usleep(10000);
    }
    CHECK(result == 1 && image_hash() == clean_launch);
    CHECK(gt7_engine_ready());
}
/* A start that the launch hook did not report runs unchanged: nothing of the start before is said about it. */
static void test_unreported(void)
{
    unsigned requests, more;
    int pid;
    const char *stage;
    char failure[PATCH_FAILURE_SIZE];
    launch_is_patched();
    gt7_engine_launch_status(atomic_load(&fake_game_pid), &requests, &pid, &stage, failure);
    CHECK(pid == atomic_load(&fake_game_pid) && !strcmp(stage, "saved patches applied"));
    set_launch_failure("said about the start before");
    atomic_store(&fake_game_pid, 0);
    gt7_engine_launch_status(atomic_load(&fake_game_pid), &more, &pid, &stage, failure);
    CHECK(pid && *failure && !strcmp(stage, "saved patches applied")); /* closed: what is known stays */
    start_game();
    gt7_engine_launch_status(atomic_load(&fake_game_pid), &more, &pid, &stage, failure);
    CHECK(more == requests && !pid && !*failure && !strcmp(stage, "waiting for a launch request"));
    launch_is_patched();
    gt7_engine_launch_status(atomic_load(&fake_game_pid), &more, &pid, &stage, failure);
    CHECK(more > requests && pid == atomic_load(&fake_game_pid) && !strcmp(stage, "saved patches applied"));
}
static _Atomic int told, told_left, told_takes, told_own;
/* One start through the launch hook, until the service has done with it. What the hook hears, and the time from the
 * start until GT7 was gone, 0 when it runs on. */
#define UNKNOWN_COPY "This GT7 is not the copy that GT7 EE knows"
static double take_start(int pid)
{
    double began = now(), gone = 0;
    atomic_store(&kills, 0);
    atomic_store(&looks, 0);
    *notified = 0;
    int answer = launch(pid);
    CHECK(answer >= 0);
    if (!answer) /* as hook.c: asked again once GT7 goes on */
    {
        struct sockaddr_in to = {.sin_family = AF_INET, .sin_port = htons(SERVICE_PORT), .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
        PatchRequest request = {pid, 1};
        unsigned char ack;
        int fd = socket(AF_INET, SOCK_STREAM, 0);
        CHECK(!connect(fd, (void *)&to, sizeof(to)) && send(fd, &request, sizeof(request), MSG_NOSIGNAL) == sizeof(request) && recv(fd, &ack, 1, 0) == 1);
        close(fd);
    }
    for (double limit = began + 25; now() < limit; __real_usleep(1000))
    {
        if (!gone && !atomic_load(&fake_game_pid))
            gone = now() - began;
        if ((*notified || (gone && atomic_load(&told_own))) && atomic_load(&launch_stage) != LAUNCH_REQUESTED && now() - began > 0.6)
            break;
    }
    __real_usleep(50000);
    return gone;
}
/* As the file cleaner: it takes all the time that is left, or none, and says if the start was its own. */
static int before_the_end(unsigned milliseconds)
{
    CHECK(atomic_load(&fake_game_pid) && !atomic_load(&kills));
    atomic_store(&told_left, (int)milliseconds);
    atomic_fetch_add(&told, 1);
    __real_usleep(atomic_load(&told_takes) ? milliseconds * 1000 : 0);
    return atomic_load(&told_own);
}
/* Nothing goes in, and GT7 goes on: without a byte changed, with the reason. */
static void goes_on(const char *why)
{
    int pid = start_game();
    uint64_t before = image_hash();
    CHECK(!take_start(pid) && !atomic_load(&kills) && atomic_load(&fake_game_pid) == pid && image_hash() == before);
    CHECK(stage_text("a backports folder keeps the patches out") && !strcmp(launch_failure, why) && strstr(notified, "GT7 runs without patches") && strstr(notified, why));
}
/* An unknown eboot.bin in a backports folder, and a drive that hangs: an old patch does not run on, and nothing goes in either way. */
static void closing_with_a_folder(const char *closed, const Config *was)
{
    static const char folder[] = "The eboot.bin in a backports folder is not the one that GT7 EE knows", pipe[] = "build/overlay/data/homebrew/backports/PPSA01317/eboot.bin";
    static const uint32_t from_13[] = {0x13000000, 0x13600000, 0x14100000};
    EngineHook h;
    Config c = *was;
    double took;
    CHECK(!system("mkdir -p build/overlay/data/homebrew/backports/PPSA01317 && echo old > build/overlay/data/homebrew/backports/PPSA01317/eboot.bin"));
    CHECK(!system("mkdir -p build/overlay/data/homebrew/backports/PPSA01316 && echo old > build/overlay/data/homebrew/backports/PPSA01316/eboot.bin"));
    /* Below 13.00 not even a look. */
    fake_firmware = 0x12700000;
    atomic_store(&changed_places, CHANGED_ALL);
    goes_on(OVERLAY_ANY("internal drive"));
    CHECK(!atomic_load(&looks));
    for (unsigned i = 0; i < 3; i++)
    {
        fake_firmware = from_13[i];
        atomic_store(&changed_places, CHANGED_OFFLINE);
        took = take_start(start_game());
        CHECK(took > 0 && took < 2 && stage_text(closed) && strstr(notified, folder) && strstr(notified, "GT7 was closed") && strstr(launch_failure, folder));
        CHECK(launch_check.features[0].wrong && launch_check.base == GAME_BASE);
        atomic_store(&changed_places, 0);
        goes_on(OVERLAY_CHANGED("internal drive"));
        CHECK(atomic_load(&looks) == 2 && launch_check.features[0].checked > 400 && !launch_check.features[0].wrong);
        gt7_engine_hook(&h);
        CHECK(!strcmp(h.state, "in") && !strcmp(h.problem, OVERLAY_CHANGED("internal drive"))); /* the page says it before a start, too */
    }
    fake_firmware = 0x13000000;
    /* It fits at the second look. */
    atomic_store(&changed_places, CHANGED_FIRST);
    goes_on(OVERLAY_CHANGED("internal drive"));
    /* With everything turned off, and for the other title ID. */
    atomic_store(&changed_places, CHANGED_ALL);
    c.mask = 0;
    CHECK(!save_config(state_root, &c));
    CHECK(take_start(start_game()) > 0 && stage_text(closed) && strstr(notified, folder));
    CHECK(!save_config(state_root, was));
    fake_title = "PPSA01316";
    CHECK(take_start(start_game()) > 0 && stage_text(closed) && strstr(notified, folder));
    fake_title = "PPSA01317";
    /* Closing does nothing: said, with what to do now. */
    atomic_store(&kill_ignored, 1000);
    CHECK(!take_start(start_game()) && atomic_load(&kills) == 2 && strstr(notified, folder) && strstr(notified, "Close GT7 now"));
    atomic_store(&kill_ignored, 0);
    /* Places that cannot be read say nothing. */
    atomic_store(&fake_game_silent, 1);
    goes_on(OVERLAY_CHANGED("internal drive"));
    CHECK(launch_check.stopped);
    atomic_store(&fake_game_silent, 0);
    /* A drive that hangs. */
    CHECK(!unlink(pipe) && !mkfifo(pipe, 0600));
    took = take_start(start_game());
    printf("a drive hangs and an old patch: GT7 is gone %.2f s after its start\n", took);
    CHECK(took > 4.5 && took < 7 && stage_text(closed) && strstr(notified, UNKNOWN_COPY) && strstr(notified, "It was closed"));
    atomic_store(&changed_places, 0);
    goes_on(OVERLAY_SLOW);
    /* Below 13.00 it can hide a file with which nobody touches GT7: closed without a look, whichever title it is. */
    fake_firmware = 0x12700000;
    for (int i = 0; i < 2; i++)
    {
        fake_title = i ? "PPSA01316" : "PPSA01317";
        took = take_start(start_game());
        CHECK(took > 4.5 && took < 7 && !atomic_load(&looks) && stage_text("closed: a drive did not answer"));
        CHECK(strstr(notified, "GT7 was not checked and was closed") && !strstr(notified, "page says") && !strstr(notified, "copy"));
    }
    fake_title = "PPSA01317";
    int writer = open(pipe, O_WRONLY);
    CHECK(writer >= 0 && !close(writer) && !system("rm -rf build/overlay"));
    fake_firmware = 0x13000000;
    while (overlay_look(title_id(), OVERLAY_LAUNCH))
        __real_usleep(10000);
    gt7_engine_hook(&h);
    CHECK(!*h.problem);
}
/* An original copy goes on, whatever is turned on, whichever title it is and also over a folder, and has its patches but for the
 * folder. With any other byte at its two places it is closed. */
static void closing_original(const char *closed, const Config *was)
{
    static const unsigned char no_code[] = {0xc1, 0xe1, 0x06};
    static const struct
    {
        const unsigned char *code, *sdk;
        int goes;
    } copies[] = {{original_code, original_sdk, 1}, {original_code, newer_sdk, 1}, {no_code, original_sdk, 0}, {our_code, newer_sdk, 0}};
    Config c = *was;
    CHECK(!system("rm -rf build/overlay"));
    for (int way = 0; way < 16; way++)
    {
        int goes = copies[way / 4].goes, folder = way % 4 == 2, pid;
        c.mask = way % 4 == 1 ? 0 : was->mask;
        CHECK(!save_config(state_root, &c));
        fake_title = way % 4 == 3 ? "PPSA01316" : "PPSA01317";
        clean_title();
        if (way % 4 == 3)
            CHECK(!title_next(state_root, fake_title) && (title_choose(state_root), !strcmp(title_id(), fake_title)));
        if (folder)
            CHECK(!system("mkdir -p build/overlay/data/homebrew/backports/PPSA01317 && echo sold > build/overlay/data/homebrew/backports/PPSA01317/eboot.bin"));
        atomic_store(&changed_places, AS_ORIGINAL);
        double took = take_start(pid = start_original(copies[way / 4].code, copies[way / 4].sdk));
        CHECK(goes ? !took && !atomic_load(&kills) && atomic_load(&fake_game_pid) == pid : took > 0 && stage_text(closed));
        CHECK((launch_check.features[0].wrong == 0) == goes);
        if (goes && c.mask)
            CHECK(stage_text(folder ? "a backports folder keeps the patches out" : "saved patches applied"));
        CHECK(!system("rm -rf build/overlay"));
    }
    fake_title = "PPSA01317";
    clean_title();
    atomic_store(&changed_places, CHANGED_ALL);
    CHECK(!save_config(state_root, was));
}
/* Which starts are closed, and which go on. */
static void test_closing(void)
{
    static const char closed[] = "closed: places of GT7 do not fit";
    Config was, c;
    CHECK(!load_config(state_root, &was));
    double took;
    int pid;
    /* The right version with an old patch, twice in a row: closed, with the reason. */
    for (int i = 0; i < 2; i++)
    {
        atomic_store(&changed_places, CHANGED_ALL);
        took = take_start(pid = start_game());
        printf("an old patch: GT7 is gone %.2f s after its start\n", took);
        CHECK(took > 0 && took < 2 && atomic_load(&kills) == 1 && stage_text(closed));
        CHECK(strstr(notified, UNKNOWN_COPY) && strstr(notified, "It was closed") && strstr(launch_failure, "It was closed"));
        CHECK(gt7_engine_ready());
    }
    /* The clean one right after it goes on as ever. */
    atomic_store(&changed_places, 0);
    CHECK(!take_start(pid = start_game()) && atomic_load(&fake_game_pid) == pid && !atomic_load(&kills));
    CHECK(image_hash() == clean_launch && stage_text("saved patches applied") && !launch_failure[0]);
    /* A place that fits at the second look: not quite loaded, and the patches go in then. */
    atomic_store(&changed_places, CHANGED_FIRST);
    CHECK(!take_start(pid = start_game()) && atomic_load(&fake_game_pid) == pid && !atomic_load(&kills));
    CHECK(image_hash() == clean_launch && stage_text("saved patches applied"));
    /* Somebody wants to see its files before it goes: told once, only for that one, and never for longer than 5 s after the start. */
    gt7_engine_before_close(before_the_end);
    CHECK(gt7_engine_launch_fits(pid) && !gt7_engine_launch_fits(pid + 1) && !gt7_engine_launch_fits(0));
    CHECK(!take_start(pid = start_game()) && !atomic_load(&told));
    for (int takes = 0; takes < 2; takes++)
    {
        atomic_store(&told_takes, takes);
        atomic_store(&changed_places, CHANGED_ALL);
        took = take_start(pid = start_game());
        CHECK(atomic_load(&told) == takes + 1 && atomic_load(&told_left) > 3500 && atomic_load(&told_left) < 4850 && stage_text(closed) && !gt7_engine_launch_fits(pid));
        CHECK(takes ? took > 4.9 && took < 5.6 : took > 0 && took < 2);
        CHECK(strstr(notified, "It was closed"));
        printf("asked for its files%s: GT7 is gone %.2f s after its start\n", takes ? ", which takes too long" : "", took);
    }
    /* That start was its own: it tells the player, no message comes from here. Only when GT7 stays open. */
    atomic_store(&told_takes, 0);
    atomic_store(&told_own, 1);
    CHECK(take_start(start_game()) > 0 && !*notified && stage_text(closed) && strstr(launch_failure, "It was closed"));
    atomic_store(&kill_ignored, 1000);
    CHECK(!take_start(start_game()) && stage_text(closed) && strstr(notified, "Close it now"));
    atomic_store(&kill_ignored, 0);
    atomic_store(&told_own, 0);
    gt7_engine_before_close(NULL);
    atomic_store(&changed_places, 0);
    /* Whatever is turned on here, the old patch works: with Offline Mode off, with nothing on, and with settings
     * that cannot be read. */
    for (int way = 0; way < 3; way++)
    {
        char path[300], kept_path[310];
        snprintf(path, sizeof(path), "%s/config.json", state_root);
        snprintf(kept_path, sizeof(kept_path), "%s.kept", path);
        c = was;
        c.mask = way ? 0 : c.mask & ~FEATURE_BIT(FEATURE_OFFLINE_MODE);
        CHECK(!save_config(state_root, &c));
        if (way == 2)
            CHECK(!rename(path, kept_path) && !mkdir(path, 0700));
        atomic_store(&changed_places, CHANGED_OFFLINE);
        CHECK(take_start(start_game()) > 0 && stage_text(closed) && strstr(notified, UNKNOWN_COPY));
        atomic_store(&changed_places, 0);
        CHECK(!take_start(pid = start_game()) && atomic_load(&fake_game_pid) == pid && !stage_text(closed));
        if (way == 2)
            CHECK(!rmdir(path));
    }
    CHECK(!save_config(state_root, &was));
    /* Another change than the old patch, at a place that is to be patched: the same. */
    atomic_store(&changed_places, CHANGED_OTHERS);
    CHECK(take_start(start_game()) > 0 && stage_text(closed));
    atomic_store(&changed_places, CHANGED_ALL);
    /* The other title ID is closed as well, by the same look. A clean one goes on. */
    fake_title = "PPSA01316";
    CHECK(take_start(start_game()) > 0 && stage_text(closed) && strstr(notified, UNKNOWN_COPY));
    atomic_store(&changed_places, 0);
    pid = start_game();
    uint64_t before = image_hash();
    CHECK(!take_start(pid) && stage_text("the other copy of GT7") && image_hash() == before);
    clean_title();
    atomic_store(&changed_places, CHANGED_ALL);
    /* Not closed: an unknown title, another version. */
    fake_title = "CUSA12345";
    int answer = launch(pid = start_game());
    CHECK(!answer && stage_text("not GT7") && atomic_load(&fake_game_pid) == pid);
    fake_title = "PPSA01317";
    fake_version = "01.720.000";
    CHECK(!take_start(pid = start_game()) && !atomic_load(&kills) && atomic_load(&fake_game_pid) == pid && stage_text("unsupported game version"));
    fake_version = "01.710.000";
    closing_with_a_folder(closed, &was);
    closing_original(closed, &was);
    /* Places that cannot be read say nothing. */
    atomic_store(&changed_places, 0);
    atomic_store(&fake_game_silent, 5);
    CHECK(!take_start(pid = start_game()) && !atomic_load(&kills) && atomic_load(&fake_game_pid) == pid && !stage_text(closed));
    CHECK(strstr(notified, "without patches") || strstr(notified, "could not"));
    for (int way = 0; way < 2; way++)
    {
        c = was;
        c.mask = way ? FEATURE_BIT(FEATURE_OFFLINE_MODE) | FEATURE_BIT(FEATURE_RACE_INFO_DISPLAY) : 0;
        CHECK(!save_config(state_root, &c));
        atomic_store(&fake_game_silent, way ? 1 : 5); /* 1: Race Display's place already */
        CHECK(!take_start(pid = start_game()) && !atomic_load(&kills) && atomic_load(&fake_game_pid) == pid && !stage_text(closed));
        atomic_store(&fake_game_silent, 0);
    }
    /* One place that cannot be read says nothing about the others: an old patch is found all the same. */
    static PatchPlan plan;
    c.mask = FEATURE_BIT(FEATURE_OFFLINE_MODE);
    CHECK(!build_patch_plan(&c, &plan));
    uintptr_t first = GAME_BASE + plan.operations[0].address - LIVE_IMAGE_BASE;
    for (int way = 0; way < 4; way++)
    {
        fake_unreadable = way / 2 ? GAME_BASE + LIVE_BOOT_RVA : first; /* Race Display's place, and the first of Offline Mode */
        atomic_store(&changed_places, way % 2 ? CHANGED_ALL : 0);
        took = take_start(pid = start_game());
        CHECK(way % 2 ? took > 0 && took < 2 && stage_text(closed) : !took && !atomic_load(&kills) && atomic_load(&fake_game_pid) == pid && stage_text("patch write failed"));
    }
    fake_unreadable = 0;
    CHECK(!save_config(state_root, &was));
    /* GT7 ran before the payload did: no start was reported, and it is left alone. */
    atomic_store(&changed_places, CHANGED_ALL);
    atomic_store(&kills, 0);
    pid = start_game();
    __real_usleep(700000);
    CHECK(atomic_load(&fake_game_pid) == pid && !atomic_load(&kills));
    /* Closing: the system does not know the game yet, then it does. */
    atomic_store(&kill_refused, 3);
    took = take_start(start_game());
    CHECK(took > 1 && took < 4 && atomic_load(&kills) == 4 && strstr(notified, "It was closed"));
    /* The first order does nothing: one more. */
    atomic_store(&kill_ignored, 1);
    took = take_start(start_game());
    printf("the first order does nothing: gone after %.2f s\n", took);
    CHECK(took > 4 && took < 8 && atomic_load(&kills) == 2 && strstr(notified, "It was closed"));
    /* Neither does the second: said, and that was all. */
    atomic_store(&kill_ignored, 1000);
    CHECK(!take_start(pid = start_game()) && atomic_load(&kills) == 2 && atomic_load(&fake_game_pid) == pid);
    CHECK(stage_text(closed) && strstr(notified, "Close it now") && strstr(launch_failure, "could not be closed"));
    __real_usleep(700000);
    CHECK(atomic_load(&kills) == 2);
    atomic_store(&kill_ignored, 0);
    /* Refused for good. */
    atomic_store(&kill_refused, 1000);
    CHECK(!take_start(pid = start_game()) && atomic_load(&kills) == 10 && atomic_load(&fake_game_pid) == pid && strstr(notified, "Close it now"));
    atomic_store(&kill_refused, 0);
    /* The player was quicker. */
    atomic_store(&kill_ignored, 1000);
    atomic_store(&kills, 0);
    CHECK(launch(start_game()) == 1);
    for (double limit = now() + 5; !atomic_load(&kills); __real_usleep(1000))
        CHECK(now() < limit);
    __real_usleep(500000);
    atomic_store(&fake_game_pid, 0);
    for (double limit = now() + 5; !strstr(notified, "It was closed"); __real_usleep(1000))
        CHECK(now() < limit);
    atomic_store(&kill_ignored, 0);
    atomic_store(&changed_places, 0);
    launch_is_patched();
}
/* Firmware 14.x. A locked copy: reading says 0 and brings nothing. Not a byte goes in, nobody touches it past the
 * debugger's call, and it runs on. */
static void locked_start(int pid, unsigned code_read)
{
    static const char why[] = "locked by the PS5 on firmware 14 (disc or PS Store copy). Nothing went in, so Offline Mode is not on";
    LaunchCheck check;
    int found, locks = atomic_load(&fake_lock_calls), said = logged("the PS5 keeps its code locked");
    uintptr_t base;
    uint64_t before = image_hash();
    double began = now();
    atomic_store(&fake_direct, 0);
    CHECK(!take_start(pid) && now() - began < 4);
    CHECK(!atomic_load(&kills) && atomic_load(&fake_game_pid) == pid && !changed_copy && !half_patched);
    CHECK(image_hash() == before && !atomic_load(&fake_direct) && atomic_load(&fake_lock_calls) == locks && !atomic_load(&looks));
    CHECK(fake_rights(pid, GAME_BASE + LIVE_BOOT_RVA) == 5);
    CHECK(stage_text("GT7 is locked by the PS5") && strstr(launch_failure, why) && strstr(notified, why) && strstr(notified, "GT7 runs unchanged"));
    CHECK(!strstr(notified, "page says") && !strstr(notified, "closed") && logged("the PS5 keeps its code locked") == said + 1);
    gt7_engine_launch_check(&check);
    CHECK(check.code_kept && check.code_places == CODE_PLACES && check.code_read == code_read && !check.count && !check.stopped && check.base == GAME_BASE);
    /* Nor does anybody later: Balance, the camera, the career watch. Also not when the code can be read then. */
    for (int later = 0; later < 2; later++)
    {
        CHECK(gt7_game_pid(&found, &base) && gt7_game_write(pid, GAME_BASE + CAREER_DATA_RVA, &before, 8) && gt7_game_make_executable(pid, GAME_BASE + 0x7100000, 8));
        CHECK(!gt7_engine_launch_fits(pid) && image_hash() == before && !atomic_load(&fake_direct));
        atomic_store(&fake_kept_reads, later ? -1 : 0);
    }
}
static void *comes_later(void *milliseconds)
{
    __real_usleep((unsigned)(uintptr_t)milliseconds * 1000);
    atomic_store(&fake_kept_reads, 0);
    return NULL;
}
static void test_locked(void)
{
    static const uint32_t firmwares[] = {0x14000000, 0x14100000, 0x14230000, 0x14400000, 0x14420000};
    static const int kinds[] = {0, CHANGED_ALL}; /* what a comparison would say, if there was one */
    unsigned char *memory, data[64], was_data[64];
    Config was, c;
    int pid, found;
    uintptr_t base;
    EngineHook h;
    CHECK(!load_config(state_root, &was));
    fake_kept[0] = GAME_BASE;
    fake_kept[1] = GAME_BASE + GT7_CODE_SIZE;
    /* The read itself: every byte comes, or none is taken. Also with bytes that are laid out for it, and when the code
     * is there only at the second time. */
    fake_firmware = 0x14400000;
    pid = start_game();
    memory = fake_memory(pid, GAME_BASE + 0x1000);
    atomic_store(&code_given, pid); /* nobody else looks meanwhile */
    for (unsigned i = 0; i < sizeof(data); i++)
        memory[i] = i % 3 == 0 ? 0xd6 : i % 3 == 1 ? 0x29 : (unsigned char)i;
    memset(was_data, 0x77, sizeof(was_data));
    for (size_t size = 1; size <= sizeof(data); size++)
        for (unsigned gives = 0; gives <= size; gives++)
            for (int kept_for = 0; kept_for < 2; kept_for++)
            {
                memset(data, 0x77, sizeof(data));
                atomic_store(&fake_kept_gives, gives);
                atomic_store(&fake_kept_reads, kept_for ? 1 : -1);
                /* One that came only the second time and looks like the bytes laid out then is not believed: the next look has it. */
                int r = read_mem(pid, GAME_BASE + 0x1000, data, size), comes = kept_for || gives == size;
                for (size_t i = gives; i < size; i++)
                    comes &= memory[i] != 0x29;
                CHECK(r == (comes ? 0 : KEPT_BACK) && !memcmp(data, comes ? memory : was_data, size) && !memcmp(data + size, was_data, sizeof(data) - size));
            }
    atomic_store(&fake_kept_gives, 0);
    atomic_store(&fake_kept_reads, -1);
    /* The last door: whoever writes there is refused, in code that is kept back only later, too. */
    atomic_store(&fake_direct, 0);
    CHECK(write_mem(pid, GAME_BASE + 0x1000, data, 8) && verified_write(pid, GAME_BASE + 0x1000, data, 8) && !atomic_load(&fake_direct));
    fake_firmware = 0x13600000;
    memset(data, 0x77, sizeof(data));
    unsigned reads_before = atomic_load(&fake_reads);
    CHECK(!read_mem(pid, GAME_BASE + 0x1000, data, 8) && !memcmp(data, was_data, 8) && atomic_load(&fake_reads) == reads_before + 1); /* below 14.00 as ever */

    for (unsigned i = 0; i < 5; i++)
        for (unsigned kind = 0; kind < 2; kind++)
        {
            fake_firmware = firmwares[i];
            atomic_store(&changed_places, kinds[kind]);
            locked_start(start_game(), 0);
        }
    /* Whatever is turned on, for the other title, and with a file in a backports folder. */
    for (int way = 0; way < 6; way++)
    {
        char path[300], kept_path[310];
        snprintf(path, sizeof(path), "%s/config.json", state_root);
        snprintf(kept_path, sizeof(kept_path), "%s.kept", path);
        c = was;
        c.mask = way == 0 ? 0 : way == 1 ? c.mask & ~FEATURE_BIT(FEATURE_OFFLINE_MODE) : way == 2 ? c.mask | FEATURE_BIT(FEATURE_RACE_INFO_DISPLAY) | FEATURE_BIT(FEATURE_WHEEL_OFFSETS) : c.mask;
        CHECK(!save_config(state_root, &c));
        if (way == 3)
            CHECK(!rename(path, kept_path) && !mkdir(path, 0700));
        fake_title = way == 4 ? "PPSA01316" : "PPSA01317";
        if (way == 5)
            CHECK(!system("mkdir -p build/overlay/data/homebrew/backports/PPSA01317 && echo old > build/overlay/data/homebrew/backports/PPSA01317/eboot.bin"));
        locked_start(start_game(), 0);
        if (way == 3)
            CHECK(!rmdir(path));
        CHECK(!system("rm -rf build/overlay"));
    }
    fake_title = "PPSA01317";
    title_choose(state_root);
    CHECK(!strcmp(title_id(), "PPSA01317")); /* a locked copy does not become the chosen one */
    CHECK(!save_config(state_root, &was));
    /* Bytes that come only in part, and code that is locked only from some place on. */
    for (unsigned gives = 1; gives < 16; gives += 7)
    {
        atomic_store(&fake_kept_gives, gives);
        locked_start(start_game(), 0);
    }
    atomic_store(&fake_kept_gives, 0);
    fake_kept[0] = GAME_BASE + 0x2000000;
    locked_start(start_game(), 4);
    fake_kept[0] = GAME_BASE;
    fake_kept[1] = GAME_BASE + 0x1000000;
    locked_start(start_game(), 3);
    fake_unreadable = GAME_BASE + code_places[5]; /* an error behind it changes nothing */
    locked_start(start_game(), 2);
    fake_unreadable = 0;
    fake_kept[1] = GAME_BASE + GT7_CODE_SIZE;
    atomic_store(&changed_places, 0);

    /* The code comes after so many empty reads, also in the middle of a look, or after so many ms: in time for the first
     * question of the launch hook, or for the last one. */
    static const struct
    {
        int reads, ms, first;
    } whiles[] = {{1, 0, 1}, {12, 0, 1}, {61, 0, 1}, {-1, 100, 1}, {-1, 300, 1}, {-1, 800, 0}, {-1, 1500, 0}};
    for (unsigned i = 0; i < sizeof(whiles) / sizeof(whiles[0]); i++)
    {
        int late = logged("its code came late");
        pthread_t t;
        pid = start_game();
        atomic_store(&code_given, pid); /* the career watch takes none of these reads */
        atomic_store(&fake_kept_reads, whiles[i].reads);
        if (whiles[i].ms)
            CHECK(!pthread_create(&t, NULL, comes_later, (void *)(uintptr_t)whiles[i].ms));
        CHECK((whiles[i].first ? launch(pid) == 1 : !take_start(pid)) && !atomic_load(&fake_kept_reads) && atomic_load(&fake_game_pid) == pid && !atomic_load(&kills));
        CHECK(image_hash() == clean_launch && stage_text("saved patches applied") && !*launch_failure && !gt7_game_pid(&found, &base) && found == pid);
        if (whiles[i].ms)
            pthread_join(t, NULL);
        CHECK(logged("its code came late") == late + (whiles[i].reads != 1) && !launch_check.code_kept && launch_check.code_read == CODE_PLACES);
    }
    /* The first question of the launch hook does not say yet that GT7 is locked: the start still goes on. */
    atomic_store(&fake_kept_reads, -1);
    pid = start_game();
    set_launch_failure("");
    *notified = 0;
    double asked = now();
    CHECK(!launch(pid) && now() - asked >= 0.45 && stage_text("launch request received") && !*launch_failure && !*notified);
    locked_start(pid, 0);
    /* The wait counts the time, also when each read takes some: 12 of them are one look. */
    atomic_store(&fake_kept_takes, 5000);
    pid = start_game();
    asked = now();
    CHECK(!launch(pid) && now() - asked >= 0.45 && now() - asked < 0.9);
    asked = now();
    CHECK(!take_start(pid) && now() - asked < 3 && stage_text("GT7 is locked by the PS5"));
    atomic_store(&fake_kept_takes, 0);
    /* One place of the patches is kept back although the code around it came: said, nothing goes in. */
    static PatchPlan plan;
    CHECK(!build_patch_plan(&was, &plan));
    for (size_t i = 0; i < plan.count; i += 97)
    {
        const PatchOperation *op = &plan.operations[i];
        if (op->type == PATCH_OPERATION_CLOCK_FIX)
            continue;
        fake_kept[0] = op->address;
        fake_kept[1] = op->address + op->length;
        atomic_store(&fake_kept_reads, -1);
        pid = start_game();
        uint64_t before = image_hash();
        atomic_store(&fake_direct, 0);
        CHECK(!take_start(pid) && image_hash() == before && !atomic_load(&fake_direct) && !atomic_load(&kills) && atomic_load(&fake_game_pid) == pid);
        CHECK(stage_text("patch write failed") && strstr(launch_failure, "could not be checked"));
    }
    atomic_store(&fake_kept_reads, 0);
    fake_kept[0] = GAME_BASE;
    fake_kept[1] = GAME_BASE + GT7_CODE_SIZE;
    /* A copy that can be read goes in as ever, right after a locked one with the same number, and the other way round. */
    for (unsigned i = 0; i < 5; i++)
    {
        int late = logged("its code came late");
        fake_firmware = firmwares[i];
        pid = start_game();
        atomic_store(&fake_kept_reads, -1);
        locked_start(pid, 0);
        next_pid--;
        atomic_store(&fake_kept_reads, 0);
        CHECK(start_game() == pid);
        unsigned reads_of = atomic_load(&fake_reads);
        CHECK(launch(pid) == 1 && image_hash() == clean_launch && stage_text("saved patches applied") && !gt7_game_pid(&found, &base));
        if (!i)
            printf("a dump on 14.x: %u reads of GT7 at a start\n", atomic_load(&fake_reads) - reads_of);
        CHECK(launch_check.code_read == CODE_PLACES && !launch_check.code_kept && logged("its code came late") == late);
        next_pid--;
        CHECK(start_game() == pid);
        atomic_store(&fake_kept_reads, -1);
        locked_start(pid, 0);
        atomic_store(&fake_kept_reads, 0);
    }
    /* A place of that first look that fails for another reason changes nothing: who compares has the word. */
    fake_unreadable = GAME_BASE + code_places[1];
    CHECK(!take_start(pid = start_game()) && image_hash() == clean_launch && stage_text("saved patches applied") && !gt7_game_pid(&found, &base));
    fake_unreadable = 0;
    /* GT7 ran before the payload did: no start was reported. */
    pid = start_game();
    CHECK(!gt7_game_pid(&found, &base) && found == pid);
    pid = start_game();
    atomic_store(&fake_kept_reads, -1);
    atomic_store(&fake_direct, 0);
    CHECK(gt7_game_pid(&found, &base) && gt7_game_write(pid, GAME_BASE + 0x7100000, data, 8) && !atomic_load(&fake_direct));
    /* Below 14.00 nobody asks: it is what is compared that counts, as before. */
    fake_firmware = 0x13600000;
    atomic_store(&fake_kept_reads, 0);
    CHECK(!take_start(pid = start_game()) && image_hash() == clean_launch && !launch_check.code_places);
    atomic_store(&fake_kept_reads, -1);
    atomic_store(&changed_places, CHANGED_ALL);
    CHECK(take_start(start_game()) > 0 && stage_text("closed: places of GT7 do not fit") && !launch_check.code_places);
    atomic_store(&changed_places, 0);
    atomic_store(&fake_kept_reads, 0);
    fake_kept[1] = 0;
    fake_firmware = 0x13000000;
    gt7_engine_hook(&h);
    CHECK(!strcmp(h.state, "in"));
    launch_is_patched();
}
static int hooked(void)
{
    uintptr_t value;
    memcpy(&value, fake_memory(SHELL_PID, slot), 8);
    CHECK(value == original || value == bridge + HOOK_LAUNCH);
    return value != original;
}
/* The listener is lost, and somebody else has the port. Returns their socket. */
static int lose_port(void)
{
    struct sockaddr_in to = {.sin_family = AF_INET, .sin_port = htons(SERVICE_PORT), .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
    int half = socket(AF_INET, SOCK_STREAM, 0);
    /* Half a request keeps the service away from its listener meanwhile. */
    CHECK(half >= 0 && !connect(half, (void *)&to, sizeof(to)) && send(half, "", 1, MSG_NOSIGNAL) == 1);
    __real_usleep(400000);
    shutdown(service, SHUT_RDWR);
    int other = open_service();
    CHECK(other >= 0);
    close(half);
    for (int i = 0; atomic_load(&live); i++)
    {
        CHECK(i < 2000);
        __real_usleep(1000);
    }
    return other;
}
static void *start_thread(void *result)
{
    *(int *)result = gt7_engine_start();
    return NULL;
}
/* Rest mode kills the listener of the running payload. */
static void test_service(void)
{
    int result = -1;
    pthread_t t;
    CHECK(!gt7_engine_stop() && !hooked());
    CHECK(!gt7_engine_ready() && !gt7_engine_start() && gt7_engine_ready() && hooked());
    test_unreported();
    test_closing();
    test_locked();
    launch_is_patched();
    for (int i = 0; i < 3; i++)
    {
        int lost = logged("listener lost"), back = logged("listening again");
        shutdown(service, SHUT_RDWR);
        launch_is_patched();
        CHECK(!gt7_engine_start() && gt7_engine_active());
        CHECK(logged("listener lost") == lost + 1 && logged("listening again") == back + 1);
    }
    /* The port opens again, but no new socket works for a while: tried slowly, and said once. */
    int lost = logged("listener lost"), back = logged("listening again");
    atomic_store(&dead_sockets, 1);
    __real_usleep(800000);
    CHECK(dead_looks > 1 && dead_looks < 9 && !gt7_engine_ready());
    CHECK(logged("listener lost") == lost + 1 && logged("listening again") == back);
    atomic_store(&dead_sockets, 0);
    launch_is_patched();
    CHECK(!gt7_engine_start() && gt7_engine_ready() && logged("listening again") == back + 1);
    /* The port stays taken: not ready, and not broken. */
    int other;
    lost = logged("listener lost");
    other = lose_port();
    CHECK(!gt7_engine_ready() && gt7_engine_active() && hooked());
    CHECK(gt7_engine_start() == 1 && !damaged && !gt7_engine_ready());
    CHECK(logged("listener lost") == lost + 1);
    CHECK(!pthread_create(&t, NULL, start_thread, &result));
    __real_usleep(300000);
    close(other);
    pthread_join(t, NULL);
    CHECK(!result && gt7_engine_ready());
    launch_is_patched();
    /* Stop in the middle of it. */
    other = lose_port();
    double before = now();
    CHECK(!gt7_engine_stop() && now() - before < 1);
    CHECK(!damaged && !gt7_engine_active() && !gt7_engine_ready() && !hooked() && service == -1);
    close(other);
    CHECK(launch(1) == -1); /* nothing came back after the stop */
    for (int i = 0; i < 12; i++)
    {
        CHECK(!gt7_engine_start() && gt7_engine_ready() && hooked());
        if (i % 3)
            shutdown(service, SHUT_RDWR);
        __real_usleep(i % 3 == 2 ? 700u * (unsigned)i : 0);
        CHECK(!gt7_engine_stop() && !hooked() && launch(1) == -1);
    }
    CHECK(!gt7_engine_start());
    launch_is_patched();
}

/* GT7's frame callback with the bootstrap in it (live_boot.S): maps the memory
 * once the menus are there, runs what was published. */
#define MAPPED 0x10000000ULL
static struct
{
    atomic_int run, wheels, race; /* what runs in this game */
    double menus;                 /* seconds from the first look to the menus */
    int fail, silent;             /* walks from then on */
    int fail_at_launch;
} game;
static void frame(void)
{
    static int seen;
    static double since;
    int pid = atomic_load(&fake_game_pid);
    uintptr_t callback;
    if (!pid)
        return;
    if (seen != pid)
    {
        seen = pid;
        since = now();
        game.wheels = game.race = 0;
    }
    memcpy(&callback, fake_memory(pid, GAME_BASE + LIVE_SLOT_RVA), 8);
    if (callback != GAME_BASE + LIVE_BOOT_RVA + LIVE_BOOT_ENTRY)
        return;
    CHECK(fake_rights(pid, GAME_BASE + LIVE_BOOT_RVA) == 7);
    LiveBoot *boot = (LiveBoot *)fake_memory(pid, GAME_BASE + LIVE_BOOT_RVA + LIVE_BOOT_CONTROL);
    uint32_t state = __atomic_load_n(&boot->state, __ATOMIC_SEQ_CST);
    if (!state && now() - since >= game.menus)
    {
        boot->allocation = MAPPED;
        atomic_store(&fake_walks_silent, game.silent);
        atomic_store(&fake_walks_fail, game.fail);
        __atomic_store_n(&boot->state, 2, __ATOMIC_SEQ_CST);
    }
    if (state < 3)
        return;
    uintptr_t entry = __atomic_load_n(&boot->entry, __ATOMIC_SEQ_CST), wheels = MAPPED + WHEEL_RUNTIME_OFFSET;
    if (entry == wheels + WHEEL_FRAME && !game.wheels)
    {
        WheelRuntime runtime;
        memcpy(&runtime, fake_memory(pid, wheels + WHEEL_RUNTIME), sizeof(runtime));
        CHECK(fake_rights(pid, wheels) == 7 && fake_rights(pid, wheels + WHEEL_RUNTIME_RESERVED - 1) == 7);
        CHECK(!memcmp(fake_memory(pid, wheels), wheel_patch_blob, WHEEL_RUNTIME));
        CHECK(runtime.magic == WHEEL_RUNTIME_MAGIC && runtime.enabled && runtime.base == GAME_BASE);
        entry = runtime.original;
        game.wheels = 1;
    }
    if (entry == MAPPED + LIVE_FRAME && !game.race)
    {
        LiveMailbox *box = (LiveMailbox *)fake_memory(pid, MAPPED + LIVE_MAILBOX);
        CHECK(fake_rights(pid, MAPPED) == 7 && fake_rights(pid, MAPPED + LIVE_ALLOCATION - 1) == 7);
        CHECK(!memcmp(fake_memory(pid, MAPPED), live_bridge_blob, LIVE_MAILBOX) && box->magic == LIVE_MAGIC);
        box->heartbeat = 1;
        game.race = 1;
    }
    __atomic_store_n(&boot->state, 4, __ATOMIC_SEQ_CST);
}
static void *frame_thread(void *unused)
{
    while (atomic_load(&game.run))
    {
        pthread_mutex_lock(&game_lock);
        frame();
        pthread_mutex_unlock(&game_lock);
        __real_usleep(500);
    }
    return unused;
}
/* The page and hud_tick, faster than on the console. */
static atomic_int asking;
static atomic_uint asked;
static void *asking_thread(void *unused)
{
    Gt7Hud *hud = malloc(sizeof(*hud));
    char failure[PATCH_FAILURE_SIZE];
    CHECK(hud);
    while (atomic_load(&asking))
    {
        double before = now();
        CHECK(gt7_engine_ready() || atomic_load(&asking) == 2); /* 2: the hook is being lost */
        gt7_engine_launch_status(atomic_load(&fake_game_pid), NULL, NULL, NULL, failure);
        (void)gt7_hud_read(hud);
        CHECK(now() - before < 1);
        atomic_fetch_add(&asked, 1);
        __real_usleep(1000);
    }
    free(hud);
    return unused;
}
static void choose(int race, int wheels)
{
    Config c;
    CHECK(!load_config(state_root, &c));
    c.mask &= ~(FEATURE_BIT(FEATURE_RACE_INFO_DISPLAY) | FEATURE_BIT(FEATURE_WHEEL_OFFSETS));
    c.mask |= (race ? FEATURE_BIT(FEATURE_RACE_INFO_DISPLAY) : 0) | (wheels ? FEATURE_BIT(FEATURE_WHEEL_OFFSETS) : 0);
    CHECK(!save_config(state_root, &c));
}
/* Starts GT7 and waits until the player has heard how it went. */
static int start_and_hear(int fail, int silent)
{
    unsigned before = atomic_load(&notices);
    game.fail = fail;
    game.silent = silent;
    int pid = start_game();
    atomic_store(&fake_walks_fail, game.fail_at_launch);
    double start = now();
    CHECK(launch(pid) == 1 && now() - start < 2);
    while (atomic_load(&notices) == before)
    {
        CHECK(now() - start < 20);
        __real_usleep(1000);
    }
    return pid;
}
static int stage_is(int stage, const char *failure) { return atomic_load(&launch_stage) == stage && !strcmp(launch_failure, failure); }
static void wait_for(atomic_int *what)
{
    for (double start = now(); !atomic_load(what); __real_usleep(1000))
        CHECK(now() - start < 5);
}
/* The map of GT7's memory cannot be followed while its menus load. */
static void test_runtime(void)
{
    static const char both[] = "Race Display and More wheel offsets could not be installed",
                      wheels[] = "More wheel offsets could not be installed", race[] = "Race Display could not be installed";
    pthread_t t, asks;
    Gt7Hud *hud = malloc(sizeof(*hud));
    unsigned heard;
    CHECK(hud);
    atomic_store(&hurry, 1);
    atomic_store(&game.run, 1);
    CHECK(!pthread_create(&t, NULL, frame_thread, NULL));
    for (int beside = 0; beside < 2; beside++)
    {
        if (beside)
        {
            atomic_store(&asking, 1);
            CHECK(!pthread_create(&asks, NULL, asking_thread, NULL));
        }
        /* Not at all, once, three times, longer than one try, and changes that only pretend. */
        for (int with_race = 0; with_race < 2; with_race++)
            for (int i = 0; i < 6; i++)
            {
                choose(with_race, 1);
                start_and_hear((const int[]){0, 1, 3, 40, 0, 2}[i], (const int[]){0, 0, 0, 0, 1, 3}[i]);
                CHECK(!strcmp(notified, "GT7 EE: Saved patches applied.") && stage_is(LAUNCH_APPLIED, ""));
                wait_for(&game.wheels);
                if (with_race)
                    wait_for(&game.race);
                CHECK(!with_race || !gt7_hud_read(hud));
            }
        /* The menus take their time: nobody is kept waiting (asking_thread). */
        game.menus = 1.5;
        start_and_hear(0, 0);
        CHECK(stage_is(LAUNCH_APPLIED, ""));
        game.menus = 0;
        /* Always: said once, and it stays true when the walks work again. */
        choose(1, 1);
        start_and_hear(-1, 0);
        CHECK(stage_is(LAUNCH_LIVE, both) && strstr(notified, both) && strstr(notified, "Everything else is in"));
        heard = atomic_load(&notices);
        atomic_store(&fake_walks_fail, 0);
        for (int i = 0; i < 20; i++)
            CHECK(gt7_hud_read(hud));
        CHECK(!game.race && !game.wheels && atomic_load(&notices) == heard && stage_is(LAUNCH_LIVE, both));
        choose(0, 1);
        start_and_hear(-1, 0);
        CHECK(stage_is(LAUNCH_PATCH, wheels) && strstr(notified, wheels) && !strstr(notified, "Race Display"));
        if (beside)
        {
            atomic_store(&asking, 0);
            pthread_join(asks, NULL);
        }
    }
    /* Race Display alone goes in with the looks of hud_tick. */
    choose(1, 0);
    for (int fail = 0; fail < 90; fail += 40)
    {
        start_and_hear(fail, 0);
        for (double start = now(); gt7_hud_read(hud); __real_usleep(1000))
            CHECK(now() - start < 5);
        CHECK(game.race && stage_is(LAUNCH_APPLIED, ""));
    }
    game.menus = 0.2;
    start_and_hear(-1, 0);
    heard = atomic_load(&notices);
    for (int i = 0; i < 20; i++)
        CHECK(gt7_hud_read(hud)); /* the menus are not there: nothing has failed */
    CHECK(atomic_load(&notices) == heard && stage_is(LAUNCH_APPLIED, ""));
    __real_usleep(400000);
    for (int i = 0; i < 20; i++)
        CHECK(gt7_hud_read(hud));
    CHECK(atomic_load(&notices) == heard + 1 && stage_is(LAUNCH_LIVE, race) && strstr(notified, race));
    game.menus = 0;
    /* GT7 is closed meanwhile: nothing to tell. */
    choose(1, 1);
    game.fail = -1;
    heard = atomic_load(&notices);
    atomic_store(&fake_walks_fail, 0);
    CHECK(launch(start_game()) == 1);
    __real_usleep(200000);
    CHECK(atomic_load(&launch_stage) == LAUNCH_RUNTIME);
    atomic_store(&fake_game_pid, 0);
    for (double start = now(); atomic_load(&launch_stage) == LAUNCH_RUNTIME; __real_usleep(1000))
        CHECK(now() - start < 2);
    CHECK(atomic_load(&notices) == heard && stage_is(LAUNCH_APPLIED, ""));
    /* The first part goes in while ShellCore waits. */
    for (int fail = 0; fail < 4; fail++)
    {
        game.fail_at_launch = fail;
        start_and_hear(0, 0);
        CHECK(stage_is(LAUNCH_APPLIED, ""));
    }
    game.fail_at_launch = 0;
    int pid = start_game();
    double start = now();
    atomic_store(&fake_walks_fail, -1);
    CHECK(!apply_gt7(pid, 0) && !strstr(notified, "could not") && !apply_gt7(pid, 1));
    CHECK(now() - start < 2 && stage_is(LAUNCH_LIVE, both) && strstr(notified, both));
    atomic_store(&fake_walks_fail, 0);
    atomic_store(&game.run, 0);
    pthread_join(t, NULL);
    choose(0, 0);
    atomic_store(&hurry, 0);
    free(hud);
    printf("runtime parts: ok, beside %u questions\n", asked);
    CHECK(!atomic_load(&fake_overlaps) && !atomic_load(&fake_bad_rights));
}

#include "hook_tests.h"

/* A call that never comes back: nobody waits for ever, and it is said. */
static atomic_int hold;
static void *hanging_thread(void *unused)
{
    CHECK(!sdk_lock() && !sdk_lock());
    sdk_unlock();
    atomic_store(&hold, 1);
    while (atomic_load(&hold))
        __real_usleep(1000);
    sdk_unlock();
    return unused;
}
static void test_hang(void)
{
    pthread_t t;
    CHECK(gt7_engine_ready());
    int pid = start_game();
    CHECK(!pthread_create(&t, NULL, hanging_thread, NULL));
    while (!atomic_load(&hold))
        __real_usleep(1000);
    double before = now();
    CHECK(gt7_engine_ready() && now() - before < 1); /* only busy so far */
    CHECK(!apply_gt7(pid, 1));
    CHECK(now() - before < 9 && sdk_hangs());
    CHECK(strstr(notified, "Restart the PS5") && strstr(launch_failure, "Restart the PS5"));
    before = now();
    CHECK(!gt7_engine_ready() && !apply_gt7(pid, 1) && now() - before < 1);
    /* No answer is not "the rights are gone": Balance would be taken out. */
    CHECK(kernel_get_vmem_protection(pid, GAME_BASE, 0x4000) == -1);
    CHECK(gt7_game_make_executable(pid, GAME_BASE + 0x8000000, 64) == 1);
    CHECK(!strcmp(hook_now().problem, "The console does not answer. Restart the PS5"));
    before = now();
    atomic_store(&hold, 0);
    pthread_join(t, NULL);
    while (!gt7_engine_ready()) /* the watch looks once a second */
    {
        CHECK(now() - before < 3);
        __real_usleep(1000);
    }
    CHECK(!sdk_hangs() && apply_gt7(pid, 1));
}

/* Balance's hook, by the thread of mods.c, which never ends: the last test. */
static int balance_hooked(void)
{
    static const unsigned char clean[] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56};
    return memcmp(fake_memory(1, GAME_BASE + EVENT_HOOK_SITE_RVA), clean, sizeof(clean)) != 0;
}
static void start_loaded_game(void)
{
    static const unsigned char clean[] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56};
    __real_usleep(20000); /* the thread sees that the last one is gone */
    start_game();
    memcpy(fake_memory(1, GAME_BASE + EVENT_HOOK_SITE_RVA), clean, sizeof(clean));
    *fake_memory(1, GAME_BASE + 0x677a218) = 1; /* its data tables are ready */
}
static void test_balance_hook(void)
{
    const uintptr_t cave = GAME_BASE + EVENT_HOOK_RVA;
    atomic_store(&fake_game_pid, 0);
    mods_start(state_root);
    for (int fail = 0; fail < 60; fail += 10)
    {
        atomic_store(&fake_walks_fail, fail);
        start_loaded_game();
        for (double start = now(); !balance_hooked(); __real_usleep(200))
            CHECK(now() - start < 5);
        CHECK(fake_rights(1, cave) == 7);
        /* In the running game a map that cannot be followed says nothing about the rights. */
        atomic_store(&fake_walks_fail, -1);
        __real_usleep(200000);
        CHECK(balance_hooked());
        atomic_store(&fake_walks_fail, 0);
        atomic_store(&fake_game_pid, 0);
    }
    /* Never: the game's code is left alone. */
    atomic_store(&fake_walks_fail, -1);
    start_loaded_game();
    __real_usleep(600000);
    CHECK(!balance_hooked() && fake_rights(1, cave) == 5);
    atomic_store(&fake_walks_fail, 0);
    __real_usleep(100000);
    CHECK(!balance_hooked());
    CHECK(!atomic_load(&fake_overlaps) && !atomic_load(&fake_bad_rights));
}

static void find_port(void)
{
    struct sockaddr_in to = {.sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    unsigned port = 20000 + (unsigned)getpid() % 10000; /* below those the system gives to connections */
    do
        own_port = to.sin_port = (in_port_t)(port << 8 | port >> 8);
    while (bind(fd, (void *)&to, sizeof(to)) && ++port < 32000);
    CHECK(port < 32000 && !close(fd));
}
int main(void)
{
    static char root[] = "/tmp/gt7ee-access-XXXXXX";
    Config config;
    CHECK(!system("rm -rf build/overlay")); /* left by a run that failed */
    fake_start();
    fake_module(0, "libSceRtc.sprx", 0x2002, RTC_BASE, 0x10000);
    fake_module(1, "eboot.bin", 0, GAME_BASE, 0x7158000);
    find_port();
    CHECK(mkdtemp(root));
    state_root = root;
    unlink(DATA_DIR "/startup.log"); /* of an earlier run */
    CHECK(initialize_config(root, &config) >= 0);
    test_stand_in();
    test_foreground();
    test_clock();
    shell_new(SHELL_PID, 0x4000000);
    CHECK(!gt7_engine_start());

    test_threads(25);
    test_half_patched();
    test_misfit();
    test_original();
    test_other_sdk();
    test_other_copy();
    test_overlay();
    test_elsewhere();
    test_kept();
    test_dealers();
    test_service();
    test_hook();
    test_runtime();
    test_rights_stuck();
    test_hang();
    test_balance_hook();
    /* Under the lock: the Balance thread goes on reading the game, with other rights for a moment. */
    CHECK(!sdk_lock() && fake_rights_ok());
    sdk_unlock();
    puts("kernel access: ok");
    return 0;
}
