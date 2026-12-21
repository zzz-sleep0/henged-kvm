/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef HOSTED_GPU_RING_H
#define HOSTED_GPU_RING_H
#include <linux/types.h>
#include "hosted-gpu.h"

/* OPEN replies advertise version in id, features in flags and a unique
 * (boot epoch, session) pair in value. Regular KGSL operations require the
 * attached ring. CLOSE/RESET stop the consumer before either side releases
 * the pages.
 */
#define HGPU_RING_VERSION 4U
#define HGPU_RING_ENTRIES 256U
#define HGPU_RING_MASK (HGPU_RING_ENTRIES - 1)
#define HGPU_MAX_SESSIONS 12U
/* FREE.value. Legacy workers echo TRY on immediate success. Only an
 * explicit DEFERRED reply keeps the mapping until a second, normal FREE.
 */
#define HGPU_FREE_TRY 1U
#define HGPU_FREE_DEFERRED 2U

#define HGPU_RING_FEATURE_BATCH  (1U << 0)
#define HGPU_RING_FEATURES HGPU_RING_FEATURE_BATCH

/* Only operations on the live KGSL client can bypass the main loop.
 * The KO publishes ALLOC after registering its page list. Android imports
 * need display ownership checks and lifecycle operations join the worker.
 */
static inline int hgpu_ring_op(__u32 op)
{
	switch (op) {
	case HGPU_PROPERTY:
	case HGPU_ALLOC:
	case HGPU_FREE:
	case HGPU_CREATE:
	case HGPU_DESTROY:
	case HGPU_SUBMIT:
	case HGPU_SUBMIT_BATCH:
	case HGPU_WAIT:
	case HGPU_TIMESTAMP:
	case HGPU_BUFFER_FLUSH:
		return 1;
	default:
		return 0;
	}
}

struct hgpu_ring_entry {
	__u64 sequence;
	struct hgpu_packet packet;
};

struct hgpu_ring_completion {
	__u64 sequence;
	__s32 status;
	__u32 timestamp;
	__u32 id, context;
	__u64 flags, size;
	union {
		__u64 value;
		__u64 addr; /* ALLOC returns the KGSL GPU address */
	};
};

/* One producer (Guest client mutex), one consumer (KGSL worker). Both
 * counters wrap modulo 2^32. Publish a whole batch with release stores
 * to request_head / completion_head and acquire before reading slots.
 * sleeping and waiter implement the two sides of the idle handshake.
 */
struct hgpu_ring {
	__u32 version, entries, features, sleeping;
	__u32 request_head, request_tail;
	__u32 completion_head, completion_tail;
	__u64 generation;
	__u32 waiter;
	__s32 error;
	__u64 kicks; /* Guest groups that needed a KO hostcall */
	/* For ALLOC only. Guest releases map_head, KO issues a unique mmap
	 * serial and releases request_head. The worker reports map_status
	 * before completion_head so the KO can check that success mapped
	 * the requested pages. The list itself never enters the ring.
	 */
	__u32 map_head, map_bytes;
	__u64 map_serial;
	__s32 map_status;
	__u32 reserved;
	struct hgpu_ring_entry requests[HGPU_RING_ENTRIES];
	struct hgpu_ring_completion completions[HGPU_RING_ENTRIES];
	/* Optional v4 tail in existing zeroed page padding. One atomic word:
	 * high 32 bits = nonzero context, low 32 bits = retired latest stamp.
	 * A zero word or a hash collision is a miss, never a reason to wait.
	 */
	__u64 retired[HGPU_MAX_CONTEXTS];
};

#define HGPU_RING_BYTES \
	((sizeof(struct hgpu_ring) + HGPU_PAGE_SIZE - 1) & ~(HGPU_PAGE_SIZE - 1UL))
#endif
