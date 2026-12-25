/* SPDX-License-Identifier: GPL-3.0-only
 * Downshift at any speed for GT7 01.710.000, with manual gears.
 *
 * On a new press of the shift down button the game compares the speed with the
 * one at which the lower gear reaches the rev limiter, plus 15 km/h. Up to that
 * speed it jumps to shift_down. This is the code behind that jump, which
 * refuses the press: it now shifts all the same when the player drives. A car
 * that a driver of the game steers keeps the game's rule: it is refused, and
 * with the brake down the press waits 0.1 s for the speed to drop.
 *
 * It fills the place of the game's own code to the byte. r12 is the car's
 * state, cl whether the press may wait. Addresses are those of a game loaded
 * at 0x400000; the distances to them hold wherever it is.
 */
.intel_syntax noprefix
.set site, 0x276ac38
.set shift_down, 0x276aced
.set clock, 0x60c7f20           /* pointer to the object with the clock rate */
.set sixty, 0x4af61f4           /* 60.0f */

.section .patch.0000.0276ac38,"a",@progbits
start:
    test byte ptr [r12 + 0xd], 0xc0         /* driven by the game? */
    jz start + (shift_down - site)
    test cl, cl
    jz refuse
    mov byte ptr [r12 + 0xbde], 1           /* a press waits */
    mov rdi, qword ptr [rip + start + (clock - site)]
    xor eax, eax
    test rdi, rdi
    jz no_clock
    mov rax, qword ptr [rdi]
    call qword ptr [rax + 0x10]
    vmulss xmm0, xmm0, dword ptr [rip + start + (sixty - site)]
    mov eax, 0xcccccccd                     /* steps in 0.1 s: rate * 60 * 2 / 20 */
    vcvttss2si ecx, xmm0
    add ecx, ecx
    imul rax, rcx
    shr rax, 36
no_clock:
    mov r11, qword ptr [rbp - 0x88]         /* the call may have changed it */
    mov byte ptr [r12 + 0xbdf], al          /* for so many steps */
    nop dword ptr [rax]                     /* up to the end of the game's code */
refuse:
