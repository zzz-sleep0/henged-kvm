// SPDX-License-Identifier: GPL-2.0
/* Software architected timers. Guest counter values never affect host time. */
#ifdef __KERNEL__
#include <linux/kernel.h>
#include <linux/ktime.h>
#include <linux/timekeeping.h>
#else
#include "tests/uaccess.h"
#endif
#include "uapi.h"

#define SH_ENABLE 1U
#define SH_IMASK 2U
#define SH_ISTATUS 4U
#define SH_CNTFRQ_EL0 ARM64_SYS_REG(3, 3, 14, 0, 0)
#define SH_CNTP_TVAL ARM64_SYS_REG(3, 3, 14, 2, 0)
#define SH_CNTV_TVAL ARM64_SYS_REG(3, 3, 14, 3, 0)

static __u64 sh_ns_ticks(__u64 ns)
{
	/* Split before multiplying, including on hosts with long uptimes. */
	return (ns / 1000000000) * SH_CNTFRQ + (ns % 1000000000) * SH_CNTFRQ / 1000000000;
}

static __u64 sh_now_ns(void)
{
#ifdef __KERNEL__
	return ktime_get_ns();
#else
	return sh_test_time_ns();
#endif
}

static __u64 sh_ticks(void)
{
	return sh_ns_ticks(sh_now_ns());
}

void sh_timer_init(struct sh_cpu *cpu)
{
	/* Start virtual time at zero. Physical time follows the reference clock. */
	if (!cpu->clock->started) {
		cpu->clock->virt = sh_ticks();
		cpu->clock->started = true;
	}
}

static bool sh_output(const struct sh_timer *timer, __u64 count)
{
	return timer->ctl == SH_ENABLE && count >= timer->cval;
}

static __u64 sh_levels_at(const struct sh_cpu *cpu, __u64 ticks)
{
	__u64 levels = 0;

	if (sh_output(&cpu->vtimer, ticks - cpu->clock->virt))
		levels |= KVM_ARM_DEV_EL1_VTIMER;
	if (sh_output(&cpu->ptimer, ticks - cpu->clock->phys))
		levels |= KVM_ARM_DEV_EL1_PTIMER;
	return levels;
}

__u64 sh_timer_levels(const struct sh_cpu *cpu)
{
	if (cpu->vtimer.ctl != SH_ENABLE && cpu->ptimer.ctl != SH_ENABLE)
		return 0;
	return sh_levels_at(cpu, sh_ticks());
}

/* Bound interpolation by the nearest unmasked deadline in either clock
 * domain. Leave a margin for sampling skew and clock discipline. */
__u64 sh_counter_limit(const struct sh_cpu *cpu, __u64 *base)
{
	const struct sh_timer *timers[] = { &cpu->vtimer, &cpu->ptimer };
	__u64 now = sh_ticks(), limit = SH_COUNTER_WINDOW;
	unsigned int i;

	*base = now - cpu->clock->virt;
	for (i = 0; i < ARRAY_SIZE(timers); i++) {
		const struct sh_timer *timer = timers[i];
		__u64 count = now - (i ? cpu->clock->phys : cpu->clock->virt);

		if (timer->ctl != SH_ENABLE)
			continue;
		if (count >= timer->cval || timer->cval - count <= SH_COUNTER_GUARD)
			return 0;
		if (timer->cval - count - SH_COUNTER_GUARD < limit)
			limit = timer->cval - count - SH_COUNTER_GUARD;
	}
	return limit;
}

/* The caller bounds the horizon by 10 ms. Subtract before converting
 * ticks to avoid overflow with large offsets or a far-future CVAL. */
static __u64 sh_next_delta(const struct sh_cpu *cpu, __u64 now)
{
	const struct sh_timer *timers[] = { &cpu->vtimer, &cpu->ptimer };
	__u64 delta = ~0ULL;
	unsigned int i;

	for (i = 0; i < ARRAY_SIZE(timers); i++) {
		const struct sh_timer *timer = timers[i];
		__u64 count = now - (i ? cpu->clock->phys : cpu->clock->virt);

		if (timer->ctl == SH_ENABLE && timer->cval > count && timer->cval - count < delta)
			delta = timer->cval - count;
	}
	return delta;
}

/* Absolute CLOCK_MONOTONIC cutoff, rounded up to the first ns of the
 * target tick. A line change since sh_prepare_entry needs an immediate
 * report. An already reported high line must not starve the other timer. */
