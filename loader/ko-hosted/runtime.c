// SPDX-License-Identifier: GPL-2.0-only
#include "model.h"
/* ARM64 execution and hostcall dispatch for probes and the Linux vCPU. */
#include <linux/compiler_types.h>
#include <linux/hrtimer.h>
#include <linux/errno.h>
#include <linux/kernel.h>
#include <linux/mm.h>
#include <linux/firmware.h>
#include <linux/irqflags.h>
#include <linux/printk.h>
#include <linux/sched.h>
#include <linux/string.h>
#include <linux/timekeeping.h>
#include <linux/types.h>
#include <linux/vmalloc.h>
#include <linux/workqueue.h>
#include <linux/cpu.h>
#include <asm/page.h>
#include <asm/pgtable-hwdef.h>
#include <asm/pgtable-types.h>
#include <asm/sysreg.h>

#include "hosted-abi.h"
#include "vm.h"
#include "ledger.h"
#include "io.h"
#include "runtime.h"
#include "symbols.h"
#include "vhw.h"
#include "../../abi/hosted-memory.h"

#define PROBE_GUEST_DTB_OFF (1ULL << 20)
#define PROBE_GUEST_IMAGE_OFF (2ULL << 20)

#define PROBE_PAGE_SIZE 4096UL
/* Reserved in shared page 1 above the probe program and console message. */
#define PROBE_FPSIMD_OFF 0x1800UL
#define PROBE_HOST_FPSIMD_OFF 0x1400UL
#define PROBE_SDATA_OFF 0x1c00UL
#define PROBE_FPSIMD_SIZE 0x210UL
#define PROBE_MAX_TABLES 32U
#define PROBE_PA_MASK 0x0000fffffffff000ULL
#define PROBE_PTE_TABLE 0x3ULL
#define PROBE_PTE_TYPE_PAGE 0x3ULL
#define PROBE_PTE_ATTR (PROBE_PTE_TYPE_PAGE | PTE_SHARED | PTE_AF | PTE_DBM | PTE_UXN)
#define PROBE_FDT_VA 0xffffffc100000000ULL
#define PROBE_IMAGE_SLOT (94ULL << 20)
#define HOSTED_PSR_I_BIT (1ULL << 7)

extern unsigned int hosted_boot_checkpoint;
extern unsigned int hosted_guest_spin;
extern unsigned int hosted_guest_vhw;

/* Keep in lockstep with switch.S. */
struct sdata {
	u64 host_ttbr;
	u64 host_vbar;
	u64 host_sp;
	u64 host_daif;
	u64 guest_ttbr;
	u64 guest_sp;
	u64 guest_entry;
	u64 guest_lr;
	u64 call_id;
	u64 arg0;
	u64 retval;
	u64 handler;
	u64 exit_flag;
	u64 guest_arg0;
	u64 guest_arg1;
	u64 guest_arg2;
	u64 guest_arg3;
	u64 guest_arg4;
	u64 guest_arg5;
	u64 guest_vbar;
	u64 guest_esr;
	u64 guest_far;
	u64 host_x18;
	u64 guest_x18;
	u64 host_tls0;
	u64 guest_tls0;
	u64 host_tlsr0;
	u64 guest_tlsr0;
	u64 host_tpidr1;
	u64 guest_tpidr1;
	u64 guest_elr;
	u64 exit_reason;
	u64 host_sp_el0;
	u64 guest_sp_el0;
	u64 guest_vbar_save;
	u64 arg1;
	u64 arg2;
	u64 guest_ttbr0;
	u64 in_probe;
	u64 host_ttbr0;
	u64 host_cpacr_el1;
	u64 guest_cpacr_el1;
	u64 host_elr_el1;
	u64 guest_elr_el1;
	u64 host_spsr_el1;
	u64 guest_spsr_el1;
	u64 host_esr_el1;
	u64 guest_esr_el1;
	u64 host_far_el1;
	u64 guest_far_el1;
	u64 host_mdscr_el1;
	u64 guest_mdscr_el1;
	u64 host_tcr_el1;
	u64 guest_tcr_el1;
	u64 host_sctlr_el1;
	u64 guest_sctlr_el1;
	u64 host_mair_el1;
	u64 guest_mair_el1;
	u64 guest_irq_enable;
	u64 fpsimd_save_ptr;
	u64 fpsimd_saved;
	u64 guest_daif;
	u64 host_fpsimd_save_ptr;
	u64 host_fpsimd_saved;
	u64 host_pan;
	u64 guest_pan;
	u64 host_cntkctl_el1;
	u64 guest_cntkctl_el1;
	u64 host_dit;
	u64 guest_dit;
	u64 host_ssbs;
	u64 guest_ssbs;
	u64 host_csselr_el1;
	u64 guest_csselr_el1;
	u64 host_contextidr_el1;
	u64 guest_contextidr_el1;
	u64 host_par_el1;
	u64 guest_par_el1;
	u64 host_afsr0_el1;
	u64 guest_afsr0_el1;
	u64 host_afsr1_el1;
	u64 guest_afsr1_el1;
	u64 host_amair_el1;
	u64 guest_amair_el1;
	u64 event_hint;
};

static_assert(__builtin_offsetof(struct sdata, handler) == 88, "sdata handler");
static_assert(__builtin_offsetof(struct sdata, guest_arg5) == 144, "sdata arg5");
static_assert(__builtin_offsetof(struct sdata, host_x18) == 176, "sdata x18");
static_assert(__builtin_offsetof(struct sdata, guest_tpidr1) == 232, "sdata tpidr1");
static_assert(__builtin_offsetof(struct sdata, arg1) == 280, "sdata arg1");
static_assert(__builtin_offsetof(struct sdata, arg2) == 288, "sdata arg2");
static_assert(__builtin_offsetof(struct sdata, guest_ttbr0) == 296, "sdata guest ttbr0");
static_assert(__builtin_offsetof(struct sdata, in_probe) == 304, "sdata in_probe");
static_assert(__builtin_offsetof(struct sdata, guest_irq_enable) == 464, "sdata irq enable");
static_assert(__builtin_offsetof(struct sdata, fpsimd_save_ptr) == 472, "sdata fpsimd save ptr");
static_assert(__builtin_offsetof(struct sdata, fpsimd_saved) == 480, "sdata fpsimd saved");
static_assert(__builtin_offsetof(struct sdata, guest_daif) == 488, "sdata guest daif");
static_assert(__builtin_offsetof(struct sdata, host_fpsimd_save_ptr) == 496,
	      "sdata host fpsimd save ptr");
static_assert(__builtin_offsetof(struct sdata, host_fpsimd_saved) == 504,
	      "sdata host fpsimd saved");
static_assert(__builtin_offsetof(struct sdata, host_pan) == 512,
	      "sdata host pan");
static_assert(__builtin_offsetof(struct sdata, guest_pan) == 520,
	      "sdata guest pan");
static_assert(__builtin_offsetof(struct sdata, host_cntkctl_el1) == 528,
	      "sdata host cntkctl");
static_assert(__builtin_offsetof(struct sdata, guest_cntkctl_el1) == 536,
	      "sdata guest cntkctl");
static_assert(__builtin_offsetof(struct sdata, host_dit) == 544,
	      "sdata host dit");
static_assert(__builtin_offsetof(struct sdata, guest_dit) == 552,
	      "sdata guest dit");
static_assert(__builtin_offsetof(struct sdata, host_ssbs) == 560,
	      "sdata host ssbs");
static_assert(__builtin_offsetof(struct sdata, guest_ssbs) == 568,
	      "sdata guest ssbs");
static_assert(sizeof(struct sdata) == 680, "sdata size");
static_assert(PROBE_SDATA_OFF + __builtin_offsetof(struct sdata, event_hint) ==
	      HOSTED_EVENT_HINT_OFF, "event hint ABI");
static_assert(PROBE_SDATA_OFF + sizeof(struct sdata) <= HOSTED_SWITCH_PAGES_OFF,
	      "switch data must fit in shared page 1");

extern char switch_blob_start[], switch_blob_end[];
extern char switch_sdata_ptr[], switch_host_enter[], switch_guest_call[];
extern char vec_blob_start[], vec_blob_end[];
extern char fwd_vec_blob_start[], fwd_vec_blob_end[];
extern char irq_stub_blob_start[], irq_stub_blob_end[];
extern char irq_stub_call_ptr[];

#define VCPU_BYTES (PROBE_SHARED_PAGES * PROBE_PAGE_SIZE)
#define SMP_PAGES (PROBE_SHARED_PAGES * HOSTED_MAX_VCPUS)

static_assert(SMP_PAGES == HOSTED_SWITCH_PAGES);
static_assert(HOSTED_SWITCH_PAGES_OFF + SMP_PAGES * sizeof(u64) <= HOSTED_RETURN_PAGE);

struct probe_alloc {
	unsigned int pages;
	struct page *shared[SMP_PAGES];
	struct page *tables[PROBE_MAX_TABLES];
	unsigned int nr_tables;
	void *map;
	struct sdata *sd;
};

#define HOSTED_IRQ_VECTOR_MAGIC 0x51a7ULL

/* Owned by the primary worker until every queued secondary has retired. */
struct hosted_secondary {
	struct work_struct work;
	struct hosted_vcpu *cpu;
	struct sdata *sd;
	bool started;
};

struct hosted_smp {
	u64 entry;
	struct hosted_secondary slots[HOSTED_MAX_VCPUS];
};

static long hosted_start_secondary(struct hosted_vcpu *cpu, struct sdata *sd,
				   u64 id, u64 entry);

static void hosted_sync_local(void *icache)
{
	/* Arrival through the host IRQ path already invalidates guest TLBs.
	 * A worker in the host cannot re-enter without a local invalidate. */
	if (icache)
		asm volatile("dsb sy\n\tic iallu\n\tdsb sy\n\tisb" ::: "memory");
}

