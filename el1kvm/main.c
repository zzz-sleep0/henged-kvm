// SPDX-License-Identifier: GPL-2.0
/* Sparse-Henge ARM64 KVM frontend. The execution engine is selected at build time. */
#ifdef __KERNEL__
#include <linux/anon_inodes.h>
#include <linux/capability.h>
#include <linux/file.h>
#include <linux/fs.h>
#include <linux/miscdevice.h>
#include <linux/mm.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/sched/mm.h>
#include <linux/slab.h>
#include <linux/vmalloc.h>
#include <linux/wait.h>
#include <linux/hrtimer.h>
#else
#include "tests/kernel.h"
#endif
#include "uapi.h"

struct sh_vm_file {
	struct sh_vm vm;
	struct mm_struct *owner;
	/* Serialize control and fault handling. SMP drops this for native execution. */
	struct mutex lock;
	/* IRQ_LINE can interrupt a single vCPU holding lock. Only vCPU
	 * publication and VM stats need both mutexes, always in this order. */
	struct mutex irq_lock;
	wait_queue_head_t wait[SH_MAX_VCPUS];
	atomic_long_t sequence[SH_MAX_VCPUS];
#ifdef SH_TIMING
	u64 notify_ns[SH_MAX_VCPUS]; /* diagnostic only, last notification to a queued waiter */
#endif
};

struct sh_vcpu_file {
	struct file *parent;
	struct sh_cpu *cpu;
	struct kvm_run *run;
	bool sleeping, running;
};

/* A stats file can outlive both user-visible VM and vCPU descriptors. */
struct sh_stats_ref {
	struct file *parent;
	struct sh_vm_file *vm;
	struct sh_cpu *cpu;
};

static ssize_t sh_stats_read(struct file *file, char __user *dst, size_t len, loff_t *pos)
{
	struct sh_stats_ref *ref = file->private_data;
	struct sh_stats_image *image;
	ssize_t ret = -EINTR;

	/* Keep the variable-size descriptor block off the kernel stack.
	 * Concurrent preads must never share a snapshot across a user fault. */
	image = kzalloc(sizeof(*image), GFP_KERNEL_ACCOUNT);
	if (!image)
		return -ENOMEM;
	if (!mutex_lock_killable(&ref->vm->lock)) {
		if (!ref->cpu)
			mutex_lock(&ref->vm->irq_lock);
		sh_build_stats(image, &ref->vm->vm, ref->cpu);
		if (!ref->cpu)
			mutex_unlock(&ref->vm->irq_lock);
		mutex_unlock(&ref->vm->lock);
		ret = simple_read_from_buffer(dst, len, pos, image, sh_stats_size(!!ref->cpu));
	}
	kfree(image);
	return ret;
}

static loff_t sh_stats_seek(struct file *file, loff_t offset, int whence)
{
	struct sh_stats_ref *ref = file->private_data;

	return fixed_size_llseek(file, offset, whence, sh_stats_size(!!ref->cpu));
}

static int sh_stats_release(struct inode *inode, struct file *file)
{
	struct sh_stats_ref *ref = file->private_data;

	fput(ref->parent);
	kfree(ref);
	return 0;
}

static const struct file_operations sh_stats_fops = {
	.owner = THIS_MODULE,
	.read = sh_stats_read,
	.llseek = sh_stats_seek,
	.release = sh_stats_release,
};

static int sh_stats_fd(struct file *parent, struct sh_vm_file *vm, struct sh_cpu *cpu)
{
	struct sh_stats_ref *ref;
	char name[32];
	struct file *file;
	int fd;

	ref = kzalloc(sizeof(*ref), GFP_KERNEL_ACCOUNT);
	if (!ref)
		return -ENOMEM;
	fd = get_unused_fd_flags(O_CLOEXEC);
	if (fd < 0)
		goto free_ref;
	if (cpu)
		snprintf(name, sizeof(name), "kvm-vcpu-stats:%u", cpu->id);
	file = anon_inode_getfile(cpu ? name : "kvm-vm-stats",
				  &sh_stats_fops, ref, O_RDONLY);
	if (IS_ERR(file)) {
		put_unused_fd(fd);
		fd = PTR_ERR(file);
		goto free_ref;
	}
	ref->parent = get_file(parent);
	ref->vm = vm;
	ref->cpu = cpu;
	file->f_mode |= FMODE_PREAD | FMODE_LSEEK;
	fd_install(fd, file);
	return fd;
free_ref:
	kfree(ref);
	return fd;
}

