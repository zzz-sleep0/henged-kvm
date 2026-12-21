/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef HOSTED_GPU_H
#define HOSTED_GPU_H
#include <linux/types.h>

/* Guest -> KO and KO -> userspace. No host VA, fd or ioctl number on the wire.
 * The allocation page list is a separate hostcall argument visible only to the
 * KO. Gaps in the opcode space are reserved. */
#define HGPU_VERSION 1
#define HGPU_MAX_IB 24U /* descriptors per 448-byte packet */
#define HGPU_MAX_SUBMIT_IB 256U /* descriptors per native KGSL submission */
#define HGPU_MAX_BO (32U << 20)
#define HGPU_MAX_BYTES (128U << 20)
#define HGPU_MAX_OBJECTS 2048U
#define HGPU_MAX_CONTEXTS 32U
#define HGPU_PAGE_ENTRIES 511U
#define HGPU_PAGE_SIZE 4096U

/* HGPU_ALLOC.value describes the source of the validated Guest page list.
 * Imported buffers may hold data only. Neither source contains a host fd. */
#define HGPU_ALLOC_NATIVE 0U
#define HGPU_ALLOC_DMABUF 1U

/* Optional scanout. QUERY.flags advertises it only to a capable guest. */
#define HGPU_HAS_DISPLAY 1U
#define HGPU_DISPLAY_READY 1U
#define HGPU_MIN_REFRESH_HZ 24U
#define HGPU_MAX_REFRESH_HZ 240U

enum hgpu_op {
	HGPU_PROBE = 0,
	HGPU_OPEN = 1,
	HGPU_CLOSE = 2,
	HGPU_PROPERTY = 3,
	HGPU_ALLOC = 4,
	HGPU_FREE = 5,
	HGPU_CREATE = 6,
	HGPU_DESTROY = 7,
	HGPU_SUBMIT = 8,
	HGPU_WAIT = 9,
	HGPU_TIMESTAMP = 10,
	HGPU_RESET = 11, /* KO only, at reboot */
	/* Optional VM-scoped buffer table. Never put a host fd on the wire. */
	HGPU_BUFFER_QUERY = 12, /* id=index -> count, size, value=boot token */
	HGPU_BUFFER_IMPORT = 13, /* value=token, size, flags -> id, addr, flags */
	HGPU_BUFFER_FLUSH = 14, /* id, size, one whole imported BO */
	/* -> id=width, context=height, size=pitch bytes, value=Hz (0 for legacy 60 Hz) */
	HGPU_DISPLAY_INFO = 15,
	HGPU_DISPLAY_FLIP = 16, /* addr=previous, value=next token (0=off) -> value=seq */
	HGPU_DISPLAY_STATUS = 17, /* value=seq -> flags=HGPU_DISPLAY_READY or 0 */
	/* One logical submission, contiguous fragments on the same session.
	 * value=batch ID, size=total IBs, addr=first IB index, count=fragment IBs.
	 * The last packet returns the single completion timestamp. */
	HGPU_SUBMIT_BATCH = 18,
	HGPU_INPUT = 19, /* count events in ib[]: id=type, addr=a, bytes=b */
	HGPU_RING_ATTACH = 20, /* size = ring bytes, value = OPEN generation */
	HGPU_RING_KICK = 21, /* register arguments: generation, request head */
	HGPU_RING_ALLOC = 22, /* generation, Guest page list (KO only) */
};

struct hgpu_pages {
	__u64 next;
	__u64 gpa[HGPU_PAGE_ENTRIES];
};

struct hgpu_ib {
	__u64 addr;
	__u32 id, bytes;
};

struct hgpu_packet {
	__u32 op, session;
	__u32 id, context;
	__u64 flags, size, addr, value;
	__u32 timestamp, count;
	__s32 status;
	__u32 reserved;
	struct hgpu_ib ib[HGPU_MAX_IB];
};
#endif
