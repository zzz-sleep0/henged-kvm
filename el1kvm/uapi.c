// SPDX-License-Identifier: GPL-2.0
/* ARM64 KVM ioctl semantics shared by the module and the offline tests. */
#ifdef __KERNEL__
#include <linux/kernel.h>
#include <linux/mm.h>
#include <linux/uaccess.h>
#else
#include "tests/uaccess.h"
#endif
#include "uapi.h"

static long sh_extension(unsigned long cap)
{
	switch (cap) {
	case KVM_CAP_ARM_VM_IPA_SIZE:
		return SH_IPA_BITS;
	case KVM_CAP_MANUAL_DIRTY_LOG_PROTECT2:
		return SH_DIRTY_CAPS;
	case KVM_CAP_NR_VCPUS:
	case KVM_CAP_MAX_VCPUS:
	case KVM_CAP_MAX_VCPU_ID:
		return SH_MAX_VCPUS;
	case KVM_CAP_NR_MEMSLOTS:
		return SH_MEMSLOTS;
	case KVM_CAP_ENABLE_CAP_VM:
	case KVM_CAP_ARM_NISV_TO_USER:
	case KVM_CAP_VCPU_EVENTS:
	case KVM_CAP_ARM_INJECT_EXT_DABT:
	case KVM_CAP_BINARY_STATS_FD:
	case KVM_CAP_MP_STATE:
	case KVM_CAP_ARM_PSCI:
	case KVM_CAP_ARM_PSCI_0_2:
	case KVM_CAP_SYSTEM_EVENT_DATA:
	case KVM_CAP_ARM_USER_IRQ: /* v1, virtual and physical timers, no PMU */
	case KVM_CAP_ARM_IRQ_LINE_LAYOUT_2:
	case KVM_CAP_DEVICE_CTRL: /* CREATE_DEVICE exists independently of device types. */
	case KVM_CAP_READONLY_MEM:
	case KVM_CAP_JOIN_MEMORY_REGIONS_WORKS:
	case KVM_CAP_DESTROY_MEMORY_REGION_WORKS:
	case KVM_CAP_USER_MEMORY:
	case KVM_CAP_CHECK_EXTENSION_VM:
	case KVM_CAP_ONE_REG:
#if !defined(__KERNEL__) || defined(CONFIG_EVENTFD)
	case KVM_CAP_IOEVENTFD:
	case KVM_CAP_IOEVENTFD_ANY_LENGTH:
#endif
	case KVM_CAP_INTERNAL_ERROR_DATA:
	case KVM_CAP_IMMEDIATE_EXIT:
		return 1;
	default:
		return 0;
	}
}

long sh_device_query(unsigned int cmd, unsigned long arg, unsigned long page_size)
{
	switch (cmd) {
	case KVM_GET_API_VERSION:
		return arg ? -EINVAL : KVM_API_VERSION;
	case KVM_GET_VCPU_MMAP_SIZE:
		return arg ? -EINVAL : (long)page_size;
	case KVM_CHECK_EXTENSION:
		return sh_extension(arg);
	default:
		return -ENOTTY;
	}
}

int sh_vm_init(struct sh_vm *vm, unsigned long type)
{
	unsigned long bits = type ? type : SH_IPA_BITS;

	if (bits < 32 || bits > SH_IPA_BITS)
		return -EINVAL;
	memset(vm, 0, sizeof(*vm));
	vm->ipa_limit = 1ULL << bits;
	return 0;
}

/* The caller serializes this with publication of the new fd. */
int sh_claim_vcpu(struct sh_vm *vm, unsigned long id, struct sh_cpu *cpu)
{
	if (id >= SH_MAX_VCPUS)
		return -EINVAL;
	if (vm->cpus[id])
		return -EEXIST;
	cpu->id = id;
	cpu->clock = &vm->clock;
	vm->cpus[id] = cpu;
	vm->nr_vcpus++;
	return 0;
}

