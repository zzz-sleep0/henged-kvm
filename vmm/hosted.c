// SPDX-License-Identifier: GPL-2.0-only
/* Single-VM manager for the Hosted sysfs transport. */
#include <errno.h>
#include <sys/file.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "../abi/hosted-uapi.h"
#include "../abi/hosted-io.h"
#include "machine.h"

struct snapshot {
	char line[4096];
	unsigned long long seq;
};

static void fail(const char *message, const struct snapshot *s)
{
	fprintf(stderr, "%s\n%s", message, s ? s->line : "");
	exit(EXIT_FAILURE);
}

static const char *value(const struct snapshot *s, const char *key)
{
	size_t len = strlen(key);
	const char *p = s->line;

	while (*p) {
		if (!strncmp(p, key, len) && p[len] == '=')
			return p + len + 1;
		p += strcspn(p, " \n");
		p += strspn(p, " \n");
	}
	fail("Missing Hosted status field", s);
	return NULL;
}

static bool field(const struct snapshot *s, const char *key, const char *expected)
{
	const char *p = value(s, key);
	size_t n = strcspn(p, " \n");

	return n == strlen(expected) && !memcmp(p, expected, n);
}

static void read_status(struct snapshot *s)
{
	FILE *fp = fopen("status", "r");
	const char *p;
	char *end;

	if (!fp || !fgets(s->line, sizeof(s->line), fp)) {
		perror("status");
		exit(EXIT_FAILURE);
	}
	fclose(fp);
	if (!strchr(s->line, '\n') || !field(s, "hosted_uapi", HOSTED_UAPI_VERSION))
		fail("Expected a complete Hosted UAPI v1 status", s);
	p = value(s, "seq");
	errno = 0;
	s->seq = strtoull(p, &end, 10);
	if (errno || *p < '0' || *p > '9' || (*end != ' ' && *end != '\n'))
		fail("Invalid control sequence", s);
}

static void issue(const struct snapshot *s, const char *cmd)
{
	char buf[96];
	int n = snprintf(buf, sizeof(buf), HOSTED_CONTROL_PREFIX "%llu %s\n", s->seq, cmd);
	int fd;
	ssize_t written;

	if (n < 0 || (size_t)n >= sizeof(buf))
		fail("Invalid command size", NULL);
	fd = open("control", O_WRONLY | O_CLOEXEC);
	if (fd < 0) {
		perror("control");
		exit(EXIT_FAILURE);
	}
	written = write(fd, buf, n);
	if (written < 0) {
		perror(cmd);
		exit(EXIT_FAILURE);
	}
	if (written != n || close(fd))
		fail("Incomplete control write", NULL);
}

/* Only bounded preparation work is synchronous. A timeout never sends stop. */
static void prepare_step(struct snapshot *s, const char *cmd, const char *op)
{
	unsigned long long next = s->seq + 1;

	issue(s, cmd);
	for (int i = 0; i < 3000; i++) {
		usleep(20000);
		read_status(s);
		if (s->seq != next || !field(s, "op", op))
			fail("Preparation superseded", s);
		if (field(s, "state", "done")) {
			if (!field(s, "rc", "0") || !field(s, "vm", "ready"))
				fail("Preparation failed", s);
			return;
		}
	}
	fail("Preparation timed out", s);
}

int main(int argc, char **argv)
{
	struct snapshot s;
	const char *device = HOSTED_SYSFS_PATH;
	const char *action;
	int disk = -1, io = -1;

	if (argc == 2 && !strcmp(argv[1], "console")) {
		if (console_attach()) {
			perror("console");
			return EXIT_FAILURE;
		}
		return 0;
	}
	if (argc == 4 && !strcmp(argv[1], "--device")) {
		device = argv[2];
		argv += 2;
		argc -= 2;
	}
	if (argc == 3 && !strcmp(argv[1], "machine")) {
		const char *rw = getenv("HOSTED_DISK_RW");
		const char *vio = getenv("HOSTED_VIRTIO");
		int flags = rw && !strcmp(rw, "1") ? O_RDWR : O_RDONLY;

		if (flags == O_RDWR && (!vio || strcmp(vio, "1")))
			fail("Writable disk requires HOSTED_VIRTIO=1", NULL);
		disk = open(argv[2], flags | O_CLOEXEC);
		if (disk < 0) {
			perror(argv[2]);
			return EXIT_FAILURE;
		}
		if (flock(disk, (flags == O_RDWR ? LOCK_EX : LOCK_SH) | LOCK_NB)) {
			perror("Disk image is busy");
			return EXIT_FAILURE;
		}
		io = open(HIO_DEVICE, O_RDWR | O_CLOEXEC | O_NONBLOCK);
		if (io < 0) {
			perror(HIO_DEVICE);
			return EXIT_FAILURE;
		}
	} else if (argc != 2)
		fail("Usage: hosted [--device DIR] status|prepare|start|stop|reset|release|console|machine IMAGE", NULL);
	action = argv[1];
	if (chdir(device)) {
		perror(device);
		return EXIT_FAILURE;
	}
	read_status(&s);
	if (!strcmp(action, "status")) {
		fputs(s.line, stdout);
		return 0;
	}
	if (!strcmp(action, "stop") || !strcmp(action, "reset")) {
		if (!field(&s, "op", "linux-boot") || !field(&s, "state", "running") ||
		    !field(&s, "vcpu", "running"))
			fail("No running Linux vCPU", &s);
		issue(&s, action);
	} else {
		if (!field(&s, "state", "idle") && !field(&s, "state", "done"))
			fail("Backend busy", &s);
		if (!strcmp(action, "release")) {
			issue(&s, action);
		} else if (io >= 0 || !strcmp(action, "prepare") || !strcmp(action, "start")) {
			if (field(&s, "vm", "staged"))
				prepare_step(&s, "populate", "populate");
			if (!field(&s, "vm", "ready"))
				fail("Stage a verified guest first", &s);
			prepare_step(&s, "linux boot dry", "linux-boot-dry");
			if (!strcmp(action, "prepare")) {
				fputs(s.line, stdout);
				return 0;
			}
			if (io >= 0) {
				if (machine_run(io, disk, s.seq)) {
					perror("VMM device loop");
					return EXIT_FAILURE;
				}
				close(io);
				close(disk);
				read_status(&s);
				fprintf(stderr, "%s", s.line);
				return field(&s, "exit_reason", "stopped") ||
				       field(&s, "rc", "0") ? 0 : EXIT_FAILURE;
			}
			issue(&s, "linux boot");
		} else {
			fail("Unknown action", NULL);
		}
	}
	printf("%s accepted seq=%llu\n", action, s.seq + 1);
	return 0;
}
