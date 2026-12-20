/* SPDX-License-Identifier: GPL-2.0-only */
.section .rodata.hosted_gralloc,"a",%progbits
.macro asset name, file
.balign 16
.global \name
\name:
.incbin "\file"
1:
.balign 8
.global \name\()_size
\name\()_size:
.quad 1b - \name
.endm
asset hk_gralloc, ".build/android/gralloc"
asset hk_broker, ".build/android/libhosted_broker.so"
asset hk_broker_dex, ".build/android/broker.dex"
.section .note.GNU-stack,"",%progbits
