/* SPDX-License-Identifier: GPL-3.0-only
 * The payload's file cleaner with made-up files: every job is also ended at
 * every single file operation, as by a power cut, and run on a drive that fills
 * up at each one. After that the backports folder is as before or complete, and
 * the game's own files are never touched. A stand-in of the launch engine closes
 * GT7, and its files are gone then. With -DTABLE: the real table. */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "sha256.h"
#ifdef TABLE
#include "cleaner.h"

static void hex(const uint8_t sum[32], char out[65])
{
    for (int i = 0; i < 32; i++)
        sprintf(out + 2 * i, "%02x", sum[i]);
}
int main(void)
{
    /* SHA-256 against the standard's examples, also in pieces. */
    static const struct { const char *text, *sum; } known[] = {
        {"", "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"},
        {"abc", "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"},
        {"abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq", "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1"}};
    char text[65];
    uint8_t sum[32];
    Sha256 s;
    for (unsigned i = 0; i < 3; i++)
        for (unsigned step = 1; step < 60; step++)
        {
            sha256_start(&s);
            for (size_t at = 0, n = strlen(known[i].text); at < n; at += step)
                sha256_add(&s, known[i].text + at, n - at < step ? n - at : step);
            sha256_end(&s, sum);
            hex(sum, text);
            assert(!strcmp(text, known[i].sum));
        }
    sha256_start(&s);
    for (unsigned i = 0; i < 1000; i++)
    {
        char piece[1000];
        memset(piece, 'a', sizeof(piece));
        sha256_add(&s, piece, sizeof(piece));
    }
    sha256_end(&s, sum);
    hex(sum, text);
    assert(!strcmp(text, "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0"));

    unsigned inputs = 0;
    for (unsigned i = 0; i < clean_file_count; i++)
    {
        const CleanFile *f = &clean_files[i];
        assert(f->count && *f->path != '/' && !strstr(f->path, "..") && strncmp(f->path, "sce_sys", 7));
        for (unsigned k = 0; k < f->count; k++, inputs++)
        {
            const CleanInput *in = &f->inputs[k];
            uint32_t end = 0, from = 0;
            assert(in->count && in->size + in->shift == f->size - (f->size - in->size - in->shift) && memcmp(in->sha256, f->sha256, 32));
            for (unsigned r = 0; r < in->count; r++)
            {
                assert(in->records[r].size && in->records[r].at >= end && in->records[r].from == from);
                end = in->records[r].at + in->records[r].size;
                from += in->records[r].size;
                assert(end <= f->size);
            }
            /* The old mark is among the corrections, so it does not matter which one the old file had. */
            assert(!in->records[0].at && in->records[0].size >= 4 && !memcmp(in->data, "\x4f\x15\x3d\x1d", 4));
        }
    }
    assert(!strcmp(clean_files[clean_file_count - 1].path, "eboot.bin") && !strcmp(clean_files_title, "PPSA01317"));
    printf("clean table: %u files, %u old ones, ok\n", clean_file_count, inputs);
    return 0;
}
#else
#define clean_files the_files /* filled below */
#define clean_file_count the_count
#include "cleaner.h"
#undef clean_files
#undef clean_file_count
#include "career_files.h"
#include "made_program.h"
#include "mounts.h"
#include "overlay.h"
#include "title.h"

