// SPDX-License-Identifier: GPL-2.0-only
/* Run with check-wait-reuse.sh. Every miss must reach the mock worker. */
#include <assert.h>
#include <errno.h>
#include <limits.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "hosted-gpu-ring.h"
#include "kgsl-info.h"
#include "kgsl-native.h"

typedef __u32 u32;
typedef __u64 u64;
struct mutex { bool held; };
struct xarray { unsigned long unused; };
#define BIT_ULL(n) (1ULL << (n))
#define BITS_PER_TYPE(t) (sizeof(t) * CHAR_BIT)
#define MAX_ERRNO 4095
#define READ_ONCE(x) (x)
#define smp_load_acquire(p) __atomic_load_n(p, __ATOMIC_ACQUIRE)
#define smp_store_release(p, v) __atomic_store_n(p, v, __ATOMIC_RELEASE)
#define lockdep_assert_held(p) assert((p)->held)
#define cpu_relax() ((void)0)
#define virt_to_phys(p) ((uintptr_t)(p))
static int hosted_gpu_call(u32 op, u64 generation, u64 end);
#include "guest-ring.inc"

static struct hgpu_ring ring;
static struct gpu_client client;
static int status;
static u32 result;
static bool bad_sequence;

static void start(void)
{
	status = 0;
	result = 0;
	bad_sequence = false;
	memset(&ring, 0, sizeof(ring));
	memset(&client, 0, sizeof(client));
	client.lock.held = true;
	client.ring = &ring;
	client.generation = ring.generation = 42;
	ring.sleeping = 1;
}

static int hosted_gpu_call(u32 op, u64 generation, u64 end)
{
	assert(op == HGPU_RING_KICK && generation == ring.generation);
	assert(end == ring.request_head && end != ring.request_tail);
	for (u32 i = ring.request_tail; i != (u32)end; i++) {
		struct hgpu_packet *p = &ring.requests[i & HGPU_RING_MASK].packet;
		struct hgpu_ring_completion *d = &ring.completions[i & HGPU_RING_MASK];
		*d = (struct hgpu_ring_completion){
			.sequence = ring.requests[i & HGPU_RING_MASK].sequence + bad_sequence,
			.status = status, .timestamp = p->timestamp, .id = p->id,
			.context = p->context, .value = p->value,
		};
		if (p->op == HGPU_TIMESTAMP)
			d->timestamp = result;
		if (p->op == HGPU_PROPERTY)
			d->value = result;
		if (!status && (p->op == HGPU_SUBMIT || p->op == HGPU_SUBMIT_BATCH ||
				p->op == HGPU_CREATE || p->op == HGPU_DESTROY))
			ring.retired[p->context % HGPU_MAX_CONTEXTS] = 0;
	}
	ring.request_tail = ring.completion_head = end;
	return 0;
}

/* An unexpected dispatch fails even if the worker would return success. */
static u32 request(u32 op, u32 ctx, u32 stamp, u32 value, int expected, bool local)
{
	struct hgpu_packet p = { .op = op, .context = ctx, .timestamp = stamp,
		.id = op == HGPU_PROPERTY ? HK_RESET_STAT : 0, .value = value };
	u64 seq = client.sequence, kicks = ring.kicks;

	status = expected;
	assert(transact(&client, &p, NULL) == expected);
	assert(client.sequence == seq + !local && ring.kicks == kicks + !local);
	if (op == HGPU_WAIT)
		assert(p.timestamp == stamp);
	return p.timestamp;
}

static void submit(u32 ctx, u32 stamp)
{
	request(HGPU_SUBMIT, ctx, stamp, 0, 0, false);
}

static void wait_for(u32 ctx, u32 stamp, int rc, bool local)
{
	request(HGPU_WAIT, ctx, stamp, UINT_MAX, rc, local);
}

static void repeated_waits(void)
{
	start();
	submit(1, 10);
	request(HGPU_WAIT, 1, 10, 1, -ETIMEDOUT, false);
	wait_for(1, 10, 0, false);
	submit(1, 12);
	wait_for(1, 10, 0, true);
	wait_for(1, 11, 0, false); /* Never submitted on this file. */
	wait_for(1, 11, 0, false);
	wait_for(1, 13, 0, false);
	submit(1, 13);
	wait_for(1, 13, -ETIMEDOUT, false);
	request(HGPU_WAIT, 1, 12, 1, 0, false); /* Late fence completion. */
	wait_for(1, 12, 0, true);
	result = 12;
	assert(request(HGPU_TIMESTAMP, 1, 0, 2, 0, false) == 12);
	result = 13;
	request(HGPU_TIMESTAMP, 1, 0, 1, 0, false);
	request(HGPU_TIMESTAMP, 1, 0, 3, 0, false);
	wait_for(1, 13, -ETIMEDOUT, false);
	request(HGPU_TIMESTAMP, 1, 0, 2, 0, false);
	assert(request(HGPU_TIMESTAMP, 1, 0, 2, 0, true) == 13);
	wait_for(1, 13, 0, true);
}

