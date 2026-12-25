/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include <stdio.h>
#include <stddef.h>
#include <stdint.h>
/* Features the player can turn on, one mask bit each. The mask never leaves the
 * payload: config.json and the web interface use the source names (see
 * PATCH_SOURCES in generate.py, same order). Patches go in in this order, and
 * Quick Store Rotation changes code that Offline Mode writes. */
enum
{
    FEATURE_OFFLINE_MODE,
    FEATURE_QUICK_STORE_ROTATION,
    FEATURE_UNLOCK_POWER_PACK,
    FEATURE_UNLOCK_VEHICLE_DLCS,
    FEATURE_WHEEL_OFFSETS,
    /* Runtime only: the live bridge hides HUD items and adds the menu rows. */
    FEATURE_RACE_INFO_DISPLAY,
    FEATURE_OPENING_MOVIE_SKIP,
    /* No byte patch: the engine resolves libSceRtc in the game at launch and
     * retargets the clock source of sceRtcGetCurrentTick. */
    FEATURE_CLOCK_FIX,
    FEATURE_MUSIC_JINGLE_FILTER,
    FEATURE_FREE_PHOTO_CAMERA,
    FEATURE_DOWNSHIFT_ANY_SPEED,
    PATCH_COUNT
};
#define FEATURE_BIT(feature) (1U << (feature))
/* The screen shapes, in the order of SHAPES in web/js/settings.js. -1 leaves
 * the game's own 16:9. */
#define ASPECT_COUNT 9
typedef struct
{
    unsigned mask;
    int preset, units, language, country, speed, mass, power, torque, temperature, autostart, important_dismissed;
    int aspect;
    int career_check; /* career_hook.h; 0 leaves Offline Mode as it is without it */
} Config;
typedef struct
{
    uintptr_t address;
    const unsigned char *replacement;
    size_t length;
} PatchDefinition;
typedef enum
{
    PATCH_OPERATION_BYTES,
    PATCH_OPERATION_CLOCK_FIX
} PatchOperationType;
typedef struct
{
    PatchOperationType type;
    uintptr_t address;
    uint64_t clean; /* checksum of the game's own bytes */
    const unsigned char *replacement;
    size_t length;
    const char *name;
} PatchOperation;
#define PATCH_PLAN_MAX_OPERATIONS 1024
typedef struct
{
    PatchOperation operations[PATCH_PLAN_MAX_OPERATIONS];
    size_t count;
    int live_bridge, wheel_runtime;
    int skipped;    /* features that do not fit next to Unlock Vehicle DLC were left out */
    unsigned char *career_data; /* career_data of the career hook, or NULL; starts with CareerChoices */
    unsigned char generated[2048];
    size_t generated_used;
} PatchPlan;
Config defaults(void);
int valid_config(const Config *c);
/* Applies the keys of a form body to c. Returns -1, with c unchanged, when a
 * key, feature or value is unknown. */
int parse_config(const char *body, Config *c);
/* Reads the settings in a config.json text into c; keys it lacks keep c's
 * values. Feature names that do not exist here are skipped and listed in
 * unknown, separated by commas. */
int read_config_json(const char *json, Config *c, char *unknown, size_t unknown_size);
int json_number(const char *json, const char *key, long *value);
int build_patch_plan(const Config *c, PatchPlan *plan);
uint64_t site_checksum(const unsigned char *bytes, size_t length);
/* Whether the bytes at an operation's address are the clean game's, those of an
 * original copy (disc or store), or what this whole plan leaves there (from an
 * attempt a moment earlier). */
int patch_site_ready(const PatchPlan *plan, size_t index, const unsigned char *current);
/* The clean game's bytes. */
int patch_site_clean(const PatchPlan *plan, size_t index, const unsigned char *current);
/* Those of an original copy. */
int patch_site_original(const PatchPlan *plan, size_t index, const unsigned char *current);
/* An original copy keeps its own bytes at this place. */
int patch_site_stays(const PatchPlan *plan, size_t index, const unsigned char *current);
/* The place of the SDK version holds another 13.xx than the known original copy. That one place says nothing
 * then: whether this is an original copy, too, the other places have to say. An older version is a backport's. */
#define ORIGINAL_SDK_RVA 0x55e4c8au
#define SDK_BYTES 6
int patch_site_other_sdk(const PatchPlan *plan, size_t index, const unsigned char *current);
int save_config(const char *root, const Config *c);
int load_config(const char *root, Config *c);
/* Loads config.json, or creates it with the defaults. An unreadable file is
 * kept as config.invalid.json and replaced by the defaults (returns 1). */
int initialize_config(const char *root, Config *c);
const char *feature_name(unsigned i);
const char *feature_note(unsigned i);
const char *feature_source(unsigned i);
