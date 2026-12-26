/* SPDX-License-Identifier: GPL-2.0 */
/* Exact 16 instruction words from el1mmio and the legacy KVM experiment. */
.macro sh_abort_handler
	mrs x9, esr_el1
	mrs x10, elr_el1
	mrs x11, far_el1
	str x9, [x5, #32]
	str x10, [x5, #40]
	str x11, [x5, #48]
	lsr x12, x9, #26
	cmp x12, #0x25
	b.ne 1f
	movz x0, #0x33
	b 2f
1:	movz x0, #0x77
2:	str x0, [x5, #24]
	add x10, x10, #4
	msr elr_el1, x10
	eret
.endm
