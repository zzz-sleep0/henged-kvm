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
#include <sys/eventfd.h>
#include "../abi/hosted-io.h"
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
static int ring_fd = -1;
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
	assert(flags == MAP_SHARED && (fd == 6 || fd == ring_fd) && off == 15 * 4096);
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
	case HK_TIMESTAMP:
		assert(((struct hk_timestamp *)arg)->context == 17);
		((struct hk_timestamp *)arg)->timestamp = commands;
		break;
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
#undef mmap
#undef munmap

#include "../abi/hosted-display.h"

/* The ring sets its hint on the ring thread. Forked workers count their
 * changes in a shared test page so no host scheduler changes are needed. */
static unsigned *changes, ring_min;
int util_hint(unsigned *owned, unsigned minimum)
{
	assert(*owned == (minimum ? 0u : 420u));
	*owned = minimum;
	if (changes)
		__atomic_add_fetch(changes, 1, __ATOMIC_RELAXED);
	else
		__atomic_store_n(&ring_min, minimum, __ATOMIC_RELEASE);
	return 0;
}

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
	assert(!display_pool(t, pair[1], 0, -1));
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

/* Both requests must arrive before either reply. Reject the first and
 * check that accounting from the second still reaches the parent. */
static void *barrier_peer(void *arg)
{
	int *sockets = arg;
	struct gpu_rpc rpc[2];

	for (int i = 0; i < 2; i++) {
		struct timeval limit = { .tv_sec = 3 };
		assert(!setsockopt(sockets[i], SOL_SOCKET, SO_RCVTIMEO, &limit, sizeof(limit)));
		assert(rpc_transfer(sockets[i], &rpc[i], false));
		assert(rpc[i].packet.op == HGPU_DISPLAY_FLIP && rpc[i].packet.value == 1);
	}
	rpc[0].result = -EIO;
	rpc[1].retired = 7;
	for (int i = 0; i < 2; i++)
		assert(rpc_transfer(sockets[i], &rpc[i], true));
	return NULL;
}

static void barrier_test(void)
{
	struct gpu_backend *g = gpu_backend_new(6, NULL);
	struct hgpu_packet p = { .op = HGPU_DISPLAY_FLIP, .value = 1 };
	pthread_t thread;
	int peers[2];

	assert(g);
	for (int i = 0; i < 2; i++) {
		int pair[2];
		assert(!socketpair(AF_UNIX, SOCK_SEQPACKET, 0, pair));
		g->workers[i] = (struct gpu_worker){ .ring = true, .sock = pair[0], .slots = 1 };
		peers[i] = pair[1];
	}
	assert(!pthread_create(&thread, NULL, barrier_peer, peers));
	assert(scanout_barrier(g, &p, 0) == -ESHUTDOWN);
	assert(!pthread_join(thread, NULL));
	assert(g->retired == 7 && p.value == 1);
	for (int i = 0; i < 2; i++) {
		close(peers[i]);
		close(g->workers[i].sock);
	}
	gpu_backend_free(g);
	puts("PASS parallel scanout barriers and error reply draining");
}