void sh_wake_cpu(const struct sh_vm *state, unsigned int id)
{
	struct sh_vm_file *vm = container_of(state, struct sh_vm_file, vm);

#ifdef SH_TIMING
	if (wq_has_sleeper(&vm->wait[id]))
		WRITE_ONCE(vm->notify_ns[id], ktime_get_ns());
#endif
	atomic_long_inc_return_release(&vm->sequence[id]);
	wake_up_interruptible(&vm->wait[id]);
}

/* Host timer slack can be longer than an entire guest tick interval.
 * Keep the original absolute expiry across enqueue delays and spurious
 * wakeups. The sequence covers notifications before the waiter is linked. */
static void sh_wait_until(struct sh_vm_file *vm, unsigned int id, long seq, ktime_t deadline)
{
	DEFINE_WAIT(wait);

	for (;;) {
		if (prepare_to_wait_event(&vm->wait[id], &wait, TASK_INTERRUPTIBLE) ||
		    atomic_long_read_acquire(&vm->sequence[id]) != seq)
			break;
		if (!schedule_hrtimeout(&deadline, HRTIMER_MODE_ABS))
			break;
	}
	finish_wait(&vm->wait[id], &wait);
}

static long sh_vcpu_file_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	struct sh_vcpu_file *vcpu = file->private_data;
	struct sh_vm_file *vm = vcpu->parent->private_data;
	unsigned int id = vcpu->cpu->id;
	long ret;
#ifdef SH_TIMING
	u64 resume = 0;
#endif

	if (current->mm != vm->owner)
		return -EIO;
	if (!capable(CAP_SYS_ADMIN))
		return -EPERM;
	if (mutex_lock_killable(&vm->lock))
		return -EINTR;
	if (vcpu->running && cmd != KVM_GET_STATS_FD) {
		mutex_unlock(&vm->lock);
		return -EBUSY;
	}
	if (cmd == KVM_RUN && !arg) {
		ktime_t deadline;
		long seq;

		if (vcpu->sleeping) {
			mutex_unlock(&vm->lock);
			return -EBUSY;
		}
		/* A concurrent line change must either be in the idle check or
		 * change the wait predicate, including before enqueue. */
		seq = atomic_long_read_acquire(&vm->sequence[id]);
		deadline = sh_idle_deadline_ns(vcpu->cpu, vcpu->run);
		if (deadline) {
#ifdef SH_TIMING
			struct sh_cpu_stats *s = &vcpu->cpu->stats;
			u64 start, end, notify, locked;
			unsigned long switches;
#endif

			vcpu->sleeping = true;
			mutex_unlock(&vm->lock);
			/* A signal, an IRQ, a state change or the deadline wakes us.
			 * Re-evaluate all state in sh_run after reacquiring the lock.
			 */
#ifdef SH_TIMING
			switches = current->nvcsw;
			start = ktime_get_ns();
#endif
			sh_wait_until(vm, id, seq, deadline);
#ifdef SH_TIMING
			end = ktime_get_ns();
			notify = READ_ONCE(vm->notify_ns[id]);
			/* Do not count an enqueue race or a plain timeout as a
			 * measured wakeup. Multiple notifications can coalesce. */
			if (switches == current->nvcsw || notify < start || notify > end ||
			    atomic_long_read_acquire(&vm->sequence[id]) == seq)
				notify = 0;
#endif
			mutex_lock(&vm->lock);
#ifdef SH_TIMING
			locked = ktime_get_ns();
			s->el1_wait_ns += end - start;
			if (notify) {
				s->el1_wait_wakes++;
				s->el1_wake_ns += end - notify;
				s->el1_wait_lock_ns += locked - end;
				resume = locked;
			}
#endif
			vcpu->sleeping = false;
		}
	}
	if (cmd == KVM_GET_STATS_FD)
		ret = sh_stats_fd(file, vm, vcpu->cpu);
	else {
		vcpu->running = cmd == KVM_RUN;
		ret = sh_vcpu_ioctl(&vm->vm, vcpu->cpu, vcpu->run, cmd, arg);
#ifdef SH_TIMING
		if (resume)
			vcpu->cpu->stats.el1_resume_ns += ktime_get_ns() - resume;
#endif
		vcpu->running = false;
	}
