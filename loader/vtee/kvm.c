// SPDX-License-Identifier: GPL-2.0-only
/* Optional ARM64 KVM discovery and object lifetime tests. Bounded WFI diagnostic only. */
#include <linux/anon_inodes.h>
#include <linux/capability.h>
#include <linux/file.h>
#include <linux/fs.h>
#include <linux/miscdevice.h>
#include <linux/mm.h>
#include <linux/vmalloc.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/slab.h>
#include <linux/sched/mm.h>
#include <linux/uaccess.h>
#include "ram.h"
#include "notify.h"
#include <uapi/linux/kvm.h>
#include "kvm.h"
#include "regs.h"
#include "service.h"

static struct vt_instances *instances;
static struct mutex *owner_lock;

struct vm_binding {
    struct vt_handle *session;
    struct mm_struct *owner;
    struct vt_ram *ram;
    struct vt_notifications notifications;
    struct mutex bus_lock;
    unsigned int in_flight;
    unsigned long created;
};

struct cpu_binding {
    struct file *parent;
    struct kvm_run *run;
    unsigned int id;
    struct mutex lock;
    bool initialized;
    struct vt_registers regs;
    u64 epoch;
};

/* Explicit service events use the same VM RAM and MMIO resources. */
static long extension(unsigned long cap)
{
    if (cap == KVM_CAP_NR_MEMSLOTS)
        return vt_ram_capacity();
    switch (cap) {
    case KVM_CAP_ARM_USER_IRQ:
    case KVM_CAP_ONE_REG:
    case KVM_CAP_IMMEDIATE_EXIT:
    case KVM_CAP_INTERNAL_ERROR_DATA:
    case KVM_CAP_DEVICE_CTRL:
    case KVM_CAP_CHECK_EXTENSION_VM:
    case KVM_CAP_USER_MEMORY:
    case KVM_CAP_DESTROY_MEMORY_REGION_WORKS:
    case KVM_CAP_JOIN_MEMORY_REGIONS_WORKS:
    case KVM_CAP_IOEVENTFD:
    case KVM_CAP_IOEVENTFD_ANY_LENGTH:
        return 1;
    default:
        return 0;
    }
}

static int probe_run(struct vm_binding *vm, struct cpu_binding *cpu)
{
    struct kvm_run *run = cpu->run;
    u64 user;
    u32 word;
    bool timer = false;
    int rc;

    if (READ_ONCE(run->immediate_exit))
        return -EINTR;
    if (!cpu->initialized)
        return -ENOEXEC;

    /* Reset-state identity addressing only. Never execute the supplied bytes. */
    mutex_lock(&vm->bus_lock);
    rc = vt_ram_lookup(vm->ram, cpu->regs.core.regs.pc, sizeof(word), &user);
    if (!rc)
        vm->in_flight++;
    mutex_unlock(&vm->bus_lock);
    if (rc)
        return -EFAULT;
    if (copy_from_user(&word, u64_to_user_ptr(user), sizeof(word))) {
        rc = -EFAULT;
        goto done;
    }
    mutex_lock(owner_lock);
    rc = vt_service_probe_word(instances, vm->session, cpu->id, cpu->epoch, word, &timer);
    run->s.regs.device_irq_level = timer ? KVM_ARM_DEV_EL1_VTIMER : 0;
    mutex_unlock(owner_lock);

    if (rc == -EOPNOTSUPP) {
        /* The first three u64 words are flags, length and instruction bytes. */
        memset(&run->internal, 0, sizeof(run->internal));
        run->emulation_failure.suberror = KVM_INTERNAL_ERROR_EMULATION;
        run->emulation_failure.ndata = 3;
        run->emulation_failure.flags = KVM_INTERNAL_ERROR_EMULATION_FLAG_INSTRUCTION_BYTES;
        run->emulation_failure.insn_size = sizeof(word);
        memcpy(run->emulation_failure.insn_bytes, &word, sizeof(word));
        run->exit_reason = KVM_EXIT_INTERNAL_ERROR;
        rc = 0;
    } else if (!rc) {
        cpu->regs.core.regs.pc += sizeof(word);
        memset(&run->internal, 0, sizeof(run->internal));
        run->exit_reason = KVM_EXIT_HLT;
    }
done:
    mutex_lock(&vm->bus_lock);
    vm->in_flight--;
    mutex_unlock(&vm->bus_lock);
    return rc;
}

static int cpu_request(struct vm_binding *vm, struct cpu_binding *cpu,
                       unsigned int cmd, unsigned long arg)
{
    struct kvm_vcpu_init init;
    struct hvtest_msg info = { .op = HV_INFO };
    void __user *ptr = (void __user *)arg;
    u64 ticks = 0;
    int rc;

    switch (cmd) {
    case KVM_ARM_VCPU_INIT:
        if (copy_from_user(&init, ptr, sizeof(init)))
            return -EFAULT;
        if (init.target != KVM_ARM_TARGET_GENERIC_V8 ||
            memchr_inv(init.features, 0, sizeof(init.features)))
            return -EINVAL;
        mutex_lock(owner_lock);
        rc = vt_service_dispatch(instances, vm->session, &info);
        mutex_unlock(owner_lock);
        if (rc)
            return rc;
        cpu->epoch = info.epoch;
        vt_regs_reset(&cpu->regs, cpu->id);
        cpu->initialized = true;
        return 0;
    case KVM_GET_REG_LIST:
        return cpu->initialized ? vt_regs_list(ptr) : -ENOEXEC;
    case KVM_GET_ONE_REG:
    case KVM_SET_ONE_REG:
        if (!cpu->initialized)
            return -ENOEXEC;
        mutex_lock(owner_lock);
        rc = vt_service_clock(instances, vm->session, cpu->epoch, HV_CLOCK_TICKS, &ticks);
        mutex_unlock(owner_lock);
        if (rc)
            return rc;
        return vt_regs_access(&cpu->regs, ptr, cmd == KVM_SET_ONE_REG, ticks);
    case KVM_RUN:
        return arg ? -EINVAL : probe_run(vm, cpu);
    default:
        return -ENOTTY;
    }
}

static long cpu_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
    struct cpu_binding *cpu = file->private_data;
    struct vm_binding *vm = cpu->parent->private_data;
    int rc;

    if (!capable(CAP_SYS_ADMIN))
        return -EPERM;
    if (current->mm != vm->owner)
        return -EIO;
    if (!mutex_trylock(&cpu->lock))
        return -EBUSY;
    rc = cpu_request(vm, cpu, cmd, arg);
    mutex_unlock(&cpu->lock);
    return rc;
}

static int cpu_mmap(struct file *file, struct vm_area_struct *vma)
{
    struct cpu_binding *cpu = file->private_data;
    struct vm_binding *vm = cpu->parent->private_data;

    if (!capable(CAP_SYS_ADMIN) || current->mm != vm->owner)
        return -EPERM;
    if (vma->vm_pgoff || vma->vm_end - vma->vm_start != PAGE_SIZE ||
        !(vma->vm_flags & VM_SHARED) || (vma->vm_flags & VM_EXEC))
        return -EINVAL;
    vm_flags_clear(vma, VM_MAYEXEC);
    vm_flags_set(vma, VM_DONTCOPY | VM_DONTDUMP);
    return remap_vmalloc_range(vma, cpu->run, 0);
}

static int cpu_release(struct inode *inode, struct file *file)
{
    struct cpu_binding *cpu = file->private_data;

    /* The ID remains assigned for the lifetime of the VM. */
    vfree(cpu->run);
    fput(cpu->parent);
    kfree(cpu);
    return 0;
}

static const struct file_operations cpu_ops = {
    .owner = THIS_MODULE,
    .unlocked_ioctl = cpu_ioctl,
    .mmap = cpu_mmap,
    .release = cpu_release,
};