static void hosted_sync_peers(struct hosted_vcpu *cpu, bool icache)
{
	cpumask_t peers;
	unsigned int i;

	cpumask_clear(&peers);
	for (i = 0; i < HOSTED_MAX_VCPUS; i++)
		if (READ_ONCE(cpu->vm->vcpus[i].state) == HOSTED_VCPU_RUNNING)
			cpumask_set_cpu(cpu->vm->vcpus[i].host_cpu, &peers);
	preempt_disable();
	/* The GKI on_each_cpu_mask interface can also run locally. Exclude
	 * the current worker while migration is disabled, as before. */
	cpumask_clear_cpu(smp_processor_id(), &peers);
	on_each_cpu_mask(&peers, hosted_sync_local, icache ? cpu : NULL, true);
	preempt_enable();
}

static void set_probe_detail(struct hosted_vcpu *vcpu, const char *detail)
{
	strscpy(vcpu->detail, detail, sizeof(vcpu->detail));
}

static u64 hosted_counter(void)
{
	u64 ticks;

	asm volatile("isb\n\tmrs %0, cntvct_el0" : "=r"(ticks));
	return ticks;
}

static u64 hosted_clock_read(struct hosted_vcpu *vcpu, u64 which)
{
	switch (which) {
	case HOSTED_TIME_COUNTER:
		return hosted_counter();
	case HOSTED_TIME_FREQ:
		return vcpu->arch.events.hz;
	case HOSTED_TIME_REALTIME:
		/* Read-only boot clock in Unix ns. Guest deadlines still use ticks. */
		return ktime_get_real_ns();
	default:
		return HOSTED_EINVAL;
	}
}

static bool hosted_force_exit(struct hosted_vcpu *vcpu, struct sdata *sd);

static bool hosted_rx_ready(struct hosted_vcpu *vcpu)
{
	struct hosted_vm *vm = vcpu->vm;

	if (READ_ONCE(vcpu->pending_ipis) || hosted_io_vio_pending(vm->io))
		return true;
	return hosted_io_rx_pending(vm->io) &&
	       !hosted_vhw_is_revoked(&vm->vhw, HOSTED_VHW_CONSOLE);
}

static long hosted_claim_events(struct hosted_vcpu *vcpu, u64 enabled)
{
	struct hosted_events *ev = &vcpu->arch.events;
	/* A simultaneous timer claim sets active, so sample the gate first. */
	bool deliver = enabled == 1 && hosted_events_enabled(ev);
	long events = hosted_events_claim(ev, enabled);

	if (deliver)
		events |= hosted_claim_ipis(vcpu);
	if (deliver && hosted_io_vio_claim(vcpu->vm->io))
		events |= HOSTED_EVENT_VIRTIO;
	if (deliver && hosted_io_rx_pending(vcpu->vm->io) &&
	    !hosted_vhw_is_revoked(&vcpu->vm->vhw, HOSTED_VHW_CONSOLE) &&
	    hosted_io_claim_rx(vcpu->vm->io))
		events |= HOSTED_EVENT_CONSOLE_RX;
	return events;
}

static long hosted_idle_host(struct hosted_vcpu *vcpu, struct sdata *sd,
			     u64 max_ns, bool claim, bool timed, u64 deadline)
{
	struct hosted_events *ev = &vcpu->arch.events;
	u64 ns;

	if (!ev->hz || (sd->host_daif & HOSTED_PSR_I_BIT))
		return HOSTED_EBUSY;
	/* switch.S has already restored the host DAIF and stack. */
	ns = hosted_wait_ns(ev, hosted_counter(), max_ns, timed, deadline);
	if (ns) {
		/* The host hrtimer only wakes this task. Keep timer state and
		 * IRQ delivery on the vCPU, including expiry during a kick.
		 */
		wait_event_hrtimeout(vcpu->wait,
				     READ_ONCE(vcpu->request) != HOSTED_FORCE_NONE ||
				     ((claim || !max_ns) && hosted_events_enabled(ev) &&
				      hosted_rx_ready(vcpu)),
				     ns_to_ktime(ns));
		if (hosted_force_exit(vcpu, sd))
			return HOSTED_OK;
	}
	hosted_events_update(ev, hosted_counter());
	return claim ? hosted_claim_events(vcpu, 1) : HOSTED_OK;
}

static void hosted_serve_physical_irq(struct hosted_vcpu *vcpu)
{
	unsigned long flags;

	/* Let the normal host IRQ vector acknowledge and service the pending
	 * host interrupt, then return to the guest with interrupts masked for
	 * the rest of the guest IRQ handoff.
	 */
	local_irq_save(flags);
	local_irq_enable();
	isb();
	vcpu->arch.host_irq_count++;
	if (vcpu->arch.host_irq_count == 1)
		pr_info("hosted: first physical host IRQ serviced\n");
	else if (!(vcpu->arch.host_irq_count & 0x3ff))
		pr_info("hosted: serviced %llu host IRQs\n", vcpu->arch.host_irq_count);
	/*
	 * The guest is a host task while it runs.  A host timer/device IRQ is
	 * also a host scheduling point: make room for the host scheduler and
	 * RCU here instead of relying on the guest to enter idle.
	 */
	cond_resched();
	local_irq_restore(flags);
}

static int probe_guest_read(struct sdata *sd, u64 va, void *buf, size_t len)
{
	/*
	 * switch.S saves the guest's TTBR1 value verbatim, and Linux puts
	 * the current ASID in the upper bits after switch_mm().  The page
	 * walker here needs the physical table root, not the ASID field.
	 */
	u64 root = sd->guest_ttbr & ~TTBRx_EL1_ASID_MASK;

	if (!root || (root & (PROBE_PAGE_SIZE - 1)))
		return -EINVAL;
	while (len) {
		u64 table = root;
		u64 page_off = va & (PROBE_PAGE_SIZE - 1);
		size_t n = min_t(size_t, len, PROBE_PAGE_SIZE - page_off);
		u64 leaf = 0;
		int level;

		for (level = 1; level <= 3; level++) {
			struct page *tp;
			u64 *p;
			u64 e;
			unsigned int shift = 12 + (3 - level) * 9;

			if (!table || (table & (PROBE_PAGE_SIZE - 1)))
				return -EINVAL;
			tp = hosted_pfn_to_online_page(table >> PAGE_SHIFT);
			if (!tp)
				return -EINVAL;
			p = page_address(tp);
			e = p[(va >> shift) & 0x1ff];
			if ((e & 0x3) != PROBE_PTE_TABLE)
				return -EINVAL;
			if (level < 3) {
				table = e & PROBE_PA_MASK;
				continue;
			}
			leaf = e & PROBE_PA_MASK;
		}
		{
			struct page *dp = hosted_pfn_to_online_page(
				(leaf | page_off) >> PAGE_SHIFT);

			if (!dp)
				return -EINVAL;
			memcpy(buf, (char *)page_address(dp) + page_off, n);
		}
		buf = (char *)buf + n;
		va += n;
		len -= n;
	}
	return 0;
}

static int probe_guest_write_va(struct sdata *sd, u64 va, const void *buf,
				size_t len)
{
	u64 root = sd->guest_ttbr & ~TTBRx_EL1_ASID_MASK;

	if (!root || (root & (PROBE_PAGE_SIZE - 1)))
		return -EINVAL;
	while (len) {
		u64 table = root;
		u64 page_off = va & (PROBE_PAGE_SIZE - 1);
		size_t n = min_t(size_t, len, PROBE_PAGE_SIZE - page_off);
		u64 leaf = 0;
		int level;

		for (level = 1; level <= 3; level++) {
			struct page *tp;
			u64 *p;
			u64 e;
			unsigned int shift = 12 + (3 - level) * 9;

			if (!table || (table & (PROBE_PAGE_SIZE - 1)))
				return -EINVAL;
			tp = hosted_pfn_to_online_page(table >> PAGE_SHIFT);
			if (!tp)
				return -EINVAL;
			p = page_address(tp);
			e = p[(va >> shift) & 0x1ff];
			if ((e & 0x3) != PROBE_PTE_TABLE)
				return -EINVAL;
			if (level < 3) {
				table = e & PROBE_PA_MASK;
				continue;
			}
			leaf = e & PROBE_PA_MASK;
		}
		{
			struct page *dp = hosted_pfn_to_online_page(
				(leaf | page_off) >> PAGE_SHIFT);

			if (!dp)
				return -EINVAL;
			memcpy((char *)page_address(dp) + page_off, buf, n);
		}
		buf = (const char *)buf + n;
		va += n;
		len -= n;
	}
	return 0;
}

static int probe_guest_write(const struct hosted_map *ram, u64 gpa,
			     const void *src, size_t len)
{
	while (len) {
		unsigned long page_off = gpa & (PROBE_PAGE_SIZE - 1);
		size_t n = min_t(size_t, len, PROBE_PAGE_SIZE - page_off);
		struct page *p;
		u64 hpa;
		int rc = hosted_gpa_to_hpa(ram, gpa, &hpa);

		if (rc)
			return rc;
		p = phys_to_page(hpa & ~(PROBE_PAGE_SIZE - 1));
		if (!p)
			return -EINVAL;
		memcpy((char *)page_address(p) + page_off, src, n);
		src = (const char *)src + n;
		gpa += n;
		len -= n;
	}
	return 0;
}

static void probe_guest_cache(const struct hosted_map *ram, u64 gpa, u64 size)
{
	u64 off;

	for (off = 0; off < size; off += PROBE_PAGE_SIZE) {
		u64 hpa;
		struct page *p;
		u64 va;

		if (hosted_gpa_to_hpa(ram, gpa + off, &hpa))
			return;
		p = phys_to_page(hpa & ~(PROBE_PAGE_SIZE - 1));
		if (!p)
			return;
		va = (u64)page_address(p);
		hosted_dcache_clean(va, va + PROBE_PAGE_SIZE);
		hosted_icache_inval(va, va + PROBE_PAGE_SIZE);
	}
}

static int probe_walk_guest_leaf(const struct hosted_map *ram, u64 root_hpa,
				 u64 va, u64 *leaf)
{
	u64 table = root_hpa;
	int level;

	if (!ram || !root_hpa || (root_hpa & (PROBE_PAGE_SIZE - 1)))
		return -EINVAL;
	for (level = 1; level <= 3; level++) {
		unsigned int shift = 12 + (3 - level) * 9;
		u64 gpa, entry;
		u64 *p;

		if (table & (PROBE_PAGE_SIZE - 1))
			return -EINVAL;
		if (hosted_hpa_to_gpa(ram, table, &gpa))
			return -EINVAL;
		p = page_address(phys_to_page(table));
		if (!p)
			return -EINVAL;
		entry = p[(va >> shift) & 0x1ff];
		if (level < 3) {
			if ((entry & 3) != PROBE_PTE_TABLE)
				return -EINVAL;
			table = entry & PROBE_PA_MASK;
		} else {
			if ((entry & 3) != PROBE_PTE_TYPE_PAGE)
				return -EINVAL;
			*leaf = entry & PROBE_PA_MASK;
		}
	}
	return 0;
}

