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
#include "buffer.h"
#include "../abi/kgsl-info.h"
#include "../abi/kgsl-native.h"

enum { MOCK_GPU = 60000 };
static int opens, maps, imports, destroys, commands, waits, flushes;
static bool bad_info;
static unsigned expect_ibs = 1;
static bool coherent = true, mmu = true, timeout;
static char mem[4096];

static int mock_open(const char *path, int flags)
{
	(void)path;
	assert(flags == (O_RDWR | O_CLOEXEC | O_NOFOLLOW));
	opens++;
	return MOCK_GPU;
}

static int mock_close(int fd)
{
	if (fd != MOCK_GPU)
		return close(fd);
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
	assert(fd == MOCK_GPU);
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
		if (i->type == HK_DMABUF) {
			assert(i->priv_len == sizeof(struct hk_import_dmabuf));
			assert(((struct hk_import_dmabuf *)(uintptr_t)i->priv)->fd == 51);
			assert(i->flags == (16u << 16));
			i->id = 12;
			imports++;
			break;
		}
		assert(i->type == HK_USER_ADDR && i->priv_len == sizeof(mem));
		assert(*(uint64_t *)(uintptr_t)i->priv == (uintptr_t)mem);
		i->id = 9;
		imports++;
		break;
	}
	case HK_INFO: {
		struct hk_info *i = arg;
		assert(i->id == 9 || i->id == 12);
		i->gpuaddr = 0x4000000000;
		i->size = bad_info ? 0 : sizeof(mem);
		i->flags = coherent && i->id == 9 ? HK_COHERENT | HK_WRITEBACK : 0;
		break;
	}
	case HK_OBJ_SYNC: {
		struct hk_obj_sync *sync = arg;
		struct hk_sync_obj *obj = (void *)(uintptr_t)sync->objs;
		assert(sync->count == 1 && sync->obj_len == sizeof(*obj));
		assert(obj->op == HK_CACHE_FLUSH && !obj->offset &&
		       obj->length == sizeof(mem) && obj->id == 12);
		flushes++;
		break;
	}
	case HK_FREE:
		assert(((struct hk_free *)arg)->id == 9 || ((struct hk_free *)arg)->id == 12);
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
		assert(s->context == 17 && s->numcmds == expect_ibs && s->flags == HK_SUBMIT_IB);
		for (unsigned i = 0; i < expect_ibs; i++)
			assert(ib[i].id == 9 && ib[i].gpuaddr == 0x4000000ffc && ib[i].size == 4);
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

#ifdef HOSTED_GRALLOC
#include "../abi/hosted-display.h"

static int attach_test_display(struct buffer_table *t)
{
	int pair[2];
	struct hd_message hello = { .version = HD_VERSION, .type = HD_HELLO,
		.count = 3, .width = 32, .height = 32, .pitch = 128 };
	t->count = hello.count;
	for (unsigned i = 0; i < t->count; i++) {
		t->slots[i].fd = 51 + i;
		t->slots[i].size = sizeof(mem);
	}
	assert(!socketpair(AF_UNIX, SOCK_SEQPACKET, 0, pair));
	assert(send(pair[0], &hello, sizeof(hello), 0) == sizeof(hello));
	assert(!display_pool(t, pair[1], 0));
	return pair[0];
}

static void test_flip(struct gpu_backend *g, int peer, uint64_t prev, uint64_t next)
{
	struct hgpu_packet p = { .op = HGPU_DISPLAY_FLIP, .addr = prev, .value = next };
	assert(!gpu_request(g, &p, 0));
	struct hd_message m;
	assert(recv(peer, &m, sizeof(m), 0) == sizeof(m));
	assert(m.serial == p.value && m.token == next && m.type == HD_PRESENT);
	m.type = HD_LATCH;
	assert(send(peer, &m, sizeof(m), 0) == sizeof(m));
	if (prev) {
		m.type = HD_RELEASE;
		m.serial--;
		m.token = prev;
		assert(send(peer, &m, sizeof(m), 0) == sizeof(m));
	}
	p.op = HGPU_DISPLAY_STATUS;
	p.addr = 0;
	assert(!gpu_request(g, &p, 0) && p.flags == HGPU_DISPLAY_READY);
}

static void reuse_test(struct gpu_backend *g, struct buffer_table *table)
{
	unsigned count = table->count;
	int peer = attach_test_display(table);
	uint64_t a = slot_token(g, 0), b = slot_token(g, 1);
	uint64_t order[] = {0, a, b, a, 0};
	for (unsigned i = 1; i < 5; i++) {
		test_flip(g, peer, order[i - 1], order[i]);
		assert(find_bo(g, 12)->token == a && find_bo(g, 12)->mapping == 1);
	}
	close(peer);
	display_close(table->display);
	table->display = NULL;
	table->count = count;
}

static void worker_test(void)
{
	struct buffer_table table = { .app_uid = 10000 };
	int peer = attach_test_display(&table);
	struct gpu_backend *g = gpu_backend_new(6, &table);
	struct hgpu_packet p;
	unsigned ids[GPU_WORKERS];
	for (unsigned i = 0; i < GPU_WORKERS; i++) {
		p = (struct hgpu_packet){ .op = HGPU_OPEN };
		assert(!gpu_request(g, &p, 1));
		ids[i] = p.session;
		assert(ids[i] && (!i || ids[i] > ids[i - 1]));
		/* The mock KGSL driver gives every process overlapping BO and
		 * context IDs. Each client must retain its own namespace. */
		p = (struct hgpu_packet){ .op = HGPU_ALLOC, .session = ids[i], .size = sizeof(mem) };
		assert(!gpu_request(g, &p, 15) && p.id == 9);
		p = (struct hgpu_packet){ .op = HGPU_CREATE, .session = ids[i], .flags = HK_NORMAL_CONTEXT };
		assert(!gpu_request(g, &p, 2) && p.context == 17);
	}
	assert(g->bytes == GPU_WORKERS * sizeof(mem) && g->imports == GPU_WORKERS);
	p = (struct hgpu_packet){ .op = HGPU_OPEN };
	assert(gpu_request(g, &p, 1) == -EBUSY);
	p = (struct hgpu_packet){ .op = HGPU_ALLOC, .session = ids[1],
				 .size = HGPU_MAX_BYTES - g->bytes + 1 };
	assert(gpu_request(g, &p, 15) == -EINVAL);
	uint64_t a = slot_token(g, 0);
	test_flip(g, peer, 0, a);
	p = (struct hgpu_packet){ .op = HGPU_BUFFER_IMPORT, .session = ids[0], .value = a,
				  .flags = 16u << 16, .size = sizeof(mem) };
	assert(gpu_request(g, &p, 3) == -EBUSY);
	test_flip(g, peer, a, 0);
	assert(!gpu_request(g, &p, 4) && p.id == 12);
	p = (struct hgpu_packet){ .op = HGPU_CLOSE, .session = ids[0] };
	assert(!gpu_request(g, &p, 0) && g->bytes == (GPU_WORKERS - 1) * sizeof(mem));
	assert(gpu_request(g, &p, 0) == -ESTALE);
	p = (struct hgpu_packet){ .op = HGPU_OPEN };
	assert(!gpu_request(g, &p, 0) && p.session > ids[GPU_WORKERS - 1]);
	p = (struct hgpu_packet){ .op = HGPU_FREE, .session = p.session, .id = 9 };
	assert(gpu_request(g, &p, 0) == -ENOENT);
	p.session = ids[1];
	assert(!gpu_request(g, &p, 0));
	p = (struct hgpu_packet){ .op = HGPU_RESET };
	assert(!gpu_request(g, &p, 0) && !g->bytes && g->external_imports == 1 && g->external_releases == 1);
	assert(slot_token(g, 0) != a);
	p = (struct hgpu_packet){ .op = HGPU_CLOSE, .session = ids[1] };
	assert(gpu_request(g, &p, 0) == -ESTALE);
	p = (struct hgpu_packet){ .op = HGPU_OPEN };
	assert(!gpu_request(g, &p, 0));
	assert(!shutdown(g->workers[0].sock, SHUT_RDWR));
	p.op = HGPU_CLOSE;
	assert(gpu_request(g, &p, 0) == -ESHUTDOWN);
	for (unsigned i = 0; i < GPU_WORKERS; i++)
		assert(!g->workers[i].pid);
	gpu_backend_free(g);
	close(peer);
	display_close(table.display);
	puts("PASS isolated KGSL sessions, held buffers, limits, stale IDs, reset and worker failure");
}
#endif

static void external_test(void)
{
	struct buffer_table table = { .count = 1, .bytes = sizeof(mem),
		.slots = {{ .fd = 51, .size = sizeof(mem) }} };
	struct gpu_backend *g = gpu_backend_new(6, &table);
	struct hgpu_packet p = { .op = HGPU_BUFFER_QUERY, .id = 1 };
	assert(g && gpu_request(g, &p, 1) == -EINVAL);
	p.id = 0;
	assert(!gpu_request(g, &p, 2) && p.count == 1 && p.size == sizeof(mem));
	uint64_t token = p.value;
	assert(token && token != 51);
	p = (struct hgpu_packet){ .op = HGPU_OPEN };
	assert(!gpu_request(g, &p, 3));
	unsigned session = p.session;
	struct hgpu_packet imp = { .op = HGPU_BUFFER_IMPORT, .value = token,
		.session = session, .size = sizeof(mem), .flags = 16u << 16 };
	p = imp;
	p.value = 51;
	assert(gpu_request(g, &p, 4) == -ESTALE);
	p = imp;
	p.session++;
	assert(gpu_request(g, &p, 5) == -ESTALE);
	p = imp;
	p.size++;
	assert(gpu_request(g, &p, 6) == -EINVAL);
	p = imp;
	p.flags = HK_COHERENT;
	assert(gpu_request(g, &p, 7) == -EOPNOTSUPP && !maps && !imports);
	p = imp;
	bad_info = true;
	assert(gpu_request(g, &p, 8) == -EPROTO && !imports && !g->bytes);
	bad_info = false;
	assert(!gpu_request(g, &p, 9) && p.id == 12 && p.size == sizeof(mem));
	assert(!maps && imports == 1 && g->bytes == sizeof(mem));
#ifdef HOSTED_GRALLOC
	reuse_test(g, &table);
#endif
	p = (struct hgpu_packet){ .op = HGPU_BUFFER_FLUSH, .session = session, .id = 12 };
	assert(gpu_request(g, &p, 10) == -EINVAL);
	p.size = sizeof(mem);
	assert(!gpu_request(g, &p, 11) && flushes == 1);
	p = (struct hgpu_packet){ .op = HGPU_CREATE, .session = session, .flags = HK_NORMAL_CONTEXT };
	assert(!gpu_request(g, &p, 12));
	p = (struct hgpu_packet){ .op = HGPU_SUBMIT, .session = session, .context = 17,
		.count = 1, .ib = {{0x4000000ffc, 12, 4}} };
	int before = commands;
	assert(gpu_request(g, &p, 13) == -EINVAL && commands == before);
	p = (struct hgpu_packet){ .op = HGPU_FREE, .session = session, .id = 12 };
	assert(!gpu_request(g, &p, 14) && !imports && !maps && !g->bytes);
	assert(gpu_request(g, &p, 15) == -ENOENT);
	p = imp;
	assert(!gpu_request(g, &p, 16) && imports == 1);
	p = (struct hgpu_packet){ .op = HGPU_RESET };
	assert(!gpu_request(g, &p, 17) && !imports && !opens && !g->bytes);
	p = (struct hgpu_packet){ .op = HGPU_OPEN };
	assert(!gpu_request(g, &p, 18));
	imp.session = p.session;
	assert(gpu_request(g, &imp, 19) == -ESTALE);
	p = (struct hgpu_packet){ .op = HGPU_BUFFER_QUERY };
	assert(!gpu_request(g, &p, 20) && p.value != token);
	imp.value = p.value;
	assert(!gpu_request(g, &imp, 21) && imports == 1);
	gpu_backend_free(g);
	assert(!opens && !maps && !imports);
	puts("PASS DMA-BUF registration, stale boot/session, import rollback, flush and reclaim");
}

static void guest_dmabuf_test(void)
{
	struct gpu_backend *g = gpu_backend_new(6, NULL);
	struct hgpu_packet p = { .op = HGPU_OPEN };
	assert(g && !gpu_request(g, &p, 1));
	unsigned session = p.session;
	p = (struct hgpu_packet){ .op = HGPU_ALLOC, .value = 2,
		.size = sizeof(mem), .session = session };
	assert(gpu_request(g, &p, 15) == -EINVAL && !maps);
	p.value = HGPU_ALLOC_DMABUF;
	p.flags = HK_LOW_VA;
	assert(gpu_request(g, &p, 15) == -EOPNOTSUPP && !maps);
	p.flags = 0;
	coherent = false;
	assert(gpu_request(g, &p, 15) == -EOPNOTSUPP && !maps && !imports);
	coherent = true;
	assert(!gpu_request(g, &p, 15) && maps == 1 && imports == 1);
	assert(g->guest_imports == 1 && !g->external_imports);
	p = (struct hgpu_packet){ .op = HGPU_BUFFER_FLUSH, .id = 9, .size = sizeof(mem),
		.session = session };
	assert(gpu_request(g, &p, 16) == -EINVAL);
	p = (struct hgpu_packet){ .op = HGPU_CREATE, .session = session, .flags = HK_NORMAL_CONTEXT };
	assert(!gpu_request(g, &p, 17));
	p = (struct hgpu_packet){ .op = HGPU_SUBMIT, .session = session, .context = 17,
		.count = 1, .ib = {{0x4000000ffc, 9, 4}} };
	int before = commands;
	assert(gpu_request(g, &p, 18) == -EINVAL && commands == before);
	p = (struct hgpu_packet){ .op = HGPU_RESET };
	assert(!gpu_request(g, &p, 19) && !maps && !imports && !opens);
	assert(g->guest_releases == 1 && !g->external_releases);
	gpu_backend_free(g);
	puts("PASS Guest DMA-BUF mapping, coherence, command rejection and reset");
}

