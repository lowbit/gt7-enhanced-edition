/* SPDX-License-Identifier: GPL-3.0-only
 * Host tests of config.json, the form body and the takeover from GT7Patcher. */
#include "config.h"
#include "takeover.h"
#include <assert.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static char base[] = "/tmp/gt7ee-XXXXXX", old_dir[64], new_dir[64];
static char notice[256];

static void put(const char *dir, const char *name, const char *text)
{
    char path[256];
    snprintf(path, sizeof(path), "%s/%s", dir, name);
    FILE *f = fopen(path, "wb");
    assert(f && fputs(text, f) >= 0 && !fclose(f));
}
static int has(const char *dir, const char *name)
{
    char path[256];
    snprintf(path, sizeof(path), "%s/%s", dir, name);
    return !access(path, F_OK);
}
static const char *get(const char *dir, const char *name)
{
    static char text[4096];
    char path[256];
    snprintf(path, sizeof(path), "%s/%s", dir, name);
    FILE *f = fopen(path, "rb");
    assert(f);
    text[fread(text, 1, sizeof(text) - 1, f)] = 0;
    fclose(f);
    return text;
}
static void fresh(void)
{
    char command[256];
    snprintf(command, sizeof(command), "rm -rf %s && mkdir -p %s %s", base, old_dir, new_dir);
    assert(!system(command));
}
static Config loaded(void)
{
    Config c;
    assert(!initialize_config(new_dir, &c));
    return c;
}
#define ON(c, feature) (((c).mask & FEATURE_BIT(feature)) != 0)
#define REST "\"preset\": 3, \"units\": 1, \"language\": 1, \"speed\": 1, \"mass\": 1, \"power\": 1, \"torque\": 1, \"temperature\": 2, \"autostart\": 1, \"country\": 43, \"aspect\": 1, \"important\": 1}"

static void test_names(void)
{
    static const char *const names[PATCH_COUNT] = {
        [FEATURE_OFFLINE_MODE] = "offline_mode",
        [FEATURE_QUICK_STORE_ROTATION] = "quick_store_rotation",
        [FEATURE_UNLOCK_POWER_PACK] = "unlock_power_pack",
        [FEATURE_UNLOCK_VEHICLE_DLCS] = "unlock_vehicle_dlcs",
        [FEATURE_WHEEL_OFFSETS] = "wheel_offset_custom",
        [FEATURE_RACE_INFO_DISPLAY] = "race_info_display",
        [FEATURE_OPENING_MOVIE_SKIP] = "opening_movie_skip",
        [FEATURE_CLOCK_FIX] = "clock_fix",
        [FEATURE_MUSIC_JINGLE_FILTER] = "music_jingle_filter",
        [FEATURE_FREE_PHOTO_CAMERA] = "free_photo_camera"};
    for (unsigned i = 0; i < PATCH_COUNT; i++)
        assert(!strcmp(feature_source(i), names[i]));
}

static void test_form(void)
{
    Config c = defaults(), before = c;
    assert(valid_config(&c) && c.mask == (FEATURE_BIT(FEATURE_OFFLINE_MODE) | FEATURE_BIT(FEATURE_CLOCK_FIX) | FEATURE_BIT(FEATURE_OPENING_MOVIE_SKIP)));
    assert(!parse_config("country=43", &c) && c.country == 43 && c.mask == before.mask);
    assert(!parse_config("patches=clock_fix%2Cfree_photo_camera&language=-1&speed=1", &c));
    assert(ON(c, FEATURE_CLOCK_FIX) && ON(c, FEATURE_FREE_PHOTO_CAMERA) && !ON(c, FEATURE_OFFLINE_MODE) && c.speed == 1);
    assert(!parse_config("patches=", &c) && !c.mask);
    before = c;
    const char *const bad[] = {"", "mask=1", "patches=debug_settings", "patches=nothing", "country=400", "speed=", "speed=1x",
                               "speed=0&speed=1", "speed", "temperature=0", "language=99999999999999"};
    for (unsigned i = 0; i < sizeof(bad) / sizeof(bad[0]); i++)
        assert(parse_config(bad[i], &c) && !memcmp(&c, &before, sizeof(c)));
}

