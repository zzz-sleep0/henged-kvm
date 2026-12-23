// SPDX-License-Identifier: GPL-2.0-only
/* Port of Henge's emit/place split and generation-tagged region. A single
 * vCPU owns its staging area. Failure leaves the entire block unpublished.
 * The GKI build has no executable mapping of the region. */
#ifdef __KERNEL__
#include <linux/string.h>
#else
#include <string.h>
#endif
#include "../dbt-internal.h"

_Static_assert(HV_BLOCK_WORDS <= HV_REGION_WORDS && HV_REGION_WORDS <= 65536U,
	       "code offsets must fit in u16");

unsigned int hv_translate_emit(struct dbt *d, struct dbt_block *b)
{
	struct hv_region *r = &d->region;
	unsigned int i, n = 0, runs = 0;

	b->generation = 0;
	for (i = 0; i < b->count; i++) {
		struct hv_span *s = &b->native[i];
		unsigned int remaining, used;

		if (!s->run.count)
			continue;
		remaining = HV_BLOCK_WORDS - n;
		used = hv_emit_a64(b, i, r->staging + n,
				   remaining < HV_A64_WORDS ? remaining : HV_A64_WORDS);
		if (!used) {
			d->r->emit_errors++;
			return 0;
		}
		s->offset = n;
		s->words = used;
		n += used;
		runs++;
	}
	d->r->emitted_runs += runs;
	d->r->emitted_words += n;
	return n;
}

/* A region is recycled only between runs and while the VM is locked.
 * On generation wrap, retire every outstanding handle before reusing 1. */
void hv_translate_place(struct dbt *d, struct dbt_block *b, unsigned int words)
{
	struct hv_region *r = &d->region;
	unsigned int i;

	b->generation = 0;
	if (!words || words > HV_BLOCK_WORDS)
		return;
	if (!r->generation || r->used > HV_REGION_WORDS - words) {
		if (r->generation)
			d->r->code_flushes++;
		if (!++r->generation) {
			for (i = 0; i < DBT_SLOTS; i++)
				d->blocks[i].generation = 0;
			r->generation = 1;
		}
		r->used = 0;
	}
	memcpy(r->words + r->used, r->staging, words * sizeof(__u32));
	b->code_offset = r->used;
	b->code_words = words;
	r->used += words;
	b->generation = r->generation;
}

/* Only the dispatcher can authorize entry. This function resolves a data
 * span, and never converts a word or a guest address to a function pointer. */
const __u32 *hv_code_at(const struct dbt *d, const struct dbt_block *b, unsigned int first)
{
	const struct hv_region *r = &d->region;
	const struct hv_span *s;

	if (!b->generation || b->generation != r->generation || first >= b->count ||
	    (d->bus && b->version != d->bus->ram_epoch) ||
	    b->count > DBT_OPS || r->used > HV_REGION_WORDS || b->code_offset >= r->used ||
	    b->code_words > r->used - b->code_offset)
		return NULL;
	s = &b->native[first];
	if (!s->run.count || s->run.count > b->count - first || !s->words ||
	    s->words > HV_A64_WORDS || s->offset >= b->code_words ||
	    s->words > b->code_words - s->offset)
		return NULL;
	return r->words + b->code_offset + s->offset;
}
