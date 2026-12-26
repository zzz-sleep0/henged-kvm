// SPDX-License-Identifier: GPL-2.0
/* AArch64 arithmetic and register-width semantics for the reference CPU. */
#include "execute.h"

bool sh_condition(__u64 state, unsigned int cond)
{
	bool n = state & PSR_N_BIT, z = state & PSR_Z_BIT;
	bool c = state & PSR_C_BIT, v = state & PSR_V_BIT;
	bool pass;

	switch (cond >> 1) {
	case 0: pass = z; break;
	case 1: pass = c; break;
	case 2: pass = n; break;
	case 3: pass = v; break;
	case 4: pass = c && !z; break;
	case 5: pass = n == v; break;
	case 6: pass = n == v && !z; break;
	default: return true; /* AL and NV */
	}
	return (cond & 1) ? !pass : pass;
}

/* Addition and subtraction modulo the selected register width. Unsigned
 * arithmetic also lets us determine signed overflow without invoking UB.
 */
static __u64 sh_arithmetic(struct sh_cpu *cpu, __u32 insn, __u64 a, __u64 b)
{
	bool sub = insn & (1U << 30);
	__u64 sign = 1ULL << ((insn >> 31) ? 63 : 31);
	__u64 mask = sign | (sign - 1);
	__u64 result;

	a &= mask;
	b &= mask;
	result = (sub ? a - b : a + b) & mask;
	if (insn & (1U << 29)) {
		bool carry = sub ? a >= b : result < a;
		bool overflow = ((a ^ result) & (sub ? a ^ b : ~(a ^ b)) & sign) != 0;

		cpu->core.regs.pstate &= ~0xf0000000ULL;
		cpu->core.regs.pstate |= (result & sign ? PSR_N_BIT : 0) |
			(!result ? PSR_Z_BIT : 0) | (carry ? PSR_C_BIT : 0) |
			(overflow ? PSR_V_BIT : 0);
	}
	return result;
}

/* Decode ARM logical immediates by rotating a contiguous run of ones
 * inside a power-of-two element, then replicating it across W or X.
 */
static int sh_bitmask(__u32 insn, __u64 *result)
{
	unsigned int n = (insn >> 22) & 1, imms = (insn >> 10) & 63;
	unsigned int width = insn >> 31 ? 64 : 32;
	unsigned int pattern = (n << 6) | (imms ^ 63);
	unsigned int size, ones, rotate;
	__u64 mask;

	if (pattern < 2 || (n && width == 32))
		return -EOPNOTSUPP;
	size = 1U << (31 - __builtin_clz(pattern));
	ones = (imms & (size - 1)) + 1;
	if (ones == size)
		return -EOPNOTSUPP;
	mask = (1ULL << ones) - 1;
	rotate = (insn >> 16) & (size - 1);
	if (rotate)
		mask = (mask >> rotate) | (mask << (size - rotate));
	mask &= ~0ULL >> (64 - size);
	for (; size < width; size *= 2)
		mask |= mask << size;
	*result = mask;
	return 0;
}

static __u64 sh_shift(__u64 value, unsigned int op, unsigned int shift, bool wide)
{
	unsigned int width = wide ? 64 : 32;

	if (!wide)
		value = (__u32)value;
	if (!shift)
		return value;
	switch (op) {
	case 0: return value << shift;
	case 1: return value >> shift;
	case 2: return wide ? (__s64)value >> shift : (__s32)value >> shift;
	default: return (value >> shift) | (value << (width - shift));
	}
}

/* The low source field is inserted above zero bits when S < R. In the
 * non-wrapping case, extract S:R. BFM preserves both outside fields.
 */
static int sh_bitfield(struct sh_cpu *cpu, __u32 insn)
{
	unsigned int width = (insn >> 31) ? 64 : 32;
	unsigned int op = (insn >> 29) & 3, rd = insn & 31;
	unsigned int r = (insn >> 16) & 63, s = (insn >> 10) & 63;
	unsigned int pos, count;
	__u64 value = sh_read_x(cpu, (insn >> 5) & 31), mask;

	if (op == 3 || ((insn >> 22) & 1) != (insn >> 31) || r >= width || s >= width)
		return -EOPNOTSUPP;
	pos = s < r ? width - r : 0;
	count = s < r ? s + 1 : s + 1 - r;
	mask = ~0ULL >> (64 - count);
	value = (value >> (s < r ? 0 : r)) & mask;
	if (op == 0 && (value >> (count - 1)))
		value |= ~mask;
	value <<= pos;
	if (op == 1)
		value |= sh_read_x(cpu, rd) & ~(mask << pos);
	sh_write_x(cpu, rd, value & (~0ULL >> (64 - width)));
	return SH_ADVANCE;
}

