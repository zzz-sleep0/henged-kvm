// SPDX-License-Identifier: GPL-2.0-only
/* Use the real eventfd and simulated Android cgroup v1 files. */
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <sys/eventfd.h>
#include <unistd.h>
#include "foreground.h"
#include "gpu.h"

#include <linux/sched.h>
#include <linux/sched/types.h>
#include <sys/syscall.h>

static struct sched_attr attr;
static int deny_hint;

static int mock_sched(long op, int pid, struct sched_attr *a, unsigned size, ...)
{
	assert(!pid);
	if (op == SYS_sched_getattr) {
		assert(size == sizeof(*a));
		*a = attr;
		return 0;
	}
	assert(op == SYS_sched_setattr && !size);
	assert(a->sched_flags == (SCHED_FLAG_KEEP_ALL | SCHED_FLAG_UTIL_CLAMP_MIN));
	assert(a->sched_nice == attr.sched_nice && a->sched_util_max == attr.sched_util_max);
	if (deny_hint) {
		errno = EPERM;
		return -1;
	}
	attr.sched_util_min = a->sched_util_min == UINT32_MAX ? 0 : a->sched_util_min;
	return 0;
}

#define syscall mock_sched
#include "util-hint.c"
#undef syscall

static void test_hint(void)
{
	unsigned owned = 0;
	attr = (struct sched_attr){ .size = sizeof(attr), .sched_util_max = 800, .sched_nice = 4 };
	assert(util_hint(&owned, 801) == -EOPNOTSUPP && !owned);
	attr.sched_flags = SCHED_FLAG_RESET_ON_FORK;
	assert(util_hint(&owned, 420) == -EOPNOTSUPP && !owned);
	attr.sched_flags = 0;
	deny_hint = 1;
	assert(util_hint(&owned, 420) == -EPERM && !owned);
	deny_hint = 0;
	assert(!util_hint(&owned, 420) && owned == 420 && attr.sched_util_min == 420);
	assert(!util_hint(&owned, 0) && !owned && !attr.sched_util_min);
	assert(!util_hint(&owned, 420));
	attr.sched_util_min = 333;
	assert(util_hint(&owned, 0) == -EBUSY && !owned);
	assert(util_hint(&owned, 420) == -EBUSY && attr.sched_util_min == 333);
	attr.size = SCHED_ATTR_SIZE_VER0;
	assert(util_hint(&owned, 420) == -EOPNOTSUPP && !owned);
}

struct gpu_backend { unsigned workers; };
static pid_t pids[] = { 0, 100001, 100002, 100003 };
static int groups[4][2], writes, fail_at, silent_at, missing, deny_restore;
static const char *const paths[] = {
	"/dev/cpuctl/background/cgroup.procs", "/dev/cpuset/cgroup.procs",
	"/dev/cpuctl/top-app/cgroup.procs", "/dev/cpuset/top-app/cgroup.procs"
};

unsigned gpu_worker_pids(const struct gpu_backend *gpu, pid_t *out, unsigned capacity)
{
	assert(capacity >= gpu->workers);
	memcpy(out, pids + 2, gpu->workers * sizeof(*out));
	return gpu->workers;
}

static unsigned hint, hint_calls;

void gpu_foreground_hint(struct gpu_backend *gpu, unsigned minimum)
{
	assert(gpu);
	hint = minimum;
	hint_calls++;
}

static int index_of(pid_t pid)
{
	for (int i = 0; i < 4; i++)
		if (pids[i] == pid)
			return i;
	abort();
}

static FILE *proc_file(const char *path, const char *mode)
{
	int pid;
	assert(!strcmp(mode, "re") && sscanf(path, "/proc/%d/cgroup", &pid) == 1);
	int i = index_of(pid);
	FILE *f = tmpfile();
	assert(f);
	fprintf(f, "10:freezer:/a/longer/path/than/the/old/buffer\n9:cpuset:%s\n0::/\n",
		groups[i][1] ? "/top-app" : "/");
	if (!missing)
		fprintf(f, "42:cpuacct,cpu:%s\n", groups[i][0] == 2 ? "/other" :
			groups[i][0] ? "/top-app" : "/background");
	rewind(f);
	return f;
}

static int mock_open(const char *path, int flags)
{
	assert(flags == (O_WRONLY | O_CLOEXEC | O_NOFOLLOW));
	for (int i = 0; i < 4; i++)
		if (!strcmp(path, paths[i])) {
			if (i < 2 && deny_restore) {
				errno = EACCES;
				return -1;
			}
			return 100 + i;
		}
	abort();
}

static ssize_t mock_write(int fd, const char *number, size_t len)
{
	assert(fd >= 100 && fd < 104 && len == strlen(number));
	int i = index_of(atoi(number));
	if (++writes == fail_at) {
		errno = EACCES;
		return -1;
	}
	if (writes != silent_at)
		groups[i][fd % 2] = fd >= 102;
	return len;
}

