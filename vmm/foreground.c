// SPDX-License-Identifier: GPL-2.0-only
/* One Android scheduling domain per visible VM. A Guest PID is never a
 * host PID. Only the device loop and its unreaped children can be moved.
 * Workers forked while visible inherit the VMM's current placement. */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/eventfd.h>
#include <unistd.h>
#include "foreground.h"
#include "gpu.h"
#include "../abi/hosted-gpu-ring.h"

static const char *const controllers[] = { "cpu", "cpuset" };
static const char *const mounts[] = { "/dev/cpuctl", "/dev/cpuset" };
static const struct placement top = { .group = { "/top-app", "/top-app" } };

/* Hierarchy IDs, controller order and co-mounted controllers vary by host. */
static int membership(pid_t pid, struct placement *out)
{
	char path[64], *line = NULL;
	size_t size = 0;
	snprintf(path, sizeof(path), "/proc/%d/cgroup", pid);
	FILE *f = fopen(path, "re");
	if (!f)
		return errno == ENOENT ? -ESRCH : -errno;
	*out = (struct placement){0};
	while (getline(&line, &size, f) >= 0) {
		char *group = line;
		strsep(&group, ":");
		char *list = strsep(&group, ":");
		if (!group || group[0] != '/')
			continue;
		group[strcspn(group, "\n")] = 0;
		if (strstr(group, "/..") ||
		    strlen(group) >= sizeof(out->group[0]))
			continue;
		while (list) {
			char *name = strsep(&list, ",");
			for (int i = 0; i < 2; i++)
				if (!strcmp(name, controllers[i]))
					strcpy(out->group[i], group);
		}
	}
	int rc = ferror(f) ? -EIO : 0;
	free(line);
	fclose(f);
	if (rc)
		return rc;
	return out->group[0][0] && out->group[1][0] ? 0 : -ENODEV;
}

static int open_group(int controller, const char *group)
{
	char path[320];
	snprintf(path, sizeof(path), "%s%s/cgroup.procs", mounts[controller],
		 !strcmp(group, "/") ? "" : group);
	return open(path, O_WRONLY | O_CLOEXEC | O_NOFOLLOW);
}

static int move_pid(int controller, const char *group, pid_t pid)
{
	char number[32];
	int fd = open_group(controller, group);
	if (fd < 0)
		return -errno;
	int n = snprintf(number, sizeof(number), "%d\n", pid);
	ssize_t written;
	do {
		written = write(fd, number, n);
	} while (written < 0 && errno == EINTR);
	int rc = written == n ? 0 : written < 0 ? -errno : -EIO;
	close(fd);
	return rc;
}

static bool same(const struct placement *a, const struct placement *b)
{
	return !strcmp(a->group[0], b->group[0]) && !strcmp(a->group[1], b->group[1]);
}

/* On rollback also handle a partially migrated pair. Leave any independent
 * change by Android alone. Try both controllers even when one restore fails. */
static int place(pid_t pid, const struct placement *from, const struct placement *to)
{
	struct placement current;
	int rc = membership(pid, &current);
	if (rc)
		return rc;
	for (int i = 0; i < 2; i++) {
		if (!strcmp(current.group[i], to->group[i]))
			continue;
		if (strcmp(current.group[i], from->group[i])) {
			if (!rc)
				rc = -ESTALE;
			continue;
		}
		int err = move_pid(i, to->group[i], pid);
		if (err)
			rc = err;
	}
	if (!rc)
		rc = membership(pid, &current);
	return rc ? rc : same(&current, to) ? 0 : -EIO;
}