static struct hgpu_packet chunk(unsigned session, unsigned offset, unsigned total)
{
	struct hgpu_packet p = { .op = HGPU_SUBMIT_BATCH, .session = session,
		.value = 41, .context = 17, .addr = offset, .size = total };
	p.count = total - offset > HGPU_MAX_IB ? HGPU_MAX_IB : total - offset;
	for (unsigned i = 0; i < p.count; i++)
		p.ib[i] = (struct hgpu_ib){ 0x4000000ffc, 9, 4 };
	return p;
}

static void batch_test(struct gpu_backend *g, unsigned session)
{
	int before = commands;
	struct hgpu_packet p = chunk(session, 0, 66);
	assert(!gpu_request(g, &p, 1) && commands == before);
	p = chunk(session, 48, 66);
	assert(gpu_request(g, &p, 2) == -ESTALE);
	p = chunk(session, 0, 66);
	assert(!gpu_request(g, &p, 3));
	p = chunk(session, 24, 66);
	p.value++;
	assert(gpu_request(g, &p, 4) == -ESTALE);
	p = chunk(session, 0, 66);
	assert(!gpu_request(g, &p, 5));
	p = chunk(session, 24, 66);
	p.ib[10].id = 42;
	assert(!gpu_request(g, &p, 6));
	p = chunk(session, 48, 66);
	assert(gpu_request(g, &p, 7) == -EINVAL && commands == before);
	assert(gpu_request(g, &p, 8) == -ESTALE);
	p = chunk(session, 0, HGPU_MAX_SUBMIT_IB + 1);
	assert(gpu_request(g, &p, 9) == -EINVAL);
	p = chunk(session, 0, 66);
	p.count = 23;
	assert(gpu_request(g, &p, 10) == -EINVAL);
	p = chunk(session, 0, 66);
	assert(!gpu_request(g, &p, 11));
	p = (struct hgpu_packet){ .op = HGPU_PROPERTY, .session = session, .id = HK_DEVICE_INFO };
	assert(!gpu_request(g, &p, 12));
	p = chunk(session, 24, 66);
	assert(gpu_request(g, &p, 13) == -ESTALE);
	assert(commands == before);
	unsigned totals[] = { 25, 48, 66, HGPU_MAX_SUBMIT_IB };
	for (unsigned i = 0; i < sizeof(totals) / sizeof(totals[0]); i++) {
		int prev = commands, waited = waits;
		expect_ibs = totals[i];
		for (unsigned j = 0; j < totals[i]; j += HGPU_MAX_IB) {
			p = chunk(session, j, totals[i]);
			p.value += i + 1;
			assert(!gpu_request(g, &p, 14) && commands <= prev + 1);
			if (j + p.count < totals[i])
				assert(commands == prev && waits == waited && !p.timestamp);
		}
		assert(commands == prev + 1 && waits == waited + 1 && p.timestamp == (unsigned)commands);
		assert(gpu_request(g, &p, 15) == -ESTALE);
	}
	expect_ibs = 1;
	puts("PASS KGSL batch atomicity, 66/256 IBs, malformed and stale fragments");
}

int main(void)
{
	mmu = false;
	assert(gpu_probe_device() == -1 && errno == ENODEV && !opens);
	mmu = true;
	assert(!gpu_probe_device() && !opens);
	struct gpu_backend *g = gpu_backend_new(6, NULL);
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
	batch_test(g, session);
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
	external_test();
	guest_dmabuf_test();
#ifdef HOSTED_GRALLOC
	worker_test();
#endif
	puts("PASS GPU imports, context ownership, bounds, completion and VM reset");
}
