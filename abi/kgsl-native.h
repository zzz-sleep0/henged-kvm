/* SPDX-License-Identifier: GPL-2.0 WITH Linux-syscall-note */
#ifndef HOSTED_KGSL_NATIVE_H
#define HOSTED_KGSL_NATIVE_H
/* ARM64 subset of Qualcomm's msm_kgsl.h UAPI. Native pointers below are
 * process-local. Neither kernel forwards a native pointer to the other. */
#include <linux/ioctl.h>
#include <linux/types.h>

#define HK_RESET_STAT 0x09
#define HK_GMEM_BASE 0x13
#define HK_BANK_BIT 0x17
#define HK_UBWC 0x1b
#define HK_VA_SIZE 0x2c
#define HK_RAYTRACING 0x2d
#define HK_TRAP_BASE 0x2f
#define HK_READONLY (1ULL << 24)
#define HK_WRITEBACK (3ULL << 26)
#define HK_COHERENT (1ULL << 31)
#define HK_LOW_VA (1ULL << 32)
#define HK_ALIGN_MASK (255ULL << 16)
#define HK_ALLOWED_FLAGS (HK_ALIGN_MASK | HK_READONLY | HK_WRITEBACK | HK_COHERENT | HK_LOW_VA)
#define HK_SUBMIT_IB 4
#define HK_IB 1
#define HK_USER_ADDR 2
#define HK_DMABUF 3
#define HK_CACHE_FLUSH 3
#define HK_SYNC_TIMESTAMP 0
#define HK_SYNC_FENCE 1
#define HK_EVENT_FENCE 2
#define HK_NORMAL_CONTEXT 0x13

struct hk_event {
	__s32 type;
	__u32 timestamp, context, pad;
	__u64 priv, len;
};
struct hk_wait { __u32 context, timestamp, timeout; };
struct hk_timestamp { __u32 context, type, timestamp; };
struct hk_create { __u32 flags, context; };
struct hk_destroy { __u32 context; };
struct hk_alloc {
	__u32 id, flags;
	__u64 size, mmapsize, gpuaddr, pad[2];
};
struct hk_free { __u32 id, pad; };
struct hk_new {
	__u64 size, flags, va_len, mmapsize;
	__u32 id, metadata_len;
	__u64 metadata;
};
struct hk_drop {
	__u64 flags, priv;
	__u32 id, type, len, pad;
};
struct hk_info {
	__u64 gpuaddr, flags, size, va_len, va_addr;
	__u32 id, pad;
};
struct hk_import {
	__u64 priv, priv_len, flags;
	__u32 type, id;
};
struct hk_import_dmabuf { __s32 fd; };
struct hk_sync_obj {
	__u64 offset, length;
	__u32 id, op;
};
struct hk_obj_sync {
	__u64 objs;
	__u32 obj_len, count;
};
struct hk_command {
	__u64 offset, gpuaddr, size;
	__u32 flags, id;
};
struct hk_sync {
	__u64 priv, size;
	__u32 type, pad;
};
struct hk_submit {
	__u64 flags, cmdlist;
	__u32 cmdsize, numcmds;
	__u64 objlist;
	__u32 objsize, numobjs;
	__u64 synclist;
	__u32 syncsize, numsyncs, context, timestamp;
};

#define HK_WAIT      _IOW(0x09, 0x07, struct hk_wait)
#define HK_CREATE    _IOWR(0x09, 0x13, struct hk_create)
#define HK_DESTROY   _IOW(0x09, 0x14, struct hk_destroy)
#define HK_TIMESTAMP _IOWR(0x09, 0x16, struct hk_timestamp)
#define HK_EVENT     _IOWR(0x09, 0x33, struct hk_event)
#define HK_ALLOC     _IOWR(0x09, 0x34, struct hk_alloc)
#define HK_FREE      _IOWR(0x09, 0x35, struct hk_free)
#define HK_NEW       _IOWR(0x09, 0x45, struct hk_new)
#define HK_DROP      _IOW(0x09, 0x46, struct hk_drop)
#define HK_INFO      _IOWR(0x09, 0x47, struct hk_info)
#define HK_IMPORT    _IOWR(0x09, 0x48, struct hk_import)
#define HK_OBJ_SYNC  _IOW(0x09, 0x49, struct hk_obj_sync)
#define HK_SUBMIT    _IOWR(0x09, 0x4a, struct hk_submit)

static inline unsigned int hk_scalar_width(__u32 type)
{
	switch (type) {
	case HK_GMEM_BASE:
	case HK_VA_SIZE:
	case HK_TRAP_BASE:
		return 8;
	case HK_BANK_BIT:
	case HK_UBWC:
	case HK_RESET_STAT:
	case HK_RAYTRACING:
		return 4;
	default:
		return 0;
	}
}
#endif
