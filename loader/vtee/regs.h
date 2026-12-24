/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef VTEE_REGS_H
#define VTEE_REGS_H
#include <uapi/linux/kvm.h>

struct vt_registers {
    struct kvm_regs core;
    u64 mpidr;
    u64 counter_offset;
};

void vt_regs_reset(struct vt_registers *regs, unsigned int id);
int vt_regs_list(struct kvm_reg_list __user *list);
int vt_regs_access(struct vt_registers *regs, void __user *ptr, bool write, u64 ticks);
#endif
