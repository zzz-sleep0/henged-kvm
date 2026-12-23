// SPDX-License-Identifier: GPL-2.0-only
/* ARM64 KVM UAPI over Henge. No dependency on the host KVM implementation.
 * VM, vCPU and VGIC fds retain the same object. Only the run page is mmap'd. */
#include <linux/anon_inodes.h>
#include <linux/file.h>
#include <linux/hrtimer.h>
#include <linux/module.h>
#include <linux/sched/mm.h>
#include <linux/sched/signal.h>
#include <linux/vmalloc.h>
#include "kvm-internal.h"

/* GKI has no RX publisher. Keep emission available for diagnostics. */
static bool emit_a64;
module_param(emit_a64, bool, 0444);
MODULE_PARM_DESC(emit_a64, "Plan and emit A64 spans into non-executable storage");

static bool profile;
module_param(profile, bool, 0444);
MODULE_PARM_DESC(profile, "Report retired execution paths and fallback kinds on VM destruction");

static int extension(unsigned long cap)
{
	switch (cap) {
	case KVM_CAP_IRQ_ROUTING: return HENGE_GSIS;
	case KVM_CAP_NR_MEMSLOTS: return HENGE_SLOTS;
	case KVM_CAP_ARM_VM_IPA_SIZE: return HENGE_IPA_BITS;
	case KVM_CAP_NR_VCPUS:
	case KVM_CAP_MAX_VCPUS:
	case KVM_CAP_MAX_VCPU_ID:
	case KVM_CAP_USER_MEMORY:
	case KVM_CAP_READONLY_MEM:
	case KVM_CAP_DESTROY_MEMORY_REGION_WORKS:
	case KVM_CAP_JOIN_MEMORY_REGIONS_WORKS:
	case KVM_CAP_INTERNAL_ERROR_DATA:
	case KVM_CAP_CHECK_EXTENSION_VM:
	case KVM_CAP_IMMEDIATE_EXIT:
	case KVM_CAP_ONE_REG:
	case KVM_CAP_ARM_PSCI_0_2:
	case KVM_CAP_DEVICE_CTRL:
	case KVM_CAP_BINARY_STATS_FD:
	case KVM_CAP_IRQCHIP:
	case KVM_CAP_IRQFD:
	case KVM_CAP_SIGNAL_MSI:
	case KVM_CAP_MSI_DEVID:
	case KVM_CAP_IOEVENTFD:
	case KVM_CAP_IOEVENTFD_ANY_LENGTH:
		return 1;
	default:
		return 0;
	}
}

static void destroy_vm(struct kref *ref)
{
	struct henge_vm *vm = container_of(ref, struct henge_vm, refs);

	if (vm->cpu.fallback_counts && vm->result.total_steps) {
		const struct hkvm_dbt_result *r = &vm->result;
		unsigned int i;

		pr_info("henge-profile pid=%d total=%llu fused=%llu neon=%llu generated=%llu fallback=%llu exits=%llu local=%llu\n",
			current->tgid, r->total_steps, r->fused_steps, r->neon_steps,
			r->generated_steps, r->fallback_steps, r->exit_steps, r->local_steps);
		for (i = 0; i <= OP_EXIT; i++)
			if (vm->fallback_counts[i])
				pr_info("henge-profile pid=%d kind=%u count=%llu\n",
					current->tgid, i, vm->fallback_counts[i]);
	}
	henge_free_events(vm);
	mmdrop(vm->mm);
	vfree(vm->run);
	vfree(vm);
}

static int release_fd(struct inode *inode, struct file *file)
{
	struct henge_vm *vm = file->private_data;

	kref_put(&vm->refs, destroy_vm);
	return 0;
}

/* Standard KVM_GET_STATS_FD. Values describe the one current vCPU since
 * INIT, including separately counted, completed MMIO and wait instructions.
 * A stats fd holds the same VM reference as a vCPU fd. */
