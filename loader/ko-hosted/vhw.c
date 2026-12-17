// SPDX-License-Identifier: GPL-2.0-only
/*
 * Virtual hardware presence ledger.
 *
 * A revoked facility is terminal for the current guest: the control path
 * marks it and requests a forced exit at the next hostcall or host IRQ
 * handoff.  A new populated guest starts with every facility present.
 */
#include <linux/errno.h>
#include <linux/spinlock.h>
#include <linux/string.h>
#include <linux/types.h>

#include "vhw.h"

static const char * const vhw_names[HOSTED_VHW_COUNT] = {
	[HOSTED_VHW_MEMORY] = "memory",
	[HOSTED_VHW_TIME] = "time",
	[HOSTED_VHW_TIMER] = "timer",
	[HOSTED_VHW_CONSOLE] = "console",
	[HOSTED_VHW_IRQ] = "irq",
	[HOSTED_VHW_BLOCK] = "block",
	[HOSTED_VHW_NET] = "net",
};

static DEFINE_SPINLOCK(vhw_lock);

void hosted_vhw_init(struct hosted_vhw *vhw)
{
	unsigned long flags;

	spin_lock_irqsave(&vhw_lock, flags);
	vhw->revoked_mask = 0;
	vhw->reset_count = 0;
	memset(vhw->revocations, 0, sizeof(vhw->revocations));
	spin_unlock_irqrestore(&vhw_lock, flags);
}

void hosted_vhw_reset(struct hosted_vhw *vhw)
{
	unsigned long flags;

	spin_lock_irqsave(&vhw_lock, flags);
	vhw->revoked_mask = 0;
	vhw->reset_count++;
	spin_unlock_irqrestore(&vhw_lock, flags);
}

int hosted_vhw_revoke(struct hosted_vhw *vhw, const char *name)
{
	unsigned int i;
	int rc = -ENODEV;
	unsigned long flags;

	spin_lock_irqsave(&vhw_lock, flags);
	for (i = 0; i < HOSTED_VHW_COUNT; i++) {
		if (strcmp(name, vhw_names[i]))
			continue;
		if (vhw->revoked_mask & (1U << i))
			rc = -EALREADY;
		else {
			vhw->revoked_mask |= 1U << i;
			vhw->revocations[i]++;
			rc = 0;
		}
		break;
	}
	spin_unlock_irqrestore(&vhw_lock, flags);
	return rc;
}

bool hosted_vhw_is_revoked(struct hosted_vhw *vhw, unsigned int dev)
{
	unsigned long flags;
	bool revoked;

	spin_lock_irqsave(&vhw_lock, flags);
	revoked = dev < HOSTED_VHW_COUNT && (vhw->revoked_mask & (1U << dev));
	spin_unlock_irqrestore(&vhw_lock, flags);
	return revoked;
}

u32 hosted_vhw_revoked_mask(struct hosted_vhw *vhw)
{
	unsigned long flags;
	u32 mask;

	spin_lock_irqsave(&vhw_lock, flags);
	mask = vhw->revoked_mask;
	spin_unlock_irqrestore(&vhw_lock, flags);
	return mask;
}

u64 hosted_vhw_reset_count(struct hosted_vhw *vhw)
{
	unsigned long flags;
	u64 count;

	spin_lock_irqsave(&vhw_lock, flags);
	count = vhw->reset_count;
	spin_unlock_irqrestore(&vhw_lock, flags);
	return count;
}

const char *hosted_vhw_device_name(unsigned int dev)
{
	return dev < HOSTED_VHW_COUNT ? vhw_names[dev] : "?";
}
