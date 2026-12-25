/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include <stddef.h>
#include <stdint.h>
#include "live_bridge.h"
/* Access to a running, supported GT7 (01.710.000), used by src/mods.c.
 * gt7_game_write is data only: writes are read back and refused inside the
 * executable image. */
#define GT7_CODE_SIZE 0x3F10000u
int gt7_game_pid(int *pid, uintptr_t *base);
int gt7_game_read(int pid, uintptr_t address, void *data, size_t size);
int gt7_game_write(int pid, uintptr_t address, const void *data, size_t size);
/* Code hooks for src/mods.c. patch_code writes inside the executable image only
 * when the current bytes equal `expected` (0 if they already equal the
 * replacement, -3 on any other bytes). make_executable adds execute permission
 * to pages outside the executable image and checks the result: 0 when it is
 * there, -1 when it is not, 1 when that or GT7 itself could not be read. */
int gt7_game_patch_code(int pid, uintptr_t address, const void *expected, const void *replacement, size_t size);
int gt7_game_make_executable(int pid, uintptr_t address, size_t size);
#ifdef GT7_DIAGNOSTICS
#include "engine_diagnostics.h"
#endif
typedef struct
{
    int pid;
    uint32_t normal_multiplier, fast_multiplier, vertical_multiplier;
} Gt7FreeCamera;
/* HUD visibility: the set of MENU widget keys (paths, or bare names) the
 * bridge is hiding. The field order mirrors the mailbox tail. */
typedef struct
{
    int pid;
    uint32_t count, sequence, applied, reserved;
    char entries[LIVE_HUD_MAX][LIVE_HUD_PATH];
} Gt7Hud;
int gt7_hud_read(Gt7Hud *out);
int gt7_hud_set(const char (*entries)[LIVE_HUD_PATH], uint32_t count);
int gt7_free_camera_read(Gt7FreeCamera *out);
int gt7_free_camera_set(const Gt7FreeCamera *expected, uint32_t normal_multiplier,
                        uint32_t fast_multiplier, uint32_t vertical_multiplier);
int gt7_live_menu_sync(int expected_pid, const char labels[][LIVE_MENU_LABEL],
                       const uint8_t *hidden, uint32_t count, uint32_t *acknowledged,
                       uint8_t events[LIVE_MENU_EVENTS], uint32_t *sequence);
int gt7_live_menu_active(void);
int gt7_live_menu_acknowledge(int expected_pid, uint32_t sequence,
                              const uint8_t *hidden, uint32_t count);
void gt7_live_configure(int enabled);
enum
{
    ENGINE_STARTED = 0,
    ENGINE_LATER,   /* the hook is in, but cannot reach the engine right now */
    ENGINE_OTHER,   /* another engine handles the start of games: nothing changed */
    ENGINE_REFUSED, /* started, but the hook is not in; the engine keeps trying. EngineHook.problem says why */
    ENGINE_FAILED = -1
};
int gt7_engine_start(void);
/* Started, and the hook is kept in: looked at once a second and repaired. */
int gt7_engine_active(void);
/* The hook is in and reaches the engine. */
int gt7_engine_ready(void);
typedef struct
{
    const char *state;   /* in, out, foreign: leads to somebody else, stuck: leads to nothing and cannot be taken out */
    const char *problem; /* a sentence without full stop, "" when there is none */
    uintptr_t address;   /* of the code in ShellCore, 0 when it is not in */
    int locked;          /* its memory and the pointer's cannot be dropped */
    unsigned repairs;
    int matches, pointers; /* how often the last search found ShellCore's callback and a pointer to it, -1 before the first */
    int older; /* how many of these have the bytes of 4.00-10.00, -1 below 14.00, where only one kind counts */
    int damaged; /* ShellCore's function for the icon could not be put back: only a restart helps */
} EngineHook;
void gt7_engine_hook(EngineHook *out);
/* Last request received through the ShellCore launch hook.  This is kept in
 * the patch engine rather than relying on a notification being visible.
 * running: the process of GT7 now, 0 without one. When the hook did not report
 * that one, the pid is 0 and nothing of the start before is said. */
#define PATCH_FAILURE_SIZE 144
#define STAGE_CHANGED "closed: places of GT7 do not fit" /* the page knows it, too */
void gt7_engine_launch_status(int running, unsigned *requests, int *pid, const char **stage, char failure[PATCH_FAILURE_SIZE]);
/* The game that runs got its patches at this launch. */
int gt7_engine_launch_fits(int running);
/* Called before a GT7 that is not the known copy is closed, with the milliseconds
 * that are left for it: whoever wants to see its files has to be quick. 1 from it:
 * that start was its own, and it tells the player itself how it goes on. */
void gt7_engine_before_close(int (*call)(unsigned milliseconds));
/* The places of the game that were compared with the clean one at the last
 * launch, by the name of the feature that patches them. */
#define CHECK_FEATURES 20
#define CHECK_ADDRESSES 12
#define CHECK_BYTES 8
typedef struct
{
    const char *name;
    unsigned checked, wrong;
    unsigned patched; /* fit, because they hold this very patch already */
    uint32_t address[CHECK_ADDRESSES]; /* the first that do not fit, in the game's image */
    unsigned char found[CHECK_ADDRESSES][CHECK_BYTES], size[CHECK_ADDRESSES]; /* and what is there, the first bytes */
} PlaceCheck;
typedef struct
{
    char version[32]; /* what the system says about the game, "" when it did not */
    uintptr_t base;   /* where the console loaded it, 0 when that is not known */
    unsigned code_places, code_read; /* from 14.00 on: places of its code that were read before anything else, and how many came */
    int code_kept;                   /* the console does not give it: nothing was compared */
    unsigned count;
    int stopped; /* a place could not be read, the rest was not checked */
    int original;                 /* the code that differs in an original copy is as in one */
    const char *sdk_of;           /* set while the SDK version is another one and the other places have not said yet */
    unsigned char sdk[6];         /* what is at its place, 0 when that was not read */
    PlaceCheck features[CHECK_FEATURES];
} LaunchCheck;
void gt7_engine_launch_check(LaunchCheck *out);
/* Is this console's firmware in the payload's tables? */
int gt7_firmware_known(void);
/* 0, or -1 with the engine still running because the hook could not be taken out. */
int gt7_engine_stop(void);
/* For a payload that does not start its engine because another one has the port:
 * takes back a pointer to a hook that has come apart since then, and changes nothing else.
 * -1 when there is one and it cannot be taken back. */
int gt7_engine_rescue(void);
/* 0: it is there. 1: on this firmware only when the player asked for it, nothing done. */
int gt7_install_icon(int asked);
int gt7_icon_on_request(void);
int gt7_remove_icon(void);
/* The user who is signed in at the front, 0 when there is none. Not 0 as the result: the system cannot be asked. */
int gt7_foreground_user(uint32_t *user);
int gt7_launch_game(void);
/* Closes this GT7 as the system does and waits until it is gone (10 s). */
int gt7_close_game(int pid);
