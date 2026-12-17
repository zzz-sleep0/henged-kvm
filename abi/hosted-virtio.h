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
/* Hosted calls supply the register operation instead of an MMIO fault IPA.
 * The frame ID identifies one outstanding access, block identifies the slot. */
struct hvi_exit {
	__aligned_u64 generation, op, arg;
};
struct hvi_reply {
	__aligned_s64 result;
	__u32 dma_enabled, reserved;
};

/* Guest physical access is scoped to a live device generation. No host PFNs. */
struct hvi_dma {
	__aligned_u64 generation, gpa, buffer;
	__u32 slot, len;
};
#define HVI_READ _IOW('H', 0x50, struct hvi_dma)
#define HVI_WRITE _IOW('H', 0x51, struct hvi_dma)
#endif
