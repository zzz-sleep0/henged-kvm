/* SPDX-License-Identifier: GPL-2.0-only */
/* Standard Linux AArch64 PID 1. No host ABI, libc or guest kernel patches. */
.global _start
.text
_start:
	mov x8, #172                /* getpid */
	svc #0
	cmp x0, #1
	b.ne failed
	mov x0, #-100               /* openat(AT_FDCWD, ...) */
	adr x1, console
	mov x2, #1                  /* O_WRONLY */
	mov x3, #0
	mov x8, #56
	svc #0
	tbnz x0, #63, failed
	mov x19, x0
	sub sp, sp, #512
	mov x0, sp
	mov x8, #160                /* uname */
	svc #0
	cbnz x0, failed
	ldrb w2, [sp]
	cmp w2, #'L'
	b.ne failed
	mov x0, x19
	adr x1, message
	adr x2, endmessage
	sub x2, x2, x1
	mov x20, x2
	mov x8, #64                 /* write */
	svc #0
	cmp x0, x20
	b.ne failed
	mov w0, #0xdead
	movk w0, #0xfee1, lsl #16
	mov w1, #0x1969
	movk w1, #0x2812, lsl #16
	mov w2, #0xfedc
	movk w2, #0x4321, lsl #16
	mov x3, #0
	mov x8, #142                /* reboot(POWER_OFF) */
	svc #0
failed:
	mov x0, #1
	mov x8, #93                 /* explicit failure if init exits */
	svc #0
	b failed
console:
	.asciz "/dev/ttyAMA0"
message:
	.ascii "HENGE: PID 1 Linux syscalls OK\n"
endmessage:
