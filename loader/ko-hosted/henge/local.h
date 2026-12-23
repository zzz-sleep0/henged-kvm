/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef HENGE_LOCAL_H
#define HENGE_LOCAL_H

#include "state.h"

static inline bool hv_fp_enabled(const struct dbt *d)
{
	unsigned int fpen = (d->cpacr >> 20) & 3;

	return (fpen & 1) && (!d->user || fpen == 3);
}

static inline bool hv_permitted(const struct dbt *d, unsigned int access)
{
	if ((access & HV_CHECK_SPX) && !hv_spx(d))
		return false;
	if ((access & HV_CHECK_FPEN) && !hv_fp_enabled(d))
		return false;
	return !d->user || (!(access & HV_PRIVILEGED) &&
	       (!(access & HV_CHECK_VTIMER) || (d->ledger.cntkctl & (1U << 8))) &&
	       (!(access & HV_CHECK_PTIMER) || (d->ledger.cntkctl & (1U << 9))) &&
	       (!(access & HV_CHECK_UMA) || (d->r->sctlr & (1U << 9))));
}

static inline __u64 *hv_field(struct dbt *d, const struct hv_patch *p)
{
	unsigned char *base = (p->offset & HV_RESULT_BASE) ? (unsigned char *)d->r : (unsigned char *)d;

	return (__u64 *)(base + (p->offset & ~HV_RESULT_BASE));
}

/* Static-text backend for machines without a code publication API. The
 * field and direction were resolved once in hv_translate_sysreg(). Only
 * the elements of the vCPU owned by the current runner are addressable. */
static inline unsigned int hv_apply_local(struct dbt *d, const struct dbt_op *op)
{
	struct hkvm_dbt_result *r = d->r;
	const struct hv_patch *p = &op->patch;
	unsigned int rt = op->rd;
	__u64 v = rt == 31 ? 0 : r->x[rt];
	__u64 *field = hv_field(d, p);

	if (!hv_permitted(d, p->access)) {
		return (op->word & 0xfffff0df) == 0xd50340df ? HKVM_DBT_STATE : HKVM_DBT_SYSREG;
	}
	switch (p->effect) {
	case HV_LOCAL_EVENT: *field = p->value; return 0;
	case HV_LOCAL_SP_IMM: hv_sp_switch(d, false, p->value); return 0;
	case HV_LOCAL_SP_WRITE: hv_sp_switch(d, false, v & 1); return 0;
	case HV_LOCAL_READ: v = *field; break;
	case HV_LOCAL_CONST: v = p->value; break;
	case HV_LOCAL_NZCV_READ: v = (__u64)r->nzcv << 28; break;
	case HV_LOCAL_NZCV_WRITE: r->nzcv = (v >> 28) & 15; return 0;
	case HV_LOCAL_WRITE: *field = v; return 0;
	case HV_LOCAL_VBAR_WRITE: *field = v & ~2047ULL; return 0;
	case HV_LOCAL_DAIF_SET: *field |= p->value; return 0;
	case HV_LOCAL_DAIF_CLEAR: *field &= ~(__u64)p->value; return 0;
	case HV_LOCAL_MASK_WRITE: *field = v & p->value; return 0;
	default: return HKVM_DBT_UNSUPPORTED;
	}
	if (rt != 31)
		r->x[rt] = v;
	return 0;
}
#endif