static int create_cpu(struct file *parent, unsigned long id)
{
    struct vm_binding *vm = parent->private_data;
    struct cpu_binding *cpu;
    int fd;

    cpu = kzalloc(sizeof(*cpu), GFP_KERNEL);
    if (!cpu)
        return -ENOMEM;
    BUILD_BUG_ON(sizeof(struct kvm_run) > PAGE_SIZE);
    cpu->run = vmalloc_user(PAGE_SIZE);
    if (!cpu->run) {
        kfree(cpu);
        return -ENOMEM;
    }
    mutex_lock(owner_lock);
    if (id >= BITS_PER_LONG ||
        id >= vt_service_endpoint_count(instances, vm->session)) {
        fd = -EINVAL;
    } else if (vm->created & BIT(id)) {
        fd = -EEXIST;
    } else {
        mutex_init(&cpu->lock);
        cpu->id = id;
        cpu->parent = get_file(parent);
        fd = anon_inode_getfd("vtee-vcpu", &cpu_ops, cpu, O_RDWR | O_CLOEXEC);
        if (fd < 0)
            fput(parent);
        else
            vm->created |= BIT(id);
    }
    mutex_unlock(owner_lock);
    if (fd < 0) {
        vfree(cpu->run);
        kfree(cpu);
    }
    return fd;
}

static int set_region(struct vm_binding *vm, void __user *arg)
{
    struct kvm_userspace_memory_region r;
    int ret;

    if (copy_from_user(&r, arg, sizeof(r)))
        return -EFAULT;
    if (r.flags)
        return -EINVAL;
    if (r.memory_size && (r.userspace_addr >= TASK_SIZE ||
        r.memory_size > TASK_SIZE - r.userspace_addr ||
        !access_ok(u64_to_user_ptr(r.userspace_addr), r.memory_size)))
        return -EINVAL;
    mutex_lock(&vm->bus_lock);
    if (vm->in_flight)
        ret = -EBUSY;
    else
        ret = vt_ram_set(vm->ram, r.slot, r.guest_phys_addr, r.memory_size,
                         r.userspace_addr, PAGE_SIZE);
    mutex_unlock(&vm->bus_lock);
    return ret;
}

/* Snapshot the slot binding, not the user pages. Never hold a mutex over
 * a userspace fault. A reply fault may follow a committed transition. */
static int mailbox(struct vm_binding *vm, void __user *arg)
{
    struct hvtest_msg msg;
    u64 guest, user;
    int ret;

    if (copy_from_user(&guest, arg, sizeof(guest)))
        return -EFAULT;
    mutex_lock(&vm->bus_lock);
    ret = vt_ram_lookup(vm->ram, guest, sizeof(msg), &user);
    if (!ret)
        vm->in_flight++;
    mutex_unlock(&vm->bus_lock);
    if (ret)
        return ret;

    if (copy_from_user(&msg, u64_to_user_ptr(user), sizeof(msg))) {
        ret = -EFAULT;
    } else {
        mutex_lock(owner_lock);
        ret = vt_service_dispatch(instances, vm->session, &msg);
        mutex_unlock(owner_lock);
        if (!ret && copy_to_user(u64_to_user_ptr(user), &msg, sizeof(msg)))
            ret = -EFAULT;
    }
    mutex_lock(&vm->bus_lock);
    vm->in_flight--;
    mutex_unlock(&vm->bus_lock);
    return ret;
}

static int bus_ioctl(struct vm_binding *vm, unsigned int cmd, void __user *arg)
{
    struct kvm_ioeventfd req;
    struct hvtest_write write;
    int ret;

    if (cmd == KVM_IOEVENTFD) {
        if (copy_from_user(&req, arg, sizeof(req)))
            return -EFAULT;
        mutex_lock(&vm->bus_lock);
        ret = vt_notify_update(&vm->notifications, &req);
    } else {
        if (copy_from_user(&write, arg, sizeof(write)))
            return -EFAULT;
        if (write.reserved)
            return -EINVAL;
        mutex_lock(&vm->bus_lock);
        ret = vt_notify_write(&vm->notifications, write.addr, write.len, write.value);
    }
    mutex_unlock(&vm->bus_lock);
    return ret;
}

/* Private test device using the standard device-fd transport. The fd holds
 * a VM reference. Multiple views observe the same boot endpoint clock. */
