// SPDX-License-Identifier: GPL-2.0-only
/* Real seqpacket and SCM_RIGHTS with controlled fence status and time. */
#define _GNU_SOURCE
#include <assert.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/sync_file.h>
#include <poll.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <sys/eventfd.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include "buffer.h"
#include "display.h"
#include "../abi/hosted-display.h"
#include "../abi/hosted-gpu.h"

static time_t elapsed;
int __real_clock_gettime(clockid_t clock, struct timespec *t);
int __wrap_clock_gettime(clockid_t clock, struct timespec *t)
{
	int rc = __real_clock_gettime(clock, t);
	if (!rc && clock == CLOCK_MONOTONIC)
		t->tv_sec += elapsed;
	return rc;
}

static int failed, interrupted;
int __wrap_ioctl(int fd, unsigned long cmd, ...)
{
	va_list ap;
	va_start(ap, cmd);
	struct sync_file_info *info = va_arg(ap, struct sync_file_info *);
	va_end(ap);
	assert(cmd == SYNC_IOC_FILE_INFO && (fcntl(fd, F_GETFD) & FD_CLOEXEC));
	if (interrupted) {
		interrupted = 0;
		errno = EINTR;
		return -1;
	}
	struct pollfd p = { .fd = fd, .events = POLLIN };
	info->status = failed ? -EIO : poll(&p, 1, 0);
	return 0;
}

static unsigned fdcount(void)
{
	DIR *d = opendir("/proc/self/fd");
	assert(d);
	unsigned count = 0;
	while (readdir(d))
		count++;
	closedir(d);
	return count;
}

static int peer;
static const uint64_t a = (1ULL << 32) + 1, b = (1ULL << 32) + 2, c = (1ULL << 32) + 3;
static const struct hd_message hello = { .version = HD_VERSION, .type = HD_HELLO,
	.width = 32, .height = 32, .pitch = 128, .count = 3 };
static struct buffer_table table = { .count = 3, .slots = {
	{.size = 4096}, {.size = 4096}, {.size = 4096} } };

static void send_msg(struct hd_message m, int fd, unsigned count)
{
	int fds[4] = {fd, fd, fd, fd};
	union { struct cmsghdr hdr; char buf[CMSG_SPACE(sizeof(fds))]; } u = {0};
	struct iovec iov = { &m, sizeof(m) };
	struct msghdr h = { .msg_iov = &iov, .msg_iovlen = 1 };
	if (count) {
		m.flags |= HD_FENCE;
		h.msg_control = u.buf;
		h.msg_controllen = CMSG_SPACE(count * sizeof(int));
		struct cmsghdr *hdr = CMSG_FIRSTHDR(&h);
		hdr->cmsg_level = SOL_SOCKET;
		hdr->cmsg_type = SCM_RIGHTS;
		hdr->cmsg_len = CMSG_LEN(count * sizeof(int));
		memcpy(CMSG_DATA(hdr), fds, count * sizeof(int));
	}
	assert(sendmsg(peer, &h, MSG_NOSIGNAL) == sizeof(m));
}

static void reply(struct hd_message m, unsigned type, int fd)
{
	m.type = type;
	send_msg(m, fd, fd >= 0);
}

static int connect_owner(struct hd_message layout, int type)
{
	int pair[2];
	assert(!socketpair(AF_UNIX, type, 0, pair));
	peer = pair[0];
	send_msg(layout, -1, 0);
	int rc = display_take(&table, pair[1]);
	if (rc) {
		close(pair[0]);
		close(pair[1]);
	} else {
		assert(fcntl(pair[1], F_GETFD) & FD_CLOEXEC);
	}
	return rc;
}

static struct hd_message take(uint64_t token)
{
	struct hd_message msg;
	assert(recv(peer, &msg, sizeof(msg), 0) == sizeof(msg));
	assert(msg.type == HD_PRESENT && msg.version == HD_VERSION && msg.token == token);
	return msg;
}

static struct hd_message flip(uint64_t previous, uint64_t next)
{
	struct hgpu_packet p = { .op = HGPU_DISPLAY_FLIP, .addr = previous, .value = next };
	assert(!display_request(table.display, next >> 32, &p));
	struct hd_message msg = take(next);
	assert(msg.serial == p.value);
	return msg;
}

