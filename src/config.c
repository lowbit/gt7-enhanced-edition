/* SPDX-License-Identifier: GPL-3.0-only */
#include "config.h"
#include <errno.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <stdint.h>
#include <unistd.h>
#include <pthread.h>
#include "assets.h"
#include "career_hook.h"
#include "career_hook_blob.h"
#include "event_hook.h"
#include "live_bridge.h"

_Static_assert(sizeof(patch_sources) / sizeof(patch_sources[0]) == PATCH_COUNT, "feature list");

static pthread_mutex_t config_io_lock = PTHREAD_MUTEX_INITIALIZER;

/* The country patch needs a little code in the executable padding, which it
 * shares with the live bridge's bootstrap and Offline Mode's code. The aspect
 * ratio's two numbers sit after the event hook, in the padding behind GT7's
 * read-only data. */
enum
{
    COUNTRY_CAVE = 0x430ea10,
    ASPECT_CAVE = LIVE_IMAGE_BASE + EVENT_HOOK_RVA + EVENT_HOOK_SIZE
};
_Static_assert(COUNTRY_CAVE >= LIVE_IMAGE_BASE + LIVE_BOOT_RVA + LIVE_BOOT_RESERVED,
               "country code cave overlaps the live bridge's bootstrap region");
_Static_assert(ASPECT_CAVE + 8 <= LIVE_IMAGE_BASE + EVENT_HOOK_LIMIT, "aspect ratio cave fits");
_Static_assert(ASPECT_CAVE + 8 <= LIVE_IMAGE_BASE + CAREER_DATA_RVA && CAREER_DATA_RVA + CAREER_DATA_SIZE <= EVENT_HOOK_LIMIT,
               "career hook data fits behind it");


/* Video-output aspect-ratio overrides. GT7 keeps its design aspect as a
 * shared 16:9 float literal at RVA 0x04af7478 that feeds the camera
 * projection, the render-target sizing and many 2D scaling maths, so it
 * cannot be rewritten globally (that desyncs the output and blanks the
 * screen). The two symmetric camera-projection operands at
 * 0x921909/0x921911 are instead redirected to a private cave holding
 * +/-ratio, leaving the shared literal at 16:9. Order MUST match the
 * <select id="aspect"> options in web/index.html; index -1 leaves the
 * game's own value untouched. */
static const struct
{
    int w, h;
} aspect_ratios[] =
    {{16, 10}, {21, 9}, {32, 9}, {3, 2}, {4, 3}, {5, 4}, {2, 1}, {235, 100}, {239, 100}};
_Static_assert(sizeof(aspect_ratios) / sizeof(aspect_ratios[0]) == ASPECT_COUNT,
               "aspect ratio table size must match ASPECT_COUNT");
static float aspect_value(int i) { return (float)aspect_ratios[i].w / (float)aspect_ratios[i].h; }

/* A fresh install: Offline Mode, the clock fix and the way to skip the opening movie, started with the payload.
 * Everything that changes the game's own display settings stays off. */
Config defaults(void)
{
    return (Config){.mask = FEATURE_BIT(FEATURE_OFFLINE_MODE) | FEATURE_BIT(FEATURE_CLOCK_FIX) |
                            FEATURE_BIT(FEATURE_OPENING_MOVIE_SKIP),
                    .language = -1, .country = -1, .power = 2, .torque = 2, .temperature = 1,
                    .autostart = 1, .aspect = -1, .career_check = 1};
}
int valid_config(const Config *c)
{
    return c->mask <= (1U << PATCH_COUNT) - 1 &&
           c->preset >= 0 && c->preset <= 5 && c->units >= 0 && c->units <= 1 &&
           c->language >= -1 && c->language <= 26 && c->country >= -1 && c->country < (int)(sizeof(country_codes) / sizeof(country_codes[0])) &&
           c->speed >= 0 && c->speed <= 1 &&
           c->mass >= 0 && c->mass <= 1 && c->power >= 0 && c->power <= 2 &&
           c->torque >= 0 && c->torque <= 2 && c->temperature >= 1 && c->temperature <= 2 && c->autostart >= 0 && c->autostart <= 1 && c->important_dismissed >= 0 && c->important_dismissed <= 1 && c->aspect >= -1 && c->aspect < ASPECT_COUNT &&
           c->career_check >= 0 && c->career_check <= 1;
}
/* The numeric settings: form keys and config.json keys are the same. */
static const struct
{
    const char *key;
    size_t offset;
} settings[] = {
    {"preset", offsetof(Config, preset)},
    {"units", offsetof(Config, units)},
    {"language", offsetof(Config, language)},
    {"speed", offsetof(Config, speed)},
    {"mass", offsetof(Config, mass)},
    {"power", offsetof(Config, power)},
    {"torque", offsetof(Config, torque)},
    {"temperature", offsetof(Config, temperature)},
    {"autostart", offsetof(Config, autostart)},
    {"country", offsetof(Config, country)},
    {"aspect", offsetof(Config, aspect)},
    {"important", offsetof(Config, important_dismissed)},
    {"career_check", offsetof(Config, career_check)},
};
enum
{
    SETTING_COUNT = sizeof(settings) / sizeof(settings[0])
};
static int *setting(Config *c, unsigned i) { return (int *)((char *)c + settings[i].offset); }