static int sh_logical(struct sh_cpu *cpu, __u32 insn, bool immediate)
{
	unsigned int rd = insn & 31, op = (insn >> 29) & 3;
	__u64 a = sh_read_x(cpu, (insn >> 5) & 31), b, result;
	__u64 sign = 1ULL << ((insn >> 31) ? 63 : 31);

	if (immediate) {
		if (sh_bitmask(insn, &b))
			return -EOPNOTSUPP;
	} else {
		unsigned int shift = (insn >> 10) & 63;

		if (!(insn >> 31) && shift >= 32)
			return -EOPNOTSUPP;
		b = sh_shift(sh_read_x(cpu, (insn >> 16) & 31), (insn >> 22) & 3,
			     shift, insn >> 31);
		if (insn & (1U << 21))
			b = ~b;
	}
	switch (op) {
	case 1: result = a | b; break;
	case 2: result = a ^ b; break;
	default: result = a & b; break;
	}
	result &= sign | (sign - 1);
	if (op == 3) {
		cpu->core.regs.pstate &= ~0xf0000000ULL;
		cpu->core.regs.pstate |= (result & sign ? PSR_N_BIT : 0) | (!result ? PSR_Z_BIT : 0);
	}
	if (immediate && op != 3)
		*sh_gpr_or_sp(cpu, rd) = result;
	else
		sh_write_x(cpu, rd, result);
	return SH_ADVANCE;
}

