// SPDX-License-Identifier: GPL-2.0-only
/* Hosted little-endian split rings, no indirect, packed or event-index features. */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <errno.h>
#include <fcntl.h>
#include <sys/eventfd.h>
#include <linux/types.h>
#include "../abi/hosted-abi.h"
#include <linux/virtio_blk.h>
#include <linux/virtio_net.h>
#include <linux/virtio_ring.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include "virtio.h"
#include "net.h"

#define FEATURE(n) (1ULL << (n))
#define QMASK (HVI_SIZE - 1)
#define SEGMENTS 32
#define SEGMENT_BYTES 65536
#define RANGE_SECTORS 2048 /* bound a synchronous operation to 1 MiB */
struct split {
	struct vring_desc desc[HVI_SIZE];
	uint16_t flags, avail, head[HVI_SIZE], used_event;
	_Alignas(HVI_ALIGN) uint16_t used_flags;
	uint16_t used;
	struct vring_used_elem done[HVI_SIZE];
	uint16_t avail_event;
};
_Static_assert(offsetof(struct split, used_flags) == 2320, "split queue alignment");
_Static_assert(sizeof(struct split) <= HVI_PAGE, "split queue page");
_Static_assert(sizeof(struct virtio_net_hdr_v1) == 12, "modern net header");
_Static_assert(sizeof(struct virtio_blk_discard_write_zeroes) == 16, "block range");
_Static_assert(offsetof(struct virtio_blk_config, write_zeroes_may_unmap) + 1 <=
	       sizeof(((struct hvi_device *)0)->config), "block config fits transport");

struct chain {
	struct vring_desc d[HVI_SIZE];
	unsigned int count;
	uint16_t head;
};

static int invalid(void)
{
	errno = EPROTO;
	return -1;
}

static int send_msg(int fd, const void *msg, size_t n)
{
	ssize_t rc;

	do {
		rc = write(fd, msg, n);
	} while (rc < 0 && errno == EINTR);
	if (rc < 0)
		return -1;
	return (size_t)rc == n ? 0 : invalid();
}

static void configure_devices(struct vio_bus *bus)
{
	struct virtio_blk_config disk = {
		.capacity = (bus->bytes + 511) / 512,
		.seg_max = SEGMENTS, .size_max = SEGMENT_BYTES,
	};
	const struct virtio_net_config net = {
		.mac = { 2, 0x48, 0x4c, 0, 0, 1 }, .mtu = NET_MTU,
	};

	bus->cfg[HVI_DISK] = (struct hvi_device){
		.id = 2, .queues = 1, .features = FEATURE(32) |
			(bus->writable ? FEATURE(VIRTIO_BLK_F_FLUSH) : FEATURE(VIRTIO_BLK_F_RO)) |
			FEATURE(VIRTIO_BLK_F_SEG_MAX) |
			FEATURE(VIRTIO_BLK_F_SIZE_MAX),
	};
	if (bus->writable) {
		bus->cfg[HVI_DISK].features |= FEATURE(VIRTIO_BLK_F_DISCARD) |
					      FEATURE(VIRTIO_BLK_F_WRITE_ZEROES);
		disk.max_discard_sectors = disk.max_write_zeroes_sectors = RANGE_SECTORS;
		disk.max_discard_seg = disk.max_write_zeroes_seg = 1;
		disk.discard_sector_alignment = 1;
		disk.write_zeroes_may_unmap = 1;
	}
	memcpy(bus->cfg[HVI_DISK].config, &disk,
	       offsetof(struct virtio_blk_config, write_zeroes_may_unmap) + 1);
	if (bus->net) {
		bus->cfg[HVI_NET] = (struct hvi_device){
			.id = 1, .queues = 2, .features = FEATURE(32) |
				FEATURE(VIRTIO_NET_F_MAC) | FEATURE(VIRTIO_NET_F_MTU),
		};
		memcpy(bus->cfg[HVI_NET].config, &net, offsetof(struct virtio_net_config, mtu) + 2);
	}
}

int vio_attach(struct vio_bus *bus)
{
	configure_devices(bus);
	for (unsigned i = 0; i < HVI_SLOTS; i++) {
		if (!bus->cfg[i].id)
			continue;
		bus->kick[i] = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
		if (bus->kick[i] < 0)
			return -1;
		struct hosted_io_header h = {
			HIO_VERSION, HIO_VIO_ATTACH, 0, bus->kick[i], i
		};
		if (send_msg(bus->fd, &h, sizeof(h)))
			return -1;
	}
	return 0;
}

