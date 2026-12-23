/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef HENGE_LEDGER_H
#define HENGE_LEDGER_H

#include "gicv3.h"

/* The single-vCPU VM owns one ledger. Guest code sees only individual
 * fields selected by the translator. The VM lock serializes host changes.
 * CTL stores ENABLE and IMASK only. ISTATUS is derived from the clock. */
struct hv_timer {
	__u64 compare, control;
};

struct hv_ledger {
	__u64 daif, event_latch;
	__u64 counter_offset, cntkctl;
	struct hv_timer timer[2]; /* CNTP, CNTV */
	HvGic gic;
};

#endif
