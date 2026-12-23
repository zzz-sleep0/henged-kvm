// SPDX-License-Identifier: GPL-2.0-only
/* Single-vCPU AArch64 EL1 stage 1, 4 KiB granule. Recheck every descriptor
 * on a cached path. A descriptor must resolve to RAM or readable ROM.
 */
#ifdef __KERNEL__
#include <linux/build_bug.h>
#include <linux/nospec.h>
#include <linux/string.h>
#include <linux/types.h>
#else
#include <stdbool.h>
#include <stddef.h>
#include <string.h>
#endif
#include "dbt-internal.h"

#define PA_MASK 0x0000ffffffffffffULL
#define PAGE_BITS (DBT_PAGE - 1)
#define BIT64(n) (1ULL << (n))

/* henge_map is the only pin owner. This fast path may only use an
 * already pinned page in the current VM lock interval. In particular an
 * earlier read pin never authorizes writes, even for writable slots. */
static inline unsigned char *pinned(struct dbt_bus *bus, __u64 pa, bool write)
{
	const struct dbt_pin *p;

	if (!bus->pins)
		return NULL;
	p = dbt_pin_find(bus, pa & ~(__u64)PAGE_BITS);
	if (!p || (write && !p->write))
		return NULL;
	return p->base + (pa & PAGE_BITS);
}

static inline unsigned char *bus_map(struct dbt_bus *bus, __u64 pa, bool write, bool *mmio)
{
	unsigned char *ptr = pinned(bus, pa, write);

	return ptr ? ptr : bus->map(bus, pa, write, mmio);
}

void dbt_tlb_flush(struct dbt *d)
{
	if (!++d->tlb_generation)
		memset(d->tlb, 0, sizeof(d->tlb));
	if (d->r)
		d->r->tlb_flushes++;
}

unsigned char *dbt_physical(struct dbt *d, __u64 pa, unsigned int bytes)
{
	__u64 off = pa - HKVM_DBT_BASE;

	if (d->bus) {
		bool mmio = false;

		if (!bytes || bytes > DBT_PAGE - (pa & PAGE_BITS))
			return NULL;
		return bus_map(d->bus, pa, false, &mmio);
	}
	if (bytes > d->size || off > d->size - bytes)
		return NULL;
#ifdef __KERNEL__
	off = array_index_nospec(off, d->size - bytes + 1);
#endif
	return d->ram + d->ram_offset + off;
}

/* No hardware AF/dirty updates, 52-bit descriptors or tagged memory.
 * All EL1 accesses use the current MAIR, AP and execute permissions. */
static unsigned int leaf(struct dbt *d, __u64 desc, __u64 inherited,
			 enum dbt_access access, bool *device)
{
	bool user = (desc & BIT64(6)) && !(inherited & BIT64(61));
	bool ro = (desc & BIT64(7)) || (inherited & BIT64(62));
	bool pxn = (desc & BIT64(53)) || (inherited & BIT64(59));
	bool uxn = (desc & BIT64(54)) || (inherited & BIT64(60));
	bool el0 = d->user || d->unprivileged;
	unsigned int attr = (d->mair >> (((desc >> 2) & 7) * 8)) & 255;

	if (!(desc & BIT64(10)))
		return HKVM_DBT_FAULT_AF;
	if (device && !(attr & 0xf3))
		*device = true;
	else if (attr != 0xff && attr != 0x44 && attr != 0xf4)
		return HKVM_DBT_FAULT_ATTRIBUTE;
	if (el0 && !user)
		return HKVM_DBT_FAULT_PERMISSION;
	if (access == DBT_WRITE && ro)
		return HKVM_DBT_FAULT_PERMISSION;
	if (access == DBT_FETCH && ((el0 ? uxn : pxn) ||
	    (!ro && ((!el0 && user) || (d->r->sctlr & BIT64(19))))))
		return HKVM_DBT_FAULT_PERMISSION;
	return 0;
}

static inline __u64 descriptor(const unsigned char *p)
{
#ifdef __KERNEL__
	/* The slot was derived from an aligned table and 8-byte index. */
	return le64_to_cpu(READ_ONCE(*(const __le64 *)p));
#else
	return read_le(p, 8);
#endif
}

