/* SPDX-License-Identifier: GPL-3.0-only
 * The order of an automatic start: launch hook, copies of the online saves,
 * and only then "you can start GT7". */
#pragma once
#include <stddef.h>

typedef struct
{
    int (*stopping)(void);
    int (*game_running)(void); /* 1 yes, 0 no, -1 unknown */
    int (*engine_ready)(void);
    int (*engine_active)(void); /* started, and still trying when it is not ready */
    int (*start_engine)(void);
    void (*start_saves)(void);
    int (*copied)(char *why, size_t len); /* career_online_copied */
    void (*waiting)(void);                /* told before the wait for the copies */
    void (*ready)(int copied, const char *why);
} StartupCalls;

/* game: what game_running said at the payload's start; the engine starts at
 * once only when that was 0. automatic: start the engine at all. */
void startup_run(const StartupCalls *calls, int automatic, int game);
