/* SPDX-License-Identifier: GPL-3.0-only
 * A made-up program with two loaded parts, and its checksums in place of the game's: plain, or packed as the PS5 has it. */
#pragma once
#include "../src/program.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum
{
    MADE_A = 2 * 0x10000 + 77,
    MADE_B = 0x10000,
    MADE_PLAIN = 0,
    MADE_RETAIL = 0x1d3d154f,
    MADE_FAKE = (int)0xeef51454
};
static uint32_t made_crc_a[3], made_crc_b[1];
static const ProgramPart made_parts[] = {{0, MADE_A, made_crc_a}, {0x30000, MADE_B, made_crc_b}};
static const unsigned made_original[] = {1, 3};
const CleanProgram clean_program = {2, made_parts, 2, made_original};
static unsigned made_other; /* bit n: block n is another one than in the clean program */

static unsigned char made_byte(unsigned part, size_t i) { return (unsigned char)(i * 7 + (i >> 9) + part); }
static void made_checksums(void)
{
    for (unsigned part = 0; part < 2; part++)
        for (size_t from = 0; from < made_parts[part].size; from += PROGRAM_BLOCK)
        {
            uint32_t crc = 0xffffffffu;
            for (size_t i = from; i < made_parts[part].size && i < from + PROGRAM_BLOCK; i++)
            {
                crc ^= made_byte(part, i);
                for (int bit = 0; bit < 8; bit++)
                    crc = crc >> 1 ^ (crc & 1 ? 0xedb88320u : 0);
            }
            (part ? made_crc_b : made_crc_a)[from / PROGRAM_BLOCK] = ~crc;
        }
}
/* change: address in the program of a byte that is not as in the clean one, -1 for none. flags: more of them for the first part of a packed file. */
static void made_program(const char *path, uint32_t magic, long change, uint32_t flags)
{
    size_t table = magic ? 32 + 32 * 3 : 0, at[2] = {0x4000 + (magic ? 48 : 0)}, size;
    at[1] = at[0] + MADE_A + 13;
    size = at[1] + MADE_B;
    unsigned char *file = calloc(1, size), *elf = file + table;
    assert(file);
    memcpy(elf, "\x7f" "ELF", 4);
    elf[0x20] = 64;
    elf[0x38] = 4;
    /* A part, a note, a part, one without data. */
    static const struct
    {
        uint32_t type, access;
        int part;
    } headers[] = {{1, 5, 0}, {4, 4, -1}, {1, 6, 1}, {1, 6, -1}};
    for (unsigned i = 0; i < 4; i++)
    {
        unsigned char *h = elf + 64 + 56 * i;
        memcpy(h, &headers[i].type, 4), memcpy(h + 4, &headers[i].access, 4);
        if (headers[i].part >= 0)
        {
            uint64_t place = at[headers[i].part];
            memcpy(h + 8, &place, 8), memcpy(h + 16, &made_parts[headers[i].part].address, 8), memcpy(h + 32, &made_parts[headers[i].part].size, 8);
        }
    }
    if (magic)
    {
        const uint64_t entries[3][3] = {{0x110004, 0x3000, 32}, {0x2804 | flags, at[0], MADE_A}, {0x202804, at[1], MADE_B}};
        memcpy(file, &magic, 4);
        file[0x18] = 3;
        for (unsigned i = 0; i < 3; i++)
            memcpy(file + 32 + 32 * i, entries[i], 24);
    }
    for (unsigned part = 0; part < 2; part++)
        for (size_t i = 0; i < made_parts[part].size; i++)
            file[at[part] + i] = (unsigned char)(made_byte(part, i) ^ ((long)(made_parts[part].address + i) == change) ^ (i % PROGRAM_BLOCK == 5 && made_other >> (3 * part + i / PROGRAM_BLOCK) & 1));
    FILE *f = fopen(path, "wb");
    assert(f && fwrite(file, size, 1, f) == 1 && !fclose(f));
    free(file);
}
