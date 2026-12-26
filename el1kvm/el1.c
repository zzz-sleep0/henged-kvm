// SPDX-License-Identifier: GPL-2.0
/* Native EL1 execution. No instruction retirement loop. Only the
 * exception boundary can return control to the C side of this backend. */
#include <clocksource/arm_arch_timer.h>
#include <linux/hrtimer.h>
#include <linux/mm.h>
#include <linux/mutex.h>
#include <linux/sched/signal.h>
#include <asm/daifflags.h>
#include <asm/neon.h>
#include <asm/simd.h>
#include <asm/sysreg.h>
#include "el1.h"
#include "gki.h"

#define SH_DAIF          0x3c0ULL
#define SH_NZCV          0xf0000000ULL
#define SH_EC_IABT_LOW   0x20
#define SH_EC_IABT_CUR   0x21
#define SH_EC_DABT_LOW   0x24
#define SH_EC_DABT_CUR   0x25
#define SH_EC_BRK        0x3c

static_assert(offsetof(struct kvm_regs, regs.pc) == SH_REG_PC);
static_assert(offsetof(struct kvm_regs, fp_regs.vregs) == SH_REG_FP);
static_assert(offsetof(struct kvm_regs, fp_regs.fpsr) == SH_REG_FPSR);
static_assert(offsetof(struct kvm_regs, fp_regs.fpcr) == SH_REG_FPCR);
static_assert(!(SH_BR_BASE & 63) && SH_BLR_BASE == SH_BR_BASE + 32);
static_assert(SH_IC_BASE == SH_BLR_BASE + 32);
static_assert(!(SH_DAIF_READ & 0x180) && (SH_TLS_READ & 0x80) && (SH_SP_READ & 0x80));
static_assert(SH_SCTLR_READ == SH_SP_READ + 32 && (SH_SCTLR_READ & 0x100));
static_assert(SH_TLBI_BASE == SH_SCTLR_READ + 32 && (SH_TLBI_BASE & 0x100) && !(SH_IC_BASE & 0x100));
static_assert(SH_CNTVCT_READ == SH_TLBI_BASE + 32 && (SH_CNTVCT_READ & 0x100));
static_assert(SH_CNTFRQ == 24000000 && SH_CNT_SHIFT - SH_CNT_STAMP == 17);
static_assert(SH_COUNTER_WINDOW == BIT(SH_DAIF_BITS - SH_OP_SHIFT));
static_assert((SH_TLS_READ ^ SH_SP_READ) == 32 && !(SH_TLS_READ & 32));
static_assert(4096 + offsetof(struct sh_literals, tls) == SH_LITERAL_TLS);
static_assert(4096 + offsetof(struct sh_literals, sp_el0) == SH_LITERAL_SP);
static_assert(4096 + offsetof(struct sh_literals, sctlr) == SH_LITERAL_SCTLR);
static_assert(4096 + offsetof(struct sh_literals, tlbi_first) == SH_LITERAL_TLBI_FIRST);
static_assert(4096 + offsetof(struct sh_literals, tlbi_end) == SH_LITERAL_TLBI_END);
static_assert(4096 + offsetof(struct sh_literals, cnt_base) == SH_LITERAL_CNT_BASE);
static_assert(4096 + offsetof(struct sh_literals, cnt_limit) == SH_LITERAL_CNT_LIMIT);
static_assert(offsetof(struct sh_exchange, root) == SH_TTBR);
static_assert(offsetof(struct sh_exchange, upper) == SH_UPPER);
static_assert(offsetof(struct sh_exchange, sp) == SH_SP);
static_assert(offsetof(struct sh_exchange, state) == SH_STATE);
static_assert(offsetof(struct sh_exchange, esr) == SH_ESR);
static_assert(offsetof(struct sh_exchange, far) == SH_FAR);
static_assert(offsetof(struct sh_exchange, fpen) == SH_FPEN);
static_assert(offsetof(struct sh_exchange, fast) == SH_FAST);
static_assert(SH_VA_BITS == 48 && SH_GATE_BITS == 39 && SH_WINDOW_BITS == 38);
static_assert(SH_GATE_VA >= SH_VA_LIMIT && SH_GATE_VA < BIT_ULL(SH_GATE_BITS));
static_assert(SH_WINDOW_BITS - PAGE_SHIFT + 1 + SH_IC_VALID == 64);

