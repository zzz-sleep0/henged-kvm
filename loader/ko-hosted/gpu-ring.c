// SPDX-License-Identifier: GPL-2.0-only
#ifdef __KERNEL__
#include <linux/mm.h>
#endif
#include "gpu-ring.h"

static_assert(offsetof(struct hgpu_ring, requests) <= PAGE_SIZE);

int hosted_gpu_ring_init(struct hosted_gpu_ring_state *state,
			 struct hgpu_ring *ring, u64 generation)
{
	if (!ring || !generation || state->ring || READ_ONCE(ring->generation) != generation ||
	    READ_ONCE(ring->version) != HGPU_RING_VERSION ||
	    READ_ONCE(ring->entries) != HGPU_RING_ENTRIES ||
	    READ_ONCE(ring->request_head) || READ_ONCE(ring->request_tail) ||
	    READ_ONCE(ring->completion_head) || READ_ONCE(ring->completion_tail) ||
	    READ_ONCE(ring->error) || READ_ONCE(ring->waiter) || READ_ONCE(ring->sleeping) ||
	    READ_ONCE(ring->kicks) || READ_ONCE(ring->map_head) ||
	    READ_ONCE(ring->map_bytes) || READ_ONCE(ring->map_serial) ||
	    READ_ONCE(ring->map_status) || READ_ONCE(ring->reserved))
		return -EINVAL;
	state->ring = ring;
	return 0;
}

int hosted_gpu_ring_bind(struct hosted_gpu_ring_state *state, u64 fd, pid_t owner)
{
	struct eventfd_ctx *ctx;

	if (!state->ring || state->kick || fd > INT_MAX || owner <= 0)
		return -EINVAL;
	ctx = eventfd_ctx_fdget(fd);
	if (IS_ERR(ctx))
		return PTR_ERR(ctx);
	state->kick = ctx;
	state->owner = owner;
	return 0;
}

/* Called with io->lock held. Display workers inherit one transport fd but
 * KGSL associates each address space with its owning process.
 */
struct hosted_gpu_mapping *hosted_gpu_ring_mapping(struct hosted_gpu_ring_state *states,
						   u64 serial, unsigned long bytes, pid_t owner)
{
	unsigned int i;

	if (!serial || !bytes)
		return NULL;
	for (i = 0; i < HGPU_MAX_SESSIONS; i++) {
		struct hosted_gpu_mapping *m = &states[i].mapping;

		if (states[i].waiting && states[i].owner == owner && m->serial == serial &&
		    m->bytes == bytes && !m->mapped)
			return m;
	}
	return NULL;
}

static bool completed(struct hgpu_ring *ring, u32 head)
{
	/* The worker release-publishes the group before issuing a notice. */
	return smp_load_acquire(&ring->completion_head) == head || READ_ONCE(ring->error);
}

/* The caller holds io->lock. Never serialize a GPU wait behind the console,
 * VirtIO or another KGSL client. A waiter pins its slot across the sleep.
 */
long hosted_gpu_ring_kick(struct hosted_gpu_ring_state *state,
			  struct mutex *lock, u32 head)
{
	struct hgpu_ring *ring = state->ring;
	long left = 1;

	lockdep_assert_held(lock);
	/* Acquire the Guest publication before deciding whether to signal. */
	if (state->waiting || !ring || !state->kick ||
	    READ_ONCE(ring->generation) != state->generation ||
	    smp_load_acquire(&ring->request_head) != head ||
	    head - READ_ONCE(ring->completion_tail) > HGPU_RING_ENTRIES)
		return -ESTALE;
	if (!completed(ring, head)) {
		state->waiting = true;
		WRITE_ONCE(ring->waiter, 1);
		/* Pair with worker barriers before checking waiter / request_head.
		 * Either we see its completion or the worker sees our waiter.
		 */
		smp_mb();
		if (!completed(ring, head)) {
			if (READ_ONCE(ring->sleeping))
				eventfd_signal(state->kick, 1);
			mutex_unlock(lock);
			left = wait_event_timeout(state->wait, completed(ring, head), 5 * HZ);
			mutex_lock(lock);
		}
		WRITE_ONCE(ring->waiter, 0);
		state->waiting = false;
	}
	if (!left || READ_ONCE(ring->error) ||
	    READ_ONCE(ring->generation) != state->generation)
		return -ESHUTDOWN;
	return 0;
}

/* Keep the page list private until the exact mmap has completed. The worker
 * can be polling on another core, so the KO must publish request_head last.
 * The client cannot release its pages until we revoke this serial.
 */
long hosted_gpu_ring_alloc(struct hosted_gpu_ring_state *state,
			   struct mutex *lock, u64 pages, u64 serial)
{
	struct hgpu_ring *r = state->ring;
	u32 head, bytes;
	long rc;
	s32 status;

	lockdep_assert_held(lock);
	if (!r || !state->kick || state->waiting || state->mapping.serial ||
	    !pages || !IS_ALIGNED(pages, PAGE_SIZE) || !serial)
		return -EINVAL;
	head = smp_load_acquire(&r->map_head);
	bytes = READ_ONCE(r->map_bytes);
	if (!bytes || bytes > HGPU_MAX_BO || !IS_ALIGNED(bytes, PAGE_SIZE) ||
	    READ_ONCE(r->generation) != state->generation || READ_ONCE(r->error) ||
	    READ_ONCE(r->map_serial) || READ_ONCE(r->request_head) != head - 1 ||
	    READ_ONCE(r->request_tail) != head - 1 || READ_ONCE(r->completion_head) != head - 1 ||
	    READ_ONCE(r->completion_tail) != head - 1)
		return -ESTALE;
	state->mapping = (struct hosted_gpu_mapping){
		.serial = serial, .pages = pages, .bytes = bytes,
	};
	WRITE_ONCE(r->map_status, 1);
	WRITE_ONCE(r->map_serial, serial);
	smp_store_release(&r->request_head, head);
	rc = hosted_gpu_ring_kick(state, lock, head);
	/* A normal negative KGSL result is returned in the completion. Once
	 * published, a missing response or an unbacked success is terminal.
	 */
	status = READ_ONCE(r->map_status);
	if (rc || status > 0 || status < -MAX_ERRNO ||
	    (!status && !state->mapping.mapped) || READ_ONCE(r->map_serial) != serial)
		rc = -ESHUTDOWN;
	state->mapping = (struct hosted_gpu_mapping){};
	WRITE_ONCE(r->map_serial, 0);
	return rc;
}

void hosted_gpu_ring_reset(struct hosted_gpu_ring_state *state)
{
	if (state->kick)
		eventfd_ctx_put(state->kick);
	state->kick = NULL;
	state->ring = NULL;
	state->generation = 0;
	state->owner = 0;
	state->mapping = (struct hosted_gpu_mapping){};
}