/* A stale dependency must not cause a new pin or record a memory error.
 * On a missing pin start again at the current root. The offline runner
 * owns a fixed buffer with a separate read-only firmware code bank. */
static inline const unsigned char *cached_table(struct dbt *d, __u64 slot)
{
	if (d->bus)
		return pinned(d->bus, slot, false);
#ifndef __KERNEL__
	if (d->ram_offset && slot < HKVM_DBT_BANK)
		return d->ram + slot;
#endif
	return dbt_physical(d, slot, 8);
}

static inline bool tlb_hit(struct dbt *d, const struct dbt_tlb_entry *e, __u64 va,
			   enum dbt_access access, __u64 ttbr, bool *device)
{
	unsigned int i;

	if (!e->count || e->generation != d->tlb_generation || e->access != access ||
	    e->va != (va & ~(__u64)PAGE_BITS) || e->user != (d->user || d->unprivileged) ||
	    e->ttbr != ttbr || e->tcr != d->r->tcr || e->mair != d->mair ||
	    e->sctlr != d->r->sctlr || (e->device && !device))
		return false;
	for (i = 0; i < e->count; i++) {
		const unsigned char *ptr = cached_table(d, e->path[i].slot);

		if (!ptr || descriptor(ptr) != e->path[i].value) {
			d->r->tlb_rechecks++;
			return false;
		}
	}
	if (device)
		*device = e->device;
	d->fault_level = e->level;
	d->r->tlb_hits++;
	return true;
}

static unsigned int walk(struct dbt *d, __u64 va, enum dbt_access access, __u64 *pa, bool *device)
{
	struct hkvm_dbt_result *r = d->r;
	__u64 tcr = r->tcr, table, mask, inherited = 0;
	unsigned int hi = (va >> 55) & 1, fields = tcr >> (hi * 16);
	unsigned int tsz = fields & 63, tg = (fields >> 14) & 3;
	unsigned int shift, bits, n = 0;
	__u64 ttbr = hi ? r->ttbr1 : r->ttbr0;
	unsigned int index = ((va >> DBT_SHIFT) ^ (va >> 22) ^ (access * 83)) & (DBT_TLB_SIZE - 1);
	struct dbt_tlb_entry *e = &d->tlb[index];
	bool tbi = tcr & BIT64(37 + hi);

	if (tlb_hit(d, e, va, access, ttbr, device)) {
		*pa = e->ipa | (va & PAGE_BITS);
		return 0;
	}
	e->count = 0;
	r->walks++;
	if (tsz < 16 || tsz > 39 || tg != (hi ? 2U : 0U) ||
	    ((tcr >> 32) & 7) > 5 || (tcr & (BIT64(39) | BIT64(40) | BIT64(59))))
		return HKVM_DBT_FAULT_CONFIG;
	if (access == DBT_FETCH && (tcr & BIT64(51 + hi)))
		tbi = false;
	mask = ones(tbi ? 56 : 64) & ~ones(64 - tsz);
	if ((fields & 128) || (va & mask) != (hi ? mask : 0))
		return HKVM_DBT_FAULT_ADDRESS;
	/* At most four levels. A partial root has 1..9 index bits. */
	shift = DBT_SHIFT + ((63 - tsz - DBT_SHIFT) / 9) * 9;
	bits = 64 - tsz - shift;
	table = ttbr & PA_MASK & ~1ULL;
	if (table & ones(bits + 3))
		return HKVM_DBT_FAULT_TABLE;
	for (;;) {
		__u64 index = (va >> shift) & ones(bits);
		__u64 slot = table + 8 * index;
		const unsigned char *entry = dbt_physical(d, slot, 8);
		__u64 desc;

		d->fault_level = 3 - (shift - DBT_SHIFT) / 9;
		/* EDK2's initial identity map resides in the immutable flash
		 * bank. Neither device registers nor variable flash are tables. */
		if (d->ram_offset && slot < HKVM_DBT_BANK) {
#ifdef __KERNEL__
			slot = array_index_nospec(slot, HKVM_DBT_BANK);
#endif
			entry = d->ram + slot;
		}
		if (!entry || n >= 4)
			return HKVM_DBT_FAULT_TABLE;
		desc = descriptor(entry);
		e->path[n].slot = slot;
		e->path[n++].value = desc;
		if (!(desc & 1) || (desc & (3ULL << 48)))
			return HKVM_DBT_FAULT_DESCRIPTOR;
		table = desc & PA_MASK & ~(__u64)PAGE_BITS;
		if (shift == DBT_SHIFT || !(desc & 2)) {
			unsigned int fault;

			/* L0 blocks and L3 block descriptors are reserved. */
			if (shift == 39 || (shift == DBT_SHIFT && !(desc & 2)) ||
			    (table & ones(shift)))
				return HKVM_DBT_FAULT_DESCRIPTOR;
			*pa = table | (va & ones(shift));
			fault = leaf(d, desc, inherited, access, device);
			if (fault)
				return fault;
			e->va = va & ~(__u64)PAGE_BITS;
			e->ipa = *pa & ~(__u64)PAGE_BITS;
			e->ttbr = ttbr;
			e->tcr = tcr;
			e->mair = d->mair;
			e->sctlr = r->sctlr;
			e->generation = d->tlb_generation;
			e->level = d->fault_level;
			e->access = access;
			e->user = d->user || d->unprivileged;
			e->device = device && *device;
			e->count = n;
			return 0;
		}
		if (!(tcr & BIT64(41 + hi))) /* hierarchical permissions */
			inherited |= desc;
		bits = 9;
		shift -= 9;
	}
}

