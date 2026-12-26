/* SPDX-License-Identifier: GPL-2.0 */
/* Two CPUs execute the same three pages. X0=device, X1=CPU number,
 * X2=number of data pages, X3=address of first data page. */
.section .rodata,"a"
.balign 4
.global live_start, live_end, live_literal, live_a, live_b
live_start:
	adr x8, .Lwords
	mov w9, #0x207f
	movk w9, #0xd503, lsl #16  /* original WFI bytes */
	mov x12, #4096
.Lloop:
	ldr w5, [x8, xzr, lsl #2]
	cmp w5, w9
	b.ne .Lfail
	ldrsb x5, [x8, #3]
	cmn x5, #43
	b.ne .Lfail
	ldrsb w5, [x8, #3]
	cmn w5, #43
	b.ne .Lfail
	lsr x6, x5, #32
	cbnz x6, .Lfail
	ldr w5, [x8], #4
	cmp w5, w9
	b.ne .Lfail
	ldr w6, [x8, #-4]!
	cmp w6, w9
	b.ne .Lfail
	ldr x5, live_literal
	cmp x5, #91
	b.ne .Lfail
	subs x12, x12, #1
	b.ne .Lloop
	bl live_a
	bl live_b
	add x4, x10, x11
	str x4, [x0]              /* 42 + 43 */
	cbz x2, .Lready
.Lpin:
	ldr x4, [x3]
	add x3, x3, #4096
	subs x2, x2, #1
	b.ne .Lpin
.Lready:
	str x1, [x0, #8]          /* host edits all three pages */
	ldr x5, live_literal      /* the new DATA before the first IC */
	cmp x5, #92
	b.ne .Lfail
	cbnz x1, .Lread
	ic ialluis
	dsb ish
	isb
.Lread:
	bl live_a
	bl live_b
	add x4, x10, x11
	str x4, [x0, #16]         /* 44 + 45, both CPUs */
	mov x12, #256
.Lic:
	ic iallu
	dsb ish
	isb
	subs x12, x12, #1
	b.ne .Lic
	str x4, [x0, #24]
.Lfail:
	str x5, [x0, #32]
.Lwords:
	wfi
.balign 8
live_literal:
	.quad 91
.org live_start + 4096
live_a:
	mov x10, #42
	ret
.org live_start + 8192
live_b:
	mov x11, #43
	ret
live_end:
