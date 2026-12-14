/* guest exception vectors: 16 slots x 128 bytes, copied to shared page +0x800 */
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
