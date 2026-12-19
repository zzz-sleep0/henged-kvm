// SPDX-License-Identifier: GPL-2.0-only
/* An external producer yields exclusive access for the entire VM lifetime.
 * A reservation fence snapshot only checks the initial hand-off. It is not
 * a display release protocol. Never forward an fd supplied by the Guest. */
#include <errno.h>
#include <fcntl.h>
#include <linux/dma-buf.h>
#include <linux/magic.h>
#include <linux/sync_file.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/vfs.h>
#include <unistd.h>
#include "buffer.h"
#include "../abi/hosted-gpu.h"

#ifndef DMA_BUF_MAGIC
#define DMA_BUF_MAGIC 0x444d4142
#endif

static int check_idle(int fd)
{
	struct dma_buf_export_sync_file fence = { .flags = DMA_BUF_SYNC_RW, .fd = -1 };
	struct sync_file_info info = {0};
	int rc = 0;

	if (ioctl(fd, DMA_BUF_IOCTL_EXPORT_SYNC_FILE, &fence))
		return -errno;
	if (fence.fd < 0)
		return -EPROTO;
	struct pollfd p = { .fd = fence.fd, .events = POLLIN };
	if (poll(&p, 1, 0) < 0)
		rc = -errno;
	else if (!(p.revents & POLLIN))
		rc = -EBUSY;
	else if (ioctl(fence.fd, SYNC_IOC_FILE_INFO, &info))
		rc = -errno;
	else if (info.status <= 0)
		rc = -EIO;
	close(fence.fd);
	return rc;
}

int buffer_take(struct buffer_table *table, int fd)
{
	struct statfs fs;
	struct stat st;

	if (fd < 3)
		return -EBADF;
	if (table->count >= HBUF_MAX_SLOTS)
		return -ENOSPC;
	if (fstatfs(fd, &fs) || fstat(fd, &st))
		return -errno;
	if (fs.f_type != DMA_BUF_MAGIC)
		return -ENOTTY;
	int flags = fcntl(fd, F_GETFL);
	if (flags < 0)
		return -errno;
	if ((flags & O_ACCMODE) != O_RDWR)
		return -EACCES;
	if (st.st_size <= 0 || st.st_size > HGPU_MAX_BO ||
	    st.st_size % HGPU_PAGE_SIZE || (uint64_t)st.st_size > HGPU_MAX_BYTES - table->bytes)
		return -EINVAL;
	for (unsigned i = 0; i < table->count; i++)
		if (table->slots[i].dev == st.st_dev && table->slots[i].ino == st.st_ino)
			return -EEXIST;
	int rc = check_idle(fd);
	if (rc)
		return rc;
	if (fcntl(fd, F_SETFD, FD_CLOEXEC))
		return -errno;
	table->slots[table->count++] = (struct host_buffer){
		.fd = fd, .size = st.st_size, .dev = st.st_dev, .ino = st.st_ino,
	};
	table->bytes += st.st_size;
	return 0;
}

void buffer_close(struct buffer_table *table)
{
	while (table->count)
		close(table->slots[--table->count].fd);
	table->bytes = 0;
}