static int probe_check_guest_map(const struct hosted_map *ram, u64 root_hpa,
				 u64 va, u64 expected_gpa)
{
	u64 expected_hpa, leaf;
	int rc;

	rc = hosted_gpa_to_hpa(ram, expected_gpa, &expected_hpa);
	if (rc)
		return rc;
	rc = probe_walk_guest_leaf(ram, root_hpa, va, &leaf);
	if (rc)
		return rc;
	return leaf == (expected_hpa & PROBE_PA_MASK) ? 0 : -EIO;
}

static int probe_validate_ttbr(struct hosted_vcpu *vcpu, u64 root_gpa, u64 *root_hpa)
{
	const struct linux_boot_ctx *ctx = &vcpu->arch.boot;
	u64 root;
	u64 off;
	unsigned int i;
	int rc;

	if (!ctx->active || !ctx->ram)
		return -ENOSYS;
	if (!root_gpa || (root_gpa & (PROBE_PAGE_SIZE - 1)))
		return -EINVAL;
	rc = hosted_gpa_to_hpa(ctx->ram, root_gpa, &root);
	if (rc)
		return rc;
	if (!root || (root & (PROBE_PAGE_SIZE - 1)))
		return -EINVAL;

	for (i = 0; i < PROBE_SHARED_PAGES; i++) {
		u64 leaf;

		rc = probe_walk_guest_leaf(ctx->ram, root,
					   ctx->hc_va + i * PROBE_PAGE_SIZE,
					   &leaf);
		if (rc || leaf != ctx->shared_hpa[i])
			return -EINVAL;
	}
	/*
	 * The image, its BSS and the map area must remain one contiguous,
	 * owned mapping.  Walking every page catches a table entry that
	 * resolves to an unowned or aliased HPA before the guest relies on it.
	 */
	for (off = 0; off < ctx->image_size; off += PROBE_PAGE_SIZE) {
		if (probe_check_guest_map(ctx->ram, root,
					  ctx->text_va + off,
					  ctx->image_gpa + off))
			return -EINVAL;
	}
	for (off = 0; off < ALIGN(ctx->fdt_size, PROBE_PAGE_SIZE);
	     off += PROBE_PAGE_SIZE) {
		rc = probe_check_guest_map(ctx->ram, root,
					   ctx->fdt_va + off,
					   ctx->fdt_gpa + off);
		if (rc)
			return -EINVAL;
	}
	*root_hpa = root;
	return 0;
}

static long hosted_linux_set_ttbr(struct hosted_vcpu *vcpu, struct sdata *sd, u64 root_gpa)
{
	u64 root_hpa;
	int rc;

	if (!vcpu->arch.boot.active)
		return HOSTED_ENOSYS;
	rc = probe_validate_ttbr(vcpu, root_gpa, &root_hpa);
	if (rc) {
		pr_err("hosted: guest TTBR %#llx rejected rc=%d\n", root_gpa, rc);
		sd->exit_reason = GUEST_EXIT_REJECTED;
		return HOSTED_ERANGE;
	}
	sd->guest_ttbr = root_hpa;
	pr_info("hosted: verified guest TTBR=%#llx\n", root_hpa);
	return HOSTED_TTBR_ACK;
}

static bool hosted_force_exit(struct hosted_vcpu *vcpu, struct sdata *sd)
{
	enum hosted_force_reason reason = hosted_pending_request(vcpu);

	if (reason == HOSTED_FORCE_NONE)
		return false;

	if (reason == HOSTED_FORCE_RESET) {
		pr_info("hosted: forced reset at call=%llu\n", sd->call_id);
		sd->exit_reason = GUEST_EXIT_FORCED_RESET;
	} else if (reason == HOSTED_FORCE_REVOKE) {
		pr_info("hosted: forced revoke at call=%llu\n", sd->call_id);
		sd->exit_reason = GUEST_EXIT_REVOKED;
	} else {
		pr_info("hosted: stop cpu=%u call=%llu ipis=%lx timer=%d active=%d\n",
			vcpu->id, sd->call_id,
			READ_ONCE(vcpu->pending_ipis), vcpu->arch.events.pending,
			vcpu->arch.events.active);
		sd->exit_reason = GUEST_EXIT_STOPPED;
	}
	sd->exit_flag = 1;
	return true;
}

static bool hosted_vhw_call_denied(struct hosted_vcpu *vcpu, u64 call_id)
{
	unsigned int dev;

	switch (call_id) {
	case HOSTED_CALL_TIME:
		dev = HOSTED_VHW_TIME;
		break;
	case HOSTED_CALL_IDLE:
	case HOSTED_CALL_EVENT_POLL:
	case HOSTED_CALL_EVENT_EOI:
		return hosted_vhw_is_revoked(&vcpu->vm->vhw, HOSTED_VHW_TIMER) ||
		       hosted_vhw_is_revoked(&vcpu->vm->vhw, HOSTED_VHW_IRQ);
	case HOSTED_CALL_TIMER:
	case HOSTED_CALL_YIELD:
	case HOSTED_CALL_EMUEL2_WFI:
		dev = HOSTED_VHW_TIMER;
		break;
	case HOSTED_CALL_CONSOLE_RX:
	case HOSTED_CALL_CONSOLE:
		dev = HOSTED_VHW_CONSOLE;
		break;
	case HOSTED_CALL_IPI:
	case HOSTED_CALL_IRQ_SET:
		dev = HOSTED_VHW_IRQ;
		break;
	case HOSTED_CALL_TLBI:
	case HOSTED_CALL_ICACHE:
	case HOSTED_CALL_SET_TTBR:
	case HOSTED_CALL_MEMORY:
		dev = HOSTED_VHW_MEMORY;
		break;
	default:
		return false;
	}
	return hosted_vhw_is_revoked(&vcpu->vm->vhw, dev);
}

/*
 * EL2-trap emulation.
 *
 * The guest has no EL2, so instructions KVM would trap through HCR_EL2 enter
 * this loader explicitly.  These handlers mirror the DDK 6.1 KVM software
 * state transitions for the execution-flow traps:
 *   - kvm_handle_wfx(): WFE yields, WFI waits;
 *   - handle_hvc()/handle_smc(): an unknown SMCCC call returns x0 = -1 and
 *     resumes at the next instruction.
 * The current target profile exposes no firmware/PSCI service, so SMCCC
 * calls fail closed with SMCCC_RET_NOT_SUPPORTED instead of touching host
 * firmware.
 */
/*
 * KVM traps WFE/WFI/HVC/SMC independently of the guest's logical IRQ mask,
 * so these emuel2 exits are valid with guest DAIF.I set.  The loader still
 * services host IRQs in its own context.
 */
static bool hosted_emuel2_may_mask_irqs(u64 call_id)
{
	return call_id >= HOSTED_CALL_EMUEL2_WFE &&
	       call_id <= HOSTED_CALL_EMUEL2_SMCCC;
}

static long emuel2_host_smccc(struct sdata *sd, u64 frame_va)
{
	struct hosted_emuel2_smccc_frame frame;
	unsigned int i;

	if (frame_va & 7)
		return HOSTED_EINVAL;
	if (probe_guest_read(sd, frame_va, &frame, sizeof(frame)))
		return HOSTED_EINVAL;
	if (frame.kind > HOSTED_EMUEL2_SMCCC_SMC ||
	    (frame.version != HOSTED_EMUEL2_SMCCC_1_1 &&
	     frame.version != HOSTED_EMUEL2_SMCCC_1_2))
		return HOSTED_EINVAL;

	for (i = 0; i < ARRAY_SIZE(frame.res); i++)
		frame.res[i] = 0;
	frame.res[0] = ~0ULL;
	frame.quirk_state = 0;
	if (probe_guest_write_va(sd, frame_va, &frame, sizeof(frame)))
		return HOSTED_EINVAL;
	return HOSTED_OK;
}

