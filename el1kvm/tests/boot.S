/* SPDX-License-Identifier: GPL-2.0 */
/* AArch64 Image header for a freestanding ABI test. This is a test payload. */
.section .text.entry,"ax",%progbits
.global _start
_start:
	b .Lentry
	nop
	.quad 0x80000
	.quad __image_size
	.quad 2
	.quad 0, 0, 0
	.word 0x644d5241, 0
.Lentry:
	movz x9, #0x4030, lsl #16
	mov sp, x9
	mrs x4, CurrentEL
	mrs x5, daif
	mrs x6, sctlr_el1
	bl sh_boot
	movz w0, #0x8400, lsl #16
	add w0, w0, #8
	hvc #0
	.word 0
