/* SPDX-License-Identifier: GPL-3.0-only */
#include "report.h"

#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

#include "log_lines.h"

#define LOG_TAIL 32768
#define LOG_LINES 40
#define STARTS 6

typedef struct
{
    char *text;
    size_t used;
} Report;
__attribute__((format(printf, 2, 3))) static void add(Report *r, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(r->text + r->used, REPORT_SIZE + 1 - r->used, fmt, ap);
    va_end(ap);
    if (n > 0)
        r->used = r->used + (size_t)n > REPORT_SIZE ? REPORT_SIZE : r->used + (size_t)n;
}

/* The length of a version (1.0.0, 1.1.0-test1, 01.710.000) at s, 0 for anything else, also a network address. */
static size_t version_length(const char *s)
{
    size_t n = 0;
    unsigned dots = 0;
    for (; (s[n] >= '0' && s[n] <= '9') || s[n] == '.'; n++)
        dots += s[n] == '.';
    if (dots != 2 || n > 10)
        return 0;
    return !strncmp(s + n, "-test", 5) && s[n + 5] >= '1' && s[n + 5] <= '9' ? n + 6 : n;
}
/* Lines of startup.log with numbers in them. # is one number as the payload
 * writes it, ~ a game version. The lines without any are in log_lines.h, which
 * generate.py takes from src/engine.c. */
static const char *const numbered_lines[] = {
    "GT7 Enhanced Edition ~ main reached; firmware=#; web socket listening on #",
    "Game lookup: no game process",
    "Game lookup: pid=# gai=# title=PPSA01316 pvs=# ver=~ mm=# base=# size=#",
    "Game lookup: pid=# gai=# title=PPSA01317 pvs=# ver=~ mm=# base=# size=#",
    "Hook: ShellCore size=# table=# size=#",
    "Hook: candidate # pointers=# bytes # # # # # #",
    "Hook: fits 4.00-10.00 # pointers=# bytes # # # # # #",
    "Hook: fits 12.00+ # pointers=# bytes # # # # # #",
    "Icon: registration result #",
    "The console does not answer. Restart the PS5",
    "Rights: could not be given back, tried again at the next change",
};
static int matches(const char *pattern, const char *line)
{
    for (; *pattern; pattern++)
    {
        size_t n = 1;
        if (*pattern == '~')
            n = version_length(line);
        else if (*pattern == '#')
        {
            const char *digits = line + (*line == '-');
            digits += digits[0] == '0' && digits[1] == 'x' ? 2 : 0;
            size_t count = strspn(digits, "0123456789abcdef");
            n = count && count <= 20 ? (size_t)(digits - line) + count : 0;
        }
        else if (*pattern != *line)
            return 0;
        if (!n)
            return 0;
        line += n;
    }
    return !*line;
}
static int known_line(const char *line)
{
    for (size_t i = 0; i < sizeof(numbered_lines) / sizeof(*numbered_lines); i++)
        if (matches(numbered_lines[i], line))
            return 1;
    for (size_t i = 0; i < sizeof(log_lines) / sizeof(*log_lines); i++)
        if (matches(log_lines[i], line))
            return 1;
    return 0;
}

/* The whole lines at the end of a log, to be freed. */
static char *log_tail(const char *root, const char *name)
{
    char path[320];
    char *text = malloc(LOG_TAIL + 1);
    FILE *f = text && snprintf(path, sizeof(path), "%s/%s", root, name) < (int)sizeof(path) ? fopen(path, "rb") : NULL;
    size_t n = 0;
    int cut = 0;
    if (f)
    {
        if (!fseek(f, 0, SEEK_END))
        {
            long size = ftell(f);
            cut = size > LOG_TAIL;
            if (!fseek(f, cut ? size - LOG_TAIL : 0, SEEK_SET))
                n = fread(text, 1, LOG_TAIL, f);
        }
        fclose(f);
    }
    if (!text)
        return NULL;
    text[n] = 0;
    char *whole = cut ? strchr(text, '\n') : NULL;
    if (whole)
        memmove(text, whole + 1, strlen(whole + 1) + 1);
    return text;
}

