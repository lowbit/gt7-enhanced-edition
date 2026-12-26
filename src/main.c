/* SPDX-License-Identifier: GPL-3.0-only */
#include "config.h"
#include "live_bridge.h"
#include "mods.h"
#include "overlay.h"
#include "report.h"
#include "page.h"
#include "career_start.h"
#include "paths.h"
#include "title.h"
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <unistd.h>
#ifdef PS5
#include <sys/sysctl.h>
#include <sys/syscall.h>
#include <sys/user.h>
#include <ps5/kernel.h>
#include <stdatomic.h>
#include "career_jobs.h"
#include "cleaner.h"
#include "dealers.h"
#include "engine.h"
#include "form.h"
#include "notify.h"
#include "startup.h"
#include "takeover.h"

typedef struct
{
    uint32_t app_id;
    uint64_t unknown1;
    char title_id[10];
    uint32_t apptype;
    char unknown2[0x36];
} AppInfo;
extern int sceKernelGetAppInfo(pid_t, AppInfo *);
#endif
#define VERSION "1.1.1"
extern const char payload_version[]; /* for start.c */
const char payload_version[] = VERSION;
#ifndef PORT
#define PORT 7210
#endif
static const char *root = DATA_DIR;
static char token[33], message[256] = "";
static Config config;
static int feature_on(unsigned feature) { return (config.mask & FEATURE_BIT(feature)) != 0; }

static volatile sig_atomic_t stopping;
#ifdef PS5
static atomic_int startup_pending;
static int update_notification_sent;
static pthread_t startup_thread;
static int startup_thread_created;
static int icon_leaves; /* the player stops for good */
#endif
static void stop(int sig)
{
    (void)sig;
    stopping = 1;
}
/* Rest mode can invalidate an existing listening socket while the payload
 * process itself survives.  Keep socket creation in one place so the main
 * loop can recover the web endpoint instead of exiting on the first EBADF or
 * ENOTSOCK returned by select/accept after wake. */
static int open_listener(unsigned port)
{
    int s = socket(AF_INET, SOCK_STREAM, 0);
    if (s < 0)
        return -1;
    int opt = 1;
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));
    struct sockaddr_in a = {0};
    a.sin_family = AF_INET;
    a.sin_port = htons((uint16_t)port);
#ifdef PS5
    a.sin_addr.s_addr = htonl(INADDR_ANY);
#else
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
#endif
    if (bind(s, (void *)&a, sizeof(a)) || listen(s, 8))
    {
        close(s);
        return -1;
    }
    return s;
}
static int transfer(int fd, const void *data, size_t n)
{
    const char *p = data;
    while (n)
    {
        ssize_t r = send(fd, p, n, 0);
        if (r < 0 && errno == EINTR)
            continue;
        if (r <= 0)
            return -1;
        p += r;
        n -= (size_t)r;
    }
    return 0;
}
static void response(int fd, int code, const char *type, const char *body)
{
    char h[512];
    size_t n = strlen(body);
    int z = snprintf(h, sizeof(h), "HTTP/1.1 %d %s\r\nContent-Type: %s\r\nContent-Length: %zu\r\nCache-Control: no-store\r\nX-Content-Type-Options: nosniff\r\nContent-Security-Policy: frame-ancestors 'none'\r\nConnection: close\r\n\r\n", code, code == 200 ? "OK" : "Error", type, n);
    if (z > 0 && (size_t)z < sizeof(h) && !transfer(fd, h, (size_t)z))
        transfer(fd, body, n);
    if (code == 200)
        return;
    /* A refused request can have a body that nobody read. Closed like that, the
     * connection is reset and the answer can be lost on its way. */
    struct timeval wait = {0, 200000};
    char rest[4096];
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &wait, sizeof(wait));
    shutdown(fd, SHUT_WR);
    for (int i = 0; i < 16 && recv(fd, rest, sizeof(rest), 0) > 0; i++)
        ;
}
/* The pages are stored packed; every browser takes gzip. */
static void page_response(int fd, const unsigned char *page, size_t n)
{
    char h[384];
    int z = snprintf(h, sizeof(h), "HTTP/1.1 200 OK\r\nContent-Type: text/html; charset=utf-8\r\nContent-Encoding: gzip\r\nContent-Length: %zu\r\nCache-Control: no-store\r\nX-Content-Type-Options: nosniff\r\nContent-Security-Policy: frame-ancestors 'none'\r\nConnection: close\r\n\r\n", n);
    if (z > 0 && (size_t)z < sizeof(h) && !transfer(fd, h, (size_t)z))
        transfer(fd, page, n);
}
#if defined(PS5) && defined(GT7_DIAGNOSTICS)
/* Convert the JSON-like property maps embedded in resolved VM binding objects
 * into a small, read-only feed for the PowerShell inspector.  The objects are
 * not assumed to have a fixed C layout: only quoted keys followed by a colon
 * and scalar JSON values are emitted.  Binary metadata and unresolved values
 * are deliberately skipped. */
static int binding_json_escape(char *out, size_t cap, size_t *at, const unsigned char *s, size_t n)
{
    for (size_t i = 0; i < n; i++)
    {
        unsigned char c = s[i];
        if (c == '"' || c == '\\')
        {
            if (*at + 2 >= cap)
                return -1;
            out[(*at)++] = '\\';
            out[(*at)++] = (char)c;
        }
        else if (c >= 0x20 && c < 0x7f)
        {
            if (*at + 1 >= cap)
                return -1;
            out[(*at)++] = (char)c;
        }
    }
    return 0;
}
#define LIVE_BINDING_MAX_ROWS 1200u
static int binding_emit_rows(char *out, size_t cap, size_t *at, const unsigned char *raw, size_t len, uintptr_t source, unsigned *rows)
{
    for (size_t i = 1; i + 4 < len; i++)
    {
        if (*rows >= LIVE_BINDING_MAX_ROWS)
            return 0;
        /* Serialized property maps are frequently embedded after a binary
         * header, so the opening quote need not be immediately preceded by
         * '{' or ','. The key/colon/scalar grammar below is the validation. */
        if (raw[i] != '"')
            continue;
        size_t ks = i + 1;
        while (i + 1 < len && raw[i + 1] != '"' && raw[i + 1] >= 0x20 && raw[i + 1] < 0x7f)
            i++;
        if (i + 1 >= len || raw[i + 1] != '"' || i == ks || i + 1 - ks > 96 || i + 2 >= len || raw[i + 2] != ':')
            continue;
        size_t vs = i + 3;
        while (vs < len && (raw[vs] == ' ' || raw[vs] == '\t' || raw[vs] == '\r' || raw[vs] == '\n'))
            vs++;
        if (vs >= len)
            continue;
        if (raw[vs] == '{' || raw[vs] == '[')
            continue; /* nested object/array: not scalar */
        size_t ve = vs;
        if (raw[vs] == '"')
        {
            ve = vs + 1;
            int esc = 0;
            for (; ve < len; ve++)
            {
                if (!esc && raw[ve] == '"')
                    break;
                esc = !esc && raw[ve] == '\\';
                if (raw[ve] != '\\')
                    esc = 0;
            }
            if (ve >= len)
                continue;
            ve++;
        }
        else
        {
            if (raw[vs] != '-' && (raw[vs] < '0' || raw[vs] > '9') && raw[vs] != 't' && raw[vs] != 'f' && raw[vs] != 'n')
                continue;
            while (ve < len && raw[ve] != ',' && raw[ve] != '}' && raw[ve] != '\r' && raw[ve] != '\n' && raw[ve] >= 0x20 && raw[ve] < 0x7f)
                ve++;
            while (ve > vs && (raw[ve - 1] == ' ' || raw[ve - 1] == '\t'))
                ve--;
            if (ve == vs)
                continue;
        }
        if (*at + 256 + (i - ks) + (ve - vs) >= cap - 1)
            return -1;
        if (*rows)
            out[(*at)++] = ',';
        int n = snprintf(out + *at, cap - *at, "{\"name\":\"");
        if (n < 0)
            return -1;
        *at += (size_t)n;
        if (binding_json_escape(out, cap, at, raw + ks, i + 1 - ks))
            return -1;
        n = snprintf(out + *at, cap - *at, "\",\"value\":");
        if (n < 0)
            return -1;
        *at += (size_t)n;
        if (raw[vs] == '"')
        {
            out[(*at)++] = '"';
            if (binding_json_escape(out, cap, at, raw + vs + 1, (ve - vs) - 2))
                return -1;
            out[(*at)++] = '"';
        }
        else
        {
            memcpy(out + *at, raw + vs, ve - vs);
            *at += ve - vs;
        }
        n = snprintf(out + *at, cap - *at, ",\"source\":\"0x%llx\"}", (unsigned long long)source);
        if (n < 0)
            return -1;
        *at += (size_t)n;
        (*rows)++;
        i = ve;
    }
    return 0;
}
static int binding_emit_names(char *out, size_t cap, size_t *at, const unsigned char *raw, size_t len, uintptr_t source, unsigned *rows)
{
    for (size_t i = 0; i < len;)
    {
        if (*rows >= LIVE_BINDING_MAX_ROWS)
            return 0;
        while (i < len && (raw[i] < 0x20 || raw[i] >= 0x7f))
            i++;
        size_t start = i;
        while (i < len && raw[i] >= 0x20 && raw[i] < 0x7f)
            i++;
        size_t n = i - start;
        if (n < 5 || n > 96)
            continue;
        char name[97];
        memcpy(name, raw + start, n);
        name[n] = 0;
        if (!strchr(name, '_') || strchr(name, '/') || strchr(name, '.') || strchr(name, ':') || strchr(name, '?'))
            continue;
        if (!strncmp(name, "pdx", 3) && name[3])
        {
            memmove(name, name + 3, n - 2);
            n -= 3;
        }
        else if (!strncmp(name, "pd", 2) && name[2])
        {
            memmove(name, name + 2, n - 1);
            n -= 2;
        }
        if (n < 5 || !name[0])
            continue;
        if (*at + 256 + n >= cap - 1)
            return -1;
        if (*rows)
            out[(*at)++] = ',';
        int z = snprintf(out + *at, cap - *at, "{\"name\":\"");
        if (z < 0)
            return -1;
        *at += (size_t)z;
        if (binding_json_escape(out, cap, at, (const unsigned char *)name, n))
            return -1;
        z = snprintf(out + *at, cap - *at, "\",\"value\":\"<unresolved>\",\"source\":\"0x%llx\"}", (unsigned long long)source);
        if (z < 0)
            return -1;
        *at += (size_t)z;
        (*rows)++;
    }
    return 0;
}
static int binding_emit_flag_assets(char *out, size_t cap, size_t *at, const unsigned char *raw, size_t len, uintptr_t source, unsigned *rows)
{
    static const char prefix[] = "pd/image/piece/4k/flag_S/";
    for (size_t i = 0; i + sizeof(prefix) - 1 + 6 < len; i++)
    {
        if (memcmp(raw + i, prefix, sizeof(prefix) - 1))
            continue;
        size_t end = i + sizeof(prefix) - 1;
        while (end < len && raw[end] >= 'A' && raw[end] <= 'Z' && end - i < 64)
            end++;
        if (end == i + sizeof(prefix) - 1 || end + 4 > len || memcmp(raw + end, ".png", 4))
            continue;
        size_t n = end + 4 - i;
        if (*at + 256 + n >= cap - 1)
            return -1;
        if (*rows)
            out[(*at)++] = ',';
        int z = snprintf(out + *at, cap - *at, "{\"name\":\"asset_path\",\"value\":\"");
        if (z < 0)
            return -1;
        *at += (size_t)z;
        if (binding_json_escape(out, cap, at, raw + i, n))
            return -1;
        z = snprintf(out + *at, cap - *at, "\",\"source\":\"0x%llx\"}", (unsigned long long)source);
        if (z < 0)
            return -1;
        *at += (size_t)z;
        (*rows)++;
        i = end + 3;
    }
    return 0;
}
static int live_binding_feed(char *out, size_t cap, unsigned *rows, unsigned *objects)
{
#ifdef PS5
    uintptr_t words[64 * 32];
    uint32_t next = 0;
    unsigned char raw[8192];
    uintptr_t seen[32];
    unsigned seen_count = 0;
    if (gt7_live_probe_history(words, 64 * 32, &next))
        return -1;
    size_t at = 0;
    *rows = 0;
    *objects = 0;
    int n = snprintf(out, cap, "{\"available\":true,\"next\":%u,\"bindings\":[", next);
    if (n < 0 || (size_t)n >= cap)
        return -1;
    at = (size_t)n;
    for (unsigned r = 0; r < 64; r++)
    {
        /* The image-binding dispatcher receives the useful binding object in
         * rdi, but its VM receiver/table/argument objects are in the other
         * argument registers. Inspect all six registers: race participant
         * country data can live in the receiver or argument table rather than
         * in the image object itself. */
        for (unsigned k = 0; k < 6; k++)
        {
            uintptr_t source = words[r * 32 + k];
            if (!source)
                continue;
            int duplicate = 0;
            for (unsigned j = 0; j < seen_count; j++)
                if (seen[j] == source)
                    duplicate = 1;
            if (duplicate)
                continue;
            if (seen_count < 32)
                seen[seen_count++] = source;
            else
                continue;
            if (gt7_live_peek(source, raw, sizeof(raw)))
                continue;
            (*objects)++;
            if (binding_emit_rows(out, cap, &at, raw, sizeof(raw), source, rows))
                return -1;
            if (binding_emit_names(out, cap, &at, raw, sizeof(raw), source, rows))
                return -1;
            if (binding_emit_flag_assets(out, cap, &at, raw, sizeof(raw), source, rows))
                return -1;
        }
    }
    if (at + 32 >= cap)
        return -1;
    snprintf(out + at, cap - at, "] ,\"objects\":%u,\"rows\":%u}", *objects, *rows);
    return 0;
#else
    (void)out;
    (void)cap;
    (void)rows;
    (void)objects;
    return -1;
#endif
}
#endif
#ifdef PS5
/* The first process that fits: 1 from fits() is it, -1 ends the search. Its pid, 0 without one, -1 when that cannot be told. */
static int find_process(int (*fits)(const struct kinfo_proc *))
{
    int mib[4] = {CTL_KERN, KERN_PROC, KERN_PROC_PROC, 0};
    size_t n = 0;
    if (sysctl(mib, 4, NULL, &n, NULL, 0))
        return -1;
    unsigned char *b = malloc(n);
    if (!b)
        return -1;
    int found = sysctl(mib, 4, b, &n, NULL, 0) ? -1 : 0;
    for (size_t at = 0; !found && at + sizeof(struct kinfo_proc) <= n;)
    {
        struct kinfo_proc *k = (void *)(b + at);
        if (k->ki_structsize <= 0 || (size_t)k->ki_structsize < sizeof(*k) || at + (size_t)k->ki_structsize > n)
            found = -1;
        else if ((found = fits(k)) > 0)
            found = k->ki_pid;
        else
            at += (size_t)k->ki_structsize;
    }
    free(b);
    return found;
}
static int is_gt7(const struct kinfo_proc *k)
{
    AppInfo a = {0};
    if (strcmp(k->ki_comm, "eboot.bin"))
        return 0;
    if (sceKernelGetAppInfo(k->ki_pid, &a))
        return -1;
    return title_is_gt7(a.title_id);
}
/* It names its process shadowmountplus.elf. */
static int is_shadowmount(const struct kinfo_proc *k) { return !strncmp(k->ki_comm, "shadowmountplus", 15); }
static int running_shadowmount(void)
{
    int pid = find_process(is_shadowmount);
    return pid > 0 ? 1 : pid;
}
#endif
#ifdef PS5
/* Who else is loaded, for the report. Only these two are named, everything else is
 * counted. A name has 19 characters at most, so a longer one is not counted. */
