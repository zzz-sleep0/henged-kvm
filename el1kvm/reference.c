// SPDX-License-Identifier: GPL-2.0
/* Optional bounded reference implementation. This file and the integer
 * and SIMD decoders are never linked into the EL1 execution backend. */
#include "execute.h"

static int sh_step(const struct sh_vm *vm, struct sh_cpu *cpu,
		   struct kvm_run *run, __u32 insn)
{
	unsigned int rd = insn & 31;
	bool wide = insn >> 31;

	if ((insn & 0xfc000000) == 0xd4000000)
		return sh_trap_insn(vm, cpu, run, insn);
	if ((insn & 0x7e000000) == 0x36000000) { /* TBZ/TBNZ, signed imm14 */
		unsigned int bit = (wide ? 32 : 0) | ((insn >> 19) & 31);
		__u64 imm = (insn >> 5) & 0x3fff;

		if (((sh_read_x(cpu, rd) >> bit) & 1) != ((insn >> 24) & 1))
			return SH_ADVANCE;
		cpu->core.regs.pc += ((imm ^ 0x2000) - 0x2000) << 2;
		return SH_BRANCH;
	}
	if ((insn & 0xff000010) == 0x54000000 || /* B.cond */
	    (insn & 0x7e000000) == 0x34000000) { /* CBZ / CBNZ */
		__u64 imm = (insn >> 5) & 0x7ffff;
		bool take;

		if (insn & (1U << 30)) {
			take = sh_condition(cpu->core.regs.pstate, insn & 15);
		} else {
			__u64 value = sh_read_x(cpu, rd);

			if (!wide)
				value = (__u32)value;
			take = !!value == !!(insn & (1U << 24));
		}
		if (!take)
			return SH_ADVANCE;
		cpu->core.regs.pc += ((imm ^ 0x40000) - 0x40000) << 2;
		return SH_BRANCH;
	}
	if ((insn & 0x7c000000) == 0x14000000) { /* B / BL, signed imm26 */
		__u64 imm = insn & 0x03ffffff;

		if (wide)
			sh_write_x(cpu, 30, cpu->core.regs.pc + 4);
		cpu->core.regs.pc += ((imm ^ 0x02000000) - 0x02000000) << 2;
		return SH_BRANCH;
	}
	if ((insn & 0xbf200000) == 0x0c000000)
		return sh_struct_transfer(vm, cpu, run, insn);
	if ((insn & 0x7e000000) == 0x28000000 || /* LDP/STP W or X */
	    (insn & 0x3e000000) == 0x2c000000)   /* LDP/STP S, D, Q */
		return sh_pair(vm, cpu, run, insn);
	if ((insn & 0xffe07c00) == 0x88007c00 ||  /* STXR / STLXR W */
	    (insn & 0xffff7c00) == 0x885f7c00 ||  /* LDXR / LDAXR W */
	    (insn & 0xfffffc00) == 0x889ffc00 ||  /* STLR W */
	    (insn & 0xfffffc00) == 0x88dffc00)    /* LDAR W */
		return sh_exclusive(vm, cpu, insn);
	if ((insn & 0x3a000000) == 0x38000000 || /* integer or SIMD single transfer */
	    (insn & 0x3f000000) == 0x18000000)   /* literal */
		return sh_transfer(vm, cpu, run, insn);
	if ((insn & 0x0e000000) == 0x0e000000)
		return sh_simd(vm, cpu, insn);
	return sh_integer(cpu, insn);
}

int sh_execute(const struct sh_vm *vm, struct sh_cpu *cpu, struct kvm_run *run)
{
	unsigned int steps;

	for (steps = 0; steps < 1024; steps++) {
		__u64 ipa;
		__u32 insn;
		int ret;

		ret = sh_prepare_entry(vm, cpu, run);
		if (ret)
			return ret;
		ret = sh_access_guest(vm, cpu, SH_FETCH, cpu->core.regs.pc, &ipa, &insn, sizeof(insn));
		if (ret == SH_TRAP)
			continue;
		if (ret)
			return ret;
		cpu->vector_pending = false;
		ret = sh_step(vm, cpu, run, insn);
		if (ret == SH_TRAP)
			continue; /* Faults consume budget but do not retire. */
		if (ret == -EOPNOTSUPP)
			return sh_execution_error(cpu, run, insn);
		/* MMIO retires only on re-entry, when its result is committed. */
		if (ret >= 0 && !cpu->pending.size && !cpu->pending.nisv)
			cpu->stats.instructions++;
		if (ret <= 0)
			return ret;
		if (ret == SH_ADVANCE)
			cpu->core.regs.pc += 4;
	}
	/* This reference implementation bounds work per ioctl. PC is resumable. */
	return -EAGAIN;
}