typedef struct
{
    const char *text;
    unsigned times;
} LogLine;
/* room: how much of the report it may take, 0 for all that is left. */
static void add_log(Report *r, const char *root, const char *name, const char *title, size_t room)
{
    LogLine lines[LOG_LINES];
    unsigned count = 0, first = 0, left_out = 0;
    char *text = log_tail(root, name), *rest = text;
    for (char *line; text && (line = strsep(&rest, "\n"));)
    {
        if (!*line)
            continue;
        if (!known_line(line))
        {
            left_out++;
            continue;
        }
        if (count && !strcmp(lines[(count - 1) % LOG_LINES].text, line))
        {
            lines[(count - 1) % LOG_LINES].times++;
            continue;
        }
        lines[count++ % LOG_LINES] = (LogLine){line, 1};
    }
    if (!count && room)
    {
        free(text);
        return;
    }
    add(r, "\n%s, last lines (%u more lines are not shown here):\n", title, left_out);
    /* As many of the newest as fit. */
    size_t needed = 0;
    if (!room || room > REPORT_SIZE - r->used)
        room = REPORT_SIZE - r->used;
    for (first = count; first && count - first < LOG_LINES; first--)
    {
        needed += strlen(lines[(first - 1) % LOG_LINES].text) + 16;
        if (needed > room)
            break;
    }
    for (; first < count; first++)
    {
        const LogLine *line = &lines[first % LOG_LINES];
        if (line->times > 1)
            add(r, "%s (%u times)\n", line->text, line->times);
        else
            add(r, "%s\n", line->text);
    }
    free(text);
}

/* career-start.log without the user it names. */
static void add_starts(Report *r, const char *root)
{
    char lines[STARTS][240];
    unsigned count = 0;
    char *text = log_tail(root, "career-start.log"), *rest = text;
    for (char *line; text && (line = strsep(&rest, "\n"));)
    {
        unsigned y, mo, d, h, mi, s, step, saving, user, load, online, import, answer, dialog, loaded, asked, answered, done, blocked;
        int pid, end = 0;
        if (sscanf(line, "%4u-%2u-%2u %2u:%2u:%2u pid=%d step=%u saving=%u user=%8x load=%x online=%x import=%x answer=%u dialog=%x "
                         "loaded_ms=%u online_ms=%u answered_ms=%u done_ms=%u blocked=%u%n",
                   &y, &mo, &d, &h, &mi, &s, &pid, &step, &saving, &user, &load, &online, &import, &answer, &dialog,
                   &loaded, &asked, &answered, &done, &blocked, &end) != 20 || line[end])
            continue;
        snprintf(lines[count++ % STARTS], sizeof(lines[0]),
                 "%04u-%02u-%02u %02u:%02u step=%u saving=%u load=%#x online=%#x import=%#x answer=%u dialog=%#x ms=%u/%u/%u/%u blocked=%u",
                 y, mo, d, h, mi, step, saving, load, online, import, answer, dialog, loaded, asked, answered, done, blocked);
    }
    free(text);
    if (count)
        add(r, "\nCareer check, last states:\n");
    for (unsigned i = count > STARTS ? count - STARTS : 0; i < count; i++)
        add(r, "%s\n", lines[i % STARTS]);
}

static void add_hook(Report *r, const EngineHook *h)
{
    add(r, "Hook: %s%s", h->state, h->locked ? ", locked" : "");
    if (h->repairs)
        add(r, ", put in again %u times", h->repairs);
    if (h->matches >= 0)
    {
        add(r, ", callback found %d times", h->matches);
        if (h->older >= 0)
            add(r, " (%d like 4.00-10.00, %d like 12.00+)", h->older, h->matches - h->older);
        add(r, ", pointer %d times", h->pointers);
    }
    add(r, "%s%s\n", *h->problem ? ". " : "", h->problem);
}