#ifdef SH_EL1
	if (!ret && (cmd == KVM_ARM_VCPU_INIT || cmd == KVM_SET_ONE_REG))
		sh_el1_reset(vm->vm.el1, id);
#endif
	if (!ret && (cmd == KVM_SET_MP_STATE || cmd == KVM_ARM_VCPU_INIT ||
		     cmd == KVM_SET_ONE_REG || cmd == KVM_SET_VCPU_EVENTS))
		sh_wake_cpu(&vm->vm, id);
	mutex_unlock(&vm->lock);
	return ret;
}

static int sh_vcpu_mmap(struct file *file, struct vm_area_struct *vma)
{
	struct sh_vcpu_file *vcpu = file->private_data;
	struct sh_vm_file *vm = vcpu->parent->private_data;

	if (current->mm != vm->owner)
		return -EIO;
	if (vma->vm_pgoff || vma->vm_end - vma->vm_start != PAGE_SIZE ||
	    !(vma->vm_flags & VM_SHARED) || (vma->vm_flags & VM_EXEC))
		return -EINVAL;
	vm_flags_set(vma, VM_DONTEXPAND | VM_DONTDUMP);
	vm_flags_clear(vma, VM_MAYEXEC);
	return remap_vmalloc_range(vma, vcpu->run, 0);
}

static int sh_vcpu_release(struct inode *inode, struct file *file)
{
	struct sh_vcpu_file *vcpu = file->private_data;

	/* The mapping retains the file until the last munmap. */
	vfree(vcpu->run);
	fput(vcpu->parent);
	kfree(vcpu);
	return 0;
}

static const struct file_operations sh_vcpu_fops = {
	.owner = THIS_MODULE,
	.unlocked_ioctl = sh_vcpu_file_ioctl,
	.mmap = sh_vcpu_mmap,
	.release = sh_vcpu_release,
	.llseek = noop_llseek,
};

static int sh_create_vcpu(struct file *file, unsigned long id)
{
	struct sh_vm_file *vm = file->private_data;
	struct sh_vcpu_file *vcpu;
	char name[24];
	int fd;

	BUILD_BUG_ON(sizeof(struct kvm_run) > PAGE_SIZE);
	vcpu = kzalloc(sizeof(*vcpu), GFP_KERNEL_ACCOUNT);
	if (!vcpu)
		return -ENOMEM;
	vcpu->cpu = kzalloc(sizeof(*vcpu->cpu), GFP_KERNEL_ACCOUNT);
	fd = -ENOMEM;
	if (!vcpu->cpu)
		goto free_vcpu;
	fd = sh_claim_vcpu(&vm->vm, id, vcpu->cpu);
	if (fd)
		goto free_cpu;
	fd = -ENOMEM;
	vcpu->run = vmalloc_user(PAGE_SIZE);
	if (!vcpu->run)
		goto rollback;
#ifdef SH_EL1
	if (!vm->vm.el1) {
		struct sh_el1 *e = sh_el1_alloc(&vm->lock);

		if (IS_ERR(e)) {
			fd = PTR_ERR(e);
			goto free_run;
		}
		vm->vm.el1 = e;
	}
	fd = sh_el1_add(vm->vm.el1, vcpu->cpu);
	if (fd)
		goto free_run;
#endif
	vcpu->parent = get_file(file);
	snprintf(name, sizeof(name), "kvm-vcpu:%lu", id);
	fd = anon_inode_getfd(name, &sh_vcpu_fops, vcpu, O_RDWR | O_CLOEXEC);
	if (fd >= 0)
		return fd;
	fput(vcpu->parent);
#ifdef SH_EL1
	sh_el1_remove(vm->vm.el1, id);
free_run:
#endif
	vfree(vcpu->run);
rollback:
	vm->vm.cpus[id] = NULL;
	vm->vm.nr_vcpus--;
free_cpu:
	kfree(vcpu->cpu);
free_vcpu:
	kfree(vcpu);
	return fd;
}