int sh_integer(struct sh_cpu *cpu, __u32 insn)
{
	unsigned int rd = insn & 31, rn = (insn >> 5) & 31, rm = (insn >> 16) & 31;
	bool wide = insn >> 31;
	__u64 mask = wide ? ~0ULL : 0xffffffffULL;

	if ((insn & 0x7fe0f000) == 0x1ac02000) { /* LSLV, LSRV, ASRV, RORV */
		unsigned int shift = sh_read_x(cpu, rm) & (wide ? 63 : 31);

		sh_write_x(cpu, rd, sh_shift(sh_read_x(cpu, rn), (insn >> 10) & 3, shift, wide) & mask);
		return SH_ADVANCE;
	}
	if ((insn & 0x7fe0f800) == 0x1ac00800) { /* UDIV, SDIV */
		__u64 a = sh_read_x(cpu, rn) & mask, b = sh_read_x(cpu, rm) & mask;
		__u64 sign = 1ULL << (wide ? 63 : 31), quotient = 0;

		/* Modulo arithmetic also covers INT_MIN / -1 without signed UB. */
		if (b && (insn & (1U << 10))) {
			__u64 ua = (a & sign) ? -a & mask : a;
			__u64 ub = (b & sign) ? -b & mask : b;

			quotient = ua / ub;
			if ((a ^ b) & sign)
				quotient = -quotient;
		} else if (b) {
			quotient = a / b;
		}
		sh_write_x(cpu, rd, quotient & mask);
		return SH_ADVANCE;
	}
	if ((insn & 0x7fe00000) == 0x1b000000 || /* MADD, MSUB */
	    (insn & 0xff600000) == 0x9b200000) { /* SMADDL, UMADDL, SMSUBL, UMSUBL */
		__u64 a = sh_read_x(cpu, rn), b = sh_read_x(cpu, rm);
		__u64 acc = sh_read_x(cpu, (insn >> 10) & 31);

		if (insn & (1U << 21)) {
			if (insn & (1U << 23)) {
				a = (__u32)a;
				b = (__u32)b;
			} else {
				a = (__s32)a;
				b = (__s32)b;
			}
		}
		sh_write_x(cpu, rd, (insn & (1U << 15) ? acc - a * b : acc + a * b) & mask);
		return SH_ADVANCE;
	}
	if ((insn & 0x1f800000) == 0x12000000) /* AND/ORR/EOR/ANDS immediate */
		return sh_logical(cpu, insn, true);
	if ((insn & 0x1f000000) == 0x0a000000) /* shifted register, optionally inverted */
		return sh_logical(cpu, insn, false);
	if ((insn & 0x3fe00410) == 0x3a400000) { /* CCMP/CCMN register or immediate */
		if (sh_condition(cpu->core.regs.pstate, (insn >> 12) & 15)) {
			__u64 b = (insn & (1U << 11)) ? rm : sh_read_x(cpu, rm);

			sh_arithmetic(cpu, insn, sh_read_x(cpu, rn), b);
		} else {
			cpu->core.regs.pstate &= ~0xf0000000ULL;
			cpu->core.regs.pstate |= (__u64)(insn & 15) << 28;
		}
		return SH_ADVANCE;
	}
	if ((insn & 0x3fe00800) == 0x1a800000) { /* CSEL/CSINC/CSINV/CSNEG */
		__u64 value;

		if (sh_condition(cpu->core.regs.pstate, (insn >> 12) & 15)) {
			value = sh_read_x(cpu, rn);
		} else {
			value = sh_read_x(cpu, rm);
			if (insn & (1U << 30))
				value = ~value;
			if (insn & (1U << 10))
				value++;
		}
		sh_write_x(cpu, rd, value & mask);
		return SH_ADVANCE;
	}
	if ((insn & 0x7fffe000) == 0x5ac00000) {
		__u64 value = sh_read_x(cpu, rn) & mask;
		const __u64 even = 0x00ff00ff00ff00ffULL;

		switch ((insn >> 10) & 7) {
		case 0: /* RBIT */
			value = wide ? __builtin_bitreverse64(value) : __builtin_bitreverse32(value);
			break;
		case 1: /* REV16 */
			value = ((value & even) << 8) | ((value >> 8) & even);
			break;
		case 2: /* REV W or REV32 X */
			value = __builtin_bswap32(value) | ((__u64)__builtin_bswap32(value >> 32) << 32);
			break;
		case 3: /* REV X */
			if (!wide)
				return -EOPNOTSUPP;
			value = __builtin_bswap64(value);
			break;
		case 4: /* CLZ */
			value = (value ? __builtin_clzll(value) : 64) - (wide ? 0 : 32);
			break;
		default:
			return -EOPNOTSUPP;
		}
		sh_write_x(cpu, rd, value);
		return SH_ADVANCE;
	}
	if ((insn & 0x1f000000) == 0x10000000) { /* ADR or ADRP */
		__u64 imm = (((insn >> 5) & 0x7ffff) << 2) | ((insn >> 29) & 3);
		__u64 delta = (imm ^ 0x100000) - 0x100000;
		__u64 pc = cpu->core.regs.pc;

		sh_write_x(cpu, rd, wide ? (pc & ~0xfffULL) + (delta << 12) : pc + delta);
		return SH_ADVANCE;
	}
	if ((insn & 0x1f800000) == 0x13000000) /* SBFM, BFM, UBFM */
		return sh_bitfield(cpu, insn);
	if ((insn & 0x1f200000) == 0x0b000000) { /* ADD[S]/SUB[S] shifted register */
		unsigned int shift = (insn >> 10) & 63, op = (insn >> 22) & 3;
		__u64 b;

		if (op == 3 || (!wide && shift >= 32))
			return -EOPNOTSUPP;
		b = sh_shift(sh_read_x(cpu, rm), op, shift, wide);
		sh_write_x(cpu, rd, sh_arithmetic(cpu, insn, sh_read_x(cpu, rn), b));
		return SH_ADVANCE;
	}
	if ((insn & 0x1f800000) == 0x12800000) { /* MOVN, MOVZ, MOVK */
		unsigned int op = (insn >> 29) & 3;
		unsigned int shift = ((insn >> 21) & 3) * 16;
		__u64 imm = (insn >> 5) & 0xffff;

		if (op == 1 || (!wide && shift >= 32))
			return -EOPNOTSUPP;
		imm <<= shift;
		if (op == 0)
			imm = ~imm;
		else if (op == 3)
			imm |= sh_read_x(cpu, rd) & ~(0xffffULL << shift);
		sh_write_x(cpu, rd, imm & mask);
		return SH_ADVANCE;
	}
	if ((insn & 0x1f800000) == 0x11000000 || /* ADD[S]/SUB[S] immediate */
	    (insn & 0x1fe00000) == 0x0b200000) { /* extended register */
		__u64 src = *sh_gpr_or_sp(cpu, rn);
		__u64 value, b;

		if (insn & (1U << 28)) {
			b = (insn >> 10) & 0xfff;
			if (insn & (1U << 22))
				b <<= 12;
		} else {
			unsigned int shift = (insn >> 10) & 7, op = (insn >> 13) & 7;
			unsigned int bits = 8U << (op & 3);
			__u64 sign = 1ULL << (bits - 1);

			if (shift > 4)
				return -EOPNOTSUPP;
			b = sh_read_x(cpu, rm) & (sign | (sign - 1));
			if (op & 4)
				b = (b ^ sign) - sign;
			b <<= shift;
		}
		value = sh_arithmetic(cpu, insn, src, b);
		if (insn & (1U << 29))
			sh_write_x(cpu, rd, value); /* includes CMP and CMN */
		else
			*sh_gpr_or_sp(cpu, rd) = value;
		return SH_ADVANCE;
	}
	return -EOPNOTSUPP;
}