/* Reads a comma-separated list of feature names. Names that do not exist are
 * added to unknown, or refused when unknown is NULL. */
static int read_features(char *list, unsigned *mask, char *unknown, size_t unknown_size)
{
    char *state = NULL;
    *mask = 0;
    for (char *name = strtok_r(list, " ,", &state); name; name = strtok_r(NULL, " ,", &state))
    {
        unsigned i = 0;
        while (i < PATCH_COUNT && strcmp(name, feature_source(i)))
            i++;
        if (i < PATCH_COUNT)
            *mask |= FEATURE_BIT(i);
        else if (!unknown)
            return -1;
        else
        {
            size_t used = strlen(unknown);
            snprintf(unknown + used, unknown_size - used, "%s%s", used ? "," : "", name);
        }
    }
    return 0;
}

int parse_config(const char *body, Config *c)
{
    char copy[1024], *state = NULL;
    unsigned seen = 0;
    Config next = *c;
    size_t length = 0;
    /* Browsers send the commas of the feature list as %2C. */
    for (const char *p = body; *p; length++)
    {
        if (length + 1 >= sizeof(copy))
            return -1;
        int comma = !strncasecmp(p, "%2C", 3);
        copy[length] = comma ? ',' : *p;
        p += comma ? 3 : 1;
    }
    copy[length] = 0;
    for (char *item = strtok_r(copy, "&", &state); item; item = strtok_r(NULL, "&", &state))
    {
        char *value = strchr(item, '=');
        if (!value)
            return -1;
        *value++ = 0;
        unsigned i = 0;
        if (!strcmp(item, "patches"))
        {
            i = SETTING_COUNT;
            if (read_features(value, &next.mask, NULL, 0))
                return -1;
        }
        else
        {
            char *end;
            long number = strtol(value, &end, 10);
            while (i < SETTING_COUNT && strcmp(item, settings[i].key))
                i++;
            if (i == SETTING_COUNT || !*value || *end || number < -1 || number > 255)
                return -1;
            *setting(&next, i) = (int)number;
        }
        if (seen & (1U << i))
            return -1;
        seen |= 1U << i;
    }
    if (!seen || !valid_config(&next))
        return -1;
    *c = next;
    return 0;
}
static void store(unsigned char *b, uint32_t a, uint32_t target, uint32_t value)
{
    b[0] = 0xc7;
    b[1] = 5;
    int32_t displacement = (int32_t)(target - (a + 10));
    memcpy(b + 2, &displacement, 4);
    memcpy(b + 6, &value, 4);
}
static void put32(unsigned char *b, int32_t v) { memcpy(b, &v, 4); }
uint64_t site_checksum(const unsigned char *bytes, size_t length)
{
    uint64_t sum = UINT64_C(0xcbf29ce484222325); /* FNV-1a */
    for (size_t i = 0; i < length; i++)
        sum = (sum ^ bytes[i]) * UINT64_C(0x100000001b3);
    return sum;
}
static int plan_add(PatchPlan *plan, uintptr_t address, const unsigned char *replacement,
                    size_t length, const char *name)
{
    if (plan->count >= PATCH_PLAN_MAX_OPERATIONS)
        return -1;
    for (size_t i = 0; i < sizeof(clean_sites) / sizeof(clean_sites[0]); i++)
        if (clean_sites[i].address == address && clean_sites[i].length == length)
        {
            plan->operations[plan->count++] = (PatchOperation){PATCH_OPERATION_BYTES, address, clean_sites[i].checksum,
                                                               replacement, length, name};
            return 0;
        }
    return -1; /* tools/clean_sites.py does not know this site */
}
/* data/clean_sites.json comes from a copy that was made to run on older firmware. The game as it was
 * sold, on disc or from the store, holds other bytes at these places of ours, and only these count. */