static int ready(struct hd_message m)
{
	struct hgpu_packet p = { .op = HGPU_DISPLAY_STATUS, .value = m.serial };
	int rc = display_request(table.display, m.token >> 32, &p);
	return rc ? rc : (int)p.flags;
}

static void finish(void)
{
	display_close(table.display);
	table.display = NULL;
	if (peer >= 0)
		close(peer);
}

static void viewer_lifetime(void)
{
	int pair[2], viewer = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
	pid_t child;
	assert(viewer >= 0 && display_viewer(NULL, &child) == -1 && !child);
	assert(!socketpair(AF_UNIX, SOCK_SEQPACKET, 0, pair));
	peer = pair[0];
	send_msg(hello, -1, 0);
	assert(!display_pool(&table, pair[1], 0, viewer));
	assert(display_viewer(table.display, &child) == viewer && !child);
	finish();
	assert(fcntl(viewer, F_GETFD) < 0 && errno == EBADF);
	assert(!connect_owner(hello, SOCK_SEQPACKET));
	assert(display_viewer(table.display, &child) == -1 && !child);
	finish();
}

static void rotation(void)
{
	assert(!connect_owner(hello, SOCK_SEQPACKET));
	struct hgpu_packet info = { .op = HGPU_DISPLAY_INFO };
	struct display *d = table.display;
	assert(!display_request(d, 1, &info));
	assert(info.id == 32 && info.context == 32 && info.size == 128 && !info.value);
	struct hd_message first = flip(0, c);
	assert(!ready(first) && display_held(d, c) && !display_held(d, b));
	reply(first, HD_LATCH, -1);
	assert(ready(first) == 1 && display_held(d, c));
	struct hd_message second = flip(c, a);
	assert(display_held(d, a) && display_held(d, c) && !display_held(d, b));
	reply(second, HD_LATCH, -1);
	struct hd_message wrong = first;
	wrong.token += 1ULL << 32;
	reply(wrong, HD_RELEASE, -1);
	assert(!ready(second));
	int sync = eventfd(0, EFD_CLOEXEC);
	assert(sync >= 0);
	reply(first, HD_RELEASE, sync);
	reply(first, HD_RELEASE, -1); /* cannot cancel the queued fence */
	assert(!ready(second) && display_held(d, c));
	assert(!eventfd_write(sync, 1));
	interrupted = 1;
	assert(!ready(second) && !interrupted && display_held(d, c));
	assert(ready(second) == 1 && !display_held(d, c));
	struct hd_message third = flip(a, b);
	reply(second, HD_RELEASE, -1);
	assert(!ready(third));
	eventfd_t value;
	assert(!eventfd_read(sync, &value));
	reply(third, HD_LATCH, sync); /* a legacy latch must finish synchronously */
	assert(!ready(third) && display_held(d, a));
	assert(!eventfd_write(sync, 1));
	assert(ready(third) == 1);
	struct hd_message fourth = flip(b, c);
	reply(fourth, HD_LATCH, -1);
	reply(third, HD_RELEASE, -1);
	assert(ready(fourth) == 1);
	struct hd_message blank = flip(c, 0);
	reply(blank, HD_LATCH, -1);
	reply(first, HD_RELEASE, sync); /* same token, different presentation */
	assert(!ready(blank));
	reply(fourth, HD_RELEASE, -1);
	assert(ready(blank) == 1 && !display_held(d, c));
	assert(!display_drain(d));
	close(sync);
	finish();
}

static void panel_reply(struct hd_message m, int fd)
{
	m.flags = HD_POST_LATCH;
	reply(m, HD_LATCH, fd);
}

