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
int sceKernelGetAppInfo(pid_t pid, AppInfo *info)
{
    memset(info, 0, sizeof(*info));
    if (!pid || pid != atomic_load(&fake_game_pid))
        return -1;
    strcpy(info->title_id, "PPSA01317");
    info->app_id = 1;
    return 0;
}
static const char *fake_version = "01.710.000";
int sceShellCoreUtilGetAppLaunchedParamString(uint32_t app, const char *name, char *out, size_t size)
{
    (void)app;
    (void)name;
    snprintf(out, size, "%s", fake_version);
    return 0;
}
static int kill_refused;
int sceSystemServiceKillApp(int app, int how, int reason, int core)
{
    (void)app;
    (void)how;
    (void)reason;
    (void)core;
    if (kill_refused)
        return -1;
    atomic_store(&fake_game_pid, 0);
    return 0;
}
static uint32_t launched_for;
int sceSystemServiceLaunchApp(const char *id, const char **argv, Gt7LaunchContext *context)
{
    (void)id;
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

/* There are no game bytes here: every place counts as clean, or each 50th as changed.
 * The two places where an original copy differs can be looked at for real. */
#define ORIGINAL_CODE 0x834048u
#define ORIGINAL_SDK 0x55e4c8au
static atomic_int changed_places, original_places;
int __real_patch_site_ready(const PatchPlan *plan, size_t index, const unsigned char *current);
int __wrap_patch_site_ready(const PatchPlan *plan, size_t index, const unsigned char *current)
{
    uintptr_t rva = plan->operations[index].address - LIVE_IMAGE_BASE;
    if (atomic_load(&original_places) && (rva == ORIGINAL_CODE || rva == ORIGINAL_SDK))
        return __real_patch_site_ready(plan, index, current);
    return !atomic_load(&changed_places) || index % 50 != 7;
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
    kill_refused = 1;
    half_patched = pid;
    close_half_patched();
    kill_refused = 0;
    CHECK(strstr(notified, "Do not play") && strstr(launch_failure, "Close GT7"));
    CHECK(apply_gt7(start_game(), 0) == 1 && image_hash() == clean_launch && !launch_failure[0]);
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

/* An original copy, from disc or store: everything goes in, only its SDK version stays. With
 * any other byte at one of the two places nothing goes in. */
static void test_original(void)
{
    static const unsigned char code[] = {0xc1, 0xe1, 0x05}, ours[] = {0x31, 0xc9, 0x90}, sdk[] = {0x59, 0x13, 0x35, 0x00, 0x00, 0x13};
    static const char stays[] = "an original copy, its SDK version stays";
    LaunchCheck check;
    int said = logged(stays);
    atomic_store(&original_places, 1);
    for (size_t wrong = 0; wrong <= sizeof(code) + sizeof(sdk); wrong++) /* the last time none */
    {
        int pid = start_game();
        unsigned char *a = fake_memory(pid, GAME_BASE + ORIGINAL_CODE), *b = fake_memory(pid, GAME_BASE + ORIGINAL_SDK);
        memcpy(a, code, sizeof(code));
        memcpy(b, sdk, sizeof(sdk));
        if (wrong < sizeof(code))
            a[wrong] ^= 1;
        else if (wrong < sizeof(code) + sizeof(sdk))
            b[wrong - sizeof(code)] ^= 1;
        uint64_t before = image_hash();
        int whole = wrong == sizeof(code) + sizeof(sdk);
        CHECK(apply_gt7(pid, 1) == whole && (image_hash() == before) == !whole);
        gt7_engine_launch_check(&check);
        unsigned misfits = 0;
        for (unsigned i = 0; i < check.count; i++)
            misfits += check.features[i].wrong;
        CHECK(misfits == !whole);
        if (!whole)
            continue;
        CHECK(!memcmp(a, ours, sizeof(ours)) && !memcmp(b, sdk, sizeof(sdk)));
        /* The rest is what every other copy gets. */
        unsigned char was[sizeof(sdk)];
        memcpy(was, b, sizeof(sdk));
        memcpy(b, "\x09\x12\x40\x00\x00\x10", sizeof(sdk));
        CHECK(image_hash() == clean_launch);
        memcpy(b, was, sizeof(sdk));
        /* Looked at later: its own old bytes, and nothing at the place that stays. */
        unsigned seen = 0;
        for (unsigned i = 0; i < places.count; i++)
        {
            CHECK(places.place[i].address != ORIGINAL_SDK);
            seen += places.place[i].address == ORIGINAL_CODE && !memcmp(places.place[i].old, code, sizeof(code));
        }
        CHECK(seen == 1);
        /* A second attempt in the same game. */
        CHECK(apply_gt7(pid, 1) && !memcmp(a, ours, sizeof(ours)) && !memcmp(b, sdk, sizeof(sdk)));
    }
    /* Three wrong bytes in the code, then the good start twice. */
    CHECK(logged(stays) == said + 5);
    atomic_store(&original_places, 0);
}

/* A copy of the game that was changed: nothing goes in, and every place is counted. */
static void test_misfit(void)
{
    LaunchCheck check;
    unsigned checked = 0, wrong = 0;
    int pid = start_game();
    CHECK(apply_gt7(pid, 1));
    gt7_engine_launch_check(&check);
    CHECK(!strcmp(check.version, "01.710.000") && !check.stopped);
    for (unsigned i = 0; i < check.count; i++)
        checked += check.features[i].checked, wrong += check.features[i].wrong;
    CHECK(checked > 500 && !wrong);
    atomic_store(&changed_places, 1);
    pid = start_game();
    uint64_t before = image_hash();
    CHECK(!apply_gt7(pid, 1) && image_hash() == before);
    atomic_store(&changed_places, 0);
    gt7_engine_launch_check(&check);
    for (unsigned i = 0; i < check.count; i++)
    {
        const PlaceCheck *p = &check.features[i];
        CHECK(*p->name && p->wrong <= p->checked && (!p->wrong || p->address[0]));
        checked -= p->checked, wrong += p->wrong;
    }
    CHECK(!checked && wrong > 10);
    CHECK(strstr(launch_failure, "does not fit") && atomic_load(&launch_stage) == LAUNCH_PATCH);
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
        CHECK(apply_gt7(start_game(), 1) == fits);
        atomic_store(&changed_places, 0);
        CHECK(!access(DEALERS_FILE, F_OK) == (way != 0) && !access(DEALERS_FILE ".invalid", F_OK) == !way);
        dealers_report(report, sizeof(report));
        CHECK(!strstr(report, "Offline Mode was off") == !way);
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
    test_dealers();
    test_service();
    test_hook();
    test_runtime();
    test_rights_stuck();
    test_hang();
    test_balance_hook();
    CHECK(fake_rights_ok());
    puts("kernel access: ok");
    return 0;
}