static long clock_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
    struct file *parent = file->private_data;
    struct vm_binding *vm = parent->private_data;
    struct kvm_device_attr attr;
    struct hvtest_msg m = { .op = HV_INFO };
    u64 delta = 0;
    int rc;

    if (!capable(CAP_SYS_ADMIN))
        return -EPERM;
    if (current->mm != vm->owner)
        return -EIO;
    if (cmd != KVM_HAS_DEVICE_ATTR && cmd != KVM_GET_DEVICE_ATTR &&
        cmd != KVM_SET_DEVICE_ATTR)
        return -ENOTTY;
    if (copy_from_user(&attr, (void __user *)arg, sizeof(attr)))
        return -EFAULT;
    if (attr.flags)
        return -EINVAL;
    if (attr.group || attr.attr > HV_CLOCK_ADVANCE)
        return -ENXIO;
    if (cmd == KVM_HAS_DEVICE_ATTR)
        return 0;
    if ((cmd == KVM_SET_DEVICE_ATTR) != (attr.attr == HV_CLOCK_ADVANCE))
        return -ENXIO;
    if (cmd == KVM_SET_DEVICE_ATTR &&
        copy_from_user(&delta, u64_to_user_ptr(attr.addr), sizeof(delta)))
        return -EFAULT;
    mutex_lock(owner_lock);
    rc = vt_service_dispatch(instances, vm->session, &m);
    if (!rc)
        rc = vt_service_clock(instances, vm->session, m.epoch, attr.attr, &delta);
    mutex_unlock(owner_lock);
    if (rc)
        return rc;
    if (cmd == KVM_GET_DEVICE_ATTR &&
        copy_to_user(u64_to_user_ptr(attr.addr), &delta, sizeof(delta)))
        return -EFAULT;
    return 0;
}

static int clock_release(struct inode *inode, struct file *file)
{
    fput(file->private_data);
    return 0;
}

static const struct file_operations clock_ops = {
    .owner = THIS_MODULE,
    .unlocked_ioctl = clock_ioctl,
    .release = clock_release,
};

static int create_device(struct file *parent, struct kvm_create_device __user *user)
{
    struct kvm_create_device d;
    struct file *device;
    int fd;

    if (copy_from_user(&d, user, sizeof(d)))
        return -EFAULT;
    if (d.flags & ~KVM_CREATE_DEVICE_TEST)
        return -EINVAL;
    if (d.type != HV_DEV_CLOCK)
        return -ENODEV;
    if (d.flags & KVM_CREATE_DEVICE_TEST)
        return 0;
    fd = get_unused_fd_flags(O_CLOEXEC);
    if (fd < 0)
        return fd;
    device = anon_inode_getfile("vtee-clock", &clock_ops, parent, O_RDWR);
    if (IS_ERR(device)) {
        put_unused_fd(fd);
        return PTR_ERR(device);
    }
    get_file(parent);
    if (put_user(fd, &user->fd)) {
        fput(device);
        put_unused_fd(fd);
        return -EFAULT;
    }
    fd_install(fd, device);
    return 0;
}

static int cpu_line(struct vm_binding *vm, void __user *ptr)
{
    struct kvm_irq_level irq;
    unsigned int id, line;
    int rc;

    if (copy_from_user(&irq, ptr, sizeof(irq)))
        return -EFAULT;
    if (irq.level > 1 || irq.irq >> KVM_ARM_IRQ_TYPE_SHIFT)
        return -EINVAL;
    id = (irq.irq >> KVM_ARM_IRQ_VCPU_SHIFT) & KVM_ARM_IRQ_VCPU_MASK;
    line = irq.irq & KVM_ARM_IRQ_NUM_MASK;
    mutex_lock(owner_lock);
    if (id >= BITS_PER_LONG || !(vm->created & BIT(id)))
        rc = -EINVAL;
    else
        rc = vt_service_cpu_line(instances, vm->session, id, line, irq.level);
    mutex_unlock(owner_lock);
    return rc;
}

