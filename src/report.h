/* SPDX-License-Identifier: GPL-3.0-only
 * The report a player can copy into an issue. It never holds a player's name,
 * a user or account id, an address of the network or anything of a save: of the
 * logs only lines get in whose text stands in this payload's own source. */
#pragma once
#include "config.h"
#include "engine.h"

/* The page adds up to 3,000 characters on the game's files. */
#define REPORT_SIZE 5000
typedef struct
{
    const char *version;
    const char *title; /* title_id() */
    unsigned firmware; /* 0x1300 is 13.00; 0: not a PS5 */
    int firmware_known;
    int running; /* GT7: 1 yes, 0 no, -1 not known */
    unsigned launches;
    const char *stage, *failed;
    const LaunchCheck *check;
    const EngineHook *hook;
    const char *overlay; /* overlay_report */
    const char *payloads; /* payloads_report in main.c */
    const Config *config;
    const char *balance; /* mods_report */
    const char *career;  /* career_start_report */
    const char *dealers; /* dealers_report */
    const char *root;    /* folder of the logs */
} ReportFacts;
/* Returns the length of the text, at most REPORT_SIZE. */
size_t report_write(const ReportFacts *facts, char out[REPORT_SIZE + 1]);