static int sh_set_region(struct sh_vm *vm, const struct kvm_userspace_memory_region *mem)
{
	const struct kvm_userspace_memory_region *old;
	__u64 base = mem->guest_phys_addr, len = mem->memory_size;
	unsigned int i;
	int ret;

	if (mem->slot >= SH_MEMSLOTS || (mem->flags & ~(KVM_MEM_READONLY | KVM_MEM_LOG_DIRTY_PAGES)) ||
	    ((base | len | mem->userspace_addr) & (PAGE_SIZE - 1)) ||
	    (mem->userspace_addr >> 56) ||
	    !access_ok((void __user *)(unsigned long)mem->userspace_addr, len) ||
	    base > vm->ipa_limit || len > vm->ipa_limit - base)
		return -EINVAL;

	old = &vm->slots[mem->slot];
	if (!len) {
		if (!old->memory_size)
			return -EINVAL;
		sh_configure_dirty(vm, mem); /* deletion is allocation-free */
		memset(&vm->slots[mem->slot], 0, sizeof(*mem));
		return 0;
	}
	if (old->memory_size && (len != old->memory_size ||
				 ((mem->flags ^ old->flags) & KVM_MEM_READONLY) ||
				 mem->userspace_addr != old->userspace_addr))
		return -EINVAL;
	for (i = 0; i < SH_MEMSLOTS; i++) {
		const struct kvm_userspace_memory_region *other = &vm->slots[i];

		if (i == mem->slot || !other->memory_size)
			continue;
		if (base < other->guest_phys_addr + other->memory_size &&
		    other->guest_phys_addr < base + len)
			return -EEXIST;
	}
	ret = sh_configure_dirty(vm, mem);
	if (ret)
		return ret;
	vm->slots[mem->slot] = *mem;
	return 0;
}

int sh_irq_line(struct sh_vm *vm, const struct kvm_irq_level *line)
{
	struct sh_cpu *cpu;
	__u32 irq = line->irq;
	unsigned int type = (irq >> KVM_ARM_IRQ_TYPE_SHIFT) & KVM_ARM_IRQ_TYPE_MASK;
	unsigned int vcpu = (irq >> KVM_ARM_IRQ_VCPU_SHIFT) & KVM_ARM_IRQ_VCPU_MASK;
	unsigned int num = (irq >> KVM_ARM_IRQ_NUM_SHIFT) & KVM_ARM_IRQ_NUM_MASK;

	vcpu |= ((irq >> KVM_ARM_IRQ_VCPU2_SHIFT) & KVM_ARM_IRQ_VCPU2_MASK) << 8;
	if (type == KVM_ARM_IRQ_TYPE_PPI || type == KVM_ARM_IRQ_TYPE_SPI)
		return -ENXIO; /* No in-kernel irqchip. */
	if (type != KVM_ARM_IRQ_TYPE_CPU || vcpu >= SH_MAX_VCPUS ||
	    !vm->cpus[vcpu] || num > KVM_ARM_IRQ_CPU_FIQ)
		return -EINVAL;
	cpu = vm->cpus[vcpu];
	if (!!(cpu->irq_lines & (1U << num)) == !!line->level)
		return 0;
	vm->stats.irq_line_changes++;
	WRITE_ONCE(cpu->irq_lines, cpu->irq_lines ^ (1U << num));
#ifdef SH_EL1
	sh_el1_kick(vm->el1, vcpu);
#endif
	sh_wake_cpu(vm, vcpu);
	return 0;
}

