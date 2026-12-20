/* SPDX-License-Identifier: GPL-2.0-only */
/* Test-only readback on the fixed linear BGRA pool. Only enable for a
 * synthetic scene. Ignore alpha, which the opaque plane does not scan out. */
#include <linux/dma-buf.h>
#include <sys/mman.h>
#include <zlib.h>

static void sample_frame(struct display *d, const struct frame *f, const char *phase)
{
	enum { W = 1280, H = 720 };
	if (!f->token || !d->pool)
		return;
	unsigned i = (uint32_t)f->token - 1;
	if (i >= d->pool->count)
		abort();
	const int fd = d->pool->slots[i].fd;
	if (d->layout.width != W || d->layout.height != H || d->layout.pitch != W * 4)
		abort();
	struct dma_buf_sync s = { .flags = DMA_BUF_SYNC_START | DMA_BUF_SYNC_READ };
	const uint32_t *base = mmap(NULL, W * H * 4, PROT_READ, MAP_SHARED, fd, 0);
	if (base == MAP_FAILED || ioctl(fd, DMA_BUF_IOCTL_SYNC, &s)) {
		perror("scan-check failed to read");
		if (base != MAP_FAILED)
			munmap((void *)base, W * H * 4);
		return;
	}
	uint32_t row[W], crc = 0;
	for (int y = 0; y < H; y++) {
		for (int x = 0; x < W; x++)
			row[x] = base[y * W + x] | 0xff000000U;
		crc = crc32(crc, (const unsigned char *)row, sizeof(row));
	}
	fprintf(stderr, "scan-check %s serial=%llu slot=%u rgb=%08x first=%06x last=%06x\n",
		phase, (unsigned long long)f->serial, i, crc, *base & 0xffffff, row[W-1] & 0xffffff);
	const char *path = getenv("HOSTED_SCANOUT_CAPTURE");
	if (*phase == 'l' && path && *path) {
		/* Test scenes only. One independent gzip member per latch. */
		static int fd_out = -1;
		if (fd_out < 0)
			fd_out = open(path, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
		int copy = fd_out < 0 ? -1 : dup(fd_out);
		gzFile stream = copy < 0 ? NULL : gzdopen(copy, "wb1");
		if (!stream) {
			if (copy >= 0)
				close(copy);
			perror("scan-check failed to open capture");
		} else {
			if (gzwrite(stream, &f->serial, sizeof(f->serial)) != sizeof(f->serial) ||
			    gzwrite(stream, base, W * H * 4) != W * H * 4)
				fprintf(stderr, "scan-check failed to capture\n");
			if (gzclose(stream) != Z_OK)
				fprintf(stderr, "scan-check failed to flush\n");
		}
	}
	s.flags = DMA_BUF_SYNC_END | DMA_BUF_SYNC_READ;
	if (ioctl(fd, DMA_BUF_IOCTL_SYNC, &s))
		perror("scan-check failed to finish");
	munmap((void *)base, W * H * 4);
}
