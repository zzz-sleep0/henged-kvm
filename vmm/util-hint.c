// SPDX-License-Identifier: GPL-2.0-only
#include <errno.h>
#include <linux/sched.h>
#include <linux/sched/types.h>
#include <stdint.h>
#include <sys/syscall.h>
#include <unistd.h>
#include "util-hint.h"

int util_hint(unsigned *owned, unsigned minimum)
{
	struct sched_attr attr = {0};

	if (!minimum && !*owned)
		return 0;
	if (syscall(SYS_sched_getattr, 0, &attr, sizeof(attr), 0))
		return -errno;
	if (attr.size < SCHED_ATTR_SIZE_VER1)
		return -EOPNOTSUPP;
	/* Leave existing per-thread tuning alone, including changes made by
	 * another scheduler while this viewer was attached. */
	if (attr.sched_util_min != *owned) {
		*owned = 0;
		return -EBUSY;
	}
	if (minimum == *owned)
		return 0;
	if (attr.sched_policy != SCHED_NORMAL || attr.sched_flags ||
	    minimum > attr.sched_util_max || minimum > 1024)
		return -EOPNOTSUPP;
	attr.size = sizeof(attr);
	attr.sched_flags = SCHED_FLAG_KEEP_ALL | SCHED_FLAG_UTIL_CLAMP_MIN;
	attr.sched_util_min = minimum ? minimum : UINT32_MAX;
	if (syscall(SYS_sched_setattr, 0, &attr, 0))
		return -errno;
	*owned = minimum;
	return 0;
}
