/* SPDX-License-Identifier: GPL-3.0-only */
ENTRY(live_frame)
SECTIONS {
 . = 0;
 .blob : { *(.text*) *(.rodata*) *(.data*) *(.bss*) }
 /DISCARD/ : { *(.eh_frame*) *(.comment*) *(.note*) }
}
