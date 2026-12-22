/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef HOSTED_VMM_GPU_RING_H
#define HOSTED_VMM_GPU_RING_H

#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include "../abi/hosted-gpu-ring.h"

/* Predict the next idle gap, excluding dispatch and completion delivery.
 * Grow on near misses, decay after shorter gaps, reset between bursts.
 * All times are in ns. A single wake cannot start a long polling cycle.
 */
static inline unsigned gpu_poll_budget(unsigned previous, uint64_t gap)
{
	if (!previous || gap > 320000)
		return 8000;
	unsigned target = gap + gap / 4 + 8000;
	if (target > 256000)
		target = 256000;
	if (target > previous)
		return target < previous * 2 ? target : previous * 2;
	return previous - (previous - target) / 4;
}

struct gpu_backend;
struct gpu_ring_worker {
	struct hgpu_ring *map;
	struct gpu_backend *client;
	pthread_t thread;
	int transport, kick;
	int pending_hint;
	unsigned util_min;
	bool stop;
	uint64_t generation, sequence;
	uint64_t poll_hits, cpu_us;
	uint64_t groups, wakeups, notifications, allocations;
};

int gpu_ring_start(struct gpu_ring_worker *w, struct gpu_backend *client, int transport,
		   uint64_t serial, uint64_t generation, uint32_t features, unsigned util_min);
void gpu_ring_hint(struct gpu_ring_worker *w, int hint);
int gpu_ring_stop(struct gpu_ring_worker *w);
int gpu_ring_dispatch(struct gpu_backend *client, struct hgpu_packet *packet, uint64_t serial);
#endif