static void change(struct foreground *fg, bool on)
{
	pid_t pids[2 + HGPU_MAX_SESSIONS] = { getpid(), fg->broker };
	unsigned count = 2 + gpu_worker_pids(fg->gpu, pids + 2, HGPU_MAX_SESSIONS);
	int rc = 0;
	if (on) {
		/* Snapshot before changing the parent. A different initial child
		 * placement cannot safely be restored from the parent's snapshot. */
		rc = membership(pids[0], &fg->original);
		for (unsigned i = 1; !rc && i < count; i++) {
			struct placement child;
			rc = membership(pids[i], &child);
			if (!rc && !same(&child, &fg->original))
				rc = -EXDEV;
		}
		/* Check that the way back is writable before changing anything. */
		for (int i = 0; !rc && i < 2; i++) {
			if (!strcmp(fg->original.group[i], top.group[i]))
				continue;
			int fd = open_group(i, fg->original.group[i]);
			if (fd < 0)
				rc = -errno;
			else
				close(fd);
		}
		if (rc) {
			fprintf(stderr, "foreground: unavailable (%d)\n", rc);
			return;
		}
		fg->moved = true;
		for (unsigned i = 0; i < count; i++) {
			rc = place(pids[i], &fg->original, &top);
			if (rc) {
				fprintf(stderr, "foreground: top-app failed pid=%d (%d), rolling back\n",
					pids[i], rc);
				count = i + 1;
				break;
			}
		}
		if (!rc) {
			if (fg->util_min)
				gpu_foreground_hint(fg->gpu, fg->util_min);
			fprintf(stderr, "foreground: top-app processes=%u\n", count);
			return;
		}
	} else if (fg->util_min && fg->moved) {
		gpu_foreground_hint(fg->gpu, 0);
	}
	if (!fg->moved)
		return;
	fg->moved = false;
	for (unsigned i = 0; i < count; i++) {
		rc = place(pids[i], &top, &fg->original);
		if (rc == -ESTALE) {
			/* Android now owns this placement. Do not reclaim it on retry. */
			fprintf(stderr, "foreground: preserved external placement pid=%d\n", pids[i]);
		} else if (rc && rc != -ESRCH) {
			fprintf(stderr, "foreground: restore failed pid=%d (%d)\n", pids[i], rc);
			fg->moved = true;
		}
	}
	if (!fg->moved)
		fprintf(stderr, "foreground: restored processes=%u\n", count);
}

void foreground_init(struct foreground *fg, struct gpu_backend *gpu, pid_t broker, int viewer)
{
	const char *mode = getenv("HOSTED_FOREGROUND_SCHED");
	*fg = (struct foreground){ .gpu = gpu, .broker = broker, .viewer = -1 };
	if (broker <= 0 || !gpu || (mode && (!strcmp(mode, "0") || !strcmp(mode, "off"))))
		return;
	bool always = mode && (!strcmp(mode, "1") || !strcmp(mode, "on"));
	if (!always && mode && *mode && strcmp(mode, "auto")) {
		fprintf(stderr, "foreground: ignoring invalid HOSTED_FOREGROUND_SCHED\n");
		return;
	}
	const char *value = getenv("HOSTED_FOREGROUND_UCLAMP");
	if (value && *value) {
		unsigned long min = strtoul(value, NULL, 10);
		if (value[strspn(value, "0123456789")] || min > 1024)
			fprintf(stderr, "foreground: ignoring invalid HOSTED_FOREGROUND_UCLAMP\n");
		else
			fg->util_min = min;
	}
	if (always) {
		change(fg, true);
		return;
	}
	fg->viewer = viewer;
}

void foreground_event(struct foreground *fg)
{
	eventfd_t changes;
	int rc;
	do {
		rc = eventfd_read(fg->viewer, &changes);
	} while (rc && errno == EINTR);
	if (rc) {
		if (errno != EAGAIN) {
			perror("foreground: viewer");
			fg->viewer = -1;
			foreground_finish(fg);
		}
		return;
	}
	/* Coalesced attach/detach pairs leave the current state intact. */
	if (!(changes & 1))
		return;
	fg->visible = !fg->visible;
	/* Retry a failed restore before taking a new snapshot. */
	foreground_finish(fg);
	if (fg->visible && !fg->moved)
		change(fg, true);
}

void foreground_finish(struct foreground *fg)
{
	if (fg->moved)
		change(fg, false);
}