long sh_vm_ioctl(struct sh_vm *vm, unsigned int cmd, unsigned long arg)
{
	struct kvm_vcpu_init init = { .target = KVM_ARM_TARGET_GENERIC_V8 };
	struct kvm_userspace_memory_region mem;
	struct kvm_ioeventfd event;
	struct kvm_create_device dev;
	struct kvm_enable_cap cap;
	struct kvm_dirty_log log;
	struct kvm_clear_dirty_log clear;
	int ret;

	switch (cmd) {
	case KVM_GET_DIRTY_LOG:
		if (copy_from_user(&log, (void __user *)arg, sizeof(log)))
			return -EFAULT;
		return sh_get_dirty(vm, &log);
	case KVM_CLEAR_DIRTY_LOG:
		if (copy_from_user(&clear, (void __user *)arg, sizeof(clear)))
			return -EFAULT;
		return sh_clear_dirty(vm, &clear);
	case KVM_ENABLE_CAP:
		if (copy_from_user(&cap, (void __user *)arg, sizeof(cap)))
			return -EFAULT;
		if (cap.flags)
			return -EINVAL;
		if (cap.cap == KVM_CAP_MANUAL_DIRTY_LOG_PROTECT2) {
			if ((cap.args[0] & ~(__u64)SH_DIRTY_CAPS) || cap.args[0] == KVM_DIRTY_LOG_INITIALLY_SET)
				return -EINVAL;
			vm->dirty_mode = cap.args[0];
			return 0;
		}
		if (cap.cap != KVM_CAP_ARM_NISV_TO_USER)
			return -EINVAL;
		vm->nisv_to_user = true;
		return 0;
	case KVM_CREATE_DEVICE:
		if (copy_from_user(&dev, (void __user *)arg, sizeof(dev)))
			return -EFAULT;
		if (dev.flags & ~KVM_CREATE_DEVICE_TEST)
			return -EINVAL;
		/* No in-kernel devices registered, including the VGIC. Both a
		 * type probe and a creation request must report ENODEV.
		 */
		return -ENODEV;
	case KVM_IOEVENTFD:
		if (copy_from_user(&event, (void __user *)arg, sizeof(event)))
			return -EFAULT;
		ret = sh_ioeventfd(vm, &event);
		if (!ret)
			vm->stats.ioeventfd_updates++;
		return ret;
	case KVM_SET_USER_MEMORY_REGION:
		if (copy_from_user(&mem, (void __user *)arg, sizeof(mem)))
			return -EFAULT;
		ret = sh_set_region(vm, &mem);
		if (!ret)
			vm->stats.memslot_updates++;
		return ret;
	case KVM_ARM_PREFERRED_TARGET:
		return copy_to_user((void __user *)arg, &init, sizeof(init)) ? -EFAULT : 0;
	case KVM_CHECK_EXTENSION:
		return sh_extension(arg);
	default:
		return -ENOTTY;
	}
}

void sh_reset_cpu(struct sh_cpu *cpu)
{
	memset(cpu, 0, offsetof(struct sh_cpu, stats));
	cpu->reset_seq++;
	cpu->core.regs.pstate = PSR_MODE_EL1h | PSR_D_BIT | PSR_A_BIT |
				PSR_I_BIT | PSR_F_BIT;
	cpu->sys.sctlr = 0x00c50078;
}

static int sh_cpu_init(struct sh_cpu *cpu, const struct kvm_vcpu_init *init)
{
	bool reset = cpu->initialized;
	/* Android 6.1 knows feature numbers 0..6. */
	const __u32 supported = (1U << KVM_ARM_VCPU_POWER_OFF) | (1U << KVM_ARM_VCPU_PSCI_0_2);
	const __u32 known = (1U << (KVM_ARM_VCPU_PTRAUTH_GENERIC + 1)) - 1;
	unsigned int i;

	if (init->target != KVM_ARM_TARGET_GENERIC_V8)
		return -EINVAL;
	if (init->features[0] & ~known)
		return -ENOENT;
	for (i = 1; i < ARRAY_SIZE(init->features); i++)
		if (init->features[i])
			return -ENOENT;
	if ((init->features[0] & ~supported) || (reset && cpu->features != init->features[0]))
		return -EINVAL;

	/* A failed INIT must leave the previous state intact. */
	sh_reset_cpu(cpu);
	sh_timer_init(cpu);
	cpu->features = init->features[0];
	cpu->stopped = !!(cpu->features & (1U << KVM_ARM_VCPU_POWER_OFF));
	cpu->initialized = true;
	return 0;
}

struct sh_register {
	__u64 id;
	size_t offset;
	__u64 value;
};

#define SH_FIXED ((size_t)-1)
#define SH_TIMER ((size_t)-2)
#define TIMER(id) { (id), SH_TIMER, 0 }
#define FIXED(id, value) { (id), SH_FIXED, (value) }
#define FIELD(id, member) { (id), offsetof(struct sh_cpu, member), 0 }
#define CORE(size, member) FIELD(KVM_REG_ARM64 | KVM_REG_ARM_CORE | \
				 KVM_REG_SIZE_##size | KVM_REG_ARM_CORE_REG(member), core.member)
