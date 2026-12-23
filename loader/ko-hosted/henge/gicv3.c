// SPDX-License-Identifier: GPL-2.0-only
/* Henge GICv3, Levii and contributors. See UPSTREAM.
 * One CPU, one security state, affinity routing, five priority bits.
 * Optional software LPIs. No LRs or host IRQ lines. The dispatcher serializes every access.
 */
#ifdef __KERNEL__
#include <linux/string.h>
#else
#include <string.h>
#endif
#include "gicv3.h"

#define ICC(crn, crm, op2) (0xd5180000U | ((crn) << 12) | ((crm) << 8) | ((op2) << 5))
#define LINE(id) (1ULL << ((id) & 63))

void hv_gicv3_init(HvGic *g)
{
	memset(g, 0, sizeof(*g));
	g->num_irqs = HV_GIC_NUM_IRQS;
	g->edge[0] = 0xffff;
	g->lpi.best = HV_GIC_SPURIOUS;
	g->waker = 6;
	g->bpr[0] = g->bpr[1] = 2;
}

static __u64 pending(const HvGic *g, unsigned int n)
{
	return g->latch[n] | (g->level[n] & ~g->edge[n]);
}

void hv_gicv3_set_line(HvGic *g, unsigned int id, bool level)
{
	unsigned int n = id / 64;
	__u64 bit;
	if (id < 16 || id >= g->num_irqs)
		return;
	bit = LINE(id);
	if (level) {
		g->latch[n] |= g->edge[n] & ~g->level[n] & bit;
		g->level[n] |= bit;
	} else {
		g->level[n] &= ~bit;
	}
}

/* LPIs are edge-triggered Group 1 interrupts with no active state.
 * Recompute the best pending LPI on updates, never on the hot CPU path. */
void hv_gicv3_lpi(HvGic *g, unsigned int id, __u8 config, int state)
{
	unsigned int i = id - HV_LPI_BASE;

	if (i >= HV_LPI_COUNT)
		return;
	g->lpi.config[i] = config;
	if (state > 0)
		g->lpi.pending[i / 64] |= LINE(i);
	else if (!state)
		g->lpi.pending[i / 64] &= ~LINE(i);
	else if (!(g->lpi.pending[i / 64] & LINE(i)))
		return;
	hv_gicv3_refresh_lpis(g);
}

void hv_gicv3_refresh_lpis(HvGic *g)
{
	unsigned int n, priority = 256;

	g->lpi.best = HV_GIC_SPURIOUS;
	for (n = 0; n < HV_LPI_COUNT / 64; n++) {
		__u64 bits = g->lpi.pending[n];

		for (; bits; bits &= bits - 1) {
			unsigned int index = n * 64 + __builtin_ctzll(bits);
			unsigned int attr = g->lpi.config[index];

			if ((attr & 1) && (attr & 0xf8) < priority) {
				g->lpi.best = index + HV_LPI_BASE;
				priority = attr & 0xf8;
			}
		}
	}
}

static unsigned int int_group(HvGic *g, unsigned int id)
{
	return id >= HV_LPI_BASE || !!(g->group[id / 64] & LINE(id));
}

static unsigned int int_priority(HvGic *g, unsigned int id)
{
	return id >= HV_LPI_BASE ? g->lpi.config[id - HV_LPI_BASE] & 0xf8 : g->priority[id];
}

static unsigned int running_priority(HvGic *g)
{
	return g->depth ? g->stack[g->depth - 1].prio : 256;
}

/* Highest priority, then lowest INTID across the SGI, PPI and SPI banks. */
static unsigned int hppi(HvGic *g, bool masked)
{
	unsigned int n, best = HV_GIC_SPURIOUS, prio = 256;
	bool group0 = (g->ctlr & 1) && g->igrpen[0];
	bool group1 = (g->ctlr & 2) && g->igrpen[1];

	if (g->waker || (!group0 && !group1))
		return best;
	for (n = 0; n * 64 < g->num_irqs; n++) {
		__u64 bits = pending(g, n) & g->enabled[n] & ~g->active[n];

		if (!bits)
			continue;
		if (!group0)
			bits &= g->group[n];
		if (!group1)
			bits &= ~g->group[n];
		for (; bits; bits &= bits - 1) {
			unsigned int id = n * 64 + __builtin_ctzll(bits);
			if (id >= g->num_irqs)
				break;
			if (id >= 32 && !(g->route[id - 32] & LINE(31)) &&
			    (g->route[id - 32] & 0xff00ffffffULL))
				continue;
			if (g->priority[id] < prio) {
				prio = g->priority[id];
				best = id;
			}
		}
	}
	if (g->lpi.enabled && g->lpi.best != HV_GIC_SPURIOUS &&
	    group1 && int_priority(g, g->lpi.best) < prio) {
		best = g->lpi.best;
		prio = int_priority(g, best);
	}
	if (masked && best != HV_GIC_SPURIOUS) {
		unsigned int grp = int_group(g, best);
		unsigned int shift = 1 + g->bpr[(g->icc_ctlr & 1) ? 0 : grp];
		if (prio >= g->pmr || (prio >> shift) >= (running_priority(g) >> shift))
			return HV_GIC_SPURIOUS;
	}
	return best;
}

