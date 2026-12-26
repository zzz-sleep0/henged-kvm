// SPDX-License-Identifier: GPL-2.0
/* Vector selection and exception state only affect the AArch64 software model. */
#ifdef __KERNEL__
#include <linux/kernel.h>
#include <linux/errno.h>
#else
#include "tests/uaccess.h"
#endif
#include "uapi.h"

#define SH_ESR_IL (1U << 25)
#define SH_EC_SVC64 0x15U
#define SH_EC_IABT_LOW 0x20U
#define SH_EC_IABT_CUR 0x21U
#define SH_EC_DABT_LOW 0x24U
#define SH_EC_DABT_CUR 0x25U
#define SH_EC_SERROR 0x2fU
#define SH_FSC_EXTABT 0x10U

static void sh_vector(struct sh_cpu *cpu, unsigned int offset, __u64 return_pc)
{
	__u64 state = cpu->core.regs.pstate;

	if ((state & PSR_MODE_MASK) == PSR_MODE_EL0t)
		offset += 0x400;
	else if ((state & PSR_MODE_MASK) == PSR_MODE_EL1h)
		offset += 0x200;
	cpu->core.spsr[KVM_SPSR_EL1] = state;
	cpu->core.elr_el1 = return_pc;
	cpu->core.regs.pstate = (state & 0xf0000000ULL) | PSR_MODE_EL1h |
		PSR_D_BIT | PSR_A_BIT | PSR_I_BIT | PSR_F_BIT;
	cpu->core.regs.pc = (cpu->sys.vbar & ~0x7ffULL) + offset;
	cpu->exclusive.valid = false;
	cpu->vector_pending = true;
}

int sh_undefined(struct sh_cpu *cpu)
{
	/* EC_UNKNOWN, 32-bit A64 instruction. The guest handler must see
	 * the original PC and decide whether to emulate or signal. */
	cpu->sys.esr = SH_ESR_IL;
	sh_vector(cpu, 0, cpu->core.regs.pc);
	return SH_TRAP;
}

/* Repack the trapped system instruction into the guest SYS64 ISS.
 * The instruction has not completed. Let the guest handle it at ELR. */
int sh_sys64_trap(struct sh_cpu *cpu, __u32 insn)
{
	cpu->sys.esr = (0x18U << 26) | SH_ESR_IL |
		(((insn >> 19) & 3) << 20) | (((insn >> 5) & 7) << 17) |
		(((insn >> 16) & 7) << 14) | (((insn >> 12) & 15) << 10) |
		((insn & 31) << 5) | (((insn >> 8) & 15) << 1) | ((insn >> 21) & 1);
	sh_vector(cpu, 0, cpu->core.regs.pc);
	return SH_TRAP;
}

void sh_take_svc(struct sh_cpu *cpu, __u16 imm)
{
	/* A64 SVC is a completed instruction, so ERET resumes after it. */
	cpu->sys.esr = (SH_EC_SVC64 << 26) | SH_ESR_IL | imm;
	cpu->stats.svc_exceptions++;
	sh_vector(cpu, 0, cpu->core.regs.pc + 4);
}

int sh_memory_abort(struct sh_cpu *cpu, enum sh_access access, __u64 va,
		    __u64 pc, unsigned int fsc)
{
	bool lower = (cpu->core.regs.pstate & PSR_MODE_MASK) == PSR_MODE_EL0t;
	__u64 ec;

	/* Preserve the original syndrome if the vector itself cannot be
	 * fetched. A VMM can repair the mapping, then retry at the vector.
	 */
	if (access == SH_FETCH && cpu->vector_pending)
		return -ENOEXEC;
	if (access == SH_FETCH)
		ec = lower ? SH_EC_IABT_LOW : SH_EC_IABT_CUR;
	else
		ec = lower ? SH_EC_DABT_LOW : SH_EC_DABT_CUR;
	cpu->sys.esr = (ec << 26) | SH_ESR_IL | fsc | (access == SH_STORE ? 1U << 6 : 0);
	cpu->sys.far = va;
	sh_vector(cpu, 0, pc);
	return SH_TRAP;
}

int sh_set_events(struct sh_cpu *cpu, const struct kvm_vcpu_events *events)
{
	bool abort = events->exception.ext_dabt_pending;
	unsigned int i;

	for (i = 0; i < ARRAY_SIZE(events->reserved); i++)
		if (events->reserved[i])
			return -EINVAL;
	for (i = 0; i < ARRAY_SIZE(events->exception.pad); i++)
		if (events->exception.pad[i])
			return -EINVAL;
	/* Validate the entire request before changing either event. This CPU
	 * does not advertise the RAS feature or a user-defined SError ESR.
	 */
	if (events->exception.serror_has_esr ||
	    (abort && !cpu->pending.size && !cpu->pending.nisv))
		return -EINVAL;
	if (events->exception.serror_pending)
		cpu->serror_pending = true; /* a SET with zero cannot cancel an SError */
	if (abort) {
		/* Consume the fault now, before re-entry can complete a stale
		 * MMIO read. Both the address and PC come from private state.
		 */
		/* Android 6.1 inject_abt64 sets no WnR for a VMM-injected abort. */
		sh_memory_abort(cpu, SH_LOAD, cpu->pending.va, cpu->pending.next_pc - 4,
				SH_FSC_EXTABT);
		cpu->pending.size = 0;
		cpu->pending.nisv = false;
	}
	return 0;
}

void sh_take_interrupt(const struct sh_vm *vm, struct sh_cpu *cpu)
{
	__u64 state = cpu->core.regs.pstate;

	if (cpu->serror_pending && !(state & PSR_A_BIT)) {
		cpu->serror_pending = false;
		cpu->sys.esr = (SH_EC_SERROR << 26) | SH_ESR_IL;
		sh_vector(cpu, 0x180, cpu->core.regs.pc);
	} else if ((cpu->entry_irqs & (1U << KVM_ARM_IRQ_CPU_FIQ)) && !(state & PSR_F_BIT)) {
		cpu->stats.fiq_injections++;
		sh_vector(cpu, 0x100, cpu->core.regs.pc);
	} else if ((cpu->entry_irqs & (1U << KVM_ARM_IRQ_CPU_IRQ)) && !(state & PSR_I_BIT)) {
		cpu->stats.irq_injections++;
		sh_vector(cpu, 0x80, cpu->core.regs.pc);
	}
}