#define ID_WORD(crm, op2, value) FIXED(ARM64_SYS_REG(3, 0, 0, crm, op2), value)
#define ID_GROUP(crm, first) \
	ID_WORD(crm, 0, first), ID_WORD(crm, 1, 0), ID_WORD(crm, 2, 0), ID_WORD(crm, 3, 0), \
	ID_WORD(crm, 4, 0), ID_WORD(crm, 5, 0), ID_WORD(crm, 6, 0), ID_WORD(crm, 7, 0)
#define X(n) CORE(U64, regs.regs[n])
#define V(n) CORE(U128, fp_regs.vregs[n])
#define SYS(member, ...) FIELD(ARM64_SYS_REG(__VA_ARGS__), sys.member)

/* Enumeration and transfer use exactly the same full 64-bit IDs. */
static const struct sh_register sh_registers[] = {
	X(0), X(1), X(2), X(3), X(4), X(5), X(6), X(7),
	X(8), X(9), X(10), X(11), X(12), X(13), X(14), X(15),
	X(16), X(17), X(18), X(19), X(20), X(21), X(22), X(23),
	X(24), X(25), X(26), X(27), X(28), X(29), X(30),
	CORE(U64, regs.sp), CORE(U64, regs.pc), CORE(U64, regs.pstate),
	CORE(U64, sp_el1), CORE(U64, elr_el1),
	CORE(U64, spsr[0]), CORE(U64, spsr[1]), CORE(U64, spsr[2]),
	CORE(U64, spsr[3]), CORE(U64, spsr[4]),
	V(0), V(1), V(2), V(3), V(4), V(5), V(6), V(7),
	V(8), V(9), V(10), V(11), V(12), V(13), V(14), V(15),
	V(16), V(17), V(18), V(19), V(20), V(21), V(22), V(23),
	V(24), V(25), V(26), V(27), V(28), V(29), V(30), V(31),
	CORE(U32, fp_regs.fpsr), CORE(U32, fp_regs.fpcr),

	FIXED(KVM_REG_ARM_PSCI_VERSION, 0), /* depends on the immutable INIT features */
	TIMER(KVM_REG_ARM_TIMER_CTL), TIMER(KVM_REG_ARM_TIMER_CNT),
	TIMER(KVM_REG_ARM_TIMER_CVAL), TIMER(KVM_REG_ARM_PTIMER_CTL),
	TIMER(KVM_REG_ARM_PTIMER_CNT), TIMER(KVM_REG_ARM_PTIMER_CVAL),

	/* Synthetic, invariant identification values, independent of host CPU. */
	FIXED(ARM64_SYS_REG(3, 0, 0, 0, 0), 0x410fd083), /* MIDR_EL1 */
	FIXED(SH_MPIDR, 0x80000000), /* Aff0 is the vCPU ID */
	/* The full architected ID space, CRm=1..7, is explicitly bounded.
	 * With AArch32 unavailable its ID words read zero and ignore writes.
	 */
	ID_GROUP(1, 0), ID_GROUP(2, 0), ID_GROUP(3, 0),
	ID_GROUP(4, 0x11), /* PFR0: AArch64 EL0/EL1, no EL2/EL3 */
	ID_GROUP(5, 6),    /* DFR0: DebugVer 6, no PMUv3 */
	ID_GROUP(6, 0),    /* ISAR */
	ID_GROUP(7, 0x0f000002), /* MMFR0: 40-bit PA, 4 KiB only (TGran64 = NI) */
	FIXED(ARM64_SYS_REG(3, 3, 0, 0, 1), 0x84448004), /* CTR_EL0 */
	FIXED(ARM64_SYS_REG(3, 3, 0, 0, 7), SH_DCZID),   /* DCZID_EL0 */
	FIXED(ARM64_SYS_REG(3, 3, 14, 0, 0), SH_CNTFRQ), /* CNTFRQ_EL0 */

	SYS(sctlr, 3, 0, 1, 0, 0), SYS(cpacr, 3, 0, 1, 0, 2),
	SYS(ttbr0, 3, 0, 2, 0, 0), SYS(ttbr1, 3, 0, 2, 0, 1),
	SYS(tcr, 3, 0, 2, 0, 2), SYS(mair, 3, 0, 10, 2, 0),
	SYS(vbar, 3, 0, 12, 0, 0), SYS(tpidr_el0, 3, 3, 13, 0, 2),
	SYS(tpidrro_el0, 3, 3, 13, 0, 3), SYS(tpidr_el1, 3, 0, 13, 0, 4),
	SYS(esr, 3, 0, 5, 2, 0), SYS(far, 3, 0, 6, 0, 0),
	SYS(contextidr, 3, 0, 13, 0, 1), SYS(csselr, 3, 2, 0, 0, 0),
	SYS(par, 3, 0, 7, 4, 0), SYS(afsr0, 3, 0, 5, 1, 0),
	SYS(afsr1, 3, 0, 5, 1, 1), SYS(amair, 3, 0, 10, 3, 0),
	SYS(cntkctl, 3, 0, 14, 1, 0), SYS(mdscr, 2, 0, 0, 2, 2),
	SYS(oslar, 2, 0, 1, 0, 4), SYS(osdlr, 2, 0, 1, 3, 4),
};

