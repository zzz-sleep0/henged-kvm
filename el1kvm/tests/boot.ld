/* SPDX-License-Identifier: GPL-2.0 */
ENTRY(_start)
SECTIONS {
    . = 0x40080000;
    .text : { *(.text.entry) *(.text .text.*) }
    .rodata : { *(.rodata .rodata.*) }
    .data : { *(.data .data.*) }
    .bss : { *(.bss .bss.*) }
    __image_size = . - _start;
    /DISCARD/ : { *(.comment) *(.note*) *(.eh_frame*) }
}
