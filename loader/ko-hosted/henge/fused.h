/* SPDX-License-Identifier: GPL-2.0-only */
/* GKI's immutable text forms. The planner supplies one selection per run.
 * Only ordinary integer data and local vCPU fields are touched. No KVM
 * callback, guest branch target or guest pointer is a host code address. */
#ifndef HENGE_FUSED_H
#define HENGE_FUSED_H

#include "local.h"

#ifndef HENGE_NATIVE_A64
static inline void hv_add(struct hkvm_dbt_result *r, const struct dbt_op *op, bool flags)
{
	__u64 a = reg_read(r, op->rn);
	__u64 b = op->kind == OP_ARITH_IMM ? op->imm : reg_read(r, op->rm);
	bool sub = op->word & (1U << 30), wide = op->word >> 31;
	__u64 value;

	if (!flags) {
		value = sub ? a - b : a + b;
		value = wide ? value : (__u32)value;
	} else {
#if defined(__aarch64__)
		/* NZCV is caller-clobbered. Sample the flags of this operation
		 * immediately, without ever writing the physical interrupt mask. */
		__u64 nzcv;
#define HV_ADD_FLAGS(instr, reg) \
	__asm__(instr " %" reg "0, %" reg "2, %" reg "3\n\tmrs %1, nzcv" \
		: "=r"(value), "=r"(nzcv) : "r"(a), "r"(b) : "cc")
		if (wide) {
			if (sub)
				HV_ADD_FLAGS("subs", "x");
			else
				HV_ADD_FLAGS("adds", "x");
		} else {
			if (sub)
				HV_ADD_FLAGS("subs", "w");
			else
				HV_ADD_FLAGS("adds", "w");
		}
#undef HV_ADD_FLAGS
		r->nzcv = nzcv >> 28;
#else
		value = arithmetic(r, a, b, wide ? 64 : 32, sub, true);
#endif
	}
	reg_write(r, op->rd, value);
}

/* Both ALU choices are constants in each compiled pair. Preserve the
 * order of the two writes so every Rn/Rm/Ra alias sees the correct GPR,
 * including a 32-bit result consumed as 64 bits by the second op. */
static inline __attribute__((always_inline)) void hv_alu_op(struct hkvm_dbt_result *r,
							  const struct dbt_op *op, enum hv_alu kind)
{
	__u64 a = reg_read(r, op->rn), b, v;

	if (op->kind == OP_ARITH_IMM || op->kind == OP_LOGIC_IMM)
		b = op->imm;
	else
		b = reg_read(r, op->rm);
	switch (kind) {
	case HV_ADD: v = a + b; break;
	case HV_SUB: v = a - b; break;
	case HV_AND: v = a & b; break;
	case HV_ORR: v = a | b; break;
	case HV_EOR: v = a ^ b; break;
	case HV_MADD: v = reg_read(r, (op->word >> 10) & 31) + a * b; break;
	case HV_MSUB: v = reg_read(r, (op->word >> 10) & 31) - a * b; break;
	default: return;
	}
	reg_write(r, op->rd, op->word >> 31 ? v : (__u32)v);
}

/* A single dispatch per pair. No indirect calls or per-op callback table. */
#define HV_ALUS(M, a) M(a, HV_ADD) M(a, HV_SUB) M(a, HV_AND) M(a, HV_ORR) \
	M(a, HV_EOR) M(a, HV_MADD) M(a, HV_MSUB)
#define HV_ALU_PAIR(a, c) case HV_PAIR + (a) * HV_ALU_COUNT + (c): \
	hv_alu_op(r, op, a); hv_alu_op(r, op + 1, c); break;
#define HV_ALU_FLAGS(unused, a) case HV_ALU_FLAGS_BRANCH + (a): \
	hv_alu_op(r, op, a); goto flags_branch;

/* Forward only architecturally writable bits to a following MRS. */
static inline __u64 hv_store_field(struct dbt *d, const struct hv_patch *p, __u64 value)
{
	if (p->effect == HV_LOCAL_MASK_WRITE)
		value &= p->value;
	*hv_field(d, p) = value;
	return value;
}