#undef ID_GROUP
#undef ID_WORD
#undef SYS
#undef V
#undef X
#undef CORE
#undef FIELD
#undef FIXED
#undef TIMER

/* Guest MRS and KVM_GET_ONE_REG must describe the same synthetic CPU.
 * Keep the architected timer encodings and their EL0 gates in timer.c.
 */
bool sh_fixed_sysreg(const struct sh_cpu *cpu, __u64 id, __u64 *value)
{
	unsigned int i;

	if (id < ARM64_SYS_REG(3, 0, 0, 0, 0) || id > ARM64_SYS_REG(3, 3, 0, 0, 7))
		return false;
	for (i = 0; i < ARRAY_SIZE(sh_registers); i++) {
		const struct sh_register *desc = &sh_registers[i];

		if (desc->offset == SH_FIXED && desc->id == id) {
			*value = desc->value | (id == SH_MPIDR ? cpu->id : 0);
			return true;
		}
	}
	return false;
}

static int sh_list_regs(struct kvm_reg_list __user *list)
{
	__u64 ids[ARRAY_SIZE(sh_registers)];
	__u64 n, required = ARRAY_SIZE(sh_registers);
	unsigned int i;

	if (copy_from_user(&n, list, sizeof(n)) ||
	    copy_to_user(list, &required, sizeof(required)))
		return -EFAULT;
	if (n < required)
		return -E2BIG;
	for (i = 0; i < required; i++)
		ids[i] = sh_registers[i].id;
	return copy_to_user(list->reg, ids, sizeof(ids)) ? -EFAULT : 0;
}

static int sh_one_reg(struct sh_cpu *cpu, const struct kvm_one_reg *reg, bool write)
{
	void __user *addr = (void __user *)(unsigned long)reg->addr;
	const struct sh_register *desc;
	__u64 data[2] = { 0 }, fixed;
	unsigned int i, size;
	void *slot = NULL;

	if ((reg->id & ~(KVM_REG_SIZE_MASK | 0xffffffffULL)) != KVM_REG_ARM64)
		return -EINVAL;
	for (i = 0; i < ARRAY_SIZE(sh_registers); i++)
		if (sh_registers[i].id == reg->id)
			break;
	if (i == ARRAY_SIZE(sh_registers)) {
		/* Distinguish invalid offsets/widths inside the core from unknown IDs. */
		if ((reg->id & KVM_REG_ARM_COPROC_MASK) == KVM_REG_ARM_CORE &&
		    (reg->id & 0xffff) < sizeof(cpu->core) / sizeof(__u32))
			return -EINVAL;
		return -ENOENT;
	}
	desc = &sh_registers[i];
	size = KVM_REG_SIZE(desc->id);
	if (desc->offset == SH_TIMER) {
		int ret;

		if (write && copy_from_user(data, addr, size))
			return -EFAULT;
		ret = sh_timer_reg(cpu, reg->id, write, data, false);
		if (ret || write)
			return ret;
		return copy_to_user(addr, data, size) ? -EFAULT : 0;
	}
	fixed = desc->id == KVM_REG_ARM_PSCI_VERSION ? sh_psci_version(cpu) : desc->value;
	if (desc->id == SH_MPIDR)
		fixed |= cpu->id;
	if (desc->offset != SH_FIXED)
		slot = (__u8 *)cpu + desc->offset;

	if (!write) {
		if (slot)
			memcpy(data, slot, size);
		else
			data[0] = fixed;
		return copy_to_user(addr, data, size) ? -EFAULT : 0;
	}

	/* Never partially update a register on a failed user copy. */
	if (copy_from_user(data, addr, size))
		return -EFAULT;
	if (!slot && desc->id >= ARM64_SYS_REG(3, 0, 0, 1, 0) &&
	    desc->id <= ARM64_SYS_REG(3, 0, 0, 3, 7))
		return 0;
	if (!slot)
		return data[0] == fixed ? 0 : -EINVAL;
	if (slot == &cpu->core.regs.pstate && !sh_valid_pstate(data[0]))
		return -EINVAL;
	memcpy(slot, data, size);
	return 0;
}

