// SPDX-License-Identifier: GPL-2.0
/* Binary KVM statistics: immutable header, ID and descriptors, live counters. */
#ifdef __KERNEL__
#include <linux/kernel.h>
#include <linux/string.h>
#else
#include <stdio.h>
#include "tests/uaccess.h"
#endif
#include "uapi.h"

struct sh_metric {
	const char *name;
	__u32 offset;
};

#define METRIC(scope, field) { #field, offsetof(struct sh_##scope##_stats, field) }
static const struct sh_metric sh_vm_metrics[] = {
	METRIC(vm, memslot_updates), METRIC(vm, ioeventfd_updates), METRIC(vm, irq_line_changes),
#ifdef SH_EL1
	METRIC(vm, el1_pinned_pages), METRIC(vm, el1_ghost_pages), METRIC(vm, el1_pt_pages),
#ifdef SH_TIMING
	METRIC(vm, el1_drains), METRIC(vm, el1_drain_ns),
#endif
	METRIC(vm, el1_notifier_calls), METRIC(vm, el1_notifier_hits), METRIC(vm, el1_notifier_stale),
	METRIC(vm, el1_notifier_clear), METRIC(vm, el1_notifier_unmap), METRIC(vm, el1_notifier_protect),
	METRIC(vm, el1_pin_retries), METRIC(vm, el1_pin_stale),
#endif
};
static const struct sh_metric sh_cpu_metrics[] = {
	METRIC(cpu, run_calls),
#ifdef SH_EL1
	METRIC(cpu, el1_entries), METRIC(cpu, el1_fetch_faults), METRIC(cpu, el1_data_faults),
	METRIC(cpu, el1_code_pages), METRIC(cpu, el1_ram_maps), METRIC(cpu, el1_sys_traps),
	METRIC(cpu, el1_indirect), METRIC(cpu, el1_interrupts), METRIC(cpu, el1_mmu_enables),
	METRIC(cpu, el1_mmu_fetches), METRIC(cpu, el1_code_writes), METRIC(cpu, el1_cache_hits),
	METRIC(cpu, el1_timeslices), METRIC(cpu, el1_code_reads), METRIC(cpu, el1_mixed_reads),
	METRIC(cpu, el1_fast_indirect), METRIC(cpu, el1_host_invalidations),
#ifdef SH_TIMING
	METRIC(cpu, el1_window_ns), METRIC(cpu, el1_switch_ns),
	METRIC(cpu, el1_handler_ns), METRIC(cpu, el1_wait_ns), METRIC(cpu, el1_relock_ns),
	METRIC(cpu, el1_contended_ns), METRIC(cpu, el1_wake_ns), METRIC(cpu, el1_wait_lock_ns),
	METRIC(cpu, el1_resume_ns), METRIC(cpu, el1_ic_all_ns),
	METRIC(cpu, el1_relocks), METRIC(cpu, el1_contended),
	METRIC(cpu, el1_wait_wakes),
	METRIC(cpu, el1_view_clear_ns), METRIC(cpu, el1_walk_ns),
	METRIC(cpu, el1_bind_ns), METRIC(cpu, el1_compare_ns),
	METRIC(cpu, el1_view_hits), METRIC(cpu, el1_view_misses),
	METRIC(cpu, el1_view_evictions), METRIC(cpu, el1_view_clears),
	METRIC(cpu, el1_view_unbinds), METRIC(cpu, el1_view_resets),
	METRIC(cpu, el1_tlbi_asid), METRIC(cpu, el1_tlbi_vmalle1),
	METRIC(cpu, el1_sctlr_writes), METRIC(cpu, el1_tcr_writes),
	METRIC(cpu, el1_fetch_upper), METRIC(cpu, el1_fetch_el0),
	METRIC(cpu, el1_map_upper), METRIC(cpu, el1_map_el0),
	METRIC(cpu, el1_ttbr0_writes), METRIC(cpu, el1_ttbr1_writes),
#endif
	METRIC(cpu, el1_zva_faults), METRIC(cpu, el1_fast_ic), METRIC(cpu, el1_ic_reloads),
	METRIC(cpu, el1_fast_daif), METRIC(cpu, el1_fast_mrs),
	METRIC(cpu, el1_sys_tlbi), METRIC(cpu, el1_sys_ic), METRIC(cpu, el1_sys_dc),
	METRIC(cpu, el1_sys_zva), METRIC(cpu, el1_sys_daif), METRIC(cpu, el1_sys_counter),
	METRIC(cpu, el1_sys_timer), METRIC(cpu, el1_sys_tls), METRIC(cpu, el1_sys_eret),
	METRIC(cpu, el1_sys_mrs), METRIC(cpu, el1_sys_msr), METRIC(cpu, el1_sys_other),
#else
	METRIC(cpu, instructions),
#endif
	METRIC(cpu, mmio_exit_user),
	METRIC(cpu, mmio_exit_kernel), METRIC(cpu, hvc_exit_stat), METRIC(cpu, wfi_exit_stat),
	METRIC(cpu, timer_notifications), METRIC(cpu, irq_injections), METRIC(cpu, fiq_injections),
	METRIC(cpu, system_events), METRIC(cpu, emulation_failures),
	METRIC(cpu, stage1_faults), METRIC(cpu, svc_exceptions),
#ifdef SH_EL1
	METRIC(cpu, el1_fast_tlbi), METRIC(cpu, el1_fast_counter), METRIC(cpu, el1_parallel),
	METRIC(cpu, el1_irq_kicks), METRIC(cpu, el1_drain_kicks), METRIC(cpu, el1_deadlines),
	METRIC(cpu, el1_local_regs), METRIC(cpu, el1_ic_all), METRIC(cpu, el1_ic_checks),
	METRIC(cpu, el1_local_loads),
#endif
};
#undef METRIC