#include <dirent.h>
#include <errno.h>
#include <pthread.h>
#include <fcntl.h>
#include <stdarg.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define ROOT SYSTEM_ROOT
#define SANDBOX ROOT "/mnt/sandbox/PPSA01317_000"
#define APP0 SANDBOX "/app0"
#define BACKPORTS ROOT "/data/homebrew/backports"
#define OURS BACKPORTS "/PPSA01317"
#define CRASHED 77
#define CHECK(c)                                                                                                   \
    do                                                                                                             \
    {                                                                                                              \
        if (!(c))                                                                                                  \
        {                                                                                                          \
            fprintf(stderr, "FAIL %s:%d (%s %d): %s\n%s\n", __FILE__, __LINE__, phase, fault_at, #c, reply);        \
            exit(1);                                                                                               \
        }                                                                                                          \
    } while (0)

static const char *phase = "";
static char reply[4096];
static enum { NO_FAULT, CRASH, FAILS_FROM, FAILS_ONCE } fault_mode;
static int fault_at, fault_count;
static _Atomic int game, mounter, stop, used, notes, failures_told, clean_told, no_space, slow;
static uint32_t firmware;
static const char *spoiled; /* a new file in which the drive changes a byte */
static const char *title = "PPSA01317";
const char *title_id(void) { return title; }
uint32_t kernel_get_fw_version(void) { return firmware; }
int gt7_firmware_known(void) { return firmware && firmware < 0x15000000; }

int career_fault(const char *op)
{
    if (no_space && !strcmp(op, "space"))
        return 1;
    if (spoiled && !strcmp(op, "fsync"))
    {
        char path[300];
        snprintf(path, sizeof(path), DATA_DIR "/cleaner/new/%s", spoiled);
        int fd = open(path, O_RDWR);
        char byte;
        if (fd >= 0)
            CHECK(pread(fd, &byte, 1, 5001) == 1 && (byte ^= 1, pwrite(fd, &byte, 1, 5001) == 1) && !close(fd));
    }
    if (!strcmp(op, "copy"))
        usleep((unsigned)slow * 1000);
    if (!fault_mode)
        return 0;
    fault_count++;
    if (fault_mode == CRASH && fault_count == fault_at)
        _exit(CRASHED);
    if (!strcmp(op, "unlink")) /* clearing up; what is left does no harm */
        return 0;
    return fault_mode == FAILS_FROM ? fault_count >= fault_at : fault_mode == FAILS_ONCE && fault_count == fault_at;
}
int save_rights_begin(void) { return 0; }
void save_rights_end(void) {}
void notify(const char *format, ...)
{
    failures_told += !strcmp(format, "GT7 EE: The files could not be cleaned. The GT7 EE page says why.");
    clean_told += !strncmp(format, "GT7 EE: The files of GT7 are clean already.", 43);
    notes++;
}
int getfsstat(struct statfs *list, long size, int flags)
{
    (void)flags;
    if (list && size >= (long)sizeof(*list) && used)
    {
        strcpy(list->f_fstypename, "unionfs");
        strcpy(list->f_mntfromname, "<above>:/data/homebrew/backports/PPSA01317");
        strcpy(list->f_mntonname, "/system_ex/app/PPSA01317");
    }
    return used;
}
static int is_game(void) { return game; }
static int is_mounter(void) { return mounter; }
static int is_stop(void) { return stop; }
/* The rest of the payload and GT7. How a start of it ends: */
static enum { OTHER_COPY, FITS, NOT_REPORTED, NO_START } start_ends;
static int most = 5000, not_closed, starts;
static _Atomic int fits, engine_runs;
static double opened, open_for; /* s */
static const char *refusal;
static pthread_t engine;
static double now(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)t.tv_sec + (double)t.tv_nsec / 1e9;
}
static void sandbox(int there) { (void)(there ? rename(ROOT "/closed", SANDBOX) : rename(SANDBOX, ROOT "/closed")); }
static void close_it(void)
{
    open_for = now() - opened;
    sandbox(0);
    game = 0;
}
static void *run_engine(void *unused)
{
    usleep(2000);
    if (!cleaner_before_close((unsigned)most))
        abort(); /* its own start, also when the time was over */
    if (!not_closed)
        close_it();
    engine_runs = 0;
    return unused;
}
static void start_game(void)
{
    starts++;
    opened = now();
    if (start_ends == NO_START)
        return;
    sandbox(1);
    game = 1;
    fits = start_ends == FITS;
    engine_runs = start_ends == OTHER_COPY;
    if (engine_runs && (pthread_create(&engine, NULL, run_engine, NULL) || pthread_detach(engine)))
        abort();
}
static int game_fits(void) { return fits; }
static int close_game(void)
{
    if (not_closed)
        return -1;
    close_it();
    return 0;
}
static const char *refused(void) { return refusal; }
static const CleanerCalls calls = {is_game, is_mounter, is_stop, refused, start_game, game_fits, close_game};

/* The made-up game: a library that was clean all the time, one shorter by a new
 * signature, and the program, known in two old forms. Both of these also as another
 * copy has them: as long as the clean file and changed in places of its own. */
#define FILES 3
static uint8_t *clean[FILES], *old[FILES], *second[FILES];
static CleanRecord records[FILES][4], second_records[FILES][3];
static uint8_t *fixes[FILES], *second_fixes[FILES];
static CleanInput inputs[FILES][3];
CleanFile clean_files[FILES] = {{"logi.prx", 70001, {0}, inputs[0], 1}, {"sce_module/libc.prx", 66000, {0}, inputs[1], 3}, {"eboot.bin", 0, {0}, inputs[2], 3}};
const unsigned clean_file_count = FILES;
const char clean_files_title[] = "PPSA01317";