static long sh_vm_file_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	struct sh_vm_file *vm = file->private_data;
	long ret;

	if (current->mm != vm->owner)
		return -EIO;
	if (cmd == KVM_IRQ_LINE) {
		struct kvm_irq_level line;

		if (copy_from_user(&line, (void __user *)arg, sizeof(line)))
			return -EFAULT;
		if (mutex_lock_killable(&vm->irq_lock))
			return -EINTR;
		ret = sh_irq_line(&vm->vm, &line);
		mutex_unlock(&vm->irq_lock);
		return ret;
	}
	if (mutex_lock_killable(&vm->lock))
		return -EINTR;
#ifdef SH_EL1
	if (cmd == KVM_SET_USER_MEMORY_REGION)
		sh_el1_drain(vm->vm.el1);
#endif
	if (cmd == KVM_GET_STATS_FD)
		ret = sh_stats_fd(file, vm, NULL);
	else if (cmd == KVM_CREATE_VCPU) {
		mutex_lock(&vm->irq_lock);
		ret = sh_create_vcpu(file, arg);
		mutex_unlock(&vm->irq_lock);
	} else
		ret = sh_vm_ioctl(&vm->vm, cmd, arg);
#ifdef SH_EL1
	/* Slot changes invalidate pins. Bitmap clears re-protect in dirty.c. */
	if (!ret && cmd == KVM_SET_USER_MEMORY_REGION)
		sh_el1_invalidate(vm->vm.el1, true);
#endif
	mutex_unlock(&vm->lock);
	return ret;
}

static int sh_vm_release(struct inode *inode, struct file *file)
{
	struct sh_vm_file *vm = file->private_data;
	unsigned int i;

#ifdef SH_EL1
	sh_el1_free(vm->vm.el1);
#endif
	for (i = 0; i < SH_MAX_VCPUS; i++)
		kfree(vm->vm.cpus[i]);
	sh_clear_events(&vm->vm);
	sh_drop_dirty(&vm->vm);
	mmdrop(vm->owner);
	kfree(vm);
	return 0;
}

static const struct file_operations sh_vm_fops = {
	.owner = THIS_MODULE,
	.unlocked_ioctl = sh_vm_file_ioctl,
	.release = sh_vm_release,
	.llseek = noop_llseek,
};

static long sh_device_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	struct sh_vm_file *vm;
	int fd;

	if (cmd != KVM_CREATE_VM)
		return sh_device_query(cmd, arg, PAGE_SIZE);
	if (!capable(CAP_SYS_ADMIN) || !current->mm)
		return -EPERM;
	vm = kzalloc(sizeof(*vm), GFP_KERNEL_ACCOUNT);
	if (!vm)
		return -ENOMEM;
	fd = sh_vm_init(&vm->vm, arg);
	if (fd)
		goto free_vm;
	mutex_init(&vm->lock);
	mutex_init(&vm->irq_lock);
	for (unsigned int i = 0; i < SH_MAX_VCPUS; i++) {
		atomic_long_set(&vm->sequence[i], 0);
		init_waitqueue_head(&vm->wait[i]);
	}
	vm->owner = current->mm;
	vm->vm.tgid = task_tgid_nr(current);
	mmgrab(vm->owner);
	fd = anon_inode_getfd("kvm-vm", &sh_vm_fops, vm, O_RDWR | O_CLOEXEC);
	if (fd >= 0)
		return fd;
	mmdrop(vm->owner);
free_vm:
	kfree(vm);
	return fd;
}

static const struct file_operations sh_device_fops = {
	.owner = THIS_MODULE,
	.unlocked_ioctl = sh_device_ioctl,
	.llseek = noop_llseek,
};

static struct miscdevice sh_kvm = {
	/* Use the KVM device number. misc_register rejects an existing owner. */
	.minor = KVM_MINOR,
	.name = "kvm",
	.fops = &sh_device_fops,
	.mode = 0600,
};
#ifdef SH_GKI
#include "gki.h"
static int __init sh_init(void)
{
	int ret = sh_gki_init();

	return ret ? ret : misc_register(&sh_kvm);
}

static void __exit sh_exit(void)
{
	misc_deregister(&sh_kvm);
}
module_init(sh_init);
module_exit(sh_exit);
#else
module_misc_device(sh_kvm);
#endif
#ifdef SH_EL1
MODULE_DESCRIPTION("Sparse-Henge ARM64 EL1 execution experiment");
#else
MODULE_DESCRIPTION("Sparse-Henge ARM64 KVM UAPI reference backend");
#endif
MODULE_LICENSE("GPL");
