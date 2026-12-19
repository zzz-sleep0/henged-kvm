// SPDX-License-Identifier: GPL-2.0-only
/* No presentation policy depends on a renderer, process name or slot order.
 * One pending atomic commit. Hold the previous frame until Android releases
 * that exact presentation, even if the new latch arrives first. */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <linux/sync_file.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>
#include "buffer.h"
#include "../abi/hosted-pool.h"
#include "display.h"
#include "../abi/hosted-display.h"
#include "../abi/hosted-gpu.h"

#define FLIP_TIMEOUT_MS 4000
#define DRAIN_TIMEOUT_MS 2000 /* RESET itself is a synchronous KO exit */

struct signal {
	bool received;
	int fd;
};

struct frame {
	uint64_t serial, token;
	struct signal release;
};

struct display {
	int fd;
#ifdef HOSTED_GRALLOC
	struct hkvm_pool *pool;
	unsigned uid;
	int64_t retry;
	bool hello;
#endif
	struct hd_message layout;
	struct frame front, previous;
	struct signal latch;
	bool pending, broken;
	int64_t deadline;
	uint64_t latched, retired, fences, ignored;
};

static int64_t now_ms(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

static void drop_fd(int *fd)
{
	if (*fd >= 0)
		close(*fd);
	*fd = -1;
}

/* Reject ancillary data except a single fence and close every installed fd,
 * including the descriptors delivered along with a truncated message. */
static int receive(int sock, struct hd_message *msg, int *fd)
{
	union { struct cmsghdr align; char bytes[CMSG_SPACE(sizeof(int))]; } buf;
	struct iovec iov = { msg, sizeof(*msg) };
	struct msghdr h = { .msg_iov = &iov, .msg_iovlen = 1,
		.msg_control = buf.bytes, .msg_controllen = sizeof(buf.bytes) };
	ssize_t n;
	do {
		n = recvmsg(sock, &h, MSG_DONTWAIT | MSG_CMSG_CLOEXEC);
	} while (n < 0 && errno == EINTR);
	*fd = -1;
	if (n < 0)
		return -errno;
	bool bad = n != sizeof(*msg) || (h.msg_flags & (MSG_TRUNC | MSG_CTRUNC));
	for (struct cmsghdr *c = CMSG_FIRSTHDR(&h); c; c = CMSG_NXTHDR(&h, c)) {
		if (c->cmsg_level != SOL_SOCKET || c->cmsg_type != SCM_RIGHTS) {
			bad = true;
			continue;
		}
		size_t count = (c->cmsg_len - CMSG_LEN(0)) / sizeof(int);
		int *fds = (int *)CMSG_DATA(c);
		for (size_t i = 0; i < count; i++) {
			if (*fd < 0)
				*fd = fds[i];
			else {
				close(fds[i]);
				bad = true;
			}
		}
	}
	if (bad || msg->version != HD_VERSION || msg->reserved ||
	    msg->flags != (*fd < 0 ? 0U : HD_FENCE)) {
		drop_fd(fd);
		return n ? -EPROTO : -EPIPE;
	}
	return 0;
}

int display_take(struct buffer_table *t, int fd)
{
	struct sockaddr_storage addr;
	socklen_t len = sizeof(addr);
	int type, fence;
	struct hd_message m;

	if (fd < 3 || t->display || t->count < 2)
		return -EINVAL;
	if (getpeername(fd, (struct sockaddr *)&addr, &len))
		return -errno;
	len = sizeof(type);
	if (getsockopt(fd, SOL_SOCKET, SO_TYPE, &type, &len))
		return -errno;
	if (addr.ss_family != AF_UNIX || type != SOCK_SEQPACKET)
		return -EPROTOTYPE;
	int rc = receive(fd, &m, &fence);
	if (rc)
		return rc;
	drop_fd(&fence);
	if (m.type != HD_HELLO || m.serial || m.token || m.flags || m.count != t->count ||
	    m.width < 16 || m.width > 8192 || m.height < 16 || m.height > 8192 ||
	    m.pitch < 4 * m.width || m.pitch % 4 || m.pitch > HGPU_MAX_BO / m.height)
		return -EINVAL;
	for (unsigned i = 0; i < t->count; i++)
		if (t->slots[i].size < (uint64_t)m.pitch * m.height)
			return -EINVAL;
	if (fcntl(fd, F_SETFD, FD_CLOEXEC))
		return -errno;
	struct display *d = calloc(1, sizeof(*d));
	if (!d)
		return -ENOMEM;
	d->fd = fd;
	d->layout = m;
	d->latch.fd = d->front.release.fd = d->previous.release.fd = -1;
	t->display = d;
	return 0;
}

static int fail_display(struct display *d, int err)
{
	if (!d->broken)
		fprintf(stderr, "scanout: lost ownership at serial=%llu (%d), stopping VM\n",
			(unsigned long long)d->front.serial, err);
	d->broken = true;
	return -ESHUTDOWN;
}

#ifdef HOSTED_GRALLOC
int display_pool(struct buffer_table *t, const struct hkvm_pool *pool)
{
	struct display *d = calloc(1, sizeof(*d));
	if (!d)
		return -ENOMEM;
	d->pool = malloc(sizeof(*pool));
	if (!d->pool) {
		free(d);
		return -ENOMEM;
	}
	*d->pool = *pool;
	for (unsigned i = 0; i < pool->count; i++)
		d->pool->slot[i].fd[0] = t->slots[i].fd;
	d->uid = t->app_uid;
	d->fd = d->front.release.fd = d->previous.release.fd = d->latch.fd = -1;
	d->layout = (struct hd_message){ .version = HD_VERSION, .type = HD_HELLO,
		.count = pool->count, .width = pool->width, .height = pool->height,
		.pitch = pool->pitch };
	t->display = d;
	return 0;
}

/* Only attach between flips. Until the app has imported all the buffers
 * and returned HELLO, no Android consumer owns a frame. */
static void connect_view(struct display *d)
{
	int64_t now = now_ms();
	if (d->fd < 0 && now >= d->retry) {
		d->retry = now + 500;
		d->fd = pool_connect(d->pool, d->uid);
		d->hello = d->fd >= 0;
	}
	if (d->hello) {
		struct hd_message m;
		int fence;
		int rc = receive(d->fd, &m, &fence);
		drop_fd(&fence);
		if (rc == -EAGAIN && now < d->retry)
			return;
		d->hello = false;
		if (rc || m.type != HD_HELLO || m.serial || m.token || m.flags ||
		    m.width != d->layout.width || m.height != d->layout.height ||
		    m.pitch != d->layout.pitch || m.count != d->layout.count)
			drop_fd(&d->fd);
		else
			fprintf(stderr, "gralloc: attached with front=%llu\n",
				(unsigned long long)d->front.serial);
	}
}
#endif

/* The event loop also runs while the Guest is idle. If there are no
 * new flips, a newly attached viewer still needs the current image. */
int display_idle(struct display *d)
{
#ifdef HOSTED_GRALLOC
	if (d && d->pool && !d->broken && !d->pending && d->front.token &&
	    (d->fd < 0 || d->hello)) {
		connect_view(d);
		if (d->fd < 0)
			return 500;
		if (d->hello)
			return 20;
		struct hd_message m = { .version = HD_VERSION, .type = HD_REPLAY,
			.serial = d->front.serial, .token = d->front.token };
		if (send(d->fd, &m, sizeof(m), MSG_DONTWAIT | MSG_NOSIGNAL) != sizeof(m)) {
			drop_fd(&d->fd);
			return 500;
		}
		d->front.release.received = false;
		fprintf(stderr, "gralloc: replay serial=%llu\n", (unsigned long long)m.serial);
	}
#else
	(void)d;
#endif
	return -1;
}

static int present(struct display *d, uint64_t token)
{
	if (d->pending || token == d->front.token || d->front.serial == UINT64_MAX)
		return fail_display(d, -EPROTO);
	struct hd_message msg = { .version = HD_VERSION, .type = HD_PRESENT,
		.serial = d->front.serial + 1, .token = token };
#ifdef HOSTED_GRALLOC
	if (d->pool && (d->fd < 0 || d->hello)) {

		d->retired += d->front.token != 0;
		d->latched += token != 0;
		d->front = (struct frame){msg.serial, token, {true, -1}};
		return 0;
	}
#endif
	ssize_t n;
	do {
		n = send(d->fd, &msg, sizeof(msg), MSG_DONTWAIT | MSG_NOSIGNAL);
	} while (n < 0 && errno == EINTR);
	if (n != sizeof(msg))
		return fail_display(d, n < 0 ? -errno : -EIO);
	d->previous = d->front;
	d->front = (struct frame){ msg.serial, token, { false, -1 } };
	d->latch = (struct signal){ false, -1 };
	d->pending = true;
	d->deadline = now_ms() + FLIP_TIMEOUT_MS;
	return 0;
}

static bool matches(const struct frame *f, const struct hd_message *msg)
{
	return f->serial == msg->serial && f->token == msg->token;
}

static int collect(struct display *d)
{
	/* Bound work even if a buggy owner floods the socket with old replies. */
	for (unsigned i = 0; i < 8; i++) {
		struct hd_message m;
		struct signal *s = NULL;
		int fd;
		int rc = receive(d->fd, &m, &fd);
		if (rc == -EAGAIN)
			break;
		if (rc)
			return rc;
		if (m.width || m.height || m.pitch || m.count || !m.serial ||
		    (m.type != HD_LATCH && m.type != HD_RELEASE)) {
			drop_fd(&fd);
			return -EPROTO;
		}
		if (m.type == HD_LATCH && matches(&d->front, &m))
			s = &d->latch;
		if (m.type == HD_RELEASE && m.token) {
			if (matches(&d->previous, &m))
				s = &d->previous.release;
			else if (matches(&d->front, &m))
				s = &d->front.release;
		}
		if (!s || s->received) {
			d->ignored++;
			drop_fd(&fd);
			continue;
		}
		s->received = true;
		s->fd = fd;
		d->fences += fd >= 0;
	}
	return 0;
}

/* A readable fd alone does not prove that a sync_file succeeded. */
static int signaled(struct signal *s)
{
	if (!s->received)
		return 0;
	if (s->fd < 0)
		return 1;
	struct sync_file_info info = {0};
	if (ioctl(s->fd, SYNC_IOC_FILE_INFO, &info))
		/* Keep the descriptor pending and retry on the next poll. */
		return errno == EINTR ? 0 : -errno;
	if (info.status < 0)
		return -EIO;
	if (!info.status)
		return 0;
	drop_fd(&s->fd);
	return 1;
}

static int progress(struct display *d)
{
	if (!d->pending)
		return 1;
	int rc = collect(d);
	if (rc)
		return fail_display(d, rc);
	int latch = signaled(&d->latch);
	int release = d->previous.token ? signaled(&d->previous.release) : 1;
	if (latch < 0 || release < 0)
		return fail_display(d, latch < 0 ? latch : release);
	if (!latch || !release)
		return now_ms() >= d->deadline ? fail_display(d, -ETIMEDOUT) : 0;
	d->latched += d->front.token != 0;
	d->retired += d->previous.token != 0;
	d->previous = (struct frame){ .release.fd = -1 };
	d->pending = false;
	return 1;
}

bool display_held(const struct display *d, uint64_t token)
{
	return d && token && (token == d->front.token || token == d->previous.token);
}

int display_request(struct display *d, uint32_t epoch, struct hgpu_packet *p)
{
	if (!d)
		return -ENODEV;
	if (d->broken)
		return -ESHUTDOWN;
	if (p->session || p->flags || p->size || p->id || p->context || p->count || p->timestamp)
		return -EINVAL;
	switch (p->op) {
	case HGPU_DISPLAY_INFO:
		if (p->addr || p->value)
			return -EINVAL;
		p->id = d->layout.width;
		p->context = d->layout.height;
		p->size = d->layout.pitch;
		return 0;
	case HGPU_DISPLAY_FLIP:
		if (p->addr != d->front.token || (p->value &&
		    ((p->value >> 32) != epoch || (uint32_t)p->value - 1 >= d->layout.count)))
			return fail_display(d, -ESTALE);
		if (present(d, p->value))
			return -ESHUTDOWN;
		p->value = d->front.serial;
		return 0;
	case HGPU_DISPLAY_STATUS: {
		if (p->addr || !p->value || p->value != d->front.serial)
			return fail_display(d, -ESTALE);
		int rc = progress(d);
		if (rc < 0)
			return rc;
		p->flags = rc ? HGPU_DISPLAY_READY : 0;
		return 0;
	}
	default:
		return -EINVAL;
	}
}

/* Only on reset or teardown with the vCPUs stopped. A reboot must not
 * make a previously queued frame writable under a new token. */
int display_drain(struct display *d)
{
	if (!d)
		return 0;
	if (d->broken)
		return -ESHUTDOWN;
	int64_t deadline = now_ms() + DRAIN_TIMEOUT_MS;
	while (d->pending || d->front.token) {
		if (!d->pending && present(d, 0))
			return -ESHUTDOWN;
		int rc = progress(d);
		if (rc < 0)
			return rc;
		if (!rc) {
			if (now_ms() >= deadline)
				return fail_display(d, -ETIMEDOUT);
			usleep(2000);
		}
	}
	return 0;
}

void display_close(struct display *d)
{
	if (!d)
		return;
	fprintf(stderr, "scanout: latched=%llu retired=%llu fences=%llu ignored=%llu broken=%d\n",
		(unsigned long long)d->latched, (unsigned long long)d->retired,
		(unsigned long long)d->fences, (unsigned long long)d->ignored, d->broken);
	drop_fd(&d->latch.fd);
	drop_fd(&d->previous.release.fd);
	drop_fd(&d->front.release.fd);
#ifdef HOSTED_GRALLOC
	if (d->pool) {
		for (unsigned i = 0; i < d->pool->count; i++)
			close(d->pool->slot[i].fd[1]);
		free(d->pool);
	}
#endif
	drop_fd(&d->fd);
	free(d);
}
