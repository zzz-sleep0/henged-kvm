// SPDX-License-Identifier: GPL-2.0-only
/*
 * Host-side rootfs image storage for the hosted read-only block device.
 *
 * The image is independent of the staged Image/System.map/DTB stream: it is
 * supplied through the optional rootfs_path module parameter while this
 * transport is being brought up.  It is read into host memory once, then
 * served to the guest by HOSTED_CALL_BLOCK without doing file I/O in the
 * hostcall path.
 */
#include <linux/errno.h>
#include <linux/fs.h>
#include <linux/mm.h>
#include <linux/string.h>
#include <linux/vmalloc.h>

#include "hosted-abi.h"
#include "rootfs.h"

#define HOSTED_ROOTFS_MAX_BYTES	(2ULL << 30)

static void *rootfs_data;
static u64 rootfs_size;
static u64 rootfs_blocks;

int hosted_rootfs_load(const char *path)
{
	struct file *file;
	loff_t pos = 0;
	uint64_t size;
	uint64_t padded;
	unsigned char *buf = NULL;
	int rc = 0;

	if (!path || !*path)
		return 0;
	if (rootfs_data)
		return -EALREADY;

	file = filp_open(path, O_RDONLY, 0);
	if (IS_ERR(file))
		return PTR_ERR(file);

	size = i_size_read(file_inode(file));
	if (!size) {
		rc = -EINVAL;
		goto out;
	}
	if (size > HOSTED_ROOTFS_MAX_BYTES) {
		rc = -EFBIG;
		goto out;
	}
	padded = round_up(size, HOSTED_BLOCK_SIZE);
	buf = vmalloc(padded);
	if (!buf) {
		rc = -ENOMEM;
		goto out;
	}

	while (pos < size) {
		ssize_t n = kernel_read(file, buf + pos, size - pos, &pos);

		if (n < 0) {
			rc = n;
			goto out_free;
		}
		if (!n) {
			rc = -EIO;
			goto out_free;
		}
	}
	memset(buf + size, 0, padded - size);

	rootfs_size = size;
	rootfs_blocks = padded / HOSTED_BLOCK_SIZE;
	rootfs_data = buf;
	buf = NULL;

out_free:
	if (buf)
		vfree(buf);
out:
	fput(file);
	return rc;
}

void hosted_rootfs_release(void)
{
	vfree(rootfs_data);
	rootfs_data = NULL;
	rootfs_size = 0;
	rootfs_blocks = 0;
}

u64 hosted_rootfs_blocks(void)
{
	return rootfs_blocks;
}

const void *hosted_rootfs_data(void)
{
	return rootfs_data;
}