#ifdef SH_TIMING
static_assert(offsetof(struct sh_exchange, ticks) == SH_TICKS);

static inline u64 sh_cycles(void)
{
	isb();
	return read_sysreg(cntvct_el0);
}
#endif

/* The hardware I bit stays clear in the guest. This deadline also breaks
 * out of a branch-to-self even if the virtual DAIF masks every guest IRQ. */
struct sh_slice {
	struct hrtimer timer;
	u64 end, armed;
	bool expired, counter_read;
};

static enum hrtimer_restart sh_expire(struct hrtimer *timer)
{
	struct sh_slice *slice = container_of(timer, struct sh_slice, timer);

	WRITE_ONCE(slice->expired, true);
	return HRTIMER_NORESTART;
}

/* Only the owner programs this pinned timer. Do not push out the
 * scheduling bound when the guest rewrites a comparator or masks it. */
static int sh_arm_slice(struct sh_slice *slice, struct sh_cpu *cpu)
{
	u64 cutoff = sh_timer_deadline_ns(cpu, ktime_get_ns(), slice->end);

	cpu->timer_changed = false;
	if (!cutoff)
		return -EINTR;
	if (slice->armed == cutoff)
		return 0;
	if (slice->armed)
		hrtimer_cancel(&slice->timer);
	slice->armed = cutoff;
	WRITE_ONCE(slice->expired, false);
	hrtimer_start(&slice->timer, cutoff, HRTIMER_MODE_ABS_PINNED);
	if (cutoff < slice->end)
		cpu->stats.el1_deadlines++;
	return 0;
}

/* Keep these categories disjoint. A full trip through the host is more
 * expensive than a marker completed entirely in the transition page. */
static void sh_account_system(struct sh_cpu_stats *s, u32 insn)
{
	u32 op = insn & ~31U;

	s->el1_sys_traps++;
#ifdef SH_TIMING
	if (sh_tlbi_asid(insn))
		s->el1_tlbi_asid++;
	else if (sh_tlbi_all(insn))
		s->el1_tlbi_vmalle1++;
	else if (op == 0xd5181000)
		s->el1_sctlr_writes++;
	else if (op == 0xd5182040)
		s->el1_tcr_writes++;
	else if (op == 0xd5182000)
		s->el1_ttbr0_writes++;
	else if (op == 0xd5182020)
		s->el1_ttbr1_writes++;
#endif
	if (sh_tlbi_va(insn) || sh_tlbi_asid(insn) || sh_tlbi_all(insn))
		s->el1_sys_tlbi++;
	else if (op == 0xd50b7520 || sh_ic_all(insn))
		s->el1_sys_ic++;
	else if (sh_dc_maint(insn))
		s->el1_sys_dc++;
	else if (op == 0xd50b7420)
		s->el1_sys_zva++;
	else if ((op & ~BIT(21)) == 0xd51b4220 || (insn & 0xfffff0df) == 0xd50340df)
		s->el1_sys_daif++;
	else if (op == 0xd53be020 || op == 0xd53be040)
		s->el1_sys_counter++;
	else if ((op & 0xffdff000) == 0xd51be000)
		s->el1_sys_timer++;
	else if ((op & ~BIT(21)) == 0xd51bd040 || (op & ~BIT(21)) == 0xd51bd060 ||
		 (op & ~BIT(21)) == 0xd518d080)
		s->el1_sys_tls++;
	else if (insn == 0xd69f03e0)
		s->el1_sys_eret++;
	else if ((insn & 0xfff00000) == 0xd5300000)
		s->el1_sys_mrs++;
	else if ((insn & 0xfff00000) == 0xd5100000)
		s->el1_sys_msr++;
	else
		s->el1_sys_other++;
}

static int sh_marker(const struct sh_vm *vm, struct sh_cpu *cpu, struct kvm_run *run)
{
	u64 old = cpu->sys.sctlr, pc = cpu->core.regs.pc;
	u32 insn;
	int ret = sh_shadow_word(vm, cpu, &insn);

	if (ret)
		return ret;
	if (sh_unprivileged(insn))
		return sh_transfer(vm, cpu, run, insn);
	if ((insn & 0xfffffc1f) == 0xd65f0000 || (insn & 0xffdffc1f) == 0xd61f0000)
		cpu->stats.el1_indirect++;
	else
		sh_account_system(&cpu->stats, insn);
	ret = sh_trap_insn(vm, cpu, run, insn);
	if (ret != SH_ADVANCE)
		return ret;
	if ((insn & ~31U) == 0xd50b7520 || sh_ic_all(insn))
		return sh_shadow_ic(vm, cpu, insn);
	if ((insn & ~31U) == 0xd53be040 && !vm->el1->windows[cpu->id]->view->lower) {
		/* Record the read. A single timestamp is not a polling loop. */
		vm->el1->windows[cpu->id]->entry_hint = BIT_ULL(SH_CNT_VALID);
	} else if (sh_tlbi_asid(insn)) {
		sh_shadow_asid(vm, cpu, sh_read_x(cpu, insn & 31), !(insn & 0x400));
	} else if (sh_tlbi_va(insn)) {
		sh_shadow_unmap(vm, cpu, sh_read_x(cpu, insn & 31), !(insn & 0x400));
	} else if ((insn & ~31U) == 0xd5181000 || (insn & ~31U) == 0xd5182040 || sh_tlbi_all(insn)) {
		if (sh_tlbi_all(insn) && !(insn & 0x400))
			sh_el1_invalidate(vm->el1, false);
		else
			sh_el1_reset(vm->el1, cpu->id);
		if (!(old & 1) && (cpu->sys.sctlr & 1)) {
			cpu->stats.el1_mmu_enables++;
			pr_info_ratelimited("el1kvm: MMU enabled at guest PC=%#llx next=%#llx TTBR0=%#llx TCR=%#llx\n",
					    pc, pc + 4, cpu->sys.ttbr0, cpu->sys.tcr);
		}
	}
	return ret;
}

static int sh_sync(const struct sh_vm *vm, struct sh_cpu *cpu, struct kvm_run *run,
		   const struct sh_exchange *x)
{
	u64 pc = cpu->core.regs.pc;
	unsigned int ec = (x->esr >> 26) & 63;
	int ret;

	if (ec != SH_EC_IABT_CUR && ec != SH_EC_IABT_LOW)
		cpu->vector_pending = false;
	switch (ec) {
	case SH_EC_IABT_LOW:
	case SH_EC_IABT_CUR:
		if (pc != x->far || (pc & 3))
			return -ENOEXEC;
		ret = sh_shadow_fault(vm, cpu, run, SH_FETCH, pc);
		break;
	case SH_EC_DABT_LOW:
	case SH_EC_DABT_CUR:
		/* Before the first upper mapping, the empty TTBR1 retains
		 * host T1SZ. A valid 48-bit upper VA can fault on size.
		 * Tagged data also takes an address-size fault with TBI off. */
		if ((x->esr & 63) > 15)
			return -EOPNOTSUPP;
		ret = sh_shadow_fault(vm, cpu, run, (x->esr & 64) ? SH_STORE : SH_LOAD, x->far);
		break;
	case SH_EC_BRK:
		/* The band containing the gate always returns through the
		 * checked PC path in C, as do noncanonical targets. */
		if ((x->esr & 0xffff) != ((SH_MARKER >> 5) & 0xffff) &&
		    (x->esr & 0xffc0) != SH_BR_BASE && (x->esr & 0xffe0) != SH_IC_BASE &&
		    (x->esr & 0xffc0) != SH_DAIF_WRITE && (x->esr & 0xffc0) != SH_TLS_READ &&
		    (x->esr & 0xffe0) != SH_SCTLR_READ && (x->esr & 0xffe0) != SH_TLBI_BASE &&
		    (x->esr & 0xffe0) != SH_CNTVCT_READ)
			return -EOPNOTSUPP;
		ret = sh_marker(vm, cpu, run);
		break;
	default:
		return -EOPNOTSUPP;
	}
	if (ret == SH_ADVANCE)
		cpu->core.regs.pc += 4;
	return ret;
}

