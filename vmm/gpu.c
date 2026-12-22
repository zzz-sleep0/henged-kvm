// SPDX-License-Identifier: GPL-2.0-only
/* Opt-in for trusted guests. An address space belongs to a KGSL process,
 * not to a file descriptor. Use a separate process per display client. No
 * guest pointer, arbitrary ioctl or guest fd is passed to Android. Only
 * pre-registered Android DMA-BUFs use tokens. Local Guest DMA-BUFs
 * use validated page lists and keep their own identity in the Guest.
 */
#include <limits.h>
#include <sys/socket.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>

#include "gpu.h"
#include "gpu-ring.h"
#include "util-hint.h"
#include "display.h"
#include "buffer.h"
#include "../abi/kgsl-info.h"
#include "../abi/kgsl-native.h"

enum buffer_source { NATIVE_BO, GUEST_DMABUF, ANDROID_DMABUF };

struct gpu_buffer {
	void *map;
	uint64_t addr, size;
	uint32_t id;
	enum buffer_source source;
	bool deferred;
	uint64_t token, mapping;
};

enum { GPU_WORKERS = HGPU_MAX_SESSIONS };
struct gpu_worker {
	pid_t pid;
	int sock;
	uint32_t id, slots;
	bool ring;
	uint64_t bytes;
};

struct gpu_batch {
	uint64_t id;
	uint32_t context, wait_context, timestamp, used, total;
	struct hgpu_ib ib[HGPU_MAX_SUBMIT_IB];
};

struct gpu_context {
	uint32_t id, latest;
	uint64_t pending;
	bool submitted;
};

struct gpu_backend {
	pthread_mutex_t lock;
	struct gpu_ring_worker ring;
	unsigned util_min;
	uint32_t features;
	struct gpu_batch batch;
	struct gpu_worker workers[GPU_WORKERS];
	int transport, fd;
	bool trace_scanout, failed;
	const struct buffer_table *buffers;
	uint32_t epoch;
	uint64_t next_mapping, external_imports, external_releases;
	uint64_t guest_imports, guest_releases;
	uint32_t serial;
	struct gpu_context context[HGPU_MAX_CONTEXTS];
	uint64_t bytes, peak, imports, submits, retired, waits;
	struct gpu_buffer *lookup[256];
	struct gpu_buffer bo[HGPU_MAX_OBJECTS];
};

/* Fail before RUN when the host has no usable KGSL. Keep no probe fd:
 * a live client owns its own file for exactly one Guest open description. */
int gpu_probe_device(void)
{
	struct hk_devinfo d = {0};
	struct hk_getproperty prop = { .type = HK_DEVICE_INFO,
		.value = (uintptr_t)&d, .sizebytes = sizeof(d) };
	if (sysconf(_SC_PAGESIZE) != HGPU_PAGE_SIZE) {
		errno = EOPNOTSUPP;
		return -1;
	}
	int fd = open("/dev/kgsl-3d0", O_RDWR | O_CLOEXEC | O_NOFOLLOW);
	if (fd < 0)
		return -1;
	int rc = ioctl(fd, HK_GETPROPERTY, &prop);
	int err = errno;
	close(fd);
	if (rc || !d.mmu_enabled || !d.chip_id) {
		errno = rc ? err : ENODEV;
		return -1;
	}
	fprintf(stderr, "kgsl: host chip=%08x mmu=%u, trusted guest only\n",
		d.chip_id, d.mmu_enabled);
	return 0;
}

struct gpu_backend *gpu_backend_new(int transport, const struct buffer_table *buffers)
{
	struct gpu_backend *g = calloc(1, sizeof(*g));

	if (g) {
		const char *trace = getenv("HOSTED_TRACE_SCANOUT");
		int err = pthread_mutex_init(&g->lock, NULL);
		if (err) {
			free(g);
			errno = err;
			return NULL;
		}
		g->features = HGPU_RING_FEATURES;
		g->trace_scanout = trace && trace[0] == '1' && !trace[1];
		g->fd = -1;
		g->transport = transport;
		g->buffers = buffers;
		g->epoch = 1;
	}
	return g;
}

static struct gpu_buffer *find_bo(struct gpu_backend *g, uint32_t id)
{
	/* KGSL IDs can be sparse. Slots never move, and unmap clears the
	 * recorded ID, so hit validation also handles release and reuse.
	 */
	struct gpu_buffer **cached = &g->lookup[id % (sizeof(g->lookup) / sizeof(*g->lookup))];
	if (id && *cached && (*cached)->id == id)
		return *cached;
	for (unsigned i = 0; i < HGPU_MAX_OBJECTS; i++) {
		if (g->bo[i].id == id) {
			if (id)
				*cached = &g->bo[i];
			return &g->bo[i];
		}
	}
	return NULL;
}

