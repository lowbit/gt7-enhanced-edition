/* SPDX-License-Identifier: GPL-3.0-only
 *
 * Where the payload begins, before the start code of the SDK. That one ends
 * without a word on firmware that is not in its table. Here the player is told,
 * and nothing of the console has been read or written by then but the version
 * number itself.
 *
 * No library is bound yet and .bss is not cleared: only what the loader hands
 * over can be called. tests/run_start.c holds the list below against the SDK's
 * table, for every number there can be.
 */
#include <stddef.h>
#include <stdint.h>
#include <ps5/kernel.h>
#include <ps5/payload.h>

/* The SDK's own start code (crt/_start.S, crt/syscall.c) */
int _start(payload_args_t *arguments);
int __crt_syscall_init(payload_args_t *arguments);

extern const char payload_version[]; /* main.c */

static const uint16_t known[] = {
    0x0100, 0x0101, 0x0102, 0x0105, 0x0110, 0x0111, 0x0112, 0x0113, 0x0114, 0x0200, 0x0220, 0x0225, 0x0226, 0x0230, 0x0250, 0x0270,
    0x0300, 0x0310, 0x0320, 0x0321, 0x0400, 0x0402, 0x0403, 0x0450, 0x0451, 0x0500, 0x0502, 0x0510, 0x0550, 0x0600, 0x0602, 0x0650,
    0x0700, 0x0701, 0x0720, 0x0740, 0x0760, 0x0761, 0x0800, 0x0820, 0x0840, 0x0860, 0x0900, 0x0905, 0x0920, 0x0940, 0x0960,
    0x1000, 0x1001, 0x1020, 0x1040, 0x1060, 0x1100, 0x1120, 0x1140, 0x1160, 0x1200, 0x1202, 0x1220, 0x1240, 0x1260, 0x1270,
    0x1300, 0x1320, 0x1340, 0x1342, 0x1360, 0x1400, 0x1410, 0x1420, 0x1422, 0x1423, 0x1440, 0x1442};

typedef struct
{
    char unused[45], message[3075];
} Notification;

static char *add(char *at, const char *text)
{
    while (*text)
        *at++ = *text++;
    return at;
}
static void refuse(const payload_args_t *arguments, unsigned firmware)
{
    static Notification request;
    int (*send)(int, Notification *, size_t, int) = NULL;
    void (*leave)(int) = NULL;
    void *hosted = NULL;
    /* libkernel is number 1 in a process of its own, 0x2001 in one of the browser. */
    if (arguments->sys_dynlib_dlsym(1, "sceKernelSendNotificationRequest", &send))
        (void)arguments->sys_dynlib_dlsym(0x2001, "sceKernelSendNotificationRequest", &send);
    if (send)
    {
        for (size_t i = 0; i < sizeof(request); i++)
            ((char *)&request)[i] = 0;
        char *at = add(add(add(request.message, "GT7 EE "), payload_version), " does not know firmware ");
        if (firmware >= 0x1000)
            *at++ = (char)('0' + (firmware >> 12));
        *at++ = (char)('0' + (firmware >> 8 & 15));
        *at++ = '.';
        *at++ = (char)('0' + (firmware >> 4 & 15));
        *at++ = (char)('0' + (firmware & 15));
        add(at, ". It ended and changed nothing.");
        send(0, &request, sizeof(request), 0);
    }
    if (arguments->payloadout)
        *arguments->payloadout = -1;
    /* As the SDK does it: a process that was only borrowed goes on. */
    if (!arguments->sys_dynlib_dlsym(0x2001, "sceKernelDlsym", &hosted) && hosted)
        return;
    if (!arguments->sys_dynlib_dlsym(2, "exit", &leave) && leave)
        leave(1);
}

__attribute__((force_align_arg_pointer)) int payload_start(payload_args_t *arguments)
{
    /* Without the way into the kernel the SDK's code ends by itself. */
    if (!__crt_syscall_init(arguments))
    {
        unsigned firmware = kernel_get_fw_version() >> 16;
        size_t i = 0;
        while (i < sizeof(known) / sizeof(known[0]) && known[i] != firmware)
            i++;
        if (i == sizeof(known) / sizeof(known[0]))
        {
            refuse(arguments, firmware);
            return 0;
        }
    }
    return _start(arguments);
}