/* Called with migration and interrupts disabled. The host timer driver
 * clears EL0VCTEN on CPUs requiring a CNTVCT read workaround. Do not use
 * a raw counter there. Bracket the guest sample and use the later stamp
 * so time spent sampling is never added to the guest twice. */
static void sh_arm_counter(const struct sh_cpu *cpu, struct sh_literals *lit,
			   struct sh_exchange *x)
{
	u64 start, stamp, limit;

	if ((x->fast & BIT_ULL(SH_PENDING)) || read_sysreg(cntfrq_el0) != 19200000 ||
	    !(read_sysreg(cntkctl_el1) & ARCH_TIMER_USR_VCT_ACCESS_EN))
		return;
	isb();
	start = read_sysreg(cntvct_el0);
	limit = sh_counter_limit(cpu, &lit->cnt_base);
	if (!limit)
		return;
	isb();
	stamp = read_sysreg(cntvct_el0);
	if (stamp - start > 32) /* at most 40 of the 64 guest ticks reserved */
		return;
	lit->cnt_limit = limit;
	x->fast |= BIT_ULL(SH_CNT_VALID) | ((stamp << SH_CNT_STAMP) &
		   GENMASK_ULL(SH_CNT_SHIFT - 1, SH_CNT_STAMP));
}

/* Compare only completed intervals sampled around the assembly with
 * interrupts masked. Short fault handlers must not erase the evidence of
 * a peer's long window. Count each returning window at most once. */
static void sh_account_parallel(struct sh_el1 *e, struct sh_window *w, u64 begin, u64 end)
{
	const u64 threshold = 10 * NSEC_PER_USEC;
	unsigned int i;

	if (end <= begin + threshold)
		return;
	w->last_cpu = smp_processor_id();
	w->last_start = begin;
	w->last_end = end;
	for (i = 0; i < SH_MAX_VCPUS; i++) {
		struct sh_window *peer = e->windows[i];

		if (!peer || peer == w || peer->last_cpu == w->last_cpu)
			continue;
		if (min(end, peer->last_end) > max(begin, peer->last_start) + threshold) {
			w->cpu->stats.el1_parallel++;
			break;
		}
	}
}

/* Limit the number of consecutive re-entries under the same active
 * reference. Keep the packed gate counters until the final exit. No
 * access to a binding is permitted after dropping that reference. */
#define SH_LOCAL_LIMIT 15

static bool sh_local_exit(const struct sh_vm *vm, struct sh_window *w,
			  struct sh_exchange *x, u32 *word)
{
	struct sh_cpu *cpu = w->cpu;
	u64 next = cpu->core.regs.pc + 4;