static struct gpu_context *find_ctx(struct gpu_backend *g, uint32_t id)
{
	for (unsigned i = 0; i < HGPU_MAX_CONTEXTS; i++)
		if (g->context[i].id == id)
			return g->context + i;
	return NULL;
}

static int drop_id(int fd, uint32_t id)
{
	struct hk_free req = { .id = id };
	return ioctl(fd, HK_FREE, &req) ? -errno : 0;
}

/* A mapping lifetime is not a GPU write or a release fence. */
static void trace_mapping(const struct gpu_backend *g, const char *event,
			  const struct gpu_buffer *bo)
{
	if (g->trace_scanout)
		fprintf(stderr, "scan-map %s token=%llu mapping=%llu session=%u\n", event,
			(unsigned long long)bo->token, (unsigned long long)bo->mapping, g->serial);
}

static void unmap_bo(struct gpu_backend *g, struct gpu_buffer *bo)
{
	if (bo->source == ANDROID_DMABUF) {
		trace_mapping(g, "untrack", bo);
		g->external_releases++;
	} else {
		munmap(bo->map, bo->size);
		if (bo->source == GUEST_DMABUF)
			g->guest_releases++;
	}
	g->bytes -= bo->size;
	*bo = (struct gpu_buffer){0};
}

static int drain_client(struct gpu_backend *g);

static int close_client(struct gpu_backend *g)
{
	int rc = gpu_ring_stop(&g->ring);
	if (drain_client(g))
		rc = -ESHUTDOWN;
	g->failed = false;
	g->batch.used = 0;
	if (g->fd < 0)
		return rc;
	unsigned contexts = 0, buffers = 0;
	for (unsigned i = 0; i < HGPU_MAX_CONTEXTS; i++) {
		if (g->context[i].id) {
			struct hk_destroy req = { .context = g->context[i].id };
			ioctl(g->fd, HK_DESTROY, &req);
			g->context[i] = (struct gpu_context){0};
			contexts++;
		}
	}
	for (unsigned i = 0; i < HGPU_MAX_OBJECTS; i++) {
		if (g->bo[i].id) {
			drop_id(g->fd, g->bo[i].id);
			unmap_bo(g, &g->bo[i]);
			buffers++;
		}
	}
	close(g->fd);
	g->fd = -1;
	fprintf(stderr, "kgsl: session=%u reclaimed_contexts=%u reclaimed_bos=%u\n",
		g->serial, contexts, buffers);
	return rc;
}

/* A KGSL address space belongs to a process. A compositor may open the
 * device more than once (e.g. separate GBM and EGL devices). Keep one
 * process per open description. Only the VMM resolves session lifetimes,
 * checks scanout ownership and handles display/reset requests. */
struct gpu_rpc {
	struct hgpu_packet packet;
	uint64_t serial, bytes, imports, submits, retired, waits;
	uint64_t external_imports, external_releases, guest_imports, guest_releases;
	int result;
	int hint; /* Host only. 0 = normal RPC, -1 = reset, positive = set. */
};

static bool rpc_transfer(int sock, struct gpu_rpc *rpc, bool tx)
{
	ssize_t n;
	do {
		n = tx ? send(sock, rpc, sizeof(*rpc), MSG_NOSIGNAL) :
			 recv(sock, rpc, sizeof(*rpc), MSG_TRUNC);
	} while (n < 0 && errno == EINTR);
	return n == sizeof(*rpc);
}

/* Fork from the single-threaded foreground device loop. Drop all unrelated
 * fds, especially the observer socket, the disk and other RPC endpoints. */
static int keep_worker_fds(const struct gpu_backend *g, int sock)
{
	unsigned first = 0;
	for (;;) {
		unsigned next = UINT_MAX;
#define KEEP(fd) do { unsigned n = (fd); if (n >= first && n < next) next = n; } while (0)
		KEEP(STDERR_FILENO);
		KEEP(sock);
		KEEP(g->transport);
		for (unsigned i = 0; i < g->buffers->count; i++)
			KEEP(g->buffers->slots[i].fd);
#undef KEEP
		if (first < next && syscall(SYS_close_range, first, next - 1, 0))
			return -1;
		if (next == UINT_MAX)
			return 0;
		first = next + 1;
	}
}