static void host_handler(struct sdata *sd, struct hosted_vcpu *vcpu)
{
	u64 a0 = sd->arg0, a1 = sd->arg1, a2 = sd->arg2;
	struct hosted_events *ev = &vcpu->arch.events;
	u64 daif = 0;

	/* The IRQ handoff and emulated traps can arrive with DAIF.I set.
	 * switch_guest_call samples physical DAIF before masking it.
	 */
	if (!sd->in_probe) {
		daif = READ_ONCE(sd->guest_daif);
		vcpu->arch.last_guest_daif = daif;
		vcpu->arch.last_guest_cpacr = READ_ONCE(sd->guest_cpacr_el1);
		vcpu->arch.last_fpsimd_saved = READ_ONCE(sd->fpsimd_saved) != 0;
		if (vcpu->arch.last_fpsimd_saved)
			vcpu->arch.guest_fp_saved_calls++;
		if (sd->guest_irq_enable &&
		    sd->call_id != HOSTED_CALL_HOST_IRQ &&
		    !hosted_emuel2_may_mask_irqs(sd->call_id) &&
		    (daif & HOSTED_PSR_I_BIT)) {
			u64 n = ++vcpu->arch.guest_masked_calls;

			if (n <= 16)
				pr_err("hosted: guest IRQ masked at call=%llu arg=%#llx daif=%#llx lr=%#llx\n",
				       sd->call_id, sd->arg0, daif, sd->guest_lr);
		}
	}

	if (hosted_force_exit(vcpu, sd))
		return;
	if (!sd->in_probe && sd->guest_vbar &&
	    sd->guest_vbar_save != sd->guest_vbar) {
		pr_err("hosted: guest VBAR changed from %#llx to %#llx\n",
		       sd->guest_vbar, sd->guest_vbar_save);
		sd->exit_reason = GUEST_EXIT_VBAR;
		sd->exit_flag = 1;
		return;
	}
	if (hosted_vhw_call_denied(vcpu, sd->call_id)) {
		sd->retval = HOSTED_EPERM;
		goto after_switch;
	}
	if (ev->armed)
		hosted_events_update(ev, hosted_counter());
	sd->retval = HOSTED_OK;
	switch (sd->call_id) {
	case HOSTED_CALL_STAGE_OLD:
	case HOSTED_CALL_STAGE:
		vcpu->arch.probe_progress = a0;
		pr_info("hosted: guest stage=%#llx\n", a0);
		if (hosted_boot_checkpoint && a0 >= 0x100 &&
		    a0 == hosted_boot_checkpoint)
			sd->exit_reason = GUEST_EXIT_CHECKPOINT;
		break;
	case HOSTED_CALL_TRACE:
		vcpu->arch.probe_progress = a0;
		pr_info("hosted: guest trace=%llu\n", a0);
		if (a0 == 0x208 || a0 == 0x210)
			vcpu->arch.host_after_exec = true;
		sd->retval = 0;
		if (vcpu->arch.boot.active && a0 == 1)
			vcpu->arch.trace1_seen = true;
		if (vcpu->arch.boot.active && a0 == 1 && !vcpu->arch.boot.vbar_seen) {
			vcpu->arch.boot.vbar_seen = true;
			pr_info("hosted: guest VBAR remains loader-owned at %#llx\n",
				sd->guest_vbar);
		}
		if (vcpu->arch.boot.active && a0 == 1)
			sd->guest_irq_enable = 1;
		if (vcpu->arch.boot.active && a0 == 1 && hosted_guest_spin) {
			sd->retval = HOSTED_EVENT_SPIN;
			pr_info("hosted: guest spin requested at trace=1\n");
		}
		if (vcpu->arch.boot.active && a0 == 1 && hosted_guest_vhw &&
		    !hosted_guest_spin) {
			sd->retval = HOSTED_EVENT_VHW;
			pr_info("hosted: guest vhw test requested at trace=1\n");
		}
		if (hosted_boot_checkpoint && a0 == hosted_boot_checkpoint)
			sd->exit_reason = GUEST_EXIT_CHECKPOINT;
		break;
	case HOSTED_CALL_HELLO:
		if (a0 == 0x4243 || a0 == 0x45)
			vcpu->arch.probe_ping_seen = true;
		sd->retval = 0x600d;
		break;
	case HOSTED_CALL_FAULT:
		sd->exit_reason = GUEST_EXIT_FAULT;
		break;
	case HOSTED_CALL_SET_TTBR:
		sd->retval = hosted_linux_set_ttbr(vcpu, sd, a0);
		break;
	case HOSTED_CALL_IDLE:
		if (vcpu->arch.host_after_exec && vcpu->arch.host_after_exec_idle_logs < 4) {
			pr_info("hosted: guest idle after exec max_ns=%#llx\n",
				(unsigned long long)a0);
			vcpu->arch.host_after_exec_idle_logs++;
		}
		sd->retval = hosted_idle_host(vcpu, sd, a0, true, false, 0);
		break;
	case HOSTED_CALL_YIELD:
		sd->retval = hosted_idle_host(vcpu, sd, 1000000ULL, false, false, 0);
		break;
	case HOSTED_CALL_EMUEL2_WFE:
		/* a2 permits IPI delivery during an IRQ-enabled guest wait. */
		if (a1 > 1 || a2 > 1)
			sd->retval = HOSTED_EINVAL;
		else if (a2 && hosted_events_enabled(ev) &&
			 READ_ONCE(vcpu->pending_ipis) &&
			 !hosted_vhw_is_revoked(&vcpu->vm->vhw, HOSTED_VHW_IRQ))
			sd->retval = hosted_claim_ipis(vcpu);
		else if (!hosted_wfe_ready(ev, hosted_counter(), a1, a0))
			cond_resched();
		break;
	case HOSTED_CALL_EMUEL2_WFI:
		if (a1 > 1 || a2)
			sd->retval = HOSTED_EINVAL;
		else
			sd->retval = hosted_idle_host(vcpu, sd, 0, false, a1, a0);
		break;
	case HOSTED_CALL_SEV:
		if (a0 || a1 || a2)
			sd->retval = HOSTED_EINVAL;
		else
			ev->event_latch = true;
		break;
	case HOSTED_CALL_TLBI:
		if (a0 || a1 || a2)
			sd->retval = HOSTED_EINVAL;
		else if (vcpu->vm->smp)
			hosted_sync_peers(vcpu, false);
		break;
	case HOSTED_CALL_ICACHE:
		if (a0 || a1 || a2)
			sd->retval = HOSTED_EINVAL;
		else {
			hosted_sync_local(vcpu);
			if (vcpu->vm->smp)
				hosted_sync_peers(vcpu, true);
		}
		break;
	case HOSTED_CALL_EVENT_POLL:
		sd->retval = a1 || a2 ? HOSTED_EINVAL : hosted_claim_events(vcpu, a0);
		break;
	case HOSTED_CALL_EVENT_EOI:
		sd->retval = a1 || a2 ? HOSTED_EINVAL : hosted_events_eoi(ev, a0);
		break;
	case HOSTED_CALL_EMUEL2_SMCCC:
		pr_info_once("hosted: guest emuel2 SMCCC\n");
		sd->retval = emuel2_host_smccc(sd, a0);
		break;
	case HOSTED_CALL_EXIT_OLD:
		sd->retval = 0x600d;
		sd->exit_reason = GUEST_EXIT_REQUESTED;
		break;
	case HOSTED_CALL_EXIT:
		sd->exit_reason = GUEST_EXIT_REQUESTED;
		break;
	case HOSTED_CALL_TIME:
		sd->retval = hosted_clock_read(vcpu, a0);
		break;
	case HOSTED_CALL_IRQ_SET:
		if (a0 > 1 || a1 || a2)
			sd->retval = HOSTED_EINVAL;
		else
			ev->irq_masked = !a0;
		break;
	case HOSTED_CALL_TIMER:
		sd->retval = hosted_timer_arm(ev, hosted_counter(), a0);
		break;
	case HOSTED_CALL_RESET:
		hosted_vhw_reset(&vcpu->vm->vhw);
		sd->exit_reason = a0 == HOSTED_STOP_REBOOT ?
			GUEST_EXIT_REBOOT : GUEST_EXIT_RESET;
		break;
	case HOSTED_CALL_FAIL:
		sd->exit_reason = GUEST_EXIT_FAILED;
		break;
	case HOSTED_CALL_HOST_IRQ:
		if (vcpu->arch.boot.active) {
			if (!vcpu->arch.host_irq_vector_logged) {
				pr_info("hosted: loader irq daif host=%#llx guest=%#llx spsr=%#llx elr=%#llx\n",
					(unsigned long long)sd->host_daif,
					(unsigned long long)sd->guest_daif,
					(unsigned long long)a0,
					(unsigned long long)a1);
				vcpu->arch.host_irq_vector_logged = true;
			}
			if (a2 != HOSTED_IRQ_VECTOR_MAGIC && !vcpu->arch.guest_irq_path_logged) {
				pr_err("hosted: physical IRQ used guest handoff path\n");
				vcpu->arch.guest_irq_path_logged = true;
			}
			if (vcpu->arch.host_after_exec && vcpu->arch.host_after_exec_irq_logs < 8) {
				pr_info("hosted: guest irq spsr=%#llx elr=%#llx\n",
					(unsigned long long)a0,
					(unsigned long long)a1);
				vcpu->arch.host_after_exec_irq_logs++;
			}
			hosted_serve_physical_irq(vcpu);
			hosted_force_exit(vcpu, sd);
		} else {
			pr_info("hosted: forced guest IRQ at elr=%#llx spsr=%#llx\n",
				sd->guest_elr_el1, sd->guest_spsr_el1);
			sd->exit_reason = GUEST_EXIT_PREEMPTED;
		}
		break;
	case HOSTED_CALL_VHW:
		if (a0 >= HOSTED_VHW_COUNT)
			sd->retval = HOSTED_EINVAL;
		else if (hosted_vhw_is_revoked(&vcpu->vm->vhw, a0))
			sd->retval = HOSTED_EPERM;
		else
			sd->retval = HOSTED_OK;
		break;
	case HOSTED_CALL_SMP_CPU:
		sd->retval = a2 ? HOSTED_EINVAL : hosted_start_secondary(vcpu, sd, a0, a1);
		break;
	case HOSTED_CALL_MEMORY:
		sd->retval = HOSTED_EPERM;
		break;
	case HOSTED_CALL_CONSOLE_RX:
		if (a0 || a1 || a2)
			sd->retval = HOSTED_EINVAL;
		else if (vcpu->vm->io)
			sd->retval = hosted_io_rx(vcpu->vm->io);
		break;
	case HOSTED_CALL_CONSOLE: {
		char buf[256];
		u64 va = a0, len = a1;

		if (!len || len > sizeof(buf)) {
			sd->retval = HOSTED_EINVAL;
			break;
		}
		if (probe_guest_read(sd, va, buf, len)) {
			sd->retval = HOSTED_EINVAL;
			break;
		}
		/*
		 * Guest output is a VHW console write, not a reason to hold
		 * CPU0 in the host console path.  Keep the message for the
		 * host log but defer console printing so the guest can make
		 * progress even when the host console lock is contested.
		 */
		if (vcpu->vm->io)
			hosted_io_tx(vcpu->vm->io, buf, len);
		else
			printk_deferred(KERN_INFO "hosted: guest console: %.*s\n",
					(int)len, buf);
		sd->retval = HOSTED_OK;
		break;
	}
	case HOSTED_CALL_IPI:
		sd->retval = a2 ? HOSTED_EINVAL : hosted_route_ipi(vcpu->vm, a0, a1);
		break;
	case HOSTED_CALL_GPU:
		sd->retval = hosted_io_gpu(vcpu->vm->io, a0, a1, a2);
		if ((long)sd->retval == -ESHUTDOWN) {
			hosted_abort_group(vcpu);
			sd->exit_reason = GUEST_EXIT_STOPPED;
		}
		break;
	case HOSTED_CALL_GPU_MODEL:
		if (a0 == HOSTED_MODEL_INFO && !a1 &&
		    hosted_model_call(HOSTED_MODEL_PROBE, 0, 0) > 0)
			sd->retval = hosted_io_gpu_info(vcpu->vm->io, a2);
		else
			sd->retval = hosted_model_call(a0, a1, a2);
		break;
	case HOSTED_CALL_VIRTIO:
		if (hosted_vhw_is_revoked(&vcpu->vm->vhw,
					  a1 == HVI_NET ? HOSTED_VHW_NET : HOSTED_VHW_BLOCK))
			sd->retval = HOSTED_EPERM;
		else
			sd->retval = hosted_io_virtio(vcpu->vm->io, a0, a1, a2);
		break;
	default:
		sd->retval = HOSTED_ENOSYS;
		break;
	}
after_switch:
	if (sd->exit_reason != GUEST_EXIT_NONE) {
		sd->exit_flag = 1;
	} else {
		/* A physical IRQ or host scheduling may have crossed a deadline. */
		if (ev->armed)
			hosted_events_update(ev, hosted_counter());
		WRITE_ONCE(sd->event_hint, hosted_events_enabled(ev) &&
			   (ev->pending || hosted_rx_ready(vcpu)));
	}
	/* Do not persist console input bytes in diagnostics. */
	hosted_ledger_record(sd->call_id, a0, a1, a2,
			     sd->call_id == HOSTED_CALL_CONSOLE_RX && (s64)sd->retval > 0 ?
			     0 : (s64)sd->retval);
}