/* Only a scalar transfer may request a device result. A device is never
 * represented by a host pointer. Only RAM and immutable flash may hold descriptors. */
static unsigned char *resolve(struct dbt *d, __u64 va, unsigned int bytes,
			      enum dbt_access access, __u64 *io)
{
	bool device = false;
	__u64 pa = va;
	unsigned int fault = 0;
	unsigned char *p;

	d->fault_write = access == DBT_WRITE;
	d->fault_level = 0;
	if (!bytes || bytes > DBT_PAGE - (va & PAGE_BITS))
		fault = HKVM_DBT_FAULT_ADDRESS;
	else if (d->r->sctlr & 1)
		fault = walk(d, va, access, &pa, io ? &device : NULL);
	if (!fault && d->bus) {
		bool mmio = false;

		p = bus_map(d->bus, pa, access == DBT_WRITE, &mmio);
		if (p) {
			d->bus->mapped = pa;
			return p;
		}
		if (mmio && io && access != DBT_FETCH) {
			*io = pa;
			return NULL;
		}
		fault = HKVM_DBT_FAULT_RAM;
	}
#ifndef __KERNEL__
	if (!fault) {
		/* Instruction fetch is allowed only from the immutable code
		 * bank. Command/status and variable writes require scalar MMIO. */
		if (pa < d->ram_offset) {
			unsigned int bank = pa / HKVM_DBT_BANK;

			if ((access == DBT_FETCH && !bank) ||
			    (access == DBT_READ && !d->board.flash[bank].cmd)) {
				return d->ram + pa;
			}
			if (io && access != DBT_FETCH) {
				*io = pa;
				return NULL;
			}
		}
		p = dbt_physical(d, pa, bytes);
		if (p && !device)
			return p;
		if (!p && io && pa != ~0ULL && (device || !(d->r->sctlr & 1))) {
			*io = pa;
			return NULL;
		}
		fault = device ? HKVM_DBT_FAULT_ATTRIBUTE : HKVM_DBT_FAULT_RAM;
	}
#endif
	d->r->fault = fault;
	d->r->info = va;
	return NULL;
}

unsigned char *dbt_map(struct dbt *d, __u64 va, unsigned int bytes, enum dbt_access access)
{
	return resolve(d, va, bytes, access, NULL);
}

unsigned char *dbt_scalar(struct dbt *d, __u64 va, unsigned int bytes, enum dbt_access access,
			  __u64 *io)
{
	return resolve(d, va, bytes, access, io);
}
