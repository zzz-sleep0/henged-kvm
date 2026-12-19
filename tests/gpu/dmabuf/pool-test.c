// SPDX-License-Identifier: GPL-2.0-only
/* Run only on a stopped, prepared VM with a registered display pool.
 * Reopen the VM as another process after the first VMM has exited. */
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <unistd.h>
#include "../../../abi/hosted-uapi.h"
#include "../../../abi/hosted-pool.h"

int main(int argc, char **argv)
{
	int dev = open("/dev/hkvm", O_RDWR | O_CLOEXEC);
	struct hkvm_status st = {0};
	assert(dev >= 0 && !ioctl(dev, HKVM_STATUS, &st));
	char *seq = strstr(st.text, " seq=");
	assert(seq);
	struct hkvm_pool p = { .seq = strtoull(seq + 5, NULL, 10) };
	if (argc == 2 && !strcmp(argv[1], "empty")) {
		assert(!ioctl(dev, HKVM_POOL_QUERY, &p) && !p.count);
		assert(ioctl(dev, HKVM_POOL_EXPORT, &p) == -1 && errno == ENOENT);
		puts("PASS empty VM pool after release and prepare");
		return 0;
	}
	assert(!ioctl(dev, HKVM_POOL_QUERY, &p) && p.count == HKVM_POOL_COUNT);
	p.seq++;
	assert(ioctl(dev, HKVM_POOL_QUERY, &p) == -1 && errno == ESTALE);
	p.seq--;
	assert(ioctl(dev, HKVM_POOL_REGISTER, &p) == -1 && errno == EEXIST);
	struct stat ref[HKVM_POOL_COUNT][2];
	for (unsigned n = 0; n < 16; n++) {
		assert(!ioctl(dev, HKVM_POOL_EXPORT, &p));
		for (unsigned i = 0; i < p.count; i++) {
			for (unsigned j = 0; j < 2; j++) {
				int fd = p.slot[i].fd[j];
				struct stat s;
				assert(fd >= 0 && (fcntl(fd, F_GETFD) & FD_CLOEXEC));
				assert(!fstat(fd, &s));
				if (!n)
					ref[i][j] = s;
				assert(s.st_ino == ref[i][j].st_ino && s.st_dev == ref[i][j].st_dev);
				assert(!close(fd));
			}
		}
	}
	close(dev);
	puts("PASS pool identity across 16 exports, CLOEXEC, stale and duplicate rejection");
}