static const struct
{
    const char *begins, *name;
} gt7_payloads[] = {{"gt7patcher", "GT7Patcher"}, {"gt7-server", "gt7-server"}};
/* The PS5's own programs whose names end like those of payloads, as seen on 13.00. */
static const char *const no_payloads[] = {"AgcCompositor.elf", "SceSysAvControl.elf", "SceSysCore.elf", "fs_cleaner.elf", "mini-syscore.elf", "orbis_audiod.elf"};
static unsigned payloads_named, payloads_more;
static int count_payload(const struct kinfo_proc *k)
{
    const char *end = strrchr(k->ki_comm, '.');
    if (k->ki_pid == getpid())
        return 0;
    for (unsigned i = 0; i < sizeof(gt7_payloads) / sizeof(gt7_payloads[0]); i++)
        if (!strncasecmp(k->ki_comm, gt7_payloads[i].begins, strlen(gt7_payloads[i].begins)))
        {
            payloads_named |= 1u << i;
            return 0;
        }
    for (unsigned i = 0; i < sizeof(no_payloads) / sizeof(no_payloads[0]); i++)
        if (!strcmp(k->ki_comm, no_payloads[i]))
            return 0;
    /* The end may be cut off, too. */
    payloads_more += end && !strncmp(end, ".elf", strlen(end)) && (strlen(end) == 4 || strlen(k->ki_comm) + 1 == sizeof(k->ki_comm));
    return 0;
}
static void payloads_report(char *out, size_t size)
{
    size_t n = 0;
    payloads_named = payloads_more = 0;
    if (find_process(count_payload) < 0)
    {
        snprintf(out, size, "not known");
        return;
    }
    for (unsigned i = 0; i < sizeof(gt7_payloads) / sizeof(gt7_payloads[0]); i++)
        if (payloads_named >> i & 1)
            n += (size_t)snprintf(out + n, size - n, "%s%s", n ? ", " : "", gt7_payloads[i].name);
    snprintf(out + n, size - n, "%s; other payloads: %u", n ? "" : "none", payloads_more);
}
#endif
/* The process of GT7, 0 when it is closed, -1 when that cannot be told. */
static int process_of_gt7(void)
{
#ifdef PS5
    return find_process(is_gt7);
#else
    return 0;
#endif
}
/* 1, 0 or -1 */
static int running_gt7(void)
{
    int pid = process_of_gt7();
    return pid > 0 ? 1 : pid;
}
#ifdef PS5
/* The compiled Race Info Display selection is converted into widget paths and
 * re-pushed to the live bridge whenever the game is running. */
static char hud_hidden[LIVE_HUD_MAX][LIVE_HUD_PATH];
static unsigned hud_hidden_count;
static Gt7Hud hud_state; /* ~6 KB: kept off the request thread's stack */
typedef struct
{
    const char *identifier;
    const char *label;
    const char *const *keys;
    unsigned count;
} RaceMenuGroup;
#include "race_menu_groups.h"
static const RaceMenuGroup *race_menu_selection[LIVE_MENU_MAX];
static char race_menu_labels[LIVE_MENU_MAX][LIVE_MENU_LABEL];
static uint8_t race_menu_dividers[LIVE_MENU_MAX];
static unsigned race_menu_count;
#define RACE_GROUP_COUNT (sizeof(race_menu_groups) / sizeof(race_menu_groups[0]))
static uint8_t race_group_off[RACE_GROUP_COUNT];
static char race_group_names[RACE_GROUP_COUNT][LIVE_MENU_LABEL];
static int race_menu_discard_until_closed;
static int race_apply_saved(void);
static int race_menu_save(void);

static void race_write_group(FILE *file, size_t index, const char *separator)
{
    fprintf(file, "%s      {\"identifier\": \"%s\", \"displayName\": \"",
            separator, race_menu_groups[index].identifier);
    for (const char *p = race_group_names[index]; *p; p++)
    {
        if (*p == '"' || *p == '\\')
            fputc('\\', file);
        fputc(*p, file);
    }
    fprintf(file, "\", \"enabled\": %s}", race_group_off[index] ? "false" : "true");
}

static int race_menu_save(void)
{
    char path[512], temp[sizeof(path) + sizeof(".tmp")];
    int length = snprintf(path, sizeof(path), "%s/race-info-display.json", root);
    if (length < 0 || (size_t)length >= sizeof(path))
        return -1;
    snprintf(temp, sizeof(temp), "%s.tmp", path);
    FILE *file = fopen(temp, "wb");
    if (!file)
        return -1;

    uint8_t listed[RACE_GROUP_COUNT] = {0};
    fputs("{\n  \"raceInfoDisplay\": {\n    \"visible\": [\n", file);
    for (unsigned i = 0; i < race_menu_count; i++)
    {
        size_t index = (size_t)(race_menu_selection[i] - race_menu_groups);
        if (i && race_menu_dividers[i])
            fputs(",\n      {\"type\": \"divider\"}", file);
        race_write_group(file, index, i ? ",\n" : "");
        listed[index] = 1;
    }
    fputs("\n    ],\n    \"hidden\": [\n", file);
    unsigned written = 0;
    for (size_t i = 0; i < RACE_GROUP_COUNT; i++)
        if (!listed[i])
            race_write_group(file, i, written++ ? ",\n" : "");
    fputs("\n    ]\n  }\n}\n", file);
    int failed = ferror(file);
    if (fclose(file) || failed || rename(temp, path))
    {
        unlink(temp);
        return -1;
    }
    return 0;
}

static int race_json_take(const char **cursor, char token)
{
    *cursor += strspn(*cursor, " \t\r\n");
    if (**cursor != token)
        return 0;
    ++*cursor;
    return 1;
}

static int race_json_string(const char **cursor, char *value, size_t capacity)
{
    if (!race_json_take(cursor, '"'))
        return 0;
    size_t length = 0;
    while (**cursor && **cursor != '"')
    {
        unsigned char c = (unsigned char)*(*cursor)++;
        if (c == '\\')
        {
            c = (unsigned char)**cursor;
            if (c != '"' && c != '\\' && c != '/')
                return 0;
            ++*cursor;
        }
        if (c < 32 || length + 1 >= capacity)
            return 0;
        value[length++] = (char)c;
    }
    value[length] = 0;
    if (**cursor != '"')
        return 0;
    ++*cursor;
    return 1;
}

static int race_json_entries(const char **cursor, int visible, uint8_t *seen)
{
    if (!race_json_take(cursor, '['))
        return 0;
    if (race_json_take(cursor, ']'))
        return 1;
    int divider = visible;
    do
    {
        char key[16], identifier[96] = "", label[LIVE_MENU_LABEL] = "";
        unsigned fields = 0;
        if (!race_json_take(cursor, '{'))
            return 0;
        do
        {
            if (!race_json_string(cursor, key, sizeof(key)) || !race_json_take(cursor, ':'))
                return 0;
            unsigned field;
            if (!strcmp(key, "identifier"))
            {
                field = 1;
                if (!race_json_string(cursor, identifier, sizeof(identifier)))
                    return 0;
            }
            else if (!strcmp(key, "displayName"))
            {
                field = 2;
                if (!race_json_string(cursor, label, sizeof(label)))
                    return 0;
            }
            else if (!strcmp(key, "type"))
            {
                char type[16];
                field = 4;
                if (!race_json_string(cursor, type, sizeof(type)) || strcmp(type, "divider"))
                    return 0;
            }
            else if (!strcmp(key, "enabled"))
            {
                if (fields & 16u)
                    return 0;
                fields |= 16u;
                *cursor += strspn(*cursor, " \t\r\n");
                if (!strncmp(*cursor, "true", 4))
                    *cursor += 4;
                else if (!strncmp(*cursor, "false", 5))
                {
                    fields |= 8u;
                    *cursor += 5;
                }
                else
                    return 0;
                continue;
            }
            else
                return 0;
            if (fields & field)
                return 0;
            fields |= field;
        } while (race_json_take(cursor, ','));
        if (!race_json_take(cursor, '}'))
            return 0;
        if (fields == 4 && visible)
        {
            divider = 1;
            continue;
        }
        if ((fields & 7u) != 3u)
            return 0;
        size_t index = 0;
        size_t count = sizeof(race_menu_groups) / sizeof(race_menu_groups[0]);
        while (index < count && strcmp(identifier, race_menu_groups[index].identifier))
            index++;
        if (index == count || seen[index])
            return 0;
        seen[index] = 1;
        memcpy(race_group_names[index], label, sizeof(label));
        race_group_off[index] = (fields & 8u) != 0;
        if (visible)
        {
            if (race_menu_count == LIVE_MENU_MAX)
                return 0;
            const RaceMenuGroup *group = &race_menu_groups[index];
            race_menu_selection[race_menu_count] = group;
            strcpy(race_menu_labels[race_menu_count], *label ? label : group->label);
            race_menu_dividers[race_menu_count++] = divider ? LIVE_MENU_DIVIDER : 0;
            divider = 0;
        }
    } while (race_json_take(cursor, ','));
    return race_json_take(cursor, ']');
}