static void lifetimes(void)
{
	start();
	submit(2, 1);
	ring.retired[2] = (2ULL << 32) | 1;
	request(HGPU_SUBMIT_BATCH, 2, 64, 0, 0, false);
	wait_for(2, 1, 0, true); /* Last bit, captured before the batch. */
	submit(2, 65);
	wait_for(2, 1, 0, false);
	ring.retired[2] = (34ULL << 32) | 65;
	wait_for(2, 65, -ETIMEDOUT, false);
	ring.retired[2] = (2ULL << 32) | 64;
	wait_for(2, 65, 0, false);
	submit(34, 65); /* Hashed slot collision. */
	wait_for(34, 65, 0, false);
	wait_for(2, 65, 0, false);
	wait_for(34, 65, 0, true);
	request(HGPU_DESTROY, 34, 0, 0, 0, false);
	wait_for(34, 65, -ENOENT, false);
	submit(34, 65);
	wait_for(34, 65, 0, false);
	request(HGPU_CREATE, 34, 0, 0, 0, false);
	wait_for(34, 65, 0, false);
	submit(34, UINT_MAX);
	wait_for(34, UINT_MAX, 0, false);
	submit(34, 0);
	wait_for(34, UINT_MAX, 0, false);
	wait_for(34, 0, 0, false);
	wait_for(34, 0, 0, true);
	submit(34, 0); /* Duplicate ID starts a fresh window. */
	wait_for(34, 0, 0, false);
	submit(34, 64);
	wait_for(34, 0, 0, false);
}

static void deep_queue(void)
{
	start();
	for (u32 i = 1; i <= 40; i++) {
		submit(3, i);
		if (i % 5 == 1)
			wait_for(3, i, 0, false);
	}
	for (u32 i = 1; i <= 40; i++) {
		wait_for(3, i, 0, i % 5 == 1);
		wait_for(3, i, 0, true);
	}
	/* Test both ends of the window after multiple smaller shifts. */
	submit(3, 64);
	wait_for(3, 1, 0, true);
	wait_for(3, 40, 0, true);
	wait_for(3, 41, 0, false);
	submit(3, 65);
	wait_for(3, 1, 0, false);
	wait_for(3, 2, 0, true);
	wait_for(3, 65, -ETIMEDOUT, false);
}

static void batch_and_wrap(void)
{
	struct hgpu_packet p = { .op = HGPU_SUBMIT_BATCH, .context = 4 };

	start();
	/* Make the two fragments straddle the end of the ring AND the
	 * low 32-bit head. The worker returns the stamp on the final one.
	 */
	client.sequence = ring.request_tail = ring.completion_tail = UINT_MAX - 1;
	submit(4, 21);
	ring.retired[4] = (4ULL << 32) | 21;
	assert(!ring_reserve(&client));
	ring_stage(&client, &p, 0);
	p.timestamp = 23;
	ring_stage(&client, &p, 1);
	p.timestamp = 0;
	assert(!ring_publish(&client, &p, 2, NULL));
	assert(client.sequence == (1ULL << 32) + 1 && p.timestamp == 23);
	assert(ring.completion_tail == 1 && ring.retired[4] == 0);
	wait_for(4, 21, 0, true);
	wait_for(4, 22, 0, false);
	wait_for(4, 23, -ETIMEDOUT, false);
	result = 23;
	request(HGPU_TIMESTAMP, 4, 0, 2, 0, false);
	request(HGPU_WAIT, 4, 23, 0, 0, true);
	/* Even a confirmed newer stamp cannot fill a gap. */
	wait_for(4, 22, 0, false);
}

static void independent_contexts(void)
{
	start();
	submit(1, 42);
	submit(2, 42);
	wait_for(1, 42, 0, false);
	submit(1, 43);
	submit(2, 43);
	wait_for(2, 42, -ETIMEDOUT, false);
	wait_for(1, 42, 0, true);
	wait_for(1, 43, -ETIMEDOUT, false);
	result = 42;
	assert(request(HGPU_TIMESTAMP, 2, 0, 2, 0, false) == 42);
	wait_for(2, 42, 0, true);
	wait_for(2, 43, -ETIMEDOUT, false);
	/* Reset on either context drops the file's history. */
	result = 1;
	request(HGPU_PROPERTY, 2, 0, 0, 0, false);
	wait_for(1, 42, 0, false);
	wait_for(2, 42, 0, false);
	start();
	wait_for(1, 42, -ENOENT, false);
}

static void faults(void)
{
	start();
	submit(1, 7);
	wait_for(1, 7, 0, false);
	submit(1, 8);
	result = 0;
	request(HGPU_PROPERTY, 1, 0, 0, 0, false);
	wait_for(1, 7, 0, true);
	result = 1;
	request(HGPU_PROPERTY, 1, 0, 0, 0, false);
	wait_for(1, 7, 0, false);
	submit(1, 9);
	wait_for(1, 9, 0, false);
	request(HGPU_SUBMIT, 2, 10, 0, -EIO, false);
	wait_for(1, 9, 0, false);
	submit(1, 10);
	wait_for(1, 10, 0, false);
	ring.generation++;
	wait_for(1, 10, -EIO, true);
	ring.generation--;
	ring.error = -ENODEV;
	wait_for(1, 10, -EIO, true);
	ring.error = 0;
	ring.request_tail++;
	wait_for(1, 10, -EIO, true);
	ring.request_tail--;
	ring.completion_tail++;
	wait_for(1, 10, -EIO, true);
	ring.completion_tail--;
	bad_sequence = true;
	struct hgpu_packet p = { .op = HGPU_WAIT, .context = 1, .timestamp = 11 };
	assert(transact(&client, &p, NULL) == -EIO && client.ring_failed);
	wait_for(1, 10, -EIO, true);
}

int main(void)
{
	repeated_waits();
	lifetimes();
	deep_queue();
	batch_and_wrap();
	independent_contexts();
	faults();
	puts("KGSL wait reuse: exact completions, lifecycle and ring errors passed");
	return 0;
}
