// SPDX-License-Identifier: GPL-2.0-only
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/eventfd.h>
#include <sys/stat.h>
#include <sys/socket.h>
#include <sys/syscall.h>
#include <limits.h>
#include <sys/wait.h>
#include <unistd.h>
#include "buffer.h"
#include "display.h"
#include "../abi/hosted-pool.h"
#include "../abi/hosted-display.h"

extern const unsigned char hk_gralloc[];
extern const uint64_t hk_gralloc_size;
extern const unsigned char hk_broker[], hk_broker_dex[];
extern const uint64_t hk_broker_size, hk_broker_dex_size;

static int record(int fd, struct hkvm_slot *s, int transmit)
{
	union { struct cmsghdr align; char buf[CMSG_SPACE(sizeof(s->fd))]; } u = {0};
	struct iovec io = {s->data, transmit ? s->length : sizeof(s->data)};
	struct msghdr m = { .msg_iov = &io, .msg_iovlen = 1,
		.msg_control = u.buf, .msg_controllen = sizeof(u.buf) };
	struct cmsghdr *c = CMSG_FIRSTHDR(&m);
	if (transmit) {
		c->cmsg_level = SOL_SOCKET;
		c->cmsg_type = SCM_RIGHTS;
		c->cmsg_len = CMSG_LEN(sizeof(s->fd));
		memcpy(CMSG_DATA(c), s->fd, sizeof(s->fd));
		return sendmsg(fd, &m, MSG_NOSIGNAL | MSG_DONTWAIT) == s->length ? 0 : -1;
	}
	ssize_t n = recvmsg(fd, &m, MSG_CMSG_CLOEXEC);
	if (n < 0)
		return -1;
	c = CMSG_FIRSTHDR(&m);
	if (!n || m.msg_flags & (MSG_CTRUNC | MSG_TRUNC) || !c ||
	    c->cmsg_type != SCM_RIGHTS || c->cmsg_level != SOL_SOCKET ||
	    c->cmsg_len != CMSG_LEN(sizeof(s->fd))) {
		if (c && c->cmsg_level == SOL_SOCKET && c->cmsg_type == SCM_RIGHTS)
			for (size_t i = 0; i < (c->cmsg_len-CMSG_LEN(0))/sizeof(int); i++)
				close(((int *)CMSG_DATA(c))[i]);
		errno = EPROTO;
		return -1;
	}
	memcpy(s->fd, CMSG_DATA(c), sizeof(s->fd));
	s->length = n;
	return 0;
}

static void drop(struct hkvm_pool *p, unsigned count)
{
	for (unsigned i = 0; i < count; i++)
		for (int j = 0; j < 2; j++)
			if (p->slot[i].fd[j] >= 0)
				close(p->slot[i].fd[j]);
}

static int allocate(int dev, struct hkvm_pool *p)
{
	/* Android uses the executable's filesystem path to choose the
	 * linker namespace. Use the trusted machine directory. */
	struct stat dir;
	if (stat(".", &dir) || dir.st_uid != geteuid() || (dir.st_mode & 0022)) {
		errno = EPERM;
		return -1;
	}
	char path[] = "./.hosted-gralloc.XXXXXX";
	int elf = mkostemp(path, O_CLOEXEC);
	if (elf < 0)
		return -1;
	size_t len = hk_gralloc_size;
	fprintf(stderr, "gralloc: allocator bytes=%zu\n", len);
	int pair[2];
	if (!len || write(elf, hk_gralloc, len) != (ssize_t)len ||
	    fchmod(elf, 0700) || socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, pair)) {
		close(elf);
		unlink(path);
		return -1;
	}
	close(elf);
	pid_t child = fork();
	if (!child) {
		char *argv[] = {"hosted-gralloc", NULL};
		char *env[] = {"ANDROID_ROOT=/system", "ANDROID_DATA=/data", NULL};
		if (dup2(pair[1], 3) < 0 || fcntl(3, F_SETFD, 0))
			_exit(126);
		execve(path, argv, env);
		perror("hosted-gralloc");
		_exit(127);
	}
	close(pair[1]);
	if (child < 0) {
		unlink(path);
		close(pair[0]);
		return -1;
	}
	unsigned i = 0;
	for (; i < HKVM_POOL_COUNT; i++) {
		struct pollfd ready = { .fd = pair[0], .events = POLLIN };
		if (poll(&ready, 1, 5000) != 1 || record(pair[0], &p->slot[i], 0))
			break;
	}
	close(pair[0]);
	if (i != HKVM_POOL_COUNT)
		kill(child, SIGKILL);
	int status, rc = -1;
	pid_t result;
	do { result = waitpid(child, &status, 0); } while (result < 0 && errno == EINTR);
	unlink(path);
	if (result == child && !status && i == HKVM_POOL_COUNT) {
		p->count = i;
		p->width = 1280;
		p->height = 720;
		p->pitch = 5120;
		rc = ioctl(dev, HKVM_POOL_REGISTER, p);
		if (rc)
			perror("HKVM_POOL_REGISTER");
	} else {
		fprintf(stderr, "Gralloc failed after %u buffers\n", i);
		errno = EIO;
	}
	drop(p, i);
	return rc;
}

