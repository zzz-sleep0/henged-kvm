/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef HENGE_DISPATCH_H
#define HENGE_DISPATCH_H

struct dbt;
struct dbt_block;
struct dbt_block *hv_dispatch(struct dbt *d, struct dbt_block *from);
void hv_prepare(struct dbt *d, unsigned int size);
#endif
