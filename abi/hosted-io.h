/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef HOSTED_IO_H
#define HOSTED_IO_H
#include <linux/types.h>
#include "hosted-virtio.h"

/* ARM64 native byte order, one complete frame per read/write. */
#define HIO_DEVICE "/dev/hosted-vcpu"
#define HIO_VERSION 1
#define HIO_BLOCK_SIZE 4096
#define HIO_CONSOLE_MAX 512
#define HIO_NET_MAX 1514
enum hosted_io_type {
	HIO_RUN = 1,       /* VMM -> KO: id = control seq, block = capacity */
	HIO_READ = 2,      /* KO -> VMM: id = request id, block = index */
	HIO_DATA = 3,      /* VMM -> KO: matching id/index + one block */
	HIO_ERROR = 4,     /* VMM -> KO: matching id/index, no data */
	HIO_TX = 5,        /* KO -> VMM: console output */
	HIO_RX = 6,        /* VMM -> KO: console input */
	HIO_NET_ATTACH = 7, /* VMM -> KO, before RUN, empty */
	HIO_NET_TX = 8,     /* KO -> VMM Ethernet, id = generation */
	HIO_NET_RX = 9,     /* VMM -> KO Ethernet, same generation */
	HIO_NET_RESET = 10, /* KO -> VMM, discard old connections */
	HIO_VIO_ATTACH = 11, /* before RUN, block=slot, id=eventfd */
	HIO_VIO_EXIT = 12,   /* KO -> VMM, hvi_exit */
	HIO_VIO_REPLY = 14,  /* VMM -> KO, hvi_reply */
	HIO_VIO_IRQ = 13,    /* VMM -> KO, block=slot, id=generation */
};
struct hosted_io_header {
	__u16 version, type;
	__u32 len; /* trailing bytes */
	__aligned_u64 id, block;
};
#endif
