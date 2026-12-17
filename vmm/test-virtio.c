// SPDX-License-Identifier: GPL-2.0-only
#include <assert.h>
#include <stdarg.h>
#include <sys/socket.h>
#include <stdlib.h>
#include "virtio.c"

static _Alignas(4096) unsigned char ram[8 * HVI_PAGE];
static uint64_t generation = 1;

static unsigned sync_count;
static bool fail_sync;

int __real_fdatasync(int fd);
int __wrap_fdatasync(int fd)
{
	sync_count++;
	if (fail_sync) {
		errno = EIO;
		return -1;
	}
	return __real_fdatasync(fd);
}

/* Same single-page contract as the backend. */
int __wrap_ioctl(int fd, unsigned long cmd, ...)
{
	va_list args;
	struct hvi_dma *x;
	void *p;

	(void)fd;
	va_start(args, cmd);
	x = va_arg(args, struct hvi_dma *);
	va_end(args);
	assert(x->len && x->len <= HVI_PAGE - x->gpa % HVI_PAGE);
	if (x->generation != generation) {
		errno = ESTALE;
		return -1;
	}
	if (x->gpa > sizeof(ram) - x->len) {
		errno = ERANGE;
		return -1;
	}
	p = (void *)(uintptr_t)x->buffer;
	if (cmd == HVI_READ)
		memcpy(p, ram + x->gpa, x->len);
	else {
		assert(cmd == HVI_WRITE);
		memcpy(ram + x->gpa, p, x->len);
	}
	return 0;
}

static void irq(int fd, unsigned slot)
{
	struct hosted_io_header h;

	assert(read(fd, &h, sizeof(h)) == sizeof(h));
	assert(h.type == HIO_VIO_IRQ && h.slot == slot && h.id == generation);
}

#ifdef HOSTED_SLIRP
static void check_arp(struct vio_bus *bus, int fd)
{
	static const unsigned char arp[60] = {
		255,255,255,255,255,255, 2,72,76,0,0,1, 8,6,
		0,1,8,0,6,4,0,1, 2,72,76,0,0,1, 10,0,2,15,
		0,0,0,0,0,0, 10,0,2,2,
	};
	bus->state[HVI_NET] = (struct hvi_state){
		.ring = { 4096, 8192 }, .status = HVI_READY,
	};
	bus->cfg[HVI_NET].queues = 2;
	struct split *rx = (void *)(ram + 4096);
	struct split *tx = (void *)(ram + 8192);

	memset(ram, 0, sizeof(ram));
	memset(&bus->device[HVI_NET], 0, sizeof(struct vio_device));
	setenv("HOSTED_DNS", "1.1.1.1", 1);
	assert(!net_create(&bus->net, vio_receive, bus));
	rx->desc[0] = (struct vring_desc){ 12288, 1600, VRING_DESC_F_WRITE, 0 };
	rx->avail = 1;
	tx->desc[0] = (struct vring_desc){ 16384, 12, VRING_DESC_F_NEXT, 1 };
	tx->desc[1] = (struct vring_desc){ 20480, sizeof(arp), 0, 0 };
	memcpy(ram + 20480, arp, sizeof(arp));
	tx->avail = 1;
	bus->device[HVI_NET].generation = generation;
	assert(!net_reset(bus->net, generation));
	assert(!vio_dispatch(bus, HVI_NET));
	irq(fd, HVI_NET);
	irq(fd, HVI_NET);
	assert(tx->used == 1 && !tx->done[0].len && rx->used == 1);
	assert(rx->done[0].len >= 12 + 42);
	assert(!memcmp(ram + 12288 + 12, arp + 6, 6));
	assert(ram[12288 + 12 + 21] == 2);
	net_close(bus->net);
	puts("PASS virtio-net split TX through libslirp into split RX");
}
#endif