static void worker_loop(struct gpu_backend *parent, int sock)
{
	if (keep_worker_fds(parent, sock))
		_exit(1);
	struct buffer_table local = *parent->buffers;
	local.display = NULL;
	local.app_uid = 0;
	struct gpu_backend *g = gpu_backend_new(parent->transport, &local);
	if (!g)
		_exit(1);
	g->epoch = parent->epoch;
	g->serial = parent->serial;
	g->util_min = parent->util_min;
	struct gpu_rpc rpc;
	while (rpc_transfer(sock, &rpc, false)) {
		if (rpc.hint) {
			int rc = util_hint(&g->util_min, rpc.hint > 0 ? rpc.hint : 0);
			if (rc)
				fprintf(stderr, "foreground: worker uclamp failed (%d)\n", rc);
			gpu_ring_hint(&g->ring, rpc.hint);
			continue;
		}
		/* Only the parent presents buffers. A flip RPC here is a
		 * retirement barrier for a token imported by this client.
		 */
		if (rpc.packet.op == HGPU_DISPLAY_FLIP) {
			pthread_mutex_lock(&g->lock);
			rpc.result = drain_client(g);
		} else {
			rpc.result = gpu_request(g, &rpc.packet, rpc.serial);
			pthread_mutex_lock(&g->lock);
		}
		rpc.bytes = g->bytes;
		/* Forward deltas. Object identities and mapping IDs stay monotonic. */
#define TAKE(field) do { rpc.field = g->field; g->field = 0; } while (0)
		TAKE(imports);
		TAKE(submits);
		TAKE(retired);
		TAKE(waits);
		TAKE(external_imports);
		TAKE(external_releases);
		TAKE(guest_imports);
		TAKE(guest_releases);
#undef TAKE
		pthread_mutex_unlock(&g->lock);
		if (!rpc_transfer(sock, &rpc, true) || g->fd < 0 || rpc.result == -ESHUTDOWN)
			break;
	}
	_exit(close_client(g) ? 1 : 0);
}

static int reap_worker(struct gpu_worker *w)
{
	int status;
	pid_t pid;
	close(w->sock);
	do { pid = waitpid(w->pid, &status, 0); } while (pid < 0 && errno == EINTR);
	*w = (struct gpu_worker){0};
	return pid < 0 || !WIFEXITED(status) || WEXITSTATUS(status) ? -ESHUTDOWN : 0;
}

static int worker_send(struct gpu_backend *g, struct gpu_worker *w,
		       const struct hgpu_packet *p, uint64_t serial)
{
	struct gpu_rpc rpc = { .packet = *p, .serial = serial };
	if (rpc_transfer(w->sock, &rpc, true))
		return 0;
	g->bytes -= w->bytes;
	reap_worker(w);
	return -ESHUTDOWN;
}

static int worker_receive(struct gpu_backend *g, struct gpu_worker *w, struct hgpu_packet *p)
{
	struct gpu_rpc rpc;
	if (!rpc_transfer(w->sock, &rpc, false)) {
		g->bytes -= w->bytes;
		reap_worker(w);
		return -ESHUTDOWN;
	}
	*p = rpc.packet;
	if (!rpc.result && p->op == HGPU_RING_ATTACH)
		w->ring = true;
	if (!rpc.result && p->op == HGPU_BUFFER_IMPORT)
		w->slots |= 1U << ((uint32_t)p->value - 1);
	g->bytes = g->bytes - w->bytes + rpc.bytes;
	w->bytes = rpc.bytes;
	if (g->bytes > g->peak)
		g->peak = g->bytes;
	g->imports += rpc.imports;
	g->submits += rpc.submits;
	g->retired += rpc.retired;
	g->waits += rpc.waits;
	g->external_imports += rpc.external_imports;
	g->external_releases += rpc.external_releases;
	g->guest_imports += rpc.guest_imports;
	g->guest_releases += rpc.guest_releases;
	if ((p->op == HGPU_CLOSE || (p->op == HGPU_OPEN && rpc.result) ||
	     rpc.result == -ESHUTDOWN) && reap_worker(w))
		return -ESHUTDOWN;
	return rpc.result;
}

static int worker_call(struct gpu_backend *g, struct gpu_worker *w, struct hgpu_packet *p,
		       uint64_t serial)
{
	int rc = worker_send(g, w, p, serial);
	return rc ? rc : worker_receive(g, w, p);
}

/* The device loop owns the RPC sockets. Issue all independent waits before
 * collecting any reply. Even on failure consume every outstanding reply so
 * the next CLOSE cannot mistake an old barrier for its own response.
 */
static int scanout_barrier(struct gpu_backend *g, const struct hgpu_packet *p, uint32_t index)
{
	struct gpu_worker *sent[GPU_WORKERS];
	unsigned count = 0;
	int rc = 0;

	for (unsigned i = 0; i < GPU_WORKERS; i++) {
		struct gpu_worker *w = &g->workers[i];
		if (!w->ring || !(w->slots & (1U << index)))
			continue;
		if (worker_send(g, w, p, 0)) {
			rc = -ESHUTDOWN;
			break;
		}
		sent[count++] = w;
	}
	pthread_mutex_lock(&g->lock);
	if (drain_client(g))
		rc = -ESHUTDOWN;
	pthread_mutex_unlock(&g->lock);
	for (unsigned i = 0; i < count; i++) {
		struct hgpu_packet reply;
		if (worker_receive(g, sent[i], &reply))
			rc = -ESHUTDOWN;
	}
	return rc;
}