#define HENGE_COUNTERS(F) \
	F(total_steps) F(fused_steps) F(fused_runs) F(neon_steps) F(neon_runs) \
	F(local_steps) F(fallback_steps) F(exit_steps) F(generated_steps) F(generated_runs) \
	F(dispatches) F(decoded_ops) F(translations) F(hits) F(linked_hits) F(invalidations) F(walks) F(tlb_hits) \
	F(tlb_rechecks) F(tlb_flushes) F(irqs) F(aborts) F(pin_acquires) F(pin_evictions) F(pin_upgrades) \
	F(emitted_runs) F(emitted_words) F(emit_errors) F(code_flushes) F(published_runs)
#define COUNTER_INDEX(name) HENGE_STAT_##name,
enum { HENGE_COUNTERS(COUNTER_INDEX) HENGE_NR_STATS };
#undef COUNTER_INDEX

struct henge_stats {
	struct kvm_stats_header header;
	char id[32];
	struct {
		u32 flags;
		s16 exponent;
		u16 size;
		u32 offset, bucket_size;
		char name[32];
	} desc[HENGE_NR_STATS];
	u64 data[HENGE_NR_STATS];
};

static const struct file_operations stats_cpu_fops;

static ssize_t stats_read(struct file *file, char __user *buf, size_t len, loff_t *pos)
{
	struct henge_vm *vm = file->private_data;
	struct henge_stats s;

	BUILD_BUG_ON(offsetof(struct henge_stats, desc[0].name) -
		     offsetof(struct henge_stats, desc[0]) != sizeof(struct kvm_stats_desc));
	if (!henge_owner(vm))
		return -EPERM;
	memset(&s, 0, sizeof(s));
	s.header.name_size = sizeof(s.id);
	s.header.num_desc = HENGE_NR_STATS;
	s.header.id_offset = offsetof(struct henge_stats, id);
	s.header.desc_offset = offsetof(struct henge_stats, desc);
	s.header.data_offset = offsetof(struct henge_stats, data);
	snprintf(s.id, sizeof(s.id), "kvm-%d%s", current->tgid,
		 file->f_op == &stats_cpu_fops ? "/vcpu-0" : "");
#define PUT_COUNTER(key) do { \
	unsigned int i = HENGE_STAT_##key; \
	s.desc[i].flags = KVM_STATS_TYPE_INSTANT; \
	s.desc[i].size = 1; \
	s.desc[i].offset = i * sizeof(u64); \
	memcpy(s.desc[i].name, #key, sizeof(#key)); \
	s.data[i] = vm->result.key; \
} while (0);
	mutex_lock(&vm->lock);
	HENGE_COUNTERS(PUT_COUNTER)
	mutex_unlock(&vm->lock);
#undef PUT_COUNTER
	return simple_read_from_buffer(buf, len, pos, &s, sizeof(s));
}
#undef HENGE_COUNTERS

static const struct file_operations stats_cpu_fops = {
	.owner = THIS_MODULE,
	.read = stats_read,
	.release = release_fd,
	.llseek = default_llseek,
};

static const struct file_operations stats_vm_fops = {
	.owner = THIS_MODULE,
	.read = stats_read,
	.release = release_fd,
	.llseek = default_llseek,
};

static int stats_fd(struct henge_vm *vm, const struct file_operations *ops)
{
	struct file *file;
	int fd = get_unused_fd_flags(O_CLOEXEC);

	if (fd < 0)
		return fd;
	file = anon_inode_getfile("kvm-stats", ops, vm, O_RDONLY);
	if (IS_ERR(file)) {
		put_unused_fd(fd);
		return PTR_ERR(file);
	}
	/* anon_inode does not enable positional reads by default. Expose
	 * them only on this immutable-layout, read-only statistics file. */
	file->f_mode |= FMODE_PREAD | FMODE_LSEEK;
	kref_get(&vm->refs);
	fd_install(fd, file);
	return fd;
}

static int vcpu_mmap(struct file *file, struct vm_area_struct *vma)
{
	struct henge_vm *vm = file->private_data;

	if (!henge_owner(vm))
		return -EPERM;
	if (vma->vm_pgoff || vma->vm_end - vma->vm_start != PAGE_SIZE ||
	    !(vma->vm_flags & VM_SHARED) || (vma->vm_flags & VM_EXEC))
		return -EINVAL;
	vm_flags_clear(vma, VM_MAYEXEC);
	vm_flags_set(vma, VM_DONTCOPY | VM_DONTDUMP);
	return remap_vmalloc_range(vma, vm->run, 0);
}