long sh_vcpu_ioctl(const struct sh_vm *vm, struct sh_cpu *cpu,
		   struct kvm_run *run, unsigned int cmd, unsigned long arg)
{
	void __user *ptr = (void __user *)arg;
	struct kvm_vcpu_init init;
	struct kvm_one_reg reg;
	struct kvm_device_attr attr;
	struct kvm_mp_state mp;
	struct kvm_vcpu_events events;

	switch (cmd) {
	case KVM_GET_VCPU_EVENTS:
		memset(&events, 0, sizeof(events));
		events.exception.serror_pending = cpu->serror_pending;
		return copy_to_user(ptr, &events, sizeof(events)) ? -EFAULT : 0;
	case KVM_SET_VCPU_EVENTS:
		if (copy_from_user(&events, ptr, sizeof(events)))
			return -EFAULT;
		return sh_set_events(cpu, &events);
	case KVM_GET_MP_STATE:
		mp.mp_state = cpu->stopped ? KVM_MP_STATE_STOPPED : KVM_MP_STATE_RUNNABLE;
		return copy_to_user(ptr, &mp, sizeof(mp)) ? -EFAULT : 0;
	case KVM_SET_MP_STATE:
		if (copy_from_user(&mp, ptr, sizeof(mp)))
			return -EFAULT;
		if (mp.mp_state != KVM_MP_STATE_STOPPED && mp.mp_state != KVM_MP_STATE_RUNNABLE)
			return -EINVAL;
		cpu->stopped = mp.mp_state == KVM_MP_STATE_STOPPED;
		return 0;
	case KVM_ARM_VCPU_INIT:
		if (copy_from_user(&init, ptr, sizeof(init)))
			return -EFAULT;
		return sh_cpu_init(cpu, &init);
	case KVM_GET_REG_LIST:
		if (!cpu->initialized)
			return -ENOEXEC;
		return sh_list_regs(ptr);
	case KVM_GET_ONE_REG:
	case KVM_SET_ONE_REG:
		if (!cpu->initialized)
			return -ENOEXEC;
		if (copy_from_user(&reg, ptr, sizeof(reg)))
			return -EFAULT;
		if (cmd == KVM_SET_ONE_REG && (reg.id == KVM_REG_ARM_TIMER_CNT ||
					       reg.id == KVM_REG_ARM_PTIMER_CNT)) {
			unsigned int i;
			int ret;

			/* The counter base is shared. Finish any in-gate reads of
			 * the old base and re-evaluate sleeping peers' deadlines. */
#ifdef SH_EL1
			sh_el1_drain(vm->el1);
#endif
			ret = sh_one_reg(cpu, &reg, true);
			if (!ret)
				for (i = 0; i < SH_MAX_VCPUS; i++)
					if (vm->cpus[i] && i != cpu->id) {
						vm->cpus[i]->timer_changed = true;
						sh_wake_cpu(vm, i);
					}
			return ret;
		}
		return sh_one_reg(cpu, &reg, cmd == KVM_SET_ONE_REG);
	case KVM_SET_DEVICE_ATTR:
	case KVM_GET_DEVICE_ATTR:
	case KVM_HAS_DEVICE_ATTR:
		if (copy_from_user(&attr, ptr, sizeof(attr)))
			return -EFAULT;
		return -ENXIO;
	case KVM_RUN:
		if (arg)
			return -EINVAL;
		if (!cpu->initialized)
			return -ENOEXEC;
		return sh_run(vm, cpu, run);
	default:
		return -ENOTTY;
	}
}