static int close_workers(struct gpu_backend *g)
{
	int rc = 0;
	for (unsigned i = 0; i < GPU_WORKERS; i++) {
		struct gpu_worker *w = &g->workers[i];
		if (!w->pid)
			continue;
		struct hgpu_packet p = { .op = HGPU_CLOSE, .session = w->id };
		if (worker_call(g, w, &p, 0))
			rc = -ESHUTDOWN;
	}
	return rc;
}

static int route_client(struct gpu_backend *g, struct hgpu_packet *p, uint64_t serial)
{
	if (p->op == HGPU_OPEN) {
		if (p->session)
			return -EBUSY;
		if (g->serial == UINT32_MAX)
			return -EOVERFLOW;
		for (unsigned i = 0; i < GPU_WORKERS; i++) {
			struct gpu_worker *w = &g->workers[i];
			if (w->pid)
				continue;
			int pair[2];
			if (socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, pair))
				return -errno;
			pid_t pid = fork();
			if (!pid)
				worker_loop(g, pair[1]);
			int err = errno;
			close(pair[1]);
			if (pid < 0) {
				close(pair[0]);
				return -err;
			}
			*w = (struct gpu_worker){ .pid = pid, .sock = pair[0], .id = ++g->serial };
			return worker_call(g, w, p, serial);
		}
		return -EBUSY;
	}
	for (unsigned i = 0; i < GPU_WORKERS; i++) {
		struct gpu_worker *w = &g->workers[i];
		if (!w->pid || p->session != w->id)
			continue;
		/* Each worker enforces its own HGPU_MAX_BYTES in gpu_request. */
		if (p->op == HGPU_BUFFER_IMPORT && display_held(g->buffers->display, p->value))
			return -EBUSY;
		return worker_call(g, w, p, serial);
	}
	return -ESTALE;
}

/* The device loop also owns fork/waitpid, so no PID can be recycled
 * between collecting this list and a scheduling change in that loop. */
unsigned gpu_worker_pids(const struct gpu_backend *g, pid_t *pids, unsigned capacity)
{
	unsigned count = 0;
	for (unsigned i = 0; g && i < GPU_WORKERS && count < capacity; i++)
		if (g->workers[i].pid > 0)
			pids[count++] = g->workers[i].pid;
	return count;
}

/* The single-threaded device loop calls this between requests. Workers
 * process changes in socket order, without generating a Guest reply. New
 * workers inherit both the setting and the ownership tag from this loop. */
void gpu_foreground_hint(struct gpu_backend *g, unsigned minimum)
{
	if (!minimum && !g->util_min)
		return;
	int rc = util_hint(&g->util_min, minimum);
	if (rc) {
		fprintf(stderr, "foreground: VMM uclamp failed (%d)\n", rc);
		if (minimum)
			return;
	} else {
		fprintf(stderr, "foreground: VMM uclamp.min=%u\n", minimum);
	}
	struct gpu_rpc rpc = { .hint = minimum ? (int)minimum : -1 };
	for (unsigned i = 0; i < GPU_WORKERS; i++) {
		struct gpu_worker *w = &g->workers[i];
		if (w->pid && !rpc_transfer(w->sock, &rpc, true))
			fprintf(stderr, "foreground: worker %d hint not delivered\n", w->pid);
	}
}

int gpu_backend_free(struct gpu_backend *g)
{
	if (!g)
		return 0;
	int rc = close_workers(g);
	if (close_client(g))
		rc = -ESHUTDOWN;
	fprintf(stderr, "kgsl: imports=%llu peak_bytes=%llu submits=%llu retired=%llu waits=%llu\n",
		(unsigned long long)g->imports, (unsigned long long)g->peak,
		(unsigned long long)g->submits, (unsigned long long)g->retired,
		(unsigned long long)g->waits);
	if (g->guest_imports)
		fprintf(stderr, "guest-dmabuf: imports=%llu released=%llu\n",
			(unsigned long long)g->guest_imports, (unsigned long long)g->guest_releases);
	if (g->buffers && g->buffers->count)
		fprintf(stderr, "dmabuf: slots=%u imports=%llu released=%llu boots=%u\n",
			g->buffers->count, (unsigned long long)g->external_imports,
			(unsigned long long)g->external_releases, g->epoch);
	pthread_mutex_destroy(&g->lock);
	free(g);
	return rc;
}