	if ((x->fast & (BIT_ULL(SH_PENDING) | BIT_ULL(SH_IC_VALID) |
			BIT_ULL(SH_TLBI_VALID) | BIT_ULL(SH_CNT_VALID))) || !sh_guest_va(next))
		return false;
	switch ((x->esr >> 26) & 63) {
	case SH_EC_BRK:
		if ((x->esr & 0xffff) != ((SH_MARKER >> 5) & 0xffff) ||
		    sh_shadow_word(vm, cpu, word) || !sh_local_sysreg(cpu, *word))
			return false;
		/* A local MSR can change either inactive register. */
		w->literals->tls = cpu->sys.tpidr_el1;
		w->literals->sp_el0 = cpu->core.regs.sp;
		break;
	case SH_EC_DABT_CUR:
		/* Only a read permission fault at the last level. */
		if ((x->esr & 0x7ff) != 0x0f || !sh_shadow_mixed(w, x->far))
			return false;
		*word = 0; /* no system instruction can have this encoding */
		break;
	default:
		return false;
	}
	cpu->core.regs.pc = next;
	/* The active SP and NZCV are the values returned by the assembly. */
	x->state = (x->state & SH_NZCV) | PSR_D_BIT | PSR_A_BIT | PSR_F_BIT | PSR_MODE_EL1t | PSR_PAN_BIT;
	return true;
}

static int sh_enter_once(const struct sh_vm *vm, struct sh_cpu *cpu,
			 struct kvm_run *run, struct sh_slice *slice)
{
	struct sh_el1 *e = vm->el1;
	struct sh_window *w = e->windows[cpu->id];
	struct sh_runner *runner = &e->runners[cpu->id];
	unsigned int requests, count = 0, i;
	u32 local[SH_LOCAL_LIMIT];
	bool parallel = vm->nr_vcpus > 1, idle;
	u64 reset_seq = cpu->reset_seq, begin = 0, end = 0;
	__u64 *sp = sh_gpr_or_sp(cpu, 31);
	u64 pstate = cpu->core.regs.pstate;
	bool lower = (pstate & PSR_MODE_MASK) == PSR_MODE_EL0t, poll;
	struct sh_exchange x = {
		.sp = *sp,
		.state = (pstate & SH_NZCV) | PSR_D_BIT | PSR_A_BIT | PSR_F_BIT |
			 (lower ? PSR_MODE_EL0t : PSR_MODE_EL1t | PSR_PAN_BIT),
		.fpen = sh_simd_enabled(cpu) ? (3U << 20) : 0,
	};
	unsigned long flags;
	int vector, ret;
#ifdef SH_TIMING
	u64 start, ticks = 0, window = 0, local_ns = 0;
	u32 hz = read_sysreg(cntfrq_el0);
#endif

