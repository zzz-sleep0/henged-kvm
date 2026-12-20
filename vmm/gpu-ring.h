/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef HOSTED_VMM_GPU_RING_H
#define HOSTED_VMM_GPU_RING_H

#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include "../abi/hosted-gpu-ring.h"

struct gpu_backend;
struct gpu_ring_worker {
	struct hgpu_ring *map;
	struct gpu_backend *client;
	pthread_t thread;
	int transport, kick;
	bool stop;
	uint64_t generation, sequence;
	uint64_t groups, wakeups, notifications, allocations;
};

int gpu_ring_start(struct gpu_ring_worker *w, struct gpu_backend *client, int transport,
		   uint64_t serial, uint64_t generation, uint32_t features);
int gpu_ring_stop(struct gpu_ring_worker *w);
int gpu_ring_dispatch(struct gpu_backend *client, struct hgpu_packet *packet, uint64_t serial);
#endif
