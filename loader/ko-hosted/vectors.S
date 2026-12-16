/* guest exception vectors: 16 slots x 128 bytes, copied to shared page +0x800 */
#include "../../abi/hosted-abi.h"

	.section .text
	.global vec_blob_start
	.global vec_blob_end

	.macro hosted_vec call_id
	mov	x0, #\call_id
	mrs	x2, esr_el1
	mrs	x3, far_el1
	mrs	x4, elr_el1
	ldr	x9, 1f
	br	x9
	.balign 8
1:	.quad 0
	.space 0x80 - 32
	.endm

vec_blob_start:
	/* IRQ slots are preemption traps, not guest faults. */
	hosted_vec 2
	hosted_vec 27
	hosted_vec 2
	hosted_vec 2
	hosted_vec 2
	hosted_vec 27
	hosted_vec 2
	hosted_vec 2
	hosted_vec 2
	hosted_vec 27
	hosted_vec 2
	hosted_vec 2
	hosted_vec 2
	hosted_vec 27
	hosted_vec 2
	hosted_vec 2
vec_blob_end:

/*
 * Full-guest forwarding vectors.  An exception enters one of these slots
 * under the loader-owned VBAR.  The slot saves the two scratch registers on
 * the active guest stack, loads the matching guest stub address, and branches
 * there; the stub restores both registers and enters the original vector.
 */
	.global fwd_vec_blob_start
	.global fwd_vec_blob_end

	.macro hosted_fwd_vec
	stp	x16, x17, [sp, #-16]!
	ldr	x16, 1f
	br	x16
	nop
	.balign 8
1:	.quad 0
	.space 0x80 - 24
	.endm

fwd_vec_blob_start:
	.rept 16
	hosted_fwd_vec
	.endr
fwd_vec_blob_end:

/*
 * Loader-owned physical IRQ entry.
 *
 * The VBAR IRQ slots branch here with the original x16/x17 saved at [sp].
 * x16 carries this stub's runtime address.  Save the complete guest register
 * frame on the guest kernel stack, call the shared switch with HOST_IRQ, then
 * restore the frame and ERET with I unmasked.  The switch return keeps I
 * masked for HOST_IRQ, so this save/restore path cannot be recursively
 * entered by another host IRQ.  Host IRQ service runs in the host world on
 * the host's own exception/DAIF state.
 */
	.equ IRQ_FRAME_SIZE, 0x100
	.equ IRQ_FRAME_X30, 0xe0
	.equ IRQ_FRAME_CALL, 0xe8
	.equ IRQ_FRAME_SPSR, 0xf0
	.equ IRQ_FRAME_ELR, 0xf8
	.equ IRQ_SLOT_X16, 0x100
	.equ IRQ_SLOT_X17, 0x108
	.equ IRQ_ORIG_SP, 0x110
	.equ HOSTED_IRQ_CALL, 27
	.equ HOSTED_PSR_I_BIT, 0x80
	.equ HOSTED_PSR_F_BIT, 0x40
	.equ HOSTED_PSR_A_BIT, 0x100

	.global irq_stub_blob_start
	.global irq_stub_blob_end
	.global irq_stub_call_ptr

irq_stub_blob_start:
	sub	sp, sp, #IRQ_FRAME_SIZE
	str	x30, [sp, #IRQ_FRAME_X30]
	/* x16 is this stub's runtime address, as loaded by the VBAR slot. */
	ldr	x17, [x16, #(irq_stub_call_ptr - irq_stub_blob_start)]
	str	x17, [sp, #IRQ_FRAME_CALL]
	stp	x0, x1, [sp, #0x00]
	stp	x2, x3, [sp, #0x10]
	stp	x4, x5, [sp, #0x20]
	stp	x6, x7, [sp, #0x30]
	stp	x8, x9, [sp, #0x40]
	stp	x10, x11, [sp, #0x50]
	stp	x12, x13, [sp, #0x60]
	stp	x14, x15, [sp, #0x70]
	stp	x18, x19, [sp, #0x80]
	stp	x20, x21, [sp, #0x90]
	stp	x22, x23, [sp, #0xa0]
	stp	x24, x25, [sp, #0xb0]
	stp	x26, x27, [sp, #0xc0]
	stp	x28, x29, [sp, #0xd0]

	mrs	x0, spsr_el1
	mrs	x1, elr_el1
	stp	x0, x1, [sp, #IRQ_FRAME_SPSR]

	mov	x0, #HOSTED_IRQ_CALL
	ldr	x1, [sp, #IRQ_FRAME_SPSR]
	ldr	x2, [sp, #IRQ_FRAME_ELR]
	mov	x3, #0x51a7
	ldr	x30, [sp, #IRQ_FRAME_CALL]
	blr	x30

	ldr	x1, [sp, #IRQ_FRAME_ELR]
	msr	elr_el1, x1
	ldr	x0, [sp, #IRQ_FRAME_SPSR]
	orr	x0, x0, #HOSTED_PSR_F_BIT
	orr	x0, x0, #HOSTED_PSR_A_BIT
	bic	x0, x0, #HOSTED_PSR_I_BIT
	msr	spsr_el1, x0

	ldp	x0, x1, [sp, #0x00]
	ldp	x2, x3, [sp, #0x10]
	ldp	x4, x5, [sp, #0x20]
	ldp	x6, x7, [sp, #0x30]
	ldp	x8, x9, [sp, #0x40]
	ldp	x10, x11, [sp, #0x50]
	ldp	x12, x13, [sp, #0x60]
	ldp	x14, x15, [sp, #0x70]
	ldp	x18, x19, [sp, #0x80]
	ldp	x20, x21, [sp, #0x90]
	ldp	x22, x23, [sp, #0xa0]
	ldp	x24, x25, [sp, #0xb0]
	ldp	x26, x27, [sp, #0xc0]
	ldp	x28, x29, [sp, #0xd0]
	ldr	x30, [sp, #IRQ_FRAME_X30]
	ldp	x16, x17, [sp, #IRQ_SLOT_X16]
	add	sp, sp, #IRQ_ORIG_SP
	isb
	eret

	.balign	8
irq_stub_call_ptr:
	.quad	0
	/* Fixed, non-sleeping second entry on the IRQ page. An IRQ taken
	 * between programming ELR and ERET would destroy the return frame.
	 * Keep the mask across RET and the last guest register loads only.
	 * The saved logical I bit never controls physical IRQ delivery.
	 */
	.org irq_stub_blob_start + HOSTED_RETURN_OFFSET
	.global hosted_return_gate
hosted_return_gate:
	bic	x22, x22, #HOSTED_PSR_I_BIT
	orr	x22, x22, #HOSTED_PSR_A_BIT
	orr	x22, x22, #HOSTED_PSR_F_BIT
	msr	daifset, #2
	msr	elr_el1, x21
	msr	spsr_el1, x22
	ret
irq_stub_blob_end:
