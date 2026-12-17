// SPDX-License-Identifier: GPL-2.0-only
/* Destructive to the temporary test VM only. Run after linux boot dry.
 * Hold the first virtio-blk request across a reset, never write disk data. */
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

static void status(char s[4096])
{
	FILE *f = fopen(HOSTED_SYSFS_PATH "/status", "r");

	assert(f && fgets(s, 4096, f));
	fclose(f);
}

static struct hvi_dma wait_ready(int fd)
{
	struct pollfd p = { fd, POLLIN, 0 };
	struct {
		struct hosted_io_header h;
		unsigned char data[HIO_BLOCK_SIZE];
	} msg;
	struct hvi_state state;

	for (;;) {
		assert(poll(&p, 1, 20000) == 1 && p.revents & POLLIN);
		assert(read(fd, &msg, sizeof(msg)) >= (ssize_t)sizeof(msg.h));
		if (msg.h.type == HIO_TX)
			continue;
		assert(msg.h.type == HIO_VIO_STATE && msg.h.block == HVI_DISK);
		assert(msg.h.len == sizeof(state));
		memcpy(&state, msg.data, sizeof(state));
		if (state.status == HVI_READY && state.kicks) {
			assert(state.ring[0] && state.accepted == ((1ULL << 32) | 32));
			return (struct hvi_dma){
				.slot = HVI_DISK, .generation = msg.h.id,
				.gpa = state.ring[0], .len = 16
			};
		}
	}
}

int main(void)
{
	struct {
		struct hosted_io_header h;
		struct hvi_device cfg;
	} attach = {
		.h = { HIO_VERSION, HIO_VIO_ATTACH, sizeof(struct hvi_device), 0, HVI_DISK },
		.cfg = { .features = (1ULL << 32) | 32, .id = 2, .queues = 1 },
	};
	uint64_t sectors = 32768;
	struct hosted_io_header h = { HIO_VERSION, HIO_RUN, 0, 0, sectors / 8 };
	struct hvi_dma old, test, fresh;
	char s[4096], desc[16];
	int fd, control;

	alarm(60);
	status(s);
	assert(strstr(s, "state=done op=linux-boot-dry rc=0 "));
	assert(sscanf(strstr(s, " seq="), " seq=%llu", &h.id) == 1);
	fd = open(HIO_DEVICE, O_RDWR | O_NONBLOCK);
	assert(fd >= 0);
	memcpy(attach.cfg.config, &sectors, sizeof(sectors));
	assert(write(fd, &attach, sizeof(attach)) == sizeof(attach));
	assert(write(fd, &attach, sizeof(attach)) == -1 && errno == EINVAL);
	assert(write(fd, &h, sizeof(h)) == sizeof(h));
	old = wait_ready(fd);
	old.buffer = (uintptr_t)desc;
	assert(!ioctl(fd, HVI_READ, &old));
	test = old;
	test.gpa += HVI_PAGE - 8;
	assert(ioctl(fd, HVI_READ, &test) == -1 && errno == ERANGE);
	test.gpa = UINT64_MAX - 4095;
	assert(ioctl(fd, HVI_READ, &test) == -1 && errno == ERANGE);
	control = open(HOSTED_SYSFS_PATH "/control", O_WRONLY);
	assert(control >= 0 && write(control, "reset", 5) == 5);
	close(control);
	fresh = wait_ready(fd);
	assert(fresh.generation > old.generation);
	fresh.buffer = (uintptr_t)desc;
	assert(!ioctl(fd, HVI_READ, &fresh));
	assert(ioctl(fd, HVI_READ, &old) == -1 && errno == ESTALE);
	assert(ioctl(fd, HVI_WRITE, &old) == -1 && errno == ESTALE);
	h = (struct hosted_io_header){ HIO_VERSION, HIO_VIO_IRQ, 0, old.generation, HVI_DISK };
	assert(write(fd, &h, sizeof(h)) == -1 && errno == ESTALE);
	close(fd);
	for (int i = 0; i < 300; i++) {
		status(s);
		if (strstr(s, "state=done "))
			break;
		usleep(10000);
	}
	assert(strstr(s, "state=done ") && strstr(s, "exit_reason=stopped "));
	puts("PASS VirtIO duplicate attach, GPA bounds, reset, stale DMA and IRQ, disconnect");
}
