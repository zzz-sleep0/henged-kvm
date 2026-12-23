// SPDX-License-Identifier: GPL-2.0-only
/* Henge translate_one and bounded block formation. See UPSTREAM. All
 * candidate COPY words go through the same closed A64 decoder as the
 * reference engine. An operation that might change the execution context
 * ends the block before another word can use the old one. */
#include "../dbt-internal.h"
#include "classify.h"
#include "operands.h"
#include "neon.h"
#include "a64.h"

/* DecodeBitMasks for logical immediates. An empty mask is never valid. */
static __u64 logical_mask(__u32 w, unsigned int width)
{
	unsigned int s = (w >> 10) & 63, n = (w >> 22) & 1;
	unsigned int pattern = (n << 6) | (63 - s), len = 1;
	__u64 v;

	while (pattern >>= 1)
		len <<= 1;
	if (len < 2 || len > width || (s & (len - 1)) == len - 1)
		return 0;
	v = shift_bits(ones((s & (len - 1)) + 1), 3, w >> 16, len);
	for (; len < width; len <<= 1)
		v |= v << len;
	return v;
}

static unsigned int decode_system(__u32 w, struct dbt_op *op)
{
	switch (w) {
	case 0xd503203f: /* YIELD */
	case 0xd503229f: /* CSDB */
	case 0xd503201f: /* NOP */
	/* The virtual ID registers advertise no PAuth. These instructions
	 * occupy HINT space on that profile. Other encodings still exit. */
	case 0xd50320ff: /* XPACLRI */
	case 0xd503233f: case 0xd503237f: case 0xd50323bf: case 0xd50323ff:
	case 0xd503241f: case 0xd503245f: case 0xd503249f: case 0xd50324df: /* BTI */
	case 0xd5033fdf: /* ISB */
	case 0xd508711f: /* IC IALLUIS */
	case 0xd508751f: /* IC IALLU, stores already invalidate translations */
		return OP_NOP;
	case 0xd508831f: case 0xd508871f: return OP_TLBI; /* VMALLE1[IS] */
	case 0xd503207f: op->imm = HKVM_DBT_WFI; return OP_EXIT;
	case 0xd503205f: op->imm = HKVM_DBT_WFE; return OP_EXIT;
	case 0xd69f03e0: return OP_ERET;
	}
	/* There is no host cache operation for private, coherent byte RAM. */
	switch (w & ~31U) {
	case 0xd50b7420: return OP_ZERO; /* DC ZVA */
	case 0xd5088320: case 0xd5088720: /* TLBI VAE1[IS] */
	case 0xd5088340: case 0xd5088740: /* TLBI ASIDE1[IS] */
	case 0xd5088360: case 0xd5088760: /* TLBI VAAE1[IS] */
	case 0xd50883a0: case 0xd50887a0: /* TLBI VALE1[IS] */
	case 0xd50883e0: case 0xd50887e0: /* TLBI VAALE1[IS] */
		return OP_TLBI;
	case 0xd5087620: /* DC IVAC */
	case 0xd50b7e20: /* DC CIVAC */
	case 0xd50b7a20: /* DC CVAC */
	case 0xd50b7b20: /* DC CVAU */
	case 0xd50b7520: /* IC IVAU */
		return OP_NOP;
	}
	/* DSB and DMB domains all serialize the same single vCPU and
	 * synchronous MMIO. Exclude SSBB/PSSBB and reserved encodings. */
	if ((w & 0xfffff0df) == 0xd503309f && (w & 0x300))
		return OP_NOP;
	if ((w & 0xfffff0ff) == 0xd503305f)
		return OP_CLREX;
	if ((w & 0xffd00000) == 0xd5100000) /* MRS/MSR, checked again by key */
		return OP_SYSREG;
	switch (w & 0xffe0001f) {
	case 0xd4000001: op->imm = HKVM_DBT_SVC; break;
	case 0xd4000002: op->imm = HKVM_DBT_HVC; break;
	case 0xd4000003: op->imm = HKVM_DBT_SMC; break;
	case 0xd4200000: op->imm = HKVM_DBT_BRK; break;
	default: op->imm = HKVM_DBT_UNSUPPORTED; break;
	}
	return OP_EXIT;
}