typedef struct
{
    uint32_t address, length;
    unsigned char bytes[6];
    int stays; /* nothing is written there */
} OriginalBytes;
static const OriginalBytes original_copy[] = {
    /* How the game mounts its driver and livery file when it sets them up: a missing one is made.
     * Offline Mode wants none made, and the other copy holds its bytes already. */
    {0x00c34048, 3, {0xc1, 0xe1, 0x05}, 0},
    /* The SDK version, 13.00. The system has read it before the patches go in. */
    {ORIGINAL_SDK_RVA + LIVE_IMAGE_BASE, SDK_BYTES, {0x59, 0x13, 0x35, 0x00, 0x00, 0x13}, 1},
};
static const OriginalBytes *original_bytes(const PatchOperation *op, const unsigned char *current)
{
    for (size_t i = 0; i < sizeof(original_copy) / sizeof(original_copy[0]); i++)
        if (op->address == original_copy[i].address && op->length == original_copy[i].length &&
            !memcmp(current, original_copy[i].bytes, op->length))
            return &original_copy[i];
    return NULL;
}
int patch_site_clean(const PatchPlan *plan, size_t index, const unsigned char *current)
{
    return site_checksum(current, plan->operations[index].length) == plan->operations[index].clean;
}
int patch_site_ready(const PatchPlan *plan, size_t index, const unsigned char *current)
{
    const PatchOperation *op = &plan->operations[index];
    if (patch_site_clean(plan, index, current) || original_bytes(op, current))
        return 1;
    for (size_t i = 0; i < op->length; i++)
    {
        unsigned char last = op->replacement[i];
        for (size_t j = index + 1; j < plan->count; j++)
        {
            const PatchOperation *later = &plan->operations[j];
            if (later->type == PATCH_OPERATION_BYTES && op->address + i - later->address < later->length)
                last = later->replacement[op->address + i - later->address];
        }
        if (current[i] != last)
            return 0;
    }
    return 1;
}
int patch_site_original(const PatchPlan *plan, size_t index, const unsigned char *current)
{
    return original_bytes(&plan->operations[index], current) != NULL;
}
static int two_digits(unsigned char value) { return value < 0xa0 && (value & 15) < 10; }
int patch_site_other_sdk(const PatchPlan *plan, size_t index, const unsigned char *current)
{
    /* The upper half of the PS4's number, then the PS5's: 59 13, 35 00 00 13 is 13.59 and 13.00.0035. */
    return plan->operations[index].address == ORIGINAL_SDK_RVA + LIVE_IMAGE_BASE && plan->operations[index].length == SDK_BYTES &&
           two_digits(current[0]) && current[1] == 0x13 && two_digits(current[2]) && !current[3] && two_digits(current[4]) && current[5] == 0x13;
}
int patch_site_stays(const PatchPlan *plan, size_t index, const unsigned char *current)
{
    const OriginalBytes *original = original_bytes(&plan->operations[index], current);
    return (original && original->stays) || patch_site_other_sdk(plan, index, current);
}
static unsigned char *plan_bytes(PatchPlan *plan, size_t length)
{
    unsigned char *result;
    if (length > sizeof(plan->generated) - plan->generated_used)
        return NULL;
    result = plan->generated + plan->generated_used;
    plan->generated_used += length;
    return result;
}
static int add_generated(PatchPlan *plan, uintptr_t address, const unsigned char *bytes,
                         size_t length, const char *name)
{
    unsigned char *copy = plan_bytes(plan, length);
    if (!copy)
        return -1;
    memcpy(copy, bytes, length);
    return plan_add(plan, address, copy, length, name);
}
/* Only for a game loaded at LIVE_IMAGE_BASE: the stub compares a return address. */
static int add_country(PatchPlan *plan, int country)
{
    const uint32_t site = 0x3b97047;
    unsigned char stub[] = {
        0xc4, 0xa1, 0x7c, 0x11, 0x84, 0x20, 0xd8, 0x03, 0x00, 0x00, /* displaced store */
        0x9c,                                                       /* pushfq */
        0x41, 0x83, 0xff, 0x00,                                     /* cmp r15d, 0 */
        0x75, 0x15,                                                 /* jne restore */
        0x48, 0x81, 0x7d, 0x08, 0x1e, 0x6c, 0xb9, 0x03,             /* cmp [rbp+8], 0x3b96c1e */
        0x75, 0x0b,                                                 /* jne restore */
        0xc7, 0x84, 0x20, 0xf8, 0x03, 0x00, 0x00, 0, 0, 0, 0,       /* store alpha-2 + NUL */
        0x9d,                                                       /* popfq */
        0xe9, 0, 0, 0, 0};
    unsigned char jump[] = {0xe9, 0, 0, 0, 0, 0x90, 0x90, 0x90, 0x90, 0x90};
    memcpy(stub + 34, country_codes[country], 2);
    put32(stub + sizeof(stub) - 4,
          (int32_t)(site + sizeof(jump) - (COUNTRY_CAVE + sizeof(stub))));
    put32(jump + 1, (int32_t)(COUNTRY_CAVE - (site + 5)));
    return add_generated(plan, COUNTRY_CAVE, stub, sizeof(stub), "Player country") ||
           add_generated(plan, site, jump, sizeof(jump), "Player country");
}
/* Offline, every download fails, and returning to the World Map waits for
 * several of them. Give up on a host name after 250 ms per attempt instead of
 * 5 s, and wait 10 ms instead of 100 ms between tries; the number of tries
 * stays the same (found by neonoxd, gt7patcher issue 14). All in microseconds. */