static void overlap(void)
{
	struct hd_message layout = hello;
	layout.refresh_hz = 120;
	assert(!connect_owner(layout, SOCK_SEQPACKET));
	struct display *d = table.display;
	struct hgpu_packet info = { .op = HGPU_DISPLAY_INFO };
	assert(!display_request(d, 1, &info) && info.value == 120);
	int first = eventfd(0, EFD_CLOEXEC), panel = eventfd(0, EFD_CLOEXEC);
	int release = eventfd(0, EFD_CLOEXEC), next = eventfd(0, EFD_CLOEXEC);
	assert(first >= 0 && panel >= 0 && release >= 0 && next >= 0);
	struct hd_message one = flip(0, a);
	panel_reply(one, first);
	assert(!ready(one)); /* first modeset */
	assert(!eventfd_write(first, 1) && ready(one) == 1);

	struct hd_message two = flip(a, b);
	panel_reply(two, panel);
	reply(one, HD_RELEASE, release);
	assert(!ready(two) && display_held(d, a) && display_held(d, b));
	assert(!eventfd_write(release, 1));
	assert(ready(two) == 1 && !display_held(d, a) && display_held(d, b));
	assert(ready(two) == 1); /* status is idempotent while the panel is busy */

	struct hd_message three = flip(b, c);
	reply(two, HD_RELEASE, -1);
	panel_reply(three, next);
	assert(!ready(three) && display_held(d, b) && display_held(d, c));
	assert(!eventfd_write(panel, 1));
	interrupted = 1;
	assert(!ready(three) && !interrupted);
	assert(ready(three) == 1 && !display_held(d, b) && display_held(d, c));
	struct hd_message blank = flip(c, 0);
	reply(blank, HD_LATCH, -1);
	reply(three, HD_RELEASE, -1);
	assert(!ready(blank) && display_held(d, c));
	assert(!eventfd_write(next, 1) && ready(blank) == 1);
	assert(!display_drain(d) && !display_held(d, c));
	close(first);
	close(panel);
	close(release);
	close(next);
	finish();
}

static void panel_faults(void)
{
	for (unsigned i = 0; i < 7; i++) {
		assert(!connect_owner(hello, SOCK_SEQPACKET));
		struct hd_message one = flip(0, a);
		reply(one, HD_LATCH, -1);
		assert(ready(one) == 1);
		struct hd_message two = flip(a, b);
		int fd = eventfd(0, EFD_CLOEXEC);
		assert(fd >= 0);
		if (i == 0) {
			one.flags = HD_POST_LATCH;
			reply(one, HD_RELEASE, fd);
		} else if (i == 6) {
			panel_reply(two, -1); /* invalid even if input reads it first */
			struct hgpu_packet input = { .op = HGPU_INPUT };
			assert(display_request(table.display, 1, &input) == -ESHUTDOWN);
			assert(ready(two) == -ESHUTDOWN && display_held(table.display, a));
			close(fd);
			finish();
			continue;
		} else {
			reply(one, HD_RELEASE, -1);
			panel_reply(two, i == 1 ? -1 : fd);
		}
		if (i < 3) {
			failed = i == 2;
			assert(ready(two) == -ESHUTDOWN && display_held(table.display, a));
		} else {
			assert(ready(two) == 1);
			failed = i != 5;
			if (i == 5)
				elapsed += 5; /* keep the original deadline even on idle input polls */
			struct hgpu_packet req = i != 4 ? (struct hgpu_packet){ .op = HGPU_INPUT }
				: (struct hgpu_packet){ .op = HGPU_DISPLAY_FLIP, .addr = b, .value = c };
			assert(display_request(table.display, 1, &req) == -ESHUTDOWN);
		}
		failed = 0;
		assert(display_held(table.display, b) && display_drain(table.display) == -ESHUTDOWN);
		close(fd);
		finish();
	}
}

static void reboot(void)
{
	assert(!connect_owner(hello, SOCK_SEQPACKET));
	struct hd_message yes = flip(0, b);
	pid_t child = fork();
	assert(child >= 0);
	if (!child) {
		reply(yes, HD_LATCH, -1);
		struct hd_message off = take(0);
		reply(off, HD_LATCH, -1);
		usleep(20000);
		reply(yes, HD_RELEASE, -1);
		_exit(0);
	}
	assert(!display_drain(table.display) && !display_held(table.display, b));
	int status;
	assert(waitpid(child, &status, 0) == child && status == 0);
	struct hd_message again = flip(0, b + (1ULL << 32));
	assert(again.serial == yes.serial + 2);
	reply(yes, HD_LATCH, -1);
	assert(!ready(again));
	reply(again, HD_LATCH, -1);
	assert(ready(again) == 1);
	struct hgpu_packet stale = { .op = HGPU_DISPLAY_FLIP, .addr = again.token, .value = a };
	assert(display_request(table.display, 2, &stale) == -ESHUTDOWN);
	assert(display_drain(table.display) == -ESHUTDOWN);
	finish();
}