static void sum_of(const void *data, size_t size, uint8_t out[32])
{
    Sha256 s;
    sha256_start(&s);
    sha256_add(&s, data, size);
    sha256_end(&s, out);
}
static void make_game(void)
{
    /* The clean program is one that the look into the backports folders knows. */
    uint8_t *program;
    size_t program_size;
    made_checksums();
    made_program("build/clean-program", MADE_RETAIL, -1, 0);
    if (read_file("build/clean-program", &program, &program_size) || remove("build/clean-program"))
        abort();
    clean_files[2].size = (uint32_t)program_size;
    for (unsigned f = 0; f < FILES; f++)
    {
        uint32_t size = clean_files[f].size, at[4] = {0, 5000, 65536 - 7, size - 3}, n[4] = {60, 1, 20, 3}, from = 0;
        clean[f] = malloc(size);
        old[f] = malloc(size);
        fixes[f] = malloc(100);
        for (uint32_t i = 0; i < size; i++)
            clean[f][i] = (uint8_t)(i * 7 + (i >> 9) + f);
        memcpy(clean[f], "\x4f\x15\x3d\x1d", 4);
        if (f == 2)
            memcpy(clean[f], program, size);
        memcpy(old[f], clean[f], size);
        for (unsigned r = 0; r < 4; r++)
        {
            records[f][r] = (CleanRecord){at[r], n[r], from};
            memcpy(fixes[f] + from, clean[f] + at[r], n[r]);
            memset(old[f] + at[r], 0xee, n[r]);
            from += n[r];
        }
        sum_of(clean[f], size, clean_files[f].sha256);
        /* 48 bytes shorter in front, with a mark at the new start. */
        memcpy(old[f] + 48, "\x4f\x15\x3d\x1d", 4);
        inputs[f][0] = (CleanInput){size - 48, 48, {0}, records[f], 4, fixes[f]};
        sum_of(old[f] + 48, size - 48, inputs[f][0].sha256);
        /* The same length, with the mark where it was. */
        memcpy(old[f], "\x4f\x15\x3d\x1d", 4);
        inputs[f][1] = (CleanInput){size, 0, {0}, records[f], 4, fixes[f]};
        sum_of(old[f], size, inputs[f][1].sha256);
        /* Another copy: the PS5's mark, a place across two pieces, the end. */
        uint32_t there[3] = {0, 65536 - 3, size - 16}, long_[3] = {4, 9, 15};
        second[f] = malloc(size);
        second_fixes[f] = malloc(100);
        memcpy(second[f], clean[f], size);
        from = 0;
        for (unsigned r = 0; r < 3; r++)
        {
            second_records[f][r] = (CleanRecord){there[r], long_[r], from};
            memcpy(second_fixes[f] + from, clean[f] + there[r], long_[r]);
            memset(second[f] + there[r], 0xdd, long_[r]);
            from += long_[r];
        }
        memcpy(second[f], "\x54\x14\xf5\xee", 4);
        inputs[f][2] = (CleanInput){size, 0, {0}, second_records[f], 3, second_fixes[f]};
        sum_of(second[f], size, inputs[f][2].sha256);
    }
    free(program);
}
static void put(const char *path, const void *data, size_t size)
{
    char at[512];
    snprintf(at, sizeof(at), "%s", path);
    for (char *p = at + 1; (p = strchr(p, '/')); *p++ = '/')
    {
        *p = 0;
        mkdir(at, 0777);
    }
    FILE *f = fopen(path, "wb");
    if (!f || fwrite(data, 1, size, f) != size || fclose(f))
        abort();
}
#define PUT(path, text) put(path, text, strlen(text))
static int holds(const char *path, const void *data, size_t size)
{
    FILE *f = fopen(path, "rb");
    uint8_t *got = malloc(size + 1);
    int same = f && fread(got, 1, size + 1, f) == size && !memcmp(got, data, size);
    free(got);
    if (f)
        fclose(f);
    return same;
}
static void list_into(char *out, size_t size, const char *folder)
{
    struct dirent **names;
    int n = scandir(folder, &names, NULL, alphasort);
    for (int i = 0; i < n; i++)
    {
        char path[600];
        struct stat info;
        if (names[i]->d_name[0] != '.')
        {
            snprintf(path, sizeof(path), "%s/%s", folder, names[i]->d_name);
            stat(path, &info);
            size_t at = strlen(out);
            uint64_t hash = 0;
            if (S_ISDIR(info.st_mode))
                snprintf(out + at, size - at, "%s/\n", path), list_into(out, size, path);
            else
                file_hash(path, &hash), snprintf(out + at, size - at, "%s %lx\n", path, (unsigned long)hash);
        }
        free(names[i]);
    }
    if (n >= 0)
        free(names);
}
static const char *listed(char out[4000], const char *folder)
{
    *out = 0;
    list_into(out, 4000, folder);
    return out;
}
/* mark: a package, whose files have the PS5's mark. */
static void new_console(int mark)
{
    CHECK(!system("rm -rf " ROOT));
    put(APP0 "/logi.prx", clean[0], clean_files[0].size);
    put(APP0 "/sce_module/libc.prx", old[1] + 48, clean_files[1].size - 48);
    put(APP0 "/eboot.bin", old[2], clean_files[2].size);
    if (mark)
        for (unsigned f = 0; f < FILES; f++)
        {
            char path[300];
            snprintf(path, sizeof(path), APP0 "/%s", clean_files[f].path);
            int fd = open(path, O_WRONLY);
            CHECK(pwrite(fd, "\x54\x14\xf5\xee", 4, 0) == 4);
            close(fd);
        }
    PUT(ROOT "/data/shadowmount/debug.log", "[1] start\n[1] ShadowMount+ v1.7beta12 exFAT/UFS\n");
    PUT(ROOT "/data/gt7-ee/x", "");
    mounter = 1;
    game = stop = used = no_space = slow = fits = not_closed = starts = failures_told = 0;
    most = 5000;
    start_ends = OTHER_COPY;
    refusal = NULL;
    firmware = 0x13000000;
}
static const char *state(void)
{
    static char word[20];
    CHECK(cleaner_json(reply, sizeof(reply)) > 0);
    CHECK(sscanf(reply, "{\"state\":\"%19[a-z]", word) == 1);
    return word;
}
static int is(const char *word) { return !strcmp(state(), word); }
static void wait_end(void)
{
    while (is("copying") || is("reading") || is("restoring") || is("placing") || is("undoing") || engine_runs)
        usleep(500);
    if (!cleaner_works())
        cleaner_end(); /* it clears up after the last word */
}
static void run(void)
{
    CHECK(!cleaner_start());
    while (cleaner_works() || engine_runs)
        usleep(500);
    cleaner_end();
}
static void load(void)
{
    cleaner_end();
    cleaner_begin(&calls);
    wait_end();
}
static int complete(const char *folder)
{
    char eboot[300], libc[300];
    struct stat info;
    snprintf(eboot, sizeof(eboot), "%s/eboot.bin", folder);
    snprintf(libc, sizeof(libc), "%s/sce_module/libc.prx", folder);
    return holds(eboot, clean[2], clean_files[2].size) && holds(libc, clean[1], clean_files[1].size) && !stat(libc, &info) && (info.st_mode & 0777) == 0777;
}
static void other_files(void)
{
    PUT(OURS "/fakelib/libSceAgc.sprx", "a backport");
    PUT(OURS "/eboot.bin", "the one that was there");
    PUT(OURS "/sce_module/libother.prx", "stays");
}