static int get_property(struct gpu_backend *g, struct hgpu_packet *p)
{
	struct hk_devinfo d = {0};
	uint64_t value = 0;
	struct hk_getproperty prop = { .type = p->id, .value = (uintptr_t)&value,
		.sizebytes = hk_scalar_width(p->id) };

	if (p->id == HK_DEVICE_INFO) {
		prop.value = (uintptr_t)&d;
		prop.sizebytes = sizeof(d);
	} else if (!prop.sizebytes) {
		return -EOPNOTSUPP;
	} else if (p->id == HK_RESET_STAT) {
		if (!p->context || !find_ctx(g, p->context))
			return -ENOENT;
		value = p->context;
	}
	if (ioctl(g->fd, HK_GETPROPERTY, &prop))
		return -errno;
	if (p->id == HK_DEVICE_INFO) {
		if (!d.mmu_enabled)
			return -ENODEV;
		p->id = d.device_id;
		p->value = d.chip_id;
		p->context = d.gpu_id;
		p->size = d.gmem_sizebytes;
		p->flags = d.mmu_enabled;
	} else {
		p->value = value;
	}
	return 0;
}

static void track_bo(struct gpu_backend *g, struct gpu_buffer *bo, struct hgpu_packet *p,
		     const struct hk_info *info, void *map, enum buffer_source source)
{
	*bo = (struct gpu_buffer){ .map = map, .addr = info->gpuaddr,
		.size = info->size, .id = info->id, .source = source };
	g->bytes += bo->size;
	if (g->bytes > g->peak)
		g->peak = g->bytes;
	g->imports++;
	p->id = bo->id;
	p->addr = bo->addr;
	p->flags = info->flags & HK_ALLOWED_FLAGS;
}

static uint64_t slot_token(const struct gpu_backend *g, uint32_t index)
{
	return ((uint64_t)g->epoch << 32) | (index + 1u);
}

/* QUERY can precede any GPU client. No host fd or native handle is returned. */
static int query_buffer(const struct gpu_backend *g, struct hgpu_packet *p)
{
	if (!g->buffers || !g->buffers->count)
		return -ENODEV;
	if (p->session || p->id >= g->buffers->count)
		return -EINVAL;
	p->flags = g->buffers->display ? HGPU_HAS_DISPLAY : 0;
	p->count = g->buffers->count;
	p->size = g->buffers->slots[p->id].size;
	p->value = slot_token(g, p->id);
	return 0;
}

static int import_external(struct gpu_backend *g, struct hgpu_packet *p)
{
	uint32_t index = (uint32_t)p->value - 1;
	struct gpu_buffer *bo = find_bo(g, 0);

	if (!g->buffers || index >= g->buffers->count || p->value != slot_token(g, index))
		return -ESTALE;
	if (display_held(g->buffers->display, p->value))
		return -EBUSY;
	const struct host_buffer *slot = &g->buffers->slots[index];
	if (!bo || !slot->size || p->size != slot->size || slot->size > HGPU_MAX_BO ||
	    slot->size > HGPU_MAX_BYTES - g->bytes)
		return -EINVAL;
	if ((p->flags & ~HK_ALIGN_MASK) || (p->flags >> 16) > 21)
		return -EOPNOTSUPP;
	struct hk_import_dmabuf local = { .fd = slot->fd };
	struct hk_import req = { .type = HK_DMABUF, .priv = (uintptr_t)&local,
		.priv_len = sizeof(local), .flags = p->flags };
	if (ioctl(g->fd, HK_IMPORT, &req))
		return -errno;
	struct hk_info info = { .id = req.id };
	int rc;
	if (ioctl(g->fd, HK_INFO, &info))
		rc = -errno;
	else if (!req.id || info.id != req.id || !info.gpuaddr || info.size != slot->size ||
		 info.gpuaddr > UINT64_MAX - slot->size)
		rc = -EPROTO;
	else {
		track_bo(g, bo, p, &info, NULL, ANDROID_DMABUF);
		bo->token = p->value;
		bo->mapping = ++g->next_mapping;
		g->external_imports++;
		trace_mapping(g, "import", bo);
		return 0;
	}
	drop_id(g->fd, req.id);
	return rc;
}

static int flush_external(struct gpu_backend *g, const struct hgpu_packet *p)
{
	const struct gpu_buffer *bo = find_bo(g, p->id);

	if (!p->id || !bo || bo->source != ANDROID_DMABUF || p->size != bo->size)
		return -EINVAL;
	struct hk_sync_obj obj = { .id = bo->id, .length = bo->size, .op = HK_CACHE_FLUSH };
	struct hk_obj_sync req = { .objs = (uintptr_t)&obj, .obj_len = sizeof(obj), .count = 1 };
	return ioctl(g->fd, HK_OBJ_SYNC, &req) ? -errno : 0;
}

/* KGSL pins exactly the pages that mmap populated for this allocation.
 * WB+IOCOHERENT is mandatory: the Guest maps the same RAM as normal WB. */