__u64 sh_timer_deadline_ns(const struct sh_cpu *cpu, __u64 ns, __u64 end)
{
	__u64 now = sh_ns_ticks(ns), tick, cutoff;

	if (sh_levels_at(cpu, now) != cpu->reported_irqs)
		return 0;
	tick = sh_next_delta(cpu, now);
	if (tick > SH_CNTFRQ / 100) /* end is no more than 10 ms away */
		return end;
	tick += now % SH_CNTFRQ;
	cutoff = ns - ns % 1000000000 + (tick * 1000000000 + SH_CNTFRQ - 1) / SH_CNTFRQ;
	return cutoff < end ? cutoff : end;
}

/* Before retrying a stopped or WFI vCPU, give the caller a bounded time to
 * wait outside the VM lock. Never sleep through a new device-level change.
 */
__u64 sh_idle_deadline_ns(const struct sh_cpu *cpu, const struct kvm_run *run)
{
	__u64 now;

	if (!cpu->initialized || cpu->pending.size || READ_ONCE(run->immediate_exit) ||
	    (!cpu->stopped && (!cpu->waiting || READ_ONCE(cpu->irq_lines) || cpu->serror_pending)))
		return 0;
	now = sh_now_ns();
	return sh_timer_deadline_ns(cpu, now, now + 10000000);
}

/* The guest sees architectural encodings. ONE_REG uses the original KVM
 * encodings, where CNTVCT_EL0 and CNTV_CVAL_EL0 accidentally trade places.
 */
int sh_timer_reg(struct sh_cpu *cpu, __u64 id, bool write, __u64 *value, bool guest)
{
	struct sh_timer *timer;
	__u64 ticks, count, *offset;
	bool virt, counter;

	if (guest) {
		if (id == ARM64_SYS_REG(3, 3, 14, 0, 2))
			id = KVM_REG_ARM_TIMER_CNT;
		else if (id == ARM64_SYS_REG(3, 3, 14, 3, 2))
			id = KVM_REG_ARM_TIMER_CVAL;
	}
	virt = id == KVM_REG_ARM_TIMER_CNT || id == KVM_REG_ARM_TIMER_CVAL ||
		id == KVM_REG_ARM_TIMER_CTL || id == SH_CNTV_TVAL;
	counter = id == KVM_REG_ARM_TIMER_CNT || id == KVM_REG_ARM_PTIMER_CNT;
	/* Reject an unrecognized encoding before applying the EL0 timer
	 * gates. Only the guest decoder distinguishes absence from denial. */
	if (!virt && !counter && id != SH_CNTFRQ_EL0 && id != KVM_REG_ARM_PTIMER_CTL &&
	    id != KVM_REG_ARM_PTIMER_CVAL && id != SH_CNTP_TVAL)
		return guest ? -ENOENT : -EOPNOTSUPP;
	if (guest && (cpu->core.regs.pstate & PSR_MODE_MASK) == PSR_MODE_EL0t) {
		/* CNTKCTL_EL1 controls EL0 access to counters and timers separately. */
		unsigned int mask = counter ? (virt ? 2 : 1) : (virt ? 1U << 8 : 1U << 9);

		if (!(cpu->sys.cntkctl & (id == SH_CNTFRQ_EL0 ? 3 : mask)))
			return -EOPNOTSUPP;
	}
	timer = virt ? &cpu->vtimer : &cpu->ptimer;
	ticks = sh_ticks();
	offset = virt ? &cpu->clock->virt : &cpu->clock->phys;
	count = ticks - *offset;
	switch (id) {
	case SH_CNTFRQ_EL0:
		if (write)
			return -EOPNOTSUPP;
		*value = SH_CNTFRQ;
		break;
	case KVM_REG_ARM_TIMER_CNT:
	case KVM_REG_ARM_PTIMER_CNT:
		if (write && guest)
			return -EOPNOTSUPP;
		if (write)
			*offset = ticks - *value;
		else
			*value = count;
		break;
	case KVM_REG_ARM_TIMER_CTL:
	case KVM_REG_ARM_PTIMER_CTL:
		if (write)
			timer->ctl = *value & (SH_ENABLE | SH_IMASK);
		else
			*value = timer->ctl | (count >= timer->cval ? SH_ISTATUS : 0);
		break;
	case KVM_REG_ARM_TIMER_CVAL:
	case KVM_REG_ARM_PTIMER_CVAL:
		if (write)
			timer->cval = *value;
		else
			*value = timer->cval;
		break;
	case SH_CNTV_TVAL:
	case SH_CNTP_TVAL:
		if (write)
			timer->cval = count + (__s32)*value;
		else
			*value = (__u32)(timer->cval - count);
		break;
	default:
		return -EOPNOTSUPP;
	}
	if (write)
		cpu->timer_changed = true;
	return 0;
}
