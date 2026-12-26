// SPDX-License-Identifier: GPL-2.0
/* KVM_RUN completion and exit protocol. Exactly one execution backend is
 * selected at link time. There is no fallback to the reference interpreter. */
#ifdef __KERNEL__
#include <linux/sched/signal.h>
#endif
#include "execute.h"

/* Only data[] is input on re-entry. The shared page cannot change the
 * destination, length, direction, or PC of the saved access.
 */
static void sh_complete_mmio(struct sh_cpu *cpu, const struct kvm_run *run)
{
	if (cpu->pending.read && cpu->pending.rt != 31) {
		__u64 value = 0;

		memcpy(&value, run->mmio.data, cpu->pending.size);
		sh_write_x(cpu, cpu->pending.rt, sh_load_value(value, cpu->pending.size,
							     cpu->pending.sign));
	}
	cpu->core.regs.pc = cpu->pending.next_pc;
	cpu->pending.size = 0;
#ifndef SH_EL1
	cpu->stats.instructions++;
#endif
}

int sh_prepare_entry(const struct sh_vm *vm, struct sh_cpu *cpu, const struct kvm_run *run)
{
	if (READ_ONCE(run->immediate_exit))
		return -EINTR;
#ifdef __KERNEL__
	if (signal_pending(current))
		return -EINTR;
#endif
	/* Notify the userspace irqchip before retiring another instruction.
	 * Do not trust the writable run page as an acknowledgement.
	 */
	if (sh_timer_levels(cpu) != cpu->reported_irqs)
		return -EINTR;
	cpu->entry_irqs = READ_ONCE(cpu->irq_lines);
	if (cpu->stopped || (cpu->waiting && !cpu->entry_irqs && !cpu->serror_pending))
		return -EAGAIN;
	cpu->waiting = false;
	if (cpu->entry_irqs || cpu->serror_pending)
		sh_take_interrupt(vm, cpu);
	if (cpu->core.regs.pc & 3)
		return -ENOEXEC;
	return 0;
}

int sh_execution_error(struct sh_cpu *cpu, struct kvm_run *run, __u32 insn)
{
	memset(&run->internal, 0, sizeof(run->internal));
	run->emulation_failure.suberror = KVM_INTERNAL_ERROR_EMULATION;
	/* One flag word plus the two-word instruction record. */
	run->emulation_failure.ndata = 3;
	run->emulation_failure.flags = KVM_INTERNAL_ERROR_EMULATION_FLAG_INSTRUCTION_BYTES;
	run->emulation_failure.insn_size = sizeof(insn);
	memcpy(run->emulation_failure.insn_bytes, &insn, sizeof(insn));
	cpu->stats.emulation_failures++;
	run->exit_reason = KVM_EXIT_INTERNAL_ERROR;
	return 0;
}

int sh_run(const struct sh_vm *vm, struct sh_cpu *cpu, struct kvm_run *run)
{
	__u64 previous = cpu->reported_irqs;
	int ret;

	sh_flush_tlb(cpu);
	cpu->stats.run_calls++;
	run->flags = 0;
	run->exit_reason = KVM_EXIT_UNKNOWN;
	/* NISV never implies completion. MMIO is committed before immediate_exit. */
	cpu->pending.nisv = false;
	if (cpu->pending.size)
		sh_complete_mmio(cpu, run);
	ret = sh_execute(vm, cpu, run);
	/* The device bitmap is output on every exit, including MMIO and
	 * immediate_exit. An existing synchronous exit takes precedence.
	 */
	cpu->reported_irqs = sh_timer_levels(cpu);
	if (previous != cpu->reported_irqs)
		cpu->stats.timer_notifications++;
	run->s.regs.device_irq_level = cpu->reported_irqs;
	if (ret == -EINTR)
		run->exit_reason = KVM_EXIT_INTR;
	return ret;
}
