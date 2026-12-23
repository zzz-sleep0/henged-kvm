// SPDX-License-Identifier: GPL-2.0-only
/* Optional userspace differential check. The reference gets exactly the
 * same RAM and initial integer state. No EL1 state or devices are assumed.
 */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unicorn/unicorn.h>
#include "../loader/ko-hosted/dbt-internal.h"

#include "../loader/ko-hosted/henge/neon.h"

#define BASE HKVM_DBT_BASE
#define PAGE 4096U
#define CASES 1024U
#define INSNS 64U

static uint32_t seed = 0x62384d4d;
static unsigned int trial;

static uint32_t sample(unsigned int n)
{
	seed ^= seed << 13;
	seed ^= seed >> 17;
	seed ^= seed << 5;
	return seed % n;
}

/* Use only legal encodings, keeping x0 as the fixed data pointer. */
static uint32_t instruction(unsigned int kind)
{
	uint32_t sf = sample(2) << 31, n = sf >> 9, width = sf ? 64 : 32;
	uint32_t rd = 1 + sample(12), rn = (1 + sample(12)) << 5;
	uint32_t rm = (1 + sample(12)) << 16, flags = sample(4) << 29;
	uint32_t amount = sample(width) << 10, cond = sample(16) << 12;
	uint32_t regs = rd | rn | rm, size = sample(4), op;

	switch (kind) {
	case 0: /* ADD/SUB shifted */
		return sf | flags | 0x0b000000 | (sample(3) << 22) | regs | amount;
	case 1: /* extended register */
		return sf | flags | 0x0b200000 | (sample(8) << 13) | (sample(5) << 10) | regs;
	case 2: /* ADD/SUB immediate */
		return sf | flags | 0x11000000 | (sample(8192) << 10) | rd | rn;
	case 3: /* logical shifted */
		return sf | flags | 0x0a000000 | (sample(8) << 21) | amount | regs;
	case 4: /* logical immediate */
		return sf | flags | 0x12000000 | n | (sample(width) << 16) |
		       (sample(width - 1) << 10) | rd | rn;
	case 5: /* SBFM, BFM, UBFM */
		return sf | (sample(3) << 29) | 0x13000000 | n | (sample(width) << 16) |
		       amount | rd | rn;
	case 6: /* EXTR */
		return sf | 0x13800000 | n | amount | regs;
	case 7: /* variable shift */
		return sf | 0x1ac02000 | (sample(4) << 10) | regs;
	case 8: /* CLZ, CLS, REV, RBIT */
		op = sample(6);
		if (op == 3 && !sf)
			op = 2;
		return sf | 0x5ac00000 | (op << 10) | rn | rd;
	case 9: /* MADD, MSUB, long variants */
		op = sample(3);
		return (op == 0 ? sf | 0x1b000000 : op == 1 ? 0x9b200000 : 0x9ba00000) |
		       (sample(2) << 15) | ((1 + sample(12)) << 10) | regs;
	case 10: /* conditional selection */
		return sf | (flags & 0x40000000) | 0x1a800000 | cond | (sample(2) << 10) | regs;
	case 11: /* CCMP, CCMN */
		return sf | flags | 0x3a400000 | rm | cond | (sample(2) << 11) | rn | sample(16);
	case 12: /* MOVN, MOVZ, MOVK */
		op = sample(3);
		return sf | 0x12800000 | ((op ? op + 1 : op) << 29) |
		       (sample(width / 16) << 21) | (sample(65536) << 5) | rd;
	case 13: /* ADR and ADRP */
		return sf | 0x10000000 | flags | (sample(1U << 19) << 5) | rd;
	case 14: /* pair, no writeback */
		return sf | 0x28000000 | (sample(2) << 24) | (sample(2) << 22) | (sample(64) << 15) |
		       (((rd % 12) + 1) << 10) | rd;
	case 17: /* signed and unsigned division */
		return sf | 0x1ac00800 | (sample(2) << 10) | regs;
	case 18: /* SMULH, UMULH */
		return 0x9b407c00 | (sample(2) << 23) | regs;
	case 20: /* ADC/ADCS, SBC/SBCS */
		return sf | flags | 0x1a000000 | regs;
	case 19: /* LDPSW */
		return 0x69400000 | (sample(64) << 15) | (((rd % 12) + 1) << 10) | rd;
	default: /* integer loads (including sign extension) and stores */
		op = kind == 15 ? 0 : 1 + sample(size >= 2 ? 4 - size : 3);
		return (size << 30) | 0x39000000 | (op << 22) | (sample(64) << 10) | rd;
	}
}

