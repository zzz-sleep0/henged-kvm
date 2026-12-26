/* SPDX-License-Identifier: GPL-2.0 */
/* One shared code page, different state on each CPU. Each iteration has six
 * full sysreg markers plus a vector-local TPIDR_EL1 read. Check each write
 * immediately and branch to a different device offset on any mismatch. */
.section .rodata,"a"
.balign 4
.global local_start, local_end
local_start:
	mrs x4, mpidr_el1
	cmp x4, x2
	b.ne 1f
	msr tpidr_el0, x1
	mrs x4, tpidr_el0
	cmp x4, x1
	b.ne 1f
	msr contextidr_el1, x1
	mrs x4, contextidr_el1
	cmp x4, x1
	b.ne 1f
	msr tpidr_el1, x1
	mrs x4, tpidr_el1
	cmp x4, x1
	b.ne 1f
	add x1, x1, #1
	subs x0, x0, #1
	b.ne local_start
	str x1, [x3]
1:
	str x4, [x3, #8]
local_end:
