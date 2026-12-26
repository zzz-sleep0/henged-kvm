// SPDX-License-Identifier: GPL-2.0
/* Exception handling shared by EL1 and the software reference. No integer
 * ALU, ordinary branch, or RAM instruction dispatch belongs here. */
#include "execute.h"

/* DCZID_EL0.DZP reports the permission for DC ZVA at the current EL. */
static bool sh_zva_allowed(const struct sh_cpu *cpu)
{
	return (cpu->core.regs.pstate & PSR_MODE_MASK) != PSR_MODE_EL0t ||
	       (cpu->sys.sctlr & (1U << 14)); /* SCTLR_EL1.DZE */
}

static int sh_sysreg(struct sh_cpu *cpu, __u32 insn)
{
	__u64 id = ARM64_SYS_REG(0, 0, 0, 0, 0) | ((insn >> 5) & 0xffff);
	bool write = !(insn & (1U << 21));
	bool el0 = (cpu->core.regs.pstate & PSR_MODE_MASK) == PSR_MODE_EL0t;
	unsigned int rt = insn & 31;
	__u64 value = sh_read_x(cpu, rt), *slot;
	int ret;

	/* No FEAT_IDST. An EL0 identification-register read takes an
	 * undefined instruction exception. Guest Linux implements its
	 * own HWCAP_CPUID policy using the instruction at ELR_EL1. */
	if (el0 && !write && id >= ARM64_SYS_REG(3, 0, 0, 0, 0) &&
	    id <= ARM64_SYS_REG(3, 0, 0, 7, 7))
		return sh_undefined(cpu);
	switch (id) {
	case ARM64_SYS_REG(3, 3, 0, 0, 1): /* CTR_EL0 */
		if (write)
			return -EOPNOTSUPP;
		if (el0 && !(cpu->sys.sctlr & (1U << 15))) /* UCT */
			return sh_sys64_trap(cpu, insn);
		if (!sh_fixed_sysreg(cpu, id, &value))
			return -EOPNOTSUPP;
		sh_write_x(cpu, rt, value);
		return SH_ADVANCE;
	case ARM64_SYS_REG(3, 3, 0, 0, 7): /* DCZID_EL0 */
		if (write)
			return -EOPNOTSUPP;
		sh_write_x(cpu, rt, SH_DCZID | (sh_zva_allowed(cpu) ? 0 : 1U << 4));
		return SH_ADVANCE;
	case ARM64_SYS_REG(3, 0, 4, 2, 2): /* CurrentEL */
		if (el0 || write)
			return -EOPNOTSUPP;
		sh_write_x(cpu, rt, 4); /* this model implements only EL1 and EL0 */
		return SH_ADVANCE;
	case ARM64_SYS_REG(3, 3, 4, 2, 1): /* DAIF */
		if (el0)
			return -EOPNOTSUPP;
		if (write)
			cpu->core.regs.pstate = (cpu->core.regs.pstate & ~0x3c0ULL) | (value & 0x3c0);
		else
			sh_write_x(cpu, rt, cpu->core.regs.pstate & 0x3c0);
		return SH_ADVANCE;
	case ARM64_SYS_REG(3, 3, 4, 2, 0): /* NZCV, accessible at EL0 too */
		if (write)
			cpu->core.regs.pstate = (cpu->core.regs.pstate & ~0xf0000000ULL) |
				(value & 0xf0000000ULL);
		else
			sh_write_x(cpu, rt, cpu->core.regs.pstate & 0xf0000000ULL);
		return SH_ADVANCE;
	case ARM64_SYS_REG(3, 3, 4, 4, 0): /* FPCR */
	case ARM64_SYS_REG(3, 3, 4, 4, 1): { /* FPSR */
		__u32 *fp = id & 1 ? &cpu->core.fp_regs.fpsr : &cpu->core.fp_regs.fpcr;

		if (!sh_simd_enabled(cpu))
			return -EOPNOTSUPP;
		if (write)
			*fp = value;
		else
			sh_write_x(cpu, rt, *fp);
		return SH_ADVANCE;
	}
	case ARM64_SYS_REG(3, 3, 13, 0, 2): /* TPIDR_EL0 */
		slot = &cpu->sys.tpidr_el0;
		break;
	case ARM64_SYS_REG(3, 3, 13, 0, 3): /* TPIDRRO_EL0 */
		if (el0 && write)
			return -EOPNOTSUPP;
		slot = &cpu->sys.tpidrro_el0;
		break;
	case ARM64_SYS_REG(3, 0, 13, 0, 4): /* TPIDR_EL1 */
		slot = &cpu->sys.tpidr_el1;
		break;
	case ARM64_SYS_REG(3, 0, 13, 0, 1): /* CONTEXTIDR_EL1 */
		slot = &cpu->sys.contextidr;
		break;
	case ARM64_SYS_REG(2, 0, 0, 0, 4): /* DBGBVR0_EL1 */
	case ARM64_SYS_REG(2, 0, 0, 0, 5): /* DBGBCR0_EL1 */
	case ARM64_SYS_REG(2, 0, 0, 0, 6): /* DBGWVR0_EL1 */
	case ARM64_SYS_REG(2, 0, 0, 0, 7): /* DBGWCR0_EL1 */
		/* DFR0 reports one pair of each kind. Linux clears them at
		 * CPU bring-up. Support the reset state only, entirely in
		 * software, and reject attempts to program a comparator. */
		if (el0 || (write && value))
			return -EOPNOTSUPP;
		if (!write)
			sh_write_x(cpu, rt, 0);
		return SH_ADVANCE;
	case ARM64_SYS_REG(2, 0, 0, 2, 2): /* MDSCR_EL1, virtual debug state only */
		slot = &cpu->sys.mdscr;
		break;
	case ARM64_SYS_REG(2, 0, 1, 0, 4): /* OSLAR_EL1 */
		slot = &cpu->sys.oslar;
		break;
	case ARM64_SYS_REG(2, 0, 1, 3, 4): /* OSDLR_EL1 */
		slot = &cpu->sys.osdlr;
		break;
	case ARM64_SYS_REG(3, 0, 2, 0, 1): /* TTBR1_EL1 */
		slot = &cpu->sys.ttbr1;
		break;
	case ARM64_SYS_REG(3, 2, 0, 0, 0): /* CSSELR_EL1 */
		slot = &cpu->sys.csselr;
		value &= 15;
		break;
	case ARM64_SYS_REG(3, 0, 7, 4, 0): /* PAR_EL1 */
		slot = &cpu->sys.par;
		break;
	case ARM64_SYS_REG(3, 0, 0, 0, 6): /* REVIDR_EL1 */
	case ARM64_SYS_REG(3, 1, 0, 0, 1): /* CLIDR_EL1 */
	case ARM64_SYS_REG(3, 1, 0, 0, 0): /* CCSIDR_EL1 */
		if (el0 || write)
			return -EOPNOTSUPP;
		/* Unified L1, 64-byte lines, 128 sets, 4 ways. The cache
		 * geometry is synthetic, independent of the physical CPU. */
		value = 0;
		if (id == ARM64_SYS_REG(3, 1, 0, 0, 1))
			value = (1U << 27) | (1U << 24) | (1U << 21) | 4;
		else if (id == ARM64_SYS_REG(3, 1, 0, 0, 0) && !cpu->sys.csselr)
			value = (127U << 13) | (3U << 3) | 2;
		sh_write_x(cpu, rt, value);
		return SH_ADVANCE;
	case ARM64_SYS_REG(3, 0, 1, 0, 0): /* SCTLR_EL1 */
		slot = &cpu->sys.sctlr;
		break;
	case ARM64_SYS_REG(3, 0, 1, 0, 2): /* CPACR_EL1 */
		slot = &cpu->sys.cpacr;
		break;
	case ARM64_SYS_REG(3, 0, 4, 1, 0): /* SP_EL0 with SP_EL1 selected */
		if ((cpu->core.regs.pstate & PSR_MODE_MASK) != PSR_MODE_EL1h)
			return -EOPNOTSUPP;
		slot = &cpu->core.regs.sp;
		break;
	case ARM64_SYS_REG(3, 0, 2, 0, 0): /* TTBR0_EL1 */
		slot = &cpu->sys.ttbr0;
		break;
	case ARM64_SYS_REG(3, 0, 2, 0, 2): /* TCR_EL1 */
		slot = &cpu->sys.tcr;
		break;
	case ARM64_SYS_REG(3, 0, 10, 2, 0): /* MAIR_EL1 */
		slot = &cpu->sys.mair;
		break;
	case ARM64_SYS_REG(3, 0, 12, 0, 0): /* VBAR_EL1 */
		slot = &cpu->sys.vbar;
		value &= ~0x7ffULL;
		break;
	case ARM64_SYS_REG(3, 0, 5, 2, 0): /* ESR_EL1 */
		slot = &cpu->sys.esr;
		break;
	case ARM64_SYS_REG(3, 0, 6, 0, 0): /* FAR_EL1 */
		slot = &cpu->sys.far;
		break;
	case ARM64_SYS_REG(3, 0, 4, 0, 0): /* SPSR_EL1 */
		slot = &cpu->core.spsr[KVM_SPSR_EL1];
		break;
	case ARM64_SYS_REG(3, 0, 4, 0, 1): /* ELR_EL1 */
		slot = &cpu->core.elr_el1;
		break;
	case ARM64_SYS_REG(3, 0, 14, 1, 0): /* CNTKCTL_EL1 */
		slot = &cpu->sys.cntkctl;
		break;
	default:
		if (!el0 && !write && sh_fixed_sysreg(cpu, id, &value)) {
			sh_write_x(cpu, rt, value);
			return SH_ADVANCE;
		}
		/* A missing descriptor in the virtual CPU is an architectural
		 * UNDEF. Keep errors from recognized operations distinct. */
		ret = sh_timer_reg(cpu, id, write, &value, true);

		if (ret == -ENOENT)
			return sh_undefined(cpu);
		if (ret)
			return ret;
		if (!write)
			sh_write_x(cpu, rt, value);
		return SH_ADVANCE;
	}
	if (el0 && slot != &cpu->sys.tpidr_el0 && slot != &cpu->sys.tpidrro_el0)
		return -EOPNOTSUPP;
	if (write) {
		if (slot == &cpu->sys.sctlr || slot == &cpu->sys.tcr ||
		    slot == &cpu->sys.ttbr0 || slot == &cpu->sys.ttbr1)
			sh_flush_tlb(cpu);
		*slot = value;
	} else {
		sh_write_x(cpu, rt, *slot);
	}
	return SH_ADVANCE;
}

#ifdef SH_EL1
/* An active window pins the current view, but does not serialize shared
 * translations, clocks or a peer's statistics reader. Only use this for
 * EL1h operations whose normal decoder touches private scalar state and
 * cannot fault, sleep, change translation context or take an exception.
 * In particular, even TTBR writes can race with a broadcast software TLBI. */
bool sh_local_sysreg(struct sh_cpu *cpu, __u32 insn)
{
	__u64 id = ARM64_SYS_REG(0, 0, 0, 0, 0) | ((insn >> 5) & 0xffff);

	if ((insn & 0xffd00000) != 0xd5100000 ||
	    (cpu->core.regs.pstate & PSR_MODE_MASK) != PSR_MODE_EL1h)
		return false;
	switch (id) {
	case SH_MPIDR:
	case ARM64_SYS_REG(3, 0, 2, 0, 0): /* TTBR0_EL1 */
	case ARM64_SYS_REG(3, 0, 2, 0, 1): /* TTBR1_EL1 */
	case ARM64_SYS_REG(3, 0, 2, 0, 2): /* TCR_EL1 */
		if (!(insn & (1U << 21)))
			return false;
		break;
	case ARM64_SYS_REG(3, 3, 13, 0, 2): /* TPIDR_EL0 */
	case ARM64_SYS_REG(3, 3, 13, 0, 3): /* TPIDRRO_EL0 */
	case ARM64_SYS_REG(3, 0, 13, 0, 4): /* TPIDR_EL1 */
	case ARM64_SYS_REG(3, 0, 13, 0, 1): /* CONTEXTIDR_EL1 */
	case ARM64_SYS_REG(3, 0, 4, 1, 0): /* SP_EL0 (inactive) */
	case ARM64_SYS_REG(3, 0, 4, 0, 0): /* SPSR_EL1 */
	case ARM64_SYS_REG(3, 0, 4, 0, 1): /* ELR_EL1 */
	case ARM64_SYS_REG(3, 0, 5, 2, 0): /* ESR_EL1 */
	case ARM64_SYS_REG(3, 0, 6, 0, 0): /* FAR_EL1 */
	case ARM64_SYS_REG(3, 0, 12, 0, 0): /* VBAR_EL1 */
	case ARM64_SYS_REG(3, 0, 14, 1, 0): /* CNTKCTL_EL1 */
		break;
	default:
		return false;
	}
	return sh_sysreg(cpu, insn) == SH_ADVANCE;
}
#endif

