// SPDX-License-Identifier: GPL-2.0-only
/* Guest-only test. The builder appends a 2 MiB sentinel after 64 MiB of ext4. */
#include <fcntl.h>
#include <linux/fs.h>
#include <stdint.h>
#include <stdio.h>
#include <sys/ioctl.h>
#include <unistd.h>

#define MIB (1024 * 1024)
#define PAGE 4096
#define BLOCKS 32

static int check(int fd, int after)
{
	unsigned char block[PAGE];

	for (int i = 0; i < BLOCKS + 2; i++) {
		off_t off = 64 * MIB + i * PAGE;
		int pattern = after && i > 0 && i <= BLOCKS ? 0 : 0xa5;
		if (pread(fd, block, sizeof(block), off) != sizeof(block))
			return -1;
		for (unsigned j = 0; j < sizeof(block); j++)
			if (block[j] != pattern)
				return -1;
	}
	return 0;
}

int main(void)
{
	uint64_t bytes = 0, area[] = {64 * MIB + PAGE, BLOCKS * PAGE};

	if (getppid() != 1 || access("/hosted-disposable-range-test", F_OK))
		return 1;
	int fd = open("/dev/vda", O_RDWR | O_SYNC | O_NOFOLLOW);
	if (fd < 0 || ioctl(fd, BLKGETSIZE64, &bytes) || bytes != 66 * MIB || check(fd, 0))
		return 2;
	if (ioctl(fd, BLKZEROOUT, area) || fsync(fd) || check(fd, 1) || close(fd))
		return 3;
	puts("SMOKE PASS BLKZEROOUT 128 KiB and two guard pages");
	return 0;
}