static int import_bo(struct gpu_backend *g, struct hgpu_packet *p, uint64_t serial)
{
	struct gpu_buffer *bo = find_bo(g, 0);
	uint64_t size = p->size, flags = p->flags;
	uint64_t useraddr;
	struct hk_import req = { .priv = (uintptr_t)&useraddr, .priv_len = size,
		.flags = flags | HK_WRITEBACK | HK_COHERENT, .type = HK_USER_ADDR };
	int rc;

	if (!bo || !size || size > HGPU_MAX_BO || size % HGPU_PAGE_SIZE ||
	    size > HGPU_MAX_BYTES - g->bytes || !serial || serial > INT64_MAX / HGPU_PAGE_SIZE)
		return -EINVAL;
	if (p->value != HGPU_ALLOC_NATIVE && p->value != HGPU_ALLOC_DMABUF)
		return -EINVAL;
	if ((p->value == HGPU_ALLOC_DMABUF && (flags & ~HK_ALIGN_MASK)) ||
	    (flags & ~HK_ALLOWED_FLAGS) || ((flags & HK_ALIGN_MASK) >> 16) > 21)
		return -EOPNOTSUPP;
	void *map = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, g->transport,
			 (off_t)(serial * HGPU_PAGE_SIZE));
	if (map == MAP_FAILED)
		return -errno;
	useraddr = (uintptr_t)map;
	if (ioctl(g->fd, HK_IMPORT, &req)) {
		rc = -errno;
		goto fail;
	}
	struct hk_info info = { .id = req.id };
	if (ioctl(g->fd, HK_INFO, &info)) {
		rc = -errno;
		goto release;
	}
	if (!req.id || info.id != req.id || !info.gpuaddr || info.size != size ||
	    info.gpuaddr > UINT64_MAX - size ||
	    (info.flags & (HK_COHERENT | HK_WRITEBACK)) != (HK_COHERENT | HK_WRITEBACK) ||
	    ((flags & HK_LOW_VA) && info.gpuaddr > (1ULL << 32) - size)) {
		rc = -EOPNOTSUPP;
		goto release;
	}
	track_bo(g, bo, p, &info, map, p->value == HGPU_ALLOC_DMABUF ? GUEST_DMABUF : NATIVE_BO);
	if (bo->source == GUEST_DMABUF)
		g->guest_imports++;
	return 0;
release:
	drop_id(g->fd, req.id);
fail:
	munmap(map, size);
	return rc;
}

/* The client mutex serializes ring submissions with display barriers.
 * Clear on every successful submit, even across timestamp wrap or ID reuse.
 */
static void publish_retirement(struct gpu_backend *g, uint32_t id, uint64_t word)
{
	if (g->ring.map)
		__atomic_store_n(&g->ring.map->retired[id % HGPU_MAX_CONTEXTS],
				 word, __ATOMIC_RELEASE);
}

static int create_context(struct gpu_backend *g, struct hgpu_packet *p)
{
	struct gpu_context *slot = find_ctx(g, 0);
	struct hk_create req = { .flags = HK_NORMAL_CONTEXT };

	if (p->flags != HK_NORMAL_CONTEXT)
		return -EOPNOTSUPP;
	if (!slot)
		return -ENOSPC;
	if (ioctl(g->fd, HK_CREATE, &req))
		return -errno;
	if (!req.context)
		return -EIO;
	publish_retirement(g, req.context, 0);
	slot->id = req.context;
	p->context = req.context;
	p->flags = req.flags;
	return 0;
}

static void retire(struct gpu_backend *g, struct gpu_context *ctx, uint32_t timestamp)
{
	/* A successful wait on the newest timestamp retires the whole ordered
	 * prefix. Equality also works across 32-bit KGSL timestamp wrap.
	 */
	if (ctx->submitted && ctx->latest == timestamp) {
		publish_retirement(g, ctx->id, ((uint64_t)ctx->id << 32) | timestamp);
		g->retired += ctx->pending;
		ctx->pending = 0;
	}
}

static int wait_timestamp(struct gpu_backend *g, uint32_t context,
			  uint32_t timestamp, uint64_t timeout)
{
	struct hk_wait req = { context, timestamp, timeout > 1500 ? 1500 : timeout };
	struct gpu_context *ctx = find_ctx(g, context);
	if (!context || !ctx)
		return -ENOENT;
	if (ctx->submitted && !ctx->pending && ctx->latest == timestamp)
		return 0;
	if (ioctl(g->fd, HK_WAIT, &req))
		return -errno;
	g->waits++;
	retire(g, ctx, timestamp);
	return 0;
}

static int drain_context(struct gpu_backend *g, struct gpu_context *ctx)
{
	if (!ctx->pending)
		return 0;
	int rc = wait_timestamp(g, ctx->id, ctx->latest, 1500);
	if (!rc)
		return 0;
	fprintf(stderr, "kgsl: context=%u completion failed (%d), stopping VM\n", ctx->id, rc);
	g->failed = true;
	return -ESHUTDOWN;
}

/* Commands may reference more than their top-level IBs. Without decoding
 * them a BO release or scanout must cover all contexts in the owner.
 */
