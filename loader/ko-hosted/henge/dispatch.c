// SPDX-License-Identifier: GPL-2.0-only
/* Henge lookup and the two direct exits. One runner owns the cache under
 * the VM lock. Slots hold guest identities, never executable addresses. */
#ifdef __KERNEL__
#include <linux/stddef.h>
#else
#include <stddef.h>
#endif
#include "../dbt-internal.h"
#include "dispatch.h"

/* An analogue of Henge's HvRam.epoch. Treat a slot mutation as a new
 * RAM view, even if the same IPA and bytes are reinstalled. The VM lock
 * also excludes concurrent dispatch. A slot can exist before VCPU_INIT. */
void hv_slots_changed(struct dbt *d, struct dbt_bus *bus)
{
	unsigned int i;

	if (!++bus->ram_epoch) {
		for (i = 0; i < DBT_SLOTS; i++) {
			d->blocks[i].count = 0;
			d->blocks[i].generation = 0;
		}
		bus->ram_epoch = 1;
	}
	d->exclusive_bytes = 0;
	dbt_tlb_flush(d);
}

/* ADR, literal loads and branches depend on the guest VA. Aliases must
 * match both the VA and the translated PA, even for a direct block link.
 * The decode profile is fixed. Stores, address changes and possible unmasking end a block.
 */
static bool matches(struct dbt *d, struct dbt_block *b, const unsigned char *p)
{
	unsigned int i;

	if (!b->count || b->pc != d->r->pc || b->offset != backing_offset(d, p))
		return false;
	if (!d->bus)
		return b->version == d->version[b->offset >> DBT_SHIFT];
	if (b->version != d->bus->ram_epoch) {
		d->r->invalidations++;
		b->count = 0;
		b->generation = 0;
		return false;
	}
	/* DMA and QEMU can change shared bytes between any two blocks.
	 * Revalidate the snapshot even on patched edges. Never execute RAM. */
	for (i = 0; i < b->count; i++)
		if (read_le(p + b->source[i], 4) != b->ops[i].word) {
			d->r->invalidations++;
			b->count = 0;
			b->generation = 0;
			return false;
		}
	return true;
}

/* Henge machine.h hv_block_hash. The EL1 encoder has a single profile
 * with runtime checks for EL, FPEN, UMA and SPSel. No block may specialize
 * on their values without adding them to the key and the hit predicate. */
static unsigned int hv_block_hash(__u64 va, __u64 pa)
{
	__u64 h = (va >> 2) ^ (pa >> 2) * 0x9e3779b97f4a7c15ULL;

	_Static_assert(DBT_WAYS * DBT_SETS == DBT_SLOTS && !(DBT_SETS & (DBT_SETS - 1)),
		       "block table must have power-of-two sets");
	return (h ^ (h >> 29)) & (DBT_SETS - 1);
}

/* Four bounded ways replace the upstream unbounded bucket traversal.
 * Never put a pointer to guest memory or an RX page in an exit slot. */
static struct dbt_block *lookup(struct dbt *d, const unsigned char *p)
{
	struct hkvm_dbt_result *r = d->r;
	struct dbt_block *b;
	__u64 offset = backing_offset(d, p), page = offset >> DBT_SHIFT;
	unsigned int j = ((r->pc >> 2) ^ (r->pc >> 18)) & (DBT_SETS - 1);
	unsigned int set, way, slot = d->jc[j];
	struct dbt_block *empty = NULL;

	if (slot && matches(d, &d->blocks[slot - 1], p)) {
		r->hits++;
		return &d->blocks[slot - 1];
	}
	set = hv_block_hash(r->pc, offset);
	for (way = 0; way < DBT_WAYS; way++) {
		b = &d->blocks[set * DBT_WAYS + way];
		if (matches(d, b, p)) {
			d->jc[j] = 1 + (b - d->blocks);
			r->hits++;
			return b;
		}
		if (!b->count && !empty)
			empty = b;
	}
	if (empty) {
		b = empty;
	} else {
		b = &d->blocks[set * DBT_WAYS + d->victim[set]];
		d->victim[set] = (d->victim[set] + 1) % DBT_WAYS;
	}
	d->jc[j] = 1 + (b - d->blocks);
	if (!d->bus && !d->version[page])
		d->version[page] = 1;
	b->target[0] = b->target[1] = 0;
	b->pc = r->pc;
	b->offset = offset;
	b->version = d->bus ? d->bus->ram_epoch : d->version[page];
	b->prepared = d->preparing;
	hv_translate_block(d, b, p, (DBT_PAGE - (offset & (DBT_PAGE - 1))) / 4);
	r->translations++;
	r->decoded_ops += b->count;
	return b;
}

