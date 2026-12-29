/* SPDX-License-Identifier: GPL-3.0-only
 * Career check for GT7 01.710.000 with Offline Mode (code: career_hook.c).
 *
 * GT7's scripts call CreateInitialUserData once at start; Offline Mode loads
 * its save there. The check takes over that load:
 *  - save loaded completely: the game goes on, saving is allowed.
 *  - no save (exactly SCE_SAVE_DATA_ERROR_NOT_FOUND): when the online save on
 *    this console holds a career, the player chooses "Import" or "New career".
 *    A choice made on the page before the start counts without the question.
 *    Import hands every online record to the game through GT7's own code; the
 *    game writes its offline save soon after. One that broke off, or that a newer
 *    GT7 wrote, is not offered and not imported, and stays as it is.
 *    When this player had an offline save, the message says that it is gone:
 *    close, or go on as above. When a backup waits to be restored, the check
 *    makes an empty save for it (only GT7 can) and the payload closes GT7.
 *  - anything else: a message, and the payload closes GT7. Saving stays
 *    blocked, so a save that could not be read is never overwritten.
 *
 * The code replaces the start of a function that nothing calls once Offline
 * Mode is in: RVA 0x9f9aa0, the login thread's question to GT7's server. Its
 * only call is overwritten in patches/offline_mode.S. Text pages are execute-
 * only: no constants in the code. The texts and the list of users who chose a
 * new career sit in the padding behind the aspect ratio numbers, the state in
 * the end of .bss. */
#pragma once

#define CAREER_CODE_RVA 0x009f9aa0
#define CAREER_CODE_SIZE 0xc00 /* the function has more than 0x1400 bytes */
#define CAREER_DATA_RVA 0x055e7d48
#define CAREER_DATA_SIZE 0x2b8 /* to the end of the page */
#define CAREER_STATE_RVA 0x07156ec8 /* zero at start; the event log follows at 0x7156f00 */
#define CAREER_USERS 16
#define CAREER_RECORDS 60 /* record indices of gt7save.bin */

/* What the plan changes in Offline Mode's code (RVAs of the instructions). */
#define CAREER_SITE_LOAD 0x01e23244   /* load the save, then the online extras */
#define CAREER_SITE_SAVE 0x00b0bdd0   /* jmp to the save routine */
#define CAREER_SITE_FILTER 0x00888640 /* call: which online records to read */
#define CAREER_SITE_KEEP 0x0061e92f   /* call: which online records to write */
#define CAREER_SITE_READER 0x034003dd /* lea rdi: reads gt7save.bin while it is mounted */

/* CareerState.step */
#define CAREER_STEP_NONE 0
#define CAREER_STEP_LOADING 1
#define CAREER_STEP_ONLINE 2    /* reading the online save */
#define CAREER_STEP_ASKING 3    /* the question, or that the offline save is gone */
#define CAREER_STEP_IMPORTING 4
#define CAREER_STEP_DONE 5      /* the game goes on */
#define CAREER_STEP_FAILED 6    /* the message is on screen */
#define CAREER_STEP_CLOSE 7     /* confirmed: the payload closes GT7 */
/* CareerState.answer */
#define CAREER_ANSWER_NONE 0
#define CAREER_ANSWER_IMPORT 1
#define CAREER_ANSWER_NEW 2
#define CAREER_ANSWER_NOT_SHOWN 3 /* the dialog would not open: new career, nothing remembered */
#define CAREER_ANSWER_CLOSE 4     /* the offline save is gone: close GT7 */
#define CAREER_ANSWER_GO_ON 5     /* it is gone: go on without it */
#define CAREER_ANSWER_MADE 6      /* an empty save was made for the backup that waits */

/* CareerState.load: what the save routine or the reader returned. The reader's
 * own errors: 0xe7RR00II, RR = reason, II = record index. */
#define CAREER_LOADED 1
#define CAREER_NOT_FOUND 0x809f0008u
#define CAREER_NO_SAVES 0x809f0001u /* the save library did not start: sce_sys/keystone is missing */
#define CAREER_BUSY 0x809f0003u /* still, after 6 tries in 5 seconds */
#define CAREER_READ_ERROR(reason, index) (0xe7000000u | (unsigned)(reason) << 16 | (unsigned)(index))
#define CAREER_READ_OPEN 1    /* gt7save.bin missing in the save */
#define CAREER_READ_HEADER 2  /* ends inside a record header */
#define CAREER_READ_FORMAT 3  /* impossible index or size */
#define CAREER_READ_BODY 4    /* ends inside a record */
#define CAREER_READ_REFUSED 5 /* the game refused a record */
#define CAREER_READ_MISSING 6 /* a record is not there */

/* CareerState.online: 2 = read. Also at the end of a start, then for driver,
 * liveries and styles: only what was read is written back. The styles of the
 * online save are for a start without an offline save: a car names its style by
 * number, and only the styles saved together with the cars fit those numbers. */
#define CAREER_ONLINE_NO_FILES 3 /* no livery or driver file: normal for who never played online */
#define CAREER_ONLINE_NEWER 4    /* a newer GT7 wrote one of them: none was handed over */

/* CareerState.import */
#define CAREER_IMPORTED 2      /* the game took every record */
#define CAREER_IMPORT_TOO_NEW 0x100 /* + index: a newer GT7 wrote this record, or it is larger than this one knows: not offered, or nothing was handed over */
#define CAREER_IMPORT_CHANGED 0x200 /* not every record that was read was handed over */
#define CAREER_IMPORT_MISSING 0x300 /* + index: not in the online save; nothing was handed over */
#define CAREER_IMPORT_BROKEN 0x400 /* the online save broke off: not offered, or nothing was handed over */
/* A whole online save holds all of these: GAMECTX, GMSTATS, GARAGE, EVTRECIV,
 * PROGRESS, QUEST and STGDBK. */
#define CAREER_NEEDED (1ull << 13 | 1ull << 14 | 1ull << 16 | 1ull << 10 | 1ull << 33 | 1ull << 37 | 1ull << 41)

#ifndef __ASSEMBLER__
#include <stdint.h>
typedef struct
{
    uint32_t step;
    uint32_t saving;      /* 1 = the game may write its offline save */
    uint32_t user;
    uint32_t load;        /* see above */
    uint32_t online;      /* see above */
    uint32_t import;      /* CAREER_IMPORTED, else what went wrong */
    uint32_t answer;
    uint32_t dialog;      /* last error of the system dialog, or of making a save */
    uint32_t loaded_ms, online_ms, answered_ms, done_ms; /* since the process started */
    uint32_t blocked;     /* saves refused */
    uint16_t all_records; /* 1 while the whole online save is read */
    uint16_t own_styles;  /* 1 = the styles came with the offline save */
} CareerState;
/* What the payload tells the check at each start; the first thing at CAREER_DATA_RVA. */
typedef struct
{
    uint32_t users[CAREER_USERS];
    /* "Start anyway once": this user's save may lack these records, or have
     * them refused. A bit for each index; 0 is the rule. */
    uint64_t anyway_records;
    uint32_t anyway_user;
    /* A bit for each place in users. Without an offline save: */
    uint16_t new_users;     /* a new career, without a question */
    uint16_t import_users;  /* import, without a question */
    uint16_t had_users;     /* there was one */
    uint16_t restore_users; /* a backup waits for one */
} CareerChoices;
_Static_assert(sizeof(CareerChoices) == 88 && __builtin_offsetof(CareerChoices, new_users) == 76, "read by GT7 and by the tests");
_Static_assert(CAREER_STATE_RVA + sizeof(CareerState) <= 0x07156f00, "state ends before the event log");
#endif
