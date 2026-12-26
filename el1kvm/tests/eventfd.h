/* SPDX-License-Identifier: GPL-2.0 */
#ifndef SH_TEST_EVENTFD_H
#define SH_TEST_EVENTFD_H
/* Test-only identity by FD. Real kernel registrations retain eventfd_ctx. */
#include <assert.h>
#include <sys/eventfd.h>
#include <stdlib.h>

struct eventfd_ctx {
	int original, duplicate;
	unsigned int refs;
};
static struct eventfd_ctx test_events[64];

static inline int test_eventfd_get(int fd, struct eventfd_ctx **out)
{
	struct eventfd_ctx *free_slot = NULL;
	int duplicate;

	if (fd < 0 || fcntl(fd, F_GETFD) < 0)
		return -EBADF;
	for (size_t i = 0; i < ARRAY_SIZE(test_events); i++) {
		struct eventfd_ctx *ctx = &test_events[i];

		if (!ctx->refs)
			free_slot = ctx;
		else if (ctx->original == fd) {
			ctx->refs++;
			*out = ctx;
			return 0;
		}
	}
	if (!free_slot)
		return -ENOSPC;
	duplicate = fcntl(fd, F_DUPFD_CLOEXEC, 0);
	if (duplicate < 0)
		return -errno;
	*free_slot = (struct eventfd_ctx){ fd, duplicate, 1 };
	*out = free_slot;
	return 0;
}
static inline void eventfd_ctx_put(struct eventfd_ctx *ctx)
{
	extern int close(int);

	assert(ctx->refs);
	if (!--ctx->refs)
		assert(!close(ctx->duplicate));
}
static inline void eventfd_signal(struct eventfd_ctx *ctx, int value)
{
	assert(ctx->refs && !eventfd_write(ctx->duplicate, value));
}
#endif