/* Decode AdvSIMD modified immediates once per block. A 64-bit pattern
 * is repeated for Q=1. Integer bit operations preserve the host FP state. */
static __u64 expand_fp(unsigned int imm, unsigned int bits)
{
	unsigned int frac = bits == 32 ? 23 : 52;
	unsigned int bias = bits == 32 ? 127 : 1023;
	unsigned int exponent = bias + ((imm & 64) ? -3 : 1) + ((imm >> 4) & 3);

	return ((__u64)(imm >> 7) << (bits - 1)) | ((__u64)exponent << frac) |
	       ((__u64)(imm & 15) << (frac - 4));
}

static __u64 modified_imm(__u32 w)
{
	unsigned int mode = (w >> 12) & 15;
	unsigned int imm = (((w >> 16) & 7) << 5) | ((w >> 5) & 31);
	bool op = w & (1U << 29);
	__u64 v = 0;
	unsigned int i;

	if (mode == 15) {
		if (op)
			return expand_fp(imm, 64);
		v = expand_fp(imm, 32);
		return (v << 32) | v;
	}
	if (mode == 14) {
		if (!op)
			return imm * 0x0101010101010101ULL;
		for (i = 0; i < 8; i++)
			if (imm & (1U << i))
				v |= 255ULL << (8 * i);
		return v;
	}
	if (mode < 8)
		v = (__u64)imm << ((mode >> 1) * 8);
	else if (mode < 12) {
		v = (__u64)imm << ((mode & 2) * 4);
		v |= v << 16;
	} else {
		unsigned int shift = (mode - 11) * 8;

		v = ((__u64)imm << shift) | ones(shift);
	}
	v |= v << 32;
	return op ? ~v : v;
}