/* No long-lived guest pointers. Every page access checks the generation. */
static int dma(struct vio_bus *bus, unsigned slot, unsigned long op,
	       uint64_t gpa, void *data, size_t len)
{
	struct hvi_dma x = {
		.slot = slot, .generation = bus->device[slot].generation,
		.gpa = gpa, .buffer = (uintptr_t)data,
	};

	if (len > UINT64_MAX - gpa)
		return invalid();
	while (len) {
		x.len = HVI_PAGE - x.gpa % HVI_PAGE;
		if (x.len > len)
			x.len = len;
		if (ioctl(bus->fd, op, &x))
			return -1;
		x.gpa += x.len;
		x.buffer += x.len;
		len -= x.len;
	}
	return 0;
}

static int decode(const struct split *ring, uint16_t cursor, struct chain *c)
{
	bool seen[HVI_SIZE] = { false };
	unsigned int i = ring->head[cursor & QMASK];

	c->head = i;
	c->count = 0;
	for (;;) {
		const struct vring_desc *d;

		if (i >= HVI_SIZE || seen[i])
			return invalid();
		seen[i] = true;
		d = &ring->desc[i];
		if ((d->flags & ~(VRING_DESC_F_WRITE | VRING_DESC_F_NEXT)) ||
		    d->addr > UINT64_MAX - d->len)
			return invalid();
		c->d[c->count++] = *d;
		if (!(d->flags & VRING_DESC_F_NEXT))
			return 0;
		i = d->next;
	}
}

/* Return a private copy of the next chain. Acquire the producer index before
 * reading descriptors. Reading them in the opposite order loses concurrent kicks. */
static int next(struct vio_bus *bus, unsigned slot, unsigned q, struct chain *c)
{
	struct vio_queue *vq = &bus->device[slot].q[q];
	struct split ring;
	uint16_t end;

	if (dma(bus, slot, HVI_READ, vq->base + offsetof(struct split, avail),
		&end, sizeof(end)))
		return -1;
	if (end == vq->cursor)
		return 0;
	if ((uint16_t)(end - vq->cursor) > HVI_SIZE)
		return invalid();
	if (dma(bus, slot, HVI_READ, vq->base, &ring, offsetof(struct split, used_flags)))
		return -1;
	return decode(&ring, vq->cursor, c) ? -1 : 1;
}

static int complete(struct vio_bus *bus, unsigned slot, unsigned q,
		    const struct chain *c, uint32_t written)
{
	struct vio_device *dev = &bus->device[slot];
	struct vio_queue *vq = &dev->q[q];
	uint16_t idx = vq->cursor + 1;
	struct vring_used_elem elem = { .id = c->head, .len = written };
	struct hosted_io_header irq = { HIO_VERSION, HIO_VIO_IRQ, 0, dev->generation, slot };

	if (dma(bus, slot, HVI_WRITE, vq->base + offsetof(struct split, done) +
		(vq->cursor & QMASK) * sizeof(elem), &elem, sizeof(elem)) ||
	    dma(bus, slot, HVI_WRITE, vq->base + offsetof(struct split, used), &idx, sizeof(idx)))
		return -1;
	vq->cursor = idx;
	bus->completed[slot][q]++;
	/* Always notify. A redundant interrupt is preferable to losing a callback
	 * when the driver reenables it concurrently with used->idx publication. */
	return send_msg(bus->fd, &irq, sizeof(irq));
}

static int disk_transfer(int fd, bool out, uint8_t *buf, size_t len, off_t off)
{
	while (len) {
		ssize_t n = out ? pwrite(fd, buf, len, off) : pread(fd, buf, len, off);

		if (n < 0 && errno == EINTR)
			continue;
		if (n <= 0)
			return -1;
		buf += n;
		off += n;
		len -= n;
	}
	return 0;
}

/* A discard is advisory. WRITE_ZEROES always guarantees zero reads,
 * including on filesystems without sparse hole punching. */
