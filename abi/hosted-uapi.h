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
#define HKVM_STATUS  _IOR('H', 0x40, struct hkvm_status)
#define HKVM_COMMAND _IOW('H', 0x41, struct hkvm_command)
#define HKVM_CONFIG  _IOW('H', 0x42, struct hkvm_config)
#define HKVM_IMAGE   _IOW('H', 0x43, struct hkvm_image)
#endif
