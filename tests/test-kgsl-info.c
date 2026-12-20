// SPDX-License-Identifier: GPL-2.0-only
#include <assert.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdint.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include <errno.h>
#include <string.h>
#include <time.h>
#include "../abi/kgsl-info.h"

int main(int argc, char **argv)
{
	struct hk_devinfo d = {0};
	struct hk_getproperty p = {HK_DEVICE_INFO, 0, (uintptr_t)&d, sizeof(d)};
	int fd = open("/dev/kgsl-3d0", O_RDWR | O_CLOEXEC);
	if (fd < 0 || ioctl(fd, HK_GETPROPERTY, &p)) {
		perror("KGSL device info");
		return 1;
	}
	printf("KGSL id=%u chip=%08x mmu=%u gpu=%u gmem=%llu\n",
	       d.device_id, d.chip_id, d.mmu_enabled, d.gpu_id,
	       (unsigned long long)d.gmem_sizebytes);
	if (argc == 2 && !strcmp(argv[1], "--bench")) {
		/* Measure the whole ioctl round trip, excluding open, first touch
		 * and close. The same binary can run in the Guest and on Android.
		 */
		const unsigned chip = d.chip_id;
		for (unsigned sample = 0; sample < 6; sample++) {
			struct timespec a, b;
			unsigned calls = sample ? 4096 : 256;
			assert(!clock_gettime(CLOCK_MONOTONIC, &a));
			for (unsigned i = 0; i < calls; i++) {
				d.chip_id = 0;
				if (ioctl(fd, HK_GETPROPERTY, &p) || d.chip_id != chip)
					return 1;
			}
			assert(!clock_gettime(CLOCK_MONOTONIC, &b));
			long long ns = (b.tv_sec - a.tv_sec) * 1000000000LL + b.tv_nsec - a.tv_nsec;
			if (sample)
				printf("KGSL-PROPERTY calls=%u ns_per_call=%lld\n", calls, ns / calls);
		}
	}
	if (argc == 2 && !strcmp(argv[1], "--guest")) {
		assert(!d.gmem_gpubaseaddr && !d.pad && !d.pad2);
		p.type = 0;
		assert(ioctl(fd, HK_GETPROPERTY, &p) == -1 && errno == EOPNOTSUPP);
		p.type = HK_DEVICE_INFO;
		p.sizebytes--;
		assert(ioctl(fd, HK_GETPROPERTY, &p) == -1 && errno == EINVAL);
		p.sizebytes++;
		p.value = 0;
		assert(ioctl(fd, HK_GETPROPERTY, &p) == -1 && errno == EFAULT);
		assert(ioctl(fd, _IO(9, 99), 0) == -1 && errno == ENOTTY);
		puts("KGSL-FILTER-OK");
	}
	return close(fd);
}
