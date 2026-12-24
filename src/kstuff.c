/* SPDX-License-Identifier: GPL-3.0-only
 * kstuff's own calls hide in getppid: the upper half of the number names them.
 * Numbers and registers are those of kstuff's "kekcall"; the way to call it
 * follows sm_kstuff.c of ShadowMountPlus (GPL-3.0).
 */
#include "kstuff.h"

#define KSTUFF_REMOTE_SYSCALL 0x0000000500000027ULL /* in kstuff since August 2023 */
#define KSTUFF_CHECK 0xffffffff00000027ULL

static int call(uint64_t number, uint64_t a, uint64_t b, uint64_t c, uint64_t *result)
{
    register uint64_t r10 __asm__("r10") = 0;
    register uint64_t r8 __asm__("r8") = 0;
    register uint64_t r9 __asm__("r9") = 0;
    unsigned char failed;
    __asm__ volatile("syscall" : "=a"(*result), "=@ccc"(failed), "+r"(r10), "+r"(r8), "+r"(r9), "+D"(a), "+S"(b), "+d"(c) : "a"(number) : "rcx", "r11", "memory");
    return failed ? (int)*result : 0;
}
int kstuff_remote_syscall(pid_t pid, int number, const uint64_t arguments[6], uint64_t *result)
{
    /* Without kstuff both are getppid, which never fails and never says 0. */
    if (call(KSTUFF_CHECK, 0, 0, 0, result) || *result)
        return -1;
    return call(KSTUFF_REMOTE_SYSCALL, (uint32_t)pid, (uint32_t)number, (uint64_t)arguments, result);
}
