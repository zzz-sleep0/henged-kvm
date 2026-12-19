// SPDX-License-Identifier: GPL-2.0-only
/* Embedded Android executable. Only FD 3 is shared with the static VMM. */
#include <android/hardware_buffer.h>
#include <stdio.h>
#include "../../abi/hosted-pool.h"

int main(void)
{
	for (unsigned i = 0; i < HKVM_POOL_COUNT; i++) {
		AHardwareBuffer_Desc cfg = {
			.width = 1280, .height = 720, .layers = 1, .format = 5,
			.usage = AHARDWAREBUFFER_USAGE_CPU_WRITE_OFTEN |
				AHARDWAREBUFFER_USAGE_CPU_READ_OFTEN |
				AHARDWAREBUFFER_USAGE_GPU_COLOR_OUTPUT |
				AHARDWAREBUFFER_USAGE_GPU_SAMPLED_IMAGE |
				AHARDWAREBUFFER_USAGE_COMPOSER_OVERLAY,
		};
		AHardwareBuffer *b;
		int rc = AHardwareBuffer_allocate(&cfg, &b);
		if (rc) {
			fprintf(stderr, "AHB allocation failed %d\n", rc);
			return 1;
		}
		AHardwareBuffer_describe(b, &cfg);
		rc = cfg.stride != 1280 || cfg.format != 5 ||
		     AHardwareBuffer_sendHandleToUnixSocket(b, 3);
		AHardwareBuffer_release(b);
		if (rc)
			return 1;
	}
	return 0;
}
