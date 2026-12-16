// SPDX-License-Identifier: GPL-2.0-only
/*
 * Host-side rootfs image storage for the hosted read-only block device.
 *
 * The image is uploaded through sysfs rather than read from a host path:
 * firmware file access is denied in the module's contexts on the Android
 * host, and file read APIs are not in the GKI import set.  The module reserves
 * one vmalloc buffer at insertion time and the `rootfs` binary attribute
 * fills it sequentially.  Once complete, block hostcalls only copy from this
 * buffer and therefore stay atomic-safe.
 */
#include <linux/atomic.h>
#include <linux/errno.h>
#include <linux/kernel.h>
#include <linux/mutex.h>
#include <linux/string.h>
#include <linux/vmalloc.h>

#include "hosted-abi.h"
#include "rootfs.h"

#define HOSTED_ROOTFS_MAX_BYTES	(2ULL << 30)

static DEFINE_MUTEX(rootfs_lock);

int hosted_rootfs_reserve(struct hosted_rootfs *rootfs, u64 bytes)
{
	void *buf;
	u64 padded;

	if (!bytes)
		return 0;
	if (rootfs->data)
		return -EALREADY;
	if (bytes > HOSTED_ROOTFS_MAX_BYTES)
		return -EFBIG;

	padded = round_up(bytes, HOSTED_BLOCK_SIZE);
	buf = vmalloc(padded);
	if (!buf)
		return -ENOMEM;
	memset((char *)buf + bytes, 0, padded - bytes);

	rootfs->data = buf;
	rootfs->expected = bytes;
	rootfs->uploaded = 0;
	rootfs->blocks = padded / HOSTED_BLOCK_SIZE;
	rootfs->ready = false;
	return 0;
}

int hosted_rootfs_upload(struct hosted_rootfs *rootfs, loff_t pos, const char *buf, size_t len)
{
	int rc = 0;

	if (!rootfs->data)
		return -ENODATA;

	mutex_lock(&rootfs_lock);
	if (rootfs->ready) {
		rc = -EBUSY;
		goto out;
	}
	if (pos < 0 || (u64)pos != rootfs->uploaded || !len ||
	    len > rootfs->expected - rootfs->uploaded) {
		rc = -EINVAL;
		goto out;
	}
	memcpy((char *)rootfs->data + pos, buf, len);
	rootfs->uploaded += len;
	if (rootfs->uploaded == rootfs->expected) {
		smp_store_release(&rootfs->ready, true);
		pr_info("hosted_guest: rootfs ready bytes=%llu blocks=%llu\n",
			rootfs->expected, rootfs->blocks);
	}
out:
	mutex_unlock(&rootfs_lock);
	return rc;
}

void hosted_rootfs_release(struct hosted_rootfs *rootfs)
{
	mutex_lock(&rootfs_lock);
	vfree(rootfs->data);
	rootfs->data = NULL;
	rootfs->expected = 0;
	rootfs->uploaded = 0;
	rootfs->blocks = 0;
	rootfs->ready = false;
	mutex_unlock(&rootfs_lock);
}

u64 hosted_rootfs_blocks(struct hosted_rootfs *rootfs)
{
	if (!smp_load_acquire(&rootfs->ready))
		return 0;
	return rootfs->blocks;
}

const void *hosted_rootfs_data(struct hosted_rootfs *rootfs)
{
	if (!smp_load_acquire(&rootfs->ready))
		return NULL;
	return rootfs->data;
}
