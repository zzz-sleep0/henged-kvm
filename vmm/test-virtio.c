// SPDX-License-Identifier: GPL-2.0-only
#define _GNU_SOURCE
#include <assert.h>
#include <stdarg.h>
#include <sys/socket.h>
#include <stdlib.h>
#include "virtio.c"

static _Alignas(4096) unsigned char ram[8 * HVI_PAGE];
static uint64_t generation = 1;

static unsigned sync_count;
static bool fail_sync;
static int punch_errno;
static unsigned punches;

int __real_fallocate(int, int, off_t, off_t);
int __wrap_fallocate(int fd, int mode, off_t off, off_t len)
{
	assert(mode == (FALLOC_FL_PUNCH_HOLE | FALLOC_FL_KEEP_SIZE));
	punches++;
	if (punch_errno) {
		errno = punch_errno;
		return -1;
	}
	return __real_fallocate(fd, mode, off, len);
}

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

/* Submit via the split ring, with a range split across descriptors and pages. */
static int submit_range(struct vio_bus *bus, int fd, uint32_t op,
			uint64_t sector, uint32_t count, uint32_t flags, unsigned len)
{
	struct split *ring = (void *)(ram + HVI_PAGE);
	struct virtio_blk_outhdr hdr = { .type = op };
	struct virtio_blk_discard_write_zeroes range = {sector, count, flags};
	unsigned at = ring->avail & QMASK;
	memcpy(ram + 8192, &hdr, sizeof(hdr));
	memcpy(ram + 12286, &range, 8);
	memcpy(ram + 14000, (char *)&range + 8, 8);
	ram[15000] = 0xff;
	ring->desc[0] = (struct vring_desc){8192, sizeof(hdr), VRING_DESC_F_NEXT, 1};
	ring->desc[1] = (struct vring_desc){12286, 8, VRING_DESC_F_NEXT, 2};
	ring->desc[2] = (struct vring_desc){14000, len - 8, VRING_DESC_F_NEXT, 3};
	ring->desc[3] = (struct vring_desc){15000, 1, VRING_DESC_F_WRITE, 0};
	ring->avail++;
	assert(!vio_dispatch(bus, HVI_DISK));
	irq(fd, HVI_DISK);
	assert(ring->used == ring->avail && ring->done[at].len == 1);
	return ram[15000];
}