static const struct
{
    uintptr_t address;
    uint32_t replacement;
} offline_waits[] = {
    {0x00cf434d, 250000}, /* sceNetResolverStartNtoa timeout, was 5000000 */
    {0x00466a44, 10000},  /* download retry: delay, was 100000 */
    {0x00466a5c, 10000},  /* download retry: longest delay, was 100000 */
};
static int add_offline_waits(PatchPlan *plan)
{
    for (unsigned i = 0; i < sizeof(offline_waits) / sizeof(offline_waits[0]); i++)
        if (plan_add(plan, offline_waits[i].address, (const unsigned char *)&offline_waits[i].replacement,
                     sizeof(uint32_t), "Offline Mode (network waits)"))
            return -1;
    return 0;
}
/* The career check changes five places of Offline Mode's code, so it goes in after it. */
static int add_career_check(PatchPlan *plan)
{
    static const char name[] = "Offline Mode (career check)";
    if (plan_add(plan, LIVE_IMAGE_BASE + CAREER_CODE_RVA, career_code, sizeof(career_code), name))
        return -1;
    plan->career_data = plan->generated + plan->generated_used;
    if (add_generated(plan, LIVE_IMAGE_BASE + CAREER_DATA_RVA, career_data, sizeof(career_data), name))
        return -1;
    for (unsigned i = 0; i < sizeof(career_sites) / sizeof(career_sites[0]); i++)
        if (plan_add(plan, career_sites[i].address, career_sites[i].bytes, career_sites[i].length, name))
            return -1;
    return 0;
}

