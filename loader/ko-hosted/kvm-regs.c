// SPDX-License-Identifier: GPL-2.0-only
/* ARM64 ONE_REG. All offsets below are compile-time choices, never byte
 * offsets accepted from userspace. One table defines both lookup and LIST. */
#include "kvm-internal.h"
#include "henge/state.h"

#define CORE(member, size) (KVM_REG_ARM64 | KVM_REG_ARM_CORE | KVM_REG_SIZE_U##size | \
			   KVM_REG_ARM_CORE_REG(member))
#define SYS(a, b, c, e) ARM64_SYS_REG(3, a, b, c, e)
#define SLOT(id, member) { id, offsetof(struct henge_vm, member) }
#define STATE(a, b, c, e, member) SLOT(SYS(a, b, c, e), member)
#define SPECIAL(id) { id, 0 }
#define ID_BANK(crm) SPECIAL(SYS(0, 0, crm, 0)), SPECIAL(SYS(0, 0, crm, 1)), \
	SPECIAL(SYS(0, 0, crm, 2)), SPECIAL(SYS(0, 0, crm, 3)), \
	SPECIAL(SYS(0, 0, crm, 4)), SPECIAL(SYS(0, 0, crm, 5)), \
	SPECIAL(SYS(0, 0, crm, 6)), SPECIAL(SYS(0, 0, crm, 7))

static const struct {
	u64 id;
	size_t off;
} fixed[] = {
	SPECIAL(CORE(regs.sp, 64)), SLOT(CORE(regs.pc, 64), result.pc),
	SPECIAL(CORE(regs.pstate, 64)), SPECIAL(CORE(sp_el1, 64)),
	SLOT(CORE(elr_el1, 64), cpu.elr), SLOT(CORE(spsr[0], 64), cpu.spsr),
	SLOT(CORE(spsr[1], 64), spsr32[0]), SLOT(CORE(spsr[2], 64), spsr32[1]),
	SLOT(CORE(spsr[3], 64), spsr32[2]), SLOT(CORE(spsr[4], 64), spsr32[3]),
	SPECIAL(CORE(fp_regs.fpsr, 32)), SPECIAL(CORE(fp_regs.fpcr, 32)),
	STATE(0, 1, 0, 0, result.sctlr), STATE(0, 1, 0, 2, cpu.cpacr),
	STATE(0, 2, 0, 0, result.ttbr0), STATE(0, 2, 0, 1, result.ttbr1),
	STATE(0, 2, 0, 2, result.tcr), STATE(0, 10, 2, 0, cpu.mair),
	STATE(0, 12, 0, 0, cpu.vbar), STATE(0, 13, 0, 4, cpu.tpidr_el1),
	STATE(3, 13, 0, 2, cpu.tpidr_el0), STATE(3, 13, 0, 3, cpu.tpidrro_el0),
	STATE(0, 13, 0, 1, cpu.contextidr), STATE(0, 5, 2, 0, result.esr),
	STATE(0, 6, 0, 0, result.far), STATE(0, 7, 4, 0, cpu.par),
	STATE(0, 5, 1, 0, cpu.afsr0), STATE(0, 5, 1, 1, cpu.afsr1),
	STATE(2, 0, 0, 0, cpu.csselr), STATE(0, 14, 1, 0, cpu.ledger.cntkctl),
	/* The UAPI intentionally interchanges the CNTVCT and CNTV_CVAL IDs. */
	SPECIAL(KVM_REG_ARM_TIMER_CNT), SPECIAL(KVM_REG_ARM_TIMER_CTL),
	SLOT(KVM_REG_ARM_TIMER_CVAL, cpu.ledger.timer[1].compare),
	SPECIAL(KVM_REG_ARM_PTIMER_CTL),
	SLOT(KVM_REG_ARM_PTIMER_CVAL, cpu.ledger.timer[0].compare),
	SPECIAL(KVM_REG_ARM_PSCI_VERSION),
	SPECIAL(SYS(0, 0, 0, 0)), SPECIAL(SYS(0, 0, 0, 5)), SPECIAL(SYS(0, 0, 0, 6)),
	SPECIAL(SYS(3, 0, 0, 1)), SPECIAL(SYS(3, 0, 0, 7)), SPECIAL(SYS(3, 14, 0, 0)),
	SPECIAL(SYS(1, 0, 0, 1)),
	ID_BANK(1), ID_BANK(2), ID_BANK(3),
	SPECIAL(SYS(0, 0, 4, 0)), SPECIAL(SYS(0, 0, 4, 1)), SPECIAL(SYS(0, 0, 4, 2)),
	SPECIAL(SYS(0, 0, 4, 4)), SPECIAL(SYS(0, 0, 4, 5)), SPECIAL(SYS(0, 0, 4, 7)),
	SPECIAL(SYS(0, 0, 5, 0)), SPECIAL(SYS(0, 0, 5, 1)),
	SPECIAL(SYS(0, 0, 6, 0)), SPECIAL(SYS(0, 0, 6, 1)), SPECIAL(SYS(0, 0, 6, 2)),
	SPECIAL(SYS(0, 0, 6, 3)), SPECIAL(SYS(0, 0, 7, 0)), SPECIAL(SYS(0, 0, 7, 1)),
	SPECIAL(SYS(0, 0, 7, 2)), SPECIAL(SYS(0, 0, 7, 3)), SPECIAL(SYS(0, 0, 7, 4)),
};

