// SPDX-License-Identifier: GPL-2.0-only
#include <assert.h>
#include <linux/types.h>
#include <stdbool.h>
#include <stdio.h>

#include "../loader/ko-hosted/events.h"

int main(void)
{
	struct hosted_events ev = { .hz = 19200000 };
	hosted_u64 now = ~0ULL - 10;

	assert(hosted_timer_arm(&ev, now, 1000) == HOSTED_OK);
	assert(ev.armed && ev.deadline == 9);
	assert(hosted_timer_arm(&ev, now, HOSTED_TIMER_MAX_NS + 1) == HOSTED_ERANGE);
	assert(ev.deadline == 9 && ev.armed);
	hosted_events_update(&ev, 8);
	assert(hosted_events_claim(&ev, 1) == 0);
	hosted_events_update(&ev, 9);
	assert(!ev.armed && ev.pending && !ev.active);
	assert(hosted_events_claim(&ev, 2) == HOSTED_EINVAL);
	assert(!hosted_events_claim(&ev, 0));
	ev.irq_masked = true;
	assert(!hosted_events_enabled(&ev));
	assert(!hosted_events_claim(&ev, 1));
	assert(ev.pending && !hosted_wait_ns(&ev, 10, 0, false, 0));
	ev.irq_masked = false;
	assert(hosted_events_enabled(&ev));
	assert(hosted_events_claim(&ev, 1) == HOSTED_EVENT_TIMER);
	assert(!hosted_events_claim(&ev, 1));
	assert(!hosted_events_enabled(&ev));
	assert(hosted_events_eoi(&ev, HOSTED_EVENT_CONSOLE_RX) == HOSTED_EINVAL);
	assert(ev.active);
	assert(hosted_events_eoi(&ev, 2) == HOSTED_EINVAL);

	/* The handler reprograms the clock before acknowledging the first IRQ. */
	assert(!hosted_timer_arm(&ev, 10, 1));
	hosted_events_update(&ev, 11);
	assert(ev.pending && ev.active && !hosted_events_claim(&ev, 1));
	assert(!hosted_events_eoi(&ev, HOSTED_EVENT_TIMER));
	assert(hosted_events_eoi(&ev, HOSTED_EVENT_TIMER) == HOSTED_EINVAL);
	assert(hosted_events_claim(&ev, 1) == HOSTED_EVENT_TIMER);
	assert(!hosted_timer_arm(&ev, 20, 0) && ev.active);
	assert(!hosted_events_eoi(&ev, HOSTED_EVENT_TIMER));
	assert(!hosted_timer_arm(&ev, 30, 1));
	hosted_events_update(&ev, 31);
	assert(!hosted_timer_arm(&ev, 31, 0) && !ev.pending);

	ev.event_latch = true;
	assert(hosted_wfe_ready(&ev, 40, false, 0));
	assert(!hosted_wfe_ready(&ev, 40, false, 0));
	assert(hosted_wfe_ready(&ev, 40, true, 39));
	assert(!hosted_wfe_ready(&ev, 40, true, 41));
	assert(!hosted_wait_ns(&ev, 40, 0, true, 40));
	assert(hosted_wait_ns(&ev, 40, 0, true, 41) == 53);
	assert(hosted_wait_ns(&ev, 40, 0, true, 1ULL << 62) == HOSTED_WAIT_MAX_NS);
	assert(hosted_wait_ns(&ev, 40, 5, true, 41) == 5);
	assert(!hosted_timer_arm(&ev, 40, 1000000));
	assert(hosted_wait_ns(&ev, 40, 0, true, 38440) == 1000000);
	assert(hosted_wait_ns(&ev, 40, 0, true, 9640) == 500000);
	/* A sub-ms wake before the timer deadline must not inject an IRQ. */
	assert(hosted_wait_ns(&ev, 40, 125000, false, 0) == 125000);
	hosted_events_update(&ev, 2440);
	assert(ev.armed && !hosted_events_claim(&ev, 1));
	assert(hosted_wait_ns(&ev, 2440, 0, false, 0) == 875000);
	assert(!hosted_wait_ns(&ev, 19240, 0, false, 0));
	hosted_events_update(&ev, 19240);
	assert(hosted_events_claim(&ev, 1) == HOSTED_EVENT_TIMER);
	assert(!hosted_events_eoi(&ev, HOSTED_EVENT_TIMER));
	ev.hz = 0xffffffffULL;
	assert(!hosted_timer_arm(&ev, 40, HOSTED_TIMER_MAX_NS));
	assert(hosted_wait_ns(&ev, 40, 0, false, 0) == HOSTED_WAIT_MAX_NS);
	ev.hz++;
	assert(hosted_timer_arm(&ev, 40, 1) == HOSTED_ERANGE);
	puts("PASS vCPU timer, IRQ gating, active/pending, EOI, SEV and WFxT");
	return 0;
}
