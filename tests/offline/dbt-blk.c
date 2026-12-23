// SPDX-License-Identifier: GPL-2.0-only
/* Virtio block on a v1 MMIO transport. The boot disk is a private read-only
 * byte array. The only supported queue uses direct, split descriptors. */
#ifdef __KERNEL__
#include <linux/errno.h>
#include <linux/nospec.h>
#include <linux/sched.h>
#include <linux/string.h>
#else
#include <errno.h>
#include <stdbool.h>
#include <string.h>
#endif
#include "dbt-internal.h"

#define QUEUE_MAX 64U
#define BLK_FEATURES ((1U << 2) | (1U << 5) | (1U << 6)) /* SEG_MAX, RO, BLK_SIZE */
#define BLK_IRQ 48U
#define BLK_SECTOR 512U
#define DESC_NEXT 1U
#define DESC_WRITE 2U

int hosted_dbt_attach_disk(void *scratch, const unsigned char *data, unsigned int size)
{
	struct dbt *d = scratch;

	if (!d || !d->r || !(d->flags & HKVM_DBT_F_FIRMWARE) || !data || !size ||
	    (size & (BLK_SECTOR - 1)) || size > HKVM_DBT_MAX_DISK)
		return -EINVAL;
	if (d->started || d->board.disk)
		return -EBUSY;
	d->board.disk = data;
	d->board.disk_size = size;
	return 0;
}

/* The current store terminates its block. Invalidate every translated page
 * touched by device writes, including status and used ring entries. */
static void dma_store(struct dbt *d, unsigned char *dst, const unsigned char *src, unsigned int len)
{
	while (len) {
		unsigned int n = DBT_PAGE - ((dst - d->ram) & (DBT_PAGE - 1));

		if (n > len)
			n = len;
		memcpy(dst, src, n);
		dbt_written(d, dst);
		src += n;
		dst += n;
		len -= n;
#ifdef __KERNEL__
		if (!(len & 0x3ffff))
			cond_resched();
#endif
	}
}

struct descriptor {
	unsigned char *data;
	__u32 size;
	__u16 flags, next;
};

static bool descriptor(struct dbt *d, unsigned char *ring, unsigned int index, struct descriptor *out)
{
	const unsigned char *entry;
	unsigned int num = d->board.blk.num;

	if (index >= num)
		return false;
#ifdef __KERNEL__
	index = array_index_nospec(index, num);
#endif
	entry = ring + 16 * index;
	out->size = read_le(entry + 8, 4);
	out->flags = read_le(entry + 12, 2);
	out->next = read_le(entry + 14, 2);
	out->data = dbt_physical(d, read_le(entry, 8), out->size);
	/* Exclude overlap with queue metadata. All pointers are into one VM. */
	return out->size && out->data && (out->data + out->size <= ring ||
		out->data >= ring + DBT_PAGE + 6 + num * 8);
}

/* SEG_MAX=1. Validate the three distinct descriptors and the entire disk
 * range before copying any payload. Unsupported operations never write media. */
static bool request(struct dbt *d, unsigned char *ring, unsigned int head,
		    unsigned int *used, unsigned int *remaining)
{
	struct descriptor hdr, data, status;
	__u64 sector;
	unsigned int type;
	unsigned char rc = 2; /* VIRTIO_BLK_S_UNSUPP */

	if (!descriptor(d, ring, head, &hdr) || hdr.flags != DESC_NEXT || hdr.size != 16 ||
	    hdr.next == head || !descriptor(d, ring, hdr.next, &data) ||
	    (data.flags != DESC_NEXT && data.flags != (DESC_NEXT | DESC_WRITE)) ||
	    data.next == head || data.next == hdr.next || !descriptor(d, ring, data.next, &status) ||
	    status.flags != DESC_WRITE || status.size != 1)
		return false;
	type = read_le(hdr.data, 4);
	sector = read_le(hdr.data + 8, 8);
	*used = 1;
	if (!type) {
		unsigned int bytes = d->board.disk_size;

		rc = 1; /* VIRTIO_BLK_S_IOERR */
		if ((data.flags & DESC_WRITE) && !(data.size & (BLK_SECTOR - 1)) &&
		    data.size <= bytes && sector <= (bytes - data.size) / BLK_SECTOR &&
		    data.size <= *remaining) {
#ifdef __KERNEL__
			sector = array_index_nospec(sector, (bytes - data.size) / BLK_SECTOR + 1);
#endif
			dma_store(d, data.data, d->board.disk + sector * BLK_SECTOR, data.size);
			*remaining -= data.size;
			*used += data.size;
			rc = 0;
		}
	} else if (type == 1) {
		rc = 1; /* OUT on a read-only device */
	} else if (type == 8 && (data.flags & DESC_WRITE) && data.size >= 20) {
		static const unsigned char id[20] = "Henge boot disk";

		dma_store(d, data.data, id, sizeof(id));
		*used += sizeof(id);
		rc = 0;
	}
	dma_store(d, status.data, &rc, 1);
	return true;
}

