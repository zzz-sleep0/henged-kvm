// SPDX-License-Identifier: GPL-2.0-only
/* Expose the KVM UAPI on the standard misc device. */
#include <linux/fs.h>
#include <linux/miscdevice.h>
#include <linux/module.h>
#include "kvm-internal.h"

/* Claim the standard misc minor. An existing KVM implementation wins:
 * never replace it, unlink its node or change its permissions. */
static struct miscdevice kvm_device = {
	.minor = KVM_MINOR,
	.name = "kvm",
	.fops = &henge_kvm_fops,
	.mode = 0600,
};

static int __init henge_init(void)
{
	return misc_register(&kvm_device);
}

static void __exit henge_exit(void)
{
	misc_deregister(&kvm_device);
}

module_init(henge_init);
module_exit(henge_exit);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("henged-kvm AArch64 translator and virtual EL1 backend");
