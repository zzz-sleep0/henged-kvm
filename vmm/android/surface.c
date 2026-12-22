// SPDX-License-Identifier: GPL-2.0-only
/* The Android process owns gralloc and SurfaceFlinger. The VMM only
 * receives per-presentation acknowledgements and sync_file descriptors. */
#include "surface.h"
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

/* Callbacks may arrive in either order, on arbitrary Binder threads, long
 * after teardown. Never borrow a pool entry or a reusable fd number. */
struct callback {
	struct hd_message reply;
	int sock;
};

static struct callback *make_callback(int sock, const struct hd_message *msg, unsigned type)
{
	struct callback *cb = calloc(1, sizeof(*cb));
	if (cb) {
		cb->sock = fcntl(sock, F_DUPFD_CLOEXEC, 3);
		if (cb->sock < 0) {
			free(cb);
			return NULL;
		}
		cb->reply = *msg;
		cb->reply.type = type;
	}
	return cb;
}

static void discard(struct callback *cb)
{
	if (cb) {
		close(cb->sock);
		free(cb);
	}
}

static void done(void *context, int fd)
{
	struct callback *cb = context;
	union { struct cmsghdr align; char bytes[CMSG_SPACE(sizeof(fd))]; } u = {0};
	struct iovec iov = { &cb->reply, sizeof(cb->reply) };
	struct msghdr h = { .msg_iov = &iov, .msg_iovlen = 1 };

	if (fd >= 0) {
		cb->reply.flags |= HD_FENCE;
		h.msg_control = u.bytes;
		h.msg_controllen = sizeof(u.bytes);
		struct cmsghdr *c = CMSG_FIRSTHDR(&h);
		c->cmsg_level = SOL_SOCKET;
		c->cmsg_type = SCM_RIGHTS;
		c->cmsg_len = CMSG_LEN(sizeof(fd));
		memcpy(CMSG_DATA(c), &fd, sizeof(fd));
	}
	ssize_t n;
	do {
		n = sendmsg(cb->sock, &h, MSG_DONTWAIT | MSG_NOSIGNAL);
	} while (n < 0 && errno == EINTR);
	if (n != sizeof(cb->reply))
		shutdown(cb->sock, SHUT_RDWR);
	if (fd >= 0)
		close(fd);
	discard(cb);
}

static void presented(void *context, ASurfaceTransactionStats *stats)
{
	struct callback *cb = context;
	int fd = ASurfaceTransactionStats_getPresentFenceFd(stats);

	/* SurfaceFlinger can latch a buffer a refresh before the panel presents it.
	 * Only a real latch can separate these two milestones. The per-buffer
	 * release callback remains the sole authority for reuse. */
	if (fd >= 0 && cb->reply.token && ASurfaceTransactionStats_getLatchTime(stats) > 0)
		cb->reply.flags |= HD_POST_LATCH;
	done(cb, fd);
}

static void detach(ASurfaceTransaction *t, ASurfaceControl *layer)
{
	ASurfaceTransaction_setVisibility(t, layer, ASURFACE_TRANSACTION_VISIBILITY_HIDE);
	ASurfaceTransaction_reparent(t, layer, NULL);
}

void hosted_hide(ASurfaceControl **layer)
{
	if (*layer) {
		ASurfaceTransaction *t = ASurfaceTransaction_create();
		detach(t, *layer);
		ASurfaceTransaction_apply(t);
		ASurfaceTransaction_delete(t);
		ASurfaceControl_release(*layer);
		*layer = NULL;
	}
}

static int present(int replay, int socket, ASurfaceControl *parent, ASurfaceControl **layer,
		   AHardwareBuffer *const *pool, unsigned count, const struct hd_message *m)
{
	unsigned index = (uint32_t)m->token - 1;
	if (m->version != HD_VERSION || m->type != HD_PRESENT || !m->serial ||
	    m->width || m->height || m->pitch || m->count || m->flags || m->reserved ||
	    (m->token && (!(m->token >> 32) || index >= count || !pool[index])) ||
	    (!m->token && !*layer))
		return -EPROTO;

	struct callback *latch = replay ? NULL : make_callback(socket, m, HD_LATCH);
	struct callback *release = m->token ? make_callback(socket, m, HD_RELEASE) : NULL;
	if ((!replay && !latch) || (m->token && !release)) {
		discard(latch);
		discard(release);
		return -ENOMEM;
	}
	if (!*layer) {
		*layer = ASurfaceControl_create(parent, "Hosted primary");
		if (!*layer) {
			discard(latch);
			discard(release);
			return -ENODEV;
		}
	}
	ASurfaceTransaction *t = ASurfaceTransaction_create();
	if (m->token) {
		/* The KMS commit tail has already waited for the input fence. */
		ASurfaceTransaction_setBufferTransparency(t, *layer, ASURFACE_TRANSACTION_TRANSPARENCY_OPAQUE);
		ASurfaceTransaction_setVisibility(t, *layer, ASURFACE_TRANSACTION_VISIBILITY_SHOW);
		ASurfaceTransaction_setBufferWithRelease(t, *layer, pool[index], -1, release, done);
	} else {
		detach(t, *layer);
	}
	if (latch)
		ASurfaceTransaction_setOnComplete(t, latch, presented);
	ASurfaceTransaction_apply(t);
	ASurfaceTransaction_delete(t);
	if (!m->token) {
		ASurfaceControl_release(*layer);
		*layer = NULL;
	}
	return 0;
}

int hosted_present(int socket, ASurfaceControl *parent, ASurfaceControl **layer,
		   AHardwareBuffer *const *pool, unsigned count, const struct hd_message *m)
{
	return present(0, socket, parent, layer, pool, count, m);
}

int hosted_replay(int socket, ASurfaceControl *parent, ASurfaceControl **layer,
		   AHardwareBuffer *const *pool, unsigned count, const struct hd_message *m)
{
	return present(1, socket, parent, layer, pool, count, m);
}
