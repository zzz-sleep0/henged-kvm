/* SPDX-License-Identifier: GPL-2.0-only */
#include "gpu-ring.h"
#include <linux/errno.h>

int hosted_gpu_ring_init(struct hosted_gpu_ring_state *state,
			 struct hgpu_ring *ring, __u64 generation)
{
	if (!state || !ring || ring->version != HGPU_RING_VERSION ||
	    ring->entries != HGPU_RING_ENTRIES)
		return -EINVAL;
	state->ring = ring;
	state->generation = generation;
	return 0;
}

void hosted_gpu_ring_reset(struct hosted_gpu_ring_state *state, __u64 generation)
{
	if (!state || !state->ring)
		return;
	state->ring->request_head = state->ring->request_tail = 0;
	state->ring->completion_head = state->ring->completion_tail = 0;
	state->generation = generation;
	state->ring->generation = generation;
}

int hosted_gpu_ring_has_requests(const struct hosted_gpu_ring_state *state)
{
	return state && state->ring &&
	       state->ring->request_head != state->ring->request_tail;
}
