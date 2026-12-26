/* SPDX-License-Identifier: GPL-2.0 */
/* Test data for instructions commonly emitted by the freestanding build. */
.section .rodata.sh_compiler,"a",%progbits
.balign 8
.global sh_control, sh_address, sh_index
.type sh_control, %object
sh_control:
	adr x30, 1f
	blr x30                    /* branch must read X30 before updating it */
	b 2f
1:	mov x20, x30
	ret
2:	adr x21, 1b
	adr x22, 3f
	br x22
	.word 0
3:	movn x0, #0x1234, lsl #48
	movk x0, #0x4321, lsl #16
	movn w1, #0x2345
	movk w1, #0x8765, lsl #16
	rev w2, w1
	rev x3, x0
	cmp w1, w1
	ccmp x0, x0, #0, eq
	mrs x4, NZCV
	ccmn w1, #31, #9, ne
	mrs x5, NZCV
	csinv w6, w1, w2, eq
	csneg x7, x1, x2, eq
	csinc w8, w2, w1, eq
	csel x9, x0, x2, ne
	ccmn w1, #31, #0, ne
	mrs x10, NZCV
	ands w11, w1, w2
	mrs x12, NZCV
	eor x13, x1, x2
	orr w14, w2, w1
	and x15, x1, x2
	ands xzr, xzr, #0xff00ff00ff00ff00
	mrs x16, NZCV
	orr sp, xzr, #0xaaaaaaaaaaaaaaaa
	mrs x17, CurrentEL
	mrs x18, DAIF
	wfi
.size sh_control, . - sh_control
.type sh_address, %object
.balign 8
sh_address:
	b 2f
	nop
1:	.quad 0x89abcdef12345678
2:	ldr x0, 1b
	ldr w2, 3f
	str x0, [x1, #-8]!
	ldr x3, [x1], #8
	stur w2, [x1, #-4]
	ldur w4, [x1, #-4]
	strh w0, [x1, w5, uxtw #1]
	ldrh w6, [x1, x7]
	strb w2, [x1, x7]
	ldrb w8, [x1, w5, uxtw]
	stp w0, w2, [x1, #12]!
	ldp w9, w10, [x1], #-12
	stp x0, x3, [x1, #24]
	ldp x11, x12, [x1, #24]
	wfi
3:	.word 0xfeedbeef
.size sh_address, . - sh_address
.type sh_index, %object
sh_index:
	ldr x2, [x1], #8
	str x0, [x1, #-8]!
	ldp x2, x3, [x1], #16
	stp x0, x3, [x1], #16
	ldp w2, w3, [x1], #8
	stp w0, w3, [x1], #8
	mrs x2, CurrentEL
	mrs x2, DAIF
	msr DAIF, x0
	msr NZCV, x0
	mrs x2, NZCV
	add x2, x1, w0, uxtw #4
	add w2, w1, w0, uxtw #1
.size sh_index, . - sh_index
