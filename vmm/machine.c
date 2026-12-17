// SPDX-License-Identifier: GPL-2.0-only
/* Single-vCPU device loop. No guest physical addresses cross this interface. */
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "../abi/hosted-io.h"
#include "machine.h"
#include "net.h"
#include "virtio.h"
#include <stdlib.h>

struct frame {
	struct hosted_io_header h;
	unsigned char bytes[HIO_BLOCK_SIZE];
};

static int send_frame(int fd, const struct frame *f)
{
	size_t size = sizeof(f->h) + f->h.len;
	ssize_t n;

	do {
		n = write(fd, f, size);
	} while (n < 0 && errno == EINTR);
	if (n == (ssize_t)size)
		return 0;
	if (n >= 0)
		errno = EPROTO;
	return -1;
}

static int read_disk(int disk, off_t size, struct frame *f)
{
	uint64_t offset;
	size_t need;
	ssize_t n;

	if (f->h.block >= ((uint64_t)size + HIO_BLOCK_SIZE - 1) / HIO_BLOCK_SIZE)
		return -1;
	offset = f->h.block * HIO_BLOCK_SIZE;
	need = size - offset;
	if (need > HIO_BLOCK_SIZE)
		need = HIO_BLOCK_SIZE;
	do {
		n = pread(disk, f->bytes, need, offset);
	} while (n < 0 && errno == EINTR);
	if (n != (ssize_t)need)
		return -1;
	memset(f->bytes + need, 0, HIO_BLOCK_SIZE - need);
	return 0;
}

static int service(struct vio_bus *bus, int fd, int disk, off_t size, struct frame *f, ssize_t n)
{
	if (n < (ssize_t)sizeof(f->h) || f->h.version != HIO_VERSION ||
	    f->h.len != (size_t)n - sizeof(f->h))
		goto invalid;
	if (f->h.type == HIO_VIO_EXIT) {
		if (!vio_service(bus, &f->h, f->bytes))
			return 0;
		return errno == ESTALE || errno == EPIPE ? 0 : -1;
	}
	if (f->h.type == HIO_NET_RESET && !f->h.len && !f->h.block)
		return net_reset(bus->net, f->h.id);
	if (f->h.type == HIO_NET_TX && !f->h.block)
		return net_tx(bus->net, f->h.id, f->bytes, f->h.len);
	if (f->h.type == HIO_TX && f->h.len && f->h.len <= HIO_CONSOLE_MAX) {
		if (fwrite(f->bytes, 1, f->h.len, stdout) != f->h.len)
			return -1;
		return fflush(stdout);
	}
	if (f->h.type != HIO_READ || f->h.len || !f->h.id)
		goto invalid;
	if (read_disk(disk, size, f)) {
		f->h.type = HIO_ERROR;
	} else {
		f->h.type = HIO_DATA;
		f->h.len = HIO_BLOCK_SIZE;
	}
	/* A reset or stop can cancel an already delivered request. */
	if (send_frame(fd, f) && errno != ESTALE && errno != EPIPE)
		return -1;
	return 0;
invalid:
	errno = EPROTO;
	return -1;
}

static int run(struct vio_bus *bus, int fd, int disk, unsigned long long sequence)
{
	struct stat st;
	struct frame msg = { .h = { HIO_VERSION, HIO_RUN, 0, sequence, 0 } };
	struct frame input = { .h = { HIO_VERSION, HIO_RX, 0, 0, 0 } };
	struct pollfd p[2 + HVI_SLOTS] = { {fd, POLLIN, 0}, {STDIN_FILENO, POLLIN, 0} };
	unsigned long long requests = 0;

	if (fstat(disk, &st))
		return -1;
	if (!S_ISREG(st.st_mode) || st.st_size <= 0 || st.st_size > (1LL << 44)) {
		errno = EINVAL;
		return -1;
	}
	int flags = fcntl(disk, F_GETFL);
	if (flags < 0)
		return -1;
	bus->writable = bus->enabled && (flags & O_ACCMODE) == O_RDWR;
	if (bus->writable && (st.st_size % 512 || (flags & O_APPEND))) {
		errno = EINVAL;
		return -1;
	}
	bus->bytes = st.st_size;
	if (bus->enabled && vio_attach(bus))
		return -1;
	for (unsigned i = 0; i < HVI_SLOTS; i++)
		p[2 + i] = (struct pollfd){ bus->kick[i], POLLIN, 0 };
	msg.h.block = (st.st_size + HIO_BLOCK_SIZE - 1) / HIO_BLOCK_SIZE;
	if (send_frame(fd, &msg))
		return -1;
	for (;;) {
		int rc = net_poll(bus->net, p, 2 + HVI_SLOTS, input.h.len ? 20 : -1);

		if (rc < 0 && errno == EINTR)
			continue;
		if (rc < 0)
			return -1;
		if (p[0].revents & POLLIN) {
			ssize_t n = read(fd, &msg, sizeof(msg));

			if (n < 0 && (errno == EINTR || errno == EAGAIN))
				continue;
			if (n < 0 || (n && service(bus, fd, disk, st.st_size, &msg, n)))
				return -1;
			if (!n)
				break;
			requests += msg.h.type == HIO_DATA || msg.h.type == HIO_ERROR;
		} else if (p[0].revents & POLLHUP) {
			break;
		} else if (p[0].revents & (POLLERR | POLLNVAL)) {
			errno = EIO;
			return -1;
		}
		for (unsigned i = 0; i < HVI_SLOTS; i++) {
			uint64_t kicks;

			if (!(p[2 + i].revents & POLLIN))
				continue;
			if (read(bus->kick[i], &kicks, sizeof(kicks)) != sizeof(kicks)) {
				if (errno == EINTR || errno == EAGAIN)
					continue;
				return -1;
			}
			if (vio_dispatch(bus, i) && errno != ESTALE && errno != EPIPE)
				return -1;
		}
		if (p[1].revents) {
			ssize_t n = read(STDIN_FILENO, input.bytes, HIO_CONSOLE_MAX);

			if (n < 0 && (errno == EINTR || errno == EAGAIN))
				continue;
			if (n < 0)
				return -1;
			p[1].fd = -1;
			input.h.len = n;
		}
		if (input.h.len) {
			if (send_frame(fd, &input)) {
				if (errno == EAGAIN)
					continue;
				if (errno == EPIPE)
					break;
				return -1;
			}
			input.h.len = 0;
			p[1].fd = STDIN_FILENO;
		}
	}
	fprintf(stderr, "Hosted vCPU returned, disk requests=%llu\n", requests);
	return 0;
}

int machine_run(int fd, int disk, unsigned long long sequence)
{
	const char *mode = getenv("HOSTED_VIRTIO");
	struct vio_bus bus = { .kick = { -1, -1 }, .disk = disk, .fd = fd,
			       .enabled = mode && !strcmp(mode, "1") };
	int rc, saved;

	if (net_create(&bus.net, fd, bus.enabled ? vio_receive : NULL, &bus))
		return -1;
	rc = run(&bus, fd, disk, sequence);
	saved = errno;
	if (bus.writable && fdatasync(disk)) {
		saved = errno;
		rc = -1;
	}
	for (unsigned i = 0; i < HVI_SLOTS; i++)
		if (bus.kick[i] >= 0)
			close(bus.kick[i]);
	vio_report(&bus);
	net_close(bus.net);
	errno = saved;
	return rc;
}
