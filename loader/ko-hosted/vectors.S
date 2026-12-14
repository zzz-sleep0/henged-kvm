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
	hosted_vec 0x1000
	hosted_vec 2
	hosted_vec 2
	hosted_vec 2
	hosted_vec 0x1000
	hosted_vec 2
	hosted_vec 2
	hosted_vec 2
	hosted_vec 0x1000
	hosted_vec 2
	hosted_vec 2
	hosted_vec 2
	hosted_vec 0x1000
	hosted_vec 2
	hosted_vec 2
vec_blob_end:
