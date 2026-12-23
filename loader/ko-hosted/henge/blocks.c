// SPDX-License-Identifier: GPL-2.0-only
/* Group only operations with no host fault, memory or event boundary
 * between them. A recheck or a branch is always the last instruction. */
#ifdef __KERNEL__
#include <linux/string.h>
#else
#include <string.h>
#endif
#include "../dbt-internal.h"

#if !defined(HENGE_REFERENCE) && !defined(HENGE_NATIVE_A64)
static bool read_field(const struct dbt_op *op)
{
	return op->kind == OP_LOCAL && op->patch.effect == HV_LOCAL_READ;
}

static bool write_field(const struct dbt_op *op)
{
	return op->kind == OP_LOCAL && (op->patch.effect == HV_LOCAL_WRITE ||
					op->patch.effect == HV_LOCAL_MASK_WRITE);
}

static bool plain_add(const struct dbt_op *op)
{
	return !(op->word & (1U << 29)) && (op->kind == OP_ARITH_IMM ||
	       (op->kind == OP_ARITH_REG && !(op->word & 0x00c0fc00)));
}

/* Non-faulting operations that do not consume or change NZCV. An
 * immediate, width and every register number remain data. The pair index
 * selects the two arithmetic operations together at translation time. */
static enum hv_alu alu(const struct dbt_op *op)
{
	__u32 w = op->word;
	unsigned int opc = (w >> 29) & 3;

	if (plain_add(op))
		return opc ? HV_SUB : HV_ADD;
	if (opc != 3 && (op->kind == OP_LOGIC_IMM ||
	    (op->kind == OP_LOGIC_REG && !(w & 0x00e0fc00))))
		return HV_AND + opc;
	if (op->kind == OP_MADD && !(w & (1U << 21)))
		return w & (1U << 15) ? HV_MSUB : HV_MADD;
	return HV_ALU_COUNT;
}

static bool flags_branch(const struct dbt_op *op)
{
	return op[1].kind == OP_COND && (op->word & (1U << 29)) &&
	       (op->kind == OP_ARITH_IMM ||
		(op->kind == OP_ARITH_REG && !(op->word & 0x00c0fc00)));
}

static __u64 width_mask(const struct dbt_op *op)
{
	return op->word >> 31 ? ~0ULL : 0xffffffffULL;
}

/* Materialize ADR[P], MOVZ/N and dependent MOVK, ADD/SUB immediates at
 * translation time. Original ops remain intact for precise single steps. */
static unsigned int fold(const struct dbt_op *op, unsigned int left, __u64 *literal)
{
	unsigned int i, rd = op->rd;
	__u64 v = op->imm;

	if (rd >= 31)
		return 0;
	if (op->kind == OP_WIDE) {
		unsigned int opc = (op->word >> 29) & 3;

		if (opc == 3)
			return 0;
		v = (opc ? v : ~v) & width_mask(op);
	} else if (op->kind != OP_ADDRESS) {
		return 0;
	}
	for (i = 1; i < left && op[i].rd == rd; i++) {
		__u32 w = op[i].word;

		if (op[i].kind == OP_WIDE && ((w >> 29) & 3) == 3) {
			v &= ~(65535ULL << (16 * ((w >> 21) & 3)));
			v |= op[i].imm;
		} else if (op[i].kind == OP_ARITH_IMM && op[i].rn == rd && !(w & (1U << 29))) {
			v += (w & (1U << 30)) ? -op[i].imm : op[i].imm;
		} else {
			break;
		}
		v &= width_mask(&op[i]);
	}
	*literal = v;
	return i;
}

static void plan_static(struct dbt_block *b, unsigned int first, struct hv_run *run)
{
	const struct dbt_op *op = b->ops + first;
	unsigned int left = b->count - first, n;
	enum hv_alu a, c;

	if (left < 2)
		return;
	n = fold(op, left, &b->literals[first / 2]);
	if (n && n < left && write_field(&op[n]) && op[n].rd == op->rd) {
		run->shape = HV_CONST_WRITE;
		run->count = n + 1;
	} else if (n >= 2) {
		run->shape = HV_CONST;
		run->count = n;
	} else if (read_field(op) && write_field(op + 1) && op->rd == op[1].rd && op->rd != 31) {
		run->shape = HV_READ_WRITE;
	} else if (write_field(op) && read_field(op + 1) && op->patch.offset == op[1].patch.offset) {
		run->shape = HV_WRITE_READ;
	} else if (read_field(op) && plain_add(op + 1)) {
		run->shape = HV_READ_ADD;
	} else if (plain_add(op) && write_field(op + 1)) {
		run->shape = HV_ADD_WRITE;
	} else if (op->kind == OP_LOCAL && op->patch.effect == HV_LOCAL_CONST) {
		for (n = 1; n < left && op[n].kind == OP_LOCAL &&
		     op[n].patch.effect == HV_LOCAL_CONST; n++)
			;
		if (n >= 2) {
			run->shape = HV_CONST_READS;
			run->count = n;
		}
	} else if (read_field(op) && read_field(op + 1)) {
		/* Same-direction context transfers share one permission check.
		 * Keep the specialized forwarding pairs above. */
		for (n = 2; n < left && read_field(op + n); n++)
			;
		run->shape = HV_FIELD_READS;
		run->count = n;
	} else if (write_field(op) && write_field(op + 1)) {
		for (n = 2; n < left && write_field(op + n); n++)
			;
		run->shape = HV_FIELD_WRITES;
		run->count = n;
	} else if (op->kind == OP_CLREX &&
		   (op[1].kind == OP_JUMP || op[1].kind == OP_INDIRECT)) {
		run->shape = HV_CLREX_BRANCH;
	} else if (flags_branch(op)) {
		run->shape = HV_FLAGS_BRANCH;
	} else if ((a = alu(op)) != HV_ALU_COUNT) {
		if (left >= 3 && flags_branch(op + 1)) {
			run->shape = HV_ALU_FLAGS_BRANCH + a;
			run->count = 3;
		} else if ((c = alu(op + 1)) != HV_ALU_COUNT) {
			run->shape = HV_PAIR + a * HV_ALU_COUNT + c;
		} else if (plain_add(op) && (op[1].kind == OP_CB || op[1].kind == OP_TB)) {
			run->shape = HV_BRANCH;
		}
	}
	if (run->shape && !run->count)
		run->count = 2;
}

