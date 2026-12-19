/* SPDX-License-Identifier: GPL-2.0-only */
.section .rodata.hosted_gralloc,"a",%progbits
.balign 16
.global hk_gralloc
hk_gralloc:
.incbin HOSTED_GRALLOC
.Lend:
.balign 8
.global hk_gralloc_size
hk_gralloc_size:
.quad .Lend - hk_gralloc
.section .note.GNU-stack,"",%progbits