/* Android chooses linker namespaces by path. Load from a trusted machine
 * directory and remove both private files once ART and JNI are ready. */
static int stage(const char *dir, char *path, const char *suffix,
		 const unsigned char *data, size_t bytes)
{
	if (snprintf(path, PATH_MAX, "%s/.hosted-XXXXXX%s", dir, suffix) >= PATH_MAX) {
		errno = ENAMETOOLONG;
		return -1;
	}
	int fd = mkostemps(path, strlen(suffix), O_CLOEXEC);
	if (fd < 0)
		return -1;
	if (write(fd, data, bytes) != (ssize_t)bytes || fchmod(fd, 0400)) {
		int err = errno;
		close(fd);
		unlink(path);
		errno = err;
		return -1;
	}
	close(fd);
	return 0;
}

static int start_broker(struct buffer_table *t, struct hkvm_pool *p)
{
	char dir[PATH_MAX], dex[PATH_MAX], lib[PATH_MAX], uid[16];
	struct stat st;
	int pair[2], rc;
	if (!getcwd(dir, sizeof(dir)) || stat(".", &st))
		return -errno;
	if (st.st_uid != 0 || (st.st_mode & 0022) || geteuid() != 0)
		return -EPERM;
	if (stage(dir, dex, ".dex", hk_broker_dex, hk_broker_dex_size))
		return -errno;
	if (stage(dir, lib, ".so", hk_broker, hk_broker_size)) {
		rc = -errno;
		goto out_dex;
	}
	if (socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, pair)) {
		rc = -errno;
		goto out_files;
	}
	/* Independent of the display queue, even with a paused Guest or a
	 * full input socket. The broker writes once per visibility change. */
	int viewer = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
	if (viewer >= 0 && viewer <= 3) {
		int copy = fcntl(viewer, F_DUPFD_CLOEXEC, 4);
		close(viewer);
		viewer = copy;
	}
	if (viewer < 0)
		perror("viewer eventfd");
	snprintf(uid, sizeof(uid), "%u", t->app_uid);
	pid_t child = fork();
	if (!child) {
		if (dup2(pair[1], 3) < 0 || fcntl(3, F_SETFD, 0) ||
		    (viewer >= 0 && (dup2(viewer, 4) < 0 || fcntl(4, F_SETFD, 0))) ||
		    syscall(SYS_close_range, viewer >= 0 ? 5 : 4, UINT_MAX, 0) ||
		    setenv("CLASSPATH", dex, 1))
			_exit(126);
		execl("/system/bin/app_process", "app_process", "/system/bin",
		      "--nice-name=hosted-broker", "org.hosted.linux.Broker", uid, lib,
		      viewer >= 0 ? "4" : "-1", NULL);
		_exit(127);
	}
	rc = -errno;
	close(pair[1]);
	if (child < 0)
		goto fail;
	for (unsigned i = 0; i < p->count; i++) {
		struct hkvm_slot slot = p->slot[i];
		slot.fd[0] = t->slots[i].fd;
		if (record(pair[0], &slot, 1)) {
			rc = -EIO;
			goto fail;
		}
	}
	struct pollfd ready = { .fd = pair[0], .events = POLLIN };
	rc = poll(&ready, 1, 5000);
	if (rc <= 0) {
		rc = rc < 0 ? -errno : -ETIMEDOUT;
		goto fail;
	}
	rc = display_pool(t, pair[0], child, viewer);
	if (!rc) {
		fprintf(stderr, "gralloc: display owner pid=%d\n", child);
		goto out_files;
	}
fail:
	if (viewer >= 0)
		close(viewer);
	close(pair[0]);
	display_reap(child);
out_files:
	unlink(lib);
out_dex:
	unlink(dex);
	return rc;
}

int pool_prepare(int dev, uint64_t seq, struct buffer_table *t, bool run)
{
	struct hkvm_pool p = { .seq = seq };
	if (ioctl(dev, HKVM_POOL_QUERY, &p))
		return -1;
	if (!p.count) {
		if (allocate(dev, &p))
			return -1;
		fprintf(stderr, "gralloc: registered %u slots\n", p.count);
		if (ioctl(dev, HKVM_POOL_QUERY, &p))
			return -1;
	}
	if (p.count != HKVM_POOL_COUNT || p.width != 1280 || p.height != 720 || p.pitch != 5120) {
		errno = EPROTO;
		return -1;
	}
	if (!run)
		return 0;
	if (ioctl(dev, HKVM_POOL_EXPORT, &p))
		return -1;
	int rc = 0;
	for (unsigned i = 0; i < p.count; i++) {
		rc = buffer_take(t, p.slot[i].fd[0]);
		if (rc)
			break;
		p.slot[i].fd[0] = -1;
	}
	if (!rc)
		rc = start_broker(t, &p);
	drop(&p, p.count);
	if (rc) {
		buffer_close(t);
		errno = -rc;
		return -1;
	}
	fprintf(stderr, "gralloc: exported %u slots from VM\n", p.count);
	return 0;
}