static int race_json_load(const char *cursor)
{
    char key[16];
    uint8_t seen[sizeof(race_menu_groups) / sizeof(race_menu_groups[0])] = {0};
    if (!race_json_take(&cursor, '{') ||
        !race_json_string(&cursor, key, sizeof(key)) || strcmp(key, "raceInfoDisplay") ||
        !race_json_take(&cursor, ':') || !race_json_take(&cursor, '{'))
        return 0;
    unsigned sections = 0;
    do
    {
        if (!race_json_string(&cursor, key, sizeof(key)) || !race_json_take(&cursor, ':'))
            return 0;
        unsigned section = !strcmp(key, "visible") ? 1u : !strcmp(key, "hidden") ? 2u
                                                                                 : 0u;
        if (!section || (sections & section) || !race_json_entries(&cursor, section == 1, seen))
            return 0;
        sections |= section;
    } while (race_json_take(&cursor, ','));
    return sections == 3 && race_json_take(&cursor, '}') && race_json_take(&cursor, '}') &&
           !cursor[strspn(cursor, " \t\r\n")];
}

static int race_menu_read(const char *path)
{
    FILE *file = fopen(path, "rb");
    if (!file)
        return 0;
    const size_t capacity = 65536;
    char *json = malloc(capacity);
    int valid = 0;
    if (json)
    {
        size_t size = fread(json, 1, capacity - 1, file);
        json[size] = 0;
        valid = feof(file) && !ferror(file) && !memchr(json, 0, size) && race_json_load(json);
        free(json);
    }
    fclose(file);
    return valid;
}

static void race_menu_clear(void)
{
    race_menu_count = 0;
    memset(race_menu_labels, 0, sizeof(race_menu_labels));
    memset(race_group_off, 0, sizeof(race_group_off));
    memset(race_group_names, 0, sizeof(race_group_names));
}

static void race_menu_load(void)
{
    char path[512];
    int length = snprintf(path, sizeof(path), "%s/race-info-display.json", root);
    if (length < 0 || (size_t)length >= sizeof(path))
        return;
    if (access(path, F_OK) && errno == ENOENT)
    {
        (void)race_json_load(race_menu_default_json);
        if (race_menu_save())
            notify("Race Display: could not create JSON.");
        return;
    }
    if (race_menu_read(path))
        return;
    race_menu_clear();
    (void)race_json_load(race_menu_default_json);
    notify("Race Display: could not read JSON. Using the default menu.");
}
#endif
#ifdef PS5
/* A key is covered when it or a slash-delimited
 * ancestor is hidden. Group rows use the same rule. */
static int hud_key_covers(const char *ancestor, const char *key)
{
    size_t length = strlen(ancestor);
    return length && !strncmp(ancestor, key, length) &&
           (!key[length] || key[length] == '/');
}

typedef struct
{
    const char *keys[LIVE_HUD_MAX + RACE_MENU_CATALOG_KEYS];
    unsigned count;
} HudKeyList;

static void hud_add_key(HudKeyList *list, const char *key)
{
    for (unsigned i = 0; i < list->count; i++)
        if (hud_key_covers(list->keys[i], key))
            return;
    unsigned count = 0;
    for (unsigned i = 0; i < list->count; i++)
        if (!hud_key_covers(key, list->keys[i]))
            list->keys[count++] = list->keys[i];
    list->keys[count++] = key;
    list->count = count;
}

static int race_compile_hud(HudKeyList *list)
{
    list->count = 0;
    for (size_t i = 0; i < RACE_GROUP_COUNT; i++)
    {
        if (!race_group_off[i])
            continue;
        const RaceMenuGroup *group = &race_menu_groups[i];
        for (unsigned j = 0; j < group->count; j++)
            hud_add_key(list, group->keys[j]);
    }
    if (list->count > LIVE_HUD_MAX)
        return 0;
    for (unsigned i = 0; i < list->count; i++)
        if (strlen(list->keys[i]) >= LIVE_HUD_PATH)
            return 0;
    return 1;
}

static void race_publish_hud(const HudKeyList *list)
{
    memset(hud_hidden, 0, sizeof(hud_hidden));
    for (unsigned i = 0; i < list->count; i++)
        strcpy(hud_hidden[i], list->keys[i]);
    hud_hidden_count = list->count;
}

static void race_push_hud(void)
{
    if (running_gt7() > 0)
        (void)gt7_hud_set((const char (*)[LIVE_HUD_PATH])hud_hidden, hud_hidden_count);
}

static int race_apply_saved(void)
{
    static HudKeyList list;
    if (!race_compile_hud(&list))
        return 0;
    race_publish_hud(&list);
    return 1;
}

static int race_menu_replace(const char *path, const char *json)
{
    static const RaceMenuGroup *selection[LIVE_MENU_MAX];
    static char labels[LIVE_MENU_MAX][LIVE_MENU_LABEL];
    static char names[RACE_GROUP_COUNT][LIVE_MENU_LABEL];
    static uint8_t dividers[LIVE_MENU_MAX], off[RACE_GROUP_COUNT];
    unsigned count = race_menu_count;
    memcpy(selection, race_menu_selection, sizeof(selection));
    memcpy(labels, race_menu_labels, sizeof(labels));
    memcpy(names, race_group_names, sizeof(names));
    memcpy(dividers, race_menu_dividers, sizeof(dividers));
    memcpy(off, race_group_off, sizeof(off));
    race_menu_clear();
    static HudKeyList list;
    int valid = (json ? race_json_load(json) : race_menu_read(path)) && race_compile_hud(&list);
    int result = -1;
    if (valid && json)
    {
        char temp[528];
        snprintf(temp, sizeof(temp), "%s.tmp", path);
        FILE *file = fopen(temp, "wb");
        result = -2;
        if (file)
        {
            int failed = fputs(json, file) == EOF || fputc('\n', file) == EOF;
            if (fclose(file) || failed || rename(temp, path))
                unlink(temp);
            else
                result = 0;
        }
    }
    else if (valid)
        result = 0;
    if (!result)
    {
        race_publish_hud(&list);
        race_push_hud();
        race_menu_discard_until_closed = running_gt7() > 0;
        return 0;
    }

    race_menu_count = count;
    memcpy(race_menu_selection, selection, sizeof(selection));
    memcpy(race_menu_labels, labels, sizeof(labels));
    memcpy(race_group_names, names, sizeof(names));
    memcpy(race_menu_dividers, dividers, sizeof(dividers));
    memcpy(race_group_off, off, sizeof(off));
    return result;
}

static void race_menu_reload(void)
{
    char path[512];
    int length = snprintf(path, sizeof(path), "%s/race-info-display.json", root);
    if (length < 0 || (size_t)length >= sizeof(path))
        return;
    static struct stat previous;
    struct stat current;
    if (stat(path, &current))
        return;
    if (previous.st_ino == current.st_ino && previous.st_size == current.st_size &&
        previous.st_mtim.tv_sec == current.st_mtim.tv_sec &&
        previous.st_mtim.tv_nsec == current.st_mtim.tv_nsec)
        return;
    previous = current;
    if (race_menu_replace(path, NULL))
        notify("Race Display: JSON reload failed. Keeping the previous settings.");
}

static const char *race_menu_toggle(unsigned index)
{
    if (index >= race_menu_count)
        return "the configured row is unavailable";
    size_t group = (size_t)(race_menu_selection[index] - race_menu_groups);
    static HudKeyList next;
    race_group_off[group] ^= 1;
    const char *error = NULL;
    if (!race_compile_hud(&next))
        error = "the HUD hide-list limits were exceeded";
    else if (race_menu_save())
        error = "the JSON settings could not be saved";
    if (error)
        race_group_off[group] ^= 1;
    else
    {
        race_publish_hud(&next);
        race_push_hud();
    }
    return error;
}

static const char *race_menu_set(const char *identifier, int enabled)
{
    size_t group = 0;
    size_t count = sizeof(race_menu_groups) / sizeof(race_menu_groups[0]);
    while (group < count && strcmp(identifier, race_menu_groups[group].identifier))
        group++;
    if (group == count)
        return "the configured group is unavailable";

    uint8_t previous = race_group_off[group];
    race_group_off[group] = !enabled;
    static HudKeyList next;
    const char *error = NULL;
    if (!race_compile_hud(&next))
        error = "the HUD hide-list limits were exceeded";
    else if (race_menu_save())
        error = "the JSON settings could not be saved";
    if (error)
        race_group_off[group] = previous;
    else
    {
        race_publish_hud(&next);
        race_push_hud();
    }
    return error;
}

static void hud_menu_tick(void)
{
    if (!race_menu_count)
        return;
    uint8_t hidden[LIVE_MENU_MAX], events[LIVE_MENU_EVENTS];
    for (unsigned i = 0; i < race_menu_count; i++)
        hidden[i] = race_menu_dividers[i] | race_group_off[race_menu_selection[i] - race_menu_groups];
    uint32_t acknowledged, sequence;
    if (gt7_live_menu_sync(hud_state.pid, race_menu_labels, hidden, race_menu_count,
                           &acknowledged, events, &sequence))
        return;

    static int pid;
    static uint32_t handled;
    if (pid != hud_state.pid)
    {
        pid = hud_state.pid;
        handled = acknowledged;
    }
    if (race_menu_discard_until_closed)
    {
        handled = sequence;
        if (!gt7_live_menu_active())
            race_menu_discard_until_closed = 0;
        if (handled != acknowledged)
            gt7_live_menu_acknowledge(pid, handled, hidden, race_menu_count);
        return;
    }
    if (sequence - handled > LIVE_MENU_EVENTS)
        return;
    while (handled != sequence)
    {
        unsigned index = events[handled % LIVE_MENU_EVENTS];
        const char *error = race_menu_toggle(index);
        if (error)
            notify("Race Display: %s could not be toggled because %s.",
                   index < race_menu_count ? race_menu_selection[index]->label : "this group",
                   error);
        handled++;
    }
    if (handled != acknowledged)
    {
        for (unsigned i = 0; i < race_menu_count; i++)
            hidden[i] = race_menu_dividers[i] | race_group_off[race_menu_selection[i] - race_menu_groups];
        gt7_live_menu_acknowledge(pid, handled, hidden, race_menu_count);
    }
}
static void hud_tick(void)
{
    if (!feature_on(FEATURE_RACE_INFO_DISPLAY) || running_gt7() <= 0)
        return;
    if (gt7_hud_read(&hud_state))
        return;
    hud_menu_tick();
    int same = hud_state.count == hud_hidden_count;
    if (same)
        for (unsigned i = 0; i < hud_hidden_count; i++)
            if (strncmp(hud_state.entries[i], hud_hidden[i], LIVE_HUD_PATH))
            {
                same = 0;
                break;
            }
    if (!same)
        gt7_hud_set((const char (*)[LIVE_HUD_PATH])hud_hidden, hud_hidden_count);
}
#endif
static int engine_ready(void)
{
#ifdef PS5
    if (atomic_load(&startup_pending))
        return 0;
    return gt7_engine_ready();
#else
    return 0;
#endif
}
static int engine_active(void)
{
#ifdef PS5
    return gt7_engine_active();
#else
    return 0;
#endif
}
#ifdef PS5
static int port_in_use(unsigned port)
{
    int s = socket(AF_INET, SOCK_STREAM, 0);
    if (s < 0)
        return 1;
    struct sockaddr_in a = {0};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    a.sin_port = htons((uint16_t)port);
    int r = connect(s, (void *)&a, sizeof(a));
    close(s);
    return r == 0;
}
#define OTHER_ENGINE "Another patch engine handles the start of GT7. Restart the PS5 and load only GT7 Enhanced Edition."
/* The other one keeps its hook, unless that has come apart: then its pointer would
 * lead the next start of a game, an app or a payload into nothing. */