#define NR_REGS (31 + 32 + ARRAY_SIZE(fixed))

static u64 reg_id(unsigned int index)
{
	if (index < 31)
		return CORE(regs.regs[0], 64) + index * 2;
	if (index < 63)
		return CORE(fp_regs.vregs[0], 128) + (index - 31) * 4;
	return fixed[index - 63].id;
}

static int reg_list(struct kvm_reg_list __user *list)
{
	u64 n;
	unsigned int i;

	if (get_user(n, &list->n) || put_user(NR_REGS, &list->n))
		return -EFAULT;
	if (n < NR_REGS)
		return -E2BIG;
	for (i = 0; i < NR_REGS; i++)
		if (put_user(reg_id(i), &list->reg[i]))
			return -EFAULT;
	return 0;
}

static int special_reg(struct henge_vm *vm, u64 id, u64 *value, bool write)
{
	struct dbt *d = &vm->cpu;
	struct hkvm_dbt_result *r = &vm->result;
	u64 v = *value, constant, *sp;

	switch (id) {
	case CORE(fp_regs.fpsr, 32):
		if (write)
			d->fpsr = v & HV_FPSR_MASK;
		else
			*value = d->fpsr;
		return 0;
	case CORE(fp_regs.fpcr, 32):
		if (write)
			d->fpcr = v & HV_FPCR_MASK;
		else
			*value = d->fpcr;
		return 0;
	case CORE(regs.sp, 64):
	case CORE(sp_el1, 64):
		if (id == CORE(regs.sp, 64))
			sp = hv_spx(d) ? &d->sp_el0 : &r->sp;
		else
			sp = hv_spx(d) ? &r->sp : &d->sp_el1;
		if (write)
			*sp = v;
		else
			*value = *sp;
		return 0;
	case CORE(regs.pstate, 64):
		if (write)
			return hv_pstate_set(d, v) ? 0 : -EINVAL;
		*value = hv_pstate(d);
		return 0;
	case KVM_REG_ARM_TIMER_CNT:
		if (write)
			dbt_set_clock(d, v);
		else
			*value = dbt_clock(d);
		return 0;
	case KVM_REG_ARM_TIMER_CTL:
	case KVM_REG_ARM_PTIMER_CTL:
		dbt_timer_register(d, id == KVM_REG_ARM_TIMER_CTL ? 0xd51be320 : 0xd51be220,
				   !write, value);
		return 0;
	case KVM_REG_ARM_PSCI_VERSION:
		constant = 2;
		break;
	default:
		if (!dbt_cpu_id(d, 0xd5000000U | ((id & 0xffff) << 5), &constant))
			return -ENOENT;
	}
	if (write && v != constant)
		return -EINVAL;
	*value = constant;
	return 0;
}

int henge_reg_ioctl(struct henge_vm *vm, unsigned int cmd, void __user *arg, bool timer_only)
{
	struct kvm_one_reg reg;
	bool write = cmd == KVM_SET_ONE_REG;
	u64 data[2] = {};
	unsigned int i, size;
	void *field = NULL;
	int rc;

	if (!vm->initialized)
		return -ENOEXEC;
	if (cmd == KVM_GET_REG_LIST)
		return reg_list(arg);
	if (copy_from_user(&reg, arg, sizeof(reg)))
		return -EFAULT;
	/* A concurrent runner owns the rest of the vCPU. Check the same
	 * copied ID that selects the field, never fetch it twice. */
	if (timer_only && reg.id != KVM_REG_ARM_TIMER_CVAL && reg.id != KVM_REG_ARM_PTIMER_CVAL &&
	    reg.id != KVM_REG_ARM_TIMER_CTL && reg.id != KVM_REG_ARM_PTIMER_CTL &&
	    reg.id != KVM_REG_ARM_TIMER_CNT)
		return -EBUSY;
	for (i = 0; i < NR_REGS; i++)
		if (reg.id == reg_id(i))
			break;
	if (i == NR_REGS)
		return -ENOENT;
	size = KVM_REG_SIZE(reg.id);
	if (size > sizeof(data))
		return -EINVAL;
	if (write && copy_from_user(data, u64_to_user_ptr(reg.addr), size))
		return -EFAULT;
	if (write && reg.id == SYS(0, 1, 0, 0) && (data[0] & BIT(25)))
		return -EINVAL;
	if (write && reg.id == SYS(0, 14, 1, 0))
		data[0] &= 0x3ff;
	if (write && reg.id == SYS(0, 12, 0, 0))
		data[0] &= ~2047ULL;
	if (i < 31)
		field = &vm->result.x[i];
	else if (i < 63)
		field = vm->cpu.vec[i - 31];
	else if (fixed[i - 63].off)
		field = (u8 *)vm + fixed[i - 63].off;
	if (!field) {
		rc = special_reg(vm, reg.id, data, write);
		if (rc)
			return rc;
	} else if (write) {
		if (reg.id == SYS(0, 1, 0, 0) || reg.id == SYS(0, 2, 0, 0) ||
		    reg.id == SYS(0, 2, 0, 1) || reg.id == SYS(0, 2, 0, 2) ||
		    reg.id == SYS(0, 10, 2, 0))
			dbt_tlb_flush(&vm->cpu);
		memcpy(field, data, size);
	} else {
		memcpy(data, field, size);
	}
	if (!write && copy_to_user(u64_to_user_ptr(reg.addr), data, size))
		return -EFAULT;
	return 0;
}