typedef void (*switch_enter_fn)(u64 guest_ttbr, u64 guest_entry, struct hosted_vcpu *vcpu);

__nocfi static void probe_switch_enter(switch_enter_fn fn, u64 guest_ttbr,
				       u64 guest_entry, struct hosted_vcpu *vcpu)
{
	fn(guest_ttbr, guest_entry, vcpu);
}

static struct page *probe_alloc_page(void)
{
	struct page *page = alloc_pages(GFP_KERNEL | __GFP_ZERO, 0);

	return page;
}

static void probe_release(struct probe_alloc *a)
{
	unsigned int i;

	if (a->map) {
		vunmap(a->map);
		a->map = NULL;
	}
	for (i = 0; i < a->pages; i++) {
		if (a->shared[i])
			__free_page(a->shared[i]);
		a->shared[i] = NULL;
	}
	for (i = 0; i < a->nr_tables; i++) {
		if (a->tables[i]) {
			__free_pages(a->tables[i], 0);
			a->tables[i] = NULL;
		}
	}
	a->nr_tables = 0;
}

static struct page *probe_new_table(struct probe_alloc *a)
{
	struct page *page;

	if (a->nr_tables >= PROBE_MAX_TABLES)
		return NULL;
	page = probe_alloc_page();
	if (!page)
		return NULL;
	a->tables[a->nr_tables++] = page;
	return page;
}

static u64 *probe_table_ptr(u64 pa)
{
	return page_address(phys_to_page(pa));
}

static int probe_map_page(struct probe_alloc *a, u64 root_pa, u64 va,
			  u64 pa, u64 attr)
{
	u64 *root = probe_table_ptr(root_pa);
	u64 *l2, *l3;
	u64 e;
	u64 l1i = (va >> 30) & 0x1ff;
	u64 l2i = (va >> 21) & 0x1ff;
	u64 l3i = (va >> 12) & 0x1ff;
	struct page *page;

	e = root[l1i];
	if (!(e & 0x3)) {
		page = probe_new_table(a);
		if (!page)
			return -ENOMEM;
		root[l1i] = page_to_phys(page) | PROBE_PTE_TABLE;
	} else if ((e & 0x3) != PROBE_PTE_TABLE) {
		return -EINVAL;
	}
	l2 = probe_table_ptr(root[l1i] & PROBE_PA_MASK);
	e = l2[l2i];
	if (!(e & 0x3)) {
		page = probe_new_table(a);
		if (!page)
			return -ENOMEM;
		l2[l2i] = page_to_phys(page) | PROBE_PTE_TABLE;
	} else if ((e & 0x3) != PROBE_PTE_TABLE) {
		return -EINVAL;
	}
	l3 = probe_table_ptr(l2[l2i] & PROBE_PA_MASK);
	if (l3[l3i] & 0x3)
		return -EEXIST;
	l3[l3i] = pa | attr;
	return 0;
}

static u64 probe_walk_leaf(u64 root_pa, u64 va)
{
	u64 *p = probe_table_ptr(root_pa);
	u64 e = p[(va >> 30) & 0x1ff];

	if ((e & 0x3) != PROBE_PTE_TABLE)
		return 0;
	p = probe_table_ptr(e & PROBE_PA_MASK);
	e = p[(va >> 21) & 0x1ff];
	if ((e & 0x3) != PROBE_PTE_TABLE)
		return 0;
	p = probe_table_ptr(e & PROBE_PA_MASK);
	e = p[(va >> 12) & 0x1ff];
	return (e & 0x3) == 3 ? e : 0;
}

static u32 *emit_movz(u32 *p, int rd, u32 imm, int hw)
{
	*p++ = 0xD2800000 | ((imm & 0xffff) << 5) | ((hw & 3) << 21) | rd;
	return p;
}

static u32 *emit_movk(u32 *p, int rd, u32 imm, int hw)
{
	*p++ = 0xF2800000 | ((imm & 0xffff) << 5) | ((hw & 3) << 21) | rd;
	return p;
}

static u32 *emit_mov64(u32 *p, int rd, u64 value)
{
	p = emit_movz(p, rd, (u32)value & 0xffff, 0);
	p = emit_movk(p, rd, (u32)(value >> 16) & 0xffff, 1);
	p = emit_movk(p, rd, (u32)(value >> 32) & 0xffff, 2);
	p = emit_movk(p, rd, (u32)(value >> 48) & 0xffff, 3);
	return p;
}

static const char probe_console_msg[] = "hosted probe console\r\n";

static void probe_emit_program(void *map, u64 call_va)
{
	u32 *p = (u32 *)((char *)map + PROBE_PAGE_SIZE);
	u64 page_va = (u64)map + PROBE_PAGE_SIZE;

	memcpy((char *)map + PROBE_PAGE_SIZE + 0x200, probe_console_msg,
	       sizeof(probe_console_msg));
	p = emit_movz(p, 0, HOSTED_CALL_HELLO, 0);
	p = emit_movz(p, 1, 0x4243, 0);
	p = emit_mov64(p, 9, call_va);
	*p++ = 0xD63F0120; /* blr x9 */
	p = emit_movz(p, 0, HOSTED_CALL_TRACE, 0);
	p = emit_movz(p, 1, 0x33, 0);
	p = emit_mov64(p, 9, call_va);
	*p++ = 0xD63F0120; /* blr x9 */
	p = emit_movz(p, 0, HOSTED_CALL_TIME, 0);
	p = emit_movz(p, 1, HOSTED_TIME_FREQ, 0);
	p = emit_mov64(p, 9, call_va);
	*p++ = 0xD63F0120; /* blr x9 */
	p = emit_movz(p, 0, HOSTED_CALL_TIME, 0);
	p = emit_movz(p, 1, HOSTED_TIME_COUNTER, 0);
	p = emit_mov64(p, 9, call_va);
	*p++ = 0xD63F0120; /* blr x9 */
	p = emit_movz(p, 0, HOSTED_CALL_TIMER, 0);
	p = emit_mov64(p, 1, 1000000ULL); /* 1 ms */
	p = emit_mov64(p, 9, call_va);
	*p++ = 0xD63F0120; /* blr x9 */
	p = emit_movz(p, 0, HOSTED_CALL_IDLE, 0);
	p = emit_mov64(p, 1, 10000000ULL); /* 10 ms cap, timer due at 1 ms */
	p = emit_mov64(p, 9, call_va);
	*p++ = 0xD63F0120; /* blr x9 */
	p = emit_movz(p, 0, HOSTED_CALL_YIELD, 0);
	p = emit_movz(p, 1, 0, 0);
	p = emit_mov64(p, 9, call_va);
	*p++ = 0xD63F0120; /* blr x9 */
	p = emit_movz(p, 0, HOSTED_CALL_CONSOLE, 0);
	p = emit_mov64(p, 1, page_va + 0x200);
	p = emit_movz(p, 2, sizeof(probe_console_msg) - 1, 0);
	p = emit_movz(p, 3, 0, 0);
	p = emit_mov64(p, 9, call_va);
	*p++ = 0xD63F0120; /* blr x9 */
	p = emit_movz(p, 0, HOSTED_CALL_EXIT_OLD, 0);
	p = emit_movz(p, 1, 0, 0);
	p = emit_movz(p, 2, 0, 0);
	p = emit_movz(p, 3, 0, 0);
	p = emit_mov64(p, 9, call_va);
	*p++ = 0xD63F0120; /* blr x9 */
	*p++ = 0;          /* udf if EXIT unexpectedly returns */
}

static void probe_emit_spin_program(void *map, u64 call_va)
{
	u32 *p = (u32 *)((char *)map + PROBE_PAGE_SIZE);

	p = emit_mov64(p, 10, 0x10000000ULL);
	*p++ = 0xf100054a; /* subs x10, x10, #1 */
	*p++ = 0x54ffffe1; /* b.ne loop */
	p = emit_movz(p, 0, HOSTED_CALL_EXIT_OLD, 0);
	p = emit_movz(p, 1, 0, 0);
	p = emit_movz(p, 2, 0, 0);
	p = emit_movz(p, 3, 0, 0);
	p = emit_mov64(p, 9, call_va);
	*p++ = 0xD63F0120; /* blr x9 */
	*p++ = 0;          /* udf if EXIT unexpectedly returns */
}

