/* SPDX-License-Identifier: GPL-2.0 */
/* Assemble as read-only test data. These symbols are not entry points. */
.section .rodata.sh_guest,"a",%progbits
.balign 4
.global sh_program_a, sh_program_b, sh_widths, sh_math
.type sh_program_a, %object
.type sh_program_b, %object
.type sh_widths, %object
.type sh_math, %object

.macro sample name, op, delta
\name:
	\op w0, w0, #\delta
	str w0, [x1, #4]
	ldr w2, [x1, #8]
	add w2, w2, #1
	str w2, [x3, #4]
	ldr w4, [x3, #4]
	str w4, [x1, #12]
	.word 0
.size \name, . - \name
.endm
sample sh_program_a, add, 7
sample sh_program_b, sub, 2

sh_widths:
	strb w0, [x1]
	ldrb w2, [x1]
	strh w0, [x1]
	ldrh w2, [x1]
	str w0, [x1]
	ldr w2, [x1]
	str x0, [x1]
	ldr x2, [x1]
	str xzr, [x1]
	ldr xzr, [x1]
.size sh_widths, . - sh_widths

sh_math:
	nop
	movz w0, #0x1234, lsl #16
	movz x2, #0x4321, lsl #48
	add x2, x2, #1, lsl #12
	sub sp, sp, #16
	str x2, [sp, #8]
	ldr x4, [sp, #8]
	add sp, sp, #16
	str x4, [x1]
.size sh_math, . - sh_math

/* The 12 words constructed in sparse-henge/proto.c. The data page is at +4K. */
.global sh_proto, sh_proto_reply, sh_proto_native
.section .rodata.sh_proto,"a",%progbits
.balign 4
.type sh_proto, %object
sh_proto:
#include "proto.inc"
	sh_proto_words
.size sh_proto, . - sh_proto
.section .rodata.sh_guest,"a",%progbits
.type sh_proto_reply, %object
sh_proto_reply:
	str x0, [x6]
.size sh_proto_reply, . - sh_proto_reply
.type sh_proto_native, %object
sh_proto_native:
	movz x0, #84
	ret
.size sh_proto_native, . - sh_proto_native

/* The existing el1mmio and legacy/el1kvm main program, as non-executable data. */
.section .rodata.sh_mmio,"a",%progbits
.balign 4
.global sh_mmio
.type sh_mmio, %object
sh_mmio:
#include "mmio.inc"
	sh_mmio_words
.size sh_mmio, . - sh_mmio
.section .rodata.sh_handler,"a",%progbits
.balign 4
#include "handler.inc"
.global sh_handler
.type sh_handler, %object
sh_handler:
	sh_abort_handler
.size sh_handler, . - sh_handler
.section .rodata.sh_guest,"a",%progbits
.balign 4
.global sh_timers, sh_irq_handler, sh_unmask, sh_el0_timer
.type sh_timers, %object
sh_timers:
	mrs x2, cntfrq_el0
	mrs x3, cntvct_el0
	mrs x4, cntpct_el0
	msr cntv_cval_el0, x3
	msr cntv_ctl_el0, x0
	mrs x5, cntv_ctl_el0
	mrs x6, cntv_cval_el0
	msr cntp_tval_el0, x7
	mrs x8, cntp_tval_el0
	msr cntp_ctl_el0, x0
	mrs x9, cntp_cval_el0
	mrs x10, cntp_ctl_el0
	msr cntv_tval_el0, x11
	mrs x12, cntv_tval_el0
	msr cntp_cval_el0, x13
	str x9, [x1]
.size sh_timers, . - sh_timers
.type sh_irq_handler, %object
sh_irq_handler:
	mrs x8, elr_el1
	mrs x9, spsr_el1
	str x8, [x1, #8]
	eret
.size sh_irq_handler, . - sh_irq_handler
.type sh_unmask, %object
sh_unmask:
	msr daifset, #3
	msr daifclr, #3
	str x0, [x1]
.size sh_unmask, . - sh_unmask
.type sh_el0_timer, %object
sh_el0_timer:
	mrs x3, cntvct_el0
	mrs x4, cntpct_el0
	mrs x5, cntv_ctl_el0
	mrs x6, cntp_ctl_el0
	str x3, [x1]
.size sh_el0_timer, . - sh_el0_timer
.global sh_s1_regs
.type sh_s1_regs, %object
sh_s1_regs:
	mrs x3, sctlr_el1
	mrs x4, ttbr0_el1
	mrs x5, tcr_el1
	mrs x6, mair_el1
	wfi
.size sh_s1_regs, . - sh_s1_regs
.global sh_s1_user
.type sh_s1_user, %object
sh_s1_user:
	ldr x4, [x1] /* prime a privileged translation */
	ldtr x2, [x1]
	sttr x0, [x1, #8]
	ldtr x3, [x1, #8]
	wfi
.size sh_s1_user, . - sh_s1_user
#include "originals.inc"
.macro sh_original name
.section .rodata.sh_\name,"a",%progbits
.balign 4
.global sh_\name
.type sh_\name, %object
sh_\name:
	sh_\name
.size sh_\name, . - sh_\name
.endm
sh_original exc_main
sh_original exc_handler
sh_original guest_main
sh_original guest_handler
sh_original fault_main
#include "compiler.inc"
.section .note.GNU-stack,"",%progbits