#endif

#ifndef HENGE_REFERENCE
static bool can_emit(const struct dbt_op *op)
{
	switch (op->kind) {
	case OP_CLREX: case OP_LOCAL: case OP_RECHECK: case OP_ADDRESS: case OP_WIDE:
	case OP_ARITH_IMM: case OP_ARITH_REG: case OP_ARITH_EXT:
	case OP_LOGIC_IMM: case OP_LOGIC_REG: case OP_BITFIELD: case OP_SHIFT:
	case OP_MADD: case OP_DIVIDE: case OP_MUL_HIGH: case OP_UNARY:
	case OP_EXTRACT: case OP_CARRY: case OP_SELECT: case OP_COMPARE:
	case OP_JUMP: case OP_INDIRECT: case OP_COND: case OP_CB: case OP_TB:
		return true;
	case OP_NOP:
		return op->word == 0xd503201f;
	default:
		return false;
	}
}
#endif

/* Like Henge's is_fp_insn, but consider only closed, decoded forms and
 * include system register accesses. Unknown words remain unsupported. */
static bool needs_fp(const struct dbt_op *op)
{
	switch (op->kind) {
	case OP_LOCAL:
		return op->patch.access & HV_CHECK_FPEN;
	case OP_LOAD: case OP_STORE: case OP_LOAD_PAIR: case OP_STORE_PAIR: case OP_LITERAL:
		return op->word & (1U << 26);
	case OP_WIDEN: case OP_MODIFIED_IMM: case OP_FP_IMM: case OP_FP_COPY:
	case OP_CNT: case OP_ADDV: case OP_INS_ELEMENT: case OP_DUP_ELEMENT:
	case OP_VSHIFT: case OP_REV32: case OP_VADD: case OP_VSUB: case OP_NEON:
	case OP_SCALAR_FP: case OP_FMOV: case OP_CMEQ: case OP_ADDP: case OP_VECTOR:
	case OP_LANE: case OP_VECTOR_TRANSFER:
		return true;
	default:
		return false;
	}
}

#ifndef HENGE_REFERENCE
static void plan_access(const struct dbt_op *op, struct hv_run *run)
{
	unsigned int j;

	for (j = 0; j < run->count; j++) {
		if (op[j].kind != OP_LOCAL && op[j].kind != OP_RECHECK)
			continue;
		run->locals++;
		run->access |= op[j].patch.access;
	}
}
#endif

void hv_plan_block(struct dbt_block *b, bool emit)
{
	unsigned int i;

	_Static_assert(DBT_OPS <= 8 * sizeof(b->fp_ops), "FP permission mask");
	b->fp_ops = 0;
	for (i = 0; i < b->count; i++)
		if (needs_fp(&b->ops[i]))
			b->fp_ops |= 1U << i;
	memset(b->native, 0, sizeof(b->native));
	memset(b->runs, 0, sizeof(b->runs));
#ifdef HENGE_REFERENCE
	(void)emit;
#else
	/* A native span may cover any number of adjacent, closed operations.
	 * Always form it independently of the fallback implementation. */
	for (i = 0; emit && i < b->count; ) {
		struct hv_run *run = &b->native[i].run;

		while (i + run->count < b->count && can_emit(&b->ops[i + run->count]))
			run->count++;
		if (!run->count) {
			i++;
			continue;
		}
		run->shape = HV_GENERATED;
		plan_access(b->ops + i, run);
#ifdef HENGE_NATIVE_A64
		b->runs[i] = *run;
#endif
		i += run->count;
	}
#ifndef HENGE_NATIVE_A64
	for (i = 0; i < b->count; ) {
		struct hv_run *run = &b->runs[i];

		plan_static(b, i, run);
		plan_access(b->ops + i, run);
		i += run->count ? run->count : 1;
	}
#endif
#endif
}