static int init_vcpu(struct henge_vm *vm, void __user *arg)
{
	struct kvm_vcpu_init init;
	unsigned int i;

	if (copy_from_user(&init, arg, sizeof(init)))
		return -EFAULT;
	if (init.target != KVM_ARM_TARGET_GENERIC_V8 ||
	    (init.features[0] & ~BIT(KVM_ARM_VCPU_PSCI_0_2)))
		return -EINVAL;
	for (i = 1; i < ARRAY_SIZE(init.features); i++)
		if (init.features[i])
			return -EINVAL;
	if (vm->initialized && memcmp(&vm->init, &init, sizeof(init)))
		return -EINVAL;
	vm->init = init;
	dbt_bus_reset(&vm->cpu, &vm->result, &vm->bus);
	vm->cpu.skip_emit = !emit_a64;
	vm->cpu.immediate_exit = &vm->run->immediate_exit;
	if (profile) {
		memset(vm->fallback_counts, 0, sizeof(vm->fallback_counts));
		vm->cpu.fallback_counts = vm->fallback_counts;
	}
	vm->cpu.ledger.gic.num_irqs = vm->num_irqs;
	memset(vm->spsr32, 0, sizeof(vm->spsr32));
	vm->initialized = true;
	return 0;
}

static void report_failure(struct henge_vm *vm)
{
	struct kvm_run *run = vm->run;
	struct hkvm_dbt_result *r = &vm->result;

	run->exit_reason = KVM_EXIT_INTERNAL_ERROR;
	run->internal.suberror = KVM_INTERNAL_ERROR_EMULATION;
	run->internal.ndata = 7;
	run->internal.data[0] = 0; /* no optional emulation_failure fields */
	run->internal.data[1] = r->pc;
	run->internal.data[2] = r->insn;
	run->internal.data[3] = r->reason;
	run->internal.data[4] = r->info;
	run->internal.data[5] = r->fault;
	run->internal.data[6] = r->total_steps;
}

/* Only the vCPU mutex is held here. IRQs wake the wait queue immediately.
 * Poll immediate_exit every 20 ms even with a distant deadline and bound
 * the tick count before conversion to nanoseconds. */
static int idle_vcpu(struct henge_vm *vm)
{
	for (;;) {
		u64 delta;
		ktime_t timeout;
		long rc;

		mutex_lock(&vm->lock);
		atomic_set(&vm->timer_changed, 0);
		delta = dbt_timer_delta(&vm->cpu);
		mutex_unlock(&vm->lock);
		timeout = ns_to_ktime(hv_wait_ns(delta));
		if (!delta)
			return 0;
		rc = wait_event_interruptible_hrtimeout(vm->wait,
			atomic_read(&vm->wake) || atomic_read(&vm->timer_changed) ||
			READ_ONCE(vm->run->immediate_exit), timeout);
		if ((rc == 0 || rc == -ETIME) && atomic_read(&vm->timer_changed) &&
		    !atomic_read(&vm->wake) && !READ_ONCE(vm->run->immediate_exit))
			continue;
		if (rc != -ETIME)
			return rc < 0 ? -EINTR : 0;
		if (delta == U64_MAX)
			return 0;
	}
}

/* vcpu held throughout. The run page is untrusted, including all fields
 * that the kernel itself wrote before returning to the previous caller. */
