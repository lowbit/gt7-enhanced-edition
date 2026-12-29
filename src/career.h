/* SPDX-License-Identifier: GPL-3.0-only
 *
 * Gran Turismo 7 (01.710.000) keeps two kinds of career save:
 *
 * memory.dat, in the save "sce_sdmemory": the online game's local copy of
 * the career, a list of { u32 size; char name[8]; u8 body[size]; } ending at
 * a zero size.
 *
 * gt7save.bin, in the save "gt7offline": written by the Offline Mode patch
 * (the community patch), a list of { u32 index; u32 kind; u32 flag; u32 size;
 * u64 stamp; char name[32]; u8 body[size]; }. The patch's loader checks index < 60 and
 * size < 16 MiB, then hands each body to the game by its index. A flag of
 * 0xFFFFFFFF marks a record the game keeps in a save of its own (driver file,
 * liveries) and stores no body.
 *
 * Both hold the same record bodies (4-byte magic, big-endian u16 version),
 * so the online career moves over by putting each online body into the
 * offline save in place of the record with the same name.
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

#define GT7_NAME_MAX 32
#define GT7_EXTERNAL 0xFFFFFFFFu
#define GT7_MAX_INDEX 60u
#define GT7_MAX_BODY 0x1000000u
#define GT7_OFFLINE_HEADER 56u
#define GT7_MEMORY_HEADER 12u

typedef struct
{
    char name[GT7_NAME_MAX + 1];
    uint32_t index;
    uint32_t kind; /* 2 = kept in a save of its own */
    uint32_t flag;
    uint32_t size;
    uint64_t stamp;
    size_t offset;
    const uint8_t *body;
} gt7_record;

typedef struct
{
    gt7_record *items;
    size_t count;
    size_t cap;
    size_t end;
    int salvaged;
    int cut; /* memory.dat: the list stops at something that is no record */
} gt7_records;

typedef struct
{
    char name[GT7_NAME_MAX + 1];
    int from_online;
    uint32_t size;
    int online_version;
    int offline_version;
} gt7_merge_line;

typedef struct
{
    gt7_merge_line lines[128];
    size_t count;
    size_t carried;
    char dropped[512]; /* online records the offline save has no place for */
    char kept[512];    /* records that stay from the offline career */
    char newer[512];
} gt7_merge_report;

/* What a page can show of a career. Only values whose place in the record is
 * known for that record version; has_* is 0 otherwise. */
typedef struct
{
    int has_garage;
    uint32_t cars;
    int has_stats;
    uint64_t play_seconds;
    uint64_t earned;
    uint64_t spent;
    uint64_t driven_metres;
} gt7_stats;

void gt7_records_free(gt7_records *r);
const gt7_record *gt7_find(const gt7_records *r, const char *name);
int gt7_record_version(const gt7_record *r);
size_t gt7_records_bytes(const gt7_records *r);

void gt7_read_stats(const gt7_records *r, gt7_stats *out);

/* A hash of what the records hold. The stamps are left out: they are memory
 * addresses, different at every save. */
uint64_t gt7_content_hash(const gt7_records *r);
/* The same without what offline play writes into the online save. */
uint64_t gt7_online_hash(const gt7_records *r);

/* Parse a gt7save.bin. Returns 0, or -1 with a reason in err. */
int gt7_parse_offline(const uint8_t *data, size_t len, gt7_records *out, char *err, size_t errlen);

/* Parse a memory.dat. When its record list holds no GARAGE and an offline
 * save is given as a pattern, the rest of the file is searched for records
 * the offline save also has (same name and magic): a game that rewrote the
 * start of the file leaves the older records behind it. Sets out->salvaged
 * when the records came from that search. Returns the record count. */
size_t gt7_parse_memory(const uint8_t *data, size_t len, const gt7_records *pattern, gt7_records *out);

/* Did this save break off? A copy that did can go on with zeros where the rest
 * should be: the list then stops inside a record, which ends in a long run of
 * them. In the whole saves seen no record ends in more than 71. Offline play goes on in
 * such a save and puts its driver and styles behind that record: the last
 * record counts, and in front of those two the one before them, too. Not seen:
 * a break that leaves less than 128 zeros or lies between two records, and one
 * in the styles after offline play has written whole ones in their place. */
int gt7_broken_off(const gt7_records *r);

/* The names of the records that a GT7 newer than 01.710.000 wrote, empty when
 * there is none. GT7 does not look at the version: it reads such a record wrong
 * and can crash. */
void gt7_too_new(const gt7_records *r, char *out, size_t len);

/* The names of the records an online career lacks, empty when it is whole. A
 * list that was cut or searched for (above) has to hold everything the offline
 * save has; otherwise the ones no career is without are enough. offline may be
 * NULL. */
/* Has anybody played it? Offline play could write a new career over an online save. */
int gt7_has_career(const gt7_records *r);
void gt7_missing(const gt7_records *online, const gt7_records *offline, char *out, size_t len);

/* Build a new gt7save.bin: the offline save's records in its order, each with
 * the online body when the online save has a record of that name. Returns 0,
 * or -1 with a reason in err. *out is malloc'd. */
int gt7_merge(const gt7_records *online, const gt7_records *offline, uint8_t **out, size_t *outlen,
              gt7_merge_report *rep, char *err, size_t errlen);