static int drain_client(struct gpu_backend *g)
{
	if (g->failed)
		return -ESHUTDOWN;
	for (unsigned i = 0; i < HGPU_MAX_CONTEXTS; i++)
		if (drain_context(g, &g->context[i]))
			return -ESHUTDOWN;
	return 0;
}

static int submit(struct gpu_backend *g, struct hgpu_packet *p,
		  const struct hgpu_ib *ibs, unsigned count)
{
	struct hk_command list[HGPU_MAX_SUBMIT_IB];
	struct hk_submit req = { .flags = HK_SUBMIT_IB, .context = p->context,
		.cmdlist = (uintptr_t)list, .cmdsize = sizeof(list[0]), .numcmds = count };

	struct gpu_context *ctx = find_ctx(g, p->context);
	if (!count || count > HGPU_MAX_SUBMIT_IB || !p->context || !ctx)
		return -EINVAL;
	for (unsigned i = 0; i < count; i++) {
		const struct hgpu_ib *ib = &ibs[i];
		const struct gpu_buffer *bo = find_bo(g, ib->id);

		if (!bo || bo->deferred || bo->source != NATIVE_BO || !ib->id || !ib->bytes ||
		    ((ib->addr | ib->bytes) & 3) ||
		    ib->addr < bo->addr || ib->bytes > bo->size ||
		    ib->addr - bo->addr > bo->size - ib->bytes)
			return -EINVAL;
		list[i] = (struct hk_command){ .gpuaddr = ib->addr, .size = ib->bytes,
			.flags = HK_IB, .id = ib->id };
	}
	/* KGSL orders submissions within one context. Cross-context
	 * dependencies must be resolved before a new submit.
	 */
	if (p->id && p->id != p->context) {
		int rc = wait_timestamp(g, p->id, p->timestamp, 500);
		if (rc)
			return rc;
	}
	if (ioctl(g->fd, HK_SUBMIT, &req))
		return -errno;
	publish_retirement(g, ctx->id, 0);
	g->submits++;
	p->timestamp = req.timestamp;
	ctx->submitted = true;
	ctx->latest = req.timestamp;
	ctx->pending++;
	if (g->ring.map)
		return 0;
	return drain_context(g, ctx);
}

/* One in-flight list per client. A new first packet supersedes any
 * abandoned prefix. Only the final fragment may submit work or wait. */
static int submit_batch(struct gpu_backend *g, struct hgpu_packet *p)
{
	struct gpu_batch *b = &g->batch;
	unsigned offset = b->used;
	b->used = 0;
	if (!p->value || p->flags || p->size <= HGPU_MAX_IB || p->size > HGPU_MAX_SUBMIT_IB ||
	    p->addr >= p->size || !p->count || p->count > HGPU_MAX_IB ||
	    p->count > p->size - p->addr ||
	    (p->count != HGPU_MAX_IB && p->addr + p->count != p->size))
		return -EINVAL;
	if (!p->addr) {
		b->id = p->value;
		b->total = p->size;
		b->context = p->context;
		b->wait_context = p->id;
		b->timestamp = p->timestamp;
		offset = 0;
	} else if (p->addr != offset || b->id != p->value || b->total != p->size ||
		   b->context != p->context || b->wait_context != p->id || b->timestamp != p->timestamp) {
		return -ESTALE;
	}
	memcpy(b->ib + offset, p->ib, p->count * sizeof(*p->ib));
	if (offset + p->count < b->total) {
		b->used = offset + p->count;
		return 0;
	}
	return submit(g, p, b->ib, b->total);
}

/* Slow control operations and the ring worker share the process-local BO
 * and context tables. No KGSL callback may unmap or join its own ring.
 */
