/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef HENGE_A64_H
#define HENGE_A64_H

#include "blocks.h"

/* The per-vCPU region holds relocatable A64 as data. Offsets count words,
 * never bytes or host pointers. A publisher must provide separate RX storage. */
#define HV_A64_WORDS 256U
#define HV_BLOCK_WORDS 512U
#define HV_REGION_WORDS 32768U
struct hv_region {
	__u64 generation;
	__u32 used;
	__u32 staging[HV_BLOCK_WORDS];
	__u32 words[HV_REGION_WORDS];
};

struct hv_span {
	struct hv_run run;
	__u16 offset, words;
};

unsigned int hv_emit_a64(const struct dbt_block *b, unsigned int first,
			 __u32 *out, unsigned int capacity);
unsigned int hv_translate_emit(struct dbt *d, struct dbt_block *b);
void hv_translate_place(struct dbt *d, struct dbt_block *b, unsigned int words);
const __u32 *hv_code_at(const struct dbt *d, const struct dbt_block *b, unsigned int first);
#endif