static void check(uc_err err)
{
	if (err != UC_ERR_OK) {
		fprintf(stderr, "Unicorn stream %u: %s\n", trial, uc_strerror(err));
		exit(1);
	}
}

static int xreg(unsigned int i)
{
	return i < 29 ? UC_ARM64_REG_X0 + i : i == 29 ? UC_ARM64_REG_X29 : UC_ARM64_REG_X30;
}

static void compare(uc_engine *uc, int reg, uint64_t expected)
{
	uint64_t actual = 0;

	check(uc_reg_read(uc, reg, &actual));
	if (actual != expected) {
		fprintf(stderr, "stream %u reg %d: Unicorn %#llx, Hosted %#llx\n",
			trial, reg, (__u64)actual, (__u64)expected);
		exit(1);
	}
}

/* Exercise every immutable ALU pair on random architectural registers.
 * The second operation may consume any or all of the first result. Fill
 * the rest of the block to force spills in the A64 test emitter. */
static uint32_t pair_word(unsigned int op, unsigned int sf, unsigned int imm,
			  unsigned int rd, unsigned int rn, unsigned int rm, unsigned int ra)
{
	static const uint32_t reg[] = { 0x0b000000, 0x4b000000, 0x0a000000, 0x2a000000,
		0x4a000000, 0x1b000000, 0x1b008000 };
	static const uint32_t immediate[] = { 0x11000000, 0x51000000, 0x12000000,
		0x32000000, 0x52000000 };
	unsigned int width = sf ? 64 : 32;
	uint32_t w = (sf << 31) | (rn << 5) | rd;

	if (imm && op < 5) {
		w |= immediate[op];
		if (op < 2)
			return w | (sample(8192) << 10);
		return w | (sf << 22) | (sample(width) << 16) | (sample(width - 1) << 10);
	}
	return w | reg[op] | (rm << 16) | (op >= 5 ? ra << 10 : 0);
}

static void alu_pairs(uc_engine *uc, struct dbt *d)
{
	struct hkvm_dbt_input in = { .ram_size = PAGE, .size = PAGE, .budget = DBT_OPS };
	struct hkvm_dbt_result r;
	unsigned char ram[PAGE] = {};
	uint64_t flags;

	for (trial = 0; trial < 49 * 32; trial++) {
		unsigned int left = trial / 32 / 7, right = trial / 32 % 7;

		for (unsigned int i = 0; i < DBT_OPS; i += 2) {
			unsigned int out = sample(32), dest = sample(32), alias = i >> 1;
			uint32_t a = pair_word(left, trial & 1, trial & 4,
					       out, sample(32), sample(32), sample(32));
			uint32_t b = pair_word(right, (trial >> 1) & 1, trial & 8,
					       trial & 16 ? out : dest, alias & 1 ? out : sample(32),
					       alias & 2 ? out : sample(32), alias & 4 ? out : sample(32));

			write_le(ram + 4 * i, 4, a);
			write_le(ram + 4 * i + 4, 4, b);
		}
		check(uc_ctl_remove_cache(uc, BASE, BASE + PAGE));
		check(uc_mem_write(uc, BASE, ram, 4 * DBT_OPS));
		assert(!hosted_dbt_prepare(&in, &r, ram, sizeof(ram), d));
		r.nzcv = sample(16);
		flags = (uint64_t)r.nzcv << 28;
		check(uc_reg_write(uc, UC_ARM64_REG_NZCV, &flags));
		for (unsigned int j = 0; j < 32; j++) {
			uint64_t v = ((uint64_t)sample(~0U) << 32) | sample(~0U);

			if (j == 31)
				r.sp = v;
			else
				r.x[j] = v;
			check(uc_reg_write(uc, j == 31 ? UC_ARM64_REG_SP : xreg(j), &v));
		}
		check(uc_emu_start(uc, BASE, BASE + 4 * DBT_OPS, 0, DBT_OPS));
		assert(!hosted_dbt_resume(d, DBT_OPS, 0));
		assert(r.reason == HKVM_DBT_BUDGET && r.steps == DBT_OPS);
#ifndef HENGE_REFERENCE
		assert(r.fused_steps + r.generated_steps == DBT_OPS && !r.fallback_steps);
#endif
		for (unsigned int j = 0; j < 31; j++)
			compare(uc, xreg(j), r.x[j]);
		compare(uc, UC_ARM64_REG_SP, r.sp);
		compare(uc, UC_ARM64_REG_NZCV, (uint64_t)r.nzcv << 28);
		compare(uc, UC_ARM64_REG_PC, r.pc);
	}
	printf("PASS ALU pairs vs Unicorn, 49 pairs, %u instructions, W/X, SP/XZR, aliases and spills\n",
	       trial * DBT_OPS);
}

