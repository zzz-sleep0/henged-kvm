// SPDX-License-Identifier: GPL-2.0-only
/* Each worker runs in the process which owns the KGSL fd and its VA space.
 * Only idle wakeups go through /dev/hkvm. Request payloads never leave RAM.
 */
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <sys/eventfd.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

#include "gpu-ring.h"
#include "util-hint.h"
#include "../abi/hosted-io.h"

_Static_assert(!(HGPU_RING_ENTRIES & HGPU_RING_MASK), "ring must be a power of two");
_Static_assert(sizeof(struct hgpu_ring_entry) == 456, "request ABI");
_Static_assert(sizeof(struct hgpu_ring_completion) == 48, "completion ABI");

static int send_notice(int fd, unsigned type, uint64_t id, uint64_t slot)
{
	struct hosted_io_header msg = { HIO_VERSION, type, 0, id, slot };
	ssize_t n;

	do {
		n = write(fd, &msg, sizeof(msg));
	} while (n < 0 && errno == EINTR);
	return n == sizeof(msg) ? 0 : n < 0 ? -errno : -EIO;
}

/* Never dispatch an operation until its completion space is reserved.
 * The Guest publishes one logical group at a time. A stale head or a
 * lost completion must not cause a second submission of the same IBs.
 */
static int consume(struct gpu_ring_worker *w, uint32_t head)
{
	struct hgpu_ring *r = w->map;
	uint32_t tail = w->sequence;
	uint32_t count = head - tail;
	uint64_t serial = r->map_serial;

	if (count > HGPU_RING_ENTRIES ||
	    (serial && (count != 1 || r->map_head != head || !r->map_bytes)) ||
	    __atomic_load_n(&r->generation, __ATOMIC_ACQUIRE) != w->generation ||
	    __atomic_load_n(&r->completion_tail, __ATOMIC_ACQUIRE) != tail ||
	    __atomic_load_n(&r->completion_head, __ATOMIC_RELAXED) != tail ||
	    __atomic_load_n(&r->request_tail, __ATOMIC_RELAXED) != tail)
		return -EPROTO;
	for (uint32_t i = 0; i < count; i++)
		if (r->requests[(tail + i) & HGPU_RING_MASK].sequence != w->sequence + i + 1)
			return -EPROTO;
	for (uint32_t i = 0; i < count; i++) {
		unsigned slot = (tail + i) & HGPU_RING_MASK;
		const struct hgpu_packet *in = &r->requests[slot].packet;
		struct hgpu_packet *p = (struct hgpu_packet *)in;
		int rc = -EINVAL;

		/* The KO issues the mmap serial and publishes exactly one ALLOC.
		 * A normal producer publication cannot authorize a mapping.
		 */
		if (hgpu_ring_op(p->op) && (p->op == HGPU_ALLOC) == !!serial &&
		    (!serial || p->size == r->map_bytes) && p->session == (uint32_t)w->generation &&
		    !p->status && !p->reserved && p->count <= HGPU_MAX_IB) {
			rc = gpu_ring_dispatch(w->client, p, serial);
		}
		if (rc == -ESHUTDOWN)
			return rc;
		if (serial) {
			r->map_status = rc;
			if (!rc)
				w->allocations++;
		}
		r->completions[slot] = (struct hgpu_ring_completion){
			.sequence = w->sequence + i + 1, .status = rc,
			.timestamp = p->timestamp, .id = p->id, .context = p->context,
			.flags = p->flags, .size = p->size,
			.value = p->op == HGPU_ALLOC ? p->addr : p->value,
		};
	}
	w->sequence += count;
	w->groups++;
	__atomic_store_n(&r->request_tail, head, __ATOMIC_RELAXED);
	__atomic_store_n(&r->completion_head, head, __ATOMIC_RELEASE);
	return 0;
}

static int notify_waiter(struct gpu_ring_worker *w)
{
	/*
	 * The common path has no Guest waiter. Do the cheap acquire first and
	 * pay for the full fence only when a waiter is actually publishing the
	 * sleep handshake. This preserves the waiter-store/smp_mb pairing while
	 * removing a global fence from every GPU group completion.
	 */
	if (!__atomic_load_n(&w->map->waiter, __ATOMIC_ACQUIRE))
		return 0;
	/* Pairs with the KO's waiter store followed by smp_mb(). */
	__atomic_thread_fence(__ATOMIC_SEQ_CST);
	if (!__atomic_load_n(&w->map->waiter, __ATOMIC_ACQUIRE))
		return 0;
	w->notifications++;
	return send_notice(w->transport, HIO_GPU_RING_DONE, w->generation, 0);
}

static uint64_t monotonic_ns(void)
{
	struct timespec ts;

	if (clock_gettime(CLOCK_MONOTONIC, &ts))
		return 0;
	return (uint64_t)ts.tv_sec * 1000000000 + ts.tv_nsec;
}