static void test_file(void)
{
    fresh();
    Config c;
    assert(!initialize_config(new_dir, &c) && c.autostart == 1 && has(new_dir, "config.json"));
    c.mask = FEATURE_BIT(FEATURE_FREE_PHOTO_CAMERA);
    c.aspect = 2;
    assert(!save_config(new_dir, &c));
    Config again = loaded();
    assert(!memcmp(&c, &again, sizeof(c)));
    /* Edited by hand: spaces, a feature this version lacks, missing keys. */
    put(new_dir, "config.json", "{\"patches\": \"offline_mode, later_feature\", \"country\": 3}");
    c = loaded();
    assert(c.mask == FEATURE_BIT(FEATURE_OFFLINE_MODE) && c.country == 3 && c.language == -1);
    put(new_dir, "config.json", "{\"patches\": \"offline_mode\", \"country\": 300}");
    assert(initialize_config(new_dir, &c) == 1 && c.country == -1 && has(new_dir, "config.invalid.json"));
    assert(!initialize_config(new_dir, &c));
}

static void test_plan(void)
{
    static PatchPlan plan;
    Config c = defaults();
    c.mask = c.units = 0;
    c.language = -1;
    assert(!build_patch_plan(&c, &plan) && !plan.count && !plan.live_bridge && !plan.wheel_runtime);
    c.mask = FEATURE_BIT(FEATURE_QUICK_STORE_ROTATION); /* needs Offline Mode */
    assert(!build_patch_plan(&c, &plan) && !plan.count);
    c.mask = FEATURE_BIT(FEATURE_RACE_INFO_DISPLAY);
    assert(!build_patch_plan(&c, &plan) && !plan.count && plan.live_bridge);
    c.mask = FEATURE_BIT(PATCH_COUNT) - 1;
    assert(!build_patch_plan(&c, &plan));
    int waits = 0;
    for (size_t i = 0; i < plan.count; i++)
    {
        assert(plan.operations[i].name && *plan.operations[i].name);
        waits += !strcmp(plan.operations[i].name, "Offline Mode (network waits)");
    }
    assert(waits == 3);

    /* Unlock Vehicle DLC takes the place of three others. */
    assert(plan.skipped && !plan.live_bridge && !plan.wheel_runtime && !plan.fixed_base);
    c.mask = FEATURE_BIT(FEATURE_UNLOCK_VEHICLE_DLCS);
    assert(!build_patch_plan(&c, &plan) && !plan.skipped);
    c.country = 1;
    assert(!build_patch_plan(&c, &plan) && plan.skipped && !plan.fixed_base);
    c.mask = FEATURE_BIT(FEATURE_RACE_INFO_DISPLAY) | FEATURE_BIT(FEATURE_WHEEL_OFFSETS);
    assert(!build_patch_plan(&c, &plan) && !plan.skipped && plan.live_bridge && plan.wheel_runtime && plan.fixed_base);
}

/* The bytes a whole plan leaves count as ready, any other byte does not. */
static void test_second_attempt(void)
{
    static PatchPlan plan;
    static unsigned char image[0x7158000], at[8192];
    Config c = defaults();
    c.mask = FEATURE_BIT(PATCH_COUNT) - 1;
    c.units = 1;
    c.language = c.aspect = 1;
    assert(!build_patch_plan(&c, &plan));
    for (size_t i = 0; i < plan.count; i++)
        if (plan.operations[i].type == PATCH_OPERATION_BYTES)
            memcpy(image + plan.operations[i].address - 0x400000, plan.operations[i].replacement, plan.operations[i].length);
    int overwritten = 0;
    for (size_t i = 0; i < plan.count; i++)
    {
        const PatchOperation *op = &plan.operations[i];
        if (op->type != PATCH_OPERATION_BYTES)
            continue;
        memcpy(at, image + op->address - 0x400000, op->length);
        overwritten += memcmp(at, op->replacement, op->length) != 0;
        assert(patch_site_ready(&plan, i, at));
        for (size_t k = 0; k < op->length; k++)
        {
            at[k] ^= 0x10;
            assert(!patch_site_ready(&plan, i, at));
            at[k] ^= 0x10;
        }
    }
    assert(overwritten > 0); /* Quick Store Rotation over Offline Mode */
}