static int run_vcpu(struct henge_vm *vm)
{
	struct kvm_run *run = vm->run;
	struct dbt_bus *bus = &vm->bus;
	int rc;

	for (;;) {
		bool wait = false;

		mutex_lock(&vm->lock);
		if (!vm->initialized || (vm->has_gic && !bus->gic_ready) ||
		    (vm->has_its && !bus->its.ready)) {
			rc = -EINVAL;
			break;
		}
		/* Complete a previous exit before honoring immediate_exit. */
		if (bus->io.pending)
			dbt_bus_complete(&vm->cpu, run->mmio.data);
		if (READ_ONCE(run->immediate_exit) || signal_pending(current)) {
			rc = -EINTR;
			break;
		}
		atomic_set(&vm->wake, 0);
		vm->memory_error = 0;
		henge_pulses(vm);
		rc = vm->memory_error ? vm->memory_error : hosted_dbt_resume(&vm->cpu, 32768, 0);
		henge_unpin(vm);
		if (rc || vm->memory_error) {
			rc = rc ? rc : vm->memory_error;
			break;
		}
		switch (vm->result.reason) {
		case HKVM_DBT_BUDGET:
			break;
		case DBT_MMIO_EXIT:
			if (henge_notify(vm)) {
				dbt_bus_complete(&vm->cpu, NULL);
				break;
			}
			run->exit_reason = KVM_EXIT_MMIO;
			run->mmio.phys_addr = bus->io.pa;
			run->mmio.len = bus->io.len;
			run->mmio.is_write = bus->io.write;
			write_le(run->mmio.data, 8, bus->io.value);
			goto done;
		case HKVM_DBT_POWEROFF:
		case HKVM_DBT_REBOOT:
			run->exit_reason = KVM_EXIT_SYSTEM_EVENT;
			run->system_event.type = vm->result.reason == HKVM_DBT_POWEROFF ?
				KVM_SYSTEM_EVENT_SHUTDOWN : KVM_SYSTEM_EVENT_RESET;
			run->system_event.ndata = 0;
			run->system_event.data[0] = 0;
			goto done;
		case HKVM_DBT_WFI:
			/* Retire once, then drop the VM lock before sleeping. */
			vm->result.pc += 4;
			vm->result.total_steps++;
			vm->result.exit_steps++;
			wait = true;
			break;
		default:
			report_failure(vm);
			goto done;
		}
		mutex_unlock(&vm->lock);
		if (wait && idle_vcpu(vm))
			return -EINTR;
		cond_resched();
	}
done:
	mutex_unlock(&vm->lock);
	return rc;
}

static long vcpu_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	struct henge_vm *vm = file->private_data;
	void __user *user = (void __user *)arg;
	int rc;

	if (!henge_owner(vm))
		return -EPERM;
	if (cmd == KVM_GET_STATS_FD)
		return arg ? -EINVAL : stats_fd(vm, &stats_cpu_fops);
	if (!mutex_trylock(&vm->vcpu)) {
		if (cmd != KVM_SET_ONE_REG)
			return -EBUSY;
		/* The VM lock excludes a live span. During WFI, request a
		 * deadline recalculation without manufacturing an interrupt. */
		mutex_lock(&vm->lock);
		rc = henge_reg_ioctl(vm, cmd, user, true);
		if (!rc) {
			atomic_set(&vm->timer_changed, 1);
			wake_up_interruptible(&vm->wait);
		}
		mutex_unlock(&vm->lock);
		return rc;
	}
	if (cmd == KVM_RUN) {
		rc = arg ? -EINVAL : run_vcpu(vm);
	} else {
		mutex_lock(&vm->lock);
		switch (cmd) {
		case KVM_ARM_VCPU_INIT:
			rc = init_vcpu(vm, user);
			break;
		case KVM_GET_ONE_REG:
		case KVM_SET_ONE_REG:
		case KVM_GET_REG_LIST:
			rc = henge_reg_ioctl(vm, cmd, user, false);
			break;
		case KVM_HAS_DEVICE_ATTR:
			rc = -ENXIO;
			break;
		default:
			rc = -ENOTTY;
		}
		mutex_unlock(&vm->lock);
	}
	mutex_unlock(&vm->vcpu);
	return rc;
}

static const struct file_operations vcpu_fops = {
	.owner = THIS_MODULE,
	.release = release_fd,
	.unlocked_ioctl = vcpu_ioctl,
	.mmap = vcpu_mmap,
	.llseek = no_llseek,
};

