// SPDX-License-Identifier: GPL-2.0-only
/* Single-redistributor software ITS. All addresses are guest IPAs. Table
 * contents can change concurrently, so validate each local snapshot before
 * use and never place a host address in a guest table. */
#ifdef __KERNEL__
#include <linux/string.h>
#else
#include <string.h>
#endif
#include "dbt-internal.h"

#define VALID (1ULL << 63)
#define TABLE_BASE 0x0000ffffffff0000ULL
#define ITT_BASE 0x000fffffffffff00ULL
#define QUEUE_BASE 0x000ffffffffff000ULL
#define QUEUE_MASK 0xfffe0U
#define TYPER (1U | (7U << 4) | (13U << 8) | (15U << 13))
/* Direct BASERs with 64K pages and 8-byte entries. */
#define BASER_RO ((31ULL << 48) | (7ULL << 56) | (3ULL << 8) | (1ULL << 62) | (15ULL << 12))
#define BASER_FIXED(type) (((__u64)(type) << 56) | (7ULL << 48) | (2ULL << 8))
#define ITS_TRANSLATER 0x10040U
#define COMMANDS_PER_BATCH 32U

enum its_command {
	ITS_MOVI = 1, ITS_INT = 3, ITS_CLEAR = 4, ITS_SYNC = 5,
	ITS_MAPD = 8, ITS_MAPC = 9, ITS_MAPTI = 10, ITS_MAPI = 11,
	ITS_INV = 12, ITS_INVALL = 13, ITS_MOVALL = 14, ITS_DISCARD = 15,
};

static unsigned int queue_size(const struct dbt_its *its)
{
	return ((its->cbaser & 255) + 1) * 4096;
}

void dbt_its_reset(struct dbt_bus *bus)
{
	struct dbt_its *its = &bus->its;

	its->budget = DBT_ITS_BUDGET;
	its->cbaser = 0;
	its->writer = its->reader = 0;
	its->enabled = its->stalled = false;
	its->baser[0] = BASER_FIXED(1);
	its->baser[1] = BASER_FIXED(4);
}

/* Each access is naturally aligned and fits within a single pinned page.
 * A hole or a read-only write is a failed ITS access, never a CPU exit. */
static bool table_entry(struct dbt *d, __u64 pa, bool write, __u64 *value)
{
	bool mmio = false;
	unsigned char *p;

	if (pa & 7)
		return false;
	p = d->bus->map(d->bus, pa, write, &mmio);
	if (!p)
		return false;
	if (write) {
		write_le(p, 8, *value);
		dbt_written(d, p);
	} else {
		*value = read_le(p, 8);
	}
	return true;
}

static bool directory(struct dbt *d, unsigned int which, __u32 index, bool write, __u64 *value)
{
	__u64 baser = d->bus->its.baser[which];

	if (!(baser & VALID) || index > 65535 || index >= ((baser & 255) + 1) * 8192)
		return false;
	return table_entry(d, (baser & TABLE_BASE) + 8 * index, write, value);
}

static bool translation(struct dbt *d, __u32 dev, __u32 event, __u64 *pa)
{
	__u64 dev_entry;
	unsigned int bits;

	if (!directory(d, 0, dev, false, &dev_entry) || !(dev_entry & VALID))
		return false;
	bits = (dev_entry & 31) + 1;
	if (bits > 14 || event >= (1U << bits))
		return false;
	*pa = (dev_entry & ITT_BASE) + 8 * event;
	return true;
}

static bool collection(struct dbt *d, unsigned int id)
{
	__u64 entry;

	return directory(d, 1, id, false, &entry) && entry == VALID;
}

static bool update_lpi(struct dbt *d, unsigned int id, int state)
{
	HvGic *g = &d->ledger.gic;
	unsigned int index = id - HV_LPI_BASE;
	const unsigned char *p;

	if (index >= HV_LPI_COUNT || (g->lpi.prop & 31) < 13)
		return false;
	p = dbt_physical(d, (g->lpi.prop & QUEUE_BASE) + index, 1);
	if (!p)
		return false;
	hv_gicv3_lpi(g, id, *p, state);
	return true;
}

static bool deliver(struct dbt *d, __u32 dev, __u32 event, int state)
{
	__u64 pa, ite;

	return translation(d, dev, event, &pa) && table_entry(d, pa, false, &ite) &&
	       (ite & VALID) && collection(d, ite & 65535) &&
	       update_lpi(d, (ite >> 16) & 0xffffffffU, state);
}

bool dbt_its_msi(struct dbt *d, __u64 addr, __u32 devid, __u32 event)
{
	struct dbt_its *its = &d->bus->its;

	return its->ready && its->enabled && addr == its->base + ITS_TRANSLATER &&
	       deliver(d, devid, event, 1);
}

/* Invalidate cached properties in one pass. Pending bits are private to
 * this redistributor. A subsequent MSI always fetches the property anew. */
static void invalidate_all(struct dbt *d)
{
	HvGic *g = &d->ledger.gic;
	unsigned int i;

	if ((g->lpi.prop & 31) < 13)
		return;
	for (i = 0; i < HV_LPI_COUNT; i += DBT_PAGE) {
		const unsigned char *p = dbt_physical(d, (g->lpi.prop & QUEUE_BASE) + i, DBT_PAGE);

		if (!p)
			memset(g->lpi.config + i, 0, DBT_PAGE);
		else
			memcpy(g->lpi.config + i, p, DBT_PAGE);
	}
	hv_gicv3_refresh_lpis(g);
}

