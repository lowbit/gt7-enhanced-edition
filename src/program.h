/* SPDX-License-Identifier: GPL-3.0-only
 * The program in an eboot.bin against the clean game's, one CRC-32 for each
 * 64 KiB (data/clean_blocks.json), as compareProgram of web/cleaner-worker.js
 * does it. How the file is packed or signed does not matter. */
#pragma once
#include <stdint.h>

#define PROGRAM_BLOCK 0x10000u
typedef struct
{
    uint64_t address, size;
    const uint32_t *crc;
} ProgramPart;
typedef struct
{
    unsigned count;
    const ProgramPart *parts;
    unsigned originals;
    const unsigned *original; /* the blocks, counted over all parts, in which an original copy differs */
} CleanProgram;
extern const CleanProgram clean_program; /* build/clean_program.c */

typedef struct
{
    unsigned blocks, differ;
    uint64_t first; /* address of the first one that differs */
    int original;   /* they are exactly the ones of an original copy */
} ProgramResult;
/* 0: compared, and it is the clean one when differ is 0. -1: no program, encrypted, laid out differently or not readable. */
int program_compare(const char *path, ProgramResult *out);