unsigned int hv_gicv3_pending(HvGic *g)
{
	unsigned int id = hppi(g, true);
	if (id == HV_GIC_SPURIOUS)
		return 0;
	return int_group(g, id) ? 1 : 2;
}

static unsigned int acknowledge(HvGic *g, unsigned int grp, bool take)
{
	unsigned int id = hppi(g, take);
	if (id == HV_GIC_SPURIOUS || int_group(g, id) != grp)
		return HV_GIC_SPURIOUS;
	if (take) {
		if (g->depth >= 32)
			return HV_GIC_SPURIOUS;
		if (id >= HV_LPI_BASE)
			hv_gicv3_lpi(g, id, g->lpi.config[id - HV_LPI_BASE], 0);
		else {
			g->active[id / 64] |= LINE(id);
			g->latch[id / 64] &= ~LINE(id);
		}
		g->stack[g->depth].prio = int_priority(g, id);
		g->stack[g->depth].id = id;
		g->stack[g->depth++].group = grp;
		g->apr[grp] |= 1U << (int_priority(g, id) >> 3);
	}
	return id;
}

static void end_of_interrupt(HvGic *g, unsigned int id, unsigned int grp)
{
	if (!g->depth || g->stack[g->depth - 1].id != id || g->stack[g->depth - 1].group != grp)
		return;
	g->depth--;
	g->apr[grp] &= ~(1U << (g->stack[g->depth].prio >> 3));
	if (id < g->num_irqs && !(g->icc_ctlr & 2))
		g->active[id / 64] &= ~LINE(id);
}

bool hv_gicv3_icc(HvGic *g, __u32 key, bool read, __u64 *v)
{
	unsigned int grp = (key >> 10) & 1, id = *v & 0xffffff;
	__u32 *reg, mask = ~0U, fixed = 0;
	switch (key) {
	case ICC(4, 6, 0):
		reg = &g->pmr;
		mask = 0xf8;
		break;
	case ICC(12, 8, 0):
	case ICC(12, 12, 0): /* IAR */
	case ICC(12, 8, 2):
	case ICC(12, 12, 2): /* HPPIR */
		if (!read)
			return false;
		*v = acknowledge(g, grp, !(key & 64));
		return true;
	case ICC(12, 8, 1):
	case ICC(12, 12, 1): /* EOIR */
		if (read)
			return false;
		end_of_interrupt(g, id, grp);
		return true;
	case ICC(12, 11, 1): /* DIR */
		if (read)
			return false;
		if (id < g->num_irqs && (g->icc_ctlr & 2))
			g->active[id / 64] &= ~LINE(id);
		return true;
	case ICC(12, 11, 3): /* RPR */
		if (!read)
			return false;
		*v = g->depth ? running_priority(g) : 0xff;
		return true;
	case ICC(12, 8, 3):
	case ICC(12, 12, 3):
		reg = &g->bpr[grp];
		mask = 7;
		if (!read && (*v & 7) < 2)
			*v = 2;
		break;
	case ICC(12, 12, 4):
		reg = &g->icc_ctlr;
		mask = 3;
		fixed = 4 << 8;
		break;
	case ICC(12, 12, 5):
		*v = 7;
		return true; /* SRE always enabled */
	case ICC(12, 12, 6):
	case ICC(12, 12, 7):
		reg = &g->igrpen[(key >> 5) & 1];
		mask = 1;
		break;
	case ICC(12, 8, 4):
		reg = &g->apr[0];
		break;
	case ICC(12, 9, 0):
		reg = &g->apr[1];
		break;
	case ICC(12, 11, 5):
	case ICC(12, 11, 6):
	case ICC(12, 11, 7):
		/* Only the explicit target list can address this single CPU. */
		if (read)
			return false;
		if ((*v & 1) && !(*v & 0xfff1ff00ff0000ULL))
			g->latch[0] |= LINE((*v >> 24) & 15);
		return true;
	default:
		return false;
	}
	if (read)
		*v = *reg | fixed;
	else
		*reg = *v & mask;
	return true;
}