/* Resolve permissions on every edge, including a hit on a patched link.
 * Nothing cached can bypass a TTBR change, page-table write or PXN change.
 */
struct dbt_block *hv_dispatch(struct dbt *d, struct dbt_block *from)
{
	struct hkvm_dbt_result *r = d->r;
	struct dbt_block *to;
	const unsigned char *p;
	unsigned int edge, slot;
	__u64 old_pc, old_offset;

	if (r->pc & 3) {
		r->fault = HKVM_DBT_FAULT_ALIGNMENT;
		return NULL;
	}
	p = dbt_map(d, r->pc, 4, DBT_FETCH);
	if (!p)
		return NULL;
	if (!from || (!d->bus && from->version != d->version[from->offset >> DBT_SHIFT]))
		return lookup(d, p);
	edge = r->pc != hv_op_pc(from, from->count - 1) + 4;
	slot = from->target[edge];
	if (slot && matches(d, &d->blocks[slot - 1], p)) {
		r->linked_hits++;
		return &d->blocks[slot - 1];
	}
	old_pc = from->pc;
	old_offset = from->offset;
	to = lookup(d, p);
	/* A slot collision can replace the block we just left. The only
	 * useful self-link is a hit on the original (same PC and PA) block. */
	if (from->pc == old_pc && from->offset == old_offset) {
		from->target[edge] = 1 + (to - d->blocks);
		r->patches++;
	}
	return to;
}

/* Entry reachability is a cache warm-up, never a trust decision. Walk
 * bounded, duplicate-free direct edges without executing guest code. Any
 * indirect target, changed mapping or overwritten code is checked on entry. */
static void enqueue(struct dbt *d, __u64 pc, unsigned int size)
{
	__u64 offset = d->bus ? pc : pc - (d->ram_offset ? 0 : HKVM_DBT_BASE);
	unsigned int i;

	if ((!d->bus && (size < 4 || offset > size - 4)) || (offset & 3) || d->queued >= DBT_QUEUE)
		return;
	for (i = 0; i < d->queued; i++)
		if (d->queue[i] == offset)
			return;
	d->queue[d->queued++] = offset;
}

void hv_prepare(struct dbt *d, unsigned int size)
{
	struct hkvm_dbt_result *r = d->r;
	__u64 entry = r->pc;
	unsigned int i;

	d->queued = 0;
	d->preparing = true;
	enqueue(d, entry, size);
	for (i = 0; i < d->queued; i++) {
		const struct dbt_block *b;
		const struct dbt_op *last;

		if (d->bus) {
			const unsigned char *p;

			r->pc = d->queue[i];
			p = dbt_map(d, r->pc, 4, DBT_FETCH);
			if (!p)
				continue;
			b = lookup(d, p);
		} else {
			r->pc = (d->ram_offset ? 0 : HKVM_DBT_BASE) + d->queue[i];
			b = lookup(d, d->ram + d->queue[i]);
		}
		r->prepared++;
		last = &b->ops[b->count - 1];
		switch (last->kind) {
		case OP_EXIT: case OP_INDIRECT: case OP_ERET:
			continue;
		case OP_SYSREG:
			if ((last->word & ~31U) == 0xd5181000) /* MSR SCTLR_EL1 */
				continue;
			break;
		case OP_JUMP: case OP_CB: case OP_TB: case OP_COND:
			enqueue(d, last->imm, size);
			if (last->kind == OP_JUMP && !(last->word >> 31))
				continue;
			break;
		}
		enqueue(d, hv_op_pc(b, b->count - 1) + 4, size);
	}
	r->pc = entry;
	d->preparing = false;
}
