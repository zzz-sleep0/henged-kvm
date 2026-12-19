/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef HOSTED_BUFFER_H
#define HOSTED_BUFFER_H

#include <stdint.h>
#include <sys/types.h>
#include "../abi/hosted-dmabuf.h"

/* VM-owned and immutable while running. No hardware handles in the table.
 * Other backends can borrow a reference without owning the GPU client. */
struct host_buffer {
	int fd;
	uint64_t size;
	dev_t dev;
	ino_t ino;
};

struct buffer_table {
	struct display *display; /* optional, owned by the foreground launcher */
	unsigned app_uid;
	unsigned count;
	uint64_t bytes;
	struct host_buffer slots[HBUF_MAX_SLOTS];
};

/* On success the table takes ownership of fd. */
int buffer_take(struct buffer_table *table, int fd);
void buffer_close(struct buffer_table *table);
#endif