/* An original copy holds other bytes at two places, and only these bytes count there. */
static void test_original(void)
{
    static PatchPlan plan;
    static const unsigned char code[] = {0xc1, 0xe1, 0x05}, sdk[] = {0x59, 0x13, 0x35, 0x00, 0x00, 0x13};
    unsigned char at[8192];
    int found = 0;
    Config c = defaults();
    assert(!build_patch_plan(&c, &plan));
    for (size_t i = 0; i < plan.count; i++)
    {
        const PatchOperation *op = &plan.operations[i];
        if (op->type != PATCH_OPERATION_BYTES)
            continue;
        const int is_code = op->address == 0x00c34048, is_sdk = op->address == 0x059e4c8a;
        /* Nowhere else, and not the one's bytes at the other. */
        memset(at, 0, sizeof(at));
        memcpy(at, is_code ? sdk : code, 3);
        assert(!patch_site_ready(&plan, i, at) && !patch_site_stays(&plan, i, at) && !patch_site_stays(&plan, i, op->replacement));
        if (!is_code && !is_sdk)
            continue;
        memcpy(at, is_code ? code : sdk, op->length);
        assert(patch_site_ready(&plan, i, at) && patch_site_stays(&plan, i, at) == is_sdk);
        for (size_t k = 0; k < op->length; k++)
            for (int bit = 0; bit < 8; bit++)
            {
                at[k] ^= (unsigned char)(1 << bit);
                assert(!patch_site_ready(&plan, i, at) && !patch_site_stays(&plan, i, at));
                at[k] ^= (unsigned char)(1 << bit);
            }
        found += is_code ? 1 : 10;
    }
    assert(found == 11);
}

