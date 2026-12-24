/* SPDX-License-Identifier: GPL-3.0-only
 * The automatic start: when "you can start GT7" is said, and what a payload
 * that was stopped still does (nothing). Time does not pass here: usleep
 * counts, and things happen at a given count. */
#include "startup.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

static int now, stops_at, game_until, copied_at, copy_result;
static int engine, refused_until, engine_at, engine_starts, saves, saves_at, told, told_at, told_copied;

int __wrap_usleep(useconds_t t);
int __wrap_usleep(useconds_t t)
{
    (void)t;
    assert(++now < 100000);
    return 0;
}
static int stopping(void) { return stops_at && now >= stops_at; }
static int game_running(void) { return now == 500 ? -1 : now < game_until; }
static int engine_active(void) { return engine; }
static int engine_ready(void) { return engine && now >= refused_until; }
static int start_engine(void)
{
    assert(!stopping() && !game_running());
    engine = 1;
    engine_at = now;
    engine_starts++;
    return engine_ready() ? 0 : -1;
}
static void start_saves(void)
{
    saves++;
    saves_at = now;
}
static int copied(char *why, size_t len)
{
    assert(saves);
    snprintf(why, len, "%s", copy_result < 0 ? "a reason" : "");
    return copied_at && now >= copied_at ? copy_result : 0;
}
static void waiting(void) {}
static void ready(int result, const char *why)
{
    assert(engine_ready() && (result >= 0 || !strcmp(why, "a reason")));
    told++;
    told_at = now;
    told_copied = result;
}
static void run(int automatic, int game)
{
    static const StartupCalls calls = {stopping, game_running, engine_ready, engine_active, start_engine, start_saves, copied, waiting, ready};
    now = engine = engine_at = engine_starts = saves = told = told_at = told_copied = 0;
    startup_run(&calls, automatic, game);
    assert(saves == 1 && !saves_at);
}

int main(void)
{
    /* GT7 closed: the hook at once, the word only after the copies. */
    copied_at = 70, copy_result = 1;
    run(1, 0);
    assert(engine_starts == 1 && !engine_at && told == 1 && told_at == 70 && told_copied == 1);
    /* No copy: said as it is. One that never ends: not for ever. */
    copy_result = -1;
    run(1, 0);
    assert(told == 1 && told_at == 70 && told_copied == -1);
    copied_at = 0;
    run(1, 0);
    assert(told == 1 && told_at >= 600 && told_copied == 0);
    /* Loaded while GT7 runs. */
    game_until = 1000, copied_at = 1100, copy_result = 1;
    run(1, 1);
    assert(engine_starts == 1 && engine_at >= 1000 && engine_at < 1010 && told == 1 && told_at == 1100);
    /* Stopped before GT7 was closed: no engine from this one, and it ends. */
    stops_at = 500;
    run(1, 1);
    assert(!engine_starts && !told && now < 510);
    /* Stopped at the start, and during the copies. */
    game_until = 0;
    for (stops_at = 1; stops_at < 600; stops_at += 100)
    {
        run(1, 0);
        assert(!told && now <= stops_at);
    }
    stops_at = 0;
    /* The PS5 lets the hook in later: the word comes then, or never when it is stopped. */
    refused_until = 300, copied_at = 70;
    run(1, 0);
    assert(engine_starts == 1 && told == 1 && told_at == 300);
    stops_at = 200;
    run(1, 0);
    assert(!told && now <= 200);
    stops_at = refused_until = 0;
    /* Unknown whether GT7 runs, or not wanted. */
    run(1, -1);
    assert(!engine_starts && !told);
    run(0, 0);
    assert(!engine_starts && !told);
    puts("startup: ok");
    return 0;
}
