/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef HOSTED_VHW_H
#define HOSTED_VHW_H

#include <linux/types.h>

/*
 * Loader-owned virtual hardware ledger.  The guest only sees these facilities
 * through hostcalls; the loader decides whether one is still present.
 */
enum hosted_vhw_device {
	HOSTED_VHW_MEMORY = 0,
	HOSTED_VHW_TIME,
	HOSTED_VHW_TIMER,
	HOSTED_VHW_CONSOLE,
	HOSTED_VHW_IRQ,
	HOSTED_VHW_COUNT,
};

void hosted_vhw_init(void);
void hosted_vhw_reset(void);
int hosted_vhw_revoke(const char *name);
u32 hosted_vhw_revoked_mask(void);
u64 hosted_vhw_reset_count(void);
const char *hosted_vhw_device_name(unsigned int dev);

#endif /* HOSTED_VHW_H */