static int probe_setup(struct probe_alloc *a, u64 extra_va, u64 extra_pa,
			u64 *va_out, u64 fwd_stub)
{
	u64 blob_size = switch_blob_end - switch_blob_start;
	u64 vec_size = vec_blob_end - vec_blob_start;
	u64 fwd_vec_size = fwd_vec_blob_end - fwd_vec_blob_start;
	u64 irq_stub_size = irq_stub_blob_end - irq_stub_blob_start;
	u64 irq_call_off = (u64)irq_stub_call_ptr - (u64)irq_stub_blob_start;
	u64 va, root_pa, empty_pa, call_va;
	unsigned int i;
	int rc;

	if (blob_size > 0x800 || vec_size != 0x800 || fwd_vec_size != 0x800 ||
	    !irq_stub_size || irq_stub_size > PROBE_PAGE_SIZE ||
	    HOSTED_RETURN_PAGE + irq_stub_size >
		    PROBE_SHARED_PAGES * PROBE_PAGE_SIZE ||
	    irq_call_off + sizeof(u64) > irq_stub_size || (irq_call_off & 7))
		return -EINVAL;

	a->pages = fwd_stub && !extra_va ? SMP_PAGES : PROBE_SHARED_PAGES;
	for (i = 0; i < a->pages; i++) {
		a->shared[i] = alloc_page(GFP_KERNEL | __GFP_ZERO);
		if (!a->shared[i])
			return -ENOMEM;
	}

	a->map = vmap(a->shared, a->pages, VM_MAP | VM_ALLOC,
		      __pgprot(PROBE_PTE_ATTR | PTE_PXN));
	if (!a->map)
		return -ENOMEM;
	va = (u64)a->map;
	rc = hosted_memory_set_x(va, 1);
	if (rc)
		return rc;

	memcpy(a->map, switch_blob_start, blob_size);
	memset((char *)a->map + blob_size, 0, PROBE_PAGE_SIZE - blob_size);
	call_va = va + (u64)(switch_guest_call - switch_blob_start);
	if (fwd_stub) {
		memcpy((char *)a->map + 0x800, fwd_vec_blob_start, fwd_vec_size);
		memcpy((char *)a->map + HOSTED_RETURN_PAGE,
		       irq_stub_blob_start, irq_stub_size);
		*(u64 *)((char *)a->map + HOSTED_RETURN_PAGE + irq_call_off) =
			call_va;
		for (i = 0; i < 16; i++) {
			/*
			 * IRQ slots go directly to the loader's IRQ entry.
			 * Other exceptions still forward to the guest's fixed
			 * vector stubs.
			 */
			u64 target = (i & 3) == 1 ?
				va + HOSTED_RETURN_PAGE : fwd_stub + i * 16;

			*(u64 *)((char *)a->map + 0x800 + i * 0x80 + 16) =
				target;
		}
	} else {
		memcpy((char *)a->map + 0x800, vec_blob_start, vec_size);
		for (i = 0; i < 16; i++)
			*(u64 *)((char *)a->map + 0x800 + i * 0x80 + 24) = call_va;
	}

	/* Root TTBR1 page and private empty TTBR0 root. */
	{
		struct page *p = probe_new_table(a);
		struct page *q;

		if (!p)
			return -ENOMEM;
		root_pa = page_to_phys(p);
		q = probe_new_table(a);
		if (!q)
			return -ENOMEM;
		empty_pa = page_to_phys(q);
	}

	for (i = 0; i < PROBE_SHARED_PAGES; i++) {
		/*
		 * Page 0 carries the switch and VBAR, page 1 the guest entry
		 * and save areas, and page 2 the loader IRQ entry.  Page 3 is
		 * data (including the initial stack), so keep it NX.
		 */
		u64 attr = PROBE_PTE_ATTR | (i == 3 ? PTE_PXN : 0);

		rc = probe_map_page(a, root_pa, va + i * PROBE_PAGE_SIZE,
				    page_to_phys(a->shared[i]), attr);
		if (rc)
			return rc;
		if ((probe_walk_leaf(root_pa, va + i * PROBE_PAGE_SIZE) &
		     PROBE_PA_MASK) != page_to_phys(a->shared[i]))
			return -EIO;
	}
	if (extra_va) {
		rc = probe_map_page(a, root_pa, extra_va, extra_pa, PROBE_PTE_ATTR);
		if (rc)
			return rc;
		if ((probe_walk_leaf(root_pa, extra_va) & PROBE_PA_MASK) != extra_pa)
			return -EIO;
	}

	if ((u64)(switch_sdata_ptr - switch_blob_start) + sizeof(u64) > blob_size)
		return -EINVAL;
	a->sd = (struct sdata *)((char *)a->map + PROBE_SDATA_OFF);
	memset(a->sd, 0, sizeof(*a->sd));
	*(u64 *)((char *)a->map + (switch_sdata_ptr - switch_blob_start)) =
		(u64)a->sd;
	memset((char *)a->map + PROBE_FPSIMD_OFF, 0, PROBE_FPSIMD_SIZE);
	memset((char *)a->map + PROBE_HOST_FPSIMD_OFF, 0, PROBE_FPSIMD_SIZE);
	a->sd->handler = (u64)host_handler;
	a->sd->guest_ttbr0 = empty_pa;
	a->sd->guest_ttbr = root_pa;
	a->sd->guest_sp = va + PROBE_SHARED_PAGES * PROBE_PAGE_SIZE;
	a->sd->guest_vbar = va + 0x800;
	a->sd->guest_entry = va + PROBE_PAGE_SIZE;
	a->sd->fpsimd_save_ptr = va + PROBE_FPSIMD_OFF;
	a->sd->host_fpsimd_save_ptr = va + PROBE_HOST_FPSIMD_OFF;
	*va_out = va;
	pr_info("hosted: probe table va=%#llx ttbr=%#llx\n", va, root_pa);
	return 0;
}

static int probe_map_guest_range(struct probe_alloc *a,
				 const struct hosted_map *ram, u64 gpa, u64 va,
				 u64 size, u64 attr)
{
	u64 off;

	if (!size || !a->sd)
		return -EINVAL;
	size = ALIGN(size, PROBE_PAGE_SIZE);
	for (off = 0; off < size; off += PROBE_PAGE_SIZE) {
		u64 hpa;
		int rc = hosted_gpa_to_hpa(ram, gpa + off, &hpa);

		if (rc)
			return rc;
		if (hpa & (PROBE_PAGE_SIZE - 1))
			return -EINVAL;
		rc = probe_map_page(a, a->sd->guest_ttbr, va + off, hpa, attr);
		if (rc)
			return rc;
	}
	return 0;
}

static int probe_publish_map(const struct hosted_map *ram, u64 text,
			     u64 image_gpa, u64 map_va)
{
	u64 map_gpa = image_gpa + (map_va - text);
	u64 g2h_off = __builtin_offsetof(struct hosted_phys_map_area, g2h);
	u64 h2g_off = __builtin_offsetof(struct hosted_phys_map_area, h2g);
	struct hosted_map guest = {};
	int rc;

	if (!ram || (map_va & (PROBE_PAGE_SIZE - 1)))
		return -EINVAL;
	if (!ram->count || ram->count > HOSTED_MAX_PAGES ||
	    ram->slots > HOSTED_MAX_MAP_SLOTS)
		return -EINVAL;
	guest.base = ram->base;
	guest.capacity = ram->capacity;
	guest.slots = ram->slots;
	guest.count = ram->count;
	guest.g2h = (unsigned long long *)(map_va + g2h_off);
	guest.h2g = (unsigned int *)(map_va + h2g_off);
	rc = probe_guest_write(ram, map_gpa, &guest, sizeof(guest));
	if (!rc)
		rc = probe_guest_write(ram, map_gpa + g2h_off, ram->g2h,
				       ram->count * sizeof(*ram->g2h));
	if (!rc)
		rc = probe_guest_write(ram, map_gpa + h2g_off, ram->h2g,
				       ram->slots * sizeof(*ram->h2g));
	return rc;
}

static int probe_prepare(struct hosted_vcpu *vcpu)
{
	set_probe_detail(vcpu, "in-progress");
	vcpu->arch.probe_ping_seen = false;
	vcpu->arch.probe_progress = 0;
	vcpu->arch.trace1_seen = false;
	vcpu->arch.guest_masked_calls = 0;
	vcpu->arch.last_guest_daif = 0;
	vcpu->arch.guest_fp_saved_calls = 0;
	vcpu->arch.last_guest_cpacr = 0;
	vcpu->arch.last_fpsimd_saved = false;
	vcpu->arch.host_irq_vector_logged = false;
	vcpu->arch.guest_irq_path_logged = false;
	vcpu->arch.host_after_exec = false;
	vcpu->arch.host_after_exec_irq_logs = 0;
	vcpu->arch.host_after_exec_idle_logs = 0;
	vcpu->arch.events = (struct hosted_events){ .hz = read_sysreg(cntfrq_el0) };
	if (!vcpu->arch.events.hz || vcpu->arch.events.hz > 0xffffffffULL) {
		set_probe_detail(vcpu, "bad-counter-frequency");
		return -EINVAL;
	}
	if (!hosted_symbols_state()->ready) {
		set_probe_detail(vcpu, "no-symbols");
		return -ENODATA;
	}
	if (hosted_symbols_prepare_runtime()) {
		set_probe_detail(vcpu, hosted_runtime_missing());
		return -ENOENT;
	}
	if (smp_processor_id() != vcpu->host_cpu) {
		set_probe_detail(vcpu, "wrong-host-cpu");
		return -EOPNOTSUPP;
	}
	if (hosted_pending_request(vcpu) != HOSTED_FORCE_NONE) {
		set_probe_detail(vcpu, "cancelled");
		return -ECANCELED;
	}
	return 0;
}