static bool notify(struct dbt *d)
{
	struct dbt_virtio *q = &d->board.blk;
	unsigned char *ring, *avail, *used;
	unsigned int count, remaining = HKVM_DBT_MAX_DISK;

	if ((q->status & 0xc7) != 7 || !q->num || !q->pfn ||
	    q->page != DBT_PAGE || q->align != DBT_PAGE)
		return false;
	/* Even the largest descriptor table and avail ring fit in one page. */
	ring = dbt_physical(d, (__u64)q->pfn << DBT_SHIFT, DBT_PAGE + 6 + 8 * q->num);
	if (!ring)
		return false;
	avail = ring + 16 * q->num;
	used = ring + DBT_PAGE;
	count = (__u16)(read_le(avail + 2, 2) - q->last);
	if (count > q->num)
		return false;
	while (count--) {
		unsigned char record[8];
		unsigned int head = read_le(avail + 4 + 2 * (q->last % q->num), 2), len;

		if (!request(d, ring, head, &len, &remaining))
			return false;
		write_le(record, 4, head);
		write_le(record + 4, 4, len);
		dma_store(d, used + 4 + 8 * (q->used % q->num), record, 8);
		q->last++;
		q->used++;
		write_le(record, 2, q->used);
		dma_store(d, used + 2, record, 2);
		if (!(avail[0] & 1))
			q->irq = 1;
	}
	return true;
}

static unsigned int read_reg(struct dbt_virtio *q, unsigned int off)
{
	switch (off) {
	case 0x00: return 0x74726976;
	case 0x04: return 1;
	case 0x08: return 2;
	case 0x0c: return 0x554d4551;
	case 0x10: return q->host_sel ? 0 : BLK_FEATURES;
	case 0x34: return q->queue ? 0 : QUEUE_MAX;
	case 0x40: return q->queue ? 0 : q->pfn;
	case 0x60: return q->irq;
	case 0x70: return q->status;
	default: return 0;
	}
}

bool dbt_blk_mmio(struct dbt *d, unsigned int off, unsigned int bytes, bool write, __u64 *v)
{
	struct dbt_virtio *q = &d->board.blk;
	__u32 x = *v;

	if (off >= 0x100) {
		unsigned char config[64] = {0};

		if (write || bytes > 8 || off - 0x100 > sizeof(config) - bytes)
			return false;
		write_le(config, 8, d->board.disk_size / BLK_SECTOR);
		write_le(config + 12, 4, 1);
		write_le(config + 20, 4, BLK_SECTOR);
		*v = read_le(config + (off - 0x100), bytes);
		return true;
	}
	if (bytes != 4)
		return false;
	if (!write) {
		*v = read_reg(q, off);
		return true;
	}
	switch (off) {
	case 0x14: q->host_sel = x; break;
	case 0x20:
		if (!q->guest_sel)
			q->features = x & BLK_FEATURES;
		break;
	case 0x24: q->guest_sel = x; break;
	case 0x28: q->page = x; break;
	case 0x30: q->queue = x; break;
	case 0x38:
		if (q->queue || x < 4 || x > QUEUE_MAX || (x & (x - 1)) || q->pfn)
			return false;
		q->num = x;
		break;
	case 0x3c: q->align = x; break;
	case 0x40:
		if (q->queue || (x && q->pfn))
			return false;
		q->pfn = x;
		q->last = q->used = 0;
		break;
	case 0x50:
		if (x || !notify(d)) {
			q->status |= 64; /* DEVICE_NEEDS_RESET */
			q->irq |= 2;
		}
		break;
	case 0x64: q->irq &= ~x; break;
	case 0x70:
		if (!x)
			memset(q, 0, sizeof(*q));
		else
			q->status |= x & 0x8f;
		break;
	default: return false;
	}
	hv_gicv3_set_line(&d->ledger.gic, BLK_IRQ, q->irq != 0);
	return true;
}
