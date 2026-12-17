// SPDX-License-Identifier: GPL-2.0-only
/* Hosted little-endian split rings, no indirect, packed or event-index features. */
#include <errno.h>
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

int vio_attach(struct vio_bus *bus)
{
	struct {
		struct hosted_io_header h;
		struct hvi_device cfg;
	} msg = {
		.h = { HIO_VERSION, HIO_VIO_ATTACH, sizeof(msg.cfg), 0, HVI_DISK },
		.cfg = { .id = 2, .queues = 1, .features = FEATURE(32) |
			 FEATURE(VIRTIO_BLK_F_RO) | FEATURE(VIRTIO_BLK_F_SEG_MAX) |
			 FEATURE(VIRTIO_BLK_F_SIZE_MAX) },
	};
	struct virtio_blk_config disk = {
		.capacity = (bus->bytes + 511) / 512,
		.seg_max = SEGMENTS, .size_max = SEGMENT_BYTES,
	};
	const uint8_t mac[] = { 2, 0x48, 0x4c, 0, 0, 1 };

	memcpy(msg.cfg.config, &disk, offsetof(struct virtio_blk_config, seg_max) +
	       sizeof(disk.seg_max));
	if (send_msg(bus->fd, &msg, sizeof(msg)))
		return -1;
	if (!bus->net)
		return 0;
	msg.h.block = HVI_NET;
	msg.cfg = (struct hvi_device){
		.id = 1, .queues = 2, .features = FEATURE(32) | FEATURE(VIRTIO_NET_F_MAC),
	};
	memcpy(msg.cfg.config, mac, sizeof(mac));
	return send_msg(bus->fd, &msg, sizeof(msg));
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
	vq->completed++;
	/* Always notify. A redundant interrupt is preferable to losing a callback
	 * when the driver reenables it concurrently with used->idx publication. */
	return send_msg(bus->fd, &irq, sizeof(irq));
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
	if (hdr.type != VIRTIO_BLK_T_IN) {
		status = VIRTIO_BLK_S_UNSUPP;
		goto done;
	}
	for (unsigned i = 1; i + 1 < c->count; i++) {
		if (!(c->d[i].flags & VRING_DESC_F_WRITE) ||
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
		ssize_t rc;

		if (n > bus->bytes - off)
			n = bus->bytes - off;
		do {
			rc = pread(bus->disk, data, n, off);
		} while (rc < 0 && errno == EINTR);
		if (rc != (ssize_t)n) {
			status = VIRTIO_BLK_S_IOERR;
			break;
		}
		memset(data + n, 0, d->len - n);
		if (dma(bus, HVI_DISK, HVI_WRITE, d->addr, data, d->len))
			return -1;
		written += d->len;
		off += n;
	}
done:
	if (dma(bus, HVI_DISK, HVI_WRITE, last->addr, &status, 1))
		return -1;
	return complete(bus, HVI_DISK, 0, c, written + 1);
}

static int transmit(struct vio_bus *bus, const struct chain *c)
{
	const unsigned h = sizeof(struct virtio_net_hdr_v1);
	uint8_t frame[sizeof(struct virtio_net_hdr_v1) + HIO_NET_MAX];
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
	uint8_t frame[sizeof(struct virtio_net_hdr_v1) + HIO_NET_MAX] = { 0 };
	size_t pos = 0;

	if (!bus->device[HVI_NET].ready || n < 14 || n > HIO_NET_MAX ||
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

int vio_service(struct vio_bus *bus, const struct hosted_io_header *h, const void *payload)
{
	struct hvi_state state;
	struct vio_device *d;
	unsigned slot;
	struct chain c;

	if (!bus->enabled || h->block >= HVI_SLOTS || !h->id ||
	    h->len != sizeof(state) || (h->block == HVI_NET && !bus->net))
		return invalid();
	memcpy(&state, payload, sizeof(state));
	slot = h->block;
	d = &bus->device[slot];
	if (h->id != d->generation) {
		memset(d, 0, sizeof(*d));
		d->generation = h->id;
		if (slot == HVI_NET && net_reset(bus->net, h->id))
			return -1;
	}
	if (state.status != HVI_READY) {
		d->ready = false;
		return 0;
	}
	if (!d->ready) {
		for (unsigned i = 0; i < (slot == HVI_NET ? 2u : 1u); i++) {
			if (!state.ring[i] || state.ring[i] % HVI_PAGE)
				return invalid();
			d->q[i].base = state.ring[i];
		}
		d->ready = true;
		fprintf(stderr, "virtio-%s ready generation=%llu features=%#llx\n",
			slot ? "net" : "blk", (unsigned long long)h->id,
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
	if (bus->enabled)
		fprintf(stderr, "VirtIO completed blk=%llu rx=%llu tx=%llu\n",
			(unsigned long long)bus->device[0].q[0].completed,
			(unsigned long long)bus->device[1].q[0].completed,
			(unsigned long long)bus->device[1].q[1].completed);
}