static int create_cpu(struct henge_vm *vm, unsigned long id)
{
	int fd;

	if (id)
		return -EINVAL;
	if (vm->has_vcpu)
		return -EEXIST;
	BUILD_BUG_ON(sizeof(struct kvm_run) > PAGE_SIZE);
	vm->run = vmalloc_user(PAGE_SIZE);
	if (!vm->run)
		return -ENOMEM;
	kref_get(&vm->refs);
	fd = anon_inode_getfd("henge-vcpu", &vcpu_fops, vm, O_RDWR | O_CLOEXEC);
	if (fd < 0) {
		kref_put(&vm->refs, destroy_vm);
		vfree(vm->run);
		vm->run = NULL;
	} else {
		vm->has_vcpu = true;
	}
	return fd;
}

static int gic_attr(struct henge_vm *vm, unsigned int cmd, struct kvm_device_attr *attr)
{
	struct dbt_bus *bus = &vm->bus;
	void __user *user = u64_to_user_ptr(attr->addr);
	bool get = cmd == KVM_GET_DEVICE_ATTR;
	u64 *target, addr, size;
	u32 nr;

	if (attr->flags)
		return -EINVAL;
	switch (attr->group) {
	case KVM_DEV_ARM_VGIC_GRP_ADDR:
		if (attr->attr == KVM_VGIC_V3_ADDR_TYPE_DIST) {
			target = &bus->dist;
			size = SZ_64K;
		} else if (attr->attr == KVM_VGIC_V3_ADDR_TYPE_REDIST) {
			target = &bus->redist;
			size = SZ_128K;
		} else {
			return -ENXIO;
		}
		if (cmd == KVM_HAS_DEVICE_ATTR)
			return 0;
		if (get)
			return put_user(*target, (u64 __user *)user);
		if (get_user(addr, (u64 __user *)user))
			return -EFAULT;
		if (*target != U64_MAX)
			return -EEXIST;
		if (addr & (SZ_64K - 1) || addr > vm->ipa_limit - size ||
		    henge_overlaps_devices(vm, addr, size) ||
		    henge_overlaps_ram(vm, addr, size, -1))
			return -EINVAL;
		*target = addr;
		break;
	case KVM_DEV_ARM_VGIC_GRP_NR_IRQS:
		if (attr->attr)
			return -ENXIO;
		if (cmd == KVM_HAS_DEVICE_ATTR)
			return 0;
		if (get)
			return put_user(vm->num_irqs, (u32 __user *)user);
		if (get_user(nr, (u32 __user *)user))
			return -EFAULT;
		if (vm->gic_init || nr < 64 || nr > HV_GIC_MAX_IRQS || (nr & 31))
			return -EINVAL;
		vm->num_irqs = nr;
		vm->cpu.ledger.gic.num_irqs = nr;
		break;
	case KVM_DEV_ARM_VGIC_GRP_CTRL:
		if (attr->attr != KVM_DEV_ARM_VGIC_CTRL_INIT || get)
			return -ENXIO;
		if (cmd == KVM_HAS_DEVICE_ATTR)
			return 0;
		if (!vm->has_vcpu || vm->gic_init)
			return -EINVAL;
		vm->gic_init = true;
		break;
	default:
		/* In particular, do not claim migration register access. */
		return -ENXIO;
	}
	bus->gic_ready = vm->gic_init && bus->dist != U64_MAX && bus->redist != U64_MAX;
	return 0;
}

