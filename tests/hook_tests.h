/* SPDX-License-Identifier: GPL-3.0-only
 *
 * Part of test_kernel_access.c: the launch hook when ShellCore's pages come back
 * with their old bytes, when the PS5 refuses a step, when ShellCore is started
 * anew and when somebody else has the hook.
 *
 * The rule that every write to ShellCore is checked against (shell_written): the
 * pointer leads to our place only while the whole code is there, may run and
 * cannot be dropped. Only a page that is taken away by force breaks it, and then
 * the pointer is the first thing that is written. The code goes only into memory
 * that is locked already.
 */
#define SHELL_SIZE 0x200000u
#define SHELL_FRAME 0x1828c0u /* the same place in its page as on 13.00 */
#define SHELL_SLOT 0x1fbb00u
#define SHELL_CALLBACK 0x11190u
static uint8_t shell_file[SHELL_SIZE]; /* what the pages are read from */
static Module shell_module;
static uintptr_t shell_base;
static uint8_t *shell_bytes(uintptr_t offset) { return fake_memory(atomic_load(&fake_shell_pid), shell_base + offset); }
static uintptr_t shell_pointer(void)
{
    uintptr_t value;
    memcpy(&value, shell_bytes(SHELL_SLOT), 8);
    return value - shell_base;
}
static void shell_set(uintptr_t offset, uintptr_t to)
{
    to += shell_base;
    memcpy(shell_bytes(offset), &to, 8);
}
static int shell_whole(void) { return !memcmp(shell_bytes(SHELL_FRAME), expected_bridge, sizeof(expected_bridge)); }
static int shell_file_bytes(void) { return !memcmp(shell_bytes(SHELL_FRAME), shell_file + SHELL_FRAME, sizeof(hook_blob)); }

static atomic_int forced;           /* the pages were taken away by force */
static atomic_uint shell_writes, broken_rule;
static atomic_uintptr_t first_write; /* after a page was taken away */
static int drop_after_code, drop_after_pointer; /* take the code away as soon as that is written */
static void drop(uintptr_t offset, int force);
static void shell_written(uintptr_t address)
{
    uintptr_t at = address - shell_base, none = 0;
    atomic_fetch_add(&shell_writes, 1);
    atomic_compare_exchange_strong(&first_write, &none, at);
    int *now = at == SHELL_FRAME ? &drop_after_code : &drop_after_pointer;
    if (*now && (at == SHELL_FRAME || shell_pointer() == SHELL_FRAME + HOOK_LAUNCH))
    {
        --*now;
        atomic_store(&forced, 1);
        memcpy(shell_bytes(SHELL_FRAME), shell_file + SHELL_FRAME, sizeof(hook_blob));
    }
    int pid = atomic_load(&fake_shell_pid);
    if (at == SHELL_FRAME && !(fake_rights(pid, address) == 7 && fake_locked(pid, address)))
        atomic_fetch_add(&broken_rule, 1);
    if (!atomic_load(&forced) && shell_pointer() == SHELL_FRAME + HOOK_LAUNCH &&
        !(shell_whole() && fake_rights(pid, shell_base + SHELL_FRAME) == 7 && fake_locked(pid, shell_base + SHELL_FRAME) && fake_locked(pid, address)))
        atomic_fetch_add(&broken_rule, 1);
}
/* The kernel takes the page back when memory is short; a locked one stays. */
static void drop(uintptr_t offset, int force)
{
    uintptr_t page = offset & ~(uintptr_t)0x3fff;
    while (sdk_lock_within(1000))
        ;
    if (force || !fake_locked(atomic_load(&fake_shell_pid), shell_base + page))
    {
        atomic_store(&forced, 1);
        atomic_store(&first_write, 0);
        memcpy(shell_bytes(page), shell_file + page, 0x4000);
        shell_set(SHELL_SLOT, shell_pointer() == SHELL_CALLBACK || page == (SHELL_SLOT & ~0x3fffu) ? SHELL_CALLBACK : shell_pointer());
    }
    sdk_unlock();
}
/* ShellCore's callback in the firmware families: up to 10.60, 11.xx, from 12.00 on. */
static const unsigned char callback_10[] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x53, 0x48, 0x83, 0xec, 0x18,
                                            0x49, 0x89, 0xfc, 0xbf, 0x18, 0, 0, 0, 0x49, 0x89, 0xd6, 0x49, 0x89, 0xf5, 0xe8, 9, 9, 9, 9},
                           callback_11[] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x53, 0x50,
                                            0x49, 0x89, 0xfd, 0xbf, 0x18, 0, 0, 0, 0x49, 0x89, 0xd7, 0x49, 0x89, 0xf4, 0xe8, 9, 9, 9, 9, 9, 9, 9},
                           callback_12[] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x53, 0x48, 0x83, 0xec, 0x18,
                                            0x49, 0x89, 0xfd, 0xbf, 0x18, 0, 0, 0, 0x49, 0x89, 0xd6, 0x49, 0x89, 0xf4, 0xe8, 9, 9, 9, 9};
