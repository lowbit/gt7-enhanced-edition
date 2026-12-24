/* SPDX-License-Identifier: GPL-3.0-only */
#include "startup.h"

#include <unistd.h>

#ifndef STARTUP_TENTH
#define STARTUP_TENTH 100000u
#endif
#define COPY_WAIT 600 /* tenths of a second */

void startup_run(const StartupCalls *calls, int automatic, int game)
{
    if (automatic && !game && !calls->stopping())
        calls->start_engine();
    calls->start_saves();
    if (!automatic)
        return;
    /* Patches go in only at launch, so a GT7 started while the engine is down
     * would run unpatched (no Offline Mode, so no offline save). A payload that
     * was stopped must not start it any more: the next one does. */
    for (int waiting = game > 0; waiting && !calls->stopping() && !calls->engine_ready();)
    {
        for (int i = 0; i < 5; i++)
            usleep(STARTUP_TENTH);
        if (!calls->game_running() && !calls->stopping())
        {
            calls->start_engine();
            waiting = 0;
        }
    }
    while (!calls->engine_ready())
    {
        if (calls->stopping() || !calls->engine_active())
            return;
        usleep(STARTUP_TENTH);
    }
    /* Offline play writes into the online saves, so the player hears that GT7
     * can be started when they are copied. The engine itself waits for nothing. */
    char why[320] = "";
    int copied = 0;
    calls->waiting();
    for (int i = 0; i < COPY_WAIT && !calls->stopping() && !(copied = calls->copied(why, sizeof(why))); i++)
        usleep(STARTUP_TENTH);
    if (!calls->stopping())
        calls->ready(copied, why);
}