static int its_attr(struct henge_vm *vm, unsigned int cmd, struct kvm_device_attr *attr)
{
	struct dbt_its *its = &vm->bus.its;
	u64 __user *user = u64_to_user_ptr(attr->addr);
	u64 addr;

	if (attr->flags)
		return -EINVAL;
	switch (attr->group) {
	case KVM_DEV_ARM_VGIC_GRP_ADDR:
		if (attr->attr != KVM_VGIC_ITS_ADDR_TYPE)
			return -ENXIO;
		if (cmd == KVM_HAS_DEVICE_ATTR)
			return 0;
		if (cmd == KVM_GET_DEVICE_ATTR)
			return put_user(its->base, user);
		if (get_user(addr, user))
			return -EFAULT;
		if (its->base != U64_MAX)
			return -EEXIST;
		if ((addr & (SZ_64K - 1)) || addr > vm->ipa_limit - SZ_128K ||
		    henge_overlaps_devices(vm, addr, SZ_128K) ||
		    henge_overlaps_ram(vm, addr, SZ_128K, -1))
			return -EINVAL;
		its->base = addr;
		break;
	case KVM_DEV_ARM_VGIC_GRP_CTRL:
		if ((attr->attr != KVM_DEV_ARM_VGIC_CTRL_INIT &&
		     attr->attr != KVM_DEV_ARM_ITS_CTRL_RESET) || cmd == KVM_GET_DEVICE_ATTR)
			return -ENXIO;
		if (cmd == KVM_HAS_DEVICE_ATTR)
			return 0;
		if (attr->attr == KVM_DEV_ARM_VGIC_CTRL_INIT)
			vm->its_init = true;
		dbt_its_reset(&vm->bus);
		break;
	default:
		/* A QEMU migration blocker is preferable to incomplete saved state. */
		return -ENXIO;
	}
	its->ready = vm->its_init && its->base != U64_MAX;
	vm->cpu.ledger.gic.lpi.present = its->ready;
	return 0;
}

static const struct file_operations its_fops;

static long gic_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	struct henge_vm *vm = file->private_data;
	struct kvm_device_attr attr;
	int rc;

	if (!henge_owner(vm))
		return -EPERM;
	if (cmd != KVM_HAS_DEVICE_ATTR && cmd != KVM_GET_DEVICE_ATTR && cmd != KVM_SET_DEVICE_ATTR)
		return -ENOTTY;
	if (copy_from_user(&attr, (void __user *)arg, sizeof(attr)))
		return -EFAULT;
	mutex_lock(&vm->lock);
	rc = file->f_op == &its_fops ? its_attr(vm, cmd, &attr) : gic_attr(vm, cmd, &attr);
	mutex_unlock(&vm->lock);
	return rc;
}

static const struct file_operations gic_fops = {
	.owner = THIS_MODULE,
	.release = release_fd,
	.unlocked_ioctl = gic_ioctl,
	.llseek = no_llseek,
};

static const struct file_operations its_fops = {
	.owner = THIS_MODULE,
	.release = release_fd,
	.unlocked_ioctl = gic_ioctl,
	.llseek = no_llseek,
};

static int create_gic(struct henge_vm *vm, struct kvm_create_device __user *user)
{
	struct kvm_create_device dev;
	struct file *file;
	bool its;
	int fd;

	if (copy_from_user(&dev, user, sizeof(dev)))
		return -EFAULT;
	its = dev.type == KVM_DEV_TYPE_ARM_VGIC_ITS;
	if (!its && dev.type != KVM_DEV_TYPE_ARM_VGIC_V3)
		return -ENODEV;
	if (dev.flags & ~KVM_CREATE_DEVICE_TEST)
		return -EINVAL;
	if (dev.flags & KVM_CREATE_DEVICE_TEST)
		return 0;
	if (its && !vm->has_gic)
		return -ENODEV;
	if (its ? vm->has_its : vm->has_gic)
		return -EEXIST;
	fd = get_unused_fd_flags(O_CLOEXEC);
	if (fd < 0)
		return fd;
	file = anon_inode_getfile(its ? "henge-its" : "henge-vgic",
				  its ? &its_fops : &gic_fops, vm, O_RDWR);
	if (IS_ERR(file)) {
		put_unused_fd(fd);
		return PTR_ERR(file);
	}
	kref_get(&vm->refs);
	if (put_user(fd, &user->fd)) {
		fput(file);
		put_unused_fd(fd);
		return -EFAULT;
	}
	if (its)
		vm->has_its = true;
	else
		vm->has_gic = true;
	fd_install(fd, file);
	return 0;
}

static bool slot_update_pending(struct dbt_bus *bus)
{
	struct henge_vm *vm = container_of(bus, struct henge_vm, bus);

	return atomic_read(&vm->slot_writers) != 0;
}

