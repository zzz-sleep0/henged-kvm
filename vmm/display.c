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
#include <sys/wait.h>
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
	struct hgpu_ib input[128];
	unsigned head, queued;
	int fd, viewer;
	pid_t child;
	const struct buffer_table *pool;
	struct hd_message layout;
	struct frame front, previous;
	struct signal latch, panel;
	bool pending, broken, post_latch;
	int64_t deadline, panel_deadline;
	uint64_t latched, retired, fences, ignored, overlapped;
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
	bool post = !bad && *fd >= 0 && msg->type == HD_LATCH && msg->token &&
		    msg->flags == (HD_FENCE | HD_POST_LATCH);
	if (bad || msg->version != HD_VERSION || msg->reserved ||
	    (!post && msg->flags != (*fd < 0 ? 0U : HD_FENCE))) {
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
	if (m.type != HD_HELLO || m.serial || m.flags || m.count != t->count ||
	    (m.refresh_hz && (m.refresh_hz < HGPU_MIN_REFRESH_HZ || m.refresh_hz > HGPU_MAX_REFRESH_HZ)) ||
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
	d->viewer = -1;
	d->layout = m;
	d->panel.fd = d->latch.fd = d->front.release.fd = d->previous.release.fd = -1;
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

/* The Android owner outlives individual viewers. EOF on the private socket
 * requests a clean exit. A crashed/blocked child must not outlive the VM. */
void display_reap(pid_t child)
{
	if (child <= 0)
		return;
	for (int i = 0; i < 100; i++) {
		int status;
		pid_t rc = waitpid(child, &status, WNOHANG);
		if (rc == child || (rc < 0 && errno != EINTR))
			return;
		usleep(10000);
	}
	kill(child, SIGKILL);
	while (waitpid(child, NULL, 0) < 0 && errno == EINTR)
		;
}

int display_pool(struct buffer_table *t, int fd, pid_t child, int viewer)
{
	int rc = display_take(t, fd);
	if (rc)
		return rc;
	t->display->child = child;
	t->display->viewer = viewer;
	/* Reading pixels is opt-in even when the display is enabled. */
	const char *capture = getenv("HOSTED_SCANOUT_CAPTURE");
	if (capture && *capture)
		t->display->pool = t;
	return 0;
}

int display_viewer(const struct display *d, pid_t *child)
{
	*child = d ? d->child : 0;
	return d ? d->viewer : -1;
}

static int present(struct display *d, uint64_t token)
{
	if (d->pending || token == d->front.token || d->front.serial == UINT64_MAX)
		return fail_display(d, -EPROTO);
	struct hd_message msg = { .version = HD_VERSION, .type = HD_PRESENT,
		.serial = d->front.serial + 1, .token = token };
	ssize_t n;
	do {
		n = send(d->fd, &msg, sizeof(msg), MSG_DONTWAIT | MSG_NOSIGNAL);
	} while (n < 0 && errno == EINTR);
	if (n != sizeof(msg))
		return fail_display(d, n < 0 ? -errno : -EIO);
	d->previous = d->front;
	d->front = (struct frame){ msg.serial, token, { false, -1 } };
	d->latch = (struct signal){ false, -1 };
	d->post_latch = false;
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
		if (m.type == HD_INPUT && fd < 0 && m.width && m.width <= 7) {
			if (d->queued == 128 || m.width == 7) {
				d->head = 0;
				d->queued = 1;
				d->input[0] = (struct hgpu_ib){ .id = 7 };
			} else {
				d->input[(d->head + d->queued++) % 128] = (struct hgpu_ib){
					.id = m.width, .addr = m.height, .bytes = m.pitch };
			}
			continue;
		}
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
		if (s == &d->latch)
			d->post_latch = m.flags & HD_POST_LATCH;
		d->fences += fd >= 0;
	}
	return 0;
}

/* Only a validated, still-active present fence can travel with the front.
 * A readable fd or an interrupted lookup cannot prove fence status. */
static int signaled(struct signal *s, struct signal *defer)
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
	if (!info.status) {
		if (!defer)
			return 0;
		*defer = *s;
		s->fd = -1;
		return 1;
	}
	drop_fd(&s->fd);
	return 1;
}

#include "scanout.h"

/* Allow one physical presentation to overlap rendering the next frame.
 * The next flip cannot complete until this fence has succeeded. The
 * original deadline also applies if only input polls follow the flip. */
static int check_panel(struct display *d)
{
	if (d->panel.fd < 0)
		return 1;
	int rc = signaled(&d->panel, NULL);
	if (rc < 0 || (!rc && now_ms() >= d->panel_deadline))
		return fail_display(d, rc < 0 ? rc : -ETIMEDOUT);
	return rc;
}

static int progress(struct display *d)
{
	int panel = check_panel(d);
	if (panel < 0)
		return panel;
	if (!d->pending)
		return 1;
	int rc = collect(d);
	if (rc)
		return fail_display(d, rc);
	int release = d->previous.token ? signaled(&d->previous.release, NULL) : 1;
	/* A new front is protected until its own release, regardless of whether
	 * it has reached the panel. Keep first frames, blanks and unconfirmed
	 * latches synchronous. Never defer the old buffer's release fence. */
	bool overlap = panel && release > 0 && d->post_latch && d->previous.token && d->front.token;
	int latch = signaled(&d->latch, overlap ? &d->panel : NULL);
	if (latch < 0 || release < 0)
		return fail_display(d, latch < 0 ? latch : release);
	if (!panel || !latch || !release)
		return now_ms() >= d->deadline ? fail_display(d, -ETIMEDOUT) : 0;
	if (d->panel.fd >= 0) {
		d->panel_deadline = d->deadline;
		d->overlapped++;
	}
	d->latched += d->front.token != 0;
	if (d->pool) {
		sample_frame(d, &d->previous, "release");
		sample_frame(d, &d->front, "latch");
	}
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
	case HGPU_INPUT: {
		if (check_panel(d) < 0)
			return -ESHUTDOWN;
		int rc = collect(d);
		if (rc)
			return fail_display(d, rc);
		while (d->queued && p->count < HGPU_MAX_IB) {
			p->ib[p->count++] = d->input[d->head++ % 128];
			d->queued--;
		}
		return 0;
	}
	case HGPU_DISPLAY_INFO:
		if (p->addr || p->value)
			return -EINVAL;
		p->id = d->layout.width;
		p->context = d->layout.height;
		p->size = d->layout.pitch;
		p->value = d->layout.refresh_hz;
		return 0;
	case HGPU_DISPLAY_FLIP:
		if (check_panel(d) < 0)
			return -ESHUTDOWN;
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
	if (d->overlapped)
		fprintf(stderr, "scanout: overlapped=%llu\n", (unsigned long long)d->overlapped);
	fprintf(stderr, "scanout: latched=%llu retired=%llu fences=%llu ignored=%llu broken=%d\n",
		(unsigned long long)d->latched, (unsigned long long)d->retired,
		(unsigned long long)d->fences, (unsigned long long)d->ignored, d->broken);
	drop_fd(&d->panel.fd);
	drop_fd(&d->latch.fd);
	drop_fd(&d->previous.release.fd);
	drop_fd(&d->front.release.fd);
	drop_fd(&d->viewer);
	drop_fd(&d->fd);
	display_reap(d->child);
	free(d);
}