/* All affinity fields above Aff0 are zero in this topology. The VM
 * mutex serializes competing CPU_ON requests with CPU_OFF and INIT. */
static int sh_cpu_on(const struct sh_vm *vm, __u64 affinity, __u64 pc, __u64 context,
		     bool legacy)
{
	struct sh_cpu *target;

	if (affinity >= SH_MAX_VCPUS)
		return PSCI_RET_INVALID_PARAMS;
	target = vm->cpus[affinity];
	if (!target || !target->initialized)
		return PSCI_RET_INVALID_PARAMS;
	if (!target->stopped)
		return legacy ? PSCI_RET_INVALID_PARAMS : PSCI_RET_ALREADY_ON;
	if ((pc & 3) || pc >= vm->ipa_limit)
		return PSCI_RET_INVALID_PARAMS;
#ifdef SH_EL1
	sh_el1_reset(vm->el1, target->id);
#endif
	sh_reset_cpu(target);
	target->core.regs.pc = pc;
	target->core.regs.regs[0] = context;
	sh_wake_cpu(vm, target->id);
	return PSCI_RET_SUCCESS;
}

static int sh_affinity_info(const struct sh_vm *vm, __u64 affinity, __u64 level)
{
	int result = PSCI_RET_INVALID_PARAMS;
	unsigned int i;

	if (level > 3 || (affinity & ~0xff00ffffffULL))
		return result;
	for (i = 0; i < SH_MAX_VCPUS; i++) {
		struct sh_cpu *target = vm->cpus[i];

		if (!target || !target->initialized || ((affinity ^ i) >> (8 * level)))
			continue;
		if (!target->stopped)
			return PSCI_0_2_AFFINITY_LEVEL_ON;
		result = PSCI_0_2_AFFINITY_LEVEL_OFF;
	}
	return result;
}