/* Compare vector lanes as raw bytes, including high halves cleared by Q=0,
 * overlapping input/output registers, and all modified immediate modes. */
static uint32_t vector(unsigned int kind)
{
	uint32_t q = sample(2) << 30, op = sample(2) << 29;
	uint32_t rd = sample(32), rn = sample(2) ? rd << 5 : sample(32) << 5;
	uint32_t mode = sample(16), size = sample(3), bits = 8U << size;

	switch (kind) {
	case 0: case 1: case 2:
		if (mode == 15 && op)
			q = 1U << 30;
		return 0x0f000400 | q | op | (mode << 12) | (sample(8) << 16) | (sample(32) << 5) | rd;
	case 3: return 0x0f00a400 | q | op | ((bits + sample(bits)) << 16) | rn | rd;
	case 4: return 0x0e205800 | q | rn | rd;
	case 5: return 0x0e31b800 | (size == 2 ? 1U << 30 : q) | (size << 22) | rn | rd;
	case 6: return 0x1e201000 | (q >> 8) | (sample(256) << 13) | rd;
	case 7: return 0x1e204000 | (q >> 8) | rn | rd;
	case 8: case 9: {
		uint32_t elem = 1U << sample(kind == 8 || q ? 4 : 3);
		uint32_t imm5 = (1 + 2 * sample(16 / elem)) * elem;
		uint32_t imm4 = sample(16 / elem) * elem;

		return (kind == 8 ? 0x6e000400 | (imm4 << 11) : 0x0e000400 | q) |
		       (imm5 << 16) | rn | rd;
	}
	case 10: case 11:
		bits = 8U << sample(q ? 4 : 3);
		return (kind == 10 ? 0x2f000400 : 0x0f005400) | q |
		       ((bits + sample(bits)) << 16) | rn | rd;
	case 12: return 0x7f400400 | (sample(64) << 16) | rn | rd;
	case 13: return 0x2e200800 | q | (sample(2) << 22) | rn | rd;
	default:
		return 0x0e208400 | op | q | (sample(q ? 4 : 3) << 22) |
		       (sample(32) << 16) | rn | rd;
	}
}

static void vectors(uc_engine *uc, struct dbt *d)
{
	struct hkvm_dbt_input in = { .ram_size = PAGE, .size = PAGE, .budget = INSNS };
	struct hkvm_dbt_result r;
	unsigned char ram[PAGE] = {}, actual[16];
	uint64_t cpacr = 3U << 20;

	check(uc_reg_write(uc, UC_ARM64_REG_CPACR_EL1, &cpacr));
	for (trial = 0; trial < CASES; trial++) {
		for (unsigned int i = 0; i < INSNS; i++)
			write_le(ram + 4 * i, 4, vector((trial + i) % 15));
		check(uc_ctl_remove_cache(uc, BASE, BASE + PAGE));
		check(uc_mem_write(uc, BASE, ram, sizeof(ram)));
		assert(!hosted_dbt_prepare(&in, &r, ram, sizeof(ram), d));
		d->cpacr = cpacr;
		for (unsigned int j = 0; j < 32; j++) {
			for (unsigned int k = 0; k < 16; k++)
				d->vec[j][k] = sample(256);
			check(uc_reg_write(uc, UC_ARM64_REG_Q0 + j, d->vec[j]));
		}
		check(uc_emu_start(uc, BASE, BASE + 4 * INSNS, 0, INSNS));
		assert(!hosted_dbt_resume(d, INSNS, 0));
		if (r.reason != HKVM_DBT_BUDGET || r.steps != INSNS) {
			fprintf(stderr, "vector stream %u, step %u, word %#x, reason %u\n",
				trial, r.steps, r.insn, r.reason);
			exit(1);
		}
		for (unsigned int j = 0; j < 32; j++) {
			check(uc_reg_read(uc, UC_ARM64_REG_Q0 + j, actual));
			if (memcmp(actual, d->vec[j], 16)) {
				fprintf(stderr, "vector stream %u, q%u mismatch\n", trial, j);
				exit(1);
			}
		}
	}
}

