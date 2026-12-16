/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef HOSTED_VHW_H
#define HOSTED_VHW_H

#include <linux/types.h>
#include "vm.h"

#include "hosted-abi.h"

/*
 * Loader-owned virtual hardware ledger.  The guest only sees these facilities
 * through hostcalls; the loader decides whether one is still present.
 */

void hosted_vhw_init(struct hosted_vhw *vhw);
void hosted_vhw_reset(struct hosted_vhw *vhw);
int hosted_vhw_revoke(struct hosted_vhw *vhw, const char *name);
bool hosted_vhw_is_revoked(struct hosted_vhw *vhw, unsigned int dev);
u32 hosted_vhw_revoked_mask(struct hosted_vhw *vhw);
u64 hosted_vhw_reset_count(struct hosted_vhw *vhw);
const char *hosted_vhw_device_name(unsigned int dev);

#endif /* HOSTED_VHW_H */