static int sh_psci(const struct sh_vm *vm, struct sh_cpu *cpu, struct kvm_run *run)
{
	__u64 *x = cpu->core.regs.regs;
	__u32 fn = x[0], event = 0;
	__u64 affinity = x[1], arg2 = x[2], context = x[3];
	unsigned int i;
	__s64 result = PSCI_RET_NOT_SUPPORTED;

	if ((cpu->core.regs.pstate & PSR_MODE_MASK) == PSR_MODE_EL0t)
		return -EOPNOTSUPP;
	cpu->stats.hvc_exit_stat++;
	if (sh_psci_version(cpu) == PSCI_VERSION(0, 1)) {
		if (fn == KVM_PSCI_FN_CPU_OFF) {
			cpu->stopped = true;
			result = PSCI_RET_SUCCESS;
		} else if (fn == KVM_PSCI_FN_CPU_ON) {
			result = sh_cpu_on(vm, affinity, arg2, context, true);
		}
		goto finish;
	}
	if (!(fn & PSCI_0_2_64BIT)) {
		affinity = (__u32)affinity;
		arg2 = (__u32)arg2;
		context = (__u32)context;
	}
	switch (fn) {
	case PSCI_0_2_FN_PSCI_VERSION:
		result = sh_psci_version(cpu);
		break;
	case PSCI_0_2_FN_CPU_OFF:
		cpu->stopped = true;
		result = PSCI_RET_SUCCESS;
		break;
	case PSCI_0_2_FN_CPU_SUSPEND:
	case PSCI_0_2_FN64_CPU_SUSPEND:
		cpu->waiting = true;
		result = PSCI_RET_SUCCESS;
		break;
	case PSCI_0_2_FN_CPU_ON:
	case PSCI_0_2_FN64_CPU_ON:
		result = sh_cpu_on(vm, affinity, arg2, context, false);
		break;
	case PSCI_0_2_FN_AFFINITY_INFO:
	case PSCI_0_2_FN64_AFFINITY_INFO:
		result = sh_affinity_info(vm, affinity, arg2);
		break;
	case PSCI_0_2_FN_MIGRATE_INFO_TYPE:
		result = PSCI_0_2_TOS_MP;
		break;
	case PSCI_0_2_FN_SYSTEM_OFF:
	case PSCI_0_2_FN_SYSTEM_RESET:
		event = fn == PSCI_0_2_FN_SYSTEM_OFF ? KVM_SYSTEM_EVENT_SHUTDOWN :
			KVM_SYSTEM_EVENT_RESET;
		result = PSCI_RET_INTERNAL_FAILURE; /* If userspace resumes after the event */
		break;
	}
finish:
	x[0] = result;
	x[1] = x[2] = x[3] = 0;
	if (!event)
		return SH_ADVANCE;
	cpu->core.regs.pc += 4;
#ifdef SH_EL1
	sh_el1_drain(vm->el1);
#endif
	for (i = 0; i < SH_MAX_VCPUS; i++) {
		if (vm->cpus[i]) {
			vm->cpus[i]->stopped = true;
			sh_wake_cpu(vm, i);
		}
	}
	memset(&run->system_event, 0, sizeof(run->system_event));
	run->system_event.type = event;
	run->system_event.ndata = 1;
	cpu->stats.system_events++;
	run->exit_reason = KVM_EXIT_SYSTEM_EVENT;
	return SH_EXIT;
}

