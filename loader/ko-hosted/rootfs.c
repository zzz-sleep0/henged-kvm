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
static void *rootfs_data;
static u64 rootfs_expected;
static u64 rootfs_uploaded;
static u64 rootfs_blocks;
static bool rootfs_ready;

int hosted_rootfs_reserve(u64 bytes)
{
	void *buf;
	u64 padded;

	if (!bytes)
		return 0;
	if (rootfs_data)
		return -EALREADY;
	if (bytes > HOSTED_ROOTFS_MAX_BYTES)
		return -EFBIG;

	padded = round_up(bytes, HOSTED_BLOCK_SIZE);
	buf = vmalloc(padded);
	if (!buf)
		return -ENOMEM;
	memset((char *)buf + bytes, 0, padded - bytes);

	rootfs_data = buf;
	rootfs_expected = bytes;
	rootfs_uploaded = 0;
	rootfs_blocks = padded / HOSTED_BLOCK_SIZE;
	rootfs_ready = false;
	return 0;
}

int hosted_rootfs_upload(loff_t pos, const char *buf, size_t len)
{
	int rc = 0;

	if (!rootfs_data)
		return -ENODATA;

	mutex_lock(&rootfs_lock);
	if (rootfs_ready) {
		rc = -EBUSY;
		goto out;
	}
	if (pos < 0 || (u64)pos != rootfs_uploaded || !len ||
	    len > rootfs_expected - rootfs_uploaded) {
		rc = -EINVAL;
		goto out;
	}
	memcpy((char *)rootfs_data + pos, buf, len);
	rootfs_uploaded += len;
	if (rootfs_uploaded == rootfs_expected) {
		smp_store_release(&rootfs_ready, true);
		pr_info("hosted_guest: rootfs ready bytes=%llu blocks=%llu\n",
			rootfs_expected, rootfs_blocks);
	}
out:
	mutex_unlock(&rootfs_lock);
	return rc;
}

void hosted_rootfs_release(void)
{
	mutex_lock(&rootfs_lock);
	vfree(rootfs_data);
	rootfs_data = NULL;
	rootfs_expected = 0;
	rootfs_uploaded = 0;
	rootfs_blocks = 0;
	rootfs_ready = false;
	mutex_unlock(&rootfs_lock);
}

u64 hosted_rootfs_blocks(void)
{
	if (!smp_load_acquire(&rootfs_ready))
		return 0;
	return rootfs_blocks;
}

const void *hosted_rootfs_data(void)
{
	if (!smp_load_acquire(&rootfs_ready))
		return NULL;
	return rootfs_data;
}
