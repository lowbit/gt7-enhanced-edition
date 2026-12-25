/* SPDX-License-Identifier: GPL-3.0-only
 * Every patch site against the ELF of the clean game or of an original copy:
 * test_sites <eboot.elf>. The bytes there must fit, one changed byte at any place must not, and the
 * patched game must fit again for a second attempt. */
#include "config.h"
#include "program.h"
#include "career_hook.h"
#include "event_hook.h"
#include "live_bridge.h"
#include <assert.h>
#include <elf.h>
#include <stdlib.h>
#include <string.h>

#define IMAGE_SIZE 0x7d80000u
static unsigned char *image;
static unsigned char owner[IMAGE_SIZE]; /* who writes a byte: 1 + feature group */
static PatchPlan plan;

static void load(const char *path)
{
    FILE *f = fopen(path, "rb");
    Elf64_Ehdr eh;
    assert(f && fread(&eh, sizeof(eh), 1, f) == 1 && !memcmp(eh.e_ident, ELFMAG, 4));
    image = calloc(1, IMAGE_SIZE);
    for (int i = 0; i < eh.e_phnum; i++)
    {
        Elf64_Phdr ph;
        assert(!fseek(f, (long)(eh.e_phoff + (uint64_t)i * sizeof(ph)), SEEK_SET) && fread(&ph, sizeof(ph), 1, f) == 1);
        if (ph.p_type != PT_LOAD)
            continue;
        assert(ph.p_vaddr + ph.p_filesz <= IMAGE_SIZE && !fseek(f, (long)ph.p_offset, SEEK_SET));
        assert(fread(image + ph.p_vaddr, 1, ph.p_filesz, f) == ph.p_filesz);
    }
    fclose(f);
}

static unsigned check(const Config *c)
{
    unsigned sites = 0;
    assert(!build_patch_plan(c, &plan));
    unsigned char *patched = malloc(IMAGE_SIZE);
    memcpy(patched, image, IMAGE_SIZE);
    for (size_t i = 0; i < plan.count; i++)
    {
        const PatchOperation *op = &plan.operations[i];
        unsigned char at[8192];
        if (op->type != PATCH_OPERATION_BYTES)
            continue;
        memcpy(at, image + op->address - LIVE_IMAGE_BASE, op->length);
        if (!patch_site_ready(&plan, i, at))
        {
            printf("%s does not fit at %#lx\n", op->name, (unsigned long)op->address);
            exit(1);
        }
        for (size_t k = 0; k < op->length; k++)
        {
            at[k] ^= 1;
            assert(!patch_site_ready(&plan, i, at));
            at[k] ^= 1;
        }
        memcpy(patched + op->address - LIVE_IMAGE_BASE, op->replacement, op->length);
        sites++;
    }
    for (size_t i = 0; i < plan.count; i++)
        if (plan.operations[i].type == PATCH_OPERATION_BYTES)
            assert(patch_site_ready(&plan, i, patched + plan.operations[i].address - LIVE_IMAGE_BASE));
    free(patched);
    return sites;
}

static void claim(uint32_t rva, size_t length, unsigned char who, const char *name)
{
    for (size_t i = 0; i < length; i++)
    {
        /* Quick Store Rotation changes Offline Mode's code, on purpose. */
        if (owner[rva + i] && owner[rva + i] != who &&
            !(owner[rva + i] == 1 + FEATURE_OFFLINE_MODE && who == 1 + FEATURE_QUICK_STORE_ROTATION))
        {
            printf("%s overlaps patch group %u at %#lx\n", name, owner[rva + i] - 1u, rva + i);
            exit(1);
        }
        owner[rva + i] = who;
    }
}