#if HV_NATIVE_NEON
/* Every legal shape is executed with its original guest registers in the
 * reference and rebound operands in the hosted path. Keep data aliases,
 * out-of-range byte indexes and table wraparound in the same comparison. */
static void native_vectors(uc_engine *uc, struct dbt *d)
{
	static const struct { uint32_t word, rm; } shapes[] = {
#define HV_TWO(w) { w, 0 },
#define HV_THREE(w) { w, 1 },
#define HV_TABLE(w) HV_THREE(w)
#define HV_HALF(w) { w, 2 },
#include "../loader/ko-hosted/henge/neon-ops.inc"
#undef HV_HALF
#undef HV_TABLE
#undef HV_THREE
#undef HV_TWO
	};
	const unsigned int count = sizeof(shapes) / sizeof(shapes[0]);
	const struct hkvm_dbt_input in = { .ram_size = PAGE, .size = 4, .budget = 1 };
	unsigned char ram[PAGE] = {}, actual[16];
	struct hkvm_dbt_result r;
	uint64_t cpacr = 3U << 20, flags = 0x60000000, fpsr = 0x08000000, val = 0;

	check(uc_reg_write(uc, UC_ARM64_REG_CPACR_EL1, &cpacr));
	for (trial = 0; trial < 4 * count; trial++) {
		unsigned int i = trial % count, mode = trial / count;
		unsigned int rn = mode ? 31 : 20, rm = mode == 3 ? rn : 1;
		unsigned int rd = mode == 1 ? rn : mode == 2 ? rm : mode == 3 ? 0 : 2;
		uint32_t word;

		if (shapes[i].rm == 2)
			rm &= 15;
		word = shapes[i].word | rd | (rn << 5) | (shapes[i].rm ? rm << 16 : 0);

		write_le(ram, 4, word);
		check(uc_ctl_remove_cache(uc, BASE, BASE + 4));
		check(uc_mem_write(uc, BASE, ram, 4));
		assert(!hosted_dbt_prepare(&in, &r, ram, sizeof(ram), d));
		d->cpacr = cpacr;
		d->fpsr = fpsr;
		r.nzcv = flags >> 28;
		check(uc_reg_write(uc, UC_ARM64_REG_NZCV, &flags));
		check(uc_reg_write(uc, UC_ARM64_REG_FPSR, &fpsr));
		for (unsigned int j = 0; j < 32; j++) {
			for (unsigned int k = 0; k < 16; k++) {
				static const unsigned char indexes[] = {
					0, 1, 15, 16, 31, 32, 47, 48, 63, 64, 255, 4, 13, 34, 52, 254,
				};
				d->vec[j][k] = j == rm && !mode ? indexes[k] : sample(256);
			}
			check(uc_reg_write(uc, UC_ARM64_REG_Q0 + j, d->vec[j]));
		}
		check(uc_emu_start(uc, BASE, BASE + 4, 0, 1));
		assert(!hosted_dbt_resume(d, 1, 0));
		assert(r.reason == HKVM_DBT_BUDGET && r.steps == 1 && r.pc == BASE + 4);
		assert(r.neon_steps == 1 && r.neon_runs == 1);
		check(uc_reg_read(uc, UC_ARM64_REG_NZCV, &val));
		assert(val == flags && r.nzcv == (flags >> 28));
		check(uc_reg_read(uc, UC_ARM64_REG_FPSR, &val));
		assert(val == fpsr && d->fpsr == fpsr);
		for (unsigned int j = 0; j < 32; j++) {
			check(uc_reg_read(uc, UC_ARM64_REG_Q0 + j, actual));
			if (memcmp(actual, d->vec[j], 16)) {
				fprintf(stderr, "AdvSIMD trial %u word %#x q%u mismatch\n", trial, word, j);
				exit(1);
			}
		}
	}
	printf("PASS native AdvSIMD vs Unicorn, %u shapes, %u operand/alias cases\n", count, 4 * count);
}
#endif