int main(void)
{
	struct vio_bus bus = { .bytes = 3 };
	bus.state[HVI_DISK] = (struct hvi_state){ .ring = { HVI_PAGE }, .status = HVI_READY };
	bus.cfg[HVI_DISK].queues = 1;
	bus.device[HVI_DISK].generation = generation;
	struct split *ring = (void *)(ram + HVI_PAGE);
	struct chain chain;
	int pair[2];
	FILE *disk = tmpfile();

	alarm(5);
	assert(disk && !socketpair(AF_UNIX, SOCK_SEQPACKET, 0, pair));
	bus.fd = pair[0];
	bus.disk = fileno(disk);
	assert(pwrite(bus.disk, "ABC", 3, 0) == 3);
	memset(ram + 12100, 0xff, 512);
	ring->desc[0] = (struct vring_desc){ 8192, 16, VRING_DESC_F_NEXT, 1 };
	ring->desc[1] = (struct vring_desc){ 12100, 512, VRING_DESC_F_NEXT | VRING_DESC_F_WRITE, 2 };
	ring->desc[2] = (struct vring_desc){ 13000, 1, VRING_DESC_F_WRITE, 0 };
	ring->avail = 1;
	ram[13000] = 255;
	assert(!vio_dispatch(&bus, HVI_DISK));
	irq(pair[1], HVI_DISK);
	assert(!memcmp(ram + 12100, "ABC", 3) && !ram[13000]);
	for (unsigned i = 3; i < 512; i++)
		assert(!ram[12100 + i]);
	assert(ring->used == 1 && ring->done[0].len == 513);
	assert(!vio_dispatch(&bus, HVI_DISK) && ring->used == 1);
	ring->desc[0].next = 0;
	assert(decode(ring, 0, &chain) < 0);
	ring->desc[0].next = HVI_SIZE;
	assert(decode(ring, 0, &chain) < 0);
	ring->desc[0].next = 1;
	ring->desc[1].addr = UINT64_MAX;
	assert(decode(ring, 0, &chain) < 0);
	ring->desc[1].addr = 12100;
	ring->avail = 2;
	ram[8192] = VIRTIO_BLK_T_OUT;
	assert(!vio_dispatch(&bus, HVI_DISK));
	irq(pair[1], HVI_DISK);
	assert(ram[13000] == VIRTIO_BLK_S_UNSUPP);
	ring->avail = 3;
	ram[8192] = VIRTIO_BLK_T_IN;
	ram[8200] = 1;
	assert(!vio_dispatch(&bus, HVI_DISK));
	irq(pair[1], HVI_DISK);
	assert(ram[13000] == VIRTIO_BLK_S_IOERR);
	ring->avail += HVI_SIZE + 1;
	assert(vio_dispatch(&bus, HVI_DISK) < 0 && errno == EPROTO);
	assert(!ftruncate(bus.disk, 512));
	bus.bytes = 512;
	bus.writable = true;
	ram[8192] = VIRTIO_BLK_T_OUT;
	ring->desc[1].flags = VRING_DESC_F_NEXT;
	memcpy(ram + 12100, "persistent", 10);
	ring->avail = 4;
	assert(!vio_dispatch(&bus, HVI_DISK));
	irq(pair[1], HVI_DISK);
	assert(ram[13000] == VIRTIO_BLK_S_IOERR && lseek(bus.disk, 0, SEEK_END) == 512);
	ram[8200] = 0;
	ring->avail++;
	assert(!vio_dispatch(&bus, HVI_DISK));
	irq(pair[1], HVI_DISK);
	assert(!ram[13000] && sync_count == 1 && ring->done[4].len == 1);
	bus.state[HVI_DISK].accepted = FEATURE(VIRTIO_BLK_F_FLUSH);
	ring->avail++;
	assert(!vio_dispatch(&bus, HVI_DISK));
	irq(pair[1], HVI_DISK);
	assert(!ram[13000] && sync_count == 1);
	ram[8192] = VIRTIO_BLK_T_FLUSH;
	ring->desc[0].next = 2;
	ring->avail++;
	assert(!vio_dispatch(&bus, HVI_DISK));
	irq(pair[1], HVI_DISK);
	assert(!ram[13000] && sync_count == 2);
	fail_sync = true;
	ring->avail++;
	assert(!vio_dispatch(&bus, HVI_DISK));
	irq(pair[1], HVI_DISK);
	assert(ram[13000] == VIRTIO_BLK_S_IOERR && sync_count == 3);
	fail_sync = false;
	ring->desc[0].next = 1;
	ring->desc[1].flags |= VRING_DESC_F_WRITE;
	ram[8192] = VIRTIO_BLK_T_IN;
	memset(ram + 12100, 0, 512);
	ring->avail++;
	assert(!vio_dispatch(&bus, HVI_DISK));
	irq(pair[1], HVI_DISK);
	assert(!ram[13000] && !memcmp(ram + 12100, "persistent", 10));
	ram[8200] = 1;
	generation++;
	assert(vio_dispatch(&bus, HVI_DISK) < 0 && errno == ESTALE);
	bus.device[0] = (struct vio_device){ .generation = generation };
	ring->avail = ring->used = 0;
	assert(!vio_dispatch(&bus, HVI_DISK));
	assert(bus.device[0].q[0].cursor == 0);
	bus.device[0].q[0].cursor = UINT16_MAX;
	assert(!vio_dispatch(&bus, HVI_DISK));
	irq(pair[1], HVI_DISK);
	assert(!ring->used && ring->done[QMASK].len == 1);
	bus.device[1].generation = generation;
	bus.device[1].ready = true;
	bus.device[1].q[0].base = 4 * HVI_PAGE;
	ring = (void *)(ram + 4 * HVI_PAGE);
	ring->desc[0] = (struct vring_desc){ 20480, 12, VRING_DESC_F_WRITE | VRING_DESC_F_NEXT, 1 };
	ring->desc[1] = (struct vring_desc){ 24576, 1500, VRING_DESC_F_WRITE, 0 };
	ring->avail = 1;
	assert(!vio_receive(&bus, "0123456789abcdef", 16));
	irq(pair[1], HVI_NET);
	assert(!memcmp(ram + 24576, "0123456789abcdef", 16));
	assert(ring->done[0].len == 28);
	assert(vio_receive(&bus, "0123456789abcdef", 16) < 0);
#ifdef HOSTED_SLIRP
	check_arp(&bus, pair[1]);
#endif
	puts("PASS split rings, bounds, cycles, reset, index wrap, partial sector, RO/RW disks, write-through, FLUSH errors and network RX");
}