/* No two features that can be on together write the same byte. */
static void overlaps(int vehicle_dlc)
{
    memset(owner, 0, sizeof(owner));
    for (unsigned group = 0; group < PATCH_COUNT + 4; group++)
    {
        Config c = defaults();
        c.mask = group < PATCH_COUNT ? FEATURE_BIT(group) : 0;
        c.units = group == PATCH_COUNT;
        c.language = group == PATCH_COUNT + 1 ? 1 : -1;
        c.country = group == PATCH_COUNT + 2 ? 1 : -1;
        c.aspect = group == PATCH_COUNT + 3 ? 1 : -1;
        size_t skip = 0;
        if (group == FEATURE_QUICK_STORE_ROTATION)
        {
            c.mask = FEATURE_BIT(FEATURE_OFFLINE_MODE);
            assert(!build_patch_plan(&c, &plan));
            skip = plan.count - 3; /* the network waits come after it */
            c.mask |= FEATURE_BIT(group);
        }
        if (vehicle_dlc ? group == PATCH_COUNT + 2 : group == FEATURE_UNLOCK_VEHICLE_DLCS)
            continue;
        assert(!build_patch_plan(&c, &plan));
        for (size_t i = skip ? skip + 3 : 0; i < plan.count; i++)
            if (plan.operations[i].type == PATCH_OPERATION_BYTES)
                claim((uint32_t)(plan.operations[i].address - LIVE_IMAGE_BASE), plan.operations[i].length,
                      (unsigned char)(1 + group), plan.operations[i].name);
    }
    if (!vehicle_dlc)
        claim(LIVE_BOOT_RVA, LIVE_BOOT_RESERVED, 100, "live bridge");
    claim(CAREER_STATE_RVA, sizeof(CareerState), 102, "career check state");
    claim(EVENT_HOOK_SITE_RVA, 8, 101, "event hook site");
    claim(EVENT_HOOK_RVA, EVENT_HOOK_SIZE, 101, "event hook");
    claim(EVENT_LOG_RVA, EVENT_LOG_LIMIT - EVENT_LOG_RVA, 101, "event log");
}

/* With the career check off, Offline Mode is exactly what it was; the check
 * only adds operations behind it. */
static void career_check_off(void)
{
    static PatchPlan with;
    Config c = defaults();
    c.mask = FEATURE_BIT(FEATURE_OFFLINE_MODE);
    assert(!build_patch_plan(&c, &with) && with.career_data);
    c.career_check = 0;
    assert(!build_patch_plan(&c, &plan) && !plan.career_data && with.count == plan.count + 7);
    for (size_t i = 0; i < with.count; i++)
    {
        const PatchOperation *a = &with.operations[i], *b = &plan.operations[i];
        if (i < plan.count)
            assert(a->address == b->address && a->length == b->length && !memcmp(a->replacement, b->replacement, a->length));
        else
            assert(!strcmp(a->name, "Offline Mode (career check)"));
    }
    c.mask = 0;
    c.career_check = 1;
    assert(!build_patch_plan(&c, &plan) && !plan.career_data && !plan.count);
}

/* The table for an eboot.bin in a backports folder fits the clean game, and an original copy differs in its blocks only. */
static void clean_table(const char *path)
{
    ProgramResult r;
    unsigned blocks = 0;
    for (unsigned i = 0; i < clean_program.count; i++)
        blocks += (unsigned)((clean_program.parts[i].size + PROGRAM_BLOCK - 1) / PROGRAM_BLOCK);
    assert(!program_compare(path, &r) && (!r.differ || r.original) && r.blocks == blocks && blocks == 1491);
}

int main(int argc, char **argv)
{
    assert(argc == 2);
    load(argv[1]);
    clean_table(argv[1]);
    Config c = defaults();
    c.mask = FEATURE_BIT(PATCH_COUNT) - 1;
    c.units = 1;
    c.language = c.aspect = 1;
    unsigned sites = check(&c);
    c.mask = 0;
    c.country = 1;
    sites += check(&c);
    career_check_off();
    overlaps(0);
    overlaps(1);
    printf("sites: %u fit, every changed byte is caught, no overlap\n", sites);
    free(image);
    return 0;
}
