/* SPDX-License-Identifier: GPL-3.0-only
 * Runs inside GT7. What it does and where it lives: career_hook.h. Addresses
 * of the game's functions: career_hook.ld. */
#include "career_hook.h"
#define GAME __attribute__((visibility("hidden"))) extern
#define TEXT static const char __attribute__((section(".career_data"), aligned(1)))

/* The payload fills this in. Must stay first. */
__attribute__((section(".career_choices"), used, aligned(8))) const volatile CareerChoices career_choices = {0};
/* file_open puts the mount point before what follows the tenth character. */
TEXT text_path[] = "/savedata/gt7save.bin";
TEXT text_ask[] = "Your online career was found on this PS5.\n"
                  "Import goes on with a copy of it. New career starts from the beginning.\n"
                  "Your online career stays in the online save on this PS5 either way.";
TEXT text_import[] = "Import";
TEXT text_new[] = "New career";
TEXT text_import_failed[] = "Your online career could not be imported.";
TEXT text_load_failed[] = "Your offline save could not be read.";
TEXT text_closing[] = "\nNothing was changed. GT7 will close now. Open GT7 Enhanced Edition for help.";
TEXT text_gone[] = "Your offline save is gone.\n"
                   "Nothing else was changed. Restore a backup in GT7 Enhanced Edition, or go on without it.";
TEXT text_close[] = "Close GT7";
TEXT text_go_on[] = "Go on";
TEXT text_made[] = "The PS5 made room for your backup.\n"
                   "GT7 will close now, then the backup is put in place.";

GAME volatile CareerState state;
typedef struct Record Record; /* one of GT7's save records: a C++ object */
/* Virtual functions of a record, by offset in its vtable. */
#define VERSION(r) ((uint16_t (*)(Record *))(*(void ***)(r))[0x18 / 8])(r) /* the one this GT7 writes */
#define NAME(r) ((const char *(*)(Record *))(*(void ***)(r))[0x28 / 8])(r)
#define KIND(r) ((int (*)(Record *))(*(void ***)(r))[0x30 / 8])(r) /* 0 in the online save, 2 has its own save */
#define TAKE(r, body, size) ((char (*)(Record *, uint64_t *, const void *, uint64_t))(*(void ***)(r))[0x60 / 8])(r, &(uint64_t){0}, body, size)
#define SIZE(r) ((uint64_t (*)(Record *))(*(void ***)(r))[0x78 / 8])(r)
#define RECORDS CAREER_RECORDS
#define GARAGE 16
#define STYLE 51
#define DRIVER 0x5649524556495244 /* "DRIVERIV" */
#define STYLES 0x005649454c595453 /* "STYLEIV" */

GAME Record *game_record(uint32_t index);
GAME Record *offline_filter(uint32_t index); /* driver, liveries and styles only */
GAME int offline_load(void);
GAME int offline_save(void);
GAME int offline_write(void); /* inside offline_save, see make_save */
typedef struct
{
    char lock[0x1ec8];
    struct Node *records; /* std::map by index */
    uint64_t count;
} Online;
typedef struct Node
{
    struct Node *left, *parent, *right;
    char color, nil;
    char pad[6];
    int32_t index;
    const unsigned char *body;
} Node;
_Static_assert(__builtin_offsetof(Node, nil) == 0x19 && __builtin_offsetof(Node, index) == 0x20 && __builtin_offsetof(Node, body) == 0x28, "std::map node");
_Static_assert(__builtin_offsetof(Online, records) == 0x1ec8, "online records");
GAME Online *online_object(void);
GAME int online_read(Online *);
GAME int online_apply(Online *);
GAME void online_forget(Online *); /* empties the list */
/* GT7's copy of the online save file: { u32 size; char name[8]; body } ... */
typedef struct
{
    char other[0x28];
    uint64_t size;
    const unsigned char *data;
    char more[0x50];
    int32_t error; /* of the last read */
} OnlineFile;
_Static_assert(__builtin_offsetof(OnlineFile, error) == 0x88, "online save");
GAME struct
{
    void *vtable;
    OnlineFile *file;
    char lock[8];
} *online_manager;
/* Where GT7 reads and writes the livery and the driver file. */
GAME struct
{
    void *vtable;
    struct
    {
        char other[0x160];
        int32_t error; /* of the last file; GT7's own numbers */
    } *work;
} *own_files;
#define NOT_THERE -9
GAME int mutex_lock(void *);
GAME int mutex_unlock(void *);
GAME void game_wait(int64_t microseconds); /* lets the game's other work run */
GAME void *game_new(uint64_t);
GAME void game_delete(void *);
GAME int file_open(const char *, int, int);
GAME int64_t file_read(int, void *, uint64_t);
GAME int file_close(int);
GAME uint64_t process_time(void);
GAME int initial_user(uint32_t *);
GAME int hide_splash(void);
GAME char dialog_used(void);
GAME int dialog_init(void);
GAME int dialog_open(const void *);
GAME int dialog_update(void);
GAME int dialog_result(void *);
GAME int dialog_end(void);

