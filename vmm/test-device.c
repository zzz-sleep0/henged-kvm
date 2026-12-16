// SPDX-License-Identifier: GPL-2.0-only
/* Explicit on-device test only. Requires a prepared VM with no uploaded disk.
 * Runs, resets, then disconnects the VMM while a disk request is pending.
 */
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "../abi/hosted-io.h"
#include "../abi/hosted-uapi.h"

struct packet {
	struct hosted_io_header h;
	unsigned char bytes[HIO_BLOCK_SIZE];
};

static void next_read(int fd, struct packet *p)
{
	struct pollfd pollfd = {fd, POLLIN, 0};

	do {
		assert(poll(&pollfd, 1, 15000) == 1 && pollfd.revents & POLLIN);
		assert(read(fd, p, sizeof(*p)) >= (ssize_t)sizeof(p->h));
	} while (p->h.type == HIO_TX);
	assert(p->h.type == HIO_READ && p->h.len == 0);
}

int main(int argc, char **argv)
{
	int fd, disk, control;
	struct stat st;
	struct packet p = { .h = {HIO_VERSION, HIO_RUN, 0, 0, 0} };
	char s[4096];
	unsigned long long first, second;
	FILE *status;

	assert(argc == 2);
	alarm(45);
	disk = open(argv[1], O_RDONLY);
	assert(disk >= 0 && !fstat(disk, &st) && st.st_size > 0);
	assert(!(st.st_size % HIO_BLOCK_SIZE));
	p.h.block = st.st_size / HIO_BLOCK_SIZE;
	fd = open(HIO_DEVICE, O_RDWR | O_NONBLOCK);
	assert(fd >= 0);
	assert(open(HIO_DEVICE, O_RDWR) == -1 && errno == EBUSY);
	status = fopen(HOSTED_SYSFS_PATH "/status", "r");
	assert(status && fgets(s, sizeof(s), status));
	fclose(status);
	assert(strstr(s, "state=done op=linux-boot-dry rc=0 "));
	assert(sscanf(strstr(s, " seq="), " seq=%llu", &first) == 1);
	p.h.id = first - 1;
	assert(write(fd, &p.h, sizeof(p.h)) == -1 && errno == ESTALE);
	p.h.id = first;
	assert(write(fd, &p.h, sizeof(p.h)) == sizeof(p.h));
	next_read(fd, &p);
	first = p.h.id;
	assert(pread(disk, p.bytes, sizeof(p.bytes), p.h.block * HIO_BLOCK_SIZE) == HIO_BLOCK_SIZE);
	p.h.type = HIO_DATA;
	p.h.len = HIO_BLOCK_SIZE;
	p.h.id++;
	assert(write(fd, &p, sizeof(p)) == -1 && errno == ESTALE);
	p.h.id--;
	assert(write(fd, &p, sizeof(p)) == sizeof(p));
	assert(write(fd, &p, sizeof(p)) == -1 && errno == ESTALE);
	next_read(fd, &p);
	second = p.h.id;
	assert(second > first);
	control = open(HOSTED_SYSFS_PATH "/control", O_WRONLY);
	assert(control >= 0 && write(control, "release", 7) == -1 && errno == EBUSY);
	assert(write(control, "reset", 5) == 5);
	close(control);
	next_read(fd, &p);
	assert(p.h.id > second);
	p.h.id = second;
	p.h.type = HIO_ERROR;
	assert(write(fd, &p.h, sizeof(p.h)) == -1 && errno == ESTALE);
	close(fd);
	for (int i = 0; i < 200; i++) {
		status = fopen(HOSTED_SYSFS_PATH "/status", "r");
		assert(status && fgets(s, sizeof(s), status));
		fclose(status);
		if (strstr(s, "state=done "))
			break;
		usleep(10000);
	}
	assert(strstr(s, "state=done ") && strstr(s, "exit_reason=stopped "));
	puts("PASS exclusive open, stale run, duplicate completion, busy release, reset, stale reply and disconnect");
	return 0;
}
