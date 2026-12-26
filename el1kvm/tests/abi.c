// SPDX-License-Identifier: GPL-2.0
/* Compare only fields/constants used across the kernel/userspace boundary. */
#ifdef __KERNEL__
#include <linux/kernel.h>
#include <uapi/linux/kvm.h>
#include <uapi/linux/psci.h>
#else
#include <stddef.h>
#include <linux/kvm.h>
#include <linux/psci.h>
#endif

#define LAYOUT(type) sizeof(struct type), __alignof__(struct type)
#define OFFSET(type, member) offsetof(struct type, member)
#define RUN(member) OFFSET(kvm_run, member)

static const __u64 abi[] __attribute__((used, section(".sh_abi"))) = {
	KVM_API_VERSION, KVM_GET_API_VERSION, KVM_GET_VCPU_MMAP_SIZE,
	KVM_CHECK_EXTENSION, KVM_CREATE_VM, KVM_CREATE_VCPU, KVM_ARM_PREFERRED_TARGET,
	KVM_SET_USER_MEMORY_REGION, KVM_ARM_VCPU_INIT, KVM_GET_ONE_REG, KVM_SET_ONE_REG,
	KVM_GET_REG_LIST, KVM_SET_DEVICE_ATTR, KVM_GET_DEVICE_ATTR, KVM_HAS_DEVICE_ATTR,
	KVM_RUN, KVM_CAP_ONE_REG, KVM_CAP_IMMEDIATE_EXIT, KVM_CAP_CHECK_EXTENSION_VM,
	KVM_CAP_NR_VCPUS, KVM_CAP_MAX_VCPUS, KVM_CAP_MAX_VCPU_ID, KVM_CAP_USER_MEMORY,
	KVM_CAP_NR_MEMSLOTS, KVM_CAP_ARM_VM_IPA_SIZE, KVM_ARM_TARGET_GENERIC_V8,
	KVM_CAP_READONLY_MEM, KVM_MEM_READONLY, KVM_CAP_DESTROY_MEMORY_REGION_WORKS,
	KVM_CAP_MANUAL_DIRTY_LOG_PROTECT2, KVM_MEM_LOG_DIRTY_PAGES,
	KVM_DIRTY_LOG_MANUAL_PROTECT_ENABLE, KVM_DIRTY_LOG_INITIALLY_SET,
	KVM_GET_DIRTY_LOG, LAYOUT(kvm_dirty_log), OFFSET(kvm_dirty_log, slot),
	OFFSET(kvm_dirty_log, dirty_bitmap), KVM_CLEAR_DIRTY_LOG, LAYOUT(kvm_clear_dirty_log),
	OFFSET(kvm_clear_dirty_log, slot), OFFSET(kvm_clear_dirty_log, num_pages),
	OFFSET(kvm_clear_dirty_log, first_page), OFFSET(kvm_clear_dirty_log, dirty_bitmap),
	OFFSET(kvm_enable_cap, args),
	KVM_CAP_DEVICE_CTRL, KVM_CREATE_DEVICE, KVM_CREATE_DEVICE_TEST, LAYOUT(kvm_create_device),
	KVM_IOEVENTFD, KVM_CAP_IOEVENTFD, KVM_CAP_IOEVENTFD_ANY_LENGTH,
	KVM_IOEVENTFD_FLAG_DATAMATCH, KVM_IOEVENTFD_FLAG_DEASSIGN,
	LAYOUT(kvm_ioeventfd), OFFSET(kvm_ioeventfd, addr), OFFSET(kvm_ioeventfd, len),
	OFFSET(kvm_ioeventfd, fd), OFFSET(kvm_ioeventfd, flags),
	KVM_CAP_JOIN_MEMORY_REGIONS_WORKS, KVM_CAP_INTERNAL_ERROR_DATA,
	KVM_INTERNAL_ERROR_EMULATION_FLAG_INSTRUCTION_BYTES, RUN(emulation_failure.flags),
	RUN(emulation_failure.insn_size), RUN(emulation_failure.insn_bytes),
	KVM_EXIT_MMIO, KVM_EXIT_INTERNAL_ERROR, KVM_INTERNAL_ERROR_EMULATION,
	LAYOUT(kvm_run), RUN(immediate_exit), RUN(exit_reason), RUN(flags),
	RUN(mmio.phys_addr), RUN(mmio.data), RUN(mmio.len), RUN(mmio.is_write),
	RUN(internal.suberror), RUN(internal.ndata), RUN(internal.data),
	LAYOUT(kvm_regs), OFFSET(kvm_regs, regs.sp), OFFSET(kvm_regs, regs.pc),
	OFFSET(kvm_regs, regs.pstate), OFFSET(kvm_regs, sp_el1), OFFSET(kvm_regs, elr_el1),
	OFFSET(kvm_regs, spsr), OFFSET(kvm_regs, fp_regs.vregs),
	OFFSET(kvm_regs, fp_regs.fpsr), OFFSET(kvm_regs, fp_regs.fpcr),
	LAYOUT(kvm_vcpu_init), OFFSET(kvm_vcpu_init, features), LAYOUT(kvm_device_attr),
	LAYOUT(kvm_reg_list), OFFSET(kvm_reg_list, reg), LAYOUT(kvm_one_reg),
	OFFSET(kvm_one_reg, addr), LAYOUT(kvm_userspace_memory_region),
	OFFSET(kvm_userspace_memory_region, flags), OFFSET(kvm_userspace_memory_region, guest_phys_addr),
	OFFSET(kvm_userspace_memory_region, memory_size), OFFSET(kvm_userspace_memory_region, userspace_addr),
	KVM_REG_ARM64, KVM_REG_ARM_CORE, KVM_REG_SIZE_U32, KVM_REG_SIZE_U64, KVM_REG_SIZE_U128,
	KVM_CAP_VCPU_EVENTS, KVM_GET_VCPU_EVENTS, KVM_SET_VCPU_EVENTS, LAYOUT(kvm_vcpu_events),
	OFFSET(kvm_vcpu_events, exception.serror_pending), OFFSET(kvm_vcpu_events, exception.serror_has_esr),
	OFFSET(kvm_vcpu_events, exception.ext_dabt_pending), OFFSET(kvm_vcpu_events, exception.pad),
	OFFSET(kvm_vcpu_events, exception.serror_esr), OFFSET(kvm_vcpu_events, reserved),
	KVM_CAP_ARM_INJECT_EXT_DABT, KVM_CAP_ARM_NISV_TO_USER, KVM_CAP_ENABLE_CAP_VM, KVM_ENABLE_CAP,
	LAYOUT(kvm_enable_cap), OFFSET(kvm_enable_cap, cap), OFFSET(kvm_enable_cap, flags),
	KVM_EXIT_ARM_NISV, RUN(arm_nisv.esr_iss), RUN(arm_nisv.fault_ipa),
	KVM_CAP_BINARY_STATS_FD, KVM_GET_STATS_FD, LAYOUT(kvm_stats_header),
	OFFSET(kvm_stats_header, flags), OFFSET(kvm_stats_header, name_size),
	OFFSET(kvm_stats_header, num_desc), OFFSET(kvm_stats_header, id_offset),
	OFFSET(kvm_stats_header, desc_offset), OFFSET(kvm_stats_header, data_offset),
	LAYOUT(kvm_stats_desc), OFFSET(kvm_stats_desc, flags), OFFSET(kvm_stats_desc, exponent),
	OFFSET(kvm_stats_desc, size), OFFSET(kvm_stats_desc, offset), OFFSET(kvm_stats_desc, bucket_size),
	OFFSET(kvm_stats_desc, name), KVM_STATS_TYPE_CUMULATIVE, KVM_STATS_UNIT_NONE, KVM_STATS_BASE_POW10,
	KVM_CAP_MP_STATE, KVM_GET_MP_STATE, KVM_SET_MP_STATE, LAYOUT(kvm_mp_state),
	KVM_MP_STATE_RUNNABLE, KVM_MP_STATE_STOPPED, KVM_CAP_SYSTEM_EVENT_DATA,
	KVM_EXIT_SYSTEM_EVENT, KVM_SYSTEM_EVENT_SHUTDOWN, KVM_SYSTEM_EVENT_RESET,
	RUN(system_event.type), RUN(system_event.ndata), RUN(system_event.data),
	KVM_CAP_ARM_PSCI, KVM_CAP_ARM_PSCI_0_2, KVM_REG_ARM_PSCI_VERSION,
	KVM_ARM_VCPU_POWER_OFF, KVM_ARM_VCPU_PSCI_0_2, KVM_PSCI_FN_CPU_OFF, KVM_PSCI_FN_CPU_ON,
	PSCI_0_2_FN_PSCI_VERSION, PSCI_0_2_FN_CPU_SUSPEND, PSCI_0_2_FN64_CPU_SUSPEND,
	PSCI_0_2_FN_CPU_OFF, PSCI_0_2_FN_CPU_ON, PSCI_0_2_FN64_CPU_ON,
	PSCI_0_2_FN_AFFINITY_INFO, PSCI_0_2_FN64_AFFINITY_INFO,
	PSCI_0_2_FN_MIGRATE_INFO_TYPE, PSCI_0_2_FN_SYSTEM_OFF, PSCI_0_2_FN_SYSTEM_RESET,
	KVM_CAP_ARM_USER_IRQ, KVM_CAP_ARM_IRQ_LINE_LAYOUT_2, KVM_IRQ_LINE,
	LAYOUT(kvm_irq_level), OFFSET(kvm_irq_level, irq), OFFSET(kvm_irq_level, level),
	KVM_ARM_IRQ_VCPU2_SHIFT, KVM_ARM_IRQ_TYPE_SHIFT, KVM_ARM_IRQ_VCPU_SHIFT,
	KVM_ARM_IRQ_NUM_SHIFT, KVM_ARM_IRQ_VCPU2_MASK, KVM_ARM_IRQ_TYPE_MASK,
	KVM_ARM_IRQ_VCPU_MASK, KVM_ARM_IRQ_NUM_MASK, KVM_ARM_IRQ_TYPE_CPU,
	KVM_ARM_IRQ_TYPE_PPI, KVM_ARM_IRQ_TYPE_SPI, KVM_ARM_IRQ_CPU_IRQ, KVM_ARM_IRQ_CPU_FIQ,
	KVM_ARM_DEV_EL1_VTIMER, KVM_ARM_DEV_EL1_PTIMER, KVM_ARM_DEV_PMU,
	KVM_EXIT_INTR, RUN(s.regs.device_irq_level), KVM_SPSR_EL1,
	KVM_REG_ARM_PTIMER_CNT, KVM_REG_ARM_PTIMER_CTL, KVM_REG_ARM_PTIMER_CVAL,
	KVM_REG_ARM_TIMER_CNT, KVM_REG_ARM_TIMER_CTL, KVM_REG_ARM_TIMER_CVAL,
	PSR_MODE_EL0t, PSR_MODE_EL1t, PSR_MODE_EL1h, PSR_MODE_MASK, PSR_MODE32_BIT,
	PSR_D_BIT, PSR_A_BIT, PSR_I_BIT, PSR_F_BIT, PSR_N_BIT, PSR_Z_BIT, PSR_C_BIT, PSR_V_BIT,
	ARM64_SYS_REG(3, 0, 1, 0, 0), ARM64_SYS_REG(3, 0, 2, 0, 0), /* SCTLR, TTBR0 */
	ARM64_SYS_REG(3, 0, 2, 0, 2), ARM64_SYS_REG(3, 0, 10, 2, 0), /* TCR, MAIR */
	ARM64_SYS_REG(3, 0, 12, 0, 0), ARM64_SYS_REG(3, 3, 13, 0, 2), /* VBAR, TPIDR */
	ARM64_SYS_REG(3, 0, 5, 2, 0), ARM64_SYS_REG(3, 0, 6, 0, 0), /* ESR, FAR */
	ARM64_SYS_REG(3, 2, 0, 0, 0), ARM64_SYS_REG(2, 0, 0, 2, 2),
	ARM64_SYS_REG(2, 0, 1, 0, 4), ARM64_SYS_REG(2, 0, 1, 3, 4),
};