static uint32_t now(void) { return (uint32_t)(process_time() / 1000); }
static void clear(void *at, uint64_t words)
{
    __asm__ volatile("rep stosq" : "+D"(at), "+c"(words) : "a"(0) : "memory");
}

/* The call at CAREER_SITE_FILTER. */
Record *career_filter(uint32_t index)
{
    return state.all_records ? game_record(index) : offline_filter(index);
}
/* The call at CAREER_SITE_KEEP: GT7 packs a record that changed for the online
 * save, the livery file or the driver file. Only when this start has read what
 * is there: GT7 goes on without it, and then writes empty ones. */
Record *career_keep(uint32_t index)
{
    return state.saving == 1 && state.online == 2 ? offline_filter(index) : 0;
}
/* The jump at CAREER_SITE_SAVE. */
int career_save(void)
{
    if (state.saving == 1)
        return offline_save();
    state.blocked++;
    return -1;
}

static int64_t read_full(int fd, void *to, uint64_t size)
{
    uint64_t have = 0;
    while (have < size)
    {
        int64_t n = file_read(fd, (char *)to + have, size - have);
        if (n < 0)
            return n;
        if (!n)
            break;
        have += (uint64_t)n;
    }
    return (int64_t)have;
}
static uint32_t read_records(int fd)
{
    uint64_t anyway = career_choices.anyway_user == state.user ? career_choices.anyway_records : 0;
    struct
    {
        uint32_t index;
        uint32_t kind; /* 2 = has its own save (DRFILEIV, LIVERYIV) */
        int32_t packed; /* 1, 0 = the game could not pack it, -1 = kept in its own save */
        uint32_t size;
        char other[0x28];
    } head;
    uint64_t seen = 0;
    int64_t n;
    while ((n = read_full(fd, &head, sizeof(head))) == sizeof(head))
    {
        uint32_t index = head.index;
        if (index >= RECORDS || head.size >= 0x1000000)
            return CAREER_READ_ERROR(CAREER_READ_FORMAT, 0);
        if (head.packed != -1)
        {
            Record *record = game_record(index);
            int taken = 1;
            char *body = game_new(head.size + 0x10);
            n = read_full(fd, body, head.size);
            if (n == head.size && head.size && record && KIND(record) != 2 && SIZE(record))
                taken = TAKE(record, body, head.size) || !head.packed;
            game_delete(body);
            if (n != head.size)
                return CAREER_READ_ERROR(CAREER_READ_BODY, index);
            if (!taken && !(anyway >> index & 1))
                return CAREER_READ_ERROR(CAREER_READ_REFUSED, index);
            if (index == STYLE)
                state.own_styles = (uint16_t)(head.packed & taken);
        }
        seen |= 1ull << index;
    }
    if (n)
        return CAREER_READ_ERROR(CAREER_READ_HEADER, 0);
    /* The game always writes all of them. */
    for (uint32_t i = 0; i < RECORDS; i++)
        if (!((seen | anyway) >> i & 1) && game_record(i))
            return CAREER_READ_ERROR(CAREER_READ_MISSING, i);
    return CAREER_LOADED;
}
/* Called by Offline Mode while the save is mounted (CAREER_SITE_READER). Needs
 * its frame pointer: file_open finds the mount point in the caller's frame, at
 * this function's rbp + 0x70. */
