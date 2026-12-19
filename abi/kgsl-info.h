/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef HOSTED_KGSL_INFO_H
#define HOSTED_KGSL_INFO_H
#include <linux/types.h>
#include <linux/ioctl.h>

/* Native ARM64 KGSL userspace layouts. Never pass these across the VM. */
struct hk_devinfo {
	__u32 device_id, chip_id, mmu_enabled, pad;
	__u64 gmem_gpubaseaddr;
	__u32 gpu_id, pad2;
	__u64 gmem_sizebytes;
};
struct hk_getproperty {
	__u32 type, pad;
	__u64 value, sizebytes;
};
#define HK_GETPROPERTY _IOWR(0x09, 2, struct hk_getproperty)
#define HK_DEVICE_INFO 1
#endif