_Static_assert(sizeof(callback_10) == sizeof(callback_12) && sizeof(callback_11) == sizeof(callback_12), "one size");
static const unsigned char *shell_callback = callback_12;
/* A ShellCore as it is after the start of the console. */
static void shell_new(int pid, uintptr_t base)
{
    static const unsigned char table[] = {0x14, 0, 0, 0, 0, 0, 0, 0, 1, 'z', 'R', 0};
    while (sdk_lock_within(1000))
        ;
    if (!shell_file[1])
        for (size_t i = 0; i < SHELL_SIZE; i++)
            shell_file[i] = (uint8_t)(i * 7 % 251 + 1);
    memcpy(shell_file + SHELL_CALLBACK, shell_callback, sizeof(callback_12));
    memcpy(shell_file + SHELL_FRAME, table, sizeof(table));
    atomic_store(&fake_shell_pid, pid);
    shell_base = base;
    memcpy(shell_bytes(0), shell_file, SHELL_SIZE);
    shell_set(SHELL_SLOT, SHELL_CALLBACK);
    fake_shell_reset();
    shell_module = (Module){.mapbase = base, .mapsize = SHELL_SIZE, .eh_frame = base + SHELL_FRAME, .eh_frame_size = 0x40000};
    fake_shell_module(&shell_module);
    fake_shell_written = shell_written;
    atomic_store(&forced, 0);
    sdk_unlock();
}
/* The next payload knows nothing of the last one. */
static void payload_new(void)
{
    CHECK(!atomic_load(&active) && service < 0);
    shell = -1;
    bridge = slot = original = 0;
    memset(&module, 0, sizeof(module));
    memset(expected_bridge, 0, sizeof(expected_bridge));
    atomic_store(&hook_state, HOOK_OUT);
    atomic_store(&hook_repairs, 0);
    atomic_store(&hook_failures, 0);
    notified[0] = 0;
}
/* It ends without taking its hook out, as when it is killed. */
static void payload_killed(void)
{
    atomic_store(&active, 0);
    end_service();
    payload_new();
}
static EngineHook hook_now(void)
{
    EngineHook now;
    gt7_engine_hook(&now);
    return now;
}
static int hook_is(const char *state) { return !strcmp(hook_now().state, state); }
/* Within a second of the watch, and a bit. */
#define SOON(what)                                                         \
    do                                                                     \
    {                                                                      \
        for (double start_ = now(); !(what); __real_usleep(500))           \
            CHECK(now() - start_ < (atomic_load(&hurry) ? 1.5 : 3) && #what); \
    } while (0)
static void hook_is_in(void)
{
    CHECK(gt7_engine_ready() && gt7_engine_active() && hook_is("in") && hook_now().locked && !*hook_now().problem);
    CHECK(hook_now().address == shell_base + SHELL_FRAME && shell_pointer() == SHELL_FRAME + HOOK_LAUNCH && shell_whole());
    CHECK(fake_locked(shell, shell_base + SHELL_FRAME) && fake_locked(shell, shell_base + SHELL_SLOT));
}
static void hook_is_out(void) { CHECK(shell_pointer() == SHELL_CALLBACK && !gt7_engine_ready()); }

static void test_hook_lost(void)
{
    /* Everything the kernel may take, it takes: nothing is lost. */
    shell_new(SHELL_PID, 0x4000000);
    payload_new();
    CHECK(!gt7_engine_start());
    hook_is_in();
    for (uintptr_t page = 0; page < SHELL_SIZE; page += 0x4000)
        drop(page, 0);
    __real_usleep(300000);
    hook_is_in();
    CHECK(!hook_now().repairs);
    /* By force: the pointer comes back first, then the hook goes in again. */
    static const char dropped[] = "ShellCore had dropped the code";
    unsigned heard = atomic_load(&hook_notices);
    int lines = logged(dropped);
    for (unsigned i = 1; i <= 3; i++)
    {
        drop(SHELL_FRAME, 1);
        SOON(hook_now().repairs == i);
        CHECK(atomic_load(&first_write) == SHELL_SLOT);
        hook_is_in();
        launch_is_patched();
    }
    SOON(logged(dropped) == lines + 3); /* the line comes after the number */
    /* The page of the pointer: GT7 would start unchanged, nothing breaks. */
    drop(SHELL_SLOT, 1);
    SOON(hook_now().repairs == 4);
    hook_is_in();
    SOON(logged("pointer was back at the callback") == 1);
    /* An empty page. */
    CHECK(!sdk_lock());
    memset(shell_bytes(SHELL_FRAME & ~0x3fffu), 0, 0x4000);
    atomic_store(&first_write, 0);
    sdk_unlock();
    SOON(hook_now().repairs == 5);
    CHECK(atomic_load(&first_write) == SHELL_SLOT);
    /* A start from the page looks at once. */
    drop(SHELL_FRAME, 1);
    CHECK(!gt7_engine_start());
    hook_is_in();
    CHECK(atomic_load(&hook_notices) == heard); /* repaired: only a line in the log */
    /* Lost while stop runs, and just before it. */
    for (int i = 0; i < 20; i++)
    {
        drop(SHELL_FRAME, 1);
        if (i % 2)
            __real_usleep(700 * i);
        CHECK(!gt7_engine_stop() && !gt7_engine_active());
        hook_is_out();
        __real_usleep(30000);
        hook_is_out(); /* nobody puts it in again */
        CHECK(!gt7_engine_start());
        hook_is_in();
    }
    CHECK(!gt7_engine_stop());
    /* Lost right after the code, or right after the pointer: seen in the same start. */
    shell_new(SHELL_PID, 0x4000000);
    payload_new();
    drop_after_code = drop_after_pointer = 1;
    CHECK(!gt7_engine_start());
    hook_is_in();
    CHECK(!drop_after_code && !drop_after_pointer && !hook_now().repairs);
    CHECK(logged("code not written") == 1 && logged("code lost at once") == 1 && !gt7_engine_stop());
}

/* What an earlier payload left. */
static void leave_hook(void)
{
    shell_new(SHELL_PID, 0x4000000);
    payload_new();
    CHECK(!gt7_engine_start());
    payload_killed();
    CHECK(shell_pointer() == SHELL_FRAME + HOOK_LAUNCH);
}
static void test_hook_left(void)
{
    /* Whole: the same code as GT7Patcher 0.41 has. */
    leave_hook();
    CHECK(!gt7_engine_start() && !hook_now().repairs);
    hook_is_in();
    CHECK(logged("an earlier payload left its pointer") == 1);
    payload_killed();
    /* Lost. */
    drop(SHELL_FRAME, 1);
    CHECK(!gt7_engine_start() && atomic_load(&first_write) == SHELL_SLOT);
    hook_is_in();
    CHECK(logged("an earlier payload left a pointer to a lost hook") == 1);
    CHECK(!gt7_engine_stop());
    /* A stopped payload leaves its code, and no pointer. */
    payload_new();
    CHECK(!gt7_engine_start());
    hook_is_in();
    CHECK(!gt7_engine_stop());

    /* Somebody else's: nothing is written. Their code at our place, their pointer
     * elsewhere, two pointers, and the callback in the code of ours is another. */
    for (int i = 0; i < 4; i++)
    {
        leave_hook();
        if (i == 0)
            shell_bytes(SHELL_FRAME)[HOOK_LAUNCH + 1] ^= 0x55;
        if (i == 1)
            shell_set(SHELL_SLOT, 0x20000);
        if (i == 2)
            shell_set(SHELL_SLOT + 16, SHELL_FRAME + HOOK_LAUNCH);
        if (i == 3)
            shell_set(SHELL_FRAME + HOOK_IMPORTS, 0x20000);
        unsigned writes_before = atomic_load(&shell_writes);
        uintptr_t before = shell_pointer();
        CHECK(gt7_engine_start() == ENGINE_OTHER && !gt7_engine_active() && !gt7_engine_ready() && service < 0);
        CHECK(!gt7_engine_rescue());
        CHECK(atomic_load(&shell_writes) == writes_before && shell_pointer() == before);
        CHECK(!gt7_engine_stop());
        payload_new();
    }

    /* Another engine has the port. Its hook stays while it is whole. */
    leave_hook();
    int other = open_service();
    CHECK(other >= 0);
    unsigned writes_before = atomic_load(&shell_writes);
    CHECK(gt7_engine_start() == ENGINE_OTHER && !gt7_engine_rescue() && atomic_load(&shell_writes) == writes_before);
    drop(SHELL_FRAME, 1);
    atomic_store(&fake_no_kstuff, 1); /* also without the lock */
    CHECK(!gt7_engine_rescue());
    hook_is_out();
    CHECK(atomic_load(&shell_writes) == writes_before + 1 && shell_file_bytes());
    atomic_store(&fake_no_kstuff, 0);
    shell_set(SHELL_SLOT, SHELL_FRAME + HOOK_LAUNCH);
    atomic_store(&fake_writes, 0);
    atomic_store(&fake_write_fails_from, 1);
    CHECK(gt7_engine_rescue() == -1);
    atomic_store(&fake_write_fails_from, 0);
    CHECK(!gt7_engine_rescue());
    hook_is_out();
    close(other);
    payload_new();
    CHECK(!gt7_engine_start());
    hook_is_in();
}

/* The steps of the way in: rights, locking, code, pointer. */
enum
{
    STEP_RIGHTS,
    STEP_LOCK,
    STEP_KSTUFF,
    STEP_CODE,
    STEP_POINTER,
    STEPS
};
static void refuse_step(int step, int always)
{
    atomic_store(&fake_writes, 0);
    switch (step)
    {
    case STEP_RIGHTS: atomic_store(&fake_walks_fail, always ? -1 : 7); break;
    case STEP_LOCK: atomic_store(&fake_locks_fail, always ? -1 : 1); break;
    case STEP_KSTUFF: atomic_store(&fake_no_kstuff, 1); break;
    case STEP_CODE: atomic_store(always ? &fake_write_fails_from : &fake_write_fails, 1); break;
    case STEP_POINTER: atomic_store(&fake_write_fails, 2); break;
    }
}
static void refuse_nothing(void)
{
    atomic_store(&fake_walks_fail, 0);
    atomic_store(&fake_locks_fail, 0);
    atomic_store(&fake_no_kstuff, 0);
    atomic_store(&fake_write_fails, 0);
    atomic_store(&fake_write_fails_from, 0);
}
static void test_hook_refused(void)
{
    for (int step = 0; step < STEPS; step++)
    {
        CHECK(!gt7_engine_stop());
        shell_new(SHELL_PID, 0x4000000);
        payload_new();
        if (step != STEP_KSTUFF)
        {
            /* Once: the second try is right behind it. */
            refuse_step(step, 0);
            CHECK(!gt7_engine_start());
            hook_is_in();
            refuse_nothing();
            CHECK(!gt7_engine_stop());
            shell_new(SHELL_PID, 0x4000000);
            payload_new();
        }
        if (step == STEP_POINTER)
            continue; /* always is STEP_CODE */
        /* Always: no pointer, the page says why, the player hears it once. */
        unsigned heard = atomic_load(&hook_notices);
        refuse_step(step, 1);
        CHECK(gt7_engine_start() == ENGINE_REFUSED && gt7_engine_active() && hook_is("out"));
        hook_is_out();
        CHECK(!strcmp(hook_now().problem, step == STEP_KSTUFF ? kstuff_silent : step_refused) && !hook_now().address && !hook_now().locked);
        __real_usleep(1500000);
        hook_is_out();
        CHECK(atomic_load(&hook_notices) == heard && hook_is("out")); /* gt7_engine_start's caller has said it */
        CHECK(launch(start_game()) == 1); /* the service is there all the same */
        /* It works again. */
        refuse_nothing();
        for (double start = now(); !gt7_engine_ready(); __real_usleep(1000))
            CHECK(now() - start < 5);
        hook_is_in();
        SOON(strstr(notified, "The launch hook is in"));
        CHECK(!hook_now().repairs);

        /* The same when the hook is lost in between. */
        heard = atomic_load(&hook_notices);
        if (step == STEP_CODE)
        {
            /* The pointer cannot be taken back: the one case that is dangerous. */
            refuse_step(step, 1);
            drop(SHELL_FRAME, 1);
            SOON(hook_is("stuck") && *hook_now().problem);
            CHECK(!strcmp(hook_now().problem, do_not_start) && !gt7_engine_ready() && gt7_engine_start() == ENGINE_REFUSED);
            SOON(strstr(notified, "start no game, no app and no payload"));
            CHECK(gt7_engine_stop() == -1 && gt7_engine_active());
            CHECK(atomic_load(&hook_notices) == heard + 1);
            refuse_nothing();
            SOON(gt7_engine_ready());
        }
        else
        {
            if (step == STEP_RIGHTS)
                fake_shell_reset();
            refuse_step(step, 1);
            drop(SHELL_FRAME, 1);
            SOON(shell_pointer() == SHELL_CALLBACK);
            CHECK(atomic_load(&first_write) == SHELL_SLOT);
            for (double start = now(); atomic_load(&hook_notices) == heard; __real_usleep(1000))
                CHECK(now() - start < 5);
            CHECK(strstr(notified, "The launch hook is not in"));
            hook_is_out();
            refuse_nothing();
            for (double start = now(); !gt7_engine_ready(); __real_usleep(1000))
                CHECK(now() - start < 5);
        }
        hook_is_in();
        SOON(strstr(notified, "The launch hook is in"));
    }
    /* The lock is there, and kstuff brings the result of another call: asked once more. */
    static const char refused[] = "memory not locked";
    for (int noise = 1; noise <= 4; noise += 3)
    {
        CHECK(!gt7_engine_stop());
        shell_new(SHELL_PID, 0x4000000);
        payload_new();
        int lines = logged(refused), calls = atomic_load(&fake_lock_calls);
        atomic_store(&fake_lock_noise, noise);
        CHECK(!gt7_engine_start());
        hook_is_in();
        /* 1: three calls for two pages. 4: two tries end after two calls each, the third needs two. */
        CHECK(logged(refused) == lines + (noise > 1) && atomic_load(&fake_lock_calls) == calls + (noise > 1 ? 6 : 3));
    }
    /* A real refusal is not asked again. */
    CHECK(!gt7_engine_stop());
    int calls = atomic_load(&fake_lock_calls);
    atomic_store(&fake_locks_fail, 1);
    CHECK(!gt7_engine_start() && atomic_load(&fake_lock_calls) == calls + 3);
    hook_is_in();
}
/* ShellCore's function for the icon could not be put back. */
static void test_hook_damaged(void)
{
    static const char icon[] = "Setting up the home-screen icon went wrong. Restart the PS5";
    CHECK(!hook_now().damaged && !*hook_now().problem);
    damaged = 1;
    CHECK(hook_now().damaged && !strcmp(hook_now().problem, icon) && hook_is("in") && !gt7_engine_ready());
    CHECK(gt7_engine_start() == ENGINE_FAILED && !gt7_engine_stop());
    CHECK(!strcmp(hook_now().problem, icon) && gt7_engine_start() == ENGINE_FAILED);
    damaged = 0;
    CHECK(!*hook_now().problem && !gt7_engine_start());
    hook_is_in();
}

static void test_hook_shell(void)
{
    unsigned repairs = hook_now().repairs, writes_before = atomic_load(&shell_writes);
    /* No answer for a moment is not "gone". */
    atomic_store(&fake_shell_silent, 1);
    __real_usleep(500000);
    CHECK(atomic_load(&shell_writes) == writes_before && hook_is("in") && gt7_engine_ready());
    atomic_store(&fake_shell_silent, 0);
    __real_usleep(200000);
    hook_is_in();
    CHECK(hook_now().repairs == repairs && atomic_load(&shell_writes) == writes_before);
    /* For long: said, and in again when it answers. */
    atomic_store(&fake_shell_silent, 1);
    for (double start = now(); gt7_engine_ready(); __real_usleep(1000))
        CHECK(now() - start < 5);
    CHECK(gt7_engine_stop() == -1 && gt7_engine_active()); /* what cannot be seen is not left behind */
    for (double start = now(); strcmp(hook_now().problem, shell_silent); __real_usleep(1000))
        CHECK(now() - start < 5);
    atomic_store(&fake_shell_silent, 0);
    for (double start = now(); !gt7_engine_ready(); __real_usleep(1000))
        CHECK(now() - start < 6);
    hook_is_in();
    /* ShellCore is started anew, at another address; for a while there is none. */
    repairs = hook_now().repairs;
    atomic_store(&fake_shell_pid, 0);
    __real_usleep(300000);
    shell_new(SHELL_PID + 1, 0x5000000);
    for (double start = now(); !gt7_engine_ready() || hook_now().address != 0x5000000 + SHELL_FRAME; __real_usleep(1000))
        CHECK(now() - start < 5);
    hook_is_in();
    CHECK(hook_now().repairs == repairs + 1);
    SOON(logged("ShellCore was started anew"));
    launch_is_patched();
    /* And while stop looks. */
    shell_new(SHELL_PID + 2, 0x6000000);
    writes_before = atomic_load(&shell_writes);
    CHECK(!pthread_mutex_lock(&hook_lock)); /* before the watch sees it */
    pthread_mutex_unlock(&hook_lock);
    CHECK(!gt7_engine_stop());
    hook_is_out();
    /* Silent from the start: it goes on trying. */
    shell_new(SHELL_PID, 0x4000000);
    payload_new();
    atomic_store(&fake_shell_silent, 1);
    CHECK(gt7_engine_start() == ENGINE_REFUSED && gt7_engine_active() && !strcmp(hook_now().problem, shell_silent));
    atomic_store(&fake_shell_silent, 0);
    for (double start = now(); !gt7_engine_ready(); __real_usleep(1000))
        CHECK(now() - start < 5);
    hook_is_in();
    /* A ShellCore that is not known: nothing to wait for. */
    CHECK(!gt7_engine_stop());
    shell_new(SHELL_PID, 0x4000000);
    payload_new();
    shell_bytes(SHELL_CALLBACK)[0] ^= 0x55;
    CHECK(gt7_engine_start() == ENGINE_FAILED && !gt7_engine_active());
    shell_new(SHELL_PID, 0x4000000);
    CHECK(!gt7_engine_start());
    hook_is_in();
}

/* Another payload takes the pointer while we run. */
static void test_hook_foreign(void)
{
    unsigned heard = atomic_load(&hook_notices);
    shell_set(SHELL_SLOT, 0x20000);
    SOON(hook_is("foreign"));
    CHECK(!strcmp(hook_now().problem, other_engine) && !gt7_engine_ready() && gt7_engine_start() == ENGINE_REFUSED);
    /* They may go on to our code: it is kept whole, their pointer is left alone. */
    drop(SHELL_FRAME, 1);
    SOON(shell_whole());
    for (double start = now(); atomic_load(&hook_notices) == heard; __real_usleep(1000))
        CHECK(now() - start < 5);
    CHECK(strstr(notified, "Something else handles") && shell_pointer() == 0x20000);
    CHECK(!gt7_engine_stop() && shell_pointer() == 0x20000 && shell_whole());
    CHECK(gt7_engine_start() == ENGINE_OTHER && shell_pointer() == 0x20000);
    /* They leave. */
    shell_set(SHELL_SLOT, SHELL_CALLBACK);
    CHECK(!gt7_engine_start());
    shell_set(SHELL_SLOT, 0x20000);
    SOON(hook_is("foreign"));
    shell_set(SHELL_SLOT, SHELL_FRAME + HOOK_LAUNCH);
    SOON(gt7_engine_ready());
    hook_is_in();
    /* Their code is at our place, and their pointer leads into it at another entry. */
    unsigned char theirs[sizeof(hook_blob)];
    memset(theirs, 0x90, sizeof(theirs));
    CHECK(!pthread_mutex_lock(&hook_lock));
    memcpy(shell_bytes(SHELL_FRAME), theirs, sizeof(theirs));
    shell_set(SHELL_SLOT, SHELL_FRAME + 0x40);
    pthread_mutex_unlock(&hook_lock);
    SOON(hook_is("foreign"));
    __real_usleep(300000);
    CHECK(!memcmp(shell_bytes(SHELL_FRAME), theirs, sizeof(theirs)));
    CHECK(!gt7_engine_stop() && shell_pointer() == SHELL_FRAME + 0x40 && !memcmp(shell_bytes(SHELL_FRAME), theirs, sizeof(theirs)));
    shell_set(SHELL_SLOT, SHELL_CALLBACK);
    CHECK(!gt7_engine_start());
    hook_is_in();
}

/* Pages lost at any moment, beside the page's questions, launches, stop and start. */
static void test_hook_noise(void)
{
    pthread_t asks;
    atomic_store(&asked, 0);
    atomic_store(&asking, 2);
    CHECK(!pthread_create(&asks, NULL, asking_thread, NULL));
    for (int i = 0; i < 60; i++)
    {
        __real_usleep((unsigned)(i * 1777 % 20000));
        drop(i % 5 ? SHELL_FRAME : SHELL_SLOT, 1);
        if (i % 7 == 3)
            CHECK(launch(start_game()) == 1 && image_hash() == clean_launch);
        if (i % 9 == 4)
        {
            CHECK(!gt7_engine_stop());
            hook_is_out();
            CHECK(!gt7_engine_start());
        }
    }
    SOON(gt7_engine_ready() && shell_whole() && shell_pointer() == SHELL_FRAME + HOOK_LAUNCH);
    atomic_store(&asking, 0);
    pthread_join(asks, NULL);
    CHECK(asked);
    printf("launch hook: ok, beside %u questions\n", asked);
}

/* GT7's own code gets its old bytes back: said once for each start. */
static void test_places(void)
{
    static const char gone[] = "a patch is gone";
    int lines = logged(gone);
    for (int i = 0; i < 2; i++)
    {
        launch_is_patched();
        CHECK(places.count > 100 && places.count < PATCH_PLAN_MAX_OPERATIONS);
        for (unsigned j = 0; j < places.count && i; j++)
            memcpy(fake_memory(1, GAME_BASE + places.place[j].address), places.place[j].old, places.place[j].size);
        for (double start = now(); now() - start < 7 && logged(gone) < lines + i;)
            __real_usleep(10000);
        CHECK(logged(gone) == lines + i);
    }
    __real_usleep(3500000);
    CHECK(logged(gone) == lines + 1);
}

/* What a player's ShellCore of 14.40 holds: the place there and the first bytes of six functions. The last one is taken
 * for the callback: the only one that fits a signature, and 13.00 has its callback at 0x6f1190. */
static const struct
{
    uintptr_t there;
    unsigned char bytes[48];
} shell_1440[] = {
    {0x13c0, {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x53, 0x50, 0x49, 0x89, 0xfc, 0xbf, 0x18, 0x00, 0x00, 0x00, 0x49, 0x89, 0xd5, 0x49, 0x89, 0xf6, 0xe8, 0x5f, 0xb5, 0x97, 0x01, 0xbf, 0x18, 0x00, 0x00, 0x00, 0x48, 0xc7, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc7, 0x40, 0x08}},
    {0x8c50, {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x53, 0x50, 0x49, 0x89, 0xff, 0xbf, 0x10, 0x00, 0x00, 0x00, 0x49, 0x89, 0xd5, 0x49, 0x89, 0xf4, 0xe8, 0xcf, 0x3c, 0x97, 0x01, 0xbf, 0x18, 0x00, 0x00, 0x00, 0x49, 0x89, 0xc6, 0x48, 0xc7, 0x40, 0x08, 0x00, 0x00, 0x00}},
    {0x6d640, {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x53, 0x50, 0x49, 0x89, 0xfc, 0xbf, 0x18, 0x00, 0x00, 0x00, 0x49, 0x89, 0xd5, 0x49, 0x89, 0xf6, 0xe8, 0xdf, 0xf2, 0x90, 0x01, 0xbf, 0x18, 0x00, 0x00, 0x00, 0x48, 0xc7, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc7, 0x40, 0x08}},
    {0x47f2a0, {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x53, 0x50, 0x49, 0x89, 0xfd, 0xbf, 0x10, 0x00, 0x00, 0x00, 0x49, 0x89, 0xd6, 0x49, 0x89, 0xf7, 0xe8, 0x7f, 0xd6, 0x4f, 0x01, 0xbf, 0x18, 0x00, 0x00, 0x00, 0x49, 0x89, 0xc4, 0x48, 0xc7, 0x40, 0x08, 0x00, 0x00, 0x00}},
    {0x5a5da0, {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x53, 0x50, 0x49, 0x89, 0xfd, 0xbf, 0x10, 0x00, 0x00, 0x00, 0x49, 0x89, 0xd6, 0x49, 0x89, 0xf7, 0xe8, 0x7f, 0x6b, 0x3d, 0x01, 0xbf, 0x18, 0x00, 0x00, 0x00, 0x49, 0x89, 0xc4, 0x48, 0xc7, 0x40, 0x08, 0x00, 0x00, 0x00}},
    {0x6f46c0, {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x53, 0x48, 0x83, 0xec, 0x18, 0x49, 0x89, 0xff, 0xbf, 0x18, 0x00, 0x00, 0x00, 0x49, 0x89, 0xd6, 0x49, 0x89, 0xf5, 0xe8, 0x5c, 0x82, 0x28, 0x01, 0xbf, 0x18, 0x00, 0x00, 0x00, 0x49, 0x89, 0xc4, 0x48, 0xb9, 0xff, 0xff}}};
/* That ShellCore: the last function at SHELL_CALLBACK, the others before it, each with its pointer. */
static void shell_new_1440(void)
{
    shell_new(SHELL_PID, 0x4000000);
    for (unsigned i = 0; i < 5; i++)
    {
        memcpy(shell_bytes(0x1000 + i * 0x1000), shell_1440[i].bytes, 48);
        shell_set(SHELL_SLOT + 0x100 + i * 8, 0x1000 + i * 0x1000);
    }
    memcpy(shell_bytes(SHELL_CALLBACK), shell_1440[5].bytes, 48);
    payload_new();
    atomic_store(&shell_writes, 0);
    atomic_store(&hook_matches, -1);
    atomic_store(&hook_older, -1);
    hook_described = 0;
    CHECK(!unlink(DATA_DIR "/startup.log"));
}
static int found(int matches, int older, int pointers)
{
    EngineHook now = hook_now();
    return now.matches == matches && now.older == older && now.pointers == pointers;
}
/* Nothing taken, nothing written, and the player is told. */
static void hook_is_not_found(void)
{
    CHECK(gt7_engine_start() == ENGINE_FAILED && !gt7_engine_active() && !atomic_load(&shell_writes) && shell_pointer() == SHELL_CALLBACK);
    CHECK(!strcmp(atomic_load(&hook_problem), not_found));
}
static void test_hook_1440(void)
{
    static const char older[] = "Hook: fits 4.00-10.00 0x11190 pointers=1 bytes 554889e541574156 41554154534883ec 184989ffbf180000 004989d64989f5e8 5c822801bf180000 004989c448b9ffff\n",
                      newer[] = "Hook: fits 12.00+ 0x30000 pointers=0 bytes 554889e541574156 ";
    static const uint32_t versions[] = {0x14000000, 0x14100000, 0x14200000, 0x14220000, 0x14230000, 0x14400005, 0x14420000};
    /* The five others do not fit any signature. */
    for (unsigned i = 0; i < 5; i++)
        CHECK(!signature_fits(&signature_10, shell_1440[i].bytes) && !signature_fits(&signature_11, shell_1440[i].bytes) && !signature_fits(&signature_12, shell_1440[i].bytes));
    for (unsigned i = 0; i < sizeof(versions) / sizeof(versions[0]); i++)
    {
        fake_firmware = versions[i];
        shell_new_1440();
        CHECK(!gt7_engine_start() && found(1, 1, 1));
        hook_is_in();
        CHECK(logged(older) == 1 && logged("Hook: fits") == 1 && !logged("Hook: candidate 0x") && logged("Bridge: using 4.00-10.00 and 12.00+ signatures") == 1);
        launch_is_patched();
        CHECK(!gt7_engine_stop());
        hook_is_out();
    }
    /* A function with the other signature beside it, wherever it is: nobody can tell. The report has both first, then the five. */
    shell_new_1440();
    memcpy(shell_bytes(0x30000), callback_12, sizeof(callback_12));
    hook_is_not_found();
    CHECK(found(2, 1, 0) && logged(older) == 1 && logged(newer) == 1 && logged("Hook: fits") == 2 && logged("Hook: candidate 0x") == 5);
    CHECK(logged("Hook: ShellCore size=0x200000") == 1 && logged("Hook: candidates looked at: 5 ") == 1);
    /* Once is enough, as long as the answer is the same. */
    hook_is_not_found();
    CHECK(logged("Hook: fits") == 2 && logged("Hook: candidate 0x") == 5);
    /* The same signature twice, the second one before the callback. */
    shell_new_1440();
    memcpy(shell_bytes(0x9000), callback_10, sizeof(callback_10));
    shell_set(SHELL_SLOT + 0x200, 0x9000);
    hook_is_not_found();
    CHECK(found(2, 2, 0) && logged("Hook: fits 4.00-10.00 0x9000 pointers=1 ") == 1 && logged(older) == 1 && logged("Hook: candidate 0x") == 5);
    /* Two pointers to it. */
    shell_new_1440();
    shell_set(SHELL_SLOT + 0x200, SHELL_CALLBACK);
    hook_is_not_found();
    CHECK(found(1, 1, 2) && logged("Hook: fits 4.00-10.00 0x11190 pointers=2 ") == 1 && logged("Hook: candidate 0x") == 5);
    /* No pointer: somebody else may have it. */
    shell_new_1440();
    shell_set(SHELL_SLOT, 0x20000);
    CHECK(gt7_engine_start() == ENGINE_OTHER && !gt7_engine_active() && !atomic_load(&shell_writes) && found(1, 1, 0));
    CHECK(logged("Hook: fits 4.00-10.00 0x11190 pointers=0 ") == 1);
    /* It fits neither, and there are more of the others than the report has room for. */
    shell_new_1440();
    shell_bytes(SHELL_CALLBACK)[30] ^= 1; /* mov r12, rsi, as from 12.00 on, but with the first argument in r15 */
    hook_is_not_found();
    CHECK(found(0, 0, 0) && !logged("Hook: fits") && logged("Hook: candidate 0x") == 6);
    /* Seven fit: all counted, five shown. */
    shell_new_1440();
    for (unsigned i = 0; i < 6; i++)
        memcpy(shell_bytes(0x40000 + i * 0x1000), callback_10, sizeof(callback_10));
    hook_is_not_found();
    CHECK(found(7, 7, 0) && logged("Hook: fits") == 5 && logged(older) == 1);
    /* Below 14.00 this ShellCore is what it was: not known from 12.00 on and on 11.xx, and one kind counts. */
    static const uint32_t below[] = {0x11000000, 0x11600000, 0x12000000, 0x13000000, 0x13600000};
    for (unsigned i = 0; i < sizeof(below) / sizeof(below[0]); i++)
    {
        fake_firmware = below[i];
        shell_new_1440();
        hook_is_not_found();
        CHECK(found(0, -1, 0) && !logged("Hook: fits") && logged("Hook: candidate 0x") == 6 && logged("Hook: candidate 0x11190 ") == 1 && !logged("and 12.00+"));
    }
    /* And with both signatures the one of the firmware is taken, as before. */
    for (unsigned i = 0; i < 2; i++)
    {
        fake_firmware = i ? 0x13600000 : 0x10000000;
        shell_new_1440();
        if (i)
        {
            memcpy(shell_bytes(0x30000), shell_1440[5].bytes, 48);
            memcpy(shell_bytes(SHELL_CALLBACK), callback_12, sizeof(callback_12));
        }
        else
            memcpy(shell_bytes(0x30000), callback_12, sizeof(callback_12));
        CHECK(!gt7_engine_start() && found(1, -1, 1) && !logged("Hook: fits"));
        hook_is_in();
        CHECK(!gt7_engine_stop());
    }
}
/* The callback is looked for by its bytes: in with the ones of the firmware, and out, with nothing written and a clear
 * word, with any others. */
static void test_hook_firmware(void)
{
    static const struct
    {
        uint32_t version;
        const unsigned char *callback;
    } firmwares[] = {{0x06000000, callback_10}, {0x09600000, callback_10}, {0x10600000, callback_10}, {0x11000000, callback_11}, {0x11600000, callback_11},
                     {0x12000000, callback_12}, {0x13600000, callback_12}, {0x14000000, callback_12}, {0x14100000, callback_12}, {0x14230000, callback_12}};
    for (unsigned i = 0; i < 3 * sizeof(firmwares) / sizeof(firmwares[0]); i++)
    {
        const unsigned char *fits = firmwares[i / 3].callback, *all[] = {callback_10, callback_11, callback_12};
        fake_firmware = firmwares[i / 3].version;
        shell_callback = all[i % 3];
        shell_new(SHELL_PID, 0x4000000);
        payload_new();
        atomic_store(&shell_writes, 0);
        int started = gt7_engine_start();
        int both = fake_firmware >= 0x14000000; /* the bytes of 4.00-10.00 count there, too */
        if (shell_callback == fits || (both && shell_callback == callback_10))
        {
            CHECK(!started && hook_now().matches == 1 && hook_now().older == (both ? shell_callback == callback_10 : -1) && hook_now().pointers == 1);
            hook_is_in();
            launch_is_patched();
            CHECK(!gt7_engine_stop());
        }
        else
        {
            CHECK(started == ENGINE_FAILED && !atomic_load(&shell_writes) && !hook_now().matches && !gt7_engine_active());
            CHECK(!strcmp(atomic_load(&hook_problem), "The launch hook could not be set up on this firmware"));
            /* What is there instead goes into the log, once. */
            CHECK(logged("Hook: candidate 0x11190 pointers=1 bytes 554889e541574156 ") == 1 && logged("Hook: ShellCore size=0x200000 table=0x1828c0 size=0x40000") == 1);
        }
        hook_is_out();
    }
    /* The callback's bytes in two places: nobody can tell which it is. Not somebody else's hook, and nothing is written. */
    fake_firmware = 0x13000000;
    shell_callback = callback_12;
    shell_new(SHELL_PID, 0x4000000);
    memcpy(shell_bytes(SHELL_CALLBACK + 0x1000), callback_12, sizeof(callback_12));
    payload_new();
    atomic_store(&shell_writes, 0);
    CHECK(gt7_engine_start() == ENGINE_FAILED && hook_now().matches == 2 && !atomic_load(&shell_writes) && !gt7_engine_active());
    /* The icon: on 14.x not by itself, on an unknown one not at all, and either way nothing is touched. */
    atomic_store(&shell_writes, 0);
    fake_firmware = 0x14100000;
    CHECK(gt7_install_icon(0) == 1 && gt7_firmware_known());
    fake_firmware = 0x14300000;
    CHECK(gt7_install_icon(0) == -1 && gt7_install_icon(1) == -1 && !gt7_firmware_known());
    CHECK(!atomic_load(&shell_writes) && !logged("Icon: loading") && !logged("Icon: previous"));
    fake_firmware = 0x13000000;
    shell_callback = callback_12;
}

static void test_hook(void)
{
    atomic_store(&hurry, 1);
    CHECK(!gt7_engine_stop());
    /* Why the engine is not started, as long as it is so. */
    CHECK(!system("mkdir -p build/overlay/data/homebrew/backports/PPSA01317 && echo old > build/overlay/data/homebrew/backports/PPSA01317/eboot.bin"));
    CHECK(overlay_look(title_id(), OVERLAY_START) && !strcmp(hook_now().problem, OVERLAY_CHANGED("internal drive")));
    CHECK(!system("rm -rf build/overlay") && !*hook_now().problem);
    test_hook_firmware();
    test_hook_1440();
    fake_firmware = 0x13000000;
    test_hook_lost();
    test_hook_left();
    test_hook_refused();
    test_hook_damaged();
    test_hook_shell();
    test_hook_foreign();
    test_hook_noise();
    test_places();
    atomic_store(&hurry, 0);
    CHECK(!atomic_load(&broken_rule) && !atomic_load(&fake_overlaps) && !atomic_load(&fake_bad_rights) && !damaged);
}