int career_read(void)
{
    int fd = file_open(text_path, 0, 0);
    if (fd < 0)
        return (int)CAREER_READ_ERROR(CAREER_READ_OPEN, 0);
    uint32_t result = read_records(fd);
    file_close(fd);
    return (int)result;
}

/* Offline Mode's own way to save (mount, make it if there is none, commit,
 * unmount), with a writer that writes no file into it. 0 = made. */
__attribute__((naked, used)) static void write_nothing(void)
{
    __asm__("movl $0, 0xec(%rbx)\n xorl %eax, %eax\n ret"); /* the result in the frame of offline_write */
}
__attribute__((naked, noinline)) static int make_save(void)
{
    __asm__("pushq %rbx\n pushq %r12\n pushq %r13\n movl $1, %r13d\n leaq write_nothing(%rip), %rdi\n jmp offline_write");
}
/* A save that is busy or cannot be mounted right now gets a few more tries. */
static uint32_t load_save(void)
{
    for (int tries = 0;; tries++)
    {
        uint32_t load = (uint32_t)offline_load();
        if (load == CAREER_LOADED || load == CAREER_NOT_FOUND || load >> 24 == 0xe7 || tries == 5)
            return load;
        game_wait(1000000);
    }
}

/* Shows a message (text, then more if there is any) with OK, or with two buttons. Returns the
 * button (1 or 2), 0 when closed without one, -1 when it could not be shown. */
static int ask(const char *text, const char *more, const char *first, const char *second)
{
    char whole[320];
    char *to = whole;
    while ((*to = *text++))
        to++;
    while (more && (*to = *more++))
        to++;
    for (int tries = 0; tries < 20; tries++)
    {
        int error = 1;
        if (!dialog_used() && !(error = dialog_init()))
        {
            struct
            {
                uint64_t message[6], buttons[6], param[17], result[6];
            } dialog;
            uint64_t *message = dialog.message, *buttons = dialog.buttons, *param = dialog.param, *result = dialog.result;
            clear(&dialog, sizeof(dialog) / 8);
            buttons[0] = (uint64_t)first;
            buttons[1] = (uint64_t)second;
            message[0] = first ? 9 : 0;
            message[1] = (uint64_t)whole;
            message[2] = first ? (uint64_t)buttons : 0;
            param[0] = 0x30;
            ((uint32_t *)param)[0x2c / 4] = (uint32_t)(uintptr_t)param + 0xc0d1a109u;
            param[0x30 / 8] = 0x88;
            param[0x38 / 8] = 1;
            param[0x40 / 8] = (uint64_t)message;
            hide_splash();
            error = dialog_open(param);
            while (!error)
            {
                int status = dialog_update();
                if (status == 3)
                {
                    dialog_result(result);
                    dialog_end();
                    return ((int *)result)[1] ? 0 : ((int *)result)[2];
                }
                if (status <= 0)
                    error = status - 1;
                game_wait(16667);
            }
            dialog_end();
        }
        state.dialog = (uint32_t)error;
        game_wait(500000);
    }
    return -1;
}
/* Asks until a button is pressed: 1, 2 or -1, see above. */
__attribute__((noinline)) static int choose(const char *text, const char *first, const char *second)
{
    int button;
    state.step = CAREER_STEP_ASKING;
    while (!(button = ask(text, 0, first, second)))
        game_wait(300000);
    return button;
}
/* Nothing is saved from here on. The payload closes the game; until then, or
 * when it is not running, the message stays. */
__attribute__((noreturn)) static void stop(const char *text, const char *more)
{
    for (;;)
    {
        state.step = CAREER_STEP_FAILED;
        ask(text, more, 0, 0);
        state.step = CAREER_STEP_CLOSE;
        game_wait(20000000);
    }
}

