// SPDX-License-Identifier: GPL-2.0-only
/* Diagnostic register storage. Only an exact ID in this table can select a
 * field. No register value is read from or installed on the physical CPU. */
#include <linux/kernel.h>
#include <linux/uaccess.h>
#include "regs.h"
#define CORE(field, bits) (KVM_REG_ARM64 | KVM_REG_ARM_CORE | KVM_REG_SIZE_U##bits | \
                           KVM_REG_ARM_CORE_REG(field))
#define MPIDR_ID ARM64_SYS_REG(3, 0, 0, 0, 5)
#define ENTRY(field, bits) { CORE(field, bits), offsetof(struct kvm_regs, field), bits / 8 }
struct field {
    u64 id;
    unsigned int offset, size;
};

static const struct field fields[] = {
    ENTRY(regs.regs[0], 64),
    ENTRY(regs.regs[1], 64),
    ENTRY(regs.regs[2], 64),
    ENTRY(regs.regs[3], 64),
    ENTRY(regs.regs[4], 64),
    ENTRY(regs.regs[5], 64),
    ENTRY(regs.regs[6], 64),
    ENTRY(regs.regs[7], 64),
    ENTRY(regs.regs[8], 64),
    ENTRY(regs.regs[9], 64),
    ENTRY(regs.regs[10], 64),
    ENTRY(regs.regs[11], 64),
    ENTRY(regs.regs[12], 64),
    ENTRY(regs.regs[13], 64),
    ENTRY(regs.regs[14], 64),
    ENTRY(regs.regs[15], 64),
    ENTRY(regs.regs[16], 64),
    ENTRY(regs.regs[17], 64),
    ENTRY(regs.regs[18], 64),
    ENTRY(regs.regs[19], 64),
    ENTRY(regs.regs[20], 64),
    ENTRY(regs.regs[21], 64),
    ENTRY(regs.regs[22], 64),
    ENTRY(regs.regs[23], 64),
    ENTRY(regs.regs[24], 64),
    ENTRY(regs.regs[25], 64),
    ENTRY(regs.regs[26], 64),
    ENTRY(regs.regs[27], 64),
    ENTRY(regs.regs[28], 64),
    ENTRY(regs.regs[29], 64),
    ENTRY(regs.regs[30], 64),
    ENTRY(spsr[0], 64),
    ENTRY(spsr[1], 64),
    ENTRY(spsr[2], 64),
    ENTRY(spsr[3], 64),
    ENTRY(spsr[4], 64),
    ENTRY(fp_regs.vregs[0], 128),
    ENTRY(fp_regs.vregs[1], 128),
    ENTRY(fp_regs.vregs[2], 128),
    ENTRY(fp_regs.vregs[3], 128),
    ENTRY(fp_regs.vregs[4], 128),
    ENTRY(fp_regs.vregs[5], 128),
    ENTRY(fp_regs.vregs[6], 128),
    ENTRY(fp_regs.vregs[7], 128),
    ENTRY(fp_regs.vregs[8], 128),
    ENTRY(fp_regs.vregs[9], 128),
    ENTRY(fp_regs.vregs[10], 128),
    ENTRY(fp_regs.vregs[11], 128),
    ENTRY(fp_regs.vregs[12], 128),
    ENTRY(fp_regs.vregs[13], 128),
    ENTRY(fp_regs.vregs[14], 128),
    ENTRY(fp_regs.vregs[15], 128),
    ENTRY(fp_regs.vregs[16], 128),
    ENTRY(fp_regs.vregs[17], 128),
    ENTRY(fp_regs.vregs[18], 128),
    ENTRY(fp_regs.vregs[19], 128),
    ENTRY(fp_regs.vregs[20], 128),
    ENTRY(fp_regs.vregs[21], 128),
    ENTRY(fp_regs.vregs[22], 128),
    ENTRY(fp_regs.vregs[23], 128),
    ENTRY(fp_regs.vregs[24], 128),
    ENTRY(fp_regs.vregs[25], 128),
    ENTRY(fp_regs.vregs[26], 128),
    ENTRY(fp_regs.vregs[27], 128),
    ENTRY(fp_regs.vregs[28], 128),
    ENTRY(fp_regs.vregs[29], 128),
    ENTRY(fp_regs.vregs[30], 128),
    ENTRY(fp_regs.vregs[31], 128),
    ENTRY(regs.sp, 64), ENTRY(regs.pc, 64), ENTRY(regs.pstate, 64),
    ENTRY(sp_el1, 64), ENTRY(elr_el1, 64),
    ENTRY(fp_regs.fpsr, 32), ENTRY(fp_regs.fpcr, 32),
    { MPIDR_ID, 0, 8 }, { KVM_REG_ARM_TIMER_CNT, 0, 8 }
};

void vt_regs_reset(struct vt_registers *regs, unsigned int id)
{
    memset(regs, 0, sizeof(*regs));
    regs->mpidr = BIT_ULL(31) | id;
    regs->core.regs.pstate = 0x3c5; /* EL1h, virtual DAIF masked */
}

int vt_regs_list(struct kvm_reg_list __user *list)
{
    u64 n;
    unsigned int i;

    if (get_user(n, &list->n) || put_user(ARRAY_SIZE(fields), &list->n))
        return -EFAULT;
    if (n < ARRAY_SIZE(fields))
        return -E2BIG;
    for (i = 0; i < ARRAY_SIZE(fields); i++)
        if (put_user(fields[i].id, &list->reg[i]))
            return -EFAULT;
    return 0;
}

int vt_regs_access(struct vt_registers *regs, void __user *ptr, bool write, u64 ticks)
{
    struct kvm_one_reg req;
    u64 data[2] = {};
    unsigned int i;

    if (copy_from_user(&req, ptr, sizeof(req)))
        return -EFAULT;
    for (i = 0; i < ARRAY_SIZE(fields); ++i) {
        const struct field *f = &fields[i];
        void *storage = (u8 *)&regs->core + f->offset;

        if (f->id != req.id)
            continue;
        if (write) {
            if (copy_from_user(data, u64_to_user_ptr(req.addr), f->size))
                return -EFAULT;
            if (req.id == MPIDR_ID)
                return data[0] == regs->mpidr ? 0 : -EINVAL;
            if (req.id == KVM_REG_ARM_TIMER_CNT)
                regs->counter_offset = data[0] - ticks;
            else {
                if (req.id == CORE(regs.pc, 64) && (data[0] & 3))
                    return -EINVAL;
                memcpy(storage, data, f->size);
            }
            return 0;
        }
        if (req.id == MPIDR_ID)
            data[0] = regs->mpidr;
        else if (req.id == KVM_REG_ARM_TIMER_CNT)
            data[0] = ticks + regs->counter_offset;
        else
            memcpy(data, storage, f->size);
        return copy_to_user(u64_to_user_ptr(req.addr), data, f->size) ? -EFAULT : 0;
    }
    return -ENOENT;
}