int build_patch_plan(const Config *c, PatchPlan *plan)
{
    if (!c || !plan || !valid_config(c))
        return -1;
    memset(plan, 0, sizeof(*plan));
    unsigned mask = c->mask;
    if (!(mask & FEATURE_BIT(FEATURE_OFFLINE_MODE)))
        mask &= ~FEATURE_BIT(FEATURE_QUICK_STORE_ROTATION);
    int country = c->country;
    if (mask & FEATURE_BIT(FEATURE_UNLOCK_VEHICLE_DLCS))
    {
        /* Its code fills the padding that these need. */
        const unsigned bridge = FEATURE_BIT(FEATURE_RACE_INFO_DISPLAY) | FEATURE_BIT(FEATURE_WHEEL_OFFSETS);
        plan->skipped = mask & bridge || country >= 0;
        mask &= ~bridge;
        country = -1;
    }
    for (unsigned i = 0; i < PATCH_COUNT; i++)
        if (mask & FEATURE_BIT(i))
        {
            if (i == FEATURE_RACE_INFO_DISPLAY)
                plan->live_bridge = 1;
            else if (i == FEATURE_CLOCK_FIX)
            {
                plan->operations[plan->count++] = (PatchOperation){.type = PATCH_OPERATION_CLOCK_FIX, .name = feature_name(i)};
            }
            else
                for (unsigned j = patch_offsets[i]; j < patch_offsets[i] + patch_counts[i]; j++)
                    if (plan_add(plan, patch_definitions[j].address, patch_definitions[j].replacement,
                                 patch_definitions[j].length, feature_name(i)))
                        return -1;
            if (i == FEATURE_OFFLINE_MODE && (add_offline_waits(plan) || (c->career_check && add_career_check(plan))))
                return -1;
        }
    plan->wheel_runtime = (mask & FEATURE_BIT(FEATURE_WHEEL_OFFSETS)) != 0;
    if (c->units)
    {
        unsigned char bytes[71];
        uint32_t values[] = {c->speed, c->power, c->torque, 3, c->temperature, 0, c->mass};
        for (unsigned i = 0; i < 7; i++)
            store(bytes + i * 10, 0xc22060 + i * 10, 0x611aecc + i * 4, values[i]);
        bytes[70] = 0xc3;
        if (add_generated(plan, 0xc22060, bytes, sizeof(bytes), "Display units"))
            return -1;
        const uint32_t addresses[] = {0x1c4e7f0, 0x1c4e800, 0x1c4e810, 0x1c4e820};
        const uint32_t targets[] = {0x611aed0, 0x611aedc, 0x611aed4, 0x611aecc};
        const uint32_t values2[] = {c->power, c->temperature, c->torque, c->speed};
        for (unsigned i = 0; i < 4; i++)
        {
            unsigned char value[11];
            store(value, addresses[i], targets[i], values2[i]);
            value[10] = 0xc3;
            if (add_generated(plan, addresses[i], value, sizeof(value), "Display units"))
                return -1;
        }
    }
    if (c->language >= 0)
    {
        unsigned char bytes[] = {0xbf, 0, 0, 0, 0};
        uint32_t language = (uint32_t)c->language;
        memcpy(bytes + 1, &language, sizeof(language));
        if (add_generated(plan, 0xc21e93, bytes, sizeof(bytes), "Game language"))
            return -1;
        bytes[0] = 0xeb;
        bytes[1] = 3;
        if (add_generated(plan, 0xc21e98, bytes, 2, "Game language"))
            return -1;
    }
    if (country >= 0 && add_country(plan, country))
        return -1;
    if (c->aspect >= 0)
    {
        /* The displacements of two loads: the ratio and its negative. */
        const uint32_t sites[] = {0x92190d, 0x921915};
        float values[] = {aspect_value(c->aspect), -aspect_value(c->aspect)};
        for (unsigned i = 0; i < 2; i++)
        {
            unsigned char displacement[4];
            put32(displacement, (int32_t)(ASPECT_CAVE + 4 * i - (sites[i] + 4)));
            if (add_generated(plan, sites[i], displacement, sizeof(displacement), "Video aspect ratio"))
                return -1;
        }
        if (add_generated(plan, ASPECT_CAVE, (const unsigned char *)values, sizeof(values), "Video aspect ratio"))
            return -1;
    }
    return 0;
}
static int save_config_unlocked(const char *root, const Config *c)
{
    char path[512], temp[520];
    char patches[512];
    size_t patch_length = 0;
    patches[0] = 0;
    for (unsigned i = 0; i < PATCH_COUNT; i++)
        if (c->mask & FEATURE_BIT(i))
        {
            int written = snprintf(patches + patch_length, sizeof(patches) - patch_length,
                                   "%s%s", patch_length ? "," : "", feature_source(i));
            if (written < 0 || (size_t)written >= sizeof(patches) - patch_length)
                return -1;
            patch_length += (size_t)written;
        }
    if (snprintf(path, sizeof(path), "%s/config.json", root) >= (int)sizeof(path))
        return -1;
    snprintf(temp, sizeof(temp), "%s.tmp", path);
    FILE *f = fopen(temp, "wb");
    if (!f)
        return -1;
    int r = fprintf(f,
                    "{\n  \"patches\": \"%s\",\n  \"preset\": %d,\n  \"units\": %d,\n"
                    "  \"language\": %d,\n  \"speed\": %d,\n  \"mass\": %d,\n"
                    "  \"power\": %d,\n  \"torque\": %d,\n  \"temperature\": %d,\n"
                    "  \"autostart\": %d,\n  \"country\": %d,\n  \"aspect\": %d,\n  \"important\": %d,\n  \"career_check\": %d\n}\n",
                    patches, c->preset, c->units, c->language, c->speed, c->mass, c->power,
                    c->torque, c->temperature, c->autostart, c->country, c->aspect,
                    c->important_dismissed, c->career_check) < 0;
    if (fflush(f) || fsync(fileno(f)))
        r = -1;
    if (fclose(f) || r || rename(temp, path))
    {
        unlink(temp);
        return -1;
    }
    return 0;
}
int save_config(const char *root, const Config *c)
{
    int r;
    pthread_mutex_lock(&config_io_lock);
    r = save_config_unlocked(root, c);
    pthread_mutex_unlock(&config_io_lock);
    return r;
}
int json_number(const char *json, const char *key, long *value)
{
    char needle[32];
    const char *p;
    char *end;
    if (snprintf(needle, sizeof(needle), "\"%s\"", key) >= (int)sizeof(needle))
        return -1;
    p = strstr(json, needle);
    if (!p || !(p = strchr(p + strlen(needle), ':')))
        return -1;
    p++;
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')
        p++;
    *value = strtol(p, &end, 10);
    return end == p ? -1 : 0;
}