int sh_trap_insn(const struct sh_vm *vm, struct sh_cpu *cpu,
		 struct kvm_run *run, __u32 insn)
{
	unsigned int rd = insn & 31;

	if ((insn & 0xffe0001f) == 0xd4000001) { /* SVC #imm16 */
		sh_take_svc(cpu, (insn >> 5) & 0xffff);
		return SH_BRANCH;
	}
	if (insn == 0xd4000002) /* HVC #0 */
		return sh_psci(vm, cpu, run);
	if (insn == 0xd503207f) { /* WFI */
		if ((cpu->core.regs.pstate & PSR_MODE_MASK) == PSR_MODE_EL0t)
			return -EOPNOTSUPP;
		cpu->waiting = true;
		cpu->stats.wfi_exit_stat++;
		return SH_ADVANCE;
	}
	/* No native cache or TLB maintenance is performed on behalf of a guest. */
	if (sh_guest_hint(insn) || insn == 0xd503201f || insn == 0xd503229f || /* NOP, CSDB */
	    insn == 0xd5033fdf || /* ISB */
	    (insn & 0xfffff0df) == 0xd503309f) /* DSB / DMB */
		return SH_ADVANCE;
	if ((insn & ~31U) == 0xd50b7420) { /* DC ZVA, DCZID_EL0.BS = 4 */
		__u8 zero[64] = { 0 };
		__u64 addr = sh_read_x(cpu, rd) & ~63ULL, ipa;
		int ret;

		if (!sh_zva_allowed(cpu))
			return -EOPNOTSUPP;
		ret = sh_access_guest(vm, cpu, SH_STORE, addr, &ipa, zero, sizeof(zero));
		if (ret == -ENOENT)
			return -EOPNOTSUPP;
		return ret ? ret : SH_ADVANCE;
	}
	if (sh_tlbi_all(insn) || sh_tlbi_asid(insn) || sh_tlbi_va(insn)) {
		if ((cpu->core.regs.pstate & PSR_MODE_MASK) == PSR_MODE_EL0t)
			return -EOPNOTSUPP;
		/* IS invalidates the other vCPUs' software translations too. */
		if (!(insn & 0x400)) {
			for (unsigned int i = 0; i < SH_MAX_VCPUS; i++)
				if (vm->cpus[i])
					sh_flush_tlb(vm->cpus[i]);
		} else {
			sh_flush_tlb(cpu);
		}
		return SH_ADVANCE;
	}
	if (sh_ic_all(insn) || (insn & ~31U) == 0xd5087620) /* DC IVAC */
		return (cpu->core.regs.pstate & PSR_MODE_MASK) == PSR_MODE_EL0t ?
			sh_undefined(cpu) : SH_ADVANCE;
	if ((insn & ~31U) == 0xd50b7520 || sh_dc_maint(insn)) {
		__u64 ipa;
		int ret;

		if ((cpu->core.regs.pstate & PSR_MODE_MASK) != PSR_MODE_EL0t)
			return SH_ADVANCE;
		/* UCI gates DC CVAU/CVAC/CIVAC and IC IVAU separately from
		 * UCT (CTR) and DZE (ZVA). A trap precedes address translation.
		 * Guest stores already retire executable aliases. For IC IVAU
		 * the native caller also checks the contents of the pinned page.
		 * Never issue a cache operation on a host VA for the guest. */
		if (!(cpu->sys.sctlr & (1U << 26)))
			return sh_sys64_trap(cpu, insn);
		ret = sh_resolve(vm, cpu, SH_LOAD, sh_read_x(cpu, rd), &ipa);
		if (ret == SH_TRAP)
			cpu->sys.esr |= 1U << 8; /* Data Abort, CM */
		return ret ? ret : SH_ADVANCE;
	}
	if ((insn & 0xfffffc1f) == 0xd65f0000 || /* RET Xn */
	    (insn & 0xffdffc1f) == 0xd61f0000) { /* BR / BLR */
		__u64 target = sh_read_x(cpu, (insn >> 5) & 31);

		if (insn & (1U << 21))
			sh_write_x(cpu, 30, cpu->core.regs.pc + 4);
		cpu->core.regs.pc = target;
		return SH_BRANCH;
	}
	if ((insn & 0xffd00000) == 0xd5100000) /* MRS/MSR, op0 = 2 or 3 */
		return sh_sysreg(cpu, insn);
	if ((insn & 0xfffff0ff) == 0xd503305f) { /* CLREX */
		cpu->exclusive.valid = false;
		return SH_ADVANCE;
	}
	if (insn == 0xd69f03e0) { /* ERET */
		__u64 state = cpu->core.spsr[KVM_SPSR_EL1];

		if ((cpu->core.regs.pstate & PSR_MODE_MASK) == PSR_MODE_EL0t ||
		    !sh_valid_pstate(state) || (cpu->core.elr_el1 & 3))
			return -EOPNOTSUPP;
		cpu->exclusive.valid = false;
		sh_flush_tlb(cpu);
		cpu->core.regs.pstate = state;
		cpu->core.regs.pc = cpu->core.elr_el1;
		return SH_BRANCH;
	}
	if ((insn & 0xfffff0df) == 0xd50340df) { /* DAIFSet / DAIFClr */
		__u64 mask = ((insn >> 8) & 15) << 6;

		if ((cpu->core.regs.pstate & PSR_MODE_MASK) == PSR_MODE_EL0t)
			return -EOPNOTSUPP;
		if (insn & 32)
			cpu->core.regs.pstate &= ~mask;
		else
			cpu->core.regs.pstate |= mask;
		return SH_ADVANCE;
	}
	return -EOPNOTSUPP;
}