static int disk_range(struct vio_bus *bus, const struct chain *c,
		      const struct virtio_blk_outhdr *hdr, uint8_t *data)
{
	struct virtio_blk_discard_write_zeroes range;
	bool trim = hdr->type == VIRTIO_BLK_T_DISCARD;
	unsigned feature = trim ? VIRTIO_BLK_F_DISCARD : VIRTIO_BLK_F_WRITE_ZEROES;
	uint64_t capacity = bus->bytes / 512;
	size_t pos = 0;

	if (!bus->writable || !(bus->state[HVI_DISK].accepted & FEATURE(feature)))
		return VIRTIO_BLK_S_UNSUPP;
	if (hdr->sector)
		return VIRTIO_BLK_S_IOERR;
	/* The single negotiated 16-byte range may span several descriptors. */
	for (unsigned i = 1; i + 1 < c->count; i++) {
		const struct vring_desc *d = &c->d[i];
		if ((d->flags & VRING_DESC_F_WRITE) || d->len > sizeof(range) - pos)
			return VIRTIO_BLK_S_IOERR;
		if (dma(bus, HVI_DISK, HVI_READ, d->addr, (uint8_t *)&range + pos, d->len))
			return -1;
		pos += d->len;
	}
	if (pos != sizeof(range))
		return VIRTIO_BLK_S_IOERR;
	if (range.flags & ~(trim ? 0U : VIRTIO_BLK_WRITE_ZEROES_FLAG_UNMAP))
		return VIRTIO_BLK_S_UNSUPP;
	if (!range.num_sectors || range.num_sectors > RANGE_SECTORS ||
	    range.sector >= capacity || range.num_sectors > capacity - range.sector)
		return VIRTIO_BLK_S_IOERR;

	off_t off = range.sector * 512;
	size_t len = range.num_sectors * 512;
	if (trim || range.flags) {
		int rc;
		do {
			rc = fallocate(bus->disk, FALLOC_FL_PUNCH_HOLE | FALLOC_FL_KEEP_SIZE, bus->data_offset + off, len);
		} while (rc && errno == EINTR);
		if (!rc)
			return VIRTIO_BLK_S_OK;
		if (errno != EOPNOTSUPP && errno != EINVAL && errno != ENOSYS)
			return VIRTIO_BLK_S_IOERR;
		if (trim)
			return VIRTIO_BLK_S_OK;
	}
	memset(data, 0, SEGMENT_BYTES);
	while (len) {
		size_t n = len > SEGMENT_BYTES ? SEGMENT_BYTES : len;
		if (disk_transfer(bus->disk, true, data, n, bus->data_offset + off))
			return VIRTIO_BLK_S_IOERR;
		off += n;
		len -= n;
	}
	return VIRTIO_BLK_S_OK;
}