/* Enumerate the full LD/ST structure space including reserved forms. The
 * reference decides validity independently from hv_translate_structure. */
static void structure_memory(uc_engine *uc, struct dbt *d)
{
	const struct hkvm_dbt_input in = { .ram_size = 2 * PAGE, .size = 4, .budget = 1 };
	struct hkvm_dbt_result r;
	unsigned char ram[2 * PAGE] = {}, actual[96];
	uint64_t cpacr = 3U << 20, base = BASE + PAGE + 128, inc = 143;
	unsigned int valid = 0, reserved = 0;

	check(uc_reg_write(uc, UC_ARM64_REG_CPACR_EL1, &cpacr));
	for (trial = 0; trial < 6144 + 3; trial++) {
		unsigned int x = trial / 3, post = trial % 3;
		uint32_t word = 0x0c00001e | ((x & 63) << 10) | (((x >> 6) & 3) << 21) |
			(((x >> 8) & 1) << 24) | (((x >> 9) & 1) << 30);
		uc_err rc;
		unsigned int rn = (x >> 10) & 1 ? 31 : 0;
		int id = rn == 31 ? UC_ARM64_REG_SP : UC_ARM64_REG_X0;

		word |= rn << 5;
		if (post)
			word |= (1U << 23) | ((post == 1 ? 31 : 8) << 16);
		if (trial >= 6144)
			word = 0x1c00001e | (post << 30) | ((PAGE + 128) << 3); /* LDR literal */
		write_le(ram, 4, word);
		for (unsigned int j = 0; j < sizeof(actual); j++)
			ram[PAGE + 128 + j] = sample(256);
		check(uc_ctl_remove_cache(uc, BASE, BASE + 4));
		check(uc_mem_write(uc, BASE, ram, 4));
		check(uc_mem_write(uc, base, ram + PAGE + 128, sizeof(actual)));
		assert(!hosted_dbt_prepare(&in, &r, ram, sizeof(ram), d));
		d->cpacr = cpacr;
		r.x[0] = r.sp = base;
		r.x[8] = inc;
		check(uc_reg_write(uc, id, &base));
		check(uc_reg_write(uc, UC_ARM64_REG_X8, &inc));
		for (unsigned int j = 0; j < 4; j++) {
			unsigned int reg = (30 + j) & 31;

			for (unsigned int k = 0; k < 16; k++)
				d->vec[reg][k] = sample(256);
			check(uc_reg_write(uc, UC_ARM64_REG_Q0 + reg, d->vec[reg]));
		}
		rc = uc_emu_start(uc, BASE, BASE + 4, 0, 1);
		assert(!hosted_dbt_resume(d, 1, 0));
		if (rc == UC_ERR_EXCEPTION || rc == UC_ERR_INSN_INVALID) {
			if (r.reason != HKVM_DBT_UNSUPPORTED || r.steps)
				goto mismatch;
			reserved++;
		} else {
			check(rc);
			if (r.reason != HKVM_DBT_BUDGET || r.steps != 1)
				goto mismatch;
			valid++;
		}
		compare(uc, id, rn == 31 ? r.sp : r.x[0]);
		check(uc_mem_read(uc, base, actual, sizeof(actual)));
		if (memcmp(actual, ram + PAGE + 128, sizeof(actual)))
			goto mismatch;
		for (unsigned int j = 0; j < 4; j++) {
			unsigned int reg = (30 + j) & 31;

			check(uc_reg_read(uc, UC_ARM64_REG_Q0 + reg, actual));
			if (memcmp(actual, d->vec[reg], 16))
				goto mismatch;
		}
		continue;
mismatch:
		fprintf(stderr, "structure transfer %u word %#x reference %s result %u\n",
			trial, word, uc_strerror(rc), r.reason);
		exit(1);
	}
	printf("PASS SIMD structure and literal transfers vs Unicorn, %u valid, %u reserved\n",
	       valid, reserved);
}

/* Single-step scalar FP to catch transient FPSR/NZCV mismatches as well
 * as final data. Include zeros, NaNs, subnormals and rounding boundaries. */