_Static_assert(sizeof(struct sh_vm_stats) == sizeof(__u64) * ARRAY_SIZE(sh_vm_metrics), "VM metrics");
_Static_assert(sizeof(struct sh_cpu_stats) == sizeof(__u64) * ARRAY_SIZE(sh_cpu_metrics), "CPU metrics");
_Static_assert(sizeof(struct sh_cpu_stats) >= sizeof(struct sh_vm_stats), "stats snapshot size");
_Static_assert(offsetof(struct sh_stats_image, body) % 8 == 0 && SH_STATS_STRIDE % 8 == 0,
	       "unaligned stats block");

size_t sh_stats_size(bool vcpu)
{
	size_t n = vcpu ? ARRAY_SIZE(sh_cpu_metrics) : ARRAY_SIZE(sh_vm_metrics);

	return offsetof(struct sh_stats_image, body) + n * (SH_STATS_STRIDE + sizeof(__u64));
}

/* Caller holds the VM lock. Copy to userspace only after dropping the lock. */
void sh_build_stats(struct sh_stats_image *out, const struct sh_vm *vm, const struct sh_cpu *cpu)
{
	const struct sh_metric *metrics = cpu ? sh_cpu_metrics : sh_vm_metrics;
	unsigned int n = cpu ? ARRAY_SIZE(sh_cpu_metrics) : ARRAY_SIZE(sh_vm_metrics);
	unsigned int i;

	memset(out, 0, sizeof(*out));
	out->header.name_size = sizeof(out->id);
	out->header.num_desc = n;
	out->header.id_offset = offsetof(struct sh_stats_image, id);
	out->header.desc_offset = offsetof(struct sh_stats_image, body);
	out->header.data_offset = out->header.desc_offset + n * SH_STATS_STRIDE;
	if (cpu)
		snprintf(out->id, sizeof(out->id), "kvm-%u/vcpu-%u", vm->tgid, cpu->id);
	else
		snprintf(out->id, sizeof(out->id), "kvm-%u", vm->tgid);
	for (i = 0; i < n; ++i) {
		struct kvm_stats_desc desc = {
			.flags = KVM_STATS_TYPE_CUMULATIVE | KVM_STATS_UNIT_NONE | KVM_STATS_BASE_POW10,
			.offset = metrics[i].offset, .size = 1,
		};
		__u8 *p = &out->body[i * SH_STATS_STRIDE];

#ifdef SH_EL1
		if (!cpu && metrics[i].offset >= offsetof(struct sh_vm_stats, el1_pinned_pages) &&
		    metrics[i].offset <= offsetof(struct sh_vm_stats, el1_pt_pages))
			desc.flags = KVM_STATS_TYPE_INSTANT | KVM_STATS_UNIT_NONE | KVM_STATS_BASE_POW10;
#endif
#ifdef SH_TIMING
		if ((cpu && metrics[i].offset >= offsetof(struct sh_cpu_stats, el1_window_ns) &&
		     metrics[i].offset <= offsetof(struct sh_cpu_stats, el1_compare_ns)) ||
		    (!cpu && metrics[i].offset == offsetof(struct sh_vm_stats, el1_drain_ns))) {
			desc.flags |= KVM_STATS_UNIT_SECONDS;
			desc.exponent = -9;
		}
#endif
		memcpy(p, &desc, sizeof(desc));
		snprintf((char *)p + sizeof(desc), SH_STATS_NAME_SIZE, "%s", metrics[i].name);
	}
	if (cpu) {
		memcpy(&out->body[n * SH_STATS_STRIDE], &cpu->stats, sizeof(cpu->stats));
	} else {
		struct sh_vm_stats snapshot = vm->stats;

#ifdef SH_EL1
		sh_el1_snapshot(vm->el1, &snapshot);
#endif
		memcpy(&out->body[n * SH_STATS_STRIDE], &snapshot, sizeof(snapshot));
	}
}
