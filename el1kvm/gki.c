// SPDX-License-Identifier: GPL-2.0
/* Android GKI trims these five interfaces from its module exports. Bind
 * just the vCPU migration and MMU interval APIs before publishing /dev/kvm.
 * The DDK declarations are also the types of the call sites. */
#include <linux/init.h>
#include <linux/kallsyms.h>
#include <linux/mm.h>
#include "gki.h"
#include "kr/core.h"
#include "kr/hint.h"

static typeof(&migrate_disable) disable_cpu_migration __ro_after_init;
static typeof(&migrate_enable) enable_cpu_migration __ro_after_init;
static typeof(&mmu_interval_notifier_insert) interval_insert __ro_after_init;
static typeof(&mmu_interval_notifier_remove) interval_remove __ro_after_init;
static typeof(&mmu_interval_read_begin) interval_begin __ro_after_init;

/* Keep the indirect call inside its own function. No annotations on
 * KVM file operations, notifier callbacks, or the EL1 entry/exit path. */
noinline __nocfi void sh_migrate_disable(void)
{
	disable_cpu_migration();
}

noinline __nocfi void sh_migrate_enable(void)
{
	enable_cpu_migration();
}

noinline __nocfi int sh_mmu_interval_notifier_insert(struct mmu_interval_notifier *mn,
		struct mm_struct *mm, unsigned long start, unsigned long length,
		const struct mmu_interval_notifier_ops *ops)
{
	return interval_insert(mn, mm, start, length, ops);
}

noinline __nocfi void sh_mmu_interval_notifier_remove(struct mmu_interval_notifier *mn)
{
	interval_remove(mn);
}

noinline __nocfi unsigned long sh_mmu_interval_read_begin(struct mmu_interval_notifier *mn)
{
	return interval_begin(mn);
}

/* Reject nearest-symbol matches, suffix variants, non-entry addresses and
 * symbols supplied by other modules. No user-supplied names or addresses. */
static unsigned long __init sh_lookup(const char *name)
{
	unsigned long addr = kallsyms_name_to_addr(name);
	char buf[KSYM_SYMBOL_LEN];
	size_t len = strlen(name);

	if (addr && IS_ALIGNED(addr, 4) && sprint_symbol(buf, addr) > 0 &&
	    !strncmp(buf, name, len) && !strncmp(buf + len, "+0x0/", 5) && !strchr(buf, '['))
		return addr;
	pr_err("el1kvm: KallRecon cannot verify %s\n", name);
	return 0;
}

int __init sh_gki_init(void)
{
	const struct kallrecon_hint hint = { .timeout_ms = 2000 };

	kallrecon_supply(&hint);
	find_kallsyms_base();
	if (!klnum_val) {
		pr_err("el1kvm: KallRecon discovery failed (%d)\n", kallrecon_fail_reason());
		return -ENOENT;
	}
	disable_cpu_migration = (typeof(disable_cpu_migration))sh_lookup("migrate_disable");
	enable_cpu_migration = (typeof(enable_cpu_migration))sh_lookup("migrate_enable");
	interval_insert = (typeof(interval_insert))sh_lookup("mmu_interval_notifier_insert");
	interval_remove = (typeof(interval_remove))sh_lookup("mmu_interval_notifier_remove");
	interval_begin = (typeof(interval_begin))sh_lookup("mmu_interval_read_begin");
	if (!disable_cpu_migration || !enable_cpu_migration || !interval_insert ||
	    !interval_remove || !interval_begin)
		return -ENOENT;
	pr_info("el1kvm: KallRecon verified 5 GKI interfaces\n");
	return 0;
}