#define FP_CASES (32U * CASES)
static uint64_t operand(unsigned int wide)
{
	static const uint64_t edge[][2] = {
		{ 0, 0 }, { 1, 1 }, { 0x007fffff, 0x000fffffffffffffULL },
		{ 0x00800000, 0x0010000000000000ULL }, { 0x3f800000, 0x3ff0000000000000ULL },
		{ 0x3f000000, 0x3fe0000000000000ULL }, { 0x7f800000, 0x7ff0000000000000ULL },
		{ 0x7f7fffff, 0x7fefffffffffffffULL }, { 0x7f800001, 0x7ff0000000000001ULL },
		{ 0x7fc00555, 0x7ff8000000000555ULL }, { 0x4f000000, 0x43e0000000000000ULL },
		{ 0x4f800000, 0x43f0000000000000ULL }, { 0x3f7fffff, 0x3fefffffffffffffULL },
	};
	uint64_t v = sample(0xffffffff);

	if (sample(2))
		return edge[sample(sizeof(edge) / sizeof(edge[0]))][wide] |
		       ((uint64_t)sample(2) << (wide ? 63 : 31));
	return wide ? (v << 32) | sample(0xffffffff) : v;
}

static void floating(uc_engine *uc, struct dbt *d)
{
	struct hkvm_dbt_input in = { .ram_size = PAGE, .size = PAGE, .budget = 1 };
	struct hkvm_dbt_result r;
	unsigned char ram[PAGE] = {};
	uint64_t cpacr = 3U << 20;

	check(uc_reg_write(uc, UC_ARM64_REG_CPACR_EL1, &cpacr));
	for (trial = 0; trial < FP_CASES; trial++) {
		uint32_t wide = sample(2), sf = sample(2), uns = sample(2);
		uint32_t scale = 64 - (1 + sample(sf ? 64 : 32));
		uint32_t enc[] = {
			0x1e220000 | (sf << 31) | (uns << 16),
			0x1e380000 | (sf << 31) | (uns << 16),
			0x1e020000 | (sf << 31) | (uns << 16) | (scale << 10),
			0x1e180000 | (sf << 31) | (uns << 16) | (scale << 10),
			0x5e21d800 | (uns << 29), 0x5ea1b800 | (uns << 29),
			wide ? 0x1e224000 : 0x1e22c000, 0x1e220800, 0x1e221800,
			0x1e222800, 0x1e223800, 0x1e20c000, 0x1e214000,
			0x1e222000 | (uns << 4), 0x1e202008 | (uns << 4),
			0x1e220c00 | (sample(16) << 12),
		};
		uint32_t kind = trial % 18;
		uint32_t dest = sample(3), word;
		uint64_t vec[3][2] = {}, actual[2], regs[3], fpsr = 0, nzcv = sample(16) << 28;
		uint64_t fpcr = sample(16) << 22;

		/* FMOV Xd,Vn.D[1] and FMOV Vd.D[1],Xn preserve the other lane. */
		word = (kind < 16 ? enc[kind] | (wide << 22) :
			(kind == 16 ? 0x9eae0000 : 0x9eaf0000)) | (1 << 5);
		if (kind != 13 && kind != 14)
			word |= dest;
		write_le(ram, 4, word);
		check(uc_ctl_remove_cache(uc, BASE, BASE + 4));
		check(uc_mem_write(uc, BASE, ram, 4));
		assert(!hosted_dbt_prepare(&in, &r, ram, sizeof(ram), d));
		d->cpacr = cpacr;
		d->fpcr = fpcr;
		r.nzcv = nzcv >> 28;
		check(uc_reg_write(uc, UC_ARM64_REG_NZCV, &nzcv));
		check(uc_reg_write(uc, UC_ARM64_REG_FPCR, &fpcr));
		check(uc_reg_write(uc, UC_ARM64_REG_FPSR, &fpsr));
		for (unsigned int i = 0; i < 3; i++) {
			vec[i][0] = operand(wide);
			vec[i][1] = operand(1);
			regs[i] = operand(1);
			memcpy(d->vec[i], vec[i], 16);
			r.x[i] = regs[i];
			check(uc_reg_write(uc, UC_ARM64_REG_Q0 + i, vec[i]));
			check(uc_reg_write(uc, xreg(i), &regs[i]));
		}
		check(uc_emu_start(uc, BASE, BASE + 4, 0, 1));
		assert(!hosted_dbt_resume(d, 1, 0));
		check(uc_reg_read(uc, UC_ARM64_REG_FPSR, &fpsr));
		check(uc_reg_read(uc, UC_ARM64_REG_NZCV, &nzcv));
		for (unsigned int i = 0; i < 3; i++) {
			uint64_t reg;

			check(uc_reg_read(uc, UC_ARM64_REG_Q0 + i, actual));
			check(uc_reg_read(uc, xreg(i), &reg));
			if (r.reason != HKVM_DBT_BUDGET || memcmp(actual, d->vec[i], 16) ||
			    reg != r.x[i] || fpsr != d->fpsr || nzcv >> 28 != r.nzcv) {
				fprintf(stderr, "FP %u insn %#x fpcr %#llx src %#llx/%#llx x1 %#llx "
					"reg %u q %#llx/%#llx x %#llx/%#llx fpsr %#llx/%#llx nzcv %#llx/%#x reason %u\n",
					trial, word, (__u64)fpcr, (__u64)vec[1][0], (__u64)vec[2][0],
					(__u64)regs[1], i, (__u64)actual[0], read_le(d->vec[i], 8),
					(__u64)reg, r.x[i], (__u64)fpsr, d->fpsr, (__u64)nzcv >> 28,
					r.nzcv, r.reason);
				exit(1);
			}
		}
	}
	printf("PASS scalar FP vs Unicorn, %u instructions with FPCR, FPSR and NZCV\n", FP_CASES);
}