static long vm_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	struct henge_vm *vm = file->private_data;
	struct kvm_vcpu_init preferred = { .target = KVM_ARM_TARGET_GENERIC_V8 };
	void __user *user = (void __user *)arg;
	int rc;

	if (!henge_owner(vm))
		return -EPERM;
	/* Request a short slice before contending for the lock. Multiple
	 * simultaneous slot writers must not cancel one another's request. */
	if (cmd == KVM_SET_USER_MEMORY_REGION)
		atomic_inc(&vm->slot_writers);
	mutex_lock(&vm->lock);
	switch (cmd) {
	case KVM_CHECK_EXTENSION: rc = extension(arg); break;
	case KVM_CREATE_VCPU: rc = create_cpu(vm, arg); break;
	case KVM_GET_STATS_FD: rc = arg ? -EINVAL : stats_fd(vm, &stats_vm_fops); break;
	case KVM_ARM_PREFERRED_TARGET:
		rc = copy_to_user(user, &preferred, sizeof(preferred)) ? -EFAULT : 0;
		break;
	case KVM_SET_USER_MEMORY_REGION:
		atomic_dec(&vm->slot_writers);
		rc = henge_set_slot(vm, user);
		break;
	case KVM_CREATE_DEVICE: rc = create_gic(vm, user); break;
	case KVM_SET_GSI_ROUTING: rc = henge_routes(vm, user); break;
	case KVM_SIGNAL_MSI: rc = henge_msi(vm, user); break;
	case KVM_IRQ_LINE: rc = henge_irq_line(vm, user); break;
	case KVM_IRQFD: rc = henge_irqfd(vm, user); break;
	case KVM_IOEVENTFD: rc = henge_ioeventfd(vm, user); break;
	default: rc = -ENOTTY;
	}
	mutex_unlock(&vm->lock);
	return rc;
}

static const struct file_operations vm_fops = {
	.owner = THIS_MODULE,
	.release = release_fd,
	.unlocked_ioctl = vm_ioctl,
	.llseek = no_llseek,
};

static int create_vm(unsigned long ipa)
{
	struct henge_vm *vm;
	int fd;

	if (!ipa)
		ipa = 40;
	if (ipa < 32 || ipa > HENGE_IPA_BITS || !current->mm)
		return -EINVAL;
	vm = vzalloc(sizeof(*vm));
	if (!vm)
		return -ENOMEM;
	kref_init(&vm->refs);
	mutex_init(&vm->vcpu);
	mutex_init(&vm->lock);
	init_waitqueue_head(&vm->wait);
	INIT_LIST_HEAD(&vm->ioevents);
	INIT_LIST_HEAD(&vm->irqfds);
	vm->mm = current->mm;
	mmgrab(vm->mm);
	vm->ipa_limit = BIT_ULL(ipa);
	atomic_set(&vm->slot_writers, 0);
	vm->bus.slot_update_pending = slot_update_pending;
	vm->bus.map = henge_map;
	vm->bus.pins = vm->pins;
	vm->bus.dist = vm->bus.redist = vm->bus.its.base = U64_MAX;
	vm->num_irqs = HV_GIC_NUM_IRQS;
	fd = anon_inode_getfd("henge-vm", &vm_fops, vm, O_RDWR | O_CLOEXEC);
	if (fd < 0)
		kref_put(&vm->refs, destroy_vm);
	return fd;
}

static int kvm_open(struct inode *inode, struct file *file)
{
	return capable(CAP_SYS_ADMIN) ? 0 : -EPERM;
}

static long system_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	if (!capable(CAP_SYS_ADMIN))
		return -EPERM;
	switch (cmd) {
	case KVM_GET_API_VERSION: return arg ? -EINVAL : KVM_API_VERSION;
	case KVM_CHECK_EXTENSION: return extension(arg);
	case KVM_GET_VCPU_MMAP_SIZE: return arg ? -EINVAL : (int)PAGE_SIZE;
	case KVM_CREATE_VM: return create_vm(arg);
	default: return -ENOTTY;
	}
}

const struct file_operations henge_kvm_fops = {
	.owner = THIS_MODULE,
	.open = kvm_open,
	.unlocked_ioctl = system_ioctl,
	.llseek = no_llseek,
};