static int mock_close(int fd)
{
	assert(fd >= 100 && fd < 104);
	return 0;
}

#define fopen proc_file
#define open mock_open
#define write mock_write
#define close mock_close
#include "foreground.c"
#undef close
#undef write
#undef open
#undef fopen

static void check(int count, int expected)
{
	for (int i = 0; i < count; i++)
		assert(groups[i][0] == expected && groups[i][1] == expected);
}

static void edge(struct foreground *fg, int n)
{
	assert(!eventfd_write(fg->viewer, n));
	foreground_event(fg);
}

int main(void)
{
	test_hint();
	struct foreground fg;
	struct gpu_backend g = { .workers = 1 };
	int fd = eventfd(0, EFD_NONBLOCK);
	assert(fd >= 0);
	pids[0] = getpid();
	unsetenv("HOSTED_FOREGROUND_SCHED");
	unsetenv("HOSTED_FOREGROUND_UCLAMP");
	foreground_init(&fg, &g, 0, fd);
	assert(fg.viewer < 0 && !writes);
	foreground_init(&fg, &g, pids[1], fd);
	foreground_event(&fg);
	edge(&fg, 2);
	assert(!writes && !fg.visible);
	edge(&fg, 1);
	check(3, 1);
	/* A new worker inherits its parent's groups while the viewer is up. */
	g.workers++;
	memcpy(groups[3], groups[0], sizeof(groups[3]));
	edge(&fg, 2);
	assert(fg.visible && writes == 6);
	edge(&fg, 3);
	check(4, 0);
	assert(!fg.moved && !fg.visible && writes == 14);
	for (int i = 1; i <= 8; i++) {
		fail_at = writes + i;
		edge(&fg, 1);
		assert(!fg.moved);
		check(4, 0);
		edge(&fg, 1);
	}
	silent_at = writes + 4;
	edge(&fg, 1);
	check(4, 0);
	edge(&fg, 1);
	int before = writes;
	missing = 1;
	edge(&fg, 1);
	edge(&fg, 1);
	missing = 0;
	deny_restore = 1;
	edge(&fg, 1);
	edge(&fg, 1);
	deny_restore = 0;
	groups[1][0] = 1;
	edge(&fg, 1);
	edge(&fg, 1);
	groups[1][0] = 0;
	assert(before == writes);
	edge(&fg, 1);
	check(4, 1);
	fail_at = writes + 2;
	edge(&fg, 1);
	assert(fg.moved && !fg.visible);
	foreground_finish(&fg);
	check(4, 0);
	edge(&fg, 1);
	groups[1][0] = 2;
	edge(&fg, 1);
	assert(!fg.moved && groups[1][0] == 2 && !groups[1][1]);
	groups[1][0] = 0;
	check(4, 0);
	assert(!hint_calls);
	const char *invalid[] = { "", "0", "-6", "410x", "1025", " 10", "18446744073709551616" };
	for (unsigned i = 0; i < sizeof(invalid) / sizeof(*invalid); i++) {
		setenv("HOSTED_FOREGROUND_UCLAMP", invalid[i], 1);
		foreground_init(&fg, &g, pids[1], fd);
		edge(&fg, 1);
		assert(fg.moved && !hint_calls);
		edge(&fg, 1);
	}
	setenv("HOSTED_FOREGROUND_UCLAMP", "420", 1);
	foreground_init(&fg, &g, pids[1], fd);
	fail_at = writes + 5;
	edge(&fg, 1);
	assert(!fg.moved && !hint_calls);
	edge(&fg, 1);
	edge(&fg, 1);
	assert(hint == 420 && hint_calls == 1);
	edge(&fg, 2);
	assert(hint == 420 && hint_calls == 1);
	edge(&fg, 1);
	assert(!hint && hint_calls == 2);
	setenv("HOSTED_FOREGROUND_SCHED", "off", 1);
	foreground_init(&fg, &g, pids[1], fd);
	assert(fg.viewer < 0 && !fg.moved && hint_calls == 2);
	setenv("HOSTED_FOREGROUND_SCHED", "invalid", 1);
	foreground_init(&fg, &g, pids[1], fd);
	assert(fg.viewer < 0 && !fg.moved && hint_calls == 2);
	setenv("HOSTED_FOREGROUND_SCHED", "1", 1);
	foreground_init(&fg, &g, pids[1], fd);
	assert(fg.viewer < 0 && fg.moved && hint == 420 && hint_calls == 3);
	check(4, 1);
	foreground_finish(&fg);
	check(4, 0);
	assert(!hint && hint_calls == 4);
	close(fd);
	puts("foreground scheduling tests passed");
}