static void test_takeover(void)
{
    /* Nothing to take over. */
    fresh();
    assert(!takeover_run(old_dir, new_dir, notice, sizeof(notice)) && !*notice && !has(new_dir, "migrated.txt"));

    /* 0.41: names. Dropped features turn nothing else on. */
    put(old_dir, "config.json", "{\"patches\": \"offline_mode,debug_settings,debug_environment\", " REST);
    put(old_dir, "race-info-display.json", "{\"hud\":1}");
    put(old_dir, "mods.json", "{\"mods\":1}");
    char path[256];
    snprintf(path, sizeof(path), "%s/career", old_dir);
    mkdir(path, 0755);
    put(path, "career.log", "x");
    snprintf(path, sizeof(path), "%s/career", new_dir);
    mkdir(path, 0755); /* empty folders of an earlier start do not count */
    snprintf(path, sizeof(path), "%s/career/backups", new_dir);
    mkdir(path, 0755);
    assert(takeover_run(old_dir, new_dir, notice, sizeof(notice)) == 1);
    assert(strstr(notice, "Debug Settings, Debug Environment"));
    Config c = loaded();
    assert(c.mask == FEATURE_BIT(FEATURE_OFFLINE_MODE));
    assert(c.preset == 3 && c.language == 1 && c.country == 43 && c.aspect == 1 && c.important_dismissed == 1 && c.temperature == 2);
    assert(!strcmp(get(new_dir, "race-info-display.json"), "{\"hud\":1}") && !strcmp(get(new_dir, "mods.json"), "{\"mods\":1}"));
    assert(has(new_dir, "career/career.log") && !has(old_dir, "career") && has(new_dir, "migrated.txt"));
    assert(has(old_dir, "MOVED-TO-GT7-EE.txt") && has(old_dir, "config.json") && has(old_dir, "mods.json"));
    /* Only once. */
    put(new_dir, "mods.json", "mine");
    assert(!takeover_run(old_dir, new_dir, notice, sizeof(notice)) && !*notice && !strcmp(get(new_dir, "mods.json"), "mine"));

    /* 0.40: the numeric mask, every bit on its own. */
    static const int here[] = {FEATURE_OFFLINE_MODE, -1, FEATURE_QUICK_STORE_ROTATION, FEATURE_UNLOCK_POWER_PACK,
                               FEATURE_UNLOCK_VEHICLE_DLCS, FEATURE_WHEEL_OFFSETS, FEATURE_RACE_INFO_DISPLAY,
                               FEATURE_OPENING_MOVIE_SKIP, -1, FEATURE_CLOCK_FIX, FEATURE_MUSIC_JINGLE_FILTER,
                               FEATURE_FREE_PHOTO_CAMERA};
    for (unsigned bit = 0; bit < 12; bit++)
    {
        char json[512];
        fresh();
        snprintf(json, sizeof(json), "{\"mask\": %u, " REST, 1u << bit);
        put(old_dir, "config.json", json);
        assert(takeover_run(old_dir, new_dir, notice, sizeof(notice)) == 1);
        assert(loaded().mask == (here[bit] < 0 ? 0 : FEATURE_BIT(here[bit])));
        assert((strstr(notice, "Not in this edition") != NULL) == (here[bit] < 0 || bit == 6));
    }

    /* Own files and own backups are kept. */
    fresh();
    put(old_dir, "config.json", "{\"patches\": \"\", " REST);
    put(old_dir, "mods.json", "old");
    put(new_dir, "mods.json", "mine");
    snprintf(path, sizeof(path), "%s/career", old_dir);
    mkdir(path, 0755);
    snprintf(path, sizeof(path), "%s/career", new_dir);
    mkdir(path, 0755);
    put(path, "career.log", "mine");
    assert(takeover_run(old_dir, new_dir, notice, sizeof(notice)) == 1 && !loaded().mask);
    assert(!strcmp(get(new_dir, "mods.json"), "mine") && !strcmp(get(new_dir, "career/career.log"), "mine") && has(old_dir, "career"));
    assert(strstr(notice, "backups of GT7Patcher are still in") && strstr(notice, old_dir));
    assert(strstr(get(old_dir, "MOVED-TO-GT7-EE.txt"), "it already had its own: mods.json"));

    /* A failed step is tried again and may replace what was written since. */
    fresh();
    put(old_dir, "config.json", "{\"patches\": \"clock_fix\", " REST);
    snprintf(path, sizeof(path), "%s/mods.json", old_dir);
    mkdir(path, 0755); /* a folder cannot be read as a file */
    assert(takeover_run(old_dir, new_dir, notice, sizeof(notice)) == -1 && *notice && !has(new_dir, "migrated.txt"));
    put(new_dir, "mods.json", "defaults");
    Config changed = loaded();
    changed.country = 5;
    assert(changed.mask == FEATURE_BIT(FEATURE_CLOCK_FIX) && !save_config(new_dir, &changed));
    rmdir(path);
    put(old_dir, "mods.json", "old");
    assert(takeover_run(old_dir, new_dir, notice, sizeof(notice)) == 1 && has(new_dir, "migrated.txt") && !has(new_dir, "migrate-retry.txt"));
    assert(!strcmp(get(new_dir, "mods.json"), "old") && loaded().country == 5);

    /* A damaged old file is not tried forever. */
    fresh();
    put(old_dir, "config.json", "{\"patches\": \"offline_mode\", \"country\": 999}");
    assert(!takeover_run(old_dir, new_dir, notice, sizeof(notice)) && strstr(notice, "damaged") && has(new_dir, "migrated.txt"));
    assert(loaded().mask == defaults().mask);
}

int main(void)
{
    assert(mkdtemp(base));
    snprintf(old_dir, sizeof(old_dir), "%s/gt7p", base);
    snprintf(new_dir, sizeof(new_dir), "%s/gt7-ee", base);
    test_names();
    test_form();
    test_file();
    test_plan();
    test_second_attempt();
    test_original();
    test_takeover();
    char command[256];
    snprintf(command, sizeof(command), "rm -rf %s", base);
    assert(!system(command));
    puts("settings: ok");
    return 0;
}