static int probe_flush_and_enter(struct hosted_vcpu *vcpu, struct probe_alloc *a,
				 bool dry, bool boot, bool irq_probe)
{
	hosted_dcache_clean((u64)a->map,
			    (u64)a->map + PROBE_SHARED_PAGES * PROBE_PAGE_SIZE);
	hosted_icache_inval((u64)a->map,
			    (u64)a->map + PROBE_SHARED_PAGES * PROBE_PAGE_SIZE);
	pr_info("hosted: probe entry=%#llx ttbr=%#llx dry=%d\n",
		a->sd->guest_entry, a->sd->guest_ttbr, dry);
	if (dry) {
		set_probe_detail(vcpu, "dry-ok");
		return 0;
	}
	a->sd->exit_reason = GUEST_EXIT_NONE;
	a->sd->exit_flag = 0;
	if (hosted_run_begin(vcpu)) {
		set_probe_detail(vcpu, "cancelled");
		return -ECANCELED;
	}
	hosted_migrate_disable();
	probe_switch_enter((switch_enter_fn)((char *)a->map +
			    (switch_host_enter - switch_blob_start)),
			   a->sd->guest_ttbr, a->sd->guest_entry, vcpu);
	hosted_migrate_enable();
	hosted_run_end(vcpu, a->sd->exit_flag, a->sd->exit_reason);
	if (vcpu->exit_reason == GUEST_EXIT_INVALID) {
		set_probe_detail(vcpu, "no-exit");
		return -EIO;
	}
	if (irq_probe) {
		if (vcpu->exit_reason == GUEST_EXIT_PREEMPTED) {
			set_probe_detail(vcpu, "preempted");
			return 0;
		}
		if (vcpu->exit_reason == GUEST_EXIT_STOPPED) {
			set_probe_detail(vcpu, "stopped");
			return 0;
		}
		if (vcpu->exit_reason == GUEST_EXIT_VBAR) {
			set_probe_detail(vcpu, "vbar-changed");
			return -EACCES;
		}
		if (vcpu->exit_reason == GUEST_EXIT_FAULT) {
			set_probe_detail(vcpu, "fault");
			return -EFAULT;
		}
		if (vcpu->exit_reason == GUEST_EXIT_REQUESTED) {
			set_probe_detail(vcpu, "irq-not-taken");
			return -EIO;
		}
		set_probe_detail(vcpu, "irq-rejected");
		return -EIO;
	}
	if (boot) {
		if (vcpu->exit_reason == GUEST_EXIT_REJECTED) {
			set_probe_detail(vcpu, "ttbr-rejected");
			return -EACCES;
		}
		if (vcpu->exit_reason == GUEST_EXIT_FAILED) {
			set_probe_detail(vcpu, "guest-failed");
			return -ENOENT;
		}
		if (vcpu->exit_reason == GUEST_EXIT_STOPPED) {
			set_probe_detail(vcpu, "stopped");
			return -ECANCELED;
		}
		if (vcpu->exit_reason == GUEST_EXIT_REBOOT) {
			set_probe_detail(vcpu, "guest-reboot");
			return -EINTR;
		}
		if (vcpu->exit_reason == GUEST_EXIT_FORCED_RESET) {
			set_probe_detail(vcpu, "forced-reset");
			return -EINTR;
		}
		if (vcpu->exit_reason == GUEST_EXIT_REVOKED) {
			set_probe_detail(vcpu, "revoked");
			return -EPERM;
		}
		if (vcpu->exit_reason == GUEST_EXIT_VBAR) {
			set_probe_detail(vcpu, "vbar-changed");
			return -EACCES;
		}
		if (vcpu->exit_reason == GUEST_EXIT_CHECKPOINT) {
			set_probe_detail(vcpu, "checkpoint");
			return 0;
		}
		if (vcpu->exit_reason == GUEST_EXIT_PREEMPTED) {
			set_probe_detail(vcpu, "preempted");
			return 0;
		}
		if (vcpu->exit_reason == GUEST_EXIT_FAULT) {
			set_probe_detail(vcpu, "fault");
			return -EFAULT;
		}
		if (vcpu->exit_reason == GUEST_EXIT_REQUESTED) {
			set_probe_detail(vcpu, "boot-exit");
			return 0;
		}
		if (vcpu->exit_reason == GUEST_EXIT_RESET) {
			set_probe_detail(vcpu, "guest-reset");
			return 0;
		}
		set_probe_detail(vcpu, "boot-no-exit");
		return -EIO;
	}
	if (vcpu->exit_reason == GUEST_EXIT_REQUESTED && vcpu->arch.probe_ping_seen) {
		set_probe_detail(vcpu, "ok");
		return 0;
	}
	if (vcpu->exit_reason == GUEST_EXIT_VBAR) {
		set_probe_detail(vcpu, "vbar-changed");
		return -EACCES;
	}
	if (vcpu->exit_reason == GUEST_EXIT_FAULT) {
		set_probe_detail(vcpu, "fault");
		return -EFAULT;
	}
	set_probe_detail(vcpu, "rejected");
	return -EIO;
}

int hosted_probe(struct hosted_vcpu *vcpu, bool dry)
{
	struct probe_alloc a = {};
	u64 va = 0, call_va;
	int rc;

	rc = probe_prepare(vcpu);
	if (rc)
		return rc;
	rc = probe_setup(&a, 0, 0, &va, 0);
	if (rc) {
		if (!strcmp(vcpu->detail, "in-progress"))
			set_probe_detail(vcpu, "setup-failed");
		goto out;
	}
	call_va = va + (u64)(switch_guest_call - switch_blob_start);
	probe_emit_program(a.map, call_va);
	a.sd->guest_entry = va + PROBE_PAGE_SIZE;
	rc = probe_flush_and_enter(vcpu, &a, dry, false, false);
out:
	probe_release(&a);
	if (rc) {
		pr_err("hosted: probe failed rc=%d detail=%s\n", rc, vcpu->detail);
		hosted_ledger_dump(16);
	} else {
		pr_info("hosted: probe %s complete calls=%llu refused=%llu progress=%#llx\n",
			dry ? "dry" : "run", hosted_ledger_calls(),
			hosted_ledger_refusals(), vcpu->arch.probe_progress);
	}
	return rc;
}

int hosted_irq_probe(struct hosted_vcpu *vcpu)
{
	struct probe_alloc a = {};
	u64 va = 0, call_va;
	int rc;

	rc = probe_prepare(vcpu);
	if (rc)
		return rc;
	rc = probe_setup(&a, 0, 0, &va, 0);
	if (rc) {
		if (!strcmp(vcpu->detail, "in-progress"))
			set_probe_detail(vcpu, "setup-failed");
		goto out;
	}
	call_va = va + (u64)(switch_guest_call - switch_blob_start);
	probe_emit_spin_program(a.map, call_va);
	a.sd->guest_entry = va + PROBE_PAGE_SIZE;
	a.sd->guest_irq_enable = 1;
	rc = probe_flush_and_enter(vcpu, &a, false, false, true);
out:
	probe_release(&a);
	if (rc) {
		pr_err("hosted: irq probe failed rc=%d detail=%s\n", rc, vcpu->detail);
		hosted_ledger_dump(16);
	} else {
		pr_info("hosted: irq probe complete calls=%llu refused=%llu\n",
			hosted_ledger_calls(), hosted_ledger_refusals());
	}
	return rc;
}

static int probe_find_sym(const char *buf, size_t size, const char *name,
			  u64 *out)
{
	size_t nlen = strlen(name);
	const char *p = buf, *end = buf + size;

	while (p < end) {
		const char *le = p;
		const char *sp;
		int hlen;

		while (le < end && *le != '\n')
			le++;
		if ((size_t)(le - p) > nlen &&
		    !strncmp(le - nlen, name, nlen) && le[-nlen - 1] == ' ') {
			u64 v = 0;

			sp = p;
			while (sp < le && *sp != ' ')
				sp++;
			hlen = (int)(sp - p);
			if (hlen <= 0 || hlen > 16)
				return -EINVAL;
			for (int i = 0; i < hlen; i++) {
				char c = p[i];

				v <<= 4;
				if (c >= '0' && c <= '9')
					v |= c - '0';
				else if (c >= 'a' && c <= 'f')
					v |= c - 'a' + 10;
				else if (c >= 'A' && c <= 'F')
					v |= c - 'A' + 10;
				else
					return -EINVAL;
			}
			*out = v;
			return 0;
		}
		p = le == end ? end : le + 1;
	}
	return -ENOENT;
}

static void hosted_secondary_worker(struct work_struct *work)
{
	struct hosted_secondary *slot = container_of(work, struct hosted_secondary, work);
	struct hosted_vcpu *cpu = slot->cpu;
	struct probe_alloc a = { .map = (void *)slot->sd->guest_arg2, .sd = slot->sd };
	int rc;

	if (smp_processor_id() != cpu->host_cpu || read_sysreg(CurrentEL) != CurrentEL_EL1 ||
	    read_sysreg(cntfrq_el0) != cpu->arch.events.hz) {
		hosted_abort_group(cpu);
		return;
	}
	rc = probe_flush_and_enter(cpu, &a, false, true, false);
	if (rc != -ECANCELED || !READ_ONCE(cpu->request))
		hosted_abort_group(cpu);
}

static long hosted_start_secondary(struct hosted_vcpu *cpu, struct sdata *sd,
				   u64 id, u64 entry)
{
	struct hosted_smp *group = cpu->vm->smp;
	struct hosted_secondary *slot;
	unsigned int i;
	u64 leaf;

	if (cpu->id || !group || !id || id >= cpu->vm->nr_vcpus ||
	    entry != group->entry)
		return HOSTED_EINVAL;
	slot = &group->slots[id];
	if (slot->started)
		return HOSTED_EBUSY;
	for (i = 0; i < PROBE_SHARED_PAGES; i++) {
		if (probe_walk_guest_leaf(cpu->arch.boot.ram, sd->guest_ttbr,
			slot->sd->guest_arg2 + i * PROBE_PAGE_SIZE, &leaf) ||
		    leaf != slot->cpu->arch.boot.shared_hpa[i])
			return HOSTED_EPERM;
	}
	slot->sd->guest_ttbr = sd->guest_ttbr;
	slot->sd->guest_entry = entry;
	slot->cpu->arch.events.hz = cpu->arch.events.hz;
	slot->started = hosted_queue_secondary(slot->cpu->host_cpu, &slot->work);
	return slot->started ? HOSTED_OK : HOSTED_EBUSY;
}