static void check_ranges(void)
{
	const uint64_t trim = FEATURE(VIRTIO_BLK_F_DISCARD);
	const uint64_t zero = FEATURE(VIRTIO_BLK_F_WRITE_ZEROES);
	const uint32_t d = VIRTIO_BLK_T_DISCARD, z = VIRTIO_BLK_T_WRITE_ZEROES;
	struct virtio_blk_config cfg = {0};
	uint8_t fill[12288], readback[sizeof(fill)];
	int pair[2];
	FILE *disk = tmpfile();
	assert(disk && !socketpair(AF_UNIX, SOCK_SEQPACKET, 0, pair));
	struct vio_bus bus = { .disk = fileno(disk), .fd = pair[0], .bytes = sizeof(fill), .data_offset = 65536 };
	struct hvi_state *s = &bus.state[HVI_DISK];
	memset(ram, 0, sizeof(ram));
	memset(fill, 0xa5, sizeof(fill));
	assert(pwrite(bus.disk, fill, sizeof(fill), bus.data_offset) == sizeof(fill));
	bus.device[0].generation = generation;
	*s = (struct hvi_state){ .ring = {HVI_PAGE}, .status = HVI_READY };
	configure_devices(&bus);
	assert(!(bus.cfg[0].features & (trim | zero)));
	assert(submit_range(&bus, pair[1], d, 8, 8, 0, 16) == VIRTIO_BLK_S_UNSUPP);
	bus.writable = true;
	configure_devices(&bus);
	assert((bus.cfg[0].features & (trim | zero)) == (trim | zero));
	memcpy(&cfg, bus.cfg[0].config, sizeof(bus.cfg[0].config));
	assert(cfg.max_discard_sectors == RANGE_SECTORS && cfg.max_discard_seg == 1);
	assert(cfg.max_write_zeroes_sectors == RANGE_SECTORS && cfg.max_write_zeroes_seg == 1);
	assert(cfg.discard_sector_alignment == 1 && cfg.write_zeroes_may_unmap == 1);
	assert(submit_range(&bus, pair[1], z, 8, 8, 0, 16) == VIRTIO_BLK_S_UNSUPP);
	s->accepted = trim | zero;
	assert(submit_range(&bus, pair[1], d, 8, 8, 1, 16) == VIRTIO_BLK_S_UNSUPP);
	assert(submit_range(&bus, pair[1], z, 8, 8, 2, 16) == VIRTIO_BLK_S_UNSUPP);
	assert(submit_range(&bus, pair[1], z, 8, 0, 0, 16) == VIRTIO_BLK_S_IOERR);
	assert(submit_range(&bus, pair[1], d, UINT64_MAX, 8, 0, 16) == VIRTIO_BLK_S_IOERR);
	assert(submit_range(&bus, pair[1], z, 23, 2, 0, 16) == VIRTIO_BLK_S_IOERR);
	assert(submit_range(&bus, pair[1], d, 8, 8, 0, 15) == VIRTIO_BLK_S_IOERR);
	assert(submit_range(&bus, pair[1], d, 8, 8, 0, 32) == VIRTIO_BLK_S_IOERR);
	assert(!punches && !sync_count);
	assert(pread(bus.disk, readback, sizeof(fill), bus.data_offset) == sizeof(fill));
	assert(!memcmp(readback, fill, sizeof(fill)));

	assert(!submit_range(&bus, pair[1], d, 8, 8, 0, 16));
	assert(punches == 1 && sync_count == 1 && bus.discards == 1);
	assert(pread(bus.disk, readback, sizeof(fill), bus.data_offset) == sizeof(fill));
	assert(!memcmp(readback, fill, 4096) && !memcmp(readback + 8192, fill, 4096));
	punch_errno = EOPNOTSUPP;
	assert(!submit_range(&bus, pair[1], d, 8, 8, 0, 16));
	assert(pwrite(bus.disk, fill, sizeof(fill), bus.data_offset) == sizeof(fill));
	assert(!submit_range(&bus, pair[1], z, 8, 8, 1, 16));
	assert(punches == 3 && sync_count == 3 && bus.zeroes == 1);
	memset(fill + 4096, 0, 4096);
	assert(pread(bus.disk, readback, sizeof(fill), bus.data_offset) == sizeof(fill));
	assert(!memcmp(readback, fill, sizeof(fill)));
	punch_errno = EIO;
	assert(submit_range(&bus, pair[1], d, 0, 8, 0, 16) == VIRTIO_BLK_S_IOERR);
	assert(submit_range(&bus, pair[1], z, 0, 8, 1, 16) == VIRTIO_BLK_S_IOERR);
	s->accepted |= FEATURE(VIRTIO_BLK_F_FLUSH);
	assert(!submit_range(&bus, pair[1], z, 23, 1, 0, 16));
	assert(punches == 5 && sync_count == 3);
	memset(fill + sizeof(fill) - 512, 0, 512);
	assert(pread(bus.disk, readback, sizeof(fill), bus.data_offset) == sizeof(fill));
	assert(!memcmp(readback, fill, sizeof(fill)));
	assert(lseek(bus.disk, 0, SEEK_END) == (off_t)sizeof(fill) + (off_t)bus.data_offset);
	punch_errno = 0;
	s->accepted = zero;
	fail_sync = true;
	assert(submit_range(&bus, pair[1], z, 0, 1, 0, 16) == VIRTIO_BLK_S_IOERR);
	fail_sync = false;
	sync_count = 0;
	fclose(disk);
	close(pair[0]);
	close(pair[1]);
	memset(ram, 0, sizeof(ram));
	puts("PASS split DISCARD and WRITE_ZEROES, range bounds, flags, sync and sparse fallback");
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
	configure_devices(bus);
	assert(bus->cfg[HVI_NET].features & FEATURE(VIRTIO_NET_F_MTU));
	struct virtio_net_config config;
	memcpy(&config, bus->cfg[HVI_NET].config, sizeof(config));
	assert(config.mtu == NET_MTU && config.mac[0] == 2 && config.mac[5] == 1);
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
	check_ranges();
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
	assert(ram[13000] == VIRTIO_BLK_S_IOERR);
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
	uint64_t completed = bus.completed[HVI_DISK][0];
	assert(completed == ring->used);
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
	assert(bus.completed[HVI_DISK][0] == completed + 1);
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