static int other_engine(void)
{
    if (!port_in_use(23916) && !port_in_use(23900) && !port_in_use(7211))
        return 0;
    strcpy(message, gt7_engine_rescue() ? "Restart the PS5 now. Until then start no game, no app and no payload." : OTHER_ENGINE);
    return 1;
}
static int wait_for_gt7_launch(void)
{
    /* LaunchApp queues an asynchronous request and its return value is not a
     * boolean error status. Confirm the result by observing GT7 itself. */
    for (unsigned i = 0; i < 50; i++)
    {
        if (running_gt7() > 0)
            return 1;
        usleep(100000);
    }
    return 0;
}
#endif
static int start_engine_locked(int who)
{
    if (engine_ready())
        return 0;
#ifdef PS5
    EngineHook hook;
    gt7_engine_hook(&hook);
    if (hook.damaged) /* before other_engine: the port may be our own */
    {
        snprintf(message, sizeof(message), "%s.", hook.problem);
        notify("GT7 EE: %s", message);
        return -1;
    }
    if (!gt7_engine_active() && other_engine())
        return -1;
    /* Below 13.00 without the hook, so that GT7 starts as without this payload. From
     * there on the hook looks if GT7 has to be closed (overlay.h). */
    const char *overlaid = gt7_engine_active() ? NULL : overlay_look(title_id(), who);
    if (overlaid && overlay_any_counts())
    {
        snprintf(message, sizeof(message), "%s.", overlaid);
        notify("GT7 EE: GT7 starts without patches. %s. Start GT7 from the page after that, or restart the PS5.", overlaid);
        return -1;
    }
    int result = gt7_engine_start();
    gt7_engine_hook(&hook);
    switch (result)
    {
    case ENGINE_STARTED:
        strcpy(message, "The engine is started.");
        return 0;
    case ENGINE_LATER:
        strcpy(message, "The engine cannot be reached right now. Try again in a moment.");
        return -1;
    case ENGINE_OTHER:
        strcpy(message, OTHER_ENGINE);
        break;
    case ENGINE_REFUSED: /* what is said while this lasts comes from the hook itself */
        strcpy(message, "The engine is started.");
        notify("GT7 EE: %s.", *hook.problem ? hook.problem : "The launch hook is not in yet. GT7 EE keeps trying");
        return -1;
    default:
        strcpy(message, "The launch hook could not be set up on this firmware. GT7 starts unchanged.");
    }
    notify("GT7 EE: %s", message);
    return -1;
#else
    (void)who;
    strcpy(message, "Host preview only: the console patch engine is unavailable here.");
    return -1;
#endif
}
/* The web interface and the startup thread (waiting for GT7 to close) can both
 * start the engine. */
static int start_engine_for(int who)
{
    static pthread_mutex_t starting = PTHREAD_MUTEX_INITIALIZER;
    pthread_mutex_lock(&starting);
    int r = start_engine_locked(who);
    pthread_mutex_unlock(&starting);
    return r;
}
static int make_dirs(const char *path)
{
    char b[512];
    if (strlen(path) >= sizeof(b))
        return -1;
    strcpy(b, path);
    for (char *p = b + 1; *p; p++)
        if (*p == '/')
        {
            *p = 0;
            if (mkdir(b, 0755) && errno != EEXIST)
                return -1;
            *p = '/';
        }
    return mkdir(b, 0755) && errno != EEXIST ? -1 : 0;
}
static int initialize(void)
{
    if (make_dirs(root))
        return -1;
    title_choose(root);
#ifdef PS5
    char notice[256];
    (void)takeover_run(GT7PATCHER_DIR, root, notice, sizeof(notice));
    if (notice[0])
        notify("GT7 EE: %s", notice);
#endif
    int configured = initialize_config(root, &config);
    if (configured < 0)
        return -1;
#ifdef PS5
    if (configured)
        notify("GT7 EE: the settings file was damaged. Starting with the defaults; the old file is config.invalid.json.");
#endif
    mods_start(root);
    career_start_begin(root);
#ifdef PS5
    race_menu_load();
    if (!race_apply_saved())
        notify("Race Display: JSON HUD settings exceed the hide-list limits.");
#endif
    unsigned char random[16];
    FILE *f = fopen("/dev/urandom", "rb");
    if (!f)
        return -1;
    size_t n = fread(random, 1, sizeof(random), f);
    fclose(f);
    if (n != sizeof(random))
        return -1;
    for (unsigned i = 0; i < 16; i++)
        snprintf(token + i * 2, 3, "%02x", random[i]);
    return 0;
}
#ifdef PS5
static int is_stopping(void) { return stopping; }
static int start_engine(void) { return start_engine_for(OVERLAY_START); }
/* Why GT7 must not be started now, NULL when it may. changed: its files are not the
 * known ones. Another GT7 mod in them can empty the online save, if GT7 is not closed
 * in time: then a copy of it has to be there first. */
static const char *no_start(int who, int changed)
{
    static _Thread_local char why[256];
    char copy_error[320];
    const char *overlaid = overlay_look(title_id(), who);
    if (overlaid)
    {
        snprintf(why, sizeof(why), "%s.", overlaid);
        return why;
    }
    /* Looked at now, not up to a second ago. */
    if (!engine_ready() || gt7_engine_start())
        return "Start the patch engine before launching GT7.";
    int copied = changed ? career_online_copied(copy_error, sizeof(copy_error)) : 1;
    if (copied < 0)
        snprintf(why, sizeof(why), "Another GT7 mod in the game files, made by someone else, can empty the online save, and there is no copy of it yet. %.90s", copy_error);
    return copied < 0 ? why : copied ? NULL : "The online save is being copied first, because another GT7 mod in the game files, made by someone else, can empty it. Try again in a moment.";
}
static const char *cleaner_refused(void) { return no_start(OVERLAY_START, 1); }
static void cleaner_game(void) { (void)gt7_launch_game(); }
static int cleaner_fits(void) { return gt7_engine_launch_fits(process_of_gt7()); }
static int cleaner_close(void)
{
    int game = process_of_gt7();
    return game > 0 ? gt7_close_game(game) : game;
}
static void cleaner_reply(int fd)
{
    char body[2048];
    int n = cleaner_json(body, sizeof(body));
    response(fd, n > 0 ? 200 : 500, "application/json", n > 0 ? body : "{}");
}
static void start_saves(void)
{
    static const CleanerCalls calls = {running_gt7, running_shadowmount, is_stopping, cleaner_refused, cleaner_game, cleaner_fits, cleaner_close};
    (void)career_start(running_gt7);
    cleaner_begin(&calls);
    gt7_engine_before_close(cleaner_before_close);
    atomic_store(&startup_pending, 0);
}
static void tell_waiting(void) { strcpy(message, "Making a copy of the online save. Wait before you start GT7."); }
static void tell_ready(int copied, const char *why)
{
    const char *overlaid = overlay_known(title_id());
    if (overlaid)
    {
        snprintf(message, sizeof(message), "%s.", overlaid);
        notify("GT7 EE is loaded, but GT7 starts without patches. %s.", overlaid);
        if (copied > 0)
            return;
    }
    if (copied > 0)
    {
        strcpy(message, "GT7 launch hook is ready. You can launch GT7 now.");
        notify("GT7 EE is ready. You can launch GT7 now.");
        return;
    }
    snprintf(message, sizeof(message), "%s online save is not copied yet. %.180s", overlaid ? "The" : "GT7 launch hook is ready, but the", why);
    notify("GT7 EE%s your online save is not copied yet. %s", overlaid ? ":" : " is ready, but", why);
}
static void *startup(void *unused)
{
    (void)unused;
    int icon = gt7_install_icon(0);
    if (icon > 0)
    {
        strcpy(message, "GT7 Enhanced Edition is running on port 7210.");
        notify("GT7 EE: open http://<PS5 address>:7210 on a phone or PC. For an icon on this PS5: Help, Put the icon back.");
    }
    else if (icon)
    {
        strcpy(message, "GT7 Enhanced Edition is running on port 7210. Home-screen installation failed; details are in " DATA_DIR "/startup.log. You can still start the engine here.");
        notify("GT7 EE: shortcut installation failed. Open console port 7210.");
    }
    int game = config.autostart ? running_gt7() : 0;
    if (config.autostart && game < 0)
    {
        strcpy(message, "Automatic start skipped: could not check whether GT7 is closed.");
        notify("GT7 EE: automatic start skipped. Close GT7 and start the engine from the web interface.");
    }
    else if (config.autostart && game > 0)
    {
        strcpy(message, "GT7 is running without this engine. The engine starts as soon as GT7 is closed.");
        notify("GT7 EE: the engine starts when you close GT7. Close it before playing on.");
    }
    else if (!config.autostart && !icon)
        notify("GT7 EE: open the home-screen shortcut or console port 7210.");
    static const StartupCalls calls = {is_stopping, running_gt7, engine_ready, engine_active, start_engine, start_saves, career_online_copied, tell_waiting, tell_ready};
    startup_run(&calls, config.autostart, game);
    return NULL;
}
#endif
/* What the career check did at the last start, and who is not asked any more. */
static void start_check_reply(int fd)
{
    char reply[1024];
    int n = career_start_json(config.career_check && feature_on(FEATURE_OFFLINE_MODE), reply, sizeof(reply));
    response(fd, n > 0 ? 200 : 500, "application/json", n > 0 ? reply : "{}");
}
/* The text a player can copy into an issue. */
static void report_reply(int fd)
{
    static char text[REPORT_SIZE + 1];
    char balance[600] = "", career[160], overlay[96] = "not looked for yet", payloads[64] = "not known", dealers[192] = "not looked at yet";
    LaunchCheck check = {0};
    const char *stage = "";
    char failed[PATCH_FAILURE_SIZE] = "";
    unsigned launches = 0;
    EngineHook hook = {.state = "none", .problem = "", .matches = -1};
    ReportFacts facts = {.version = VERSION, .title = title_id(), .check = &check, .hook = &hook, .overlay = overlay, .payloads = payloads, .config = &config, .balance = balance, .career = career, .dealers = dealers, .failed = failed, .root = root};
    mods_report(balance, sizeof(balance));
    career_start_report(career, sizeof(career));
#ifdef PS5
    gt7_engine_launch_check(&check);
    gt7_engine_hook(&hook);
    overlay_report(overlay, sizeof(overlay));
    payloads_report(payloads, sizeof(payloads));
    dealers_report(dealers, sizeof(dealers));
    int game = process_of_gt7();
    gt7_engine_launch_status(game, &launches, NULL, &stage, failed);
    facts.firmware = kernel_get_fw_version() >> 16;
    facts.firmware_known = gt7_firmware_known();
    facts.running = game > 0 ? 1 : game;
#endif
    facts.stage = stage;
    facts.launches = launches;
    report_write(&facts, text);
    response(fd, 200, "text/plain", text);
}
static void json_status(int fd)
{
    char body[4096];
    size_t n = 0;
    const char *status_message = message;
#ifdef PS5
    /* A crashed/exited GT7 process can leave stale bridge addresses briefly
     * visible to the kernel. Do not probe live memory while the game is not
     * confirmed running; status must remain a safe recovery endpoint. */
    int game = process_of_gt7(), game_running = game > 0 ? 1 : game;
    if (atomic_load(&startup_pending))
        status_message = "GT7 Enhanced Edition is available on port 7210. Preparing the home-screen shortcut and saved startup option.";
    EngineHook hook;
    gt7_engine_hook(&hook);
    if (*hook.problem)
        status_message = hook.problem;
#endif
    n += (size_t)snprintf(body + n, sizeof(body) - n, "{\"version\":\"%s\",\"title\":\"%s\",\"token\":\"%s\",\"engineRunning\":%s,\"engineActive\":%s,\"gameRunning\":%d,\"message\":\"%s\"", VERSION, title_id(), token, engine_ready() ? "true" : "false", engine_active() ? "true" : "false",
#ifdef PS5
                          game_running,
#else
                          0,
#endif
                          status_message);
#ifdef PS5
    {
        unsigned requests = 0;
        int pid = 0;
        const char *stage = "";
        char failure[PATCH_FAILURE_SIZE];
        gt7_engine_launch_status(game, &requests, &pid, &stage, failure);
        n += (size_t)snprintf(body + n, sizeof(body) - n, ",\"launch\":{\"requests\":%u,\"pid\":%d,\"stage\":\"%s\",\"failed\":\"%s\"}", requests, pid, stage, failure);
        n += (size_t)snprintf(body + n, sizeof(body) - n, ",\"hook\":{\"state\":\"%s\",\"address\":\"%#lx\",\"locked\":%s,\"repairs\":%u,\"problem\":\"%s\"}",
                              hook.state, (unsigned long)hook.address, hook.locked ? "true" : "false", hook.repairs, hook.problem);
    }
    if (gt7_icon_on_request())
        n += (size_t)snprintf(body + n, sizeof(body) - n, ",\"iconOnRequest\":true");
#endif
    n += (size_t)snprintf(body + n, sizeof(body) - n, ",\"config\":{\"patches\":[");
    for (unsigned i = 0, listed = 0; i < PATCH_COUNT; i++)
        if (feature_on(i))
            n += (size_t)snprintf(body + n, sizeof(body) - n, "%s\"%s\"", listed++ ? "," : "", feature_source(i));
    n += (size_t)snprintf(body + n, sizeof(body) - n, "],\"preset\":%d,\"units\":%d,\"language\":%d,\"country\":%d,\"speed\":%d,\"mass\":%d,\"power\":%d,\"torque\":%d,\"temperature\":%d,\"autostart\":%d,\"aspect\":%d,\"important\":%d,\"career_check\":%d},\"features\":[", config.preset, config.units, config.language, config.country, config.speed, config.mass, config.power, config.torque, config.temperature, config.autostart, config.aspect, config.important_dismissed, config.career_check);
    /* Names and notes contain no JSON quoting characters; generate.py checks. */
    for (unsigned i = 0; i < PATCH_COUNT; i++)
        n += (size_t)snprintf(body + n, sizeof(body) - n, "%s{\"id\":\"%s\",\"name\":\"%s\",\"note\":\"%s\"}", i ? "," : "", feature_source(i), feature_name(i), feature_note(i));
    n += (size_t)snprintf(body + n, sizeof(body) - n, "],\"freeCamera\":{");
#ifdef PS5
    Gt7FreeCamera free_camera;
    if (feature_on(FEATURE_FREE_PHOTO_CAMERA) && !atomic_load(&startup_pending) && game_running > 0 && !gt7_free_camera_read(&free_camera))
        n += (size_t)snprintf(body + n, sizeof(body) - n,
                              "\"available\":true,\"normalMultiplier\":%u,\"fastMultiplier\":%u,\"verticalMultiplier\":%u",
                              (unsigned)free_camera.normal_multiplier, (unsigned)free_camera.fast_multiplier,
                              (unsigned)free_camera.vertical_multiplier);
    else
#endif
        n += (size_t)snprintf(body + n, sizeof(body) - n,
                              "\"available\":false,\"normalMultiplier\":null,\"fastMultiplier\":null,\"verticalMultiplier\":null");
    snprintf(body + n, sizeof(body) - n, "}}");
    response(fd, 200, "application/json", body);
}
/* Career import (Career tab). An uploaded online save is a full save image
 * (78 MB), so it is streamed to disk instead of going through req. */
