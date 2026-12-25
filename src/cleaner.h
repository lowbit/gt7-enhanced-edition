/* SPDX-License-Identifier: GPL-3.0-only
 * The game files of a copy that was patched before, made clean on the console.
 * GT7 is started for it and closed again after a few seconds, long before it opens
 * the online save; meanwhile its files are copied as they are. They are restored
 * in a folder of ours, checked, and moved into ShadowMountPlus' backports folder,
 * which lays them over the game at its next start. The game itself is never
 * written to. Not below OVERLAY_FIRMWARE, where an eboot.bin there does harm, and
 * not on 14.x for now. data/cleaner.json says what is known (build/clean_files.c). */
#pragma once
#include <stddef.h>
#include <stdint.h>

typedef struct
{
    uint32_t at, size, from; /* data[from] on goes to this place */
} CleanRecord;
typedef struct
{
    uint32_t size, shift; /* the clean file is the old one, this much further back, and the records over it */
    uint8_t sha256[32];
    const CleanRecord *records;
    unsigned count;
    const uint8_t *data;
} CleanInput;
typedef struct
{
    const char *path;
    uint32_t size;
    uint8_t sha256[32];
    const CleanInput *inputs;
    unsigned count;
} CleanFile;
/* eboot.bin is the last one, so it also goes in last. */
extern const CleanFile clean_files[];
extern const unsigned clean_file_count;
extern const char clean_files_title[]; /* the copy they are of */
#define CLEAN_FILES_MOST 8

typedef struct
{
    int (*game_running)(void);    /* 1, 0 or -1 */
    int (*mounter_running)(void); /* the same for ShadowMountPlus */
    int (*stopping)(void);
    const char *(*refused)(void); /* why GT7 cannot be started now, NULL when it can */
    void (*start_game)(void);
    int (*game_fits)(void);       /* the running one got its patches */
    int (*close_game)(void);      /* 0 when it is gone */
} CleanerCalls;
/* Ends what a power cut left half done, in a thread of its own when there is something. */
void cleaner_begin(const CleanerCalls *calls);
void cleaner_end(void);
/* Both return NULL when the work has started, else why not. */
const char *cleaner_start(void);
const char *cleaner_undo(void);
/* The launch engine is about to close a GT7 that is not the known copy, and nobody
 * else waits for it. Comes back when the files are copied, or after that time.
 * 1 when that start was the cleaner's own. */
int cleaner_before_close(unsigned milliseconds);
/* The files are being worked on: nobody else may start GT7. */
int cleaner_works(void);
/* The clean files went in and GT7 has not been started since. */
int cleaner_done(void);
/* GT7 was started: what the last job said about the next start is over. */
void cleaner_game_runs(void);
int cleaner_json(char *out, size_t size);
