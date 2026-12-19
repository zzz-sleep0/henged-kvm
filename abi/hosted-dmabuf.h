/* SPDX-License-Identifier: GPL-2.0 WITH Linux-syscall-note */
#ifndef HOSTED_DMABUF_H
#define HOSTED_DMABUF_H

#include <linux/ioctl.h>
#include <linux/types.h>

/* Guest UAPI. The immutable VM table carries storage, not image layout.
 * A slot has one dma_buf identity across dup(), re-open and SCM_RIGHTS.
 * Size is available via fstat or SEEK_END. No CPU access or implicit
 * synchronization with an external producer. */
#define HBUF_DEVICE "/dev/hosted-dmabuf"
#define HBUF_MAX_SLOTS 16U
struct hbuf_request {
	__u32 index;
	__u32 flags; /* must be zero */
};
#define HBUF_COUNT  _IO('H', 0xd0) /* returns the number of slots */
#define HBUF_GET_FD _IOW('H', 0xd1, struct hbuf_request) /* returns an O_CLOEXEC fd */
#endif
