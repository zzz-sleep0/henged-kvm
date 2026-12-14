/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef HOSTED_VHW_H
#define HOSTED_VHW_H

#include <linux/types.h>

#include "hosted-abi.h"

/*
 * Loader-owned virtual hardware ledger.  The guest only sees these facilities
 * through hostcalls; the loader decides whether one is still present.
 */

void hosted_vhw_init(void);
void hosted_vhw_reset(void);
int hosted_vhw_revoke(const char *name);
bool hosted_vhw_is_revoked(unsigned int dev);
u32 hosted_vhw_revoked_mask(void);
u64 hosted_vhw_reset_count(void);
const char *hosted_vhw_device_name(unsigned int dev);

#endif /* HOSTED_VHW_H */