static void *ring_loop(void *arg)
{
	struct gpu_ring_worker *w = arg;
	struct hgpu_ring *r = w->map;
	uint64_t last = 0, until = 0;
	unsigned spins = 0, budget = 0;
	int rc = 0;

	while (!__atomic_load_n(&w->stop, __ATOMIC_ACQUIRE)) {
		uint32_t head = __atomic_load_n(&r->request_head, __ATOMIC_ACQUIRE);

		/* Check once per dispatch or wake, outside the busy poll. Only
		 * the thread itself updates its own scheduling attributes. */
		if ((!spins || head != (uint32_t)w->sequence) &&
		    __atomic_load_n(&w->pending_hint, __ATOMIC_RELAXED)) {
			int hint = __atomic_exchange_n(&w->pending_hint, 0, __ATOMIC_ACQUIRE);
			int err = util_hint(&w->util_min, hint > 0 ? hint : 0);
			if (err)
				fprintf(stderr, "foreground: ring uclamp failed (%d)\n", err);
		}
		if (head != (uint32_t)w->sequence) {
			uint64_t arrival = monotonic_ns();
			uint64_t gap = last && arrival >= last ? arrival - last : UINT64_MAX;

			if (spins)
				w->poll_hits++;
			budget = gpu_poll_budget(budget, gap);
			rc = consume(w, head);
			if (!rc)
				rc = notify_waiter(w);
			if (rc)
				break;
			/* Also bound iterations if the clock stalls. */
			last = monotonic_ns();
			until = last + budget;
			spins = last ? 524288 : 0;
			continue;
		}
		if (spins) {
			if (!(--spins & 255)) {
				uint64_t now = monotonic_ns();

				if (now >= until || now < last)
					spins = 0;
			}
			continue;
		}
		__atomic_store_n(&r->sleeping, 1, __ATOMIC_RELEASE);
		/* Recheck after advertising sleep. A racing kick either
		 * observes sleeping or has already published request_head.
		 */
		__atomic_thread_fence(__ATOMIC_SEQ_CST);
		if (__atomic_load_n(&r->request_head, __ATOMIC_ACQUIRE) == head &&
		    !__atomic_load_n(&w->stop, __ATOMIC_ACQUIRE)) {
			eventfd_t kicks;
			int ret;

			do {
				ret = eventfd_read(w->kick, &kicks);
			} while (ret && errno == EINTR);
			if (ret) {
				rc = -errno;
				break;
			}
			w->wakeups++;
		}
		__atomic_store_n(&r->sleeping, 0, __ATOMIC_RELEASE);
	}
	if (rc) {
		__atomic_store_n(&r->error, rc, __ATOMIC_RELEASE);
		notify_waiter(w);
	}
	/* Read once on exit, off the request path. Includes dispatch work. */
	struct timespec cpu;
	if (!clock_gettime(CLOCK_THREAD_CPUTIME_ID, &cpu))
		w->cpu_us = (uint64_t)cpu.tv_sec * 1000000 + cpu.tv_nsec / 1000;
	return NULL;
}

int gpu_ring_start(struct gpu_ring_worker *w, struct gpu_backend *client, int transport,
		   uint64_t serial, uint64_t generation, uint32_t features, unsigned util_min)
{
	struct hgpu_ring *r;
	int rc;

	if (w->map || !generation || !serial || serial > INT64_MAX / HGPU_PAGE_SIZE ||
	    !(features & HGPU_RING_FEATURE_BATCH) || (features & ~HGPU_RING_FEATURES))
		return -EINVAL;
	r = mmap(NULL, HGPU_RING_BYTES, PROT_READ | PROT_WRITE, MAP_SHARED,
		 transport, (off_t)(serial * HGPU_PAGE_SIZE));
	if (r == MAP_FAILED)
		return -errno;
	if (r->version != HGPU_RING_VERSION || r->entries != HGPU_RING_ENTRIES ||
	    r->features != features || r->generation != generation || r->sleeping ||
	    r->request_head || r->request_tail || r->completion_head ||
	    r->completion_tail || r->waiter || r->error || r->kicks ||
	    r->map_head || r->map_bytes || r->map_serial || r->map_status || r->reserved) {
		rc = -EPROTO;
		goto unmap;
	}
	int kick = eventfd(0, EFD_CLOEXEC);
	if (kick < 0) {
		rc = -errno;
		goto unmap;
	}
	rc = send_notice(transport, HIO_GPU_RING_BIND, serial, kick);
	if (!rc) {
		*w = (struct gpu_ring_worker){ .map = r, .client = client,
			.transport = transport, .kick = kick, .generation = generation,
			.util_min = util_min };
		rc = -pthread_create(&w->thread, NULL, ring_loop, w);
		if (!rc)
			return 0;
		w->map = NULL;
	}
	close(kick);
unmap:
	munmap(r, HGPU_RING_BYTES);
	return rc;
}

/* The control thread also serializes ring start and stop. Coalesce quick
 * detach/attach cycles and wake a sleeping ring without a fake request. */
void gpu_ring_hint(struct gpu_ring_worker *w, int hint)
{
	if (!w->map)
		return;
	__atomic_store_n(&w->pending_hint, hint, __ATOMIC_RELEASE);
	while (eventfd_write(w->kick, 1)) {
		if (errno != EINTR) {
			perror("foreground: ring wake");
			break;
		}
	}
}

int gpu_ring_stop(struct gpu_ring_worker *w)
{
	if (!w->map)
		return 0;
	__atomic_store_n(&w->stop, true, __ATOMIC_RELEASE);
	while (eventfd_write(w->kick, 1) && errno == EINTR)
		continue;
	pthread_join(w->thread, NULL);
	int rc = w->map->error ? -ESHUTDOWN : 0;
	fprintf(stderr, "kgsl-ring: session=%u packets=%llu groups=%llu kicks=%llu wakeups=%llu notifications=%llu allocations=%llu error=%d poll_hits=%llu cpu_us=%llu\n",
		(unsigned)w->generation, (unsigned long long)w->sequence,
		(unsigned long long)w->groups, (unsigned long long)w->map->kicks,
		(unsigned long long)w->wakeups,
		(unsigned long long)w->notifications, (unsigned long long)w->allocations,
		w->map->error, (unsigned long long)w->poll_hits,
		(unsigned long long)w->cpu_us);
	close(w->kick);
	munmap(w->map, HGPU_RING_BYTES);
	w->map = NULL;
	return rc;
}