/* Byte and word registers, GICR owns INTIDs 0..31, GICD owns SPIs. */
static __u32 bank(HvGic *g, unsigned int a, bool redist, __u32 mask, __u32 v)
{
	unsigned int first = redist ? 0 : 32, end = redist ? 32 : g->num_irqs;
	unsigned int i, n, base;
	__u32 word = 0;
	__u64 data;
	if (a >= 0x400 + first && a < 0x400 + end) {
		base = a - 0x400;
		for (i = 0; i < 4; i++) {
			if (mask & (255U << (8 * i)))
				g->priority[base + i] = (v >> (8 * i)) & 0xf8;
			word |= (__u32)g->priority[base + i] << (8 * i);
		}
		return word;
	}
	if (a >= 0xc00 + first / 4 && a < 0xc00 + end / 4) {
		base = (a - 0xc00) * 4;
		n = base / 64;
		for (i = 0; i < 16; i++) {
			__u32 bit = 2U << (2 * i);
			if (base >= 16 && (mask & bit)) {
				g->edge[n] &= ~LINE(base + i);
				if (v & bit)
					g->edge[n] |= LINE(base + i);
			}
			if (g->edge[n] & LINE(base + i))
				word |= bit;
		}
		return word;
	}
	base = (a & 0x7f) * 8;
	if (base < first || base >= end)
		return 0;
	n = base / 64;
	first = base & 63;
	data = (__u64)(v & mask) << first;
	switch (a & ~0x7fU) {
	case 0x080:
		g->group[n] = (g->group[n] & ~((__u64)mask << first)) | data;
		return g->group[n] >> first;
	case 0x100:
		g->enabled[n] |= data;
		return g->enabled[n] >> first;
	case 0x180:
		g->enabled[n] &= ~data;
		return g->enabled[n] >> first;
	case 0x200:
		g->latch[n] |= data;
		return pending(g, n) >> first;
	case 0x280:
		g->latch[n] &= ~data;
		return pending(g, n) >> first;
	case 0x300:
		g->active[n] |= data;
		return g->active[n] >> first;
	case 0x380:
		g->active[n] &= ~data;
		return g->active[n] >> first;
	default:
		return 0;
	}
}

bool hv_gicv3_mmio(HvGic *g, bool redist, unsigned int off, unsigned int bytes, bool write,
		   __u64 *v)
{
	unsigned int a = off & ~3U, shift = (off & 3) * 8;
	__u64 mask;
	__u32 value, word = 0;
	if (!bytes || bytes > 8 || (bytes & (bytes - 1)) || (off & (bytes - 1)) ||
	    off >= (redist ? 0x20000U : 0x10000U))
		return false;
	mask = ~0ULL >> (64 - bytes * 8);
	if (!redist && off >= 0x6100 && off < 0x6000 + 8 * g->num_irqs) {
		__u64 *route = &g->route[(off - 0x6100) >> 3];
		shift = (off & 7) * 8;
		if (write)
			*route = (*route & ~(mask << shift)) | ((*v & mask) << shift);
		else
			*v = (*route >> shift) & mask;
		return true;
	}
	if (g->lpi.present && redist && off >= 0x70 && off < 0x80) {
		__u64 *base = (off & 8) ? &g->lpi.pend : &g->lpi.prop;

		shift = (off & 7) * 8;
		if (write && !g->lpi.enabled)
			*base = (*base & ~(mask << shift)) | ((*v & mask) << shift);
		else if (!write)
			*v = (*base >> shift) & mask;
		return true;
	}
	if (bytes == 8 && !(redist && off == 8))
		return false;
	value = (*v & mask) << shift;
	if (redist && off < 0x10000) {
		switch (a) {
		case 0:
			if (write && !shift && g->lpi.present)
				g->lpi.enabled = value & 1;
			word = g->lpi.enabled;
			break;
		case 4:
			word = 0x0300043b;
			break;
		case 8:
			word = 16 | g->lpi.present;
			break; /* TYPER.Last, affinity 0 */
		case 0x14:
			if (write && !shift)
				g->waker = (value & 2) ? 6 : 0;
			word = g->waker;
			break;
		case 0xffe8:
			word = 0x3b;
			break;
		}
	} else if (!redist && (!a || a == 4 || a == 8 || a == 0xffe8)) {
		switch (a) {
		case 0:
			if (write && !shift)
				g->ctlr = value & 3;
			word = g->ctlr | 0x50;
			break; /* ARE and DS */
		case 4:
			word = (g->lpi.present ? (13U << 19) | (1U << 17) : 15U << 19) |
			       (g->num_irqs / 32 - 1);
			break;
		case 8:
			word = 0x0300043b;
			break;
		case 0xffe8:
			word = 0x3b;
			break;
		}
	} else {
		word = bank(g, a & 0xffff, redist, write ? mask << shift : 0, value);
	}
	if (!write)
		*v = (word >> shift) & mask;
	return true;
}
