/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef HOSTED_ROOTFS_H
#define HOSTED_ROOTFS_H

#include <linux/types.h>
#include "vm.h"

/*
 * Optional read-only rootfs backing store for the hosted block device.
 * The image is uploaded through the sysfs `rootfs` attribute, stays in host
 * memory, and block hostcalls only copy from it so they may run with guest
 * interrupts disabled.
 */
int hosted_rootfs_reserve(struct hosted_rootfs *rootfs, u64 bytes);
int hosted_rootfs_upload(struct hosted_rootfs *rootfs, loff_t pos, const char *buf, size_t len);
void hosted_rootfs_release(struct hosted_rootfs *rootfs);
u64 hosted_rootfs_blocks(struct hosted_rootfs *rootfs);
const void *hosted_rootfs_data(struct hosted_rootfs *rootfs);

#endif /* HOSTED_ROOTFS_H */
