// SPDX-License-Identifier: GPL-2.0-only
/* Keep real fd identity, stat, fcntl and poll. Simulate dmabuffs + sync ioctls
 * for CI hosts without a DMA heap. */
#define _GNU_SOURCE
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/dma-buf.h>
#include <linux/sync_file.h>
#include <stdarg.h>
#include <stdio.h>
#include <sys/eventfd.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/vfs.h>
#include <unistd.h>
#include "buffer.h"
#include "../abi/hosted-gpu.h"

static int simulate, signaled = 1, status = 1, fence = -1;

int __wrap_fstatfs(int fd, struct statfs *fs)
{
	assert(fd >= 3);
	*fs = (struct statfs){ .f_type = simulate ? 0x444d4142 : 0x01021994 };
	return 0;
}

int __wrap_ioctl(int fd, unsigned long op, ...)
{
	va_list args;
	va_start(args, op);
	if (op == DMA_BUF_IOCTL_EXPORT_SYNC_FILE) {
		struct dma_buf_export_sync_file *export = va_arg(args, struct dma_buf_export_sync_file *);
		assert(fd >= 3 && export->flags == DMA_BUF_SYNC_RW);
		fence = eventfd(signaled, EFD_CLOEXEC);
		assert(fence >= 0);
		export->fd = fence;
	} else {
		assert(op == SYNC_IOC_FILE_INFO && fd == fence);
		struct sync_file_info *info = va_arg(args, struct sync_file_info *);
		assert(!info->num_fences);
		info->status = status;
	}
	va_end(args);
	return 0;
}

static int sized_fd(size_t bytes)
{
	int fd = memfd_create("test-buffer", 0);
	assert(fd >= 3 && !ftruncate(fd, bytes));
	return fd;
}

int main(void)
{
	struct buffer_table t = {0};
	int fd = sized_fd(4096);

	assert(buffer_take(&t, 2) == -EBADF);
	assert(buffer_take(&t, fd) == -ENOTTY);
	simulate = 1;
	signaled = 0;
	assert(buffer_take(&t, fd) == -EBUSY);
	assert(fcntl(fence, F_GETFD) == -1 && errno == EBADF);
	signaled = 1;
	status = -EIO;
	assert(buffer_take(&t, fd) == -EIO);
	assert(fcntl(fence, F_GETFD) == -1 && errno == EBADF);
	assert(!t.count && !t.bytes && fcntl(fd, F_GETFD) == 0);
	status = 1;
	assert(!ftruncate(fd, 4097) && buffer_take(&t, fd) == -EINVAL);
	assert(!ftruncate(fd, 0) && buffer_take(&t, fd) == -EINVAL);
	assert(!ftruncate(fd, HGPU_MAX_BO + 4096) && buffer_take(&t, fd) == -EINVAL);
	assert(!ftruncate(fd, 4096) && !buffer_take(&t, fd));
	assert(t.count == 1 && t.bytes == 4096 && fcntl(fd, F_GETFD) == FD_CLOEXEC);
	int alias = dup(fd);
	assert(alias >= 0 && buffer_take(&t, alias) == -EEXIST);
	assert(!close(alias));
	while (t.count < HBUF_MAX_SLOTS)
		assert(!buffer_take(&t, sized_fd(4096)));
	assert(buffer_take(&t, fd) == -ENOSPC);
	buffer_close(&t);
	assert(!t.count && !t.bytes && fcntl(fd, F_GETFD) < 0 && errno == EBADF);
	buffer_close(&t);
	for (unsigned i = 0; i < HGPU_MAX_BYTES / HGPU_MAX_BO; i++)
		assert(!buffer_take(&t, sized_fd(HGPU_MAX_BO)));
	fd = sized_fd(4096);
	assert(buffer_take(&t, fd) == -EINVAL && t.bytes == HGPU_MAX_BYTES);
	close(fd);
	buffer_close(&t);
	puts("PASS inherited DMA-BUF type, alias, fence readiness, capacity and lifetime");
	return 0;
}
