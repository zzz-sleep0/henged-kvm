/* SPDX-License-Identifier: GPL-2.0 */
/* X0=MMIO, X1=alias VA, X2/X3=TTBR A/B, X4=TLBI operand for A,
 * X5=vCPU, X6=TCR.A1 (boolean). Both vCPUs execute this one page. */
.section .rodata,"a"
.balign 4
.global asid_start, asid_end
.macro select_context reg
	cbnz x6, 1f
	msr ttbr0_el1, \reg
	b 2f
1:	msr ttbr1_el1, \reg
2:	isb
.endm
asid_start:
	ldr x10, [x1]                 /* Install A. */
	select_context x3
	ldr x11, [x1, #4096]          /* Warm B on an independent page. */
	str x10, [x0]
	cbnz x5, .Llocal_done
	dsb ishst
	tlbi aside1, x4               /* Only CPU0's inactive A. */
	dsb ish
	isb
.Llocal_done:
	ldr x11, [x1, #4096]
	str x11, [x0, #8]
	select_context x2
	ldr x10, [x1]
	str x10, [x0, #16]
	cbnz x5, .Lready
	select_context x3             /* CPU0 is in B, CPU1 is in A. */
.Lready:
	str x5, [x0, #24]
	cbnz x5, .Lremote
	dsb ishst
	tlbi aside1is, x4             /* CPU0's inactive and CPU1's active A. */
	dsb ish
	isb
	ldr x11, [x1, #4096]
	str x11, [x0, #32]
	select_context x2
.Lremote:
	isb
	ldr x10, [x1]
	str x10, [x0, #40]
	/* Churn 32 cold ASIDs with an intervening reference to A. A should
	 * keep its code and data bindings even with only eight slots. */
	mov x8, #0x60
.Lchurn:
	bfi x2, x8, #48, #8
	select_context x2
	mov x9, #0x34
	bfi x2, x9, #48, #8
	select_context x2
	ldr x10, [x1]
	add x8, x8, #1
	cmp x8, #0x80
	b.lo .Lchurn
	str x10, [x0, #48]
	cbnz x5, .Ldone
	dsb ishst
	tlbi vmalle1is
	dsb ish
	isb
	str x5, [x0, #56]
.Ldone:
	ldr x10, [x1]
	str x10, [x0, #64]
	b .Ldone
asid_end:
