// SPDX-License-Identifier: GPL-2.0-only
/* Adapted from Henge core/exception.c. The two virtual contexts replace
 * the hardware register swap in hosted switch.S and the vector stubs.
 * KVM_ONE_REG and ERET deliberately share the same bank selection. */
#include "state.h"

void hv_sp_switch(struct dbt *d, bool user, bool spx)
{
	struct hkvm_dbt_result *r = d->r;

	if (hv_spx(d))
		d->sp_el1 = r->sp;
	else
		d->sp_el0 = r->sp;
	d->user = user;
	d->spsel = !user && spx;
	r->current_el = !user;
	r->sp = d->spsel ? d->sp_el1 : d->sp_el0;
}

bool hv_pstate_set(struct dbt *d, __u64 pstate)
{
	unsigned int mode = pstate & 31;

	/* EL0t, EL1t, EL1h. Reject an unsupported return before any changes. */
	if ((pstate & ~0xf00013dfULL) || (mode != 0 && mode != 4 && mode != 5))
		return false;
	hv_sp_switch(d, !mode, mode & 1);
	d->r->nzcv = pstate >> 28;
	d->ledger.daif = pstate & 0x3c0;
	d->ssbs = pstate & 0x1000;
	return true;
}

void hv_take_exception(struct dbt *d, unsigned int vector, __u64 ret)
{
	/* Same EL with SP0, same EL with SPx, or lower EL in AArch64. */
	unsigned int offset = d->user ? 0x400 : (hv_spx(d) ? 0x200 : 0);

	d->elr = ret;
	d->spsr = hv_pstate(d);
	hv_sp_switch(d, false, true);
	d->ssbs = (d->r->sctlr & (1ULL << 44)) ? 0x1000 : 0;
	d->ledger.daif = 0x3c0;
	d->exclusive_bytes = 0;
	d->r->pc = (d->vbar & ~2047ULL) + offset + vector;
}

unsigned int hv_eret(struct dbt *d)
{
	bool user = !(d->spsr & 31);

	if (d->user || (user && (!(d->flags & HKVM_DBT_F_EXCEPTIONS) ||
				 !(d->r->sctlr & 1))) || !hv_pstate_set(d, d->spsr)) {
		d->r->info = d->spsr;
		return HKVM_DBT_STATE;
	}
	if (user)
		d->r->el0_entries++;
	d->exclusive_bytes = 0;
	d->r->pc = d->elr;
	return 0;
}

bool hv_inject_interrupt(struct dbt *d)
{
	unsigned int line;

	if ((d->ledger.daif & 0xc0) == 0xc0)
		return false;
	line = dbt_irq_pending(d);
	if (!line || (d->ledger.daif & (line == 1 ? 0x80 : 0x40)))
		return false;
	hv_take_exception(d, line == 1 ? 0x80 : 0x100, d->r->pc);
	d->r->irqs++;
	return true;
}