static void faults(void)
{
	struct hd_message layout = hello;
	layout.pitch++;
	assert(connect_owner(layout, SOCK_SEQPACKET) == -EINVAL);
	layout = hello;
	layout.height++;
	assert(connect_owner(layout, SOCK_SEQPACKET) == -EINVAL);
	assert(connect_owner(hello, SOCK_STREAM) == -EPROTOTYPE);
	layout = hello;
	layout.refresh_hz = HGPU_MIN_REFRESH_HZ - 1;
	assert(connect_owner(layout, SOCK_SEQPACKET) == -EINVAL);
	layout.refresh_hz = HGPU_MAX_REFRESH_HZ + 1;
	assert(connect_owner(layout, SOCK_SEQPACKET) == -EINVAL);
	layout.refresh_hz = (1ULL << 32) + 60;
	assert(connect_owner(layout, SOCK_SEQPACKET) == -EINVAL);
	for (unsigned i = 0; i < 5; i++) {
		assert(!connect_owner(hello, SOCK_SEQPACKET));
		struct hd_message m = flip(0, c);
		int fd = eventfd(0, EFD_CLOEXEC);
		assert(fd >= 0);
		m.type = HD_LATCH;
		switch (i) {
		case 0: close(peer); peer = -1; break;
		case 1: send_msg(m, fd, 2); break;
		case 2: send_msg(m, fd, 4); break;
		case 3: m.flags = HD_FENCE; send_msg(m, -1, 0); break;
		case 4: failed = 1; send_msg(m, fd, 1); break;
		}
		assert(ready(m) == -ESHUTDOWN && display_held(table.display, c));
		close(fd);
		finish();
	}
}

static void seat(void)
{
	assert(!connect_owner(hello, SOCK_SEQPACKET));
	struct hd_message frame = flip(0, a);
	struct hd_message key = { .version = HD_VERSION, .type = HD_INPUT,
		.width = 1, .height = 30, .pitch = 1 };
	send_msg(key, -1, 0);
	reply(frame, HD_LATCH, -1);
	struct hgpu_packet p = { .op = HGPU_INPUT };
	assert(!display_request(table.display, 1, &p));
	assert(p.count == 1 && p.ib[0].id == 1 && p.ib[0].addr == 30 && p.ib[0].bytes == 1);
	p = (struct hgpu_packet){ .op = HGPU_DISPLAY_STATUS, .value = frame.serial };
	assert(!display_request(table.display, 1, &p) && p.flags == HGPU_DISPLAY_READY);
	send_msg(key, -1, 0);
	key.width = 7;
	send_msg(key, -1, 0);
	p = (struct hgpu_packet){ .op = HGPU_INPUT };
	assert(!display_request(table.display, 1, &p));
	assert(p.count == 1 && p.ib[0].id == 7);
	struct hd_message motion = { .version = HD_VERSION, .type = HD_INPUT,
		.width = 2, .height = (uint32_t)-37, .pitch = 42 };
	send_msg(motion, -1, 0);
	send_msg((struct hd_message){ .version = HD_VERSION, .type = HD_INPUT,
		.width = 5, .height = 4, .pitch = (1279u << 16) | 719 }, -1, 0);
	send_msg((struct hd_message){ .version = HD_VERSION, .type = HD_INPUT,
		.width = 6 }, -1, 0);
	p = (struct hgpu_packet){ .op = HGPU_INPUT };
	assert(!display_request(table.display, 1, &p));
	assert(p.count == 3 && p.ib[0].id == 2 && (int32_t)p.ib[0].addr == -37);
	assert(p.ib[0].bytes == 42 && p.ib[1].id == 5 && p.ib[1].addr == 4);
	assert(p.ib[1].bytes == ((1279u << 16) | 719) && p.ib[2].id == 6);
	p = (struct hgpu_packet){ .op = HGPU_INPUT };
	assert(!display_request(table.display, 1, &p) && !p.count);
	finish();
	puts("PASS input interleaved with display callbacks and focus reset");
}

int main(void)
{
	seat();
	alarm(8);
	unsigned n = fdcount();
	viewer_lifetime();
	rotation();
	overlap();
	panel_faults();
	reboot();
	faults();
	assert(n == fdcount());
	puts("PASS scanout: triple buffer, latch/release order, fences, reboot, fault and fd lifetime");
	return 0;
}
