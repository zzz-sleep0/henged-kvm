/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef HOSTED_UAPI_H
#define HOSTED_UAPI_H

/* Userspace management only. Guest hostcalls use hosted-abi.h. */
#define HOSTED_UAPI_VERSION "1"
#define HOSTED_CONTROL_PREFIX "v" HOSTED_UAPI_VERSION " "
#include <linux/ioctl.h>
#include <linux/types.h>

#define HKVM_MAX_CPUS 8
struct hkvm_status { char text[4096]; };
struct hkvm_command { char text[96]; };
struct hkvm_config {
	__aligned_u64 seq;
	__u32 count, ram_mib;
	__u32 host_cpu[HKVM_MAX_CPUS];
};
struct hkvm_image {
	__aligned_u64 seq, address, size;
};
/* Trailing little-endian offsets in input = Image + System.map + DTB + layout.
 * The three component sizes locate the DTB. Its patch offsets are relative
 * to that DTB, so the same backend can boot different Guest builds.
 */
struct hkvm_layout {
	__u32 image, symbols, dtb;
	__u32 reg, seed, start, end, append, cpus;
};
#define HKVM_IMAGE_MAX (94U << 20)
#define HKVM_SYMBOLS_MAX (24U << 20)
#define HKVM_DTB_MAX (1U << 20)
#define HKVM_INPUT_MAX (HKVM_IMAGE_MAX + HKVM_SYMBOLS_MAX + HKVM_DTB_MAX + sizeof(struct hkvm_layout))
#define HKVM_INITRD_MAX (128U << 20)
#define HKVM_APPEND_MAX 1024
struct hkvm_boot {
	struct hkvm_image image;
	__aligned_u64 initrd, length;
	char append[HKVM_APPEND_MAX];
};
#define HKVM_BOOT _IOW('H', 0x44, struct hkvm_boot)
#define HKVM_STATUS  _IOR('H', 0x40, struct hkvm_status)
#define HKVM_COMMAND _IOW('H', 0x41, struct hkvm_command)
#define HKVM_CONFIG  _IOW('H', 0x42, struct hkvm_config)
#define HKVM_IMAGE   _IOW('H', 0x43, struct hkvm_image)
#endif