static unsigned int lower(__u32 w, __u64 pc, struct dbt_op *op)
{
	unsigned int width = w >> 31 ? 64 : 32;
	unsigned int opc = (w >> 29) & 3;
	unsigned int amount = (w >> 10) & 63;
	__u64 delta;

	if ((w & 0x1f000000) == 0x10000000) { /* ADR, ADRP */
		delta = sign_extend_bits(((w >> 3) & 0x1ffffc) | opc, 21);
		op->imm = w >> 31 ? (pc & ~4095ULL) + (delta << 12) : pc + delta;
		return OP_ADDRESS;
	}
	if ((w & 0x1f800000) == 0x12800000 && opc != 1 &&
	    (width == 64 || !(w & (1U << 22)))) {
		op->imm = (__u64)((w >> 5) & 65535) << (((w >> 21) & 3) * 16);
		return OP_WIDE;
	}
	if ((w & 0x1f800000) == 0x11000000) {
		op->imm = ((w >> 10) & 4095) << ((w & (1U << 22)) ? 12 : 0);
		return OP_ARITH_IMM;
	}
	if ((w & 0x1f200000) == 0x0b000000 && ((w >> 22) & 3) != 3 && amount < width)
		return OP_ARITH_REG;
	if ((w & 0x1fe00000) == 0x0b200000 && ((w >> 10) & 7) <= 4)
		return OP_ARITH_EXT;
	if ((w & 0x7fff0000) == 0x5ac00000 && amount <= 5 && (width == 64 || amount != 3))
		return OP_UNARY;
	if ((w & 0x7fa00000) == 0x13800000 && ((w >> 22) & 1) == (w >> 31) && amount < width)
		return OP_EXTRACT;
	if ((w & 0x1f800000) == 0x12000000) {
		op->imm = logical_mask(w, width);
		if (op->imm)
			return OP_LOGIC_IMM;
	}
	if ((w & 0x1f000000) == 0x0a000000 && amount < width)
		return OP_LOGIC_REG;
	if ((w & 0x1f800000) == 0x13000000 && opc != 3 &&
	    ((w >> 22) & 1) == (w >> 31) && amount < width && ((w >> 16) & 63) < width)
		return OP_BITFIELD;
	if ((w & 0xff60fc00) == 0x9b407c00)
		return OP_MUL_HIGH;
	if ((w & 0x7fe0f800) == 0x1ac00800)
		return OP_DIVIDE;
	if ((w & 0x7fe0f000) == 0x1ac02000)
		return OP_SHIFT;
	if ((w & 0x7fe00000) == 0x1b000000 || (w & 0xff600000) == 0x9b200000)
		return OP_MADD;
	if ((w & 0x1fe0fc00) == 0x1a000000)
		return OP_CARRY;
	if ((w & 0x3fe00800) == 0x1a800000)
		return OP_SELECT;
	if ((w & 0x3fe00410) == 0x3a400000)
		return OP_COMPARE;
	if ((w & 0x3f207c00) == 0x08007c00 || (w & 0xbfa00000) == 0x88200000) {
		unsigned int rt2 = (w >> 10) & 31;
		bool pair = w & (1U << 21);
		bool ordered = w & (1U << 23), load = w & (1U << 22);

		if (pair && (load ? rt2 == op->rd : rt2 == op->rm))
			goto unsupported;
		if ((ordered && !(w & (1U << 15))) || ((load || ordered) && op->rm != 31))
			goto unsupported;
		if (!load && !ordered && (op->rm == op->rd || (op->rn != 31 && op->rn == op->rm)))
			goto unsupported;
		return OP_ATOMIC;
	}
	if ((w & 0x1f000000) == 0x1e000000) {
		op->imm = dbt_fp_decode(w);
		if (op->imm)
			return OP_SCALAR_FP;
	}
	if ((w & 0xfffefc00) == 0x9eae0000) { /* FMOV Xn <-> Vd.D[1] */
		op->imm = 8;
		return OP_FMOV;
	}
	if ((w & 0xfffefc00) == 0x9e660000 || (w & 0xfffefc00) == 0x1e260000)
		return OP_FMOV; /* GPR <-> D or S */
	if ((w & 0xbfe0fc00) == 0x0e003c00 || /* UMOV */
	    (w & 0xbfe0fc00) == 0x0e002c00 || /* SMOV */
	    (w & 0xffe0fc00) == 0x4e001c00) { /* INS (general) */
		unsigned int imm5 = (w >> 16) & 31, elem = imm5 & -imm5;
		unsigned int type = (w >> 12) & 3;
		bool x = w & (1U << 30);

		if (!elem || elem > 8 || (type == 3 && ((elem == 8) != x)) ||
		    (type == 2 && elem >= (x ? 8U : 4U)))
			goto unsupported;
		op->imm = elem;
		return OP_LANE;
	}
	if ((w & 0xffe08400) == 0x6e000400 || /* INS (element) */
	    (w & 0xbfe0fc00) == 0x0e000400) { /* DUP (element) */
		unsigned int imm5 = (w >> 16) & 31, elem = imm5 & -imm5;

		if (!elem || elem > (w & (1U << 30) ? 8U : 4U))
			goto unsupported;
		op->imm = elem;
		return w & (1U << 29) ? OP_INS_ELEMENT : OP_DUP_ELEMENT;
	}
	if ((w & 0xbfe0fc00) == 0x0e000c00) { /* DUP (general) */
		unsigned int size = (w >> 16) & 31;

		if (!size || (size & (size - 1)) || size > (w & (1U << 30) ? 8U : 4U))
			goto unsupported;
		op->imm = size;
		return OP_VECTOR;
	}
	/* immh == 0 belongs to the modified-immediate group below. */
	if ((w & 0x00780000) &&
	    ((w & 0xbf80fc00) == 0x2f000400 || /* USHR (vector) */
	     (w & 0xbf80fc00) == 0x0f005400 || /* SHL (vector) */
	     (w & 0xffc0fc00) == 0x7f400400)) { /* USHR Dd, Dn, #imm */
		unsigned int imm = (w >> 16) & 127;

		if (imm >= 64 && !(w & (1U << 30)))
			goto unsupported;
		op->imm = 1U << (28 - __builtin_clz(imm));
		return OP_VSHIFT;
	}
	if ((w & 0xbfbffc00) == 0x2e200800) { /* REV32, bytes or halfwords */
		op->imm = 1U << ((w >> 22) & 1);
		return OP_REV32;
	}
	if ((w & 0x9f20fc00) == 0x0e208400 || /* ADD, SUB (vector) */
	    (w & 0xbf20fc00) == 0x2e208c00 || /* CMEQ */
	    (w & 0xbf20fc00) == 0x0e20bc00) { /* ADDP */
		op->imm = 1U << ((w >> 22) & 3);
		if (op->imm == 8 && !(w & (1U << 30)))
			goto unsupported;
		if (((w >> 10) & 63) == 0x21)
			return w & (1U << 29) ? OP_VSUB : OP_VADD;
		return w & (1U << 29) ? OP_CMEQ : OP_ADDP;
	}
	if ((w & 0x9f80fc00) == 0x0f00a400 && (w & 0x00780000)) { /* SSHLL{2}, USHLL{2} */
		unsigned int imm = (w >> 16) & 127;

		if (imm < 8 || imm >= 64)
			goto unsupported;
		op->imm = 1U << (28 - __builtin_clz(imm)); /* source bytes */
		return OP_WIDEN;
	}
	if ((w & 0x9ff80c00) == 0x0f000400) {
		if (((w >> 12) & 15) == 15 && (w >> 29) == 1)
			goto unsupported;
		op->imm = modified_imm(w);
		return OP_MODIFIED_IMM;
	}
	if ((w & 0xffa01fe0) == 0x1e201000) { /* FMOV immediate */
		op->imm = expand_fp((w >> 13) & 255, w & (1U << 22) ? 64 : 32);
		return OP_FP_IMM;
	}
	if ((w & 0xffbffc00) == 0x1e204000) /* FMOV register */
		return OP_FP_COPY;
	if ((w & 0xbffffc00) == 0x0e205800) /* CNT */
		return OP_CNT;
	if ((w & 0xbf3ffc00) == 0x0e31b800) { /* ADDV */
		op->imm = 1U << ((w >> 22) & 3);
		if (op->imm > (w & (1U << 30) ? 4U : 2U))
			goto unsupported;
		return OP_ADDV;
	}
	if ((w & 0xbfe0fc00) == 0x0e201c00 || /* AND */
	    (w & 0xbfe0fc00) == 0x0ea01c00 || /* ORR */
	    (w & 0xbfe0fc00) == 0x2e201c00)   /* EOR */
		return OP_VECTOR;
	if ((w & 0xbe000000) == 0x0c000000) {
		if (!hv_translate_structure(w, &op->structure))
			goto unsupported;
		return OP_VECTOR_TRANSFER;
	}
	if ((w & 0x3e000000) == 0x2c000000 && (w >> 30) < 3) {
		/* SIMD/FP load/store pair. Rn is always a GPR. */
		bool load = w & (1U << 22);

		if (load && ((w >> 10) & 31) == op->rd)
			goto unsupported;
		op->imm = sign_extend_bits(w >> 15, 7) * (4U << (w >> 30));
		return load ? OP_LOAD_PAIR : OP_STORE_PAIR;
	}
	if ((w & 0x3e000000) == 0x3c000000) {
		unsigned int size = (w >> 30) | ((w >> 21) & 4);
		unsigned int mode = (w >> 10) & 3;

		if (size > 4)
			goto unsupported;
		if (w & (1U << 24))
			op->imm = ((w >> 10) & 4095) << size;
		else if (w & (1U << 21)) {
			if (mode != 2 || !(w & (1U << 14)))
				goto unsupported;
		} else {
			if (mode == 2)
				goto unsupported;
			op->imm = sign_extend_bits(w >> 12, 9);
		}
		return (w & (1U << 22)) ? OP_LOAD : OP_STORE;
	}
	if ((w & 0x3e000000) == 0x38000000) { /* single integer load/store */
		unsigned int action = (w >> 22) & 3, size = w >> 30;
		unsigned int mode = (w >> 10) & 3;

		if (action >= 2 && size + action >= 5) /* PRFM, reserved */
			goto unsupported;
		if (w & (1U << 24)) {
			op->imm = ((w >> 10) & 4095) << size;
		} else if (w & (1U << 21)) {
			if (mode != 2 || !(w & (1U << 14)))
				goto unsupported;
		} else {
			if ((mode & 1) && op->rn != 31 && op->rn == op->rd)
				goto unsupported;
			op->imm = sign_extend_bits(w >> 12, 9);
		}
		return action ? OP_LOAD : OP_STORE;
	}
	if ((w & 0x3b000000) == 0x18000000 && (w >> 30) != 3) {
		op->imm = pc + (sign_extend_bits(w >> 5, 19) << 2);
		return OP_LITERAL;
	}
	if ((w & 0x3e000000) == 0x28000000) {
		unsigned int rt2 = (w >> 10) & 31;
		bool load = w & (1U << 22);

		/* LDNP/STNP differ only in a cache hint. LDPSW has no
		 * non-temporal encoding. Reject constrained overlaps. */
		if ((w >> 30) == 3 || ((w >> 30) == 1 && (!load || !((w >> 23) & 3))) ||
		    (load && rt2 == op->rd) ||
		    ((w & (1U << 23)) && op->rn != 31 &&
		     (op->rn == op->rd || op->rn == rt2)))
			goto unsupported;
		op->imm = sign_extend_bits(w >> 15, 7) * (width / 8);
		return load ? OP_LOAD_PAIR : OP_STORE_PAIR;
	}
	if ((w & 0x7c000000) == 0x14000000) {
		op->imm = pc + (sign_extend_bits(w, 26) << 2);
		return OP_JUMP;
	}
	switch (w & 0xfffffc1f) {
	case 0xd61f0000: case 0xd63f0000: case 0xd65f0000:
		return OP_INDIRECT;
	}
	if ((w & 0xff000010) == 0x54000000 || (w & 0x7e000000) == 0x34000000) {
		op->imm = pc + (sign_extend_bits(w >> 5, 19) << 2);
		return (w & 0x40000000) ? OP_COND : OP_CB;
	}
	if ((w & 0x7e000000) == 0x36000000) {
		op->imm = pc + (sign_extend_bits(w >> 5, 14) << 2);
		return OP_TB;
	}
unsupported:
	op->imm = HKVM_DBT_UNSUPPORTED;
	return OP_EXIT;
}

