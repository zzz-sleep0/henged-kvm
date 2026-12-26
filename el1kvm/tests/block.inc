/* SPDX-License-Identifier: GPL-2.0 */
/* One split virtqueue, a three-descriptor VIRTIO_BLK_T_IN request, and
 * one read-only sector. The disk contents are generated outside the guest.
 * QEMU virt bus 0 has base 0x0a000000 and SPI 16 (GIC INTID 48).
 */
.section .rodata.sh_block,"a",%progbits
.balign 4
	movz x4, #0x0a00, lsl #16       /* virtio-mmio */
	movz x5, #0x4030, lsl #16       /* guest results */
	movz x6, #0x4020, lsl #16
	add x6, x6, #1, lsl #12         /* descriptor table at 0x40201000 */
	movz x9, #0x0800, lsl #16       /* GICD */
	movz x10, #0x0801, lsl #16      /* GICC */
	msr daifset, #2
	movz w7, #1
	str w7, [x9, #0x830]            /* target CPU0 */
	movz w7, #2
	str w7, [x9, #0xc0c]            /* SPI 16, edge triggered */
	movz w7, #1, lsl #16
	str w7, [x9, #0x104]            /* enable interrupt 48 */
	movz w7, #0xff
	str w7, [x10, #4]
	movz w7, #1
	str w7, [x9]
	str w7, [x10]

	ldr w7, [x4]
	str x7, [x5]
	ldr w7, [x4, #4]
	str x7, [x5, #8]
	cmp w7, #2                       /* modern transport */
	b.ne .Lblock_bad
	ldr w7, [x4, #8]
	str x7, [x5, #16]
	cmp w7, #2                       /* virtio-blk */
	b.ne .Lblock_bad
	str wzr, [x4, #0x70]
	ldr w7, [x4, #0x70]
	cbnz w7, .Lblock_bad
	movz w7, #1
	str w7, [x4, #0x70]             /* ACKNOWLEDGE */
	movz w7, #3
	str w7, [x4, #0x70]             /* DRIVER */
	str wzr, [x4, #0x14]
	ldr w7, [x4, #0x10]
	tbz w7, #5, .Lblock_bad          /* VIRTIO_BLK_F_RO */
	str wzr, [x4, #0x24]
	movz w7, #32
	str w7, [x4, #0x20]
	movz w8, #1
	str w8, [x4, #0x14]
	ldr w7, [x4, #0x10]
	tbz w7, #0, .Lblock_bad          /* VIRTIO_F_VERSION_1 */
	str w8, [x4, #0x24]
	str w8, [x4, #0x20]
	movz w7, #11
	str w7, [x4, #0x70]             /* FEATURES_OK */
	ldr w7, [x4, #0x70]
	tbz w7, #3, .Lblock_bad
	ldr w7, [x4, #0x100]            /* capacity in 512-byte sectors */
	str x7, [x5, #24]
	str wzr, [x4, #0x30]            /* QueueSel = 0 */
	ldr w7, [x4, #0x44]
	cbnz w7, .Lblock_bad
	ldr w7, [x4, #0x34]
	cmp w7, #8
	b.lo .Lblock_bad
	movz w7, #8
	str w7, [x4, #0x38]
	str w6, [x4, #0x80]
	str wzr, [x4, #0x84]
	add w7, w6, #0x200
	str w7, [x4, #0x90]
	str wzr, [x4, #0x94]
	add w7, w6, #0x400
	str w7, [x4, #0xa0]
	str wzr, [x4, #0xa4]
	str w8, [x4, #0x44]             /* QueueReady */
	movz w7, #15
	str w7, [x4, #0x70]             /* DRIVER_OK */
	dsb sy
	strh w8, [x6, #0x202]           /* publish avail.idx after descriptors */
	dsb sy
	str wzr, [x4, #0x50]            /* notify queue 0 */
	wfi                              /* masked IRQ wakes without vectoring */
	ldr w7, [x10, #12]
	str x7, [x5, #32]
	ldr w8, [x4, #0x60]
	str x8, [x5, #40]
	str w8, [x4, #0x64]             /* InterruptACK */
	str w7, [x10, #16]              /* GICC_EOIR */
	dsb sy
	ldrh w7, [x6, #0x402]
	str x7, [x5, #48]
	ldrb w7, [x6, #0x620]
	str x7, [x5, #56]
	b .Lblock_off
.Lblock_bad:
	movz w7, #0xff
	str x7, [x5, #56]
.Lblock_off:
	movz w0, #0x8400, lsl #16
	add w0, w0, #8
	hvc #0
	.word 0

	.org 0x1000                      /* struct vring_desc[8] */
	.quad 0x40201600
	.word 16
	.hword 1, 1                      /* out header, NEXT */
	.quad 0x40201800
	.word 512
	.hword 3, 2                      /* in data, WRITE | NEXT */
	.quad 0x40201620
	.word 1
	.hword 2, 0                      /* in status, WRITE */
	.org 0x1200
	.hword 0, 0, 0                   /* avail.flags, idx, ring[0] */
	.org 0x1400
	.hword 0, 0                      /* used.flags, idx */
	.org 0x1600
	.word 0, 0                       /* VIRTIO_BLK_T_IN, reserved */
	.quad 3                          /* read sector 3 */
	.org 0x1620
	.byte 0xff                       /* status must change to OK */
	.org 0x1800
	.zero 512
