// SPDX-License-Identifier: GPL-2.0-only
#include <linux/mm.h>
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
	    READ_ONCE(ring->kicks))
		return -EINVAL;
	state->ring = ring;
	return 0;
}

int hosted_gpu_ring_bind(struct hosted_gpu_ring_state *state, u64 fd)
{
	struct eventfd_ctx *ctx;

	if (!state->ring || state->kick || fd > INT_MAX)
		return -EINVAL;
	ctx = eventfd_ctx_fdget(fd);
	if (IS_ERR(ctx))
		return PTR_ERR(ctx);
	state->kick = ctx;
	return 0;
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

void hosted_gpu_ring_reset(struct hosted_gpu_ring_state *state)
{
	if (state->kick)
		eventfd_ctx_put(state->kick);
	state->kick = NULL;
	state->ring = NULL;
	state->generation = 0;
}