/* Henge's COPY class is input to lowering, never permission to run native
 * instructions. Register 31 is resolved here, before the micro-op executes. */
static unsigned int translate_one(struct dbt *d, __u32 w, __u64 pc, struct dbt_op *op)
{
	HvInsnKind kind = hv_classify(w);
	unsigned int fields, result;

	op->rd = hv_field_reg(w, 0);
	op->rn = hv_field_reg(w, 1);
	op->rm = hv_field_reg(w, 2);
	op->word = w;
	op->imm = 0;
	switch (kind) {
	case HV_INSN_COPY:
#if HV_NATIVE_NEON
		if (((w >> 25) & 7) == 7) {
			op->imm = hv_translate_neon(w);
			if (op->imm) {
				/* Indexed halfwords use bit 20 as lane bit zero. */
				if ((w & 0x9fc00400) == 0x0f400000)
					op->rm &= 15;
				return OP_NEON;
			}
		}
#endif
		fields = hv_gpr_fields(w);
		if (!fields && (w & 0xff000000) == 0xd5000000) {
			if (hv_translate_sysreg(w, &op->patch) == HV_INLINE)
				return OP_LOCAL;
			return decode_system(w, op);
		}
		result = lower(w, pc, op);
		if (result == OP_EXIT)
			return result;
		if ((fields & HV_FIELD_RD_SP) && op->rd == 31)
			op->rd = VIRTUAL_SP;
		if ((fields & HV_FIELD_RN_SP) && op->rn == 31)
			op->rn = VIRTUAL_SP;
		if (op->rd == VIRTUAL_SP || op->rn == VIRTUAL_SP)
			d->r->stack_ops++;
		return result;
	case HV_INSN_PCREL:
	case HV_INSN_BRANCH:
	case HV_INSN_BRANCH_REG:
	case HV_INSN_MEMORY:
	case HV_INSN_LOAD_LITERAL:
		return lower(w, pc, op);
	case HV_INSN_SYSREG:
		if ((d->flags & HKVM_DBT_F_BOARD) && (w & 0xf000U) == 0xe000U) {
			switch (hv_translate_timer(w, &op->patch)) {
			case HV_INLINE: return OP_LOCAL;
			case HV_RECHECK: return OP_RECHECK;
			default: break;
			}
		}
		/* Only fixed EL1 ID reads. PFR0 depends on the board profile.
		 * Keep unknown encodings, writes and EL0 traps on precise paths. */
		if ((w & 0xfffff000U) == 0xd5380000U) {
			__u32 key = w & ~(0x200000U | 31U);
			__u64 value;

			if (key != 0xd5180400 && dbt_cpu_id(d, key, &value) && !(value >> 32)) {
				op->patch = (struct hv_patch){ .effect = HV_LOCAL_CONST,
					.access = HV_PRIVILEGED, .value = (__u32)value };
				return OP_LOCAL;
			}
		}
		switch (hv_translate_sysreg(w, &op->patch)) {
		case HV_INLINE: return OP_LOCAL;
		case HV_RECHECK: return OP_RECHECK;
		default: return decode_system(w, op);
		}
	case HV_INSN_WAIT:
		/* Standalone runners use WFE as an explicit yield marker. */
		if (d->bus && w == 0xd503205f && hv_translate_sysreg(w, &op->patch) == HV_INLINE)
			return OP_LOCAL;
		return decode_system(w, op);
	case HV_INSN_PREFETCH:
		return OP_NOP;
	case HV_INSN_UNDEFINED:
		op->imm = HKVM_DBT_UNSUPPORTED;
		return OP_EXIT;
	default:
		return decode_system(w, op);
	}
}

