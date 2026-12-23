/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef HOSTED_DBT_H
#define HOSTED_DBT_H

#include "dbt-types.h"

#ifndef __KERNEL__
/* The offline test owns the entire private copy until the run returns. Scratch
 * memory is per request, never on the kernel stack and never executable.
 */
/* Only call after validation, or with a bounded RAM size. */
static inline unsigned int hosted_dbt_buffer_size(const struct hkvm_dbt_input *in)
{
	return in->ram_size + ((in->flags & HKVM_DBT_F_FIRMWARE) ? HKVM_DBT_FLASH : 0);
}

unsigned int hosted_dbt_scratch_size(void);
int hosted_dbt_validate(const struct hkvm_dbt_input *in);
int hosted_dbt_run(const struct hkvm_dbt_input *in, struct hkvm_dbt_result *out,
		   unsigned char *ram, unsigned int ram_size, void *scratch);

int hosted_dbt_prepare(const struct hkvm_dbt_input *in, struct hkvm_dbt_result *out,
		       unsigned char *ram, unsigned int ram_size, void *scratch);
/* The offline caller owns this immutable copy until the VM is destroyed. */
int hosted_dbt_attach_disk(void *scratch, const unsigned char *data, unsigned int size);
int hosted_dbt_receive(void *scratch, const struct hkvm_dbt_rx *input);
#endif

int hosted_dbt_resume(void *scratch, unsigned int budget, __u64 stop_pc);
#endif