static void worker_test(void)
{
	struct buffer_table table = { .app_uid = 10000 };
	int peer = attach_test_display(&table);
	struct gpu_backend *g = gpu_backend_new(6, &table);
	struct hgpu_packet p;
	changes = mmap(NULL, sizeof(*changes), PROT_READ | PROT_WRITE,
		       MAP_ANONYMOUS | MAP_SHARED, -1, 0);
	assert(changes != MAP_FAILED);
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
	pid_t pids[GPU_WORKERS];
	assert(gpu_worker_pids(g, pids, GPU_WORKERS) == GPU_WORKERS);
	for (unsigned i = 0; i < GPU_WORKERS; i++)
		assert(pids[i] > 0 && pids[i] == g->workers[i].pid);
	assert(gpu_worker_pids(g, pids, 1) == 1);
	gpu_foreground_hint(g, 420);
	gpu_foreground_hint(g, 0);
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
	assert(!gpu_worker_pids(g, pids, GPU_WORKERS));
	assert(__atomic_load_n(changes, __ATOMIC_ACQUIRE) == 2 * (1 + GPU_WORKERS));
	assert(!munmap(changes, sizeof(*changes)));
	changes = NULL;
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
	reuse_test(g, &table);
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

/* The first part of the memfd records /dev/hkvm notices. The remainder
 * backs two independent MAP_SHARED views of the ring. Only KGSL is mocked.
 */
enum { RING_SERIAL = 512 };
static struct hgpu_ring *test_ring(int fd, const struct hgpu_packet *open)
{
	off_t off = RING_SERIAL * HGPU_PAGE_SIZE;
	assert(!ftruncate(fd, off + HGPU_RING_BYTES));
	struct hgpu_ring *r = mmap(NULL, HGPU_RING_BYTES, PROT_READ | PROT_WRITE,
				   MAP_SHARED, fd, off);
	assert(r != MAP_FAILED);
	r->generation = open->value;
	r->version = HGPU_RING_VERSION;
	r->entries = HGPU_RING_ENTRIES;
	r->features = open->flags;
	return r;
}

static struct hgpu_ring_completion publish(struct hgpu_ring *r, int kick,
					   struct hgpu_packet *packets, unsigned n)
{
	uint32_t start = r->request_head, end = start + n;
	assert(n && n <= HGPU_RING_ENTRIES);
	for (unsigned i = 0; i < n; i++) {
		struct hgpu_ring_entry *entry = &r->requests[(start + i) & HGPU_RING_MASK];
		entry->sequence = start + i + 1;
		entry->packet = packets[i];
	}
	if (!start)
		__atomic_store_n(&r->waiter, 1, __ATOMIC_RELEASE);
	__atomic_store_n(&r->request_head, end, __ATOMIC_RELEASE);
	/* Exercise the same sleep race as a KO kick. */
	__atomic_store_n(&r->waiter, 1, __ATOMIC_RELEASE);
	__atomic_thread_fence(__ATOMIC_SEQ_CST);
	if (__atomic_load_n(&r->sleeping, __ATOMIC_ACQUIRE))
		assert(!eventfd_write(kick, 1));
	while (__atomic_load_n(&r->completion_head, __ATOMIC_ACQUIRE) != end) {
		assert(!__atomic_load_n(&r->error, __ATOMIC_ACQUIRE));
		sched_yield();
	}
	assert(r->request_tail == end);
	for (unsigned i = 0; i < n; i++)
		assert(r->completions[(start + i) & HGPU_RING_MASK].sequence == start + i + 1);
	struct hgpu_ring_completion reply = r->completions[(end - 1) & HGPU_RING_MASK];
	__atomic_store_n(&r->waiter, 0, __ATOMIC_RELEASE);
	__atomic_store_n(&r->completion_tail, end, __ATOMIC_RELEASE);
	return reply;
}

static void poll_budget_test(void)
{
	unsigned budget = gpu_poll_budget(0, UINT64_MAX);
	assert(budget == 8000);
	for (int i = 0; i < 8; i++)
		budget = gpu_poll_budget(budget, 120000);
	assert(budget == 158000);
	assert(gpu_poll_budget(budget, 1000) < budget);
	assert(gpu_poll_budget(budget, 300000) == 256000);
	assert(gpu_poll_budget(budget, 1000000) == 8000);
	assert(gpu_poll_budget(budget, UINT64_MAX) == 8000);
	puts("PASS KGSL worker poll ramp, decay, cap and idle reset");
}

static void ring_test(void)
{
	_Static_assert(HGPU_RING_BYTES == 32 * 4096, "v4 KO mapping must not grow");
	alarm(20);
	timeout = false;
	int fd = memfd_create("test-kgsl", MFD_CLOEXEC);
	assert(fd >= 0);
	ring_fd = fd;
	struct gpu_backend *g = gpu_backend_new(fd, NULL);
	struct hgpu_packet p = { .op = HGPU_OPEN };
	assert(g && !gpu_request(g, &p, 1));
	unsigned session = p.session;
	assert(p.id == HGPU_RING_VERSION && p.flags == HGPU_RING_FEATURES);
	struct hgpu_ring *r = test_ring(fd, &p);
	p = (struct hgpu_packet){ .op = HGPU_RING_ATTACH, .session = session,
		.size = HGPU_RING_BYTES, .value = r->generation };
	assert(gpu_request(g, &p, 0) == -EINVAL);
	r->version--;
	assert(gpu_request(g, &p, RING_SERIAL) == -EPROTO && !g->ring.map);
	r->version++;
	r->map_serial = 15;
	assert(gpu_request(g, &p, RING_SERIAL) == -EPROTO && !g->ring.map);
	r->map_serial = 0;
	assert(!gpu_request(g, &p, RING_SERIAL));
	assert(gpu_request(g, &p, RING_SERIAL) == -EINVAL);
	struct hosted_io_header h;
	assert(pread(fd, &h, sizeof(h), 0) == sizeof(h));
	assert(h.type == HIO_GPU_RING_BIND && h.id == RING_SERIAL && !h.len);
	int kick = h.slot;
	assert(kick == g->ring.kick);
	while (!__atomic_load_n(&r->sleeping, __ATOMIC_ACQUIRE))
		sched_yield();
	gpu_ring_hint(&g->ring, 420);
	while (__atomic_load_n(&ring_min, __ATOMIC_ACQUIRE) != 420)
		sched_yield();
	gpu_ring_hint(&g->ring, -1);
	while (__atomic_load_n(&ring_min, __ATOMIC_ACQUIRE))
		sched_yield();
	assert(!r->completion_head && !r->error);

	p = (struct hgpu_packet){ .op = HGPU_PROPERTY, .id = HK_DEVICE_INFO, .session = session };
	for (unsigned i = 0; i < HGPU_RING_ENTRIES * 4; i++) {
		struct hgpu_ring_completion c = publish(r, kick, &p, 1);
		assert(!c.status && c.value == 0x43051401 && c.flags);
	}
	unsigned forbidden[] = { HGPU_RESET, HGPU_CLOSE, HGPU_RING_ATTACH, HGPU_RING_KICK,
				 HGPU_RING_ALLOC, HGPU_DISPLAY_FLIP, HGPU_ALLOC, HGPU_BUFFER_IMPORT };
	for (unsigned i = 0; i < sizeof(forbidden) / sizeof(*forbidden); i++) {
		p.op = forbidden[i];
		assert(publish(r, kick, &p, 1).status == -EINVAL);
	}
	p.op = HGPU_PROPERTY;
	p.session++;
	assert(publish(r, kick, &p, 1).status == -EINVAL);
	p = (struct hgpu_packet){ .op = HGPU_CREATE, .session = session, .flags = HK_NORMAL_CONTEXT };
	assert(publish(r, kick, &p, 1).context == 17);
	p = (struct hgpu_packet){ .op = HGPU_ALLOC, .session = session, .size = sizeof(mem) };
	/* No mmap without KO authorization, or when the size disagrees. */
	assert(publish(r, kick, &p, 1).status == -EINVAL && !maps && !imports);
	r->map_serial = 15;
	r->map_bytes = 2 * sizeof(mem);
	r->map_head = r->request_head + 1;
	assert(publish(r, kick, &p, 1).status == -EINVAL && !maps && !imports);
	assert(r->map_status == -EINVAL);
	r->map_bytes = sizeof(mem);
	r->map_head++;
	bad_info = true;
	assert(publish(r, kick, &p, 1).status == -EOPNOTSUPP && !maps && !imports);
	assert(r->map_status == -EOPNOTSUPP);
	bad_info = false;
	r->map_head++;
	struct hgpu_ring_completion allocation = publish(r, kick, &p, 1);
	assert(!allocation.status && allocation.addr == 0x4000000000 && allocation.id == 9);
	assert(!r->map_status && maps == 1 && imports == 1 && allocation.size == sizeof(mem));
	r->map_serial = 0;
	assert(publish(r, kick, &p, 1).status == -EINVAL && maps == 1 && imports == 1);
	struct hgpu_packet group[16];
	int before = commands, waited = waits;
	expect_ibs = HGPU_MAX_SUBMIT_IB;
	unsigned n = 0;
	for (unsigned i = 0; i < expect_ibs; i += HGPU_MAX_IB)
		group[n++] = chunk(session, i, expect_ibs);
	struct hgpu_ring_completion c = publish(r, kick, group, n);
	assert(n == 11 && !c.status && c.timestamp == (unsigned)++before);
	assert(commands == before && waits == waited);
	expect_ibs = 1;
	p = (struct hgpu_packet){ .op = HGPU_SUBMIT, .session = session, .context = 17,
		.count = 1, .ib = {{0x4000000ffc, 9, 4}} };
	assert(!publish(r, kick, &p, 1).status);
	assert(commands == before + 1 && waits == waited);
	struct hgpu_packet wait = { .op = HGPU_WAIT, .context = 17, .session = session,
				    .timestamp = commands, .value = 1500 };
	timeout = true;
	assert(publish(r, kick, &wait, 1).status == -ETIMEDOUT);
	assert(!r->retired[17]);
	timeout = false;
	waited++;
	assert(!publish(r, kick, &wait, 1).status);
	assert(!publish(r, kick, &wait, 1).status && g->submits == g->retired);
	assert(waits == waited + 1);
	assert(r->retired[17] == ((17ULL << 32) | (unsigned)commands));
	assert(!publish(r, kick, &p, 1).status);
	assert(!r->retired[17]);
	struct hgpu_packet ts = { .op = HGPU_TIMESTAMP, .context = 17, .session = session, .value = 2 };
	assert(publish(r, kick, &ts, 1).timestamp == (unsigned)commands);
	assert(g->submits == g->retired);
	assert(!publish(r, kick, &p, 1).status);
	struct hgpu_packet release = { .op = HGPU_FREE, .id = 9, .session = session,
				       .value = HGPU_FREE_TRY };
	waited = waits;
	c = publish(r, kick, &release, 1);
	assert(!c.status && waits == waited);
	assert(c.value == HGPU_FREE_DEFERRED && maps && imports);
	assert(publish(r, kick, &p, 1).status == -EINVAL);
	release.value = 0;
	assert(!publish(r, kick, &release, 1).status && waits == waited + 1);
	assert(r->retired[17] == ((17ULL << 32) | (unsigned)commands));
	assert(!maps && !imports);
	assert(publish(r, kick, &release, 1).status == -ENOENT);
	assert(g->submits == g->retired);
	p = (struct hgpu_packet){ .op = HGPU_RESET, .session = session };
	assert(!gpu_request(g, &p, 99) && !g->ring.map && !opens);
	assert(g->ring.allocations == 1);
	assert(g->ring.groups + n - 1 == g->ring.sequence);
	assert(pread(fd, &h, sizeof(h), sizeof(h)) == sizeof(h));
	assert(h.type == HIO_GPU_RING_DONE && h.id == r->generation && !h.len && !h.slot);
	assert(!gpu_backend_free(g));
	assert(!munmap(r, HGPU_RING_BYTES));
	assert(!close(fd));
	ring_fd = -1;
	alarm(0);
	puts("PASS KGSL ring allocation, rollback, eventfd, slot wrap, 256 IB group, waits and shutdown");
}

static void ring_fault_test(void)
{
	alarm(10);
	for (unsigned fault = 0; fault < 6; fault++) {
		int fd = memfd_create("test-kgsl", MFD_CLOEXEC);
		assert(fd >= 0);
		struct gpu_backend *g = gpu_backend_new(fd, NULL);
		struct hgpu_packet p = { .op = HGPU_OPEN };
		assert(g && !gpu_request(g, &p, 1));
		struct hgpu_ring *r = test_ring(fd, &p);
		p = (struct hgpu_packet){ .op = HGPU_RING_ATTACH, .session = p.session,
			.size = HGPU_RING_BYTES, .value = r->generation };
		assert(!gpu_request(g, &p, RING_SERIAL));
		r->requests[0].sequence = fault == 0 ? 2 : 1;
		if (fault == 1)
			r->generation++;
		if (fault == 2)
			r->completion_tail = (uint32_t)-HGPU_RING_ENTRIES;
		if (fault >= 4) {
			r->map_serial = 15;
			r->map_bytes = sizeof(mem);
			r->map_head = 2;
			r->requests[1].sequence = 2;
		}
		unsigned head = fault == 3 ? HGPU_RING_ENTRIES + 1 : fault == 5 ? 2 : 1;
		__atomic_store_n(&r->request_head, head, __ATOMIC_RELEASE);
		assert(!eventfd_write(g->ring.kick, 1));
		while (!__atomic_load_n(&r->error, __ATOMIC_ACQUIRE))
			sched_yield();
		assert(r->error == -EPROTO && !r->request_tail && !r->completion_head);
		p.op = HGPU_RESET;
		assert(gpu_request(g, &p, 100) == -ESHUTDOWN && g->epoch == 1);
		assert(!gpu_backend_free(g) && !opens);
		assert(!munmap(r, HGPU_RING_BYTES) && !close(fd));
	}
	alarm(0);
	puts("PASS KGSL ring rejects stale sequence, generation, overrun and invalid map groups");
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
	poll_budget_test();
	ring_test();
	ring_fault_test();
	barrier_test();
	worker_test();
	puts("PASS GPU imports, context ownership, bounds, completion and VM reset");
}
