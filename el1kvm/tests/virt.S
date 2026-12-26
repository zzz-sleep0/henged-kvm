/* SPDX-License-Identifier: GPL-2.0 */
/* Raw, relocation-free QEMU virt test image. Only interpreted as guest data. */
.section .rodata.sh_virt,"a",%progbits
.balign 4
	movz x4, #0x0900, lsl #16       /* PL011 */
	ldr w5, [x4, #0xfe0]            /* read peripheral ID byte 0 */
	add w5, w5, #0x42               /* 0x11 + 0x42 = 'S' */
	str w5, [x4]
	movz w5, #'H'
	str w5, [x4]
	movz w0, #0x8400, lsl #16       /* PSCI_VERSION */
	hvc #0
	movz x10, #0x4030, lsl #16
	str x0, [x10]                   /* full PSCI version for QMP */
	add w0, w0, #'0'
	str w0, [x4]
	movz w5, #10
	str w5, [x4]
	movz w0, #0x8400, lsl #16
	add w0, w0, #8                  /* SYSTEM_OFF */
	hvc #0
	.word 0                         /* must never be reached */
.section .rodata.sh_irq,"a",%progbits
.balign 4
	movz x4, #0x0900, lsl #16       /* PL011 */
	movz x5, #0x0800, lsl #16       /* GICv2 distributor */
	movz x6, #0x0801, lsl #16       /* GICv2 CPU interface */
	movz x10, #0x4020, lsl #16
	add x10, x10, #0x800
	msr vbar_el1, x10
	isb
	movz w7, #0x4800, lsl #16       /* PPIs 27 and 30 */
	str w7, [x5, #0x100]
	movz w7, #0xff
	str w7, [x6, #4]                /* GICC_PMR */
	movz w7, #1
	str w7, [x5]
	str w7, [x6]
	/* Wait with IRQ masked so a fast timer cannot race us into WFI. */
	msr cntv_tval_el0, xzr
	msr cntv_ctl_el0, x7
	isb
	wfi
	msr daifclr, #2
	isb
	msr daifset, #2
	msr cntp_tval_el0, xzr
	msr cntp_ctl_el0, x7
	isb
	wfi
	msr daifclr, #2
	isb
	movz w8, #10
	str w8, [x4]
	movz w0, #0x8400, lsl #16
	add w0, w0, #8
	hvc #0
	.word 0

	.org 0xa80                      /* EL1h IRQ vector, VBAR + 0x280 */
	ldr w8, [x6, #12]               /* GICC_IAR */
	msr cntv_ctl_el0, xzr
	msr cntp_ctl_el0, xzr
	isb
	str w8, [x6, #16]               /* GICC_EOIR */
	add w9, w8, #'0'                /* 27 -> 'K', 30 -> 'N' */
	str w9, [x4]
	eret
/* Same page of instructions as the userspace prototype. Each result and
 * simulated TPIDR_EL0 pair is saved to RAM for a separate QMP readback.
 */
.section .rodata.sh_calls,"a",%progbits
.balign 4
#include "proto.inc"
.macro record_call target, offset
	bl \target
	mrs x7, tpidr_el0
	str x0, [x4, #\offset]
	str x7, [x4, #(\offset + 8)]
.endm
	movz x4, #0x4030, lsl #16
	mov sp, x4
	movz x5, #0x4020, lsl #16
	movz x6, #5
	msr tpidr_el0, x6
	record_call .Lcontrol, 0
	record_call .Lproto, 16
	record_call .Lproto, 32
	ldr w6, [x5, #0x300]
	str w6, [x5, #0x208]            /* change MOVZ #42 to MOVZ #43 */
	dsb sy
	isb
	record_call .Lproto, 48
	movz w0, #0x8400, lsl #16
	add w0, w0, #8
	hvc #0
	.word 0
.Lcontrol:
	movz x0, #84
	ret
	.org 0x200
.Lproto:
	sh_proto_words
	.org 0x300
	movz x0, #43
	.org 0x1000
	.quad 1000
/* Exercise QEMU's response to an unmapped virt-bus access. The PL011
 * integer baud divisor register is a readable, writable 16-bit latch.
 */
.section .rodata.sh_abort,"a",%progbits
.balign 4
#include "mmio.inc"
#include "handler.inc"
	movz x5, #0x4030, lsl #16
	movz x4, #0x4020, lsl #16
	add x4, x4, #0x800
	str x4, [x5]
	movz x4, #0x0900, lsl #16
	add x4, x4, #0x24
	str x4, [x5, #8]
	movz x4, #0x5000, lsl #16
	str x4, [x5, #56]
	bl .Lmmio
	str x0, [x5]
	movz w0, #0x8400, lsl #16
	add w0, w0, #8
	hvc #0
	.word 0
	.org 0x100
.Lmmio:
	sh_mmio_words
	.org 0xa00
	sh_abort_handler
/* A pair load has no single-register syndrome. Here QEMU can explicitly
 * request an external abort through KVM_SET_VCPU_EVENTS after ARM_NISV.
 */
.section .rodata.sh_nisv,"a",%progbits
.balign 4
	movz x5, #0x4030, lsl #16
	movz x4, #0x4020, lsl #16
	add x4, x4, #0x800
	msr vbar_el1, x4
	isb
	movz x4, #0x5000, lsl #16
	mov sp, x4
	movz x2, #0x55
	ldp x1, x2, [sp], #16
	mov x3, sp
	str x3, [x5]
	str x2, [x5, #8]
	str x0, [x5, #16]
	movz w0, #0x8400, lsl #16
	add w0, w0, #8
	hvc #0
	.word 0
	.org 0xa00
	sh_abort_handler
/* 39-bit TTBR0_EL1. Bootstrap in a 2 MiB identity block, then execute
 * the original words and vector through distinct 4 KiB virtual aliases.
 * The device page and adjacent hole follow el1mmio's +0x1e000/+0x1f000.
 */
.macro sh_enable_mmu
	movz x13, #0x4020, lsl #16
	add x12, x13, #1, lsl #12
	msr ttbr0_el1, x12
	ldr x12, [x13, #0x180]
	msr tcr_el1, x12
	movz x11, #0xff                  /* Attr0 normal WB, Attr1 device */
	msr mair_el1, x11
	dsb sy
	isb
	mrs x11, sctlr_el1
	add x11, x11, #1                 /* enable M */
	msr sctlr_el1, x11
	isb
	movz x4, #0x6000, lsl #16
	add x12, x4, #0x80
	ret x12
.endm
.macro sh_tables
	.org 0x1000 + 8                  /* L1[1] */
	.quad 0x40202003
	.org 0x2000 + 8                  /* L2[1] identity, normal RO */
	.quad 0x40200781
	.org 0x2000 + 256 * 8            /* L2[256] */
	.quad 0x40203003
	.org 0x3000                      /* code/vector RO, result page RW XN */
	.quad 0x40200783, 0x0060000040300703
	.org 0x3000 + 4 * 8              /* EL0 code RO, data RW XN aliases */
	.quad 0x402007c3, 0x0060000040300743
	.org 0x3000 + 28 * 8             /* GICD, GICC RW XN */
	.quad 0x0060000008000407, 0x0060000008010407
	.org 0x3000 + 30 * 8             /* PL011 RW XN, then invalid */
	.quad 0x0060000009000407, 0
.endm
.section .rodata.sh_mmu,"a",%progbits
.balign 4
	sh_enable_mmu
	.org 0x80
	add x5, x4, #1, lsl #12         /* results VA 0x60001000 */
	add x6, x4, #0x800
	str x6, [x5]
	add x7, x4, #30, lsl #12
	add x7, x7, #0x24
	str x7, [x5, #8]
	add x8, x4, #31, lsl #12
	str x8, [x5, #56]
	bl .Lmmu_main
	str x0, [x5]
	movz w0, #0x8400, lsl #16
	add w0, w0, #8
	hvc #0
	.word 0
	.org 0x100
.Lmmu_main:
	sh_mmio_words
	.org 0x180
	.quad 0x280993519                 /* IPS=40, EPD1=1, T0SZ=25, TG0=4K */
	.org 0xa00
	sh_abort_handler
	sh_tables

/* Stop in the EL1h synchronous vector with IRQs masked. Only a fresh
 * byte from the PL011 after restore lets the handler return to the caller.
 */
.section .rodata.sh_checkpoint,"a",%progbits
.balign 4
	sh_enable_mmu
	.org 0x80
	add x5, x4, #1, lsl #12
	add x6, x4, #0x800
	msr vbar_el1, x6
	isb
	add x7, x4, #31, lsl #12
	movz x8, #0x4242
	msr tpidr_el0, x8
	str x8, [x5]
	ldr x0, [x7]                     /* L3 translation fault at VA 0x600000a0 */
	str x0, [x5, #8]
	mrs x9, tpidr_el0
	add x9, x9, x8
	str x9, [x5, #16]
	str x30, [x5, #56]
	movz w0, #0x8400, lsl #16
	add w0, w0, #8
	hvc #0
	.word 0
	.org 0x180
	.quad 0x280993519
	.org 0xa00
	add x12, x4, #28, lsl #12        /* GICD */
	add x13, x4, #29, lsl #12        /* GICC */
	add x14, x4, #30, lsl #12        /* UART */
	movz w15, #0x100
	str w15, [x12, #0x820]           /* route INTID 33 to CPU0 */
	movz w15, #2
	str w15, [x12, #0x104]
	movz w15, #0xff
	str w15, [x13, #4]
	movz w15, #1
	str w15, [x12]
	str w15, [x13]
	movz w15, #0x301
	str w15, [x14, #0x30]            /* UARTEN, TXE, RXE */
	movz w15, #0x10
	str w15, [x14, #0x38]            /* RXIM */
	movz w15, #'W'
	str w15, [x14]
.Lwait:
	wfi
	ldr w16, [x14, #0x40]            /* MIS, retry after a spurious wake */
	cbz w16, .Lwait
	ldr w30, [x14]
	cmp w30, #'R'                    /* optional write during live pre-copy */
	b.ne .Lfinish_rx
	str x30, [x5]
	dsb sy
	str w30, [x14]
	b .Lwait
.Lfinish_rx:
	str w30, [x14]
	b .Lresume
	.org 0xa80
.Lresume:
	sh_abort_handler
	sh_tables

/* Repeat the original el1guest call twice. Its result pointer aliases
 * the saved ESR slot, so copy the live ESR register into the pointer slot
 * after the second call for independent verification of both results.
 */
#include "originals.inc"
.section .rodata.sh_svc,"a",%progbits
.balign 4
	sh_enable_mmu
	.org 0x80
	add x5, x4, #1, lsl #12
	add x6, x4, #0x800
	str x6, [x5]
	add x6, x5, #32
	str x6, [x5, #16]
	msr far_el1, xzr
	bl .Lsvc_main
	str x0, [x5, #56]
	bl .Lsvc_main
	str x9, [x5, #16]
	str x0, [x5]
	movz w0, #0x8400, lsl #16
	add w0, w0, #8
	hvc #0
	.word 0
	.org 0x100
.Lsvc_main:
	sh_guest_main
	.org 0x180
	.quad 0x280993519
	.org 0xa00
	sh_guest_handler
	sh_tables

/* EL0 executes from its own alias. Two disallowed data accesses and an
 * instruction abort use the lower-EL vector, followed by SVC #0x1234.
 */
.section .rodata.sh_el0,"a",%progbits
.balign 4
	sh_enable_mmu
	.org 0x80
	add x5, x4, #1, lsl #12         /* EL1-only result page */
	add x10, x4, #0x800
	msr vbar_el1, x10
	isb
	add x7, x4, #5, lsl #12         /* EL0 UXN page */
	add x9, x4, #4, lsl #12
	add x6, x9, #0x20c
	add x9, x9, #0x200
	msr spsr_el1, xzr
	msr elr_el1, x9
	eret
	.org 0x180
	.quad 0x280993519
	.org 0x200
	ldr x0, [x5]
	str x0, [x5]
	ret x7
	svc #0x1234
	.word 0
	.org 0xc00                       /* VBAR + 0x400 */
	mrs x9, esr_el1
	mrs x11, far_el1
	mrs x10, elr_el1
	lsr x12, x9, #26
	cmp x12, #0x15
	b.eq .Lsvc_end
	str x9, [x5]
	str x11, [x5, #8]
	add x5, x5, #16
	cmp x12, #0x20
	b.eq .Liabort
	add x10, x10, #4
	msr elr_el1, x10
	eret
.Liabort:
	msr elr_el1, x6
	eret
.Lsvc_end:
	str x9, [x5]
	str x10, [x5, #8]
	movz w0, #0x8400, lsl #16
	add w0, w0, #8
	hvc #0
	.word 0
	sh_tables

/* Signed overflow, unsigned carry, truncation, signed branch offsets and
 * register-width selection. A failed branch goes to a non-returning fault.
 */
.section .rodata.sh_alu,"a",%progbits
.balign 4
	movz x5, #0x4030, lsl #16
	movz x1, #0x8000, lsl #48
	subs x2, x1, #1
	mrs x3, nzcv
	str x2, [x5]
	str x3, [x5, #8]
	b.vc .Lalu_bad
	adds x3, x2, #1
	mrs x4, nzcv
	str x4, [x5, #16]
	b.pl .Lalu_bad
	movz w4, #0x8000, lsl #16
	subs w2, w4, #1
	str x2, [x5, #24]
	adds w3, w4, w4
	mrs x6, nzcv
	str x6, [x5, #32]
	cbnz w3, .Lalu_bad
	movz x2, #1, lsl #32
	cbnz w2, .Lalu_bad
	cbz x2, .Lalu_bad
	lsr x7, x2, #32
	subs w4, wzr, w7
	str x4, [x5, #40]
	b.cs .Lalu_bad
	adds w4, w4, #1
	mrs x6, nzcv
	str x6, [x5, #48]
	movz w4, #4
	movz x6, #0
.Lalu_loop:
	add x6, x6, x4
	sub w4, w4, #1
	cbnz w4, .Lalu_loop
	movz x4, #3
.Lalu_more:
	add x6, x6, #1
	subs x4, x4, #1
	b.ne .Lalu_more
	msr nzcv, xzr
	b.eq .Lalu_bad
	str x6, [x5, #56]
	movz w0, #0x8400, lsl #16
	add w0, w0, #8
	hvc #0
.Lalu_bad:
	.word 0
#include "block.inc"
.section .note.GNU-stack,"",%progbits