static int json_string(const char *json, const char *key, char *value, size_t size)
{
    char needle[32];
    const char *p, *end;
    size_t length;
    if (snprintf(needle, sizeof(needle), "\"%s\"", key) >= (int)sizeof(needle))
        return -1;
    p = strstr(json, needle);
    if (!p || !(p = strchr(p + strlen(needle), ':')))
        return -1;
    p++;
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')
        p++;
    if (*p++ != '"' || !(end = strchr(p, '"')))
        return -1;
    length = (size_t)(end - p);
    if (length >= size)
        return -1;
    memcpy(value, p, length);
    value[length] = 0;
    return 0;
}

int read_config_json(const char *json, Config *c, char *unknown, size_t unknown_size)
{
    char features[512];
    Config next = *c;
    long value;
    if (!json_string(json, "patches", features, sizeof(features)) &&
        read_features(features, &next.mask, unknown, unknown_size))
        return -1;
    for (unsigned i = 0; i < SETTING_COUNT; i++)
        if (!json_number(json, settings[i].key, &value))
            *setting(&next, i) = value < -1 || value > 255 ? 255 : (int)value;
    if (json[strspn(json, " \t\r\n")] != '{' || !valid_config(&next))
        return -1;
    *c = next;
    return 0;
}

static int load_config_unlocked(const char *root, Config *c)
{
    char path[512], json[4096], unknown[256] = "";
    if (snprintf(path, sizeof(path), "%s/config.json", root) >= (int)sizeof(path))
        return -1;
    FILE *file = fopen(path, "rb");
    if (!file)
        return errno == ENOENT ? 1 : -1;
    size_t size = fread(json, 1, sizeof(json) - 1, file);
    int valid = feof(file) && !ferror(file) && !memchr(json, 0, size);
    fclose(file);
    json[size] = 0;
    *c = defaults();
    return valid ? read_config_json(json, c, unknown, sizeof(unknown)) : -1;
}

int load_config(const char *root, Config *c)
{
    int r;
    pthread_mutex_lock(&config_io_lock);
    r = load_config_unlocked(root, c);
    pthread_mutex_unlock(&config_io_lock);
    return r;
}

int initialize_config(const char *root, Config *c)
{
    char path[512], kept[520];
    int result = load_config(root, c), invalid = result < 0;
    if (!result)
        return 0;
    if (invalid)
    {
        snprintf(path, sizeof(path), "%s/config.json", root);
        snprintf(kept, sizeof(kept), "%s/config.invalid.json", root);
        if (rename(path, kept))
            return -1;
    }
    *c = defaults();
    return save_config(root, c) ? -1 : invalid;
}
const char *feature_name(unsigned i) { return patch_names[i]; }
const char *feature_note(unsigned i) { return patch_notes[i]; }
const char *feature_source(unsigned i) { return patch_sources[i]; }
