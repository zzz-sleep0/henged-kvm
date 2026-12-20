/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef HOSTED_KO_GPU_RING_H
#define HOSTED_KO_GPU_RING_H
#include "../../abi/hosted-gpu-ring.h"

struct hosted_gpu_ring_state {
	struct hgpu_ring *ring;
	__u64 generation;
};

int hosted_gpu_ring_init(struct hosted_gpu_ring_state *state,
			 struct hgpu_ring *ring, __u64 generation);
void hosted_gpu_ring_reset(struct hosted_gpu_ring_state *state, __u64 generation);
int hosted_gpu_ring_has_requests(const struct hosted_gpu_ring_state *state);

#endif
