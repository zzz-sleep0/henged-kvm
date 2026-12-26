// SPDX-License-Identifier: GPL-2.0
/* Small A64 FP/Advanced SIMD subset. All operations use integer data in the
 * KVM register file, never native floating point or a host SIMD context.
 */
#include "execute.h"

union sh_vector {
	__uint128_t bits;
	__u64 d[2];
	__u8 b[16];
};

/* All signed 32-bit integers are exactly representable in binary64. */
static __u64 sh_int_to_double(__s32 value)
{
	__u64 mag, exponent;
	unsigned int top;

	if (!value)
		return 0;
	mag = value < 0 ? -(__s64)value : value;
	top = 63 - __builtin_clzll(mag);
	exponent = 1023 + top;
	return ((__u64)(value < 0) << 63) | (exponent << 52) |
		((mag ^ (1ULL << top)) << (52 - top));
}

int sh_simd(const struct sh_vm *vm, struct sh_cpu *cpu, __u32 insn)
{
	unsigned int rd = insn & 31, rn = (insn >> 5) & 31, rm = (insn >> 16) & 31;
	__uint128_t *v = cpu->core.fp_regs.vregs;
	union sh_vector a = { v[rn] }, b = { v[rm] }, out;
	unsigned int i;

	if (!sh_simd_enabled(cpu))
		return -EOPNOTSUPP;
	if ((insn & 0xfffffc00) == 0x1e620000) { /* SCVTF Dd, Wn */
		v[rd] = sh_int_to_double(sh_read_x(cpu, rn));
		return SH_ADVANCE;
	}
	if ((insn & 0xfffffc00) == 0x9e660000 || /* FMOV Xd, Dn */
	    (insn & 0xffeffc00) == 0x4e083c00) { /* UMOV Xd, Vn.D[index] */
		sh_write_x(cpu, rd, a.d[(insn >> 20) & 1]);
		return SH_ADVANCE;
	}
	if ((insn & 0xfff8fc00) == 0x4f00e400) { /* MOVI Vd.16B, #imm8 */
		unsigned int imm = ((insn >> 11) & 0xe0) | rn;

		memset(out.b, imm, sizeof(out.b));
	} else if ((insn & 0xffe0fc00) == 0x4e000c00) { /* DUP Vd, Wn/Xn */
		__u64 value = sh_read_x(cpu, rn);

		if (!rm || rm > 8 || (rm & (rm - 1)))
			return -EOPNOTSUPP;
		for (i = 0; i < 16; i += rm)
			memcpy(out.b + i, &value, rm);
	} else {
		switch (insn & 0xffe0fc00) {
		case 0x4e201c00: /* AND */
			out.bits = a.bits & b.bits;
			break;
		case 0x4ea01c00: /* ORR (including MOV) */
			out.bits = a.bits | b.bits;
			break;
		case 0x6e208c00: /* CMEQ .16B */
			for (i = 0; i < 16; i++)
				out.b[i] = a.b[i] == b.b[i] ? 0xff : 0;
			break;
		case 0x4e20bc00: /* ADDP .16B */
			for (i = 0; i < 8; i++) {
				out.b[i] = a.b[2 * i] + a.b[2 * i + 1];
				out.b[i + 8] = b.b[2 * i] + b.b[2 * i + 1];
			}
			break;
		case 0x4ee0bc00: /* ADDP .2D */
			out.d[0] = a.d[0] + a.d[1];
			out.d[1] = b.d[0] + b.d[1];
			break;
		default:
			return -EOPNOTSUPP;
		}
	}
	v[rd] = out.bits;
	return SH_ADVANCE;
}
