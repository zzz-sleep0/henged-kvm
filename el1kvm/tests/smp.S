/* SPDX-License-Identifier: GPL-2.0 */
/* QEMU virt, entry 0x40200000. Each CPU owns a 64-byte record in RAM.
 * The host checks these records independently of the KVM statistics. */
#if SH_HIGHMEM
#define DATA_A 0x100400000
#define DATA_B 0x100600000
#else
#define DATA_A 0x40400000
#define DATA_B 0x40600000
#endif
.text
.macro psci fn
	movz w0, #0xc400, lsl #16
	add w0, w0, #\fn
	hvc #0
.endm
.macro publish off
	add x9, x19, #\off
	mov x10, #1
	stlr x10, [x9]
.endm
.macro await off
	add x9, x19, #\off
1:	ldar x10, [x9]
	cbz x10, 1b
.endm
	mov x19, #0x40300000
	ldr x12, .Ldata_a
	mov x13, #0x1111
	str x13, [x12]
	ldr x12, .Ldata_b
	mov x13, #0x2222
	str x13, [x12]
	dsb ish
	mov x20, #1
.Lstart:
	mov x1, x20
	mov x2, #0
	psci 4                         /* AFFINITY_INFO */
	cmp x0, #1
	b.ne .Lfail
	mov x1, x20
	adr x2, .Lwork
	mov x3, #0xcafe0000
	add x3, x3, x20
	psci 3                         /* CPU_ON */
	cbnz x0, .Lfail
	add x20, x20, #1
	cmp x20, #NCPU
	b.lo .Lstart
	mov x0, #0
.Lwork:
	mov x19, #0x40300000
	mrs x7, mpidr_el1
	and x20, x7, #255
	add x21, x19, x20, lsl #6
	stp x7, x0, [x21]
	msr tpidr_el1, x7
#if SH_HIGHMEM
	ldr x22, .Lshared
#else
	add x22, x19, #0x400
#endif
	add x9, x21, #48
	mov x10, #1
	stlr x10, [x9]
	cbnz x20, .Lbarrier
	mov x8, #NCPU
	add x9, x19, #48
.Lcheck:
	ldar x10, [x9]
	cbz x10, .Lcheck
	add x9, x9, #64
	subs x8, x8, #1
	b.ne .Lcheck
	publish 0x408
.Lbarrier:
	await 0x408
	/* All cores contend on a normal shared cache line in real EL1. */
	mov x8, #ROUNDS
.Lincrement:
	ldaxr x9, [x22]
	add x9, x9, #1
	stlxr w10, x9, [x22]
	cbnz w10, .Lincrement
	subs x8, x8, #1
	b.ne .Lincrement
	mrs x7, tpidr_el1
	str x7, [x21, #16]
	add x9, x21, #24
	mov x10, #1
	stlr x10, [x9]
	cbz x20, .Lprimary
	cmp x20, #1
	b.ne .Lpark

	/* CPU1 caches a VA and executes a function on a separate page. */
	mov x12, #0x40200000
	add x12, x12, #1, lsl #12
	msr ttbr0_el1, x12
	ldr x12, .Ltcr
	msr tcr_el1, x12
	mov x12, #255
	msr mair_el1, x12
	isb
	mrs x12, sctlr_el1
	orr x12, x12, #1
	msr sctlr_el1, x12
	isb
	mov x13, #0x60000000
	ldr x12, [x13]
	bl .Lpatch
	add x23, x19, #0x200
	stp x12, x14, [x23]
	publish 0x410
	await 0x418
	isb
	ldr x12, [x13]
	bl .Lpatch
	stp x12, x14, [x23, #16]

	/* Only the second CPU enables its GIC interface and waits for SGI 3. */
	adr x10, .Lvectors
	msr vbar_el1, x10
	isb
	mov x6, #0x08010000
	mov w7, #255
	str w7, [x6, #4]
	mov w7, #1
	str w7, [x6]
	publish 0x420
	wfi
	msr daifclr, #2
	isb
	ldr x8, [x21, #32]
	cmp x8, #3
	b.ne .Lfail
	movz w0, #0x8400, lsl #16
	add w0, w0, #2                /* CPU_OFF */
	hvc #0
	b .Lfail
.Lrestart:
	mov x19, #0x40300000
	mrs x8, sctlr_el1
	tbnz x8, #0, .Lfail
	mrs x8, tpidr_el1
	cbnz x8, .Lfail
	add x9, x19, #104
	stlr x0, [x9]
.Lpark:
	wfi
	b .Lpark

.Lprimary:
	mov x8, #NCPU
	add x9, x19, #24
.Lready:
	ldar x10, [x9]
	cbz x10, .Lready
	add x9, x9, #64
	subs x8, x8, #1
	b.ne .Lready
#if SH_HIGHMEM
	/* Publish a low copy only after every vCPU has finished. The host
	 * also reads the actual last page via QMP. */
	ldr x8, [x22]
	str x8, [x19, #0x400]
#endif
	await 0x410
	/* Break before make. CPU1 must discard both its hardware mapping
	 * and its software walk cache before re-reading the alias. */
	adr x11, .Lalias
	str xzr, [x11]
	dsb ishst
	mov x12, #0x60000
	tlbi vaae1is, x12
	dsb ish
	ldr x12, .Ldata_b
	add x12, x12, #0x701
	str x12, [x11]
	dsb ishst
	adr x11, .Lpatch
	ldr w12, .Lreplacement
	str w12, [x11]
	dc cvau, x11
	dsb ish
	ic ivau, x11
	dsb ish
	publish 0x418
	await 0x420
	mov x5, #0x08000000
	mov w7, #1
	str w7, [x5]
	mov w7, #0x20000
	add w7, w7, #3
	str w7, [x5, #0xf00]
.Lwait_off:
	mov x1, #1
	mov x2, #0
	psci 4
	cbz x0, .Lwait_off
	cmp x0, #1
	b.ne .Lfail
	mov x1, #1
	adr x2, .Lrestart
	mov x3, #0xabcd
	psci 3
	cbnz x0, .Lfail
	await 104
	b .Lshutdown
.Lfail:
	publish 0x428
.Lshutdown:
	movz w0, #0x8400, lsl #16
	add w0, w0, #8
	hvc #0
	b .Lpark
.Lreplacement:
	mov x14, #43
.balign 8
.Ldata_a:
	.quad DATA_A
.Ldata_b:
	.quad DATA_B
#if SH_HIGHMEM
.Lshared:
	.quad 0x13ffff000                /* last page of 4 GiB virt RAM */
#endif
.Ltcr:
	.quad 0x280993519
.org 0x800
.Lvectors:
.org 0xa80
	ldr w8, [x6, #12]
	str w8, [x6, #16]
	str x8, [x21, #32]
	eret
.org 0x1000
	.quad 0x405, 0x40202003
.org 0x2008
	.quad 0x40200701
.org 0x2800
.Lalias:
	.quad DATA_A + 0x701
.org 0x3000
.Lpatch:
	mov x14, #42
	ret