static int client_request(struct gpu_backend *g, struct hgpu_packet *p, uint64_t serial)
{
	if (p->op == HGPU_SUBMIT_BATCH)
		return submit_batch(g, p);
	g->batch.used = 0;
	switch (p->op) {
	case HGPU_PROPERTY:
		return get_property(g, p);
	case HGPU_BUFFER_IMPORT:
		return import_external(g, p);
	case HGPU_BUFFER_FLUSH:
		if (drain_client(g))
			return -ESHUTDOWN;
		return flush_external(g, p);
	case HGPU_ALLOC:
		return import_bo(g, p, serial);
	case HGPU_FREE: {
		struct gpu_buffer *bo = find_bo(g, p->id);
		if (!bo || !p->id)
			return -ENOENT;
		if (p->value == HGPU_FREE_TRY && g->ring.map && bo->source == NATIVE_BO) {
			for (unsigned i = 0; i < HGPU_MAX_CONTEXTS; i++) {
				if (!g->context[i].pending)
					continue;
				bo->deferred = true;
				p->value = HGPU_FREE_DEFERRED;
				return 0;
			}
		}
		if (drain_client(g))
			return -ESHUTDOWN;
		int rc = drop_id(g->fd, bo->id);
		if (!rc)
			unmap_bo(g, bo);
		return rc;
	}
	case HGPU_CREATE:
		return create_context(g, p);
	case HGPU_DESTROY: {
		struct gpu_context *slot = find_ctx(g, p->context);
		struct hk_destroy req = { .context = p->context };
		if (!slot || !p->context)
			return -ENOENT;
		if (drain_context(g, slot))
			return -ESHUTDOWN;
		if (ioctl(g->fd, HK_DESTROY, &req))
			return -errno;
		publish_retirement(g, slot->id, 0);
		*slot = (struct gpu_context){0};
		return 0;
	}
	case HGPU_SUBMIT:
		return p->count > HGPU_MAX_IB ? -EINVAL : submit(g, p, p->ib, p->count);
	case HGPU_WAIT:
		return wait_timestamp(g, p->context, p->timestamp, p->value);
	case HGPU_TIMESTAMP: {
		struct hk_timestamp t = { .context = p->context, .type = p->value };
		struct gpu_context *ctx = find_ctx(g, p->context);
		if (!p->context || !ctx || p->value < 1 || p->value > 3)
			return -EINVAL;
		if (ioctl(g->fd, HK_TIMESTAMP, &t))
			return -errno;
		if (t.type == 2) /* KGSL_TIMESTAMP_RETIRED */
			retire(g, ctx, t.timestamp);
		p->timestamp = t.timestamp;
		return 0;
	}
	default:
		return -EOPNOTSUPP;
	}
}

static int dispatch_client(struct gpu_backend *g, struct hgpu_packet *p, uint64_t serial)
{
	pthread_mutex_lock(&g->lock);
	int rc = g->failed ? -ESHUTDOWN : client_request(g, p, serial);
	pthread_mutex_unlock(&g->lock);
	return rc;
}

int gpu_ring_dispatch(struct gpu_backend *g, struct hgpu_packet *p, uint64_t serial)
{
	return dispatch_client(g, p, serial);
}

int gpu_request(struct gpu_backend *g, struct hgpu_packet *p, __u64 serial)
{
	if (!g)
		return -ENODEV;
	struct display *display = g->buffers ? g->buffers->display : NULL;
	if (p->op == HGPU_RESET) {
		if (close_workers(g))
			return -ESHUTDOWN;
		if (close_client(g))
			return -ESHUTDOWN;
		if (display_drain(display))
			return -ESHUTDOWN;
		if (g->epoch == UINT32_MAX)
			return -EOVERFLOW;
		g->epoch++;
		return 0;
	}
	if (p->op == HGPU_BUFFER_QUERY)
		return query_buffer(g, p);
	if (display && p->op == HGPU_DISPLAY_FLIP && p->value) {
		uint32_t index = (uint32_t)p->value - 1;
		if (index >= g->buffers->count)
			return -ESTALE;
		if (scanout_barrier(g, p, index))
			return -ESHUTDOWN;
	}
	if (g->trace_scanout && p->op == HGPU_DISPLAY_FLIP) {
		uint64_t token = p->value;
		int rc = display_request(display, g->epoch, p);
		if (!rc)
			fprintf(stderr, "scan-map flip token=%llu serial=%llu\n",
				(unsigned long long)token, (unsigned long long)p->value);
		return rc;
	}
	if (p->op == HGPU_INPUT || (p->op >= HGPU_DISPLAY_INFO && p->op <= HGPU_DISPLAY_STATUS))
		return display_request(display, g->epoch, p);
	if (display && g->buffers->app_uid)
		return route_client(g, p, serial);
	if (p->op == HGPU_OPEN) {
		if (p->session || g->fd >= 0)
			return -EBUSY;
		if (g->serial == UINT32_MAX)
			return -EOVERFLOW;
		g->fd = open("/dev/kgsl-3d0", O_RDWR | O_CLOEXEC | O_NOFOLLOW);
		if (g->fd < 0)
			return -errno;
		p->session = ++g->serial;
		p->id = g->features ? HGPU_RING_VERSION : 0;
		p->flags = g->features;
		p->value = g->features ? ((uint64_t)g->epoch << 32) | g->serial : 0;
		return 0;
	}
	if (g->fd < 0 || p->session != g->serial)
		return -ESTALE;

	if (p->op == HGPU_CLOSE)
		return close_client(g);
	if (p->op == HGPU_RING_ATTACH) {
		uint64_t generation = ((uint64_t)g->epoch << 32) | g->serial;
		if (!g->features || p->size != HGPU_RING_BYTES || p->value != generation)
			return -EINVAL;
		return gpu_ring_start(&g->ring, g, g->transport, serial, generation, g->features,
				      g->util_min);
	}
	int rc = dispatch_client(g, p, serial);
	if (rc == -ESHUTDOWN)
		close_client(g);
	return rc;
}
