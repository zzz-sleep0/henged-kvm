/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef HOSTED_EVENTS_H
#define HOSTED_EVENTS_H

#include "../../abi/hosted-abi.h"

/* Single writer on the pinned vCPU. No host timer or interrupt-controller
 * registers are involved. A new deadline can expire during the previous IRQ.
 */
struct hosted_events {
	hosted_u64 hz, deadline;
	bool armed, pending, active;
	bool irq_masked, event_latch;
};

#define HOSTED_WAIT_MAX_NS 20000000ULL

static inline long hosted_timer_arm(struct hosted_events *ev, hosted_u64 now,
				    hosted_u64 ns)
{
	if (!ev->hz || ev->hz > 0xffffffffULL || ns > HOSTED_TIMER_MAX_NS)
		return HOSTED_ERANGE;
	ev->armed = ns != 0;
	ev->pending = false;
	ev->deadline = ns ? now + (ns * ev->hz + 999999999ULL) / 1000000000ULL : 0;
	return HOSTED_OK;
}

static inline void hosted_events_update(struct hosted_events *ev, hosted_u64 now)
{
	if (ev->armed && (hosted_s64)(now - ev->deadline) >= 0) {
		ev->armed = false;
		ev->pending = true;
	}
}

/* Timer and console notifications share the logical interrupt gate. */
static inline bool hosted_events_enabled(const struct hosted_events *ev)
{
	return !ev->irq_masked && !ev->active;
}

static inline long hosted_events_claim(struct hosted_events *ev, hosted_u64 enabled)
{
	if (enabled > 1)
		return HOSTED_EINVAL;
	if (!enabled || !hosted_events_enabled(ev) || !ev->pending)
		return HOSTED_OK;
	ev->pending = false;
	ev->active = true;
	return HOSTED_EVENT_TIMER;
}

static inline long hosted_events_eoi(struct hosted_events *ev, hosted_u64 event)
{
	if (event != HOSTED_EVENT_TIMER || !ev->active)
		return HOSTED_EINVAL;
	ev->active = false;
	return HOSTED_OK;
}

static inline bool hosted_wfe_ready(struct hosted_events *ev, hosted_u64 now,
				    bool timed, hosted_u64 deadline)
{
	bool latched = ev->event_latch;

	ev->event_latch = false;
	return latched || ev->pending || (timed && (hosted_s64)(now - deadline) >= 0);
}

/* Clamp in ticks before multiplying a possibly distant WFIT deadline. */
static inline hosted_u64 hosted_wait_ns(const struct hosted_events *ev,
				       hosted_u64 now, hosted_u64 limit,
				       bool timed, hosted_u64 deadline)
{
	hosted_s64 ticks;
	hosted_u64 cap;

	if (ev->pending || !ev->hz)
		return 0;
	if (!limit || limit > HOSTED_WAIT_MAX_NS)
		limit = HOSTED_WAIT_MAX_NS;
	if (!timed && !ev->armed)
		return limit;
	ticks = (hosted_s64)((timed ? deadline : ev->deadline) - now);
	if (ev->armed && (hosted_s64)(ev->deadline - now) < ticks)
		ticks = (hosted_s64)(ev->deadline - now);
	if (ticks <= 0)
		return 0;
	cap = (limit * ev->hz + 999999999ULL) / 1000000000ULL;
	if ((hosted_u64)ticks >= cap)
		return limit;
	return ((hosted_u64)ticks * 1000000000ULL + ev->hz - 1) / ev->hz;
}

#endif