static inline void hv_run_static(struct dbt *d, const struct dbt_block *b, unsigned int first)
{
	struct hkvm_dbt_result *r = d->r;
	const struct hv_run *run = &b->runs[first];
	const struct dbt_op *op = b->ops + first, *last = op + run->count - 1;
	__u64 v, next = r->pc + 4 * run->count;

	switch (run->shape) {
	case HV_CONST_READS:
		for (; op <= last; op++)
			reg_write(r, op->rd, op->patch.value);
		break;
	case HV_CLREX_BRANCH:
		d->exclusive_bytes = 0;
		next = guest_branch(r, last, next);
		break;
	case HV_FIELD_READS:
		for (; op <= last; op++)
			reg_write(r, op->rd, *hv_field(d, &op->patch));
		break;
	case HV_FIELD_WRITES:
		for (; op <= last; op++)
			hv_store_field(d, &op->patch, reg_read(r, op->rd));
		break;
	case HV_CONST: case HV_CONST_WRITE:
		v = b->literals[first / 2];
		r->x[op->rd] = v;
		if (run->shape == HV_CONST_WRITE)
			hv_store_field(d, &last->patch, v);
		break;
	case HV_WRITE_READ:
		v = reg_read(r, op->rd);
		v = hv_store_field(d, &op->patch, v);
		reg_write(r, last->rd, v);
		break;
	case HV_READ_WRITE:
		v = *hv_field(d, &op->patch);
		r->x[op->rd] = v;
		hv_store_field(d, &last->patch, v);
		break;
	case HV_READ_ADD:
		reg_write(r, op->rd, *hv_field(d, &op->patch));
		hv_add(r, last, false);
		break;
	case HV_ADD_WRITE:
		hv_add(r, op, false);
		hv_store_field(d, &last->patch, reg_read(r, last->rd));
		break;
	HV_ALUS(HV_ALU_PAIR, HV_ADD)
	HV_ALUS(HV_ALU_PAIR, HV_SUB)
	HV_ALUS(HV_ALU_PAIR, HV_AND)
	HV_ALUS(HV_ALU_PAIR, HV_ORR)
	HV_ALUS(HV_ALU_PAIR, HV_EOR)
	HV_ALUS(HV_ALU_PAIR, HV_MADD)
	HV_ALUS(HV_ALU_PAIR, HV_MSUB)
	HV_ALUS(HV_ALU_FLAGS, 0)
	case HV_FLAGS_BRANCH:
flags_branch:
		hv_add(r, last - 1, true);
		if (condition(last->word, r->nzcv))
			next = last->imm;
		break;
	case HV_BRANCH:
		hv_add(r, op, false);
		v = reg_read(r, last->rd);
		if (last->kind == OP_CB)
			v = !!(last->word >> 31 ? v : (__u32)v);
		else
			v = (v >> (((last->word >> 26) & 32) | ((last->word >> 19) & 31))) & 1;
		if (v == ((last->word >> 24) & 1))
			next = last->imm;
		break;
	}
	r->pc = next;
	r->fused_steps += run->count;
	r->fused_runs++;
}
#undef HV_ALUS
#undef HV_ALU_PAIR
#undef HV_ALU_FLAGS
#endif

static inline unsigned int hv_try_run(struct dbt *d, struct dbt_block *b, unsigned int first,
				      unsigned int remaining, unsigned int charged, __u64 stop)
{
	const struct hv_run *run = &b->runs[first];
	unsigned int n = run->count;

	if (!n || n > remaining || n > DBT_POLL_INTERVAL - (charged & DBT_POLL_MASK) ||
	    (stop && stop - d->r->pc <= hv_op_pc(b, first + n - 1) - d->r->pc) || !hv_permitted(d, run->access))
		return 0;
#ifdef HENGE_NATIVE_A64
	if (!hv_enter_native(d, b, first))
		return 0;
	d->r->generated_steps += n;
	d->r->generated_runs++;
#else
	hv_run_static(d, b, first);
#endif
	d->r->local_steps += run->locals;
	return n;
}
#endif