	if (!sh_guest_va(cpu->core.regs.pc) || !sh_valid_pstate(pstate))
		return -ENOEXEC;
	if (unlikely(READ_ONCE(e->stale))) {
		sh_el1_invalidate(e, true);
		cpu->stats.el1_host_invalidations++;
	}
	if (!w->view || w->view->lower != lower || w->view->ttbr0 != cpu->sys.ttbr0 ||
	    w->view->ttbr1 != cpu->sys.ttbr1) {
		sh_flush_tlb(cpu);
		sh_select_view(w, cpu, lower);
	}
	/* A cached vector page may execute without a new instruction
	 * abort. Do not attribute a later fetch fault to vector entry. */
	if (unlikely(cpu->vector_pending)) {
		u32 word;

		if (!sh_shadow_word(vm, cpu, &word))
			cpu->vector_pending = false;
	}
	x.root = virt_to_phys(w->view->root);
	x.upper = virt_to_phys(w->view->high ? w->view->upper : w->view->empty);
	/* Use the same line snapshot as sh_prepare_entry(). */
	poll = w->entry_hint == BIT_ULL(SH_CNT_VALID);
	x.fast = (poll ? 0 : w->entry_hint) | ((pstate & SH_DAIF) << (SH_DAIF_BITS - 6));
	if (cpu->entry_irqs || cpu->serror_pending)
		x.fast |= BIT_ULL(SH_PENDING);
	/* In EL1h SP_EL0 is inactive. No virtual register writes or mode
	 * switches can complete in the gate, so refresh only at re-entry.
	 * Firmware can read SCTLR between successive TLBI instructions.
	 * MRS can also end counter polling without leaving the gate. */
	if (!(x.fast & BIT_ULL(SH_IC_VALID)) && (pstate & PSR_MODE_MASK) == PSR_MODE_EL1h) {
		w->literals->tls = cpu->sys.tpidr_el1;
		w->literals->sp_el0 = cpu->core.regs.sp;
		w->literals->sctlr = cpu->sys.sctlr;
		x.fast |= BIT_ULL(SH_MRS_VALID);
	} else if (lower && !(x.fast & BIT_ULL(SH_IC_VALID))) {
		/* Only TPIDR_EL0 gets a literal marker in EL0 copies. The
		 * physical register remains private to the transition code. */
		w->literals->tls = cpu->sys.tpidr_el0;
		w->literals->sp_el0 = 0;
		w->literals->sctlr = 0;
		x.fast |= BIT_ULL(SH_MRS_VALID);
	}
	w->entry_hint = 0;
	if (!may_use_simd())
		return -EOPNOTSUPP;
	/* Pin the view under both locks. While the VM mutex is dropped the
	 * only shared state accessed here is protected by window_lock or by
	 * the active reference. No user access or sleeping before detach. */
	kernel_neon_begin();
	raw_spin_lock_irqsave(&e->window_lock, flags);
	/* A concurrent IRQ_LINE either changed the snapshot before this
	 * lock, or will see the published runner and request an exit. */
	if (unlikely(e->stale || READ_ONCE(cpu->irq_lines) != cpu->entry_irqs)) {
		raw_spin_unlock_irqrestore(&e->window_lock, flags);
		kernel_neon_end();
		return SH_TRAP;
	}
	runner->task = current;
	runner->requests = 0;
	WRITE_ONCE(e->active, e->active + 1);
	raw_spin_unlock_irqrestore(&e->window_lock, flags);
	if (parallel)
		mutex_unlock(e->lock);
	flags = local_daif_save();
	/* Close the race between the timer firing and unmasking guest IRQs. */
	if (READ_ONCE(slice->expired)) {
		vector = -EAGAIN;
		goto detach;
	}
	/* An IPI may have been consumed before local_daif_save(). After
	 * that point the hardware IRQ will break the native window. */
	if (unlikely(smp_load_acquire(&runner->requests))) {
		vector = -EINTR;
		goto detach;
	}
	if (poll && slice->counter_read && !lower)
		sh_arm_counter(cpu, w->literals, &x);
	slice->counter_read = poll;
	for (;;) {
		dsb(ishst);
		if (parallel)
			begin = ktime_get_ns();
#ifdef SH_TIMING
		if (count)
			local_ns += begin - end;
		start = sh_cycles();
#endif
		vector = sh_el1_enter(&cpu->core, &x);
#ifdef SH_TIMING
		ticks += sh_cycles() - start;
		window += x.ticks;
#endif
		if (!parallel)
			break;
		end = ktime_get_ns();
		/* The roots are detached, IRQs are still masked on the host
		 * and the active reference prevents revocation of this view.
		 * A concurrent request after this check interrupts the next
		 * native entry. Never wait for a lock or touch user memory. */
		if (vector != SH_VECTOR_SYNC || count >= SH_LOCAL_LIMIT || lower ||
		    end >= slice->armed || READ_ONCE(run->immediate_exit) || signal_pending(current) ||
		    READ_ONCE(e->stale) || smp_load_acquire(&runner->requests) ||
		    READ_ONCE(cpu->irq_lines) != cpu->entry_irqs ||
		    !sh_local_exit(vm, w, &x, &local[count]))
			break;
		count++;
		slice->counter_read = false;
	}
detach:
	/* The assembly has detached both roots and completed the local TLBI.
	 * A mapping writer may be waiting with the VM mutex held. */
	raw_spin_lock(&e->window_lock);
	requests = runner->requests;
	runner->task = NULL;
	idle = e->active == 1;
	smp_store_release(&e->active, e->active - 1);
	raw_spin_unlock(&e->window_lock);
	local_daif_restore(flags);
	kernel_neon_end();
	if (idle && (parallel || READ_ONCE(e->stale)) && wq_has_sleeper(&e->idle))
		wake_up_all(&e->idle);
	if (parallel) {
#ifdef SH_TIMING
		bool contended;

		start = ktime_get_ns();
		contended = !mutex_trylock(e->lock);
		if (contended)
			mutex_lock(e->lock);
		start = ktime_get_ns() - start;
		cpu->stats.el1_relocks++;
		cpu->stats.el1_relock_ns += start;
		if (contended) {
			cpu->stats.el1_contended++;
			cpu->stats.el1_contended_ns += start;
		}
#else
		mutex_lock(e->lock);
#endif
	}
	if (unlikely(requests)) {
		cpu->stats.el1_irq_kicks += !!(requests & SH_REQ_IRQ);
		cpu->stats.el1_drain_kicks += !!(requests & SH_REQ_DRAIN);
	}
	if (vector == -EINTR)
		return SH_TRAP;
	if (vector == -EAGAIN) {
		if (slice->armed < slice->end) {
			/* Recheck the line through sh_prepare_entry. A peer may
			 * have rebased the counter after this window detached. */
			cpu->timer_changed = true;
			return SH_TRAP;
		}
		cpu->stats.el1_timeslices++;
		return -EAGAIN;
	}
	if (parallel) {
		sh_account_parallel(e, w, begin, end);
		if (cpu->reset_seq != reset_seq || cpu->stopped)
			return -EAGAIN;
	}
#ifdef SH_TIMING
	if (hz && ticks >= window && ticks <= hz) {
		cpu->stats.el1_window_ns += div_u64(window * NSEC_PER_SEC, hz);
		cpu->stats.el1_switch_ns += div_u64((ticks - window) * NSEC_PER_SEC, hz);
	}
	cpu->stats.el1_handler_ns += local_ns;
#endif
	/* Publish the batch under the VM mutex, including the normal
	 * per-op breakdown. A stats snapshot never sees a partial batch. */
	cpu->stats.el1_entries += count + 1;
	for (i = 0; i < count; ++i) {
		if (local[i]) {
			cpu->stats.el1_local_regs++;
			sh_account_system(&cpu->stats, local[i]);
		} else {
			cpu->stats.el1_local_loads++;
			cpu->stats.el1_data_faults++;
			cpu->stats.el1_code_reads++;
			cpu->stats.el1_mixed_reads++;
		}
	}
	cpu->core.regs.pstate = (pstate & ~(SH_NZCV | SH_DAIF)) | (x.state & SH_NZCV) |
		((x.fast >> (SH_DAIF_BITS - 6)) & SH_DAIF);
	if (x.fast & BIT_ULL(SH_IC_VALID)) {
		cpu->stats.el1_fast_ic += (u32)x.fast >> SH_OP_SHIFT;
	} else if (x.fast & BIT_ULL(SH_TLBI_VALID)) {
		cpu->stats.el1_fast_tlbi += x.fast >> SH_TLBI_SHIFT;
		cpu->stats.el1_fast_mrs += (u32)x.fast >> SH_OP_SHIFT;
	} else {
		/* The first MRS returns the delta field and clears CNT_VALID,
		 * leaving the completed counter reads intact. */
		cpu->stats.el1_fast_counter += x.fast >> SH_CNT_SHIFT;
		if (!(x.fast & BIT_ULL(SH_CNT_VALID)))
			cpu->stats.el1_fast_mrs += (u32)x.fast >> SH_OP_SHIFT;
	}
	cpu->stats.el1_fast_daif += (x.fast & GENMASK_ULL(SH_OP_SHIFT - 1, SH_DAIF_SHIFT)) >> SH_DAIF_SHIFT;
	x.fast &= GENMASK_ULL(SH_DAIF_SHIFT - 1, 0);
	cpu->stats.el1_indirect += x.fast;
	cpu->stats.el1_fast_indirect += x.fast;
	*sp = x.sp;
	if (vector == SH_VECTOR_FULL)
		return SH_TRAP; /* A fast counter reached its per-entry limit. */
	if (vector == SH_VECTOR_IRQ) {
		cpu->stats.el1_interrupts++;
		return SH_TRAP; /* Linux takes the still-pending IRQ on return. */
	}
	if (vector != SH_VECTOR_SYNC)
		return -EIO;
	/* A whole-view shootdown can win the mutex between detach and
	 * dispatch. Retry the unretired instruction through a fresh view. */
	if (!w->view)
		return SH_TRAP;
#ifdef SH_TIMING
	/* Elapsed time, including any scheduling or page-in during sh_sync. */
	start = ktime_get_ns();
#endif
	ret = sh_sync(vm, cpu, run, &x);
#ifdef SH_TIMING
	cpu->stats.el1_handler_ns += ktime_get_ns() - start;
#endif
	if (ret < 0) {
		u32 insn = 0;

		if (ret == -EOPNOTSUPP && sh_guest_va(cpu->core.regs.pc))
			sh_shadow_word(vm, cpu, &insn);
		pr_err_ratelimited("el1kvm: EL1 stop %d guest PC=%#llx ESR=%#llx FAR=%#llx insn=%08x\n",
				   ret, cpu->core.regs.pc, x.esr, x.far, insn);
		if (ret == -EOPNOTSUPP)
			return sh_execution_error(cpu, run, insn);
	}
	return ret;
}

