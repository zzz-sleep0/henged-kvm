/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef HENGE_BLOCKS_H
#define HENGE_BLOCKS_H

#include <linux/types.h>

#define VIRTUAL_SP 32U

/* The second decoder assigns a closed operation before planning any native run. */
enum op_kind {
	OP_WIDEN, OP_MODIFIED_IMM, OP_FP_IMM, OP_FP_COPY, OP_CNT, OP_ADDV,
	OP_INS_ELEMENT, OP_DUP_ELEMENT, OP_VSHIFT, OP_REV32, OP_VADD, OP_VSUB,
	OP_NEON, OP_CLREX, OP_LOCAL, OP_NOP, OP_SCALAR_FP, OP_FMOV, OP_CMEQ, OP_ADDP, OP_VECTOR, OP_LANE,
	OP_ADDRESS, OP_WIDE, OP_ARITH_IMM, OP_ARITH_REG, OP_ARITH_EXT,
	OP_LOGIC_IMM, OP_LOGIC_REG, OP_BITFIELD, OP_SHIFT, OP_MADD,
	OP_DIVIDE, OP_MUL_HIGH, OP_UNARY, OP_EXTRACT, OP_CARRY,
	OP_SELECT, OP_COMPARE, OP_LOAD, OP_LITERAL, OP_LOAD_PAIR,
	/* Block terminators except returning SMCCC calls on the bus. */
	OP_STORE, OP_STORE_PAIR, OP_VECTOR_TRANSFER, OP_ZERO, OP_ATOMIC,
	OP_JUMP, OP_INDIRECT, OP_COND, OP_CB, OP_TB,
	OP_SYSREG, OP_RECHECK, OP_TLBI, OP_ERET, OP_EXIT,
};

struct dbt;
struct dbt_block;
struct dbt_op;

/* Immutable text specializations. No guest word supplies a code address. */
enum hv_alu {
	HV_ADD, HV_SUB, HV_AND, HV_ORR, HV_EOR, HV_MADD, HV_MSUB, HV_ALU_COUNT,
};

enum hv_shape {
	HV_NONE, HV_CONST_READS, HV_CLREX_BRANCH, HV_FIELD_READS, HV_FIELD_WRITES, HV_CONST, HV_CONST_WRITE, HV_READ_WRITE, HV_WRITE_READ,
	HV_READ_ADD, HV_ADD_WRITE, HV_FLAGS_BRANCH, HV_BRANCH, HV_GENERATED,
	HV_ALU_FLAGS_BRANCH,
	HV_PAIR = HV_ALU_FLAGS_BRANCH + HV_ALU_COUNT,
	HV_PAIR_END = HV_PAIR + HV_ALU_COUNT * HV_ALU_COUNT,
};

_Static_assert(HV_PAIR_END <= 256, "run shape must fit in u8");

/* Only the first instruction of a run has a plan. An interior stop, a
 * pending yield or changed privilege resumes at the exact guest operation. */
struct hv_run {
	__u8 count, shape, access, locals;
};

void hv_plan_block(struct dbt_block *b, bool emit);

#ifdef HENGE_NATIVE_A64
#if !defined(__aarch64__) || defined(__KERNEL__)
#error The POSIX W^X publisher requires AArch64 userspace
#endif
bool hv_enter_native(struct dbt *d, struct dbt_block *b, unsigned int first);
#endif
#endif