/* So many places are named in all: the log behind them needs its room. */
#define PLACES_NAMED 40
static void add_places(Report *r, const LaunchCheck *check)
{
    unsigned named = 0, checked = 0, wrong = 0, patched = 0;
    for (unsigned i = 0; i < check->count; i++)
    {
        checked += check->features[i].checked;
        wrong += check->features[i].wrong;
        patched += check->features[i].patched;
    }
    add(r, "Places: %u checked, %u fit, %u do not fit%s\n", checked, checked - wrong, wrong, check->stopped ? ", stopped at one that could not be read" : "");
    static const unsigned char none[SDK_BYTES];
    const unsigned char *sdk = check->sdk;
    if (memcmp(sdk, none, SDK_BYTES))
        add(r, "SDK version in GT7: %x.%02x, %02x%02x%02x%02x%02x%02x%s\n", sdk[5], sdk[4], sdk[0], sdk[1], sdk[2], sdk[3], sdk[4], sdk[5],
            check->original ? ", the code is an original copy's" : "");
    if (wrong && patched)
        add(r, "Patched already: %u of those that fit\n", patched);
    for (unsigned i = 0; i < check->count; i++)
    {
        const PlaceCheck *p = &check->features[i];
        add(r, "- %s: %u of %u fit", p->name, p->checked - p->wrong, p->checked);
        unsigned j = 0;
        for (; j < p->wrong && j < CHECK_ADDRESSES && named < PLACES_NAMED; j++, named++)
        {
            add(r, "%s %#x", j ? "" : ", not:", (unsigned)p->address[j]);
            for (unsigned k = 0; k < p->size[j]; k++)
                add(r, "%s%02x", k ? "" : "=", p->found[j][k]);
        }
        add(r, "%s\n", p->wrong > j ? j ? " ..." : ", not: ..." : "");
    }
}

size_t report_write(const ReportFacts *f, char out[REPORT_SIZE + 1])
{
    Report r = {out, 0};
    const Config *c = f->config;
    size_t known = version_length(f->check->version);
    out[0] = 0;
    add(&r, "GT7 Enhanced Edition report 1\nVersion: %s\n", f->version);
    if (f->firmware)
        add(&r, "Firmware: %x.%02x%s\n", f->firmware >> 8, f->firmware & 0xff, f->firmware_known ? "" : ", not in the tables");
    add(&r, "Game: %s %s\n", f->title, !*f->check->version ? "version not seen yet" : known && !f->check->version[known] ? f->check->version : "unknown version");
    add(&r, "GT7 is running: %s\n", f->running < 0 ? "not known" : f->running ? "yes" : "no");
    add_hook(&r, f->hook);
    add(&r, "eboot.bin in a backports folder: %s\n", f->overlay);
    add(&r, "Other GT7 payloads: %s\n", f->payloads);
    add(&r, "\nLast start: %s (%u since the payload was loaded)\n", f->stage, f->launches);
    if (*f->failed)
        add(&r, "Reason: %s\n", f->failed);
    if (f->check->base)
        add(&r, "Address: %#lx\n", (unsigned long)f->check->base);
    if (f->check->code_places)
        add(&r, "Code of GT7: %u of %u places could be read%s\n", f->check->code_read, f->check->code_places,
            f->check->code_kept ? ", locked by the PS5 (disc or PS Store copy on firmware 14)" : "");
    add_places(&r, f->check);
    add(&r, "Career: %s\n", f->career);
    add(&r, "Dealers: %s\n", f->dealers);
    add(&r, "%s", f->balance);
    add(&r, "Turned on:");
    for (unsigned i = 0; i < PATCH_COUNT; i++)
        if (c->mask & FEATURE_BIT(i))
            add(&r, " %s", feature_source(i));
    /* That these are set, not to what. */
    add(&r, "%s%s%s%s%s\n", c->units ? " units" : "", c->language >= 0 ? " language" : "", c->country >= 0 ? " flag" : "",
        c->aspect >= 0 ? " screen_shape" : "", c->career_check ? " career_check" : "");
    add_starts(&r, f->root);
    add_log(&r, f->root, "startup-before.log", "Log of the time before", 700);
    add_log(&r, f->root, "startup.log", "Log", 0);
    return r.used;
}
