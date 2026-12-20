/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef HOSTED_IO_H
#define HOSTED_IO_H
#include <linux/types.h>
#include "hosted-virtio.h"

/* ARM64 native byte order, one complete frame per read/write. */
#define HIO_DEVICE "/dev/hkvm"
#define HIO_GPU_DMABUF 1U
#define HIO_VERSION 2
#define HIO_CONSOLE_MAX 512
struct hosted_gpu_info {
	__u32 device_id, chip_id, mmu_enabled, gpu_id, gmem_bytes;
};
enum hosted_io_type {
	HIO_GPU_INFO = 15,   /* optional fixed snapshot before RUN */
	HIO_GPU_ATTACH = 16, /* before RUN, id = HGPU_VERSION, slot = feature bits */
	HIO_GPU_EXIT = 17,   /* bounded hgpu_packet with serial */
	HIO_GPU_REPLY = 18,
	HIO_GPU_RING_BIND = 19, /* VMM -> KO during ATTACH: id = serial, slot = eventfd */
	HIO_GPU_RING_DONE = 20, /* VMM -> KO: id = ring generation, no payload */
	HIO_RUN = 1,         /* VMM -> KO: id = control seq, slot = 0 */
	HIO_TX = 5,          /* KO -> VMM: console output */
	HIO_RX = 6,          /* VMM -> KO: console input */
	HIO_VIO_ATTACH = 11, /* before RUN, id = eventfd */
	HIO_VIO_EXIT = 12,   /* KO -> VMM, hvi_exit */
	HIO_VIO_IRQ = 13,    /* VMM -> KO, id = generation */
	HIO_VIO_REPLY = 14,  /* VMM -> KO, hvi_reply */
};
struct hosted_io_header {
	__u16 version, type;
	__u32 len; /* trailing bytes */
	__aligned_u64 id, slot;
};
#endif
