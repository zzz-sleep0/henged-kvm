// SPDX-License-Identifier: GPL-2.0-only
/* Destructive to the temporary test VM only. Run after linux boot dry.
 * Hold the first virtio-blk request across a reset, never write disk data. */
#define _GNU_SOURCE
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include "../abi/hosted-io.h"
#include "../abi/hosted-uapi.h"
#include "virtio.c"

static void status(char s[4096])
{
	int fd = open(HIO_DEVICE, O_RDONLY);

	assert(fd >= 0 && !ioctl(fd, HKVM_STATUS, s));
	close(fd);
}

static struct hvi_dma wait_ready(struct vio_bus *bus)
{
	int fd = bus->fd;
	struct pollfd p[] = { {fd, POLLIN, 0}, {bus->kick[0], POLLIN, 0} };
	struct {
		struct hosted_io_header h;
		unsigned char data[HIO_CONSOLE_MAX];
	} msg;
	struct hvi_dma dma = { .slot = HVI_DISK, .len = 16 };

	for (;;) {
		assert(poll(p, 2, 20000) > 0);
		if (p[1].revents & POLLIN) {
			uint64_t count;

			assert(read(p[1].fd, &count, sizeof(count)) == sizeof(count));
			if (dma.gpa)
				return dma;
		}
		if (!(p[0].revents & POLLIN))
			continue;
		assert(read(fd, &msg, sizeof(msg)) >= (ssize_t)sizeof(msg.h));
		if (msg.h.type == HIO_TX)
			continue;
		assert(msg.h.type == HIO_VIO_EXIT && msg.h.slot == HVI_DISK);
		struct hvi_exit x;
		struct {
			struct hosted_io_header h;
			struct hvi_reply r;
		} reply = { .h = msg.h };

		assert(msg.h.len == sizeof(x));
		memcpy(&x, msg.data, sizeof(x));
		if (dma.generation != x.generation) {
			bus->state[0] = (struct hvi_state){0};
			dma.generation = x.generation;
			dma.gpa = 0;
		}
		reply.h.type = HIO_VIO_REPLY;
		reply.h.len = sizeof(reply.r);
		reply.r.result = config_access(bus, 0, x.op, x.arg);
		reply.r.dma_enabled = bus->state[0].status == HVI_READY;
		if (reply.r.dma_enabled)
			dma.gpa = bus->state[0].ring[0];
		assert(write(fd, &reply, sizeof(reply)) == sizeof(reply));
		assert(write(fd, &reply, sizeof(reply)) == -1 && errno == ESTALE);
	}
}

int main(void)
{
	struct vio_bus bus = { .bytes = 32768 * 512 };
	struct hosted_io_header attach = {HIO_VERSION, HIO_VIO_ATTACH, 0, 0, HVI_DISK};
	struct hosted_io_header h = { HIO_VERSION, HIO_RUN, 0, 0, 0 };
	struct hvi_dma old, test, fresh;
	char s[4096], desc[16];
	int fd, control;

	alarm(60);
	status(s);
	assert(strstr(s, "state=done op=linux-boot-dry rc=0 "));
	assert(sscanf(strstr(s, " seq="), " seq=%llu", &h.id) == 1);
	fd = open(HIO_DEVICE, O_RDWR | O_NONBLOCK);
	assert(fd >= 0);
	/* A mismatched VMM or a v1-style capacity must never start the vCPU. */
	h.version = 1;
	assert(write(fd, &h, sizeof(h)) == -1 && errno == EINVAL);
	h.version = HIO_VERSION;
	h.slot = 1;
	assert(write(fd, &h, sizeof(h)) == -1 && errno == EINVAL);
	h.slot = 0;
	bus.fd = fd;
	assert(!vio_attach(&bus));
	attach.id = bus.kick[0];
	assert(write(fd, &attach, sizeof(attach)) == -1 && errno == EINVAL);
	assert(write(fd, &h, sizeof(h)) == sizeof(h));
	old = wait_ready(&bus);
	old.buffer = (uintptr_t)desc;
	assert(!ioctl(fd, HVI_READ, &old));
	test = old;
	test.gpa += HVI_PAGE - 8;
	assert(ioctl(fd, HVI_READ, &test) == -1 && errno == ERANGE);
	test.gpa = UINT64_MAX - 4095;
	assert(ioctl(fd, HVI_READ, &test) == -1 && errno == ERANGE);
	struct hkvm_command cmd = {};
	unsigned long long seq;

	status(s);
	assert(sscanf(strstr(s, " seq="), " seq=%llu", &seq) == 1);
	snprintf(cmd.text, sizeof(cmd.text), HOSTED_CONTROL_PREFIX "%llu reset", seq);
	control = open(HIO_DEVICE, O_WRONLY);
	assert(control >= 0 && !ioctl(control, HKVM_COMMAND, &cmd));
	close(control);
	fresh = wait_ready(&bus);
	assert(fresh.generation > old.generation);
	fresh.buffer = (uintptr_t)desc;
	assert(!ioctl(fd, HVI_READ, &fresh));
	assert(ioctl(fd, HVI_READ, &old) == -1 && errno == ESTALE);
	assert(ioctl(fd, HVI_WRITE, &old) == -1 && errno == ESTALE);
	h = (struct hosted_io_header){ HIO_VERSION, HIO_VIO_IRQ, 0, old.generation, HVI_DISK };
	assert(write(fd, &h, sizeof(h)) == -1 && errno == ESTALE);
	close(bus.kick[0]);
	close(fd);
	for (int i = 0; i < 300; i++) {
		status(s);
		if (strstr(s, "state=done "))
			break;
		usleep(10000);
	}
	assert(strstr(s, "state=done ") && strstr(s, "exit_reason=stopped "));
	puts("PASS eventfd, duplicate reply and attach, GPA bounds, reset, stale DMA and IRQ, disconnect");
}
