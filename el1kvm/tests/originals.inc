/* SPDX-License-Identifier: GPL-2.0 */
/* check.py compares each expansion against the respective main.c arrays. */
.macro sh_exc_main
	ldr x1, [x5]
	msr vbar_el1, x1
	movz x0, #0
	svc #0
	str x0, [x5, #8]
	ret
.endm
.macro sh_exc_handler
	mrs x9, esr_el1
	lsr x12, x9, #26
	cmp x12, #0x15
	b.ne 1f
	movz x0, #42
	b 2f
1:	movz x0, #77
2:	eret
.endm
.macro sh_guest_main
	ldr x1, [x5]
	msr vbar_el1, x1
	movz x0, #0
	svc #0
	str x0, [x5, #8]
	ldr x6, [x5, #16]
	str x0, [x6]
	str x0, [x5, #24]
	movz x0, #0x55
	ret
.endm
.macro sh_guest_handler
	mrs x9, esr_el1
	mrs x10, elr_el1
	mrs x11, far_el1
	str x9, [x5, #32]
	str x10, [x5, #40]
	str x11, [x5, #48]
	lsr x12, x9, #26
	cmp x12, #0x15
	b.eq 1f
	add x10, x10, #4
	msr elr_el1, x10
	movz x0, #0x77
	b 2f
1:	movz x0, #42
2:	eret
.endm
.macro sh_fault_main
	ldr x1, [x5]
	msr vbar_el1, x1
	ldr x6, [x5, #8]
	ldr x0, [x6]
	str x0, [x5, #16]
	movz x0, #0x55
	ret
.endm
