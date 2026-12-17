/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef HOSTED_VIRTIO_H
#define HOSTED_VIRTIO_H
#include <linux/types.h>
#include <linux/ioctl.h>

/* Fixed slots in this profile. All fields little-endian on ARM64. */
#define HVI_DISK 0
#define HVI_NET 1
#define HVI_SLOTS 2
#define HVI_QUEUES 2
#define HVI_SIZE 128
#define HVI_ALIGN 16
#define HVI_PAGE 4096
#define HVI_READY 15 /* ACKNOWLEDGE | DRIVER | FEATURES_OK | DRIVER_OK */
struct hvi_device {
	__aligned_u64 features;
	__u32 id, queues;
	__u8 config[64];
};

/* One snapshot per wakeup. Multiple kicks can coalesce. */
struct hvi_state {
	__aligned_u64 ring[HVI_QUEUES];
	__aligned_u64 accepted;
	__u32 status, kicks;
};

/* Guest physical access is scoped to a live device generation. No host PFNs. */
struct hvi_dma {
	__aligned_u64 generation, gpa, buffer;
	__u32 slot, len;
};
#define HVI_READ _IOW('H', 0x50, struct hvi_dma)
#define HVI_WRITE _IOW('H', 0x51, struct hvi_dma)
#endif