static int disk_request(struct vio_bus *bus, const struct chain *c)
{
	struct virtio_blk_outhdr hdr;
	const struct vring_desc *last = &c->d[c->count - 1];
	uint8_t data[SEGMENT_BYTES], status = VIRTIO_BLK_S_OK;
	uint32_t written = 0;
	uint64_t off, total = 0;

	if (c->count < 2 || c->count > SEGMENTS + 2 ||
	    (c->d[0].flags & VRING_DESC_F_WRITE) || c->d[0].len != sizeof(hdr) ||
	    !(last->flags & VRING_DESC_F_WRITE) || last->len != 1)
		return invalid();
	if (dma(bus, HVI_DISK, HVI_READ, c->d[0].addr, &hdr, sizeof(hdr)))
		return -1;
	bool out = hdr.type == VIRTIO_BLK_T_OUT;
	bool flush = bus->state[HVI_DISK].accepted & FEATURE(VIRTIO_BLK_F_FLUSH);

	/* One synchronous queue: all earlier writes precede this barrier. */
	if (hdr.type == VIRTIO_BLK_T_FLUSH && bus->writable && flush) {
		if (c->count != 2 || fdatasync(bus->disk))
			status = VIRTIO_BLK_S_IOERR;
		goto done;
	}
	if (hdr.type == VIRTIO_BLK_T_DISCARD || hdr.type == VIRTIO_BLK_T_WRITE_ZEROES) {
		int rc = disk_range(bus, c, &hdr, data);
		if (rc < 0)
			return -1;
		status = rc;
		if (!status && !flush && fdatasync(bus->disk))
			status = VIRTIO_BLK_S_IOERR;
		if (!status) {
			if (hdr.type == VIRTIO_BLK_T_DISCARD)
				bus->discards++;
			else
				bus->zeroes++;
		}
		goto done;
	}
	if (out && !bus->writable) {
		status = VIRTIO_BLK_S_IOERR;
		goto done;
	}
	if (hdr.type != VIRTIO_BLK_T_IN && !out) {
		status = VIRTIO_BLK_S_UNSUPP;
		goto done;
	}
	for (unsigned i = 1; i + 1 < c->count; i++) {
		if (!!(c->d[i].flags & VRING_DESC_F_WRITE) == out ||
		    c->d[i].len > sizeof(data))
			return invalid();
		total += c->d[i].len;
	}
	if (!total || total % 512 || hdr.sector > (bus->bytes + 511) / 512 ||
	    total > ((bus->bytes + 511) / 512 - hdr.sector) * 512) {
		status = VIRTIO_BLK_S_IOERR;
		goto done;
	}
	off = hdr.sector * 512;
	for (unsigned i = 1; i + 1 < c->count; i++) {
		const struct vring_desc *d = &c->d[i];
		size_t n = d->len;

		if (out && dma(bus, HVI_DISK, HVI_READ, d->addr, data, n))
			return -1;
		if (n > bus->bytes - off)
			n = bus->bytes - off;
		if (disk_transfer(bus->disk, out, data, n, bus->data_offset + off)) {
			status = VIRTIO_BLK_S_IOERR;
			break;
		}
		if (!out) {
			memset(data + n, 0, d->len - n);
			if (dma(bus, HVI_DISK, HVI_WRITE, d->addr, data, d->len))
				return -1;
			written += d->len;
		}
		off += n;
	}
	/* Without negotiated FLUSH the driver assumes write-through. */
	if (out && !flush && fdatasync(bus->disk))
		status = VIRTIO_BLK_S_IOERR;
done:
	if (dma(bus, HVI_DISK, HVI_WRITE, last->addr, &status, 1))
		return -1;
	return complete(bus, HVI_DISK, 0, c, written + 1);
}

static int transmit(struct vio_bus *bus, const struct chain *c)
{
	const unsigned h = sizeof(struct virtio_net_hdr_v1);
	uint8_t frame[sizeof(struct virtio_net_hdr_v1) + NET_FRAME_MAX];
	unsigned n = 0;

	for (unsigned i = 0; i < c->count; i++) {
		const struct vring_desc *d = &c->d[i];

		if ((d->flags & VRING_DESC_F_WRITE) || d->len > sizeof(frame) - n)
			return invalid();
		if (dma(bus, HVI_NET, HVI_READ, d->addr, frame + n, d->len))
			return -1;
		n += d->len;
	}
	if (n < h + 14 || frame[0] || frame[1])
		return invalid();
	if (net_tx(bus->net, bus->device[HVI_NET].generation, frame + h, n - h))
		return -1;
	return complete(bus, HVI_NET, 1, c, 0);
}

int vio_receive(void *opaque, const void *pkt, size_t n)
{
	struct vio_bus *bus = opaque;
	struct chain c;
	uint8_t frame[sizeof(struct virtio_net_hdr_v1) + NET_FRAME_MAX] = { 0 };
	size_t pos = 0;

	if (!bus->device[HVI_NET].ready || n < 14 || n > NET_FRAME_MAX ||
	    next(bus, HVI_NET, 0, &c) != 1)
		return -1;
	memcpy(frame + sizeof(struct virtio_net_hdr_v1), pkt, n);
	n += sizeof(struct virtio_net_hdr_v1);
	for (unsigned i = 0; i < c.count && pos < n; i++) {
		const struct vring_desc *d = &c.d[i];
		unsigned len = d->len > n - pos ? n - pos : d->len;

		if (!(d->flags & VRING_DESC_F_WRITE))
			return invalid();
		if (dma(bus, HVI_NET, HVI_WRITE, d->addr, frame + pos, len))
			return -1;
		pos += len;
	}
	return complete(bus, HVI_NET, 0, &c, pos == n ? n : 0);
}

