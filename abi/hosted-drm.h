/* SPDX-License-Identifier: GPL-2.0 WITH Linux-syscall-note */
#ifndef HOSTED_DRM_H
#define HOSTED_DRM_H

#include "drm.h"

/* Allocate a linear primary-plane BO from the Android owner. On success
 * the caller owns a GEM handle. Export it using PRIME and close it with
 * GEM_CLOSE. The final DMA-BUF reference returns the slot to the pool. */
struct drm_hosted_create {
	__u32 width, height, format;
	__u32 flags; /* zero */
	__u32 handle, pitch; /* output */
};

#define DRM_HOSTED_CREATE 0x00
#define DRM_IOCTL_HOSTED_CREATE \
	DRM_IOWR(DRM_COMMAND_BASE + DRM_HOSTED_CREATE, struct drm_hosted_create)

#endif