/* avail counts whole instructions before the end of the checked page.
 * Nothing in the run may re-read a source operand from mutable guest RAM. */
void hv_translate_block(struct dbt *d, struct dbt_block *b, const unsigned char *p,
                        unsigned int avail)
{
	unsigned int page_left = (DBT_PAGE - (b->pc & (DBT_PAGE - 1))) / 4;
	unsigned int limit = avail < page_left ? avail : page_left;
	unsigned int i, pos = 0;

	b->count = 0;
	for (i = 0; pos < limit && i < DBT_OPS; i++) {
		struct dbt_op *op = &b->ops[i];

		b->source[i] = pos * 4;
		op->kind = translate_one(d, read_le(p + b->source[i], 4), hv_op_pc(b, i), op);
		pos++;
		if (op->kind == OP_EXIT && op->imm == HKVM_DBT_UNSUPPORTED)
			d->r->rejected++;
		b->count = i + 1;
		/* Join only a forward B in this same checked page. Skip embedded
		 * data, keep the branch for exact stepping and never follow BL,
		 * loops, or an edge requiring a fresh address translation. */
		if (op->kind == OP_JUMP && !(op->word >> 31) &&
		    op->imm > hv_op_pc(b, i) && op->imm - b->pc < 4 * limit) {
			pos = (op->imm - b->pc) / 4;
			continue;
		}
		/* The bus profile returns from SMCCC in place. Terminal PSCI
		 * requests still stop execution before the next operation. */
		if (d->bus && op->kind == OP_EXIT &&
		    (op->imm == HKVM_DBT_HVC || op->imm == HKVM_DBT_SMC))
			continue;
		if (op->kind >= OP_STORE)
			break;
	}
	b->generation = 0;
	hv_plan_block(b, !d->skip_emit);
#ifndef HENGE_REFERENCE
	if (!d->skip_emit)
		hv_translate_place(d, b, hv_translate_emit(d, b));
#endif
}
