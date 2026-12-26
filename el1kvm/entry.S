/* SPDX-License-Identifier: GPL-2.0 */
/* ARMv8-A EL1 experiment. The host SP_EL1 and context remain in TTBR1,
 * unreachable during guest execution. Use EL1t with SP_EL0 for the live
 * guest stack. No GPR, including x18, is reserved in the guest. Only the
 * low gate and its read-only guest literals span both roots. No calls into C
 * until all translation, TLS, IRQ and stack state is back in host context.
 */
#include "el1.h"
.arch armv8.1-a+simd
.text
.balign 16
.global sh_el1_enter
.type sh_el1_enter, %function
sh_el1_enter:
#ifdef SH_TIMING
#define SH_STACK_SIZE 288
#else
#define SH_STACK_SIZE 272
#endif
	sub sp, sp, #SH_STACK_SIZE
	mrs x4, pan
	str x4, [sp, #256]
	stp x0, x1, [sp, #0]
	stp x18, x19, [sp, #16]
	stp x20, x21, [sp, #32]
	stp x22, x23, [sp, #48]
	stp x24, x25, [sp, #64]
	stp x26, x27, [sp, #80]
	stp x28, x29, [sp, #96]
	adr x2, .Lrestored
	stp x30, x2, [sp, #112]
	mrs x2, sp_el0
	mrs x3, vbar_el1
	stp x2, x3, [sp, #128]
	mrs x2, tpidr_el0
	mrs x3, tpidrro_el0
	stp x2, x3, [sp, #144]
	mrs x2, tpidr_el1
	mrs x3, ttbr0_el1
	stp x2, x3, [sp, #160]
	mrs x2, ttbr1_el1
	mrs x3, tcr_el1
	stp x2, x3, [sp, #176]
	mrs x4, elr_el1
	mrs x5, spsr_el1
	stp x4, x5, [sp, #192]
	mrs x4, esr_el1
	mrs x5, far_el1
	stp x4, x5, [sp, #208]
	mrs x4, fpcr
	mrs x5, fpsr
	stp x4, x5, [sp, #224]
	mrs x4, cpacr_el1
	ldr x5, [x1, #SH_UPPER]
	stp x4, x5, [sp, #240]

	/* Break the old low mapping before installing the private root. */
	/* Bit 2 is free in the aligned host TTBR1. Remember TBI1 while
	 * using TPIDR_EL1 as private transition scratch (preserve CnP). */
	ubfx x6, x3, #38, #1
	orr x2, x2, x6, lsl #2
	msr tpidr_el1, x2
	bic x5, x5, #0x1000
	msr ttbr0_el1, x5
	isb
	dsb nshst
	tlbi vmalle1
	dsb nsh
	isb
	/* Host T0SZ=25, private T0SZ=16. Only change the walk depth
	 * with the empty TTBR0 installed. TTBR1 still maps the host. */
	bic x3, x3, #1
	bic x3, x3, #8
	bic x3, x3, #(1 << 37)   /* no top-byte aliases in the window */
	msr tcr_el1, x3
	isb
	ldr x2, [x1, #SH_TTBR]
	msr ttbr0_el1, x2
	isb

	add x2, x0, #SH_REG_FP
	ldp q0, q1, [x2, #0]
	ldp q2, q3, [x2, #32]
	ldp q4, q5, [x2, #64]
	ldp q6, q7, [x2, #96]
	ldp q8, q9, [x2, #128]
	ldp q10, q11, [x2, #160]
	ldp q12, q13, [x2, #192]
	ldp q14, q15, [x2, #224]
	ldp q16, q17, [x2, #256]
	ldp q18, q19, [x2, #288]
	ldp q20, q21, [x2, #320]
	ldp q22, q23, [x2, #352]
	ldp q24, q25, [x2, #384]
	ldp q26, q27, [x2, #416]
	ldp q28, q29, [x2, #448]
	ldp q30, q31, [x2, #480]
	ldr w2, [x0, #SH_REG_FPSR]
	ldr w3, [x0, #SH_REG_FPCR]
	msr fpsr, x2
	msr fpcr, x3
	ldr x2, [x1, #SH_FPEN]
	bic x4, x4, #(3 << 20)
	orr x4, x4, x2
	msr cpacr_el1, x4
	/* Carry the packed virtual mask and page hint across the root switch.
	 * FAR is saved above and is overwritten normally by a memory abort. */
	ldr x2, [x1, #SH_FAST]
	msr far_el1, x2
	ldr x2, [x1, #SH_SP]
	ldr x3, [x1, #SH_STATE]
	ldr x4, [x0, #SH_REG_PC]
	msr sp_el0, x2
	msr spsr_el1, x3
	msr elr_el1, x4
	movz x1, #(SH_GATE_VA >> 32), lsl #32
	movk x1, #((SH_GATE_VA >> 16) & 0xffff), lsl #16
	msr vbar_el1, x1
	add x1, x1, #SH_GATE_ENTER
	ldp x2, x3, [x0, #0]
	msr tpidr_el0, x2
	msr tpidrro_el0, x3
	ldp x2, x3, [x0, #16]
	ldp x4, x5, [x0, #32]
	ldp x6, x7, [x0, #48]
	ldp x8, x9, [x0, #64]
	ldp x10, x11, [x0, #80]
	ldp x12, x13, [x0, #96]
	ldp x14, x15, [x0, #112]
	ldp x16, x17, [x0, #128]
	ldp x18, x19, [x0, #144]
	ldp x20, x21, [x0, #160]
	ldp x22, x23, [x0, #176]
	ldp x24, x25, [x0, #192]
	ldp x26, x27, [x0, #208]
	ldp x28, x29, [x0, #224]
	ldr x30, [x0, #240]
#ifdef SH_TIMING
	/* Bracket the guest and the gate while the host stack is available. */
	isb
	mrs x0, cntvct_el0
	str x0, [sp, #272]
#endif
	ldr x0, [sp, #248]
	clrex
	isb
	br x1

.Lrestored:
#ifdef SH_TIMING
	isb
	mrs x1, cntvct_el0
	str x1, [sp, #280]
#endif
	/* x0 is the vector kind. x1 is available as scratch. */
	ldr x1, [sp, #248]
	bic x1, x1, #0x1000
	msr ttbr0_el1, x1
	isb
	dsb nshst
	tlbi vmalle1
	dsb nsh
	isb
	ldr x1, [sp, #184]
	msr tcr_el1, x1
	isb
	ldr x1, [sp, #168]
	msr ttbr0_el1, x1
	ldr x1, [sp, #136]
	msr vbar_el1, x1
	ldr x1, [sp, #240]
	msr cpacr_el1, x1
	isb
	ldr x1, [sp, #0]
	stp x2, x3, [x1, #16]
	stp x4, x5, [x1, #32]
	stp x6, x7, [x1, #48]
	stp x8, x9, [x1, #64]
	stp x10, x11, [x1, #80]
	stp x12, x13, [x1, #96]
	stp x14, x15, [x1, #112]
	stp x16, x17, [x1, #128]
	stp x18, x19, [x1, #144]
	stp x20, x21, [x1, #160]
	stp x22, x23, [x1, #176]
	stp x24, x25, [x1, #192]
	stp x26, x27, [x1, #208]
	stp x28, x29, [x1, #224]
	str x30, [x1, #240]
	mrs x2, tpidr_el0
	mrs x3, tpidrro_el0
	stp x2, x3, [x1, #0]
	mrs x2, elr_el1
	str x2, [x1, #SH_REG_PC]
	mrs x2, fpsr
	mrs x3, fpcr
	str w2, [x1, #SH_REG_FPSR]
	str w3, [x1, #SH_REG_FPCR]
	add x2, x1, #SH_REG_FP
	stp q0, q1, [x2, #0]
	stp q2, q3, [x2, #32]
	stp q4, q5, [x2, #64]
	stp q6, q7, [x2, #96]
	stp q8, q9, [x2, #128]
	stp q10, q11, [x2, #160]
	stp q12, q13, [x2, #192]
	stp q14, q15, [x2, #224]
	stp q16, q17, [x2, #256]
	stp q18, q19, [x2, #288]
	stp q20, q21, [x2, #320]
	stp q22, q23, [x2, #352]
	stp q24, q25, [x2, #384]
	stp q26, q27, [x2, #416]
	stp q28, q29, [x2, #448]
	stp q30, q31, [x2, #480]
	ldr x1, [sp, #8]
	ldr x2, [sp, #264]
	str x2, [x1, #SH_FAST]
#ifdef SH_TIMING
	ldp x2, x3, [sp, #272]
	sub x2, x3, x2
	str x2, [x1, #SH_TICKS]
#endif
	mrs x2, sp_el0
	mrs x3, spsr_el1
	stp x2, x3, [x1, #SH_SP]
	mrs x2, esr_el1
	mrs x3, far_el1
	stp x2, x3, [x1, #SH_ESR]
	ldr x2, [sp, #128]
	msr sp_el0, x2
	ldp x2, x3, [sp, #144]
	msr tpidr_el0, x2
	msr tpidrro_el0, x3
	ldr x2, [sp, #160]
	msr tpidr_el1, x2
	ldp x2, x3, [sp, #192]
	msr elr_el1, x2
	msr spsr_el1, x3
	ldp x2, x3, [sp, #208]
	msr esr_el1, x2
	msr far_el1, x3
	ldp x2, x3, [sp, #224]
	msr fpcr, x2
	msr fpsr, x3
	clrex
	isb
	ldp x18, x19, [sp, #16]
	ldp x20, x21, [sp, #32]
	ldp x22, x23, [sp, #48]
	ldp x24, x25, [sp, #64]
	ldp x26, x27, [sp, #80]
	ldp x28, x29, [sp, #96]
	ldr x30, [sp, #112]
	ldr x1, [sp, #256]
	msr pan, x1
	add sp, sp, #SH_STACK_SIZE
	ret
.size sh_el1_enter, .-sh_el1_enter

/* The gate contains no data, relocations, absolute host addresses, or
 * branches outside this page. Its only exit uses the saved host stack
 * AFTER restoring TTBR1. Each vector starts at an exact 128-byte offset.
 */
.balign 4096
.global sh_el1_gate
sh_el1_gate:
.Lgate:
.macro vector kind
	.balign 128
	msr tpidr_el0, x0
.if \kind == SH_VECTOR_SYNC
	b .Lsync
.else
	b .Lleave_\kind
.endif
.endm
	vector SH_VECTOR_SYNC
/* The common low RET/BR X30 fits in the first 64 bytes, including
 * the hardware slot prologue. Keep EC and the comment, ignoring IL
 * and all other syndrome bits. XOR clears EC only for BRK64. Guest
 * flags live in SPSR_EL1 throughout, with no host memory accessed. */
.Lsync:
	mrs x0, esr_el1
	and w0, w0, #0xfc00ffff
	eor w0, w0, #(0x3c << 26)
	cmp w0, #(SH_BR_BASE + 30)
	b.ne .Ldispatch
	tst x30, #((~0 << SH_WINDOW_BITS) | 3)
	b.ne .Lret_high
	msr elr_el1, x30
.Lcount_branch:
	mrs x0, tpidrro_el0
	add x0, x0, #1
	msr tpidrro_el0, x0
	tbnz x0, #(SH_DAIF_SHIFT - 1), .Lleave_3
	mrs x0, tpidr_el0
	eret

/* Both maintenance operations save X1 in FAR only after extracting Rt.
 * A miss must restore X1 before the full exit saves the guest context. */
.Lmaint_miss:
	mrs x1, far_el1
	b .Lleave_0
.Lmaint_zero:
	mrs x0, tpidr_el0
	b .Lmaint_check

	vector SH_VECTOR_IRQ
.macro high_target continuation, wide
	tst x0, #3
	b.ne .Lleave_0
	tst x0, #(~0 << SH_VA_BITS)
	b.eq \wide
	mvn x0, x0
	tst x0, #(~0 << SH_VA_BITS)
	mvn x0, x0
	b.ne .Lleave_0
	b \continuation
.endm
.Lret_high:
	mov x0, x30
.Lbranch_high:
	high_target .Lresume, .Lwide_branch
.Llink_high:
	high_target .Lset_link, .Lwide_link

.Limm:
	mrs x0, tpidrro_el0
	tbnz x0, #SH_PENDING, .Lleave_0
	msr tpidrro_el0, x1
	mrs x1, esr_el1
	tst x1, #16
	and x1, x1, #15
	b.ne 1f
	orr x0, x0, x1, lsl #SH_DAIF_BITS
	b .Lrestore_x1
1:
	bic x0, x0, x1, lsl #SH_DAIF_BITS
	b .Lrestore_x1

/* The upper root is the second page of an aligned pair. Always detach
 * live guest high mappings and finish TLBI before any host access.
 * Keep X1 (guest) in TPIDRRO only after consuming the fast counters. */
.macro leave kind
.Lleave_\kind:
	mrs x0, ttbr1_el1
	tbz x0, #12, 1f
	bic x0, x0, #0x1000
	msr ttbr1_el1, x0
	isb
	dsb nshst
	tlbi vmalle1
	dsb nsh
	isb
	/* Restore T1SZ=25 and the saved TBI1 before reattaching the host. */
	mrs x0, tpidr_el1
	tbz x0, #2, 2f
	mrs x0, tcr_el1
	orr x0, x0, #(1 << 38)
	b 3f
2:
	mrs x0, tcr_el1
3:
	orr x0, x0, #(1 << 16)
	orr x0, x0, #(8 << 16)
	msr tcr_el1, x0
	isb
1:
	mrs x0, tpidr_el1
	bic x0, x0, #4
	msr ttbr1_el1, x0
	isb
	mrs x0, tpidrro_el0
	str x0, [sp, #264]
	msr tpidrro_el0, x1
	mov x0, #\kind
	ldr x1, [sp, #120]
	br x1
.endm
	vector SH_VECTOR_OTHER
	leave SH_VECTOR_SYNC
	vector SH_VECTOR_OTHER
	leave SH_VECTOR_IRQ
	vector SH_VECTOR_OTHER
	leave SH_VECTOR_OTHER
	vector SH_VECTOR_OTHER
	leave SH_VECTOR_FULL

/* The remaining ten vectors have 30 free instructions apiece following
 * their unconditional branch. Use groups of at most seven registers plus
 * a direct branch across each vector. X0 lives in TPIDR_EL0, X31 is ZR. */
.macro read_mask regs:vararg
.irp reg, \regs
	cmp x0, #\reg
	b.ne 1f
	mrs x\reg, far_el1
	b .Lread_done
1:
.endr
.endm
.macro write_mask regs:vararg
.irp reg, \regs
	cmp x0, #(SH_DAIF_WRITE + \reg)
	b.ne 1f
	ubfx x0, x\reg, #6, #4
	b .Lwrite_done
1:
.endr
.endm
	vector SH_VECTOR_OTHER
.Lread_select:
	read_mask 19,20,21,22,23,24,25
	b .Lread2
	vector SH_VECTOR_OTHER
.Lread2:
	read_mask 8,9,10,11,26,27,28
	b .Lread3
	vector SH_VECTOR_SYNC
.Lread3:
	read_mask 1,2,3,4,5,6,7
	b .Lread4
	vector SH_VECTOR_IRQ
.Lread4:
	read_mask 12,13,14,15,16,17,18
	b .Lread5
	vector SH_VECTOR_OTHER
.Lread5:
	read_mask 29,30
.Lread_done:
	mrs x0, esr_el1
	tst x0, #0x180           /* bit 7 for TLS/SP, bit 8 for SCTLR, neither for DAIF */
	b.ne .Ladvance
	mrs x0, tpidrro_el0
	b .Lcount_daif

/* The limit includes the next timer deadline. On a miss, retry the
 * original read in C before advancing PC or changing any guest register. */
.Lcounter_delta:
	ldr x1, .Lgate + SH_LITERAL_CNT_LIMIT
	cmp x0, x1
	b.hs .Lmaint_miss
	mrs x1, tpidrro_el0
	bfi x1, x0, #SH_OP_SHIFT, #(SH_DAIF_BITS - SH_OP_SHIFT)
	ror x1, x1, #SH_CNT_SHIFT
	add x1, x1, #1
	ror x1, x1, #(64 - SH_CNT_SHIFT)
	msr tpidrro_el0, x1
	ldr x1, .Lgate + SH_LITERAL_CNT_BASE
	add x0, x0, x1
	mrs x1, far_el1
	b .Lread_value
/* Bit 40 is also the low bit of the TLBI count. Only a counter sample
 * needs to give the delta field back to MRS before the first read. */
.Lmrs_poll:
	tbnz x0, #SH_TLBI_VALID, .Lmrs_check
	bic x0, x0, #(1 << SH_CNT_VALID)
	bfc x0, #SH_OP_SHIFT, #(SH_DAIF_BITS - SH_OP_SHIFT)
	b .Lmrs_count
	vector SH_VECTOR_OTHER
.Lwrite_select:
	write_mask 19,20,21,22,23,24,25
	b .Lwrite2
	vector SH_VECTOR_OTHER
.Lwrite2:
	write_mask 8,9,10,11,26,27,28
	b .Lwrite3
	vector SH_VECTOR_OTHER
.Lwrite3:
	write_mask 1,2,3,4,5,6,7
	b .Lwrite4
	vector SH_VECTOR_OTHER
.Lwrite4:
	write_mask 12,13,14,15,16,17,18
	b .Lwrite5
	vector SH_VECTOR_OTHER
.Lwrite5:
	write_mask 29,30
	cmp x0, #SH_DAIF_WRITE
	mrs x0, tpidr_el0
	ubfx x0, x0, #6, #4
	csel x0, x0, xzr, eq
.Lwrite_done:
	msr far_el1, x0
	mrs x0, tpidrro_el0
	tbnz x0, #SH_PENDING, .Lleave_0
	msr tpidrro_el0, x1
	mrs x1, far_el1
	bfi x0, x1, #SH_DAIF_BITS, #4
.Lrestore_x1:
	mrs x1, tpidrro_el0
	b .Lcount_daif
.org sh_el1_gate + SH_GATE_ENTER
	mov x1, x0
	bic x0, x0, #0x1000
	msr ttbr1_el1, x0
	isb
	dsb nshst
	tlbi vmalle1
	dsb nsh
	isb
	tbz x1, #12, 1f
	mrs x0, tcr_el1
	/* TTBR1 is empty and host translations are gone. Use the same
	 * four-level geometry as the private TTBR0, with TBI1 off. */
	bic x0, x0, #(1 << 16)
	bic x0, x0, #(8 << 16)
	bic x0, x0, #(1 << 38)
	msr tcr_el1, x0
	isb
	msr ttbr1_el1, x1
	isb
1:
	mrs x1, tpidrro_el0
	mrs x0, far_el1
	msr tpidrro_el0, x0
	mrs x0, tpidr_el0
	eret

/* With EC folded into the high bits, only BRK can pass both unsigned
 * bounds. Bit 5 selects BLR. Test bits 4:1 with direct branches, then
 * select one of two registers using the saved bit 0 test. X0 still
 * lives in TPIDR_EL0. Capture BLR X30's target before writing the link. */
.Ldispatch:
	cmp w0, #(SH_BLR_BASE + 31)
	b.hi .Lother_marker
	cmp w0, #SH_BR_BASE
	b.lo .Lleave_0
	tst w0, #1
	tbnz w0, #5, .Llinks
.macro pick4 dest, a, b, c, d
	tbz w0, #1, 1f
	csel x0, x\c, x\d, eq
	b \dest
1:
.if \a == 0
	mrs x0, tpidr_el0
.endif
	csel x0, x\a, x\b, eq
	b \dest
.endm
.macro select_gpr dest
	tbnz w0, #4, 4f
	tbnz w0, #3, 3f
	tbnz w0, #2, 2f
	pick4 \dest, 0, 1, 2, 3
2:
	pick4 \dest, 4, 5, 6, 7
3:
	tbnz w0, #2, 2f
	pick4 \dest, 8, 9, 10, 11
2:
	pick4 \dest, 12, 13, 14, 15
4:
	tbnz w0, #3, 3f
	tbnz w0, #2, 2f
	pick4 \dest, 16, 17, 18, 19
2:
	pick4 \dest, 20, 21, 22, 23
3:
	tbnz w0, #2, 2f
	pick4 \dest, 24, 25, 26, 27
2:
	pick4 \dest, 28, 29, 30, zr
.endm
	select_gpr .Lbranch
.Llinks:
	select_gpr .Llink
.Lbranch:
	tst x0, #((~0 << SH_WINDOW_BITS) | 3)
	b.ne .Lbranch_high
	b .Lresume
.Llink:
	tst x0, #((~0 << SH_WINDOW_BITS) | 3)
	b.ne .Llink_high
.Lset_link:
	mrs x30, elr_el1
	add x30, x30, #4
.Lresume:
	msr elr_el1, x0
	b .Lcount_branch

/* A 48-bit userspace library often lives near the end of TTBR0.
 * Alignment and bits 63:48 were checked in high_target. If any bit in
 * 47:39 is set, the target cannot be in the reserved 1 GiB gate slot.
 * Keep the entire [2^38, 2^39) band on the checked C path. */
.Lwide_branch:
	tst x0, #(((1 << SH_VA_BITS) - 1) & (~0 << SH_GATE_BITS))
	b.ne .Lresume
	b .Lleave_0
.Lwide_link:
	tst x0, #(((1 << SH_VA_BITS) - 1) & (~0 << SH_GATE_BITS))
	b.ne .Lset_link
	b .Lleave_0

/* A BRK has no fault address. FAR carries the virtual value while X0
 * selects Rt. Never copy the packed counts or mask to actual DAIF. */
.Ldaif:
	cmp x0, #(SH_DAIF_IMM + 31)
	b.hi .Lread_sys
	cmp x0, #SH_DAIF_IMM
	b.hs .Limm
	cmp x0, #SH_DAIF_WRITE
	b.hs .Lwrite_select
	mrs x0, tpidrro_el0
	ubfx x0, x0, #SH_DAIF_BITS, #4
	lsl x0, x0, #6
.Lread_value:
	msr far_el1, x0
	mrs x0, esr_el1
	and x0, x0, #31
	cbnz x0, .Lread_select
	mrs x0, far_el1
	msr tpidr_el0, x0
	b .Lread_done

/* IC and by-VA TLBI share a register selector but have disjoint hints.
 * The marker carries only Rt. No guest address is dereferenced here. */
.Lother_marker:
	cmp w0, #(SH_CNTVCT_READ + 31)
	b.hi .Lleave_0
	cmp x0, #(SH_IC_BASE + 31)
	b.hi .Ldaif
.Lmaint_select:
	and x0, x0, #31
	cbz x0, .Lmaint_zero
.irp n, 1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30
	cmp x0, #\n
	b.ne 1f
	mov x0, x\n
	b .Lmaint_check
1:
.endr
	mov x0, xzr
.Lmaint_check:
	msr far_el1, x1
	mrs x1, esr_el1
	tbnz x1, #8, .Ltlbi_check
	mrs x1, tpidrro_el0
	tbz x1, #SH_IC_VALID, .Lmaint_miss
	eor x0, x0, x1, lsr #(SH_IC_VALID + 1 - 12)
	tst x0, #0xfffffffffffff000
	b.ne .Lmaint_miss
	mrs x1, far_el1
	mrs x0, tpidrro_el0
	tbnz x0, #(SH_DAIF_BITS - 1), .Lleave_0
	add x0, x0, #(1 << SH_OP_SHIFT)
	msr tpidrro_el0, x0
	b .Ladvance

.Ltlbi:
	cmp x0, #(SH_TLBI_BASE + 31)
	b.hi .Lcounter
	b .Lmaint_select
.Ltlbi_check:
	/* IC owns every bit above IC_VALID when present. Compare the same
	 * VA[55:12] as sh_shadow_unmap, ignoring ASID and TTL. */
	mrs x1, tpidrro_el0
	tbnz x1, #SH_IC_VALID, .Lmaint_miss
	tbz x1, #SH_TLBI_VALID, .Lmaint_miss
	tbnz x1, #63, .Lmaint_miss
	ubfx x0, x0, #0, #SH_TLBI_VPN_BITS
	ldr x1, .Lgate + SH_LITERAL_TLBI_FIRST
	cmp x0, x1
	b.lo .Lmaint_miss
	ldr x1, .Lgate + SH_LITERAL_TLBI_END
	cmp x0, x1
	b.hs .Lmaint_miss
	mrs x0, tpidrro_el0
	mov x1, #(1 << SH_TLBI_SHIFT)
	add x0, x0, x1
	msr tpidrro_el0, x0
	mrs x1, far_el1
.Ladvance:
	mrs x0, elr_el1
	add x0, x0, #4
	msr elr_el1, x0
	mrs x0, tpidr_el0
	eret

.Lcount_daif:
	add x0, x0, #(1 << SH_DAIF_SHIFT)
	msr tpidrro_el0, x0
	mrs x0, elr_el1
	add x0, x0, #4
	msr elr_el1, x0
	mrs x0, tpidrro_el0
	tbnz x0, #(SH_OP_SHIFT - 1), .Lleave_3
	mrs x0, tpidr_el0
	eret

/* The gate only loads fixed offsets in a private EL1 read-only,
 * non-executable page containing guest values. No guest address, GPR or
 * immediate can select any other memory. Leave writes to the C path. */
.Lread_sys:
	cmp x0, #(SH_SCTLR_READ + 31)
	b.hi .Ltlbi
	mrs x0, tpidrro_el0
	tbnz x0, #SH_IC_VALID, .Lleave_0
	tbz x0, #SH_MRS_VALID, .Lleave_0
	tbnz x0, #SH_CNT_VALID, .Lmrs_poll
.Lmrs_check:
	tbnz x0, #(SH_DAIF_BITS - 1), .Lleave_0
.Lmrs_count:
	add x0, x0, #(1 << SH_OP_SHIFT)
	msr tpidrro_el0, x0
	mrs x0, esr_el1
	tbnz x0, #8, 2f
	tbnz x0, #5, 1f
	ldr x0, .Lgate + SH_LITERAL_TLS
	b .Lread_value
1:
	ldr x0, .Lgate + SH_LITERAL_SP
	b .Lread_value
2:
	ldr x0, .Lgate + SH_LITERAL_SCTLR
	b .Lread_value

/* CNTVCT_EL0 only. This entry is calibrated for a 19.2 MHz hardware
 * counter and a 24 MHz guest. Convert the bounded delta by 5/4. */
.Lcounter:
	mrs x0, tpidrro_el0
	tbnz x0, #SH_IC_VALID, .Lleave_0
	tbnz x0, #SH_TLBI_VALID, .Lleave_0
	tbz x0, #SH_CNT_VALID, .Lleave_0
	tbnz x0, #63, .Lleave_0
	msr far_el1, x1
	mov x1, x0
	isb
	mrs x0, cntvct_el0
	sub x0, x0, x1, lsr #SH_CNT_STAMP
	ubfx x0, x0, #0, #(SH_CNT_SHIFT - SH_CNT_STAMP)
	add x0, x0, x0, lsr #2
	/* 17 bits wrap after 6.83 ms, beyond the pinned 2 ms slice.
	 * Even on a delayed IRQ never return a smaller delta. */
	ubfx x1, x1, #SH_OP_SHIFT, #(SH_DAIF_BITS - SH_OP_SHIFT)
	cmp x0, x1
	b.lo .Lmaint_miss
	b .Lcounter_delta

.org sh_el1_gate + 4096
.global sh_el1_gate_end
sh_el1_gate_end:
.section .note.GNU-stack,"",%progbits