#define CAREER_UPLOAD_MAX (512ul << 20)
#ifdef PS5
static void career_reply(int fd, int code, char *text)
{
    response(fd, code, code == 200 ? "application/json" : "text/plain", text ? text : "Out of memory");
    free(text);
}
static void stop_refused(int fd)
{
    EngineHook hook;
    gt7_engine_hook(&hook);
    if (hook.damaged)
        snprintf(message, sizeof(message), "%s.", hook.problem);
    else
        strcpy(message, "The launch hook could not be taken out, so GT7 Enhanced Edition runs on. Try again, or restart the PS5.");
    response(fd, 409, "text/plain", message);
}
#endif
static void career_get(int fd, const char *path)
{
#ifdef PS5
    if (atomic_load(&startup_pending))
    {
        response(fd, 409, "text/plain", "Startup is still running. Please retry shortly.");
        return;
    }
    const char *query = strchr(path, '?');
    if (!strncmp(path, "/api/career/download?", 21))
    {
        char file[256], name[72];
        int in = career_download_path(query + 1, file, sizeof(file), name, sizeof(name)) ? -1 : open(file, O_RDONLY);
        struct stat st;
        if (in < 0 || fstat(in, &st))
        {
            if (in >= 0)
                close(in);
            response(fd, 404, "text/plain", "Not found");
            return;
        }
        char h[384];
        int z = snprintf(h, sizeof(h), "HTTP/1.1 200 OK\r\nContent-Type: application/octet-stream\r\nContent-Length: %lld\r\nContent-Disposition: attachment; filename=\"%s\"\r\nCache-Control: no-store\r\nX-Content-Type-Options: nosniff\r\nConnection: close\r\n\r\n", (long long)st.st_size, name);
        if (z > 0 && (size_t)z < sizeof(h) && !transfer(fd, h, (size_t)z))
        {
            static char buf[65536];
            ssize_t n;
            while ((n = read(in, buf, sizeof(buf))) > 0 && !transfer(fd, buf, (size_t)n))
                ;
        }
        close(in);
        return;
    }
    int job = !strcmp(path, "/api/career/job");
    if (job || !strcmp(path, "/api/career") || !strcmp(path, "/api/career?rescan=1"))
    {
        char *text = NULL;
        uint32_t foreground = 0;
        if (!job)
            gt7_foreground_user(&foreground);
        int code = job ? career_job(&text) : career_state(path[11] == '?', foreground, &text);
        career_reply(fd, code, text);
        return;
    }
#endif
    (void)path;
    response(fd, 404, "text/plain", "Not found");
}
static void career_post(int fd, const char *path, char *body, size_t have, size_t length)
{
#ifdef PS5
    if (atomic_load(&startup_pending))
    {
        response(fd, 409, "text/plain", "Startup is still running. Please retry shortly.");
        return;
    }
    if (!strncmp(path, "/api/career/upload?", 19))
    {
        char file[256], part[256];
        if (!length || career_upload_path(path + 19, file, sizeof(file), part, sizeof(part)))
        {
            response(fd, 400, "text/plain", "Unknown player, or a file name with more than letters, digits, dots, dashes and underscores.");
            return;
        }
        int out = open(part, O_WRONLY | O_CREAT | O_TRUNC, 0755);
        size_t done = have < length ? have : length;
        int ok = out >= 0 && write(out, body, done) == (ssize_t)done;
        static char buf[65536];
        while (ok && done < length)
        {
            size_t want = length - done < sizeof(buf) ? length - done : sizeof(buf);
            ssize_t n = recv(fd, buf, want, 0);
            ok = n > 0 && write(out, buf, (size_t)n) == n;
            done += ok ? (size_t)n : 0;
        }
        if (out >= 0 && fsync(out))
            ok = 0;
        if (out >= 0)
            close(out);
        if (!ok || rename(part, file))
        {
            unlink(part);
            response(fd, 400, "text/plain", "The upload did not complete.");
            return;
        }
        career_upload_done(file, length);
        response(fd, 200, "application/json", "{}");
        return;
    }
    char form[256];
    if (length >= sizeof(form) || have > length)
    {
        response(fd, 400, "text/plain", "Invalid request");
        return;
    }
    memcpy(form, body, have);
    while (have < length)
    {
        ssize_t r = recv(fd, form + have, length - have, 0);
        if (r <= 0)
            return;
        have += (size_t)r;
    }
    form[length] = 0;
    char *text = NULL;
    int code = career_post_action(path + 12, form, &text);
    career_reply(fd, code, text);
    return;
#else
    (void)path;
    (void)body;
    (void)have;
    (void)length;
    response(fd, 404, "text/plain", "Not found");
#endif
}
/* Another website can point its own name at the PS5 and would then count as this page: only addresses are answered. */
static int host_is_address(const char *host)
{
    host += strspn(host, " ");
    return !strncmp(host, "localhost", 9) ? !host[9] || host[9] == ':' : !host[strspn(host, "0123456789.:")];
}
static void serve(int fd)
{
    /* Requests are capped at 256 KiB below. Keep the buffer bounded to that
     * limit plus room for the request line and headers. */
    static char req[262144 + 4096];
    char method[12], path[128], proto[16];
    size_t used = 0;
    char *body = NULL;
    struct timeval tv = {5, 0};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    while (used + 1 < sizeof(req))
    {
        ssize_t r = recv(fd, req + used, sizeof(req) - used - 1, 0);
        if (r <= 0)
            return;
        used += (size_t)r;
        req[used] = 0;
        if ((body = strstr(req, "\r\n\r\n")))
            break;
    }
    /* A longer path would be cut here, and its rest is no protocol. */
    if (!body || sscanf(req, "%11s %127s %15s", method, path, proto) != 3 || strncmp(proto, "HTTP/", 5))
    {
        response(fd, 400, "text/plain", "Invalid request");
        return;
    }
    *body = 0;
    body += 4;
    size_t length = 0;
    int has_length = 0, authorized = 0;
    for (char *h = strstr(req, "\r\n"); h && h[2];)
    {
        h += 2;
        char *e = strstr(h, "\r\n");
        if (e)
            *e = 0;
        if (!strncasecmp(h, "Content-Length:", 15))
        {
            char *end;
            unsigned long l = strtoul(h + 15, &end, 10);
            if (has_length || *end || l > (strncmp(path, "/api/career/upload?", 19) ? 262144ul : CAREER_UPLOAD_MAX))
            {
                response(fd, 400, "text/plain", "Invalid Content-Length");
                return;
            }
            length = (size_t)l;
            has_length = 1;
        }
        if (!strncasecmp(h, "Transfer-Encoding:", 18))
        {
            response(fd, 400, "text/plain", "Unsupported transfer encoding");
            return;
        }
        if (!strncasecmp(h, "Host:", 5) && !host_is_address(h + 5))
        {
            response(fd, 400, "text/plain", "Open this page with the IP address of the PS5.");
            return;
        }
        if (!strncasecmp(h, "X-GT7-Token: ", 13) && !strcmp(h + 13, token))
            authorized = 1;
        h = e;
    }
    if (!strcmp(method, "GET"))
    {
        if (!strcmp(path, "/"))
            page_response(fd, page_index, sizeof(page_index));
        else if (!strcmp(path, "/keys"))
            page_response(fd, page_keys, sizeof(page_keys));
        else if (!strcmp(path, "/api/status"))
            json_status(fd);
        else if (!strncmp(path, "/api/career", 11) && (!path[11] || path[11] == '?' || path[11] == '/'))
            career_get(fd, path);
#ifdef PS5
        else if (!strcmp(path, "/api/cleaner") && !atomic_load(&startup_pending))
            cleaner_reply(fd);
#endif
        else if (!strcmp(path, "/api/start-check"))
            start_check_reply(fd);
        else if (!strcmp(path, "/api/report"))
        {
            if (authorized)
                report_reply(fd);
            else
                response(fd, 403, "text/plain", "Reload this page before reading the report.");
        }
        else if (!strcmp(path, "/api/mods"))
        {
            static char reply[32768];
            int n = mods_status_json(reply, sizeof(reply));
            response(fd, n > 0 ? 200 : 500, n > 0 ? "application/json" : "text/plain", n > 0 ? reply : "Could not read modifier state.");
        }
        else if (!strncmp(path, "/api/update-notify?version=", 27))
        {
#ifdef PS5
            const char *version = path + 27;
            if (!authorized)
            {
                response(fd, 403, "text/plain", "Reload this page before sending a notification.");
                return;
            }
            if (!*version || strlen(version) > 16 || version[strspn(version, "0123456789.")])
            {
                response(fd, 400, "text/plain", "Unknown version.");
                return;
            }
            int send_it = !update_notification_sent;
            if (send_it)
                notify("GT7 EE: version %s is available.", version);
            update_notification_sent = 1;
            response(fd, 200, "application/json", send_it ? "{\"sent\":true}" : "{\"sent\":false}");
            return;
#else
            response(fd, 409, "text/plain", "Notifications are only available on PS5.");
            return;
#endif
        }
        else if (!strcmp(path, "/api/live/hud/config"))
        {
            if (!authorized)
            {
                response(fd, 403, "text/plain", "Reload this page before reading HUD settings.");
                return;
            }
            char file_path[512];
            int n = snprintf(file_path, sizeof(file_path), "%s/race-info-display.json", root);
            FILE *file = n >= 0 && (size_t)n < sizeof(file_path) ? fopen(file_path, "rb") : NULL;
            static char json[65536];
            size_t size = file ? fread(json, 1, sizeof(json) - 1, file) : 0;
            int valid = file && size && feof(file) && !ferror(file) && !memchr(json, 0, size);
            if (file)
                fclose(file);
            json[size] = 0;
            response(fd, valid ? 200 : 409, valid ? "application/json" : "text/plain",
                     valid ? json : "Could not read race-info-display.json.");
            return;
        }
#ifdef GT7_DIAGNOSTICS
        else if (!strncmp(path, "/api/live/dump", 14))
        {
            /* Temporary read-only diagnostic: hex dump of a region (<=1 MiB). Remove before release. */
            if (!authorized)
            {
                response(fd, 403, "text/plain", "Reload this page before reading live memory.");
                return;
            }
#ifdef PS5
            char *query = strchr(path, '?');
            unsigned long long address = 0;
            unsigned length = 0;
            if (!query || sscanf(query, "?addr=%llx&len=%u", &address, &length) != 2)
            {
                response(fd, 400, "text/plain", "Use /api/live/dump?addr=0xSTART&len=N");
                return;
            }
            if (!length || length > 1048576U)
            {
                response(fd, 400, "text/plain", "Length must be from 1 to 1048576.");
                return;
            }
            unsigned char *raw = malloc(length);
            char *hex = malloc((size_t)length * 2 + 1);
            static const char digits[] = "0123456789abcdef";
            if (!raw || !hex)
            {
                free(raw);
                free(hex);
                response(fd, 500, "text/plain", "Out of memory");
                return;
            }
            if (gt7_live_peek((uintptr_t)address, raw, length))
            {
                free(raw);
                free(hex);
                response(fd, 409, "text/plain", "Live memory is unavailable while supported GT7 is not running.");
                return;
            }
            for (unsigned i = 0; i < length; i++)
            {
                hex[i * 2] = digits[raw[i] >> 4];
                hex[i * 2 + 1] = digits[raw[i] & 15];
            }
            hex[length * 2] = 0;
            response(fd, 200, "text/plain", hex);
            free(raw);
            free(hex);
            return;
#else
            response(fd, 409, "text/plain", "Live memory is only available while supported GT7 is running on PS5.");
            return;
#endif
        }
        else if (!strcmp(path, "/api/live/bindings"))
        {
            /* Read-only normalized feed for the binding inspector. It is
             * populated from resolved objects captured by the live probe;
             * non-scalar binary fields remain absent rather than guessed. */
            if (!authorized)
            {
                response(fd, 403, "text/plain", "Reload this page before reading live bindings.");
                return;
            }
#ifdef PS5
            char *body = malloc(512u * 1024u);
            unsigned rows = 0, objects = 0;
            if (!body)
            {
                response(fd, 500, "text/plain", "Out of memory");
                return;
            }
            if (live_binding_feed(body, 512u * 1024u, &rows, &objects))
            {
                free(body);
                response(fd, 409, "text/plain", "Live bindings are unavailable while supported GT7 is not running.");
                return;
            }
            response(fd, 200, "application/json", body);
            free(body);
            return;
#else
            response(fd, 409, "text/plain", "Live bindings are only available while supported GT7 is running on PS5.");
            return;
#endif
        }
        else if (!strncmp(path, "/api/live/hooks", 15))
        {
            if (!authorized)
            {
                response(fd, 403, "text/plain", "Reload this page before reading live trace state.");
                return;
            }
#ifdef PS5
            if (strstr(path, "?install=1") != NULL)
            {
                if (gt7_live_hooks_auto())
                {
                    response(fd, 409, "text/plain", "Could not install the live trace hooks.");
                    return;
                }
            }
            char body[4096];
            if (gt7_live_hooks_list(body, sizeof(body)))
            {
                response(fd, 409, "text/plain", "Live trace state is unavailable while supported GT7 is not running.");
                return;
            }
            response(fd, 200, "application/json", body);
            return;
#else
            response(fd, 409, "text/plain", "Live trace hooks are only available while supported GT7 is running on PS5.");
            return;
#endif
        }
        else if (!strncmp(path, "/api/live/trace", 15))
        {
            if (!authorized)
            {
                response(fd, 403, "text/plain", "Reload this page before reading live trace data.");
                return;
            }
#ifdef PS5
            char *query = strchr(path, '?');
            unsigned long long since = 0;
            unsigned max = 256;
            if (query)
            {
                char *p = strstr(query, "since=");
                if (p)
                    since = strtoull(p + 6, NULL, 0);
                p = strstr(query, "max=");
                if (p)
                    max = (unsigned)strtoul(p + 4, NULL, 0);
            }
            if (max > LIVE_TRACE_MAX)
                max = LIVE_TRACE_MAX;
            size_t cap = 1024u * 1024u;
            char *body = malloc(cap);
            if (!body)
            {
                response(fd, 500, "text/plain", "Out of memory");
                return;
            }
            uint64_t cursor = (uint64_t)since;
            if (gt7_live_trace_report(body, (uint32_t)cap, &cursor, max))
            {
                free(body);
                response(fd, 409, "text/plain", "Live trace data is unavailable while supported GT7 is not running.");
                return;
            }
            response(fd, 200, "application/json", body);
            free(body);
            return;
#else
            response(fd, 409, "text/plain", "Live trace data is only available while supported GT7 is running on PS5.");
            return;
#endif
        }
        else if (!strncmp(path, "/api/live/probe", 15))
        {
            /* Temporary read-only diagnostic: last logged hook registers. Remove before release. */
            if (!authorized)
            {
                response(fd, 403, "text/plain", "Reload this page before reading live memory.");
                return;
            }
#ifdef PS5
            if (!strcmp(path, "/api/live/probe/history"))
            {
                uintptr_t words[64 * 32];
                uint32_t next = 0;
                char *history = malloc(65536);
                int at;
                if (!history)
                {
                    response(fd, 500, "text/plain", "Out of memory");
                    return;
                }
                if (gt7_live_probe_history(words, 64 * 32, &next))
                {
                    free(history);
                    response(fd, 409, "text/plain", "Live memory is unavailable while supported GT7 is not running.");
                    return;
                }
                at = snprintf(history, 65536, "{\"next\":%u,\"records\":[", next);
                for (unsigned i = 0; i < 64 && at > 0 && at < 65536 - 512; i++)
                {
                    at += snprintf(history + at, 65536 - at, "%s[", i ? "," : "");
                    for (unsigned j = 0; j < 26; j++)
                        at += snprintf(history + at, 65536 - at, "%s\"0x%llx\"", j ? "," : "", (unsigned long long)words[i * 32 + j]);
                    at += snprintf(history + at, 65536 - at, "]");
                }
                if (at > 0 && at < 65536)
                    snprintf(history + at, 65536 - at, "]}");
                response(fd, 200, "application/json", history);
                free(history);
                return;
            }
            uintptr_t words[128];
            char body[4096];
            int at;
            if (gt7_live_probe_read(words, 128))
            {
                response(fd, 409, "text/plain", "Live memory is unavailable while supported GT7 is not running.");
                return;
            }
            at = snprintf(body, sizeof(body), "{\"rdi\":\"0x%llx\",\"rsi\":\"0x%llx\",\"rdx\":\"0x%llx\",\"rcx\":\"0x%llx\",\"r8\":\"0x%llx\",\"r9\":\"0x%llx\",\"rsp\":\"0x%llx\",\"count\":%llu,\"ret\":\"0x%llx\",\"rbp\":\"0x%llx\",\"result\":\"0x%llx\",\"resultCount\":%llu,\"bindingObject\":\"0x%llx\",\"getter\":\"0x%llx\",\"stack\":[",
                          (unsigned long long)words[0], (unsigned long long)words[1], (unsigned long long)words[2], (unsigned long long)words[3], (unsigned long long)words[4], (unsigned long long)words[5], (unsigned long long)words[6], (unsigned long long)words[7], (unsigned long long)words[8], (unsigned long long)words[9], (unsigned long long)words[10], (unsigned long long)words[11], (unsigned long long)words[12], (unsigned long long)words[13]);
            for (int i = 0; i < 48 && at > 0 && at < (int)sizeof(body) - 40; i++)
                at += snprintf(body + at, sizeof(body) - at, "%s\"0x%llx\"", i ? "," : "", (unsigned long long)words[64 + i]);
            if (at > 0 && at < (int)sizeof(body) - 40)
                at += snprintf(body + at, sizeof(body) - at, "],\"snap\":[");
            for (int i = 0; i < 24 && at > 0 && at < (int)sizeof(body) - 40; i++)
                at += snprintf(body + at, sizeof(body) - at, "%s\"0x%llx\"", i ? "," : "", (unsigned long long)words[32 + i]);
            if (at > 0 && at < (int)sizeof(body) - 8)
                snprintf(body + at, sizeof(body) - at, "]}");
            response(fd, 200, "application/json", body);
            return;
#else
            response(fd, 409, "text/plain", "Live memory is only available while supported GT7 is running on PS5.");
            return;
#endif
        }
        else if (!strcmp(path, "/api/live/maps"))
        {
            /* Temporary read-only diagnostic: GT7 memory map. Remove before release. */
            if (!authorized)
            {
                response(fd, 403, "text/plain", "Reload this page before reading live memory.");
                return;
            }
#ifdef PS5
            char *buffer = malloc(262144);
            if (!buffer)
            {
                response(fd, 500, "text/plain", "Out of memory");
                return;
            }
            int n = gt7_live_mapinfo(buffer, 262144);
            if (n < 0)
            {
                free(buffer);
                response(fd, 409, "text/plain", "Live memory is unavailable while supported GT7 is not running.");
                return;
            }
            response(fd, 200, "text/plain", buffer);
            free(buffer);
            return;
#else
            response(fd, 409, "text/plain", "Live memory is only available while supported GT7 is running on PS5.");
            return;
#endif
        }
        else if (!strncmp(path, "/api/live/find", 14))
        {
            /* Temporary read-only diagnostic: search GT7 memory for text.
             * Use /api/live/find?addr=0xSTART&len=N&text=STR&max=M
             * Remove before release. */
            if (!authorized)
            {
                response(fd, 403, "text/plain", "Reload this page before reading live memory.");
                return;
            }
#ifdef PS5
            char *query = strchr(path, '?');
            unsigned long long address = 0;
            unsigned length = 0, maxhits = 16;
            char text[128] = "";
            const char *given = query ? strstr(query, "&text=") : NULL, *most = query ? strstr(query, "&max=") : NULL;
            if (!given || !most || sscanf(query, "?addr=%llx&len=%u", &address, &length) != 2 || form_value(given + 6, text, sizeof(text)) < 0 ||
                sscanf(most, "&max=%u", &maxhits) != 1)
            {
                response(fd, 400, "text/plain", "Use /api/live/find?addr=0xSTART&len=N&text=STR&max=M");
                return;
            }
            if (!length || length > 67108864U || !text[0] || maxhits > 64)
            {
                response(fd, 400, "text/plain", "len must be 1..67108864, text must be non-empty, max 1..64.");
                return;
            }
            unsigned char pattern[64];
            uint32_t plen = 0;
            if (!strncmp(text, "hex:", 4))
            {
                const char *hp = text + 4;
                for (uint32_t i = 0; hp[i] && hp[i + 1] && plen < sizeof(pattern); i += 2)
                {
                    unsigned v;
                    if (sscanf(hp + i, "%2x", &v) != 1)
                        break;
                    pattern[plen++] = (unsigned char)v;
                }
            }
            else
            {
                plen = (uint32_t)strlen(text);
                if (plen > sizeof(pattern))
                {
                    response(fd, 400, "text/plain", "text can have up to 64 characters.");
                    return;
                }
                memcpy(pattern, text, plen);
            }
            if (!plen)
            {
                response(fd, 400, "text/plain", "Pattern must be non-empty.");
                return;
            }
            uintptr_t hits[64];
            uint32_t count = 0;
            if (gt7_live_find((uintptr_t)address, length, (const char *)pattern, plen, hits, maxhits, &count))
            {
                response(fd, 409, "text/plain", "Live memory is unavailable while supported GT7 is not running.");
                return;
            }
            char reply[1200];
            int off = snprintf(reply, sizeof(reply), "{\"count\":%u,\"hits\":[", count);
            for (uint32_t i = 0; i < count && off < (int)sizeof(reply) - 32; i++)
                off += snprintf(reply + off, sizeof(reply) - off, "%s\"0x%llx\"", i ? "," : "", (unsigned long long)hits[i]);
            snprintf(reply + off, sizeof(reply) - off, "]}");
            response(fd, 200, "application/json", reply);
            return;
#else
            response(fd, 409, "text/plain", "Live memory is only available while supported GT7 is running on PS5.");
            return;
#endif
        }
        else if (!strncmp(path, "/api/live/diff", 14))
        {
            /* Temporary read-only diagnostic: byte runs changed since the last snapshot. Remove before release. */
            if (!authorized)
            {
                response(fd, 403, "text/plain", "Reload this page before reading live memory.");
                return;
            }
#ifdef PS5
            char *buffer = malloc(4194304);
            if (!buffer)
            {
                response(fd, 500, "text/plain", "Out of memory");
                return;
            }
            unsigned bytes = 0, runs = 0;
            int n = gt7_live_snapshot_diff(buffer, 4194304, &bytes, &runs);
            if (n < 0)
            {
                free(buffer);
                response(fd, 409, "text/plain", "No snapshot is stored, or live memory is unavailable.");
                return;
            }
            response(fd, 200, "application/json", buffer);
            free(buffer);
            return;
#else
            response(fd, 409, "text/plain", "Live memory is only available while supported GT7 is running on PS5.");
            return;
#endif
        }
        else if (!strncmp(path, "/api/live/peek", 14))
        {
            /* Temporary read-only diagnostic for mapping GT7 state from inside
             * the running game. Token-gated; remove before release. */
            if (!authorized)
            {
                response(fd, 403, "text/plain", "Reload this page before reading live memory.");
                return;
            }
#ifdef PS5
            char *query = strchr(path, '?');
            unsigned long long address = 0;
            unsigned len = 8;
            if (!query || sscanf(query, "?addr=%llx&len=%u", &address, &len) != 2)
            {
                response(fd, 400, "text/plain", "Use /api/live/peek?addr=0xADDR&len=N");
                return;
            }
            if (!len || len > 256)
            {
                response(fd, 400, "text/plain", "Length must be from 1 to 256.");
                return;
            }
            unsigned char buffer[256];
            static const char digits[] = "0123456789abcdef";
            char hex[513];
            char reply[600];
            if (gt7_live_peek((uintptr_t)address, buffer, len))
            {
                response(fd, 409, "text/plain", "Live memory is unavailable while supported GT7 is not running.");
                return;
            }
            for (unsigned i = 0; i < len; i++)
            {
                hex[i * 2] = digits[buffer[i] >> 4];
                hex[i * 2 + 1] = digits[buffer[i] & 15];
            }
            hex[len * 2] = 0;
            snprintf(reply, sizeof(reply), "{\"address\":\"0x%llx\",\"length\":%u,\"hex\":\"%s\"}", address, len, hex);
            response(fd, 200, "application/json", reply);
            return;
#else
            response(fd, 409, "text/plain", "Live memory reads are only available while supported GT7 is running on PS5.");
            return;
#endif
        }
#endif
        else
            response(fd, 404, "text/plain", "Not found");
        return;
    }
    if (strcmp(method, "POST"))
    {
        response(fd, 405, "text/plain", "Use POST");
        return;
    }
    if (!authorized)
    {
        response(fd, 403, "text/plain", "Reload this page before saving.");
        return;
    }
    if (!has_length)
    {
        response(fd, 400, "text/plain", "Content-Length required");
        return;
    }
    if (!strncmp(path, "/api/career/", 12))
    {
        career_post(fd, path, body, used - (size_t)(body - req), length);
        return;
    }
    if ((size_t)(body - req) + length >= sizeof(req))
    {
        response(fd, 400, "text/plain", "Request too large");
        return;
    }
    size_t received = used - (size_t)(body - req);
    if (received > length)
    {
        response(fd, 400, "text/plain", "Invalid body length");
        return;
    }
    while (received < length)
    {
        ssize_t r = recv(fd, body + received, length - received, 0);
        if (r <= 0)
            return;
        received += (size_t)r;
    }
    body[length] = 0;
    static const char *const routes[] = {
        "/api/config", "/api/start", "/api/game/start", "/api/engine/stop", "/api/payload/stop",
        "/api/shortcut/reinstall", "/api/mods", "/api/start-check/ask-again", "/api/start-check/new-career", "/api/live/free-camera", "/api/live/hud/config",
        "/api/live/hud/visibility", "/api/cleaner/start", "/api/cleaner/undo"};
    int known = 0;
    for (unsigned i = 0; i < sizeof(routes) / sizeof(routes[0]); i++)
        known |= !strcmp(path, routes[i]);
#ifdef GT7_DIAGNOSTICS
    known |= !strncmp(path, "/api/live/probe", 15) || !strncmp(path, "/api/live/menu-call", 19) ||
             !strncmp(path, "/api/live/snapshot", 18);
#endif
    if (!known)
    {
        response(fd, 404, "text/plain", "Not found");
        return;
    }
    if (!strncmp(path, "/api/live/hud/", 14) && !feature_on(FEATURE_RACE_INFO_DISPLAY))
    {
        response(fd, 409, "text/plain", "Turn Race Display on first.");
        return;
    }
    if (!strcmp(path, "/api/live/free-camera") && !feature_on(FEATURE_FREE_PHOTO_CAMERA))
    {
        response(fd, 409, "text/plain", "Turn Free camera in replays on first.");
        return;
    }
#ifdef PS5
    if (atomic_load(&startup_pending))
    {
        response(fd, 409, "text/plain", "Startup is still running. Please retry shortly; the browser page remains available.");
        return;
    }
#endif
#ifdef GT7_DIAGNOSTICS
    if (!strncmp(path, "/api/live/probe", 15))
    {
        /* Temporary diagnostic: install/remove a logging hook. Remove before release. */
#ifdef PS5
        if (!strcmp(path, "/api/live/probe/remove"))
        {
            if (length)
            {
                response(fd, 400, "text/plain", "Unexpected request body");
                return;
            }
            if (gt7_live_probe_remove())
            {
                response(fd, 409, "text/plain", "Could not remove the probe; the bridge may be unavailable.");
                return;
            }
            response(fd, 200, "application/json", "{\"removed\":true}");
            return;
        }
        char *query = strchr(path, '?');
        unsigned long long address = 0;
        unsigned displaced = 0;
        unsigned mode = 0;
        unsigned long long watch = 0;
        if (!query || sscanf(query, "?addr=%llx&len=%u", &address, &displaced) != 2)
        {
            response(fd, 400, "text/plain", "Use /api/live/probe?addr=0xADDR&len=N");
            return;
        }
        if (length)
        {
            response(fd, 400, "text/plain", "Unexpected request body");
            return;
        }
        {
            const char *mp = strstr(query, "&mode=");
            if (mp)
                mode = (unsigned)strtoul(mp + 6, NULL, 10);
        }
        {
            const char *wp = strstr(query, "&watch=");
            if (wp)
                watch = strtoull(wp + 7, NULL, 0);
        }
        if (gt7_live_probe_install((uintptr_t)address, displaced, mode, (uintptr_t)watch))
        {
            response(fd, 409, "text/plain", "Could not install the probe at that address.");
            return;
        }
        response(fd, 200, "application/json", "{\"installed\":true}");
        return;
#else
        response(fd, 409, "text/plain", "Probes are only available while supported GT7 is running on PS5.");
        return;
#endif
    }
    if (!strncmp(path, "/api/live/menu-call", 19) && (!path[19] || path[19] == '?'))
    {
#ifdef PS5
        unsigned long long target = 0, receiver = 0, args = 0;
        unsigned argc = 0, result = 0;
        if (length)
        {
            response(fd, 400, "text/plain", "Unexpected request body");
            return;
        }
        char *query = strchr(path, '?');
        if (!query || sscanf(query, "?target=%llx&receiver=%llx&argc=%u&args=%llx", &target, &receiver, &argc, &args) != 4)
        {
            response(fd, 400, "text/plain", "Use /api/live/menu-call?target=0xc96f50&receiver=0xRACE_INFO_OPTION&argc=0&args=0 for a detached clone or args=1 to add the configured rows");
            return;
        }
        int rc = gt7_live_menu_call((uintptr_t)target, (uintptr_t)receiver, argc, (uintptr_t)args, &result);
        char reply[128];
        snprintf(reply, sizeof(reply), "{\"rc\":%d,\"result\":%u}", rc, result);
        response(fd, rc ? 409 : 200, "application/json", reply);
        return;
#else
        response(fd, 409, "text/plain", "Live menu calls are only available while supported GT7 is running on PS5.");
        return;
#endif
    }
    if (!strcmp(path, "/api/live/snapshot/clear"))
    {
        /* Temporary diagnostic: drop the stored snapshot. Remove before release. */
        if (length)
        {
            response(fd, 400, "text/plain", "Unexpected request body");
            return;
        }
#ifdef PS5
        gt7_live_snapshot_clear();
        response(fd, 200, "application/json", "{\"cleared\":true}");
        return;
#else
        response(fd, 409, "text/plain", "Snapshots are only available while supported GT7 is running on PS5.");
        return;
#endif
    }
    if (!strncmp(path, "/api/live/snapshot", 18))
    {
        /* Temporary diagnostic: store a memory snapshot in the payload. Remove before release. */
        if (length)
        {
            response(fd, 400, "text/plain", "Unexpected request body");
            return;
        }
#ifdef PS5
        char *query = strchr(path, '?');
        unsigned long long address = 0;
        unsigned len = 0;
        if (!query || sscanf(query, "?addr=%llx&len=%u", &address, &len) != 2)
        {
            response(fd, 400, "text/plain", "Use /api/live/snapshot?addr=0xSTART&len=N");
            return;
        }
        int result = gt7_live_snapshot((uintptr_t)address, len);
        if (result == -1)
        {
            response(fd, 500, "text/plain", "Could not allocate the snapshot buffer.");
            return;
        }
        if (result)
        {
            response(fd, 409, "text/plain", "Live memory is unavailable, or the length is out of range (max 536870912).");
            return;
        }
        char reply[128];
        snprintf(reply, sizeof(reply), "{\"stored\":true,\"addr\":\"0x%llx\",\"len\":%u}", address, len);
        response(fd, 200, "application/json", reply);
        return;
#else
        response(fd, 409, "text/plain", "Snapshots are only available while supported GT7 is running on PS5.");
        return;
#endif
    }
#endif
    if (!strcmp(path, "/api/live/hud/visibility"))
    {
#ifdef PS5
        char identifier[96];
        char value[8] = "";
        int parsed = sscanf(body, "{\"identifier\":\"%95[^\"]\",\"enabled\":%7[^}]}",
                            identifier, value);
        int enabled = !strcmp(value, "true") ? 1 : !strcmp(value, "false") ? 0
                                                                           : -1;
        const char *error = parsed == 2 && enabled >= 0 ? race_menu_set(identifier, enabled) : "invalid HUD visibility request";
        response(fd, error ? 400 : 200, "text/plain",
                 error ? error : "HUD visibility saved.");
#else
        response(fd, 409, "text/plain", "Saving HUD visibility requires the PS5 payload.");
#endif
        return;
    }
    if (!strcmp(path, "/api/live/hud/config"))
    {
#ifdef PS5
        char file_path[512];
        int n = snprintf(file_path, sizeof(file_path), "%s/race-info-display.json", root);
        int result = n < 0 || (size_t)n >= sizeof(file_path) ? -2 : length >= 65535 || memchr(body, 0, length) ? -1
                                                                                                               : race_menu_replace(file_path, body);
        response(fd, result == -2 ? 500 : result ? 400
                                                 : 200,
                 "text/plain",
                 result == -2 ? "Could not save race-info-display.json." : result ? "Invalid Race Display settings or HUD hide-list limit exceeded."
                                                                                  : "Race Display settings saved.");
#else
        response(fd, 409, "text/plain", "Saving Race Display settings requires the PS5 payload.");
#endif
        return;
    }
    if (!strcmp(path, "/api/live/free-camera"))
    {
        unsigned normal_multiplier, fast_multiplier, vertical_multiplier;
        unsigned expected_normal, expected_fast, expected_vertical;
        int consumed = 0;
        char canonical[128];
        const char *format = "normal=%u&fast=%u&vertical=%u&expectedNormal=%u&expectedFast=%u&expectedVertical=%u";
        if (length >= sizeof(canonical) ||
            sscanf(body, "normal=%u&fast=%u&vertical=%u&expectedNormal=%u&expectedFast=%u&expectedVertical=%u%n",
                   &normal_multiplier, &fast_multiplier, &vertical_multiplier,
                   &expected_normal, &expected_fast, &expected_vertical, &consumed) != 6 ||
            consumed != (int)length ||
            normal_multiplier < 6 || normal_multiplier > 1000 ||
            fast_multiplier < 12 || fast_multiplier > 1000 ||
            vertical_multiplier < 1 || vertical_multiplier > 1000 ||
            expected_normal < 6 || expected_normal > 1000 ||
            expected_fast < 12 || expected_fast > 1000 ||
            expected_vertical < 1 || expected_vertical > 1000)
        {
            response(fd, 400, "text/plain", "Use normal 6-1000x, fast 12-1000x and vertical 1-1000x with the current camera sample.");
            return;
        }
        snprintf(canonical, sizeof(canonical), format, normal_multiplier, fast_multiplier,
                 vertical_multiplier, expected_normal, expected_fast, expected_vertical);
        if (strcmp(body, canonical))
        {
            response(fd, 400, "text/plain", "Invalid free-camera request.");
            return;
        }
#ifdef PS5
        Gt7FreeCamera before = {0, expected_normal, expected_fast, expected_vertical};
        int result = gt7_free_camera_set(&before, normal_multiplier, fast_multiplier, vertical_multiplier);
        if (result)
        {
            response(fd, 409, "text/plain", result == -2 ? "The camera multiplier changed since the last refresh. Refresh and retry." : "The free-camera multiplier could not be updated. Start GT7 with Free camera in replays on.");
            return;
        }
        strcpy(message, "Free-camera movement multipliers applied.");
        json_status(fd);
        return;
#else
        response(fd, 409, "text/plain", "Free-camera editing is only available while supported GT7 is running on PS5.");
        return;
#endif
    }
    if (!strcmp(path, "/api/mods"))
    {
        int r = mods_save(body);
        if (r == -3)
        {
            response(fd, 409, "text/plain", "The Balance settings were changed on another page.");
            return;
        }
        if (r)
        {
            response(fd, r == -1 ? 400 : 500, "text/plain", r == -1 ? "Invalid modifier settings." : "Could not save mods.json.");
            return;
        }
        static char reply[32768];
        int n = mods_status_json(reply, sizeof(reply));
        response(fd, n > 0 ? 200 : 500, n > 0 ? "application/json" : "text/plain", n > 0 ? reply : "Saved; could not read modifier state.");
        return;
    }
    if (!strcmp(path, "/api/start-check/ask-again") || !strcmp(path, "/api/start-check/new-career"))
    {
        if (!strcmp(path, "/api/start-check/new-career") && running_gt7())
        {
            response(fd, 409, "text/plain", "GT7 is running. Close it first.");
            return;
        }
        int r = !strcmp(path, "/api/start-check/new-career") ? career_start_new(body) : career_start_ask_again(body);
        if (r)
            response(fd, r == -1 ? 400 : 500, "text/plain", r == -1 ? "Unknown user." : "Could not save import-choice.json.");
        else
            start_check_reply(fd);
        return;
    }
    if (!strncmp(path, "/api/cleaner/", 13))
    {
        if (length)
        {
            response(fd, 400, "text/plain", "Unexpected request body");
            return;
        }
#ifdef PS5
        const char *why = atomic_load(&startup_pending) ? "Startup is still running. Please retry shortly."
                          : !strcmp(path, "/api/cleaner/undo") ? cleaner_undo()
                                                              : cleaner_start();
        if (why)
            response(fd, 409, "text/plain", why);
        else
            cleaner_reply(fd);
#else
        response(fd, 409, "text/plain", "Files can only be cleaned on a PS5.");
#endif
        return;
    }
    if (!strcmp(path, "/api/payload/stop"))
    {
        int icon = !strcmp(body, "icon=remove");
        if (length && !icon)
        {
            response(fd, 400, "text/plain", "Unexpected request body");
            return;
        }
#ifdef PS5
        if (gt7_engine_stop())
        {
            stop_refused(fd);
            return;
        }
#endif
        strcpy(message, "GT7 Enhanced Edition has stopped. Run the payload again to reconnect.");
        json_status(fd);
        stopping = 1;
#ifdef PS5
        icon_leaves = icon;
#endif
        return;
    }
    if (!strcmp(path, "/api/engine/stop"))
    {
        if (length)
        {
            response(fd, 400, "text/plain", "Unexpected request body");
            return;
        }
#ifdef PS5
        if (gt7_engine_stop())
        {
            stop_refused(fd);
            return;
        }
        notify("GT7 EE: Patch engine stopped.");
#endif
        strcpy(message, "Patch engine stopped. You can change settings or start it again.");
        json_status(fd);
        return;
    }
    if (!strcmp(path, "/api/shortcut/reinstall"))
    {
        if (length)
        {
            response(fd, 400, "text/plain", "Unexpected request body");
            return;
        }
#ifdef PS5
        unlink(DATA_DIR "/icon-installed");
        if (gt7_install_icon(1))
        {
            EngineHook hook;
            gt7_engine_hook(&hook);
            if (hook.damaged)
                snprintf(message, sizeof(message), "%s.", hook.problem);
            else
                strcpy(message, "Could not reinstall the home-screen shortcut. See " DATA_DIR "/startup.log.");
            response(fd, 409, "text/plain", message);
            return;
        }
        strcpy(message, "Home-screen shortcut reinstalled.");
        notify("GT7 EE: Home-screen shortcut reinstalled.");
        json_status(fd);
        return;
#else
        response(fd, 409, "text/plain", "Shortcut installation is only available on PS5.");
        return;
#endif
    }
    if (!strcmp(path, "/api/game/start"))
    {
        if (length)
        {
            response(fd, 400, "text/plain", "Unexpected request body");
            return;
        }
        int game = running_gt7();
        if (game)
        {
            response(fd, 409, "text/plain", game > 0 ? "GT7 is already running." : "Cannot establish that GT7 is closed; launch was not requested.");
            return;
        }
#ifdef PS5
        const char *stage;
        char failed[PATCH_FAILURE_SIZE];
        gt7_engine_launch_status(0, NULL, NULL, &stage, failed);
        const char *why = cleaner_works() ? "The game files are being cleaned. Start GT7 after that." : no_start(OVERLAY_PAGE, !strcmp(stage, STAGE_CHANGED) && !cleaner_done());
        if (why)
        {
            snprintf(message, sizeof(message), "%s", why);
            response(fd, 409, "text/plain", message);
            return;
        }
        int launch_result = gt7_launch_game();
        if (!wait_for_gt7_launch())
        {
            snprintf(message, sizeof(message), "GT7 did not appear after the launch request (result 0x%08x).", (unsigned)launch_result);
            response(fd, 409, "text/plain", message);
            return;
        }
        strcpy(message, "GT7 launch requested. The patch engine will apply saved patches as the game starts.");
        json_status(fd);
        return;
#else
        response(fd, 409, "text/plain", "GT7 launch is only available on PS5.");
        return;
#endif
    }
    if (!strcmp(path, "/api/start"))
    {
        if (length)
        {
            response(fd, 400, "text/plain", "Unexpected request body");
            return;
        }
        int game = running_gt7();
        if (game)
        {
            response(fd, 409, "text/plain", game > 0 ? "Fully close GT7 before starting the engine." : "Cannot establish that GT7 is closed; engine was not started.");
            return;
        }
        if (start_engine_for(OVERLAY_PAGE))
        {
            const char *why = message;
#ifdef PS5
            EngineHook hook;
            gt7_engine_hook(&hook);
            if (*hook.problem)
                why = hook.problem;
#endif
            response(fd, 409, "text/plain", why);
            return;
        }
#ifdef PS5
        char why[320];
        int copied = career_online_copied(why, sizeof(why));
        strcpy(message, copied > 0 ? "GT7 launch hook is ready. You can launch GT7 now."
                        : copied   ? "GT7 launch hook is ready, but the online save could not be copied yet."
                                   : "The engine is started. The online save is being copied; wait a minute before you start GT7.");
#endif
    }
    else
    {
        Config next = config;
        if (parse_config(body, &next))
        {
            response(fd, 400, "text/plain", "Invalid settings.");
            return;
        }
        if (save_config(root, &next))
        {
            response(fd, 500, "text/plain", "Could not save the settings; the previous ones are kept.");
            return;
        }
#ifdef PS5
        int had_hud = feature_on(FEATURE_RACE_INFO_DISPLAY);
#endif
        config = next;
#ifdef PS5
        if (had_hud != feature_on(FEATURE_RACE_INFO_DISPLAY))
            gt7_live_configure(!had_hud);
#endif
        message[0] = 0;
    }
    json_status(fd);
}
/* The end of main once other threads run. Those of mods.c and career_start.c
 * never end, and the SDK's own way out uses the kernel access without our lock
 * and unloads libraries under them. */
