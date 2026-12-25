/* SPDX-License-Identifier: GPL-3.0-only
 *
 * Runs the start code of a finished payload on this machine: ours
 * (src/start.c) and the SDK's to main and, after main has returned, to the end
 * of the process, as on every firmware the SDK knows. On any other number there
 * is one message and nothing else. Same CPU, same calling convention; made up are the kernel (the pipe
 * the SDK reads and writes it with, one process, its loaded libraries), the
 * libraries and what elfldr hands over. Nothing is bound before the SDK does it
 * itself, so a call that comes too early goes to address 0, as on the console.
 *
 * run_start <payload.elf>      x86-64 Linux with AVX2, written against the SDK of tools/docker
 */
#define _GNU_SOURCE
#include <elf.h>
#include <errno.h>
#include <signal.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <ucontext.h>
#include <unistd.h>

#define IMAGE 0x200000000UL             /* where the console puts it */
#define KERNEL 0xffff800000000000UL     /* kernel address = this + the address here */
#define UNBOUND 0x7e0000000UL           /* functions nobody may call yet, 16 bytes apart */
#define KERNEL_PLACE 0x300000000UL       /* here; the SDK looks at the upper half of a kernel address */
#define IOMMU 0xfdd80000UL              /* by this number the SDK finds the driver */
#define PID 77
#define COUNT(a) (sizeof(a) / sizeof((a)[0]))

/* Of the kernels the SDK knows: the list of processes, from the kernel's data,
 * and the page tables in the memory map of a process. */
static const struct
{
    unsigned first, last; /* 0x1300 is 13.00 */
    uint32_t allproc, pmap;
    unsigned char minor[8]; /* the ones there are, the first is the one of `first` */
} kernels[] = {
    {0x0100, 0x0102, 0x26D1BF8, 0x2c0, {0x00, 0x01, 0x02}},
    {0x0105, 0x0114, 0x26D1C18, 0x2e0, {0x05, 0x10, 0x11, 0x12, 0x13, 0x14}},
    {0x0200, 0x0270, 0x2701C28, 0x2e0, {0x00, 0x20, 0x25, 0x26, 0x30, 0x50, 0x70}},
    {0x0300, 0x0321, 0x276DC58, 0x2e0, {0x00, 0x10, 0x20, 0x21}},
    {0x0400, 0x0451, 0x27EDCB8, 0x2e0, {0x00, 0x02, 0x03, 0x50, 0x51}},
    {0x0500, 0x0550, 0x291DD00, 0x2e0, {0x00, 0x02, 0x10, 0x50}},
    {0x0600, 0x0650, 0x2869D20, 0x2e8, {0x00, 0x02, 0x50}},
    {0x0700, 0x0761, 0x2859D50, 0x2e8, {0x00, 0x01, 0x20, 0x40, 0x60, 0x61}},
    {0x0800, 0x0860, 0x2875D50, 0x2e8, {0x00, 0x20, 0x40, 0x60}},
    {0x0900, 0x0960, 0x2755D50, 0x2e8, {0x00, 0x05, 0x20, 0x40, 0x60}},
    {0x1000, 0x1060, 0x2765D70, 0x2e8, {0x00, 0x01, 0x20, 0x40, 0x60}},
    {0x1100, 0x1160, 0x2875D70, 0x2e8, {0x00, 0x20, 0x40, 0x60}},
    {0x1200, 0x1270, 0x2885E00, 0x2e8, {0x00, 0x02, 0x20, 0x40, 0x60, 0x70}},
    {0x1300, 0x1320, 0x28C5E00, 0x2e8, {0x00, 0x20}},
    {0x1340, 0x1360, 0x28C9E80, 0x2e8, {0x40, 0x42, 0x60}},
    {0x1400, 0x1442, 0x28D9EA0, 0x2e8, {0x00, 0x10, 0x20, 0x22, 0x23, 0x40, 0x42}},
};
static unsigned firmware; /* the one that is made up now */
static int kernel_of(unsigned number)
{
    for (unsigned i = 0; i < COUNT(kernels); i++)
        if (number >= kernels[i].first && number <= kernels[i].last)
            for (unsigned j = 0; j < COUNT(kernels[i].minor) && (!j || kernels[i].minor[j]); j++)
                if (kernels[i].minor[j] == (number & 0xff))
                    return (int)i;
    return -1;
}
static int refusal; /* this firmware is not known: 1 with our start code, 2 with the SDK's alone */
static unsigned messages, kernel_calls;