int main(void)
{
    char before[4000], after[4000], app[4000], app_after[4000];
    make_game();

    for (int mark = 0; mark < 2; mark++)
        for (int others = 0; others < 2; others++)
        {
            phase = others ? "folder is there" : mark ? "package" : "folder game";
            new_console(mark);
            if (others)
                other_files();
            listed(before, BACKPORTS);
            listed(app, APP0);
            load();
            CHECK(is("idle") && strstr(reply, "\"inPlace\":false"));
            not_closed = 1;
            CHECK(!cleaner_start());
            CHECK(cleaner_start()); /* one at a time */
            wait_end();
            CHECK(is("waiting") && cleaner_works() && starts == 1 && access(DATA_DIR "/cleaner/new/eboot.bin", F_OK) == 0);
            CHECK(strstr(reply, "\"path\":\"logi.prx\",\"kind\":\"clean\"") && strstr(reply, "\"path\":\"eboot.bin\",\"kind\":\"old\""));
            usleep(20000);
            CHECK(is("waiting") && !strcmp(listed(after, BACKPORTS), before)); /* nothing before GT7 is closed */
            close_it();
            not_closed = 0;
            while (!is("done"))
                usleep(500);
            CHECK(complete(OURS) && strstr(reply, "\"inPlace\":true") && !cleaner_works() && access(OURS "/logi.prx", F_OK));
            CHECK(!others || holds(OURS "/fakelib/libSceAgc.sprx", "a backport", 10));
            /* The copies of the old files go right after the last word. */
            for (int i = 0; i < 10000 && !access(DATA_DIR "/cleaner/old", F_OK); i++)
                usleep(500);
            CHECK(access(DATA_DIR "/cleaner/new", F_OK) && access(DATA_DIR "/cleaner/old", F_OK));
            CHECK(cleaner_done());
            cleaner_game_runs();
            CHECK(!cleaner_done() && is("idle") && strstr(reply, "\"inPlace\":true"));
            load();
            CHECK(is("idle") && strstr(reply, "\"inPlace\":true") && complete(OURS));
            /* What went in is the clean game for the next start, from 13.00 on. */
            CHECK(!overlay_look(clean_files_title, OVERLAY_PAGE));
            overlay_report(after, sizeof(after));
            CHECK(!strcmp(after, "clean, internal drive"));
            firmware = 0x12700000;
            CHECK(overlay_look(clean_files_title, OVERLAY_PAGE));
            firmware = 0x13000000;
            /* GT7 still gets the old ones: said, nothing moves, and it is not started for that. */
            run();
            CHECK(starts == 1 && is("failed") && strstr(reply, "in the backports folder already") && complete(OURS));
            game = 1;
            CHECK(cleaner_undo());
            game = 0;
            CHECK(!cleaner_undo());
            wait_end();
            if (!others)
                mkdir(BACKPORTS, 0777);
            CHECK(is("undone") && !strcmp(listed(after, BACKPORTS), before) && strstr(reply, "\"inPlace\":false"));
            sandbox(1);
            CHECK(!strcmp(listed(app_after, APP0), app));
            CHECK(!cleaner_undo());
            wait_end();
            CHECK(is("failed") && strstr(reply, "no clean files"));
        }

    /* The other copy that is known, as a package has it and with the older mark. One byte that differs from it, and it is not known. */
    phase = "second copy";
    for (int way = 0; way < 4; way++)
    {
        new_console(way % 2);
        for (unsigned f = 1; f < FILES; f++)
        {
            char path[300];
            snprintf(path, sizeof(path), APP0 "/%s", clean_files[f].path);
            unlink(path);
            memcpy(second[f], way % 2 ? "\x54\x14\xf5\xee" : "\x4f\x15\x3d\x1d", 4);
            second[f][61] ^= way > 1;
            put(path, second[f], clean_files[f].size);
            second[f][61] ^= way > 1;
        }
        other_files();
        listed(before, BACKPORTS);
        listed(app, APP0);
        load();
        run();
        if (way > 1)
            CHECK(is("failed") && strstr(reply, "does not know this copy of GT7 yet (eboot.bin)") && !strcmp(listed(after, BACKPORTS), before));
        else
        {
            CHECK(is("done") && complete(OURS) && holds(OURS "/fakelib/libSceAgc.sprx", "a backport", 10));
            CHECK(!cleaner_undo());
            wait_end();
            CHECK(is("undone") && !strcmp(listed(after, BACKPORTS), before));
        }
        sandbox(1);
        CHECK(!strcmp(listed(app_after, APP0), app));
    }

    phase = "clean copy";
    new_console(0);
    put(APP0 "/sce_module/libc.prx", clean[1], clean_files[1].size);
    put(APP0 "/eboot.bin", clean[2], clean_files[2].size);
    load();
    notes = clean_told = 0;
    run();
    CHECK(is("clean") && starts == 1 && strstr(reply, "\"kind\":\"clean\"") && access(OURS, F_OK) && !game);
    CHECK(clean_told == 1 && notes == 1); /* GT7 was closed: said on the PS5, once */

    phase = "GT7 fits";
    new_console(0);
    start_ends = FITS;
    load();
    notes = 0;
    run();
    CHECK(is("clean") && game && access(OURS, F_OK) && !strstr(reply, "kind") && !notes); /* the launch engine says that the patches are in */
    /* A start that is not for the cleaner copies nothing and is not held up. */
    double began = now();
    CHECK(!cleaner_before_close(3000));
    CHECK(now() - began < 0.5 && access(DATA_DIR "/cleaner/old", F_OK));

    phase = "GT7 is not kept open";
    for (int way = 0; way < 6; way++)
    {
        static const char *const says[] = {"took too long", "took too long", "does not let", "was closed again", "could not be closed", "could not be started"};
        new_console(1);
        other_files();
        listed(before, BACKPORTS);
        load();
        start_ends = way < 3 ? OTHER_COPY : way < 5 ? NOT_REPORTED : NO_START;
        slow = way < 2 ? 900 : 0;
        most = way == 1 ? 0 : 150;
        not_closed = way == 4;
        if (way == 2) /* a drive that gives an error */
            fault_mode = FAILS_ONCE, fault_at = 1, fault_count = -100000;
        CHECK(!cleaner_start());
        if (way == 2)
        {
            while (!starts)
                usleep(100);
            fault_count = 0;
        }
        wait_end();
        fault_mode = NO_FAULT;
        CHECK(is("failed") && strstr(reply, says[way]) && starts == 1 && game == (way == 4));
        CHECK(failures_told == (way < 5)); /* once, but not when GT7 never came */
        CHECK(way > 3 || open_for < 0.7);
        CHECK(!strcmp(listed(after, BACKPORTS), before) && access(DATA_DIR "/cleaner/old", F_OK) && access(DATA_DIR "/cleaner/new", F_OK));
        /* The start after it is nobody's: no copy, no wait. */
        began = now();
        CHECK(!cleaner_before_close(3000) && now() - began < 0.5);
    }

    phase = "closed in the middle";
    new_console(1);
    load();
    slow = 150;
    CHECK(!cleaner_start());
    while (!starts)
        usleep(100);
    usleep(120000); /* eboot.bin is open, the libraries are not yet */
    close_it();
    wait_end();
    CHECK(is("failed") && strstr(reply, "does not let the game files be read") && access(OURS, F_OK) && failures_told == 1);

    phase = "not on this one";
    new_console(0);
    load();
    static const uint32_t firmwares[] = {0, 0x09600000, 0x10200000, 0x12700000, 0x15100000};
    for (unsigned i = 0; i < 5; i++)
    {
        firmware = firmwares[i];
        const char *why = cleaner_start();
        CHECK(why && strstr(why, "Below firmware 13.00") && strstr(why, "on a PC") && (state(), strstr(reply, why)));
    }
    firmware = 0x13000000;
    title = "PPSA01316";
    CHECK(strstr(cleaner_start(), "PPSA01316") && (state(), strstr(reply, "\"blocked\":\"The clean files are known for PPSA01317 only")));
    title = "PPSA01317";
    refusal = "There is no copy of the online save.";
    run();
    CHECK(is("failed") && strstr(reply, "There is no copy of the online save. Nothing was changed.") && !starts && !game && access(OURS, F_OK));
    refusal = NULL;

    /* A clean file that did not come out right never gets into the folder: with one wrong byte in the table, for each
     * file and both marks, and when the drive gives back another byte than was written. */
    phase = "one byte is wrong";
    for (int way = 0; way < 6; way++)
    {
        unsigned file = 1 + (unsigned)way % 2;
        new_console(way / 2 == 1);
        other_files();
        listed(before, BACKPORTS);
        listed(app, APP0);
        load();
        fixes[file][61] ^= way < 4;
        spoiled = way < 4 ? NULL : clean_files[file].path;
        run();
        spoiled = NULL;
        fixes[file][61] ^= way < 4;
        fault_at = way;
        CHECK(is("failed") && strstr(reply, "The clean files could not be made. Nothing was changed.") && strstr(reply, "\"inPlace\":false"));
        CHECK(!strcmp(listed(after, BACKPORTS), before) && access(DATA_DIR "/cleaner/new", F_OK) && access(DATA_DIR "/cleaner/placed.txt", F_OK));
        sandbox(1);
        CHECK(!strcmp(listed(app_after, APP0), app));
    }
    phase = "unknown file";
    new_console(1);
    other_files();
    PUT(APP0 "/sce_module/libc.prx", "something else");
    listed(before, BACKPORTS);
    load();
    run();
    CHECK(is("failed") && strstr(reply, "does not know this copy of GT7 yet (sce_module/libc.prx), so nothing was changed") && strstr(reply, "\"kind\":\"unsupported\",\"size\":14") && strstr(reply, "\"kind\":\"old\""));
    CHECK(!strcmp(listed(after, BACKPORTS), before) && access(DATA_DIR "/cleaner/new", F_OK) && failures_told == 1);
    /* An original copy's eboot.bin: named as such. With a part of its blocks it is any other one. */
    for (made_other = 2; made_other <= 10; made_other += 8)
    {
        sandbox(1);
        unlink(APP0 "/eboot.bin");
        made_program(APP0 "/eboot.bin", MADE_FAKE, -1, 0);
        run();
        CHECK(is("failed") && strstr(reply, made_other == 10 ? "This is an original copy, there is nothing to clean" : "does not know this copy of GT7 yet (eboot.bin)"));
        CHECK(!strcmp(listed(after, BACKPORTS), before) && access(DATA_DIR "/cleaner/new", F_OK));
    }
    made_other = 0;
    sandbox(1);
    unlink(APP0 "/eboot.bin");
    run();
    CHECK(is("failed") && strstr(reply, "does not let the game files be read"));

    phase = "not possible";
    new_console(0);
    load();
    game = 1;
    CHECK(strstr(cleaner_start(), "Close GT7 first"));
    game = -1;
    CHECK(cleaner_start() && cleaner_undo());
    game = 0;
    mounter = 0;
    CHECK(strstr(cleaner_start(), "ShadowMountPlus"));
    mounter = 1;
    no_space = 1;
    run();
    CHECK(is("failed") && strstr(reply, "Not enough free space") && access(OURS, F_OK) && !starts && !failures_told);
    no_space = 0;
    PUT(ROOT "/mnt/usb1/homebrew/backports/PPSA01317 old/x", "");
    run();
    CHECK(is("failed") && strstr(reply, "another backports folder for GT7, and only one can work: /mnt/usb1/homebrew/backports/PPSA01317 old.") && !starts);
    CHECK(!system("rm -rf " ROOT "/mnt/usb1"));
    PUT(ROOT "/mnt/ext5/my games/backports/PPSA01317/x", "");
    static const char *const configs[] = {"[scan]\npath = \"/mnt/ext5/my games/\"\n", "scanpath=/mnt/ext5/my games\r\n", "  ScanPath = /mnt/ext5/my games # mine\n"};
    for (unsigned i = 0; i < 3; i++)
    {
        PUT(ROOT "/data/shadowmount/config.ini", configs[i]);
        run();
        CHECK(is("failed") && strstr(reply, "/mnt/ext5/my games/backports/PPSA01317."));
    }
    PUT(ROOT "/data/shadowmount/config.ini", "#path = /mnt/ext5/my games\nscanpath=/data/homebrew/\n");
    run();
    CHECK(is("done") && complete(OURS));

    phase = "versions";
    static const struct { const char *version; int old; } versions[] = {{"1.6beta16", 1}, {"1.7alpha13fix1", 1}, {"1.7aplha5", 1}, {"1.7beta1", 1}, {"1.5beta6-fix1", 1}, {"1.15-beta2", 1},
        {"1.7beta2", 0}, {"1.7beta10", 0}, {"1.7-beta5fix1", 0}, {"1.17beta13b", 0}, {"1.7beta14a", 0}, {"1.7", 0}, {"1.8", 0}, {"2.0", 0}, {"unknown", 0}};
    for (unsigned i = 0; i < sizeof(versions) / sizeof(versions[0]); i++)
    {
        char log[100];
        new_console(0);
        snprintf(log, sizeof(log), "[12:00:00] ShadowMount+ v%s exFAT\n", versions[i].version);
        PUT(ROOT "/data/shadowmount/debug.log", log);
        load();
        run();
        CHECK(versions[i].old ? is("failed") && strstr(reply, "too old") : is("done"));
    }

    phase = "folder with a longer name";
    new_console(1);
    PUT(BACKPORTS "/PPSA01317 b/x", "");
    PUT(BACKPORTS "/PPSA01317 a/x", "");
    load();
    run();
    CHECK(is("done") && complete(BACKPORTS "/PPSA01317 a") && access(OURS, F_OK) && !failures_told);

    phase = "in use";
    new_console(0);
    load();
    used = 1;
    run();
    CHECK(is("failed") && strstr(reply, "still in use") && access(OURS, F_OK) && access(DATA_DIR "/cleaner/new", F_OK) && failures_told == 1);

    phase = "stopped";
    new_console(0);
    load();
    not_closed = 1;
    CHECK(!cleaner_start());
    wait_end();
    CHECK(is("waiting"));
    stop = 1;
    cleaner_end();
    CHECK(is("failed") && access(OURS, F_OK) && !failures_told);

    phase = "changed since";
    new_console(0);
    other_files();
    load();
    run();
    CHECK(is("done"));
    PUT(OURS "/eboot.bin", "the player's own");
    CHECK(!cleaner_undo());
    wait_end();
    CHECK(is("undone") && strstr(reply, "1 file was changed") && holds(OURS "/eboot.bin", "the player's own", 16) && access(OURS "/sce_module/libc.prx", F_OK));
    CHECK(holds(DATA_DIR "/cleaner/kept/eboot.bin", "the one that was there", 22));
    /* What was kept is not written over by the next one. */
    run();
    CHECK(is("done") && complete(OURS) && holds(DATA_DIR "/cleaner/kept/eboot.bin", "the player's own", 16));
    CHECK(!system("grep -rqs 'the one that was there' " DATA_DIR "/cleaner/kept-*"));

    /* A power cut at every step of cleaning, and of taking the files out. */
    for (int undoing = 0; undoing < 2; undoing++)
        for (int others = 0; others < 2; others++)
        {
            phase = undoing ? "power cut while undoing" : "power cut";
            int crashes = 0;
            for (fault_at = 1;; fault_at++)
            {
                new_console(1);
                mkdir(ROOT "/data/homebrew", 0777);
                mkdir(BACKPORTS, 0777);
                if (others)
                    other_files();
                listed(before, BACKPORTS);
                listed(app, APP0);
                fflush(stdout);
                cleaner_end();
                pid_t child = fork();
                if (!child)
                {
                    if (undoing)
                    {
                        load();
                        run();
                        CHECK(is("done"));
                    }
                    fault_mode = CRASH;
                    fault_count = 0;
                    load();
                    if (undoing)
                        cleaner_undo(), wait_end();
                    else
                        run();
                    _exit(is(undoing ? "undone" : "done") ? 0 : 1);
                }
                int status;
                CHECK(waitpid(child, &status, 0) == child && WIFEXITED(status) && (WEXITSTATUS(status) == CRASHED || !WEXITSTATUS(status)));
                if (!WEXITSTATUS(status))
                    break;
                crashes++;
                game = 0;
                load();
                int in = strstr((state(), reply), "\"inPlace\":true") != NULL;
                if (in && undoing && !complete(OURS))
                {
                    /* Partly out: once more, and it is as before. */
                    CHECK(!cleaner_undo());
                    wait_end();
                    CHECK(is("undone"));
                    in = 0;
                }
                CHECK(in ? complete(OURS) : !strcmp(listed(after, BACKPORTS), before));
                sandbox(1);
                CHECK(access(DATA_DIR "/cleaner/new", F_OK) && access(DATA_DIR "/cleaner/old", F_OK) && !strcmp(listed(app_after, APP0), app));
                /* And it can be done again to the end. */
                if (!in)
                {
                    run();
                    CHECK(is("done") && complete(OURS));
                }
                CHECK(!cleaner_undo());
                wait_end();
                CHECK(is("undone") && !strcmp(listed(after, BACKPORTS), before));
            }
            printf("%s%s: %d places\n", phase, others ? ", with files there" : "", crashes);
            CHECK(crashes > (undoing ? 3 : 15));
        }

    /* A drive that takes nothing more from some step on, or fails once. */
    for (int mode = FAILS_FROM; mode <= FAILS_ONCE; mode++)
    {
        phase = mode == FAILS_FROM ? "drive fails" : "one step fails";
        int failures = 0;
        for (fault_at = 1;; fault_at++)
        {
            new_console(1);
            mkdir(ROOT "/data/homebrew", 0777);
            mkdir(BACKPORTS, 0777);
            other_files();
            listed(before, BACKPORTS);
            load();
            fault_count = 0;
            fault_mode = mode;
            run();
            fault_mode = NO_FAULT;
            int count = fault_count;
            if (!is("done"))
            {
                CHECK(is("failed"));
                failures++;
                game = 0;
                load(); /* the next start of the payload ends what could not be ended */
                CHECK(strstr((state(), reply), "\"inPlace\":false") && !strcmp(listed(after, BACKPORTS), before));
            }
            else
                CHECK(complete(OURS));
            if (count < fault_at)
                break;
        }
        CHECK(failures > 10);
    }
    cleaner_end();
    puts("clean files: ok");
    return 0;
}
#endif