/* Device and collection tables are ordinary guest RAM. The command
 * format is architectural. The in-memory entry layout is local to Henge
 * and is never exported as a migration ABI. */
static void command(struct dbt *d, __u64 a, __u64 b, __u64 c)
{
	unsigned int op = a & 255, dev = a >> 32, event = (__u32)b;
	unsigned int id, col = c & 65535;
	__u64 pa, value;

	switch (op) {
	case ITS_MAPD:
		if ((c & VALID) && (b & 31) >= 14)
			break;
		value = c & VALID ? VALID | (c & ITT_BASE) | (b & 31) : 0;
		directory(d, 0, dev, true, &value);
		break;
	case ITS_MAPC:
		/* PTA=0, target is GICR_TYPER.Processor_Number, always 0. */
		if ((c & VALID) && (c & 0x000fffffffff0000ULL))
			break;
		value = c & VALID;
		directory(d, 1, col, true, &value);
		break;
	case ITS_MAPTI:
	case ITS_MAPI:
		id = op == ITS_MAPI ? event : b >> 32;
		if (id - HV_LPI_BASE >= HV_LPI_COUNT || !collection(d, col) ||
		    !translation(d, dev, event, &pa))
			break;
		value = VALID | ((__u64)id << 16) | col;
		table_entry(d, pa, true, &value);
		break;
	case ITS_MOVI:
	case ITS_DISCARD:
		if (!translation(d, dev, event, &pa) || !table_entry(d, pa, false, &value) ||
		    !(value & VALID))
			break;
		id = value >> 16;
		if (id - HV_LPI_BASE >= HV_LPI_COUNT)
			break;
		if (op == ITS_MOVI) {
			if (!collection(d, col))
				break;
			value = (value & ~65535ULL) | col;
		} else {
			value = 0;
			hv_gicv3_lpi(&d->ledger.gic, id, 0, 0);
		}
		table_entry(d, pa, true, &value);
		break;
	case ITS_INT: case ITS_CLEAR: case ITS_INV:
		deliver(d, dev, event, op == ITS_INT ? 1 : op == ITS_CLEAR ? 0 : -1);
		break;
	case ITS_INVALL:
		if (collection(d, col))
			invalidate_all(d);
		break;
	case ITS_MOVALL: /* no second redistributor */
	case ITS_SYNC:   /* commands execute in order under the VM lock */
	default:
		break;
	}
}

void dbt_its_progress(struct dbt *d)
{
	struct dbt_its *its = &d->bus->its;
	unsigned int n, size = queue_size(its);

	if (!its->enabled || its->stalled)
		return;
	for (n = 0; n < COMMANDS_PER_BATCH && its->budget && its->reader != its->writer; n++) {
		const unsigned char *p = dbt_physical(d, (its->cbaser & QUEUE_BASE) + its->reader, 32);

		if (!p) {
			its->stalled = true;
			break;
		}
		/* Copy the fields before a table access can evict the command page. */
		command(d, read_le(p, 8), read_le(p + 8, 8), read_le(p + 16, 8));
		its->budget--;
		its->reader += 32;
		if (its->reader == size)
			its->reader = 0;
	}
}

bool dbt_its_mmio(struct dbt *d, unsigned int off, unsigned int bytes, bool write, __u64 *v)
{
	struct dbt_its *its = &d->bus->its;
	unsigned int shift = (off & 4) * 8, reg = off & ~7U;
	__u64 mask, value = 0, data;

	if ((bytes != 4 && bytes != 8) || (off & (bytes - 1)) || off >= 0x20000)
		return false;
	mask = ones(8 * bytes) << shift;
	data = (*v << shift) & mask;
	switch (reg) {
	case 0: /* CTLR and IIDR */
		if (write && !shift) {
			its->enabled = (data & 1) && (its->cbaser & VALID) &&
				       (its->baser[0] & VALID) && (its->baser[1] & VALID);
			dbt_its_progress(d);
		}
		value = (0x0300043bULL << 32) | its->enabled;
		if (!its->enabled || its->reader == its->writer)
			value |= 1U << 31;
		break;
	case 8: value = TYPER; break;
	case 0x80: /* CBASER */
		if (write && !its->enabled) {
			its->cbaser = (its->cbaser & ~mask) | data;
			its->writer = its->reader = 0;
			its->stalled = false;
		}
		value = its->cbaser;
		break;
	case 0x88: /* CWRITER */
		if (write && !shift && (data & QUEUE_MASK) < queue_size(its)) {
			its->writer = data & QUEUE_MASK;
			if (data & 1)
				its->stalled = false;
			dbt_its_progress(d);
		}
		value = its->writer;
		break;
	case 0x90: /* CREADR */
		if (!write)
			dbt_its_progress(d);
		value = its->reader | its->stalled;
		break;
	case 0x100: case 0x108: {
		__u64 *baser = &its->baser[(reg - 0x100) / 8];

		mask &= ~BASER_RO;
		if (write && !its->enabled)
			*baser = (*baser & ~mask) | (data & mask);
		value = *baser;
		break;
	}
	case 0xffe8: value = 0x3b; break; /* PIDR2, architecture revision 3 */
	default: /* Reserved words, unused BASERs and CPU writes without a DeviceID. */
		break;
	}
	if (!write)
		*v = (value >> shift) & ones(bytes * 8);
	return true;
}
