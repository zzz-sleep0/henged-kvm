/* SPDX-License-Identifier: GPL-2.0 */
/* Kept byte-for-byte in sync with sparse-henge/proto.c by check.py. */
.macro sh_proto_words
	stp x29, x30, [sp, #-16]!
	mov x29, sp
	movz x0, #42
	mrs x1, tpidr_el0
	add x0, x0, x1
	msr tpidr_el0, x0
	.word 0xb0000002 /* adrp x2, PC page + 4096 */
	add x2, x2, #0
	ldr x3, [x2]
	add x0, x0, x3
	ldp x29, x30, [sp], #16
	ret
.endm