int main(void)
{
	struct hkvm_dbt_input in = { .x0 = BASE + PAGE, .ram_size = 2 * PAGE,
		.size = 2 * PAGE, .budget = INSNS };
	struct hkvm_dbt_result r;
	void *scratch = malloc(hosted_dbt_scratch_size());
	unsigned char ram[2 * PAGE] = { 0 }, data[PAGE];
	uc_engine *uc;
	uint64_t zero = 0;

	assert(scratch);
	check(uc_open(UC_ARCH_ARM64, UC_MODE_ARM, &uc));
	check(uc_mem_map(uc, BASE, PAGE, UC_PROT_EXEC | UC_PROT_READ));
	check(uc_mem_map(uc, BASE + PAGE, PAGE, UC_PROT_READ | UC_PROT_WRITE));
	for (trial = 0; trial < CASES; trial++) {
		uint32_t code[INSNS];

		for (unsigned int i = 0; i < 12; i++)
			code[i] = 0xf9400000 | (i << 10) | (i + 1); /* ldr xn,[x0,#8*i] */
		for (unsigned int i = 12; i < INSNS; i++)
			code[i] = instruction((trial + i) % 21);
		memcpy(ram, code, sizeof(code));
		for (unsigned int i = PAGE; i < sizeof(ram); i++)
			ram[i] = sample(256);
		check(uc_ctl_remove_cache(uc, BASE, BASE + PAGE));
		check(uc_mem_write(uc, BASE, ram, sizeof(ram)));
		check(uc_reg_write(uc, UC_ARM64_REG_NZCV, &zero));
		check(uc_reg_write(uc, UC_ARM64_REG_SP, &zero));
		for (unsigned int i = 0; i < 31; i++)
			check(uc_reg_write(uc, xreg(i), i ? (void *)&zero : (void *)&in.x0));
		check(uc_emu_start(uc, BASE, BASE + sizeof(code), 0, INSNS));
		assert(!hosted_dbt_run(&in, &r, ram, sizeof(ram), scratch));
		assert(r.reason == HKVM_DBT_BUDGET && r.steps == INSNS);
		for (unsigned int i = 0; i < 31; i++)
			compare(uc, xreg(i), r.x[i]);
		compare(uc, UC_ARM64_REG_SP, r.sp);
		compare(uc, UC_ARM64_REG_PC, r.pc);
		compare(uc, UC_ARM64_REG_NZCV, (uint64_t)r.nzcv << 28);
		check(uc_mem_read(uc, BASE + PAGE, data, sizeof(data)));
		assert(!memcmp(data, ram + PAGE, PAGE));
	}
	vectors(uc, scratch);
#if HV_NATIVE_NEON
	native_vectors(uc, scratch);
#endif
	structure_memory(uc, scratch);
	floating(uc, scratch);
	alu_pairs(uc, scratch);
	check(uc_close(uc));
	free(scratch);
	printf("PASS DBT vs Unicorn, %u integer + %u SIMD streams, %u instructions\n",
	       CASES, CASES, 2 * CASES * INSNS);
	return 0;
}