/* GT7's list of online records, all of them or the four of Offline Mode: 2 when
 * it was read. Once only: GT7 itself tries a busy file again, and for the rest
 * it has shown its error message and waited for it. */
static uint32_t read_online(Online *online, uint32_t all)
{
    state.all_records = all;
    int read = online_read(online);
    state.all_records = 0;
    return read != 2 && !online_manager->file->error && own_files->work->error == NOT_THERE ? CAREER_ONLINE_NO_FILES : (uint32_t)read;
}
/* What GT7's own reader does not say about the online save, as a number for
 * CareerState.import, or 0.
 * TOO_NEW: it has no room for a record, and skips it without an error.
 * BROKEN: the save broke off, by the rule of gt7_broken_off (career.c): the last
 * record ends in 128 zeros or more, or the last one in front of driver and
 * styles, which offline play has put behind it. The game takes such a record. */
static uint32_t look(void)
{
    uint32_t large = 0, broken = 0;
    mutex_lock(online_manager->lock);
    const unsigned char *at = online_manager->file->data, *end = at + online_manager->file->size;
    while (end - at >= 12)
    {
        uint32_t size = *(const uint32_t *)at;
        uint64_t name = *(const uint64_t *)(at + 4), rest = name;
        unsigned char c;
        if (!size)
            break;
        for (uint32_t i = 0; i < RECORDS; i++)
        {
            Record *record = game_record(i);
            if (!record)
                continue;
            /* The one name with more than 8 letters is in no online save, and fits none. */
            const char *letter = NAME(record);
            uint64_t known = 0;
            for (uint32_t bits = 0; *letter; bits += 8)
                known |= (uint64_t)*letter++ << (bits & 63);
            if (known == name && size > SIZE(record))
                large = CAREER_IMPORT_TOO_NEW + i;
        }
        while (c = (unsigned char)rest, (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_')
            rest >>= 8;
        if (!name || rest || size >= 0x1000000 || size > end - at - 12)
            break;
        at += size + 12;
        int left = 16; /* times eight zeros */
        while (size >= 128 && left && !((const uint64_t *)at)[-left])
            left--;
        if (!left)
            broken = CAREER_IMPORT_BROKEN;
        else if (name != DRIVER && name != STYLES)
            broken = 0;
    }
    mutex_unlock(online_manager->lock);
    return large ? large : broken;
}
/* GT7's list from this node on: a bit for each record that was read from the
 * online save. A garage (version 4) without a car is none: offline play once
 * emptied such saves.
 * newer: TOO_NEW with a record that a newer GT7 wrote. This GT7 does not look
 * at the version: it reads such a record wrong and can crash.
 * The styles are taken out when the offline save had its own. */
static uint64_t held(Node *node, uint32_t *newer)
{
    if (node->nil)
        return 0;
    uint64_t found = held(node->left, newer) | held(node->right, newer);
    uint32_t i = (uint32_t)node->index;
    uint16_t version = __builtin_bswap16(*(const uint16_t *)(node->body + 4));
    Record *record = game_record(i);
    if (version > VERSION(record))
        *newer = CAREER_IMPORT_TOO_NEW + i;
    if (i == STYLE)
        node->index += state.own_styles; /* 52 is no record: GT7 passes over it */
    return i == GARAGE && version == 4 && !*(const uint16_t *)(node->body + 0x60) ? found : found | 1ull << i;
}
/* Driver and liveries come from the online save at every start, the styles when
 * the offline save had none. The list holds copies, a large livery file among them, so it is emptied then. */
static void online_extras(Online *online)
{
    uint32_t newer = 0;
    state.online = read_online(online, 0);
    if (state.online == 2)
    {
        held(online->records->parent, &newer);
        state.online = newer ? CAREER_ONLINE_NEWER : (uint32_t)online_apply(online);
    }
    online_forget(online);
}
/* Is this user's bit set in one of the lists of CareerChoices? */
__attribute__((noinline)) static int listed(uint32_t list)
{
    for (int i = 0; i < CAREER_USERS; i++)
        if (career_choices.users[i] == state.user && list >> i & 1)
            return 1;
    return 0;
}
/* load is "not there" or "gt7save.bin is not in it". This player had an offline
 * save, or a backup waits for one. Comes back with what to go on with: "not
 * there" too, for a start without it. */
static uint32_t save_gone(uint32_t load)
{
    if (listed(career_choices.restore_users))
    {
        uint32_t error = load == CAREER_NOT_FOUND ? (uint32_t)make_save() : 0;
        if (!error)
        {
            error = load_save();
            if (error == CAREER_READ_ERROR(CAREER_READ_OPEN, 0)) /* it is there, and empty */
            {
                state.answer = CAREER_ANSWER_MADE;
                stop(text_made, 0);
            }
            if (error == CAREER_LOADED || error >> 24 == 0xe7)
                return error; /* there was one after all */
        }
        state.dialog = error;
    }
    else if (load == CAREER_NOT_FOUND && listed(career_choices.had_users) && !state.answer)
    {
        int button = choose(text_gone, text_close, text_go_on);
        state.answer = button == 2 ? CAREER_ANSWER_GO_ON : CAREER_ANSWER_CLOSE;
        if (button != 2)
        {
            state.step = CAREER_STEP_CLOSE;
            game_wait(20000000);
            stop(text_gone, 0);
        }
    }
    return load;
}

/* The jump at CAREER_SITE_LOAD, in place of "load the save, then the online extras". */
int career_load(void)
{
    uint32_t load, user = 0;
    state.saving = 0;
    state.step = CAREER_STEP_LOADING;
    initial_user(&user);
    state.user = user;
    load = state.load = load_save();
    state.loaded_ms = now();
    Online *online = online_object();
    if (load == CAREER_NOT_FOUND || load == CAREER_READ_ERROR(CAREER_READ_OPEN, 0))
        load = state.load = save_gone(load);
    if (load != CAREER_LOADED)
    {
        if (load != CAREER_NOT_FOUND)
            stop(text_load_failed, text_closing);
        uint32_t result = 0, career = 0;
        uint64_t count = 0, records = 0;
        state.step = CAREER_STEP_ONLINE;
        state.online = read_online(online, 1);
        state.online_ms = now();
        if (state.online == 2)
        {
            count = online->count;
            result = look();
            career = result & CAREER_IMPORT_TOO_NEW; /* that could be the cars */
            records = held(online->records->parent, &result);
            career |= records >> GARAGE & 1;
        }
        if (listed(career_choices.import_users))
            state.answer = CAREER_ANSWER_IMPORT;
        if (career && (!state.answer || state.answer == CAREER_ANSWER_GO_ON) && !listed(career_choices.new_users))
        {
            state.import = result;
            if (!result)
            {
                int button = choose(text_ask, text_import, text_new);
                state.answer = button < 0 ? CAREER_ANSWER_NOT_SHOWN : (uint32_t)button;
                state.answered_ms = now();
            }
        }
        if (state.answer == CAREER_ANSWER_IMPORT)
        {
            uint64_t missing = CAREER_NEEDED & ~records;
            state.step = CAREER_STEP_IMPORTING;
            if (!result && missing)
                result = CAREER_IMPORT_MISSING + (uint32_t)__builtin_ctzll(missing);
            else if (!result)
            {
                result = (uint32_t)online_apply(online);
                /* GT7 also says so for a list that was emptied in the meantime. */
                if (result == CAREER_IMPORTED && online->count != count)
                    result = CAREER_IMPORT_CHANGED;
            }
            state.import = result;
            if (result != CAREER_IMPORTED)
                stop(text_import_failed, text_closing);
        }
    }
    if (load == CAREER_LOADED || state.online == 2)
        online_extras(online);
    state.done_ms = now();
    state.saving = 1;
    state.step = CAREER_STEP_DONE;
    return (int)load;
}