int sh_execute(const struct sh_vm *vm, struct sh_cpu *cpu, struct kvm_run *run)
{
	struct sh_slice slice;
	struct sh_window *w;
	int ret;

	ret = sh_prepare_entry(vm, cpu, run);
	if (ret)
		return ret;
	if (!vm->el1 || read_sysreg(CurrentEL) != 4 || (read_sysreg(tcr_el1) & 63) != 25 ||
	    (read_sysreg(tcr_el1) & 0xc0bf0000ULL) != 0x80190000ULL)
		return -EOPNOTSUPP;
	/* The physical IRQ that breaks a tight loop must reach the CPU
	 * running this vCPU, including after a sleeping page fault. */
	sh_migrate_disable();
	if (!(read_sysreg(id_aa64mmfr1_el1) & ID_AA64MMFR1_EL1_PAN_MASK)) {
		sh_migrate_enable();
		return -EOPNOTSUPP;
	}
	/* The virtual DCZID_EL0 advertises a 64-byte block. Stay on this CPU
	 * for the slice and discard mappings if its block size differs. */
	w = vm->el1->windows[cpu->id];
	if (w->native_zva != ((read_sysreg(dczid_el0) & 31) == SH_DCZID)) {
		sh_el1_reset(vm->el1, cpu->id);
		w->native_zva = !w->native_zva;
	}
	w->entry_hint = 0;
	slice.expired = false;
	slice.counter_read = false;
	hrtimer_init_on_stack(&slice.timer, CLOCK_MONOTONIC, HRTIMER_MODE_ABS);
	slice.timer.function = sh_expire;
	slice.end = ktime_get_ns() + 2 * NSEC_PER_MSEC;
	slice.armed = 0;
	for (;;) {
		if (unlikely(!slice.armed || cpu->timer_changed)) {
			ret = sh_arm_slice(&slice, cpu);
			if (ret)
				break;
		}
		ret = sh_enter_once(vm, cpu, run, &slice);
		if (ret <= 0)
			break;
		ret = sh_prepare_entry(vm, cpu, run);
		if (ret)
			break;
	}
	hrtimer_cancel(&slice.timer);
	destroy_hrtimer_on_stack(&slice.timer);
	sh_migrate_enable();
	return ret;
}
