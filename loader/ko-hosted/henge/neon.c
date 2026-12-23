// SPDX-License-Identifier: GPL-2.0-only
/* Henge translate_copy with build-time immutable A64 text for GKI.
 * Fold out all vector register numbers. The instruction, including every
 * immediate bit, must be a member of the same set used by the backend. */
#include "../dbt-internal.h"
#include "neon.h"

__u32 hv_translate_neon(__u32 w)
{
	switch (w & ~0x1f03ffU) {
#define HV_TWO(v)
#define HV_THREE(v) case (v): return (v) | 0x50020;
#define HV_TABLE(v) HV_THREE(v)
#include "neon-ops.inc"
#undef HV_TWO
#undef HV_THREE
#undef HV_TABLE
	}
	switch (w & ~0x0f03ffU) {
#define HV_TWO(v)
#define HV_THREE(v)
#define HV_TABLE(v)
#define HV_HALF(v) case (v): return (v) | 0x50020;
#include "neon-ops.inc"
#undef HV_HALF
#undef HV_TWO
#undef HV_THREE
#undef HV_TABLE
	}
	switch (w & ~0x3ffU) {
#define HV_TWO(v) case (v): return (v) | 0x20;
#define HV_THREE(v)
#define HV_TABLE(v)
#include "neon-ops.inc"
#undef HV_TWO
#undef HV_THREE
#undef HV_TABLE
	}
	return 0;
}

#if HV_NATIVE_NEON
#ifdef __KERNEL__
#include <asm/neon.h>
#include <asm/simd.h>
#endif

/* q0 is the old destination, q1..q4 are the table (or q1 the first
 * operand), q5 the second operand. Read before write covers all aliases,
 * including table lists that wrap from v31 to v0. No SP, NZCV, FPCR or
 * FPSR effects. In a kernel C unit the compiler still uses GPRs only. */
#define BEGIN ".arch_extension simd\n\tldr q0, [%0]\n\tldr q1, [%1]\n\t"
#define SECOND "ldr q5, [%2]\n\t"
#define TABLE "ldr q2, [%4]\n\tldr q3, [%5]\n\tldr q4, [%6]\n\t"
#define END ".inst %c3\n\tstr q0, [%0]"
#define ARGS(v) "r"(dst), "r"(src), "r"(rhs), "i"(v)
#define CLOBBERS "memory", "v0", "v1", "v2", "v3", "v4", "v5"

unsigned int hv_neon_run(struct dbt *d, const struct dbt_op *op, unsigned int count)
{
	unsigned int i;

	if (!count || count > DBT_OPS)
		return 0;
#ifdef __KERNEL__
	if (!may_use_simd() || !cpu_has_neon())
		return 0;
	kernel_neon_begin();
#endif
	for (i = 0; i < count; i++, op++) {
		unsigned int n = op->rn;
		unsigned char *dst = d->vec[op->rd];
		const unsigned char *src = d->vec[n], *rhs = d->vec[op->rm];

		switch (op->imm) {
#define HV_HALF(v) HV_THREE(v)
#define HV_TWO(v) case ((v) | 0x20): \
	__asm__ volatile(BEGIN END :: ARGS((v) | 0x20) : CLOBBERS); break;
#define HV_THREE(v) case ((v) | 0x50020): \
	__asm__ volatile(BEGIN SECOND END :: ARGS((v) | 0x50020) : CLOBBERS); break;
#define HV_TABLE(v) case ((v) | 0x50020): \
	__asm__ volatile(BEGIN SECOND TABLE END :: ARGS((v) | 0x50020), \
		"r"(d->vec[(n + 1) & 31]), "r"(d->vec[(n + 2) & 31]), \
		"r"(d->vec[(n + 3) & 31]) : CLOBBERS); break;
#include "neon-ops.inc"
#undef HV_TWO
#undef HV_THREE
#undef HV_TABLE
#undef HV_HALF
		default: goto done;
		}
	}
done:
#ifdef __KERNEL__
	kernel_neon_end();
#endif
	return i;
}
#endif
