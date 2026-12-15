/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef HOSTED_ROOTFS_H
#define HOSTED_ROOTFS_H

#include <linux/types.h>

/*
 * Optional read-only rootfs backing store for the hosted block device.
 * The image is loaded once while the module is inserted and stays in host
 * memory; block hostcalls only copy from it, so they may run with guest
 * interrupts disabled.
 */
int hosted_rootfs_load(const char *path);
void hosted_rootfs_release(void);
u64 hosted_rootfs_blocks(void);
const void *hosted_rootfs_data(void);

#endif /* HOSTED_ROOTFS_H */
