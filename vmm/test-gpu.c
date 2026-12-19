// SPDX-License-Identifier: GPL-2.0-only
/* Unit-test only: no Android device required. A separate test inside the
 * guest checks actual hardware and Vulkan results. */
#define _GNU_SOURCE
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>
#include "gpu.h"
#include "../abi/kgsl-info.h"
#include "../abi/kgsl-native.h"

static int opens, maps, imports, destroys, commands, waits;
static bool coherent = true, mmu = true, timeout;
static char mem[4096];

static int mock_open(const char *path, int flags)
{
	(void)path;
	assert(flags == (O_RDWR | O_CLOEXEC | O_NOFOLLOW));
	opens++;
	return 7;
}

static int mock_close(int fd)
{
	assert(fd == 7);
	opens--;
	return 0;
}

static void *mock_mmap(void *addr, size_t n, int prot, int flags, int fd, off_t off)
{
	assert(!addr && n == sizeof(mem) && prot == (PROT_READ | PROT_WRITE));
	assert(flags == MAP_SHARED && fd == 6 && off == 15 * 4096);
	maps++;
	return mem;
}

static int mock_munmap(void *p, size_t n)
{
	assert(p == mem && n == sizeof(mem));
	maps--;
	return 0;
}

static int mock_ioctl(int fd, unsigned long cmd, void *arg)
{
	assert(fd == 7);
	switch (cmd) {
	case HK_GETPROPERTY: {
		struct hk_getproperty *p = arg;
		assert(p->type == HK_DEVICE_INFO && p->sizebytes == sizeof(struct hk_devinfo));
		struct hk_devinfo *d = (void *)(uintptr_t)p->value;
		d->chip_id = 0x43051401;
		d->mmu_enabled = mmu;
		break;
	}
	case HK_IMPORT: {
		struct hk_import *i = arg;
		assert(i->type == HK_USER_ADDR && i->priv_len == sizeof(mem));
		assert(*(uint64_t *)(uintptr_t)i->priv == (uintptr_t)mem);
		i->id = 9;
		imports++;
		break;
	}
	case HK_INFO: {
		struct hk_info *i = arg;
		assert(i->id == 9);
		i->gpuaddr = 0x4000000000;
		i->size = sizeof(mem);
		i->flags = coherent ? HK_COHERENT | HK_WRITEBACK : 0;
		break;
	}
	case HK_FREE:
		assert(((struct hk_free *)arg)->id == 9);
		imports--;
		break;
	case HK_CREATE:
		((struct hk_create *)arg)->context = 17;
		break;
	case HK_DESTROY:
		assert(((struct hk_destroy *)arg)->context == 17);
		destroys++;
		break;
	case HK_SUBMIT: {
		struct hk_submit *s = arg;
		const struct hk_command *ib = (void *)(uintptr_t)s->cmdlist;
		assert(s->context == 17 && s->numcmds == 1 && s->flags == HK_SUBMIT_IB);
		assert(ib->id == 9 && ib->gpuaddr == 0x4000000ffc && ib->size == 4);
		s->timestamp = ++commands;
		break;
	}
	case HK_WAIT:
		assert(((struct hk_wait *)arg)->context == 17);
		waits++;
		if (timeout) {
			errno = ETIMEDOUT;
			return -1;
		}
		break;
	default:
		assert(!"unexpected ioctl");
	}
	return 0;
}

#define open mock_open
#define close mock_close
#define mmap mock_mmap
#define munmap mock_munmap
#define ioctl mock_ioctl
#include "gpu.c"

int main(void)
{
	mmu = false;
	assert(gpu_probe_device() == -1 && errno == ENODEV && !opens);
	mmu = true;
	assert(!gpu_probe_device() && !opens);
	struct gpu_backend *g = gpu_backend_new(6);
	struct hgpu_packet p = { .op = HGPU_OPEN };

	assert(g && !gpu_request(g, &p, 1));
	unsigned session = p.session;
	assert(session && gpu_request(g, &p, 1) == -EBUSY);
	p = (struct hgpu_packet){ .op = HGPU_ALLOC, .size = 4096 };
	assert(gpu_request(g, &p, 15) == -ESTALE);
	p.session = session;
	p.flags = 1ULL << 34;
	assert(gpu_request(g, &p, 15) == -EOPNOTSUPP);
	p.flags = 0;
	p.size++;
	assert(gpu_request(g, &p, 15) == -EINVAL);
	p.size--;
	assert(gpu_request(g, &p, UINT64_MAX) == -EINVAL);
	coherent = false;
	assert(gpu_request(g, &p, 15) == -EOPNOTSUPP);
	assert(!maps && !imports);
	coherent = true;
	assert(!gpu_request(g, &p, 15) && p.id == 9 && maps == 1 && imports == 1);
	p = (struct hgpu_packet){ .op = HGPU_CREATE, .session = session, .flags = HK_NORMAL_CONTEXT };
	assert(!gpu_request(g, &p, 16) && p.context == 17);
	p = (struct hgpu_packet){ .op = HGPU_SUBMIT, .session = session, .context = 17,
		.count = 1, .ib = {{0x4000000ffc, 9, 8}} };
	assert(gpu_request(g, &p, 17) == -EINVAL);
	p.ib[0].bytes = 4;
	p.ib[0].addr = UINT64_MAX - 3;
	assert(gpu_request(g, &p, 17) == -EINVAL);
	p.ib[0].addr = 0x4000000ffc;
	p.ib[0].id = 10;
	assert(gpu_request(g, &p, 17) == -EINVAL);
	p.ib[0].id = 9;
	p.count = HGPU_MAX_IB + 1;
	assert(gpu_request(g, &p, 17) == -EINVAL && !commands);
	p.count = 1;
	assert(!gpu_request(g, &p, 17) && commands == 1 && waits == 1 && p.timestamp == 1);
	p.op = HGPU_RESET;
	assert(!gpu_request(g, &p, 18) && !opens && !maps && !imports && destroys == 1);
	p = (struct hgpu_packet){ .op = HGPU_OPEN };
	assert(!gpu_request(g, &p, 19) && p.session != session);
	unsigned current = p.session;
	p.session = session;
	p.op = HGPU_FREE;
	assert(gpu_request(g, &p, 20) == -ESTALE);
	p = (struct hgpu_packet){ .op = HGPU_ALLOC, .session = current, .size = 4096 };
	assert(!gpu_request(g, &p, 15));
	p = (struct hgpu_packet){ .op = HGPU_CREATE, .session = current, .flags = HK_NORMAL_CONTEXT };
	assert(!gpu_request(g, &p, 21));
	timeout = true;
	p.op = HGPU_WAIT;
	assert(gpu_request(g, &p, 22) == -ETIMEDOUT && opens == 1);
	p = (struct hgpu_packet){ .op = HGPU_SUBMIT, .session = current, .context = 17,
		.count = 1, .ib = {{0x4000000ffc, 9, 4}} };
	assert(gpu_request(g, &p, 23) == -ESHUTDOWN);
	assert(!maps && !opens && !imports && destroys == 2);
	gpu_backend_free(g);
	assert(!opens);
	puts("PASS GPU imports, context ownership, bounds, completion and VM reset");
}