static int hosted_create_group(struct hosted_vcpu *boot, struct probe_alloc *a,
			       u64 secondary)
{
	struct hosted_smp *group;
	unsigned int i, n;

	if (a->pages != SMP_PAGES)
		return -EINVAL;
	group = kzalloc(sizeof(*group), GFP_KERNEL);
	if (!group)
		return -ENOMEM;
	boot->vm->smp = group;
	group->entry = secondary;
	for (i = 1; i < HOSTED_MAX_VCPUS; i++) {
		struct hosted_secondary *slot = &group->slots[i];
		struct hosted_vcpu *cpu = &boot->vm->vcpus[i];
		void *base = a->map + i * VCPU_BYTES;
		struct sdata *sd = base + PROBE_SDATA_OFF;
		u64 va = (u64)base;
		int rc = hosted_memory_set_x(va, 1);

		if (rc)
			return rc;
		/* Clone only pristine code and state, before the boot switch. */
		memcpy(base, a->map, VCPU_BYTES);
		*(u64 *)(base + (switch_sdata_ptr - switch_blob_start)) = (u64)sd;
		*(u64 *)(base + HOSTED_RETURN_PAGE +
			 (irq_stub_call_ptr - irq_stub_blob_start)) = va;
		for (n = 1; n < 16; n += 4)
			*(u64 *)(base + 0x800 + n * 0x80 + 16) = va + HOSTED_RETURN_PAGE;
		sd->guest_arg2 = va;
		sd->guest_vbar = va + 0x800;
		sd->guest_sp = va + VCPU_BYTES;
		sd->fpsimd_save_ptr = va + PROBE_FPSIMD_OFF;
		sd->host_fpsimd_save_ptr = va + PROBE_HOST_FPSIMD_OFF;
		cpu->arch = (struct hosted_vcpu_arch){ .boot = boot->arch.boot };
		cpu->arch.boot.hc_va = va;
		for (n = 0; n < PROBE_SHARED_PAGES; n++)
			cpu->arch.boot.shared_hpa[n] = page_to_phys(a->shared[i * PROBE_SHARED_PAGES + n]);
		cpu->request = HOSTED_FORCE_NONE;
		slot->cpu = cpu;
		slot->sd = sd;
		INIT_WORK(&slot->work, hosted_secondary_worker);
	}
	return 0;
}

static void hosted_drain_group(struct hosted_vm *vm)
{
	struct hosted_smp *group = vm->smp;
	unsigned int i;

	if (!group)
		return;
	hosted_stop_peers(vm);
	for (i = 1; i < HOSTED_MAX_VCPUS; i++) {
		if (group->slots[i].started)
			flush_work(&group->slots[i].work);
		memset(&vm->vcpus[i].arch.boot, 0, sizeof(vm->vcpus[i].arch.boot));
	}
	vm->smp = NULL;
	kfree(group);
}

int hosted_linux_probe(struct hosted_vcpu *vcpu, bool dry, bool boot)
{
	const struct guest_files *files = &vcpu->vm->files;
	const struct hosted_map *ram = &files->ram;
	const struct firmware *image = files->refs[GUEST_IMAGE];
	const struct firmware *symbols = files->refs[GUEST_SYMBOLS];
	const struct firmware *dtb = files->refs[GUEST_DTB];
	struct probe_alloc a = {};
	struct linux_boot_ctx ctx = {};
	u64 text, end, entry, entry_pa, gpa, image_hpa, va, vec_stub;
	u64 image_gpa, map_va = 0, map_gpa = 0;
	u64 fdt_gpa = 0, fdt_size = 0;
	u64 extra_va, secondary;
	const struct page *dummy;
	int rc;

	set_probe_detail(vcpu, "invalid-image");
	if (!image || !symbols || !image->data || !symbols->data ||
	    !image->size || !symbols->size || !hosted_map_valid(ram))
		return -EINVAL;
	if (boot && (!dtb || !dtb->data || !dtb->size))
		return -EINVAL;
	if (probe_find_sym((const char *)symbols->data, symbols->size, "_text", &text) ||
	    probe_find_sym((const char *)symbols->data, symbols->size,
			   "__hosted_entry", &entry) ||
	    probe_find_sym((const char *)symbols->data, symbols->size,
			   "hosted_vec_stubs", &vec_stub) ||
	    probe_find_sym((const char *)symbols->data, symbols->size,
			   "_end", &end))
		return -ENODATA;
	if (!text || !end || end <= text || end - text > PROBE_IMAGE_SLOT)
		return -EINVAL;
	if (!vec_stub || (vec_stub & 0xf) || vec_stub < text ||
	    vec_stub + 0x100 > end)
		return -EINVAL;
	if (boot) {
		if (probe_find_sym((const char *)symbols->data, symbols->size,
				   "hosted_phys_map_area", &map_va))
			return -ENODATA;
		if ((map_va & (PROBE_PAGE_SIZE - 1)) || map_va < text ||
		    map_va + sizeof(struct hosted_phys_map_area) > end)
			return -EINVAL;
		if (ALIGN(dtb->size, PROBE_PAGE_SIZE) >
		    PROBE_GUEST_IMAGE_OFF - PROBE_GUEST_DTB_OFF)
			return -EINVAL;
	}
	if (!text || entry < text || (entry & (PROBE_PAGE_SIZE - 1)) ||
	    entry - text > image->size - PROBE_PAGE_SIZE)
		return -EINVAL;

	image_gpa = ram->base + PROBE_GUEST_IMAGE_OFF;
	gpa = image_gpa + (entry - text);
	rc = hosted_gpa_to_hpa(ram, gpa, &image_hpa);
	if (rc)
		return rc;
	image_hpa &= ~(PROBE_PAGE_SIZE - 1);
	entry_pa = image_hpa;
	if (!entry_pa || entry_pa >= HOSTED_PA_LIMIT)
		return -EINVAL;
	if (boot) {
		map_gpa = image_gpa + (map_va - text);
		fdt_gpa = ram->base + PROBE_GUEST_DTB_OFF;
		fdt_size = dtb->size;
	}

	rc = probe_prepare(vcpu);
	if (rc)
		return rc;
	extra_va = boot ? 0 : entry;
	rc = probe_setup(&a, extra_va, entry_pa, &va, vec_stub);
	if (rc) {
		if (!strcmp(vcpu->detail, "in-progress"))
			set_probe_detail(vcpu, "setup-failed");
		goto out;
	}
	if (boot) {
		u64 expected;
		unsigned int i;

		rc = probe_map_guest_range(&a, ram, image_gpa, text,
					   end - text, PROBE_PTE_ATTR);
		if (rc) {
			set_probe_detail(vcpu, "image-map-failed");
			goto out;
		}
		rc = probe_map_guest_range(&a, ram, fdt_gpa, PROBE_FDT_VA,
					   fdt_size, PROBE_PTE_ATTR);
		if (rc) {
			set_probe_detail(vcpu, "fdt-map-failed");
			goto out;
		}
		rc = probe_publish_map(ram, text, image_gpa, map_va);
		if (rc) {
			set_probe_detail(vcpu, "map-publish-failed");
			goto out;
		}
		if ((probe_walk_leaf(a.sd->guest_ttbr, entry) & PROBE_PA_MASK) !=
		    entry_pa) {
			set_probe_detail(vcpu, "entry-map-failed");
			rc = -EIO;
			goto out;
		}
		if (hosted_gpa_to_hpa(ram, map_gpa, &expected) ||
		    (probe_walk_leaf(a.sd->guest_ttbr, map_va) & PROBE_PA_MASK) !=
		    (expected & PROBE_PA_MASK)) {
			set_probe_detail(vcpu, "map-map-failed");
			rc = -EIO;
			goto out;
		}
		ctx.active = true;
		ctx.ram = ram;
		ctx.text_va = text;
		ctx.image_gpa = image_gpa;
		ctx.image_size = end - text;
		ctx.fdt_va = PROBE_FDT_VA;
		ctx.fdt_gpa = fdt_gpa;
		ctx.fdt_size = fdt_size;
		ctx.hc_va = va;
		for (i = 0; i < PROBE_SHARED_PAGES; i++)
			ctx.shared_hpa[i] = page_to_phys(a.shared[i]);
		vcpu->arch.boot = ctx;
		if (probe_find_sym((const char *)symbols->data, symbols->size,
				   "__hosted_secondary", &secondary) ||
		    secondary < text || secondary >= end || (secondary & 3)) {
			rc = -ENOEXEC;
			goto out;
		}
		rc = hosted_create_group(vcpu, &a, secondary);
		if (rc)
			goto out;
		/* Publish after cloning; secondary slots do not need the list. */
		for (i = 0; i < SMP_PAGES; i++)
			((u64 *)(a.map + HOSTED_SWITCH_PAGES_OFF))[i] =
				page_to_phys(a.shared[i]);
		probe_guest_cache(ram, image_gpa, end - text);
		a.sd->guest_entry = entry;
		a.sd->guest_arg0 = ram->base + PROBE_GUEST_DTB_OFF;
		a.sd->guest_arg1 = (1ULL << 63) | 0xe11ULL;
		a.sd->guest_arg2 = va;
		a.sd->guest_arg3 = page_to_phys(a.shared[0]);
		a.sd->guest_arg4 = image_gpa;
		a.sd->guest_arg5 = 1;
	} else {
		a.sd->guest_entry = entry;
		a.sd->guest_arg0 = ram->base + PROBE_GUEST_DTB_OFF;
		a.sd->guest_arg1 = (1ULL << 63) | 0xe11ULL;
		a.sd->guest_arg2 = va;
		a.sd->guest_arg3 = page_to_phys(a.shared[0]);
		a.sd->guest_arg4 = image_gpa;
		a.sd->guest_arg5 = 0x4b4f;
		/* The image page was copied by populate; make it visible before entry. */
		dummy = phys_to_page(entry_pa);
		if (dummy) {
			hosted_dcache_clean((u64)page_address(dummy),
					    (u64)page_address(dummy) + PROBE_PAGE_SIZE);
			hosted_icache_inval((u64)page_address(dummy),
					    (u64)page_address(dummy) + PROBE_PAGE_SIZE);
		}
	}
	rc = probe_flush_and_enter(vcpu, &a, dry, boot, false);
out:
	hosted_drain_group(vcpu->vm);
	memset(&vcpu->arch.boot, 0, sizeof(vcpu->arch.boot));
	probe_release(&a);
	if (rc) {
		pr_err("hosted: linux %s failed rc=%d detail=%s\n",
		       boot ? "boot" : "probe", rc, vcpu->detail);
		hosted_ledger_dump(16);
	} else {
		pr_info("hosted: linux %s %s complete calls=%llu refused=%llu progress=%#llx\n",
			boot ? "boot" : "probe", dry ? "dry" : "run",
			hosted_ledger_calls(), hosted_ledger_refusals(),
			vcpu->arch.probe_progress);
	}
	return rc;
}