static long vm_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
    struct vm_binding *vm = file->private_data;

    if (!capable(CAP_SYS_ADMIN))
        return -EPERM;
    if (current->mm != vm->owner)
        return -EIO;
    switch (cmd) {
    case KVM_IRQ_LINE:
        return cpu_line(vm, (void __user *)arg);
    case KVM_ARM_PREFERRED_TARGET: {
        struct kvm_vcpu_init init = { .target = KVM_ARM_TARGET_GENERIC_V8 };
        return copy_to_user((void __user *)arg, &init, sizeof(init)) ? -EFAULT : 0;
    }
    case KVM_CREATE_DEVICE:
        return create_device(file, (void __user *)arg);
    case HV_MAILBOX:
        return mailbox(vm, (void __user *)arg);
    case KVM_IOEVENTFD:
    case HV_MMIO_WRITE:
        return bus_ioctl(vm, cmd, (void __user *)arg);
    case KVM_SET_USER_MEMORY_REGION:
        return set_region(vm, (void __user *)arg);
    case KVM_CHECK_EXTENSION:
        return extension(arg);
    case KVM_CREATE_VCPU:
        return create_cpu(file, arg);
    default:
        return -ENOTTY;
    }
}

static void destroy_vm(struct vm_binding *vm)
{
    mutex_lock(owner_lock);
    vt_service_close(instances, vm->session);
    mutex_unlock(owner_lock);
    vt_notify_clear(&vm->notifications);
    mmdrop(vm->owner);
    kfree(vm->ram);
    kfree(vm->session);
    kfree(vm);
}

static int vm_release(struct inode *inode, struct file *file)
{
    destroy_vm(file->private_data);
    return 0;
}

static const struct file_operations vm_ops = {
    .owner = THIS_MODULE,
    .unlocked_ioctl = vm_ioctl,
    .release = vm_release,
};

static int create_vm(unsigned long type)
{
    struct vm_binding *vm;
    int fd;

    if (type || !current->mm)
        return -EINVAL;
    vm = kzalloc(sizeof(*vm), GFP_KERNEL);
    if (!vm)
        return -ENOMEM;
    vm->session = kzalloc(vt_service_session_size(), GFP_KERNEL);
    vm->ram = kzalloc(vt_ram_size(), GFP_KERNEL);
    if (!vm->session || !vm->ram) {
        kfree(vm->session);
        kfree(vm->ram);
        kfree(vm);
        return -ENOMEM;
    }
    mutex_lock(owner_lock);
    fd = vt_service_open(instances, vm->session);
    mutex_unlock(owner_lock);
    if (fd) {
        kfree(vm->ram);
        kfree(vm->session);
        kfree(vm);
        return fd;
    }
    INIT_LIST_HEAD(&vm->notifications.routes);
    mutex_init(&vm->bus_lock);
    vm->owner = current->mm;
    mmgrab(vm->owner);
    fd = anon_inode_getfd("vtee-vm", &vm_ops, vm, O_RDWR | O_CLOEXEC);
    if (fd < 0)
        destroy_vm(vm);
    return fd;
}

static int system_open(struct inode *inode, struct file *file)
{
    return capable(CAP_SYS_ADMIN) ? 0 : -EPERM;
}

static long system_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
    if (!capable(CAP_SYS_ADMIN))
        return -EPERM;
    switch (cmd) {
    case KVM_GET_VCPU_MMAP_SIZE:
        return arg ? -EINVAL : (int)PAGE_SIZE;
    case KVM_GET_API_VERSION:
        return arg ? -EINVAL : KVM_API_VERSION;
    case KVM_CHECK_EXTENSION:
        return extension(arg);
    case KVM_CREATE_VM:
        return create_vm(arg);
    default:
        return -ENOTTY;
    }
}

static const struct file_operations system_ops = {
    .owner = THIS_MODULE,
    .open = system_open,
    .unlocked_ioctl = system_ioctl,
};

static struct miscdevice device = {
    .minor = KVM_MINOR,
    .name = "kvm",
    .mode = 0600,
    .fops = &system_ops,
};

int vt_kvm_register(struct vt_instances *pool, struct mutex *lock)
{
    instances = pool;
    owner_lock = lock;
    return misc_register(&device);
}

void vt_kvm_unregister(void)
{
    misc_deregister(&device);
}