static uint8_t *file;
static const Elf64_Sym *symbols;
static const char *strings;
static size_t symbol_count;

static const char *name_of(uint64_t address)
{
    static char text[2][96];
    static int turn;
    const Elf64_Sym *best = NULL;
    char *out = text[turn ^= 1];
    if (address >= UNBOUND && address < UNBOUND + 0x100000)
        return "a function of the console";
    for (size_t i = 0; i < symbol_count; i++)
        if (symbols[i].st_shndx && symbols[i].st_shndx < SHN_ABS && IMAGE + symbols[i].st_value <= address &&
            (!best || symbols[i].st_value >= best->st_value))
            best = &symbols[i];
    snprintf(out, sizeof(text[0]), "%s", best && address < IMAGE + 0x1000000 ? strings + best->st_name : "?");
    return out;
}
__attribute__((noreturn, format(printf, 1, 2))) static void fail(const char *format, ...)
{
    va_list a;
    va_start(a, format);
    fputs("run_start: ", stderr);
    vfprintf(stderr, format, a);
    fputc('\n', stderr);
    va_end(a);
    _exit(1);
}
static uint64_t symbol(const char *name)
{
    for (size_t i = 0; i < symbol_count; i++)
        if (symbols[i].st_shndx && !strcmp(strings + symbols[i].st_name, name))
            return IMAGE + symbols[i].st_value;
    fail("the payload has no %s", name);
}

/* The kernel */

typedef struct
{
    uint32_t count, in, out, size;
    uint64_t buffer;
} Pipe;
/* As the SDK has them (crt/kernel.h) */
typedef struct
{
    uint64_t next, path, unknown0[2];
    uint32_t references;
    uint64_t handle, mapbase, mapsize, textsize, database, datasize, unknown1[2], entry, unknown2, vaddrbase;
    uint32_t tlsindex;
    uint64_t tls[5], pltgot, unknown3[6], init, fini, eh_frame[4];
    int status, flags;
    uint64_t unknown4[5], dynsec, unknown5[6];
} Module;
typedef struct
{
    uint64_t list[2], sysvec;
    uint32_t references;
    uint64_t size, symtab, symtab_size, strtab, strtab_size, rest[40];
} Section;

static uint8_t *kernel; /* everything the payload may reach */
static size_t kernel_size = 64 << 20, kernel_used = 48 << 20;
static uint64_t written_to; /* where the first socket points the second */
static Pipe *pipe_state;
static uint64_t *modules; /* the process's list */

static void *kernel_new(size_t size)
{
    void *p = kernel + kernel_used;
    kernel_used += (size + 63) & ~63UL;
    if (kernel_used > kernel_size)
        fail("the made-up kernel is full");
    return p;
}
static uint64_t kernel_address(const void *p) { return KERNEL + (uint64_t)p; }
static void *kernel_memory(uint64_t address, uint64_t size)
{
    uint8_t *p = (uint8_t *)(address - KERNEL);
    if (p < kernel || p + size > kernel + kernel_size)
        fail("a read or write of %#lx in the kernel", address);
    return p;
}

static int ended;

