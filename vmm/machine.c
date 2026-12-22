// SPDX-License-Identifier: GPL-2.0-only
/* One VM device loop for VirtIO, the console and optional KGSL exits. */
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include "../abi/kgsl-info.h"
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <sys/stat.h>
#include <unistd.h>

#include "../abi/hosted-io.h"
#include "machine.h"
#include "gpu.h"
#include "foreground.h"
#include "display.h"
#include "buffer.h"
#include "image.h"
#include "net.h"
#include "virtio.h"

struct frame {
	struct hosted_io_header h;
	unsigned char bytes[HIO_CONSOLE_MAX];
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

static int attach_gpu_info(int fd)
{
	const char *enable = getenv("HOSTED_KGSL_INFO");
	struct hk_devinfo d = {0};
	struct hk_getproperty p = { HK_DEVICE_INFO, 0, (uintptr_t)&d, sizeof(d) };
	struct frame f = { .h = { HIO_VERSION, HIO_GPU_INFO, sizeof(struct hosted_gpu_info), 0, 0 } };

	if (!enable || strcmp(enable, "1"))
		return 0;
	int gpu = open("/dev/kgsl-3d0", O_RDWR | O_CLOEXEC | O_NOFOLLOW);
	if (gpu < 0)
		return -1;
	int rc = ioctl(gpu, HK_GETPROPERTY, &p);
	int saved = errno;
	close(gpu);
	if (rc < 0 || d.gmem_sizebytes > UINT32_MAX) {
		errno = rc < 0 ? saved : EOVERFLOW;
		return -1;
	}
	struct hosted_gpu_info info = {
		d.device_id, d.chip_id, d.mmu_enabled, d.gpu_id, d.gmem_sizebytes
	};
	memcpy(f.bytes, &info, sizeof(info));
	return send_frame(fd, &f);
}

static int service(struct vio_bus *bus, struct gpu_backend *gpu, struct frame *f, ssize_t n)
{
	if (n < (ssize_t)sizeof(f->h) || f->h.version != HIO_VERSION ||
	    f->h.len != (size_t)n - sizeof(f->h))
		goto invalid;
	if (f->h.type == HIO_GPU_EXIT) {
		struct hgpu_packet p;

		_Static_assert(sizeof(p) <= HIO_CONSOLE_MAX, "GPU message exceeds frame");
		if (!gpu || f->h.len != sizeof(p) || f->h.slot)
			goto invalid;
		memcpy(&p, f->bytes, sizeof(p));
		p.status = gpu_request(gpu, &p, f->h.id);
		if (p.status && p.status != -EOPNOTSUPP)
			fprintf(stderr, "kgsl: op=%u failed (%d)\n", p.op, p.status);
		memcpy(f->bytes, &p, sizeof(p));
		f->h.type = HIO_GPU_REPLY;
		return send_frame(bus->fd, f);
	}
	if (f->h.type == HIO_VIO_EXIT) {
		if (!vio_service(bus, &f->h, f->bytes))
			return 0;
		return errno == ESTALE || errno == EPIPE ? 0 : -1;
	}
	if (f->h.type == HIO_TX && f->h.len && f->h.len <= HIO_CONSOLE_MAX) {
		if (fwrite(f->bytes, 1, f->h.len, stdout) != f->h.len)
			return -1;
		return fflush(stdout);
	}
invalid:
	errno = EPROTO;
	return -1;
}

static int run(struct vio_bus *bus, struct gpu_backend *gpu, int fd, int disk,
	       unsigned long long sequence, const struct buffer_table *buffers,
	       struct foreground *fg)
{
	struct stat st;
	struct frame msg = { .h = { HIO_VERSION, HIO_RUN, 0, sequence, 0 } };
	struct frame input = { .h = { HIO_VERSION, HIO_RX, 0, 0, 0 } };
	struct pollfd p[3 + HVI_SLOTS] = { {fd, POLLIN, 0}, {STDIN_FILENO, POLLIN, 0} };

	if (fstat(disk, &st))
		return -1;
	if (!S_ISREG(st.st_mode) || st.st_size <= 0 || st.st_size > (1LL << 44)) {
		errno = EINVAL;
		return -1;
	}
	int flags = fcntl(disk, F_GETFL);
	if (flags < 0)
		return -1;
	bus->writable = (flags & O_ACCMODE) == O_RDWR;
	if (bus->writable && (st.st_size % 512 || (flags & O_APPEND))) {
		errno = EINVAL;
		return -1;
	}
	bus->bytes = st.st_size;
	if (image_offset(disk, &bus->bytes, &bus->data_offset)) return -1;
	if (gpu) {
		struct frame attach = { .h = { HIO_VERSION, HIO_GPU_ATTACH, 0, HGPU_VERSION,
					   buffers && buffers->count ? HIO_GPU_DMABUF : 0 } };
		if (send_frame(fd, &attach))
			return -1;
	} else if (attach_gpu_info(fd)) {
		return -1;
	}
	if (vio_attach(bus))
		return -1;
	for (unsigned i = 0; i < HVI_SLOTS; i++)
		p[2 + i] = (struct pollfd){ bus->kick[i], POLLIN, 0 };
	if (send_frame(fd, &msg))
		return -1;
	for (;;) {
		int timeout = input.h.len ? 20 : -1;
		p[2 + HVI_SLOTS] = (struct pollfd){ fg->viewer, POLLIN, 0 };
		int rc = net_poll(bus->net, p, 3 + HVI_SLOTS, timeout);

		if (rc < 0 && errno == EINTR)
			continue;
		if (rc < 0)
			return -1;
		if (p[2 + HVI_SLOTS].revents)
			foreground_event(fg);
		if (p[0].revents & POLLIN) {
			ssize_t n = read(fd, &msg, sizeof(msg));

			if (n < 0 && (errno == EINTR || errno == EAGAIN))
				continue;
			if (n < 0 || (n && service(bus, gpu, &msg, n)))
				return -1;
			if (!n)
				break;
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
	return 0;
}

int machine_run(int fd, int disk, unsigned long long sequence, bool kgsl,
		const struct buffer_table *buffers)
{
	struct vio_bus bus = { .kick = { -1, -1 }, .disk = disk, .fd = fd };
	struct gpu_backend *gpu = NULL;
	int rc, saved;

	if (buffers && buffers->count && !kgsl) {
		errno = EINVAL;
		return -1;
	}
	if (net_create(&bus.net, vio_receive, &bus))
		return -1;
	if (kgsl) {
		gpu = gpu_backend_new(fd, buffers);
		if (!gpu) {
			saved = errno;
			net_close(bus.net);
			errno = saved;
			return -1;
		}
	}
	struct foreground fg;
	pid_t broker;
	int viewer = display_viewer(buffers ? buffers->display : NULL, &broker);
	foreground_init(&fg, gpu, broker, viewer);
	rc = run(&bus, gpu, fd, disk, sequence, buffers, &fg);
	saved = errno;
	foreground_finish(&fg);
	if (gpu_backend_free(gpu) && !rc) {
		saved = ESHUTDOWN;
		rc = -1;
	}
	/* A stopped vCPU does not prove that the consumer has let go of the
	 * final framebuffer. Propagate lost ownership to the foreground owner. */
	if (buffers && display_drain(buffers->display) && !rc) {
		saved = ESHUTDOWN;
		rc = -1;
	}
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
