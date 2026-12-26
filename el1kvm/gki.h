/* SPDX-License-Identifier: GPL-2.0 */
#ifndef SH_KVM_GKI_H
#define SH_KVM_GKI_H

#include <linux/mmu_notifier.h>
#include <linux/preempt.h>

#ifdef SH_GKI
int sh_gki_init(void);
extern typeof(migrate_disable) sh_migrate_disable;
extern typeof(migrate_enable) sh_migrate_enable;
extern typeof(mmu_interval_notifier_insert) sh_mmu_interval_notifier_insert;
extern typeof(mmu_interval_notifier_remove) sh_mmu_interval_notifier_remove;
extern typeof(mmu_interval_read_begin) sh_mmu_interval_read_begin;
#else
#define sh_migrate_disable               migrate_disable
#define sh_migrate_enable                migrate_enable
#define sh_mmu_interval_notifier_insert  mmu_interval_notifier_insert
#define sh_mmu_interval_notifier_remove  mmu_interval_notifier_remove
#define sh_mmu_interval_read_begin       mmu_interval_read_begin
#endif
#endif