long system_call(long a, long b, long c, long d, long e, long f, long number);
long system_call(long a, long b, long c, long d, long e, long f, long number)
{
    (void)f;
    kernel_calls += number == 3 || number == 4 || number == 105;
    switch (number)
    {
    case 3: /* read */
        if (a != 10)
            break;
        if ((uint64_t)c > pipe_state->count)
            fail("a read of an empty pipe");
        memcpy((void *)b, kernel_memory(pipe_state->buffer + pipe_state->out, (uint64_t)c), (size_t)c);
        pipe_state->out += (uint32_t)c;
        pipe_state->count -= (uint32_t)c;
        return c;
    case 4: /* write */
        if (a != 11)
            break;
        memcpy(kernel_memory(pipe_state->buffer + pipe_state->in, (uint64_t)c), (void *)b, (size_t)c);
        return c;
    case 20:
        return PID;
    case 73:
        return munmap((void *)a, (size_t)b);
    case 105: /* setsockopt: the first socket holds the address, the second writes there */
        if (e != 20)
            break;
        if (a == 12)
            written_to = *(uint64_t *)d;
        else
            memcpy(kernel_memory(written_to, 20), (void *)d, 20);
        return 0;
    case 188: /* stat */
        return strncmp((char *)a, "/system/common/lib/", 19) ? -1 : 0;
    case 326: /* getcwd */
    case 602: /* randomized_path */
        return -1;
    case 477: /* mmap */
        return (long)mmap(NULL, (size_t)b, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    case 601: /* a line for the kernel log */
        fprintf(stderr, "run_start: the SDK says: %s", (char *)b);
        return 0;
    case 616: /* the name of the process */
        snprintf((char *)b, 32, "payload.elf");
        return 0;
    case 649: /* what libSceLibcInternal was built for */
    {
        static uint32_t parameters[6] = {24, 0, 0, 0, 0, 0};
        parameters[5] = firmware << 16 | 0x40;
        *(uint32_t **)c = parameters;
        return 0;
    }
    }
    fail("system call %ld(%#lx, %#lx, %#lx) is not made up", number, a, b, c);
}
/* The SDK takes the instruction 10 bytes into getpid. */
void console_getpid(void);
__asm__("console_getpid: .fill 10, 1, 0xcc\n"
        "  sub $8, %rsp\n"
        "  push %rax\n"
        "  mov %r10, %rcx\n"
        "  call system_call\n"
        "  add $16, %rsp\n"
        "  ret\n");

/* The libraries */

static int console_errno, threaded, argument_count = 1;
static char *arguments[] = {"payload.elf", NULL}, *environment[] = {NULL}, **environment_start = environment;
static const char *program = "payload.elf";
static int *console_error(void) { return &console_errno; }
static int get_argc(void) { return argument_count; }
static char **get_argv(void) { return arguments; }
static char *str_error(int number, char *out)
{
    (void)out;
    return strerror(number);
}
static int load_module_internal(unsigned id) { return id >> 31 ? 0 : -1; }
static int unload_module(int handle, unsigned long size, const void *p, unsigned flags, const void *q, void *result)
{
    (void)size, (void)p, (void)flags, (void)q, (void)result;
    return handle > 0x2001 ? 0 : -1;
}
static int load_module(const char *path, unsigned long size, const void *p, unsigned flags, void *q, int *result);
static int console_dlsym(int handle, const char *name, void *out);
static void console_exit(int code)
{
    if (refusal == 1 && messages == 1 && !kernel_calls && code == 1)
        _exit(0);
    if (!ended)
        fail("the payload ends before main, with %d", code);
    _exit(code);
}

typedef struct
{
    const char *name;
    void *address;
} Export;
static const Export libkernel[] = {
    {"getpid", (void *)console_getpid},      {"__error", (void *)console_error},
    {"getargc", (void *)get_argc},           {"getargv", (void *)get_argv},
    {"environ", &environment_start},         {"__progname", &program},
    {"sceKernelDlsym", (void *)console_dlsym},
    {"sceKernelLoadStartModule", (void *)load_module}, {"sceKernelStopUnloadModule", (void *)unload_module},
};
static const Export libc[] = {
    {"__isthreaded", &threaded},     {"calloc", (void *)calloc},       {"malloc", (void *)malloc},   {"free", (void *)free},
    {"strcpy", (void *)strcpy},      {"strcat", (void *)strcat},       {"strcmp", (void *)strcmp},   {"strncmp", (void *)strncmp},
    {"strlen", (void *)strlen},      {"sprintf", (void *)sprintf},     {"snprintf", (void *)snprintf}, {"vsnprintf", (void *)vsnprintf},
    {"memcpy", (void *)memcpy},      {"getenv", (void *)getenv},       {"strerror", (void *)strerror}, {"_Strerror", (void *)str_error},
    {"exit", (void *)console_exit},
};
static const Export sysmodule[] = {{"sceSysmoduleLoadModuleInternal", (void *)load_module_internal}};

/* The other functions the payload imports; the last library loaded has them all. */
static Export others[512];
static size_t other_count;

/* The names in a library are hashed, with the SDK's own function. */
static void add_module(const char *path, uint64_t handle, const Export *exports, size_t count)
{
    char *(*nid_encode)(const char *, char *) = (void *)symbol("nid_encode");
    Module *m = kernel_new(sizeof(*m));
    Section *s = kernel_new(sizeof(*s));
    Elf64_Sym *table = kernel_new((count + 1) * sizeof(*table));
    char *names = kernel_new(16 * (count + 1)), *where = kernel_new(1024);
    snprintf(where, 1024, "%s", path);
    m->path = kernel_address(where);
    m->handle = handle;
    m->mapbase = 0x1000;
    m->mapsize = 1;
    m->dynsec = kernel_address(s);
    s->symtab = kernel_address(table);
    s->symtab_size = (count + 1) * sizeof(*table);
    s->strtab = kernel_address(names);
    s->strtab_size = 16 * (count + 1);
    for (size_t i = 0; i < count; i++)
    {
        nid_encode(exports[i].name, names + 16 * (i + 1));
        table[i + 1].st_name = (Elf64_Word)(16 * (i + 1));
        table[i + 1].st_value = (uint64_t)exports[i].address - m->mapbase;
        table[i + 1].st_size = 1;
    }
    m->next = *modules;
    *modules = kernel_address(m);
}
static int load_module(const char *path, unsigned long size, const void *p, unsigned flags, void *q, int *result)
{
    (void)size, (void)p, (void)flags, (void)q, (void)result;
    static int handle = 0x3000;
    add_module(path, (uint64_t)++handle, others, other_count);
    return handle;
}

/* The payload */

static const Elf64_Rela *relocations;
static size_t relocation_count;
static const Elf64_Sym *imports;
static const char *import_names;

static void load(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f || fseek(f, 0, SEEK_END))
        fail("%s: %s", path, strerror(errno));
    size_t size = (size_t)ftell(f);
    rewind(f);
    file = malloc(size);
    if (!file || fread(file, 1, size, f) != size)
        fail("%s cannot be read", path);
    fclose(f);
    const Elf64_Ehdr *e = (void *)file;
    const Elf64_Phdr *p = (void *)(file + e->e_phoff);
    const Elf64_Shdr *s = (void *)(file + e->e_shoff);
    if (memcmp(e->e_ident, ELFMAG, SELFMAG) || e->e_type != ET_DYN)
        fail("%s is not a payload", path);
    uint8_t *image = mmap((void *)IMAGE, 16 << 20, PROT_READ | PROT_WRITE | PROT_EXEC,
                          MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
    if (image != (void *)IMAGE)
        fail("no memory at %#lx", IMAGE);
    for (int i = 0; i < e->e_phnum; i++)
        if (p[i].p_type == PT_LOAD)
            memcpy(image + p[i].p_vaddr, file + p[i].p_offset, p[i].p_filesz);
    for (int i = 0; i < e->e_shnum; i++)
    {
        if (s[i].sh_type == SHT_SYMTAB)
        {
            symbols = (void *)(file + s[i].sh_offset);
            symbol_count = s[i].sh_size / sizeof(*symbols);
            strings = (char *)file + s[s[i].sh_link].sh_offset;
        }
        if (s[i].sh_type == SHT_RELA)
        {
            relocations = (void *)(file + s[i].sh_offset);
            relocation_count = s[i].sh_size / sizeof(*relocations);
            imports = (void *)(file + s[s[i].sh_link].sh_offset);
            import_names = (char *)file + s[s[s[i].sh_link].sh_link].sh_offset;
        }
    }
    if (!symbols || !relocations)
        fail("%s has no symbols or no relocations", path);
    /* elfldr sets the payload's own addresses; the console's functions stay 0. */
    for (size_t i = 0; i < relocation_count; i++)
        if (ELF64_R_TYPE(relocations[i].r_info) == R_X86_64_RELATIVE)
            *(uint64_t *)(IMAGE + relocations[i].r_offset) = IMAGE + (uint64_t)relocations[i].r_addend;
}
static const char *import(const Elf64_Rela *r)
{
    return import_names + imports[ELF64_R_SYM(r->r_info)].st_name;
}
static int known(const Export *list, size_t count, const char *name)
{
    for (size_t i = 0; i < count; i++)
        if (!strcmp(list[i].name, name))
            return 1;
    return 0;
}

static int returned;
static int console_main(int count, char **list)
{
    if (((uint64_t)__builtin_frame_address(0) & 15) || count != argument_count || list != arguments)
        fail("main is called with something else than expected");
    for (size_t i = 0; i < relocation_count; i++)
        if (ELF64_R_TYPE(relocations[i].r_info) != R_X86_64_RELATIVE && !*(uint64_t *)(IMAGE + relocations[i].r_offset))
            fail("%s is not bound when main starts", import(&relocations[i]));
    ended = 1;
    return returned;
}

static void crashed(int number, siginfo_t *info, void *context)
{
    if (refusal == 2 && number == SIGILL && !ended) /* how the SDK ends there */
        _exit(messages != 0);
    const greg_t *r = ((ucontext_t *)context)->uc_mcontext.gregs;
    uint64_t rip = (uint64_t)r[REG_RIP], rsp = (uint64_t)r[REG_RSP], rbp = (uint64_t)r[REG_RBP];
    fprintf(stderr, "run_start: %s, rip %#lx, address %p, %s main\n", strsignal(number), rip, info->si_addr, ended ? "after" : "before");
    if (number == SIGILL)
        fprintf(stderr, "  this machine may lack AVX2 or BMI2\n");
    if (rip >= UNBOUND && rip < UNBOUND + 16 * other_count)
        fprintf(stderr, "  %s was called\n", others[(rip - UNBOUND) / 16].name);
    if (rip - IMAGE >= 16 << 20)
        fprintf(stderr, "  called from %#lx %s\n", *(uint64_t *)rsp - IMAGE, name_of(*(uint64_t *)rsp));
    else
        fprintf(stderr, "  in %#lx %s\n", rip - IMAGE, name_of(rip));
    for (int i = 0; i < 12 && rbp - rsp < 0x100000; i++, rbp = *(uint64_t *)rbp)
        fprintf(stderr, "  called from %#lx %s\n", ((uint64_t *)rbp)[1] - IMAGE, name_of(((uint64_t *)rbp)[1]));
    _exit(1);
}

static int send_message(int zero, const char *request, size_t size, int wait)
{
    char number[24];
    snprintf(number, sizeof(number), " firmware %x.%02x. ", firmware >> 8, firmware & 0xff);
    if (zero || wait || size != 45 + 3075 || memcmp(request + 45, "GT7 EE ", 7) || !strstr(request + 45, number))
        fail("not the message it should be: %s", request + 45);
    for (int i = 0; i < 45; i++)
        if (request[i])
            fail("a message with something in front");
    messages++;
    return 0;
}
static uint64_t libkernel_handle;
static int console_dlsym(int handle, const char *name, void *out)
{
    static const Export known_here[] = {{"sceKernelDlsym", (void *)console_dlsym}, {"getpid", (void *)console_getpid},
                                        {"sceKernelSendNotificationRequest", (void *)send_message}};
    if (handle == 2 && !strcmp(name, "exit"))
        return *(void **)out = (void *)console_exit, 0;
    if ((uint64_t)handle == libkernel_handle)
        for (size_t i = 0; i < COUNT(known_here); i++)
            if (!strcmp(name, known_here[i].name))
                return *(void **)out = known_here[i].address, 0;
    return -1;
}

static void run(void)
{
    static uint8_t stack[64 << 10] __attribute__((aligned(16)));
    sigaltstack(&(stack_t){.ss_sp = stack, .ss_size = sizeof(stack)}, NULL);
    struct sigaction action = {.sa_sigaction = crashed, .sa_flags = SA_SIGINFO | SA_ONSTACK};
    sigaction(SIGSEGV, &action, NULL);
    sigaction(SIGBUS, &action, NULL);
    sigaction(SIGILL, &action, NULL);
    sigaction(SIGTRAP, &action, NULL);

    kernel = mmap((void *)KERNEL_PLACE, kernel_size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE | MAP_FIXED_NOREPLACE, -1, 0);
    if (kernel != (void *)KERNEL_PLACE)
        fail("no memory");
    uint8_t *process = kernel_new(0x400);
    pipe_state = kernel_new(sizeof(*pipe_state));
    int own = kernel_of(firmware);
    if (own >= 0)
    {
        uint8_t *map = kernel_new(0x400), *driver = kernel_new(0x100);
        *(uint64_t *)(kernel + kernels[own].allproc) = kernel_address(process);
        *(uint64_t *)(kernel + kernels[own].allproc - 0x100) = kernel_address(driver);
        *(uint64_t *)(driver + 0x48) = IOMMU;
        *(uint64_t *)(process + 0x200) = kernel_address(map);
        *(uint64_t *)(map + kernels[own].pmap + 0x20) = KERNEL + 0x5000;
        *(uint64_t *)(map + kernels[own].pmap + 0x28) = 0x5000;
    }
    modules = kernel_new(0x200);
    *(uint64_t *)(process + 0x40) = kernel_address(kernel_new(0x200)); /* its rights */
    *(uint32_t *)(process + 0xbc) = PID;
    *(uint64_t *)(process + 0x3e8) = kernel_address(modules);

    for (size_t i = 0; i < relocation_count; i++)
    {
        const char *name = import(&relocations[i]);
        if (ELF64_R_TYPE(relocations[i].r_info) == R_X86_64_RELATIVE || known(libkernel, COUNT(libkernel), name) || known(libc, COUNT(libc), name))
            continue;
        if (other_count == COUNT(others))
            fail("too many imports");
        others[other_count] = (Export){name, (void *)(UNBOUND + 16 * other_count)};
        other_count++;
    }
    add_module("/system/common/lib/libSceSysmodule.sprx", 0x10, sysmodule, COUNT(sysmodule));
    add_module("/system/common/lib/libSceLibcInternal.sprx", 2, libc, COUNT(libc));
    add_module("/system/common/lib/libkernel_sys.sprx", libkernel_handle, libkernel, COUNT(libkernel));

    /* main is not run: a jump to ours stands in its place */
    uint8_t *place = (uint8_t *)symbol("main");
    void *target = (void *)console_main;
    memcpy(place, "\xff\x25\0\0\0\0", 6);
    memcpy(place + 6, &target, 8);

    int pipe_files[2] = {10, 11}, sockets[2] = {12, 13}, out = -1;
    struct
    {
        void *dlsym;
        int *pipe, *sockets;
        uint64_t pipe_address, kernel_data;
        int *out;
    } handed = {(void *)console_dlsym, pipe_files, sockets, kernel_address(pipe_state), kernel_address(kernel), &out};
    ((void (*)(void *))(refusal == 2 ? symbol("_start") : IMAGE + ((Elf64_Ehdr *)file)->e_entry))(&handed);
    if (refusal == 1 && messages == 1 && !kernel_calls && out == -1 && libkernel_handle == 0x2001)
        _exit(0);
    /* In a process it was only put into, the SDK goes back to the caller. */
    if (!ended || libkernel_handle != 0x2001)
        fail("the payload came back instead of ending, with %d", out);
    _exit(out);
}

int main(int argc, char **argv)
{
    if (argc != 2)
        fail("run_start <payload.elf>");
    load(argv[1]);
    /* libkernel is number 1 in a process of elfldr, 0x2001 in one of the browser; main ends well or not, or is not
     * reached: with our start code, and with the SDK's alone, which must know the same firmware. */
    unsigned known_ones = 0, others_told = 0;
    for (firmware = 0; firmware < 0x1700; firmware++)
    {
        if ((firmware & 15) > 9 || (firmware >> 4 & 15) > 9 || (firmware >> 8 & 15) > 9)
            continue;
        int is_known = kernel_of(firmware) >= 0;
        *(is_known ? &known_ones : &others_told) += 1;
        for (int i = 0; i < 4; i++)
        {
            int status;
            libkernel_handle = i & 1 ? 0x2001 : 1;
            returned = is_known && i & 2 ? 3 : 0;
            refusal = is_known ? 0 : i & 2 ? 2 : 1;
            pid_t child = fork();
            if (!child)
                run();
            if (child < 0 || waitpid(child, &status, 0) != child || !WIFEXITED(status) || WEXITSTATUS(status) != returned)
                fail(is_known ? "%s on %x.%02x does not get to main and out again (libkernel %#lx, %d)" : "%s on %x.%02x, which is not known, does something else than say so (libkernel %#lx, %d)",
                     argv[1], firmware >> 8, firmware & 0xff, libkernel_handle, refusal);
        }
    }
    printf("%s: to main and out again on %u firmware numbers, a message on %u others\n", argv[1], known_ones, others_told);
    return 0;
}
