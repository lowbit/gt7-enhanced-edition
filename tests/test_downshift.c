/* SPDX-License-Identifier: GPL-3.0-only
 * Runs the built bytes of Downshift at any speed on made-up cars: only the
 * player's car shifts, one that the game drives keeps the game's rule. No game
 * files; x86-64 with AVX. */
#include "config.h"
#include <assert.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>

enum
{
    SITE = 0x276ac38,
    SHIFT_DOWN = 0x276aced,
    SIXTY = 0x4af61f4,
    CLOCK = 0x60c7f20,
    MADE_UP = 0x2700000, /* the part of the game from here on */
    SIZE = 0x3a00000,
    CAR = 0x1200,
    REFUSED = 1,
    SHIFTED = 2
};
static unsigned char *memory;
static unsigned char *at(uintptr_t address) { return memory + (address - MADE_UP); }

/* Enters the bytes as the game does: car in r12, may_wait in cl, [rbp - 0x88]
 * and r11 the same, the stack aligned. frame points behind the 0x88 bytes;
 * r11 is left at frame - 0x80. */
int enter(void *code, unsigned char *car, unsigned may_wait, void *frame);
__asm__(".text\n"
        "enter:\n"
        "    push %rbp\n    push %r12\n"
        "    mov %rcx, %rbp\n    mov %rsi, %r12\n    mov %edx, %ecx\n    mov -0x88(%rbp), %r11\n"
        "    call *%rdi\n"
        "    mov %r11, -0x80(%rbp)\n"
        "    pop %r12\n    pop %rbp\n    ret\n");

static float rate;
static float clock_rate(void *clock)
{
    (void)clock;
    __asm__ volatile("mov $-1, %%r11" ::: "r11");
    return rate;
}

int main(void)
{
    static PatchPlan plan;
    Config c = defaults();
    c.mask = FEATURE_BIT(FEATURE_DOWNSHIFT_ANY_SPEED);
    assert(!build_patch_plan(&c, &plan) && plan.count == 1 && plan.operations[0].address == SITE);
    size_t length = plan.operations[0].length;
    memory = mmap(NULL, SIZE, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    assert(memory != MAP_FAILED && SITE + length + 6 <= SHIFT_DOWN);
    memcpy(at(SITE), plan.operations[0].replacement, length);
    /* Where the bytes lead to: mov eax, <which>; ret */
    memcpy(at(SITE + length), (unsigned char[]){0xb8, REFUSED, 0, 0, 0, 0xc3}, 6);
    memcpy(at(SHIFT_DOWN), (unsigned char[]){0xb8, SHIFTED, 0, 0, 0, 0xc3}, 6);
    memcpy(at(SIXTY), &(float){60}, sizeof(float));

    float (*functions[3])(void *) = {NULL, NULL, clock_rate};
    void *clock = functions;
    static const struct { float rate; unsigned char steps; } clocks[] = {{0, 0}, {.5f, 3}, {1, 6}, {2, 12}, {40, 240}};
    unsigned runs = 0;
    for (unsigned flags = 0; flags < 256; flags++)
        for (unsigned may_wait = 0; may_wait < 2; may_wait++)
            for (unsigned k = 0; k < sizeof(clocks) / sizeof(clocks[0]); k++)
            {
                unsigned char car[CAR], want[CAR];
                uint64_t frame[0x88 / 8] = {0x1122334455667788};
                for (unsigned i = 0; i < CAR; i++)
                    car[i] = (unsigned char)rand();
                car[0xd] = (unsigned char)flags;
                memcpy(want, car, CAR);
                /* Without a rate there is no clock at all. */
                memcpy(at(CLOCK), &(void *){clocks[k].steps ? &clock : NULL}, sizeof(void *));
                rate = clocks[k].rate;
                int game_drives = (flags & 0xc0) != 0;
                if (game_drives && may_wait)
                {
                    want[0xbde] = 1;
                    want[0xbdf] = clocks[k].steps;
                }
                int went = enter(at(SITE), car, may_wait, frame + 0x88 / 8);
                if (went != (game_drives ? REFUSED : SHIFTED) || memcmp(car, want, CAR) || frame[1] != frame[0])
                {
                    printf("downshift: wrong for a car with flags %#x, may wait %u, clock rate %g: %s\n", flags, may_wait,
                           (double)rate, went == SHIFTED ? "shifted" : "refused");
                    return 1;
                }
                runs++;
            }
    munmap(memory, SIZE);
    printf("downshift: ok, %u presses\n", runs);
    return 0;
}
