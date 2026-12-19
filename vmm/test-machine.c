// SPDX-License-Identifier: GPL-2.0-only
#include <assert.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>
#include "machine.h"
#include "../abi/hosted-abi.h"
#include <linux/virtio_blk.h>
#include "../abi/hosted-io.h"

#include "image.h"
#include <sys/stat.h>

int main(int argc, char **argv)
{
	if (argc == 3) {
		int fd = open(argv[1], O_RDONLY);
		void *buf = NULL;
		size_t len = 0;
		assert(fd >= 0 && disk_initrd(fd, &buf, &len) == 1);
		assert(len == strlen(argv[2]) && !memcmp(buf, argv[2], len));
		close(fd);
		return 0;
	}
	if (argc == 2) {
		struct stat st;
		int fd = open(argv[1], O_RDONLY);
		assert(fd >= 0 && !fstat(fd, &st));
		uint64_t bytes = st.st_size, base;
		assert(!image_offset(fd, &bytes, &base));
		assert(bytes == 131072 && base + bytes == (uint64_t)st.st_size);
		void *buf = NULL;
		size_t len = 0;
		assert(!disk_initrd(fd, &buf, &len) && !buf);
		char magic[8];
		assert(pread(fd, magic, 8, base + 512) == 8 && !memcmp(magic, "EFI PART", 8));
		close(fd);
		return 0;
	}
	int s[2], output[2], input[2], status;
	FILE *disk = tmpfile();
	pid_t pid;
	struct hosted_io_header h;
	struct {
		struct hosted_io_header h;
		unsigned char bytes[HIO_CONSOLE_MAX];
	} reply;
	char buf[3];

	alarm(5);
	assert(disk && !socketpair(AF_UNIX, SOCK_SEQPACKET, 0, s));
	assert(!pipe(output) && !pipe(input));
	assert(!ftruncate(fileno(disk), 4096));
	unsetenv("HOSTED_DNS");
	pid = fork();
	assert(pid >= 0);
	if (!pid) {
		close(s[0]);
		close(input[1]);
		close(output[0]);
		assert(dup2(input[0], 0) == 0 && dup2(output[1], 1) == 1);
		_exit(machine_run(s[1], fileno(disk), 7, false, NULL) != 0);
	}
	close(s[1]);
	close(input[0]);
	close(output[1]);
	assert(read(s[0], &h, sizeof(h)) == sizeof(h));
	assert(h.version == HIO_VERSION && h.type == HIO_VIO_ATTACH && h.slot == HVI_DISK);
	assert(read(s[0], &h, sizeof(h)) == sizeof(h));
	assert(h.version == HIO_VERSION && h.type == HIO_RUN && h.id == 7 && !h.slot);
	struct hvi_exit x = { .generation = 1, .op = HOSTED_VIO_FEATURES };
	struct hvi_reply result;
	reply.h = (struct hosted_io_header){ HIO_VERSION, HIO_VIO_EXIT, sizeof(x), 11, HVI_DISK };
	memcpy(reply.bytes, &x, sizeof(x));
	assert(write(s[0], &reply, sizeof(h) + sizeof(x)) == sizeof(h) + sizeof(x));
	assert(read(s[0], &reply, sizeof(reply)) == sizeof(h) + sizeof(result));
	assert(reply.h.type == HIO_VIO_REPLY && reply.h.id == 11 && reply.h.slot == HVI_DISK);
	memcpy(&result, reply.bytes, sizeof(result));
	assert(result.result & (1ULL << VIRTIO_BLK_F_FLUSH));
	assert(!(result.result & (1ULL << VIRTIO_BLK_F_RO)));
	reply.h = (struct hosted_io_header){ HIO_VERSION, HIO_TX, 3, 0, 0 };
	memcpy(reply.bytes, "K\0O", 3);
	assert(write(s[0], &reply, sizeof(h) + 3) == sizeof(h) + 3);
	assert(read(output[0], buf, 3) == 3 && !memcmp(buf, "K\0O", 3));
	assert(write(input[1], "A\0B", 3) == 3);
	assert(read(s[0], &reply, sizeof(reply)) == sizeof(h) + 3);
	assert(reply.h.type == HIO_RX && reply.h.len == 3 && !memcmp(reply.bytes, "A\0B", 3));
	close(input[1]);
	close(s[0]);
	assert(waitpid(pid, &status, 0) == pid && WIFEXITED(status) && !WEXITSTATUS(status));
	puts("PASS VMM framed run, VirtIO attach and configuration, binary TX/RX and EOF");
	return 0;
}