static int leave(int code)
{
#ifdef PS5
    fflush(stdout);
    _exit(code);
#endif
    return code;
}
int main(int argc, char **argv)
{
    unsigned port = PORT;
#ifndef PS5
    if (argc != 3)
    {
        fprintf(stderr, "Usage: %s LOCAL_STATE_DIRECTORY PORT\n", argv[0]);
        return 1;
    }
    root = argv[1];
    port = (unsigned)strtoul(argv[2], NULL, 10);
#else
    (void)argc;
    (void)argv;
    /* elfldr uses this syscall to assign payload.elf. Use the same mechanism
     * so process enumerators report the payload's real name. */
    syscall(SYS_thr_set_name, -1, "gt7-ee.elf");
    notify("GT7 EE %s: starting on port 7210.", VERSION);
#endif
    signal(SIGPIPE, SIG_IGN);
    signal(SIGTERM, stop);
    signal(SIGINT, stop);
    int s = open_listener(port);
#ifdef PS5
    /* An earlier one that was just stopped still ends its work. */
    for (int i = 0; s < 0 && i < 60; i++)
    {
        usleep(500000);
        s = open_listener(port);
    }
#endif
    if (s < 0)
    {
        perror("GT7 Enhanced Edition socket");
#ifdef PS5
        notify("GT7 EE: port %u is in use. If GT7Patcher or another GT7 EE is loaded, restart the console and load only one of them.", port);
#endif
        return 1;
    }
    if (initialize())
    {
        perror("GT7 Enhanced Edition initialization");
        close(s);
        return leave(1);
    }
#ifdef PS5
#ifdef GT7_LIVE_TEST
    /* Diagnostic build only: use a separate port and leave the running
     * payload's ShellCore launch hook and persisted choices untouched. */
    config.mask |= FEATURE_BIT(FEATURE_RACE_INFO_DISPLAY);
    extern int gt7_live_test_attach(void);
    strcpy(message, gt7_live_test_attach() ? "Live bridge test installation failed." : "Live bridge test installed. Waiting for the game UI callback.");
#else
    rename(DATA_DIR "/startup.log", DATA_DIR "/startup-before.log");
    FILE *log = fopen(DATA_DIR "/startup.log", "w");
    if (log)
    {
        fprintf(log, "GT7 Enhanced Edition %s main reached; firmware=%08x; web socket listening on 7210\n", VERSION, kernel_get_fw_version());
        fclose(log);
    }
    if (other_engine())
    {
        notify("GT7 EE: %s", message);
        start_saves();
    }
    else
    {
        atomic_store(&startup_pending, 1);
        if (pthread_create(&startup_thread, NULL, startup, NULL))
        {
            start_saves();
            strcpy(message, "Automatic setup could not start. GT7 Enhanced Edition is available on port 7210.");
        }
        else
            startup_thread_created = 1;
    }
#endif
#endif
    printf("GT7 Enhanced Edition %s on port %u\n", VERSION, port);
    fflush(stdout);
    time_t looked = 0;
    while (!stopping)
    {
        fd_set set;
        FD_ZERO(&set);
        FD_SET(s, &set);
        struct timeval timeout = {1, 0};
        int r = select(s + 1, &set, NULL, NULL, &timeout);
        if (r < 0)
        {
            if (errno == EINTR)
                continue;
            /* A suspend/resume can leave the descriptor unusable. Reopen the
             * endpoint in-process; only an explicit stop ends the payload. */
            close(s);
            s = -1;
            while (!stopping && (s = open_listener(port)) < 0)
                usleep(100000);
            continue;
        }
        /* Once a second, also while an open page keeps asking. */
        if (!r || time(NULL) != looked)
        {
#ifdef PS5
            /* Never touch the game bridge after GT7 has exited. In
             * particular, a crash can leave an eboot entry present long
             * enough for stale mdbg reads to stall the payload's main loop. */
            int game = running_gt7();
            if (game > 0)
            {
                hud_tick();
                cleaner_game_runs();
            }
            else if (game == 0)
                race_menu_reload();
#endif
            looked = time(NULL);
        }
        if (!r)
            continue;
        int c = accept(s, NULL, NULL);
        if (c < 0)
        {
            if (errno == EINTR)
                continue;
            close(s);
            s = -1;
            while (!stopping && (s = open_listener(port)) < 0)
                usleep(100000);
            continue;
        }
        serve(c);
        close(c);
    }
#ifdef PS5
    if (startup_thread_created)
        pthread_join(startup_thread, NULL);
    cleaner_end();
    career_stop();
    (void)gt7_engine_stop();
#endif
    /* Last: the port keeps the next payload out until this one is done. */
    if (s >= 0)
        close(s);
#ifdef PS5
    /* After everything else: the page may be open in the icon's own window,
     * and the console's installer can hang. */
    if (icon_leaves && gt7_remove_icon())
        notify("GT7 EE: The icon could not be removed. Delete it on the home screen.");
#endif
    return leave(0);
}