static long config_access(struct vio_bus *bus, unsigned slot, uint64_t op, uint64_t arg)
{
	struct hvi_device *cfg = &bus->cfg[slot];
	struct hvi_state *s = &bus->state[slot];
	unsigned q = arg % HVI_PAGE;

	switch (op) {
	case HOSTED_VIO_ID:
		return cfg->id;
	case HOSTED_VIO_CONFIG:
		return arg < sizeof(cfg->config) ? cfg->config[arg] : HOSTED_EINVAL;
	case HOSTED_VIO_FEATURES:
		return cfg->features;
	case HOSTED_VIO_ACCEPT:
		if (s->status != 3 || arg & ~cfg->features || !(arg & FEATURE(32)))
			break;
		s->accepted = arg;
		return 0;
	case HOSTED_VIO_STATUS:
		return s->status;
	case HOSTED_VIO_SET_STATUS:
		if (!arg) {
			*s = (struct hvi_state){0};
			return 0;
		}
		if (arg > 255 || (arg & s->status) != s->status)
			break;
		if (!(arg & 128) && arg != s->status &&
		    !((s->status == 0 && arg == 1) ||
		      (s->status == 1 && arg == 3) ||
		      (s->status == 3 && s->accepted && arg == 11) ||
		      (s->status == 11 && arg == HVI_READY)))
			break;
		if (arg == HVI_READY)
			for (unsigned i = 0; i < cfg->queues; i++)
				if (!s->ring[i])
					return HOSTED_EINVAL;
		s->status = arg;
		return 0;
	case HOSTED_VIO_BIND:
		if (s->status != 11 || q >= cfg->queues || s->ring[q] || arg < HVI_PAGE)
			break;
		s->ring[q] = arg - q;
		return 0;
	}
	return HOSTED_EINVAL;
}

int vio_service(struct vio_bus *bus, const struct hosted_io_header *h, const void *payload)
{
	struct hvi_exit x;
	struct {
		struct hosted_io_header h;
		struct hvi_reply r;
	} reply = { .h = { HIO_VERSION, HIO_VIO_REPLY, sizeof(reply.r), h->id, h->slot } };

	if (h->slot >= HVI_SLOTS || !h->id ||
	    h->len != sizeof(x) || !bus->cfg[h->slot].id)
		return invalid();
	memcpy(&x, payload, sizeof(x));
	unsigned slot = h->slot;
	struct vio_device *d = &bus->device[slot];
	if (d->generation != x.generation) {
		*d = (struct vio_device){ .generation = x.generation };
		bus->state[slot] = (struct hvi_state){0};
		if (slot == HVI_NET && net_reset(bus->net, x.generation))
			return -1;
	}
	reply.r.result = config_access(bus, slot, x.op, x.arg);
	reply.r.dma_enabled = bus->state[slot].status == HVI_READY;
	if (send_msg(bus->fd, &reply, sizeof(reply)))
		return -1;
	if (!reply.r.dma_enabled) {
		d->ready = false;
		return 0;
	}
	return d->ready ? 0 : vio_dispatch(bus, slot);
}

int vio_dispatch(struct vio_bus *bus, unsigned slot)
{
	struct hvi_state state = bus->state[slot];
	struct vio_device *d = &bus->device[slot];
	struct chain c;

	if (state.status != HVI_READY)
		return 0;
	if (!d->ready) {
		for (unsigned i = 0; i < bus->cfg[slot].queues; i++)
			d->q[i].base = state.ring[i];
		d->ready = true;
		fprintf(stderr, "virtio-%s ready generation=%llu features=%#llx\n",
			slot ? "net" : "blk", (unsigned long long)d->generation,
			(unsigned long long)state.accepted);
	}
	/* Disk queue 0, net TX queue 1. RX consumes buffers on arrival. */
	for (unsigned i = 0; i < HVI_SIZE; i++) {
		int rc = next(bus, slot, slot == HVI_NET ? 1 : 0, &c);

		if (rc <= 0)
			return rc;
		if (slot ? transmit(bus, &c) : disk_request(bus, &c))
			return -1;
	}
	return 0;
}

void vio_report(struct vio_bus *bus)
{
	fprintf(stderr, "VirtIO ranges discard=%llu write_zeroes=%llu\n",
		(unsigned long long)bus->discards, (unsigned long long)bus->zeroes);
	fprintf(stderr, "VirtIO completed blk=%llu rx=%llu tx=%llu\n",
		(unsigned long long)bus->completed[HVI_DISK][0],
		(unsigned long long)bus->completed[HVI_NET][0],
		(unsigned long long)bus->completed[HVI_NET][1]);
}
