/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef HENGE_STATE_H
#define HENGE_STATE_H

#include "../dbt-internal.h"

/* Henge's live SP and banked SPs are all guest values. The physical SP,
 * SP_EL0, VBAR, DAIF and the current task never cross this interface. */
static inline bool hv_spx(const struct dbt *d)
{
	return !d->user && d->spsel;
}

static inline __u64 hv_pstate(const struct dbt *d)
{
	return ((__u64)d->r->nzcv << 28) | d->ledger.daif | d->ssbs |
	       (d->user ? 0 : (4 | d->spsel));
}

void hv_sp_switch(struct dbt *d, bool user, bool spx);
bool hv_pstate_set(struct dbt *d, __u64 pstate);
void hv_take_exception(struct dbt *d, unsigned int vector, __u64 ret);
unsigned int hv_eret(struct dbt *d);
bool hv_inject_interrupt(struct dbt *d);

#endif
