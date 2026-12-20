/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef HOSTED_GPU_RING_H
#define HOSTED_GPU_RING_H
#include <linux/types.h>
#include "hosted-gpu.h"

#define HGPU_RING_VERSION 1U
#define HGPU_RING_ENTRIES 256U
#define HGPU_RING_FEATURE_BATCH  (1U << 0)
#define HGPU_RING_FEATURE_ASYNC  (1U << 1)

struct hgpu_ring_entry {
	__u32 op, flags;
	__u64 sequence;
	struct hgpu_packet packet;
};

struct hgpu_ring_completion {
	__u64 sequence;
	__s32 status;
	__u32 timestamp;
};

struct hgpu_ring {
	__u32 version, entries;
	__u32 features, reserved;
	__u32 request_head, request_tail;
	__u32 completion_head, completion_tail;
	__u64 generation;
	struct hgpu_ring_entry requests[HGPU_RING_ENTRIES];
	struct hgpu_ring_completion completions[HGPU_RING_ENTRIES];
};
#endif
