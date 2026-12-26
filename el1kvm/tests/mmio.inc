/* SPDX-License-Identifier: GPL-2.0 */
/* Exact main program from el1mmio and legacy/el1kvm. */
.macro sh_mmio_words
	ldr x1, [x5]
	msr vbar_el1, x1
	ldr x6, [x5, #8]
	movz w2, #0x5678
	str w2, [x6]
	ldr w3, [x6]
	str x3, [x5, #16]
	ldr x7, [x5, #56]
	ldr x0, [x7]
	str x0, [x5, #24]
	movz x0, #0x55
	ret
.endm
