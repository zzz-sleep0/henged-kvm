/* SPDX-License-Identifier: GPL-2.0 WITH Linux-syscall-note */
#ifndef HKVM_POOL_H
#define HKVM_POOL_H
#include <linux/ioctl.h>
#include <linux/types.h>

/* v1: three single-layer linear BGRA8888 AHBs. Each Android socket
 * record has a pixel fd, a metadata fd and opaque, bounded handle data. */
#define HKVM_POOL_COUNT 3
#define HKVM_POOL_BYTES 2048
struct hkvm_slot {
	__s32 fd[2];
	__u32 length;
	__u8 data[HKVM_POOL_BYTES];
};
struct hkvm_pool {
	__aligned_u64 seq;
	__u32 count, width, height, pitch;
	struct hkvm_slot slot[HKVM_POOL_COUNT];
};
#define HKVM_POOL_QUERY _IOWR('H', 0x45, struct hkvm_pool)
#define HKVM_POOL_REGISTER _IOW('H', 0x46, struct hkvm_pool)
#define HKVM_POOL_EXPORT _IOWR('H', 0x47, struct hkvm_pool)
#endif
