/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef HOSTED_KO_GPU_RING_H
#define HOSTED_KO_GPU_RING_H

#include <linux/eventfd.h>
#include <linux/mutex.h>
#include "../../abi/hosted-gpu-ring.h"

/* The KO touches only the first mapped page. A session owns the eventfd
 * until its worker has joined or the VM has stopped.
 */
struct hosted_gpu_ring_state {
	struct hgpu_ring *ring;
	struct eventfd_ctx *kick;
	wait_queue_head_t wait;
	u64 generation;
	bool waiting;
};

int hosted_gpu_ring_init(struct hosted_gpu_ring_state *state,
			 struct hgpu_ring *ring, u64 generation);
int hosted_gpu_ring_bind(struct hosted_gpu_ring_state *state, u64 fd);
long hosted_gpu_ring_kick(struct hosted_gpu_ring_state *state,
			  struct mutex *lock, u32 head);
void hosted_gpu_ring_reset(struct hosted_gpu_ring_state *state);

#endif
