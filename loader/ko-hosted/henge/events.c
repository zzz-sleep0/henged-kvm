// SPDX-License-Identifier: GPL-2.0-only
/* hosted events.h and runtime.c, adapted to per-vCPU architectural timers
 * and GIC levels. No separate EOI state machine or guest hostcalls. */
#ifdef __KERNEL__
#include <linux/ktime.h>
#include <linux/timekeeping.h>
#endif
#include "../dbt-internal.h"

/* Offline fixtures count instructions deterministically. A live vCPU starts
 * at the configured count and advances at CNTFRQ on CLOCK_MONOTONIC. */
static __u64 counter_source(const struct dbt *d)
{
#ifdef __KERNEL__
	return d->started ? ktime_get_ns() / DBT_TICK_NS : 0;
#else
	return d->r->total_steps;
#endif
}

__u64 dbt_clock(const struct dbt *d)
{
	return d->ledger.counter_offset + counter_source(d);
}

void dbt_set_clock(struct dbt *d, __u64 value)
{
	d->ledger.counter_offset = value - counter_source(d);
}

/* hosted_events_update used signed, wrapping counter differences. Both
 * architectural deadline comparators share that convention here. */
static bool expired(const struct hv_timer *t, __u64 now)
{
	return (t->control & 1) && !((now - t->compare) >> 63);
}

/* TVAL is a signed 32-bit displacement from the counter, CVAL absolute. */
bool dbt_timer_register(struct dbt *d, unsigned int key, bool read, __u64 *v)
{
	struct hv_timer *t = &d->ledger.timer[(key >> 8) & 1];
	__u64 now = dbt_clock(d);
	switch (key) {
	case 0xd518e100:
		if (read)
			*v = d->ledger.cntkctl;
		else
			d->ledger.cntkctl = *v & 0x3ff;
		return true;
	case 0xd51be200:
	case 0xd51be300:
		if (read)
			*v = (__u32)(t->compare - now);
		else
			t->compare = now + (__s32)*v;
		return true;
	case 0xd51be220:
	case 0xd51be320:
		if (read)
			*v = t->control | (expired(t, now) ? 4 : 0);
		else
			t->control = *v & 3;
		return true;
	case 0xd51be240:
	case 0xd51be340:
		if (read)
			*v = t->compare;
		else
			t->compare = *v;
		return true;
	default:
		return false;
	}
}

unsigned int dbt_irq_pending(struct dbt *d)
{
	HvGic *g = &d->ledger.gic;
	const struct hv_timer *t = d->ledger.timer;
	bool phys = t[0].control == 1, virt = t[1].control == 1;
	__u64 level = g->level[0];

	/* A masked or disabled timer cannot assert its PPI. Still lower an
	 * old line and preserve any latched edge. Active timers share one
	 * fresh timestamp at every check, including WFI and DAIF unmask. */
	if (phys || virt) {
		__u64 now = dbt_clock(d);

		phys = phys && expired(t, now);
		virt = virt && expired(t + 1, now);
	}
	if (phys != !!(level & (1ULL << 30)))
		hv_gicv3_set_line(g, 30, phys);
	if (virt != !!(level & (1ULL << 27)))
		hv_gicv3_set_line(g, 27, virt);
	return hv_gicv3_pending(g);
}

/* A deadline can pass between the WFI interrupt check and the host wait. */
__u64 dbt_timer_delta(const struct dbt *d)
{
	__u64 now = dbt_clock(d), delta = ~0ULL;
	unsigned int i;

	for (i = 0; i < 2; i++) {
		const struct hv_timer *t = &d->ledger.timer[i];

		if (t->control != 1)
			continue;
		if (expired(t, now))
			return 0;
		if (t->compare - now < delta)
			delta = t->compare - now;
	}
	return delta;
}

/* DAIF may mask exception delivery without preventing a wakeup. Only
 * offline tests may fast-forward a guest past an idle interval. */
bool hv_wait_ready(struct dbt *d, bool wfe)
{
#ifndef __KERNEL__
	__u64 delta;
#endif
	/* Like hosted_wfe_ready, only WFE consumes the local event. Never
	 * sleep until a timer for WFE. KVM and hosted both yield instead. */
	if (wfe) {
		bool latched = d->ledger.event_latch;

		d->ledger.event_latch = false;
		return latched || dbt_irq_pending(d);
	}
	if (dbt_irq_pending(d))
		return true;
#ifndef __KERNEL__
	delta = dbt_timer_delta(d);
	if (delta && delta != ~0ULL) {
		d->ledger.counter_offset += delta;
		return dbt_irq_pending(d) != 0;
	}
#endif
	return false;
}

/* hosted_wait_ns, specialized for the virtual 100 MHz clock. Bound the
 * tick count before converting it to ns, including the no-timer sentinel. */
__u64 hv_wait_ns(__u64 ticks)
{
	const __u64 max_ns = 20000000ULL;

	return ticks >= max_ns / DBT_TICK_NS ? max_ns : ticks * DBT_TICK_NS;
}
