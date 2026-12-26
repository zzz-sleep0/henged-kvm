// SPDX-License-Identifier: GPL-2.0
/* Drive the actual file operations with fake Linux services. No device I/O. */
#include <stdio.h>
#include <sys/mman.h>
#include <sys/eventfd.h>
#include <sys/auxv.h>
#include "../main.c"

#ifdef NDEBUG
#error These checks require assertions
#endif
#define IO(fd, cmd, arg) invoke(fd, cmd, (unsigned long)(arg))
#define CORE(member) (KVM_REG_ARM64 | KVM_REG_ARM_CORE | KVM_REG_SIZE_U64 | \
		      KVM_REG_ARM_CORE_REG(member))
#define X(n) CORE(regs.regs[n])
#define PC CORE(regs.pc)
#define PSTATE CORE(regs.pstate)
#define SCTLR ARM64_SYS_REG(3, 0, 1, 0, 0)
#define CODE 0x400000ULL
#define DATA 0x800000ULL
#define MMIO 0x10000000ULL
static const void *fault;
static size_t last_copy;
static struct kvm_vcpu_init preferred;
static __u64 test_ns;
static unsigned int wait_ns;
static void (*wait_hook)(void);

static void test_wait(unsigned int ns)
{
	assert(ns && ns <= 10000000);
	wait_ns = ns;
	if (wait_hook)
		wait_hook();
	else
		test_ns += ns;
}

__u64 sh_test_time_ns(void)
{
	return test_ns;
}
extern const __u32 sh_program_a[8], sh_program_b[8], sh_widths[10], sh_math[9];

static size_t user_copy(void *dst, const void *src, const void *user, size_t size)
{
	last_copy = size;
	if (!user)
		return size;
	if (user == fault) {
		memcpy(dst, src, size / 2);
		return size - size / 2;
	}
	memcpy(dst, src, size);
	return 0;
}
size_t copy_from_user(void *dst, const void *src, size_t size)
{
	return user_copy(dst, src, src, size);
}
size_t copy_to_user(void *dst, const void *src, size_t size)
{
	return user_copy(dst, src, dst, size);
}
static long invoke(int fd, unsigned int cmd, unsigned long arg)
{
	if (!fd)
		return sh_kvm.fops->unlocked_ioctl(NULL, cmd, arg);
	assert(fd > 0 && (size_t)fd < ARRAY_SIZE(fds) && fds[fd]);
	return fds[fd]->ops->unlocked_ioctl(fds[fd], cmd, arg);
}
static void drop(int fd)
{
	struct file *file = fds[fd];

	fds[fd] = NULL;
	fput(file);
}
static struct kvm_run *map_run(int fd)
{
	struct vm_area_struct vma = { .vm_end = PAGE_SIZE, .vm_flags = VM_SHARED | VM_MAYEXEC };
	struct file *file = fds[fd];

	assert(!file->ops->mmap(file, &vma));
	assert(vma.vm_flags == (VM_SHARED | VM_DONTEXPAND | VM_DONTDUMP));
	assert(vma.mapped);
	return vma.mapped;
}
static int one(int fd, unsigned int cmd, __u64 id, void *buf)
{
	struct kvm_one_reg reg = { .id = id, .addr = (uintptr_t)buf };

	return IO(fd, cmd, &reg);
}
static __u64 get64(int fd, __u64 id)
{
	__u64 value;

	assert(KVM_REG_SIZE(id) == 8 && !one(fd, KVM_GET_ONE_REG, id, &value));
	return value;
}
static void set64(int fd, __u64 id, __u64 value)
{
	assert(KVM_REG_SIZE(id) == 8 && !one(fd, KVM_SET_ONE_REG, id, &value));
}
static int init_cpu(int vm)
{
	int fd = IO(vm, KVM_CREATE_VCPU, 0);

	assert(fd > 0 && !IO(fd, KVM_ARM_VCPU_INIT, &preferred));
	return fd;
}

static void test_files(void)
{
	const unsigned int caps[] = { KVM_CAP_CHECK_EXTENSION_VM, KVM_CAP_ONE_REG,
		KVM_CAP_IMMEDIATE_EXIT, KVM_CAP_USER_MEMORY, KVM_CAP_READONLY_MEM,
		KVM_CAP_JOIN_MEMORY_REGIONS_WORKS, KVM_CAP_DESTROY_MEMORY_REGION_WORKS,
		KVM_CAP_INTERNAL_ERROR_DATA, KVM_CAP_IOEVENTFD, KVM_CAP_IOEVENTFD_ANY_LENGTH,
		KVM_CAP_DEVICE_CTRL, KVM_CAP_ARM_USER_IRQ, KVM_CAP_ARM_IRQ_LINE_LAYOUT_2,
		KVM_CAP_ENABLE_CAP_VM, KVM_CAP_ARM_NISV_TO_USER, KVM_CAP_VCPU_EVENTS,
		KVM_CAP_ARM_INJECT_EXT_DABT, KVM_CAP_BINARY_STATS_FD, KVM_CAP_MP_STATE, KVM_CAP_SYSTEM_EVENT_DATA, KVM_CAP_ARM_PSCI, KVM_CAP_ARM_PSCI_0_2 };
	const unsigned int missing[] = { KVM_CAP_IRQCHIP, KVM_CAP_ARM_PMU_V3, KVM_CAP_ARM_EL1_32BIT,
		KVM_CAP_ARM_SVE, KVM_CAP_ARM_INJECT_SERROR_ESR, 0xffffffff };
	struct vm_area_struct vma = { .vm_end = PAGE_SIZE, .vm_flags = VM_SHARED };
	struct kvm_vcpu_init expected = { .target = KVM_ARM_TARGET_GENERIC_V8 };
	struct file *file;
	int vm, fd;

	assert(!strcmp(sh_kvm.name, "kvm") && sh_kvm.minor == KVM_MINOR && sh_kvm.mode == 0600);
	assert(IO(0, KVM_GET_API_VERSION, 0) == 12);
	assert(IO(0, KVM_GET_STATS_FD, 0) == -ENOTTY);
	assert(IO(0, KVM_GET_VCPU_MMAP_SIZE, 0) == PAGE_SIZE);
	assert(IO(0, KVM_GET_API_VERSION, 1) == -EINVAL);
	assert(IO(0, KVM_GET_VCPU_MMAP_SIZE, 1) == -EINVAL);
	assert(IO(0, KVM_CREATE_VCPU, 0) == -ENOTTY);
	assert(IO(0, KVM_CREATE_VM, 31) == -EINVAL);
	assert(IO(0, KVM_CREATE_VM, 41) == -EINVAL);
	assert(IO(0, KVM_CREATE_VM, (1UL << 32) | 40) == -EINVAL);
	admin = false;
	assert(IO(0, KVM_CREATE_VM, 0) == -EPERM);
	admin = true;
	fail = NO_MEMORY;
	assert(IO(0, KVM_CREATE_VM, 0) == -ENOMEM);
	fail = NO_FD;
	assert(IO(0, KVM_CREATE_VM, 0) == -EMFILE && !owner.refs);
	fail = OK;
	vm = IO(0, KVM_CREATE_VM, 40);
	assert(vm > 0 && owner.refs == 1);
	for (unsigned int i = 0; i < ARRAY_SIZE(caps); i++)
		assert(IO(0, KVM_CHECK_EXTENSION, caps[i]) == 1);
	for (unsigned int i = 0; i < ARRAY_SIZE(missing); i++)
		assert(!IO(0, KVM_CHECK_EXTENSION, missing[i]));
	for (unsigned int cap = 0; cap < 512; cap++)
		assert(IO(0, KVM_CHECK_EXTENSION, cap) == IO(vm, KVM_CHECK_EXTENSION, cap));
	assert(IO(vm, KVM_CHECK_EXTENSION, KVM_CAP_ARM_VM_IPA_SIZE) == 40);
	assert(IO(vm, KVM_CHECK_EXTENSION, KVM_CAP_NR_MEMSLOTS) == SH_MEMSLOTS);
	assert(IO(vm, KVM_ARM_PREFERRED_TARGET, NULL) == -EFAULT);
	memset(&preferred, 0xaa, sizeof(preferred));
	assert(!IO(vm, KVM_ARM_PREFERRED_TARGET, &preferred));
	assert(!memcmp(&preferred, &expected, sizeof(expected)));
	assert(IO(vm, KVM_GET_API_VERSION, 0) == -ENOTTY);
	assert(IO(vm, KVM_CREATE_DEVICE, NULL) == -EFAULT);
	for (unsigned int i = 0; i <= KVM_DEV_TYPE_MAX; i++) {
		struct kvm_create_device dev = { .type = i, .fd = ~0U };

		assert(IO(vm, KVM_CREATE_DEVICE, &dev) == -ENODEV);
		dev.flags = KVM_CREATE_DEVICE_TEST;
		assert(IO(vm, KVM_CREATE_DEVICE, &dev) == -ENODEV && dev.fd == ~0U);
		dev.flags = 2;
		assert(IO(vm, KVM_CREATE_DEVICE, &dev) == -EINVAL);
	}
	assert(IO(vm, KVM_CHECK_EXTENSION, KVM_CAP_NR_VCPUS) == SH_MAX_VCPUS);
	assert(IO(vm, KVM_CHECK_EXTENSION, KVM_CAP_MAX_VCPUS) == SH_MAX_VCPUS);
	assert(IO(vm, KVM_CHECK_EXTENSION, KVM_CAP_MAX_VCPU_ID) == SH_MAX_VCPUS);
	assert(IO(vm, KVM_CREATE_VCPU, SH_MAX_VCPUS) == -EINVAL);
	fail = NO_MEMORY;
	assert(IO(vm, KVM_CREATE_VCPU, 0) == -ENOMEM);
	fail = NO_PAGE;
	assert(IO(vm, KVM_CREATE_VCPU, 0) == -ENOMEM);
	fail = NO_FD;
	assert(IO(vm, KVM_CREATE_VCPU, 0) == -EMFILE && fds[vm]->refs == 1);
	fail = OK;
	fd = init_cpu(vm);
	assert(IO(vm, KVM_CREATE_VCPU, 0) == -EEXIST);
	file = fds[fd];
	current->mm = &other;
	assert(IO(vm, KVM_CREATE_VCPU, 0) == -EIO);
	assert(IO(fd, KVM_RUN, 0) == -EIO);
	assert(file->ops->mmap(file, &vma) == -EIO);
	current->mm = &owner;
	admin = false;
	assert(IO(fd, KVM_RUN, 0) == -EPERM);
	admin = true;
	fail = INTERRUPTED;
	assert(IO(vm, KVM_CHECK_EXTENSION, 0) == -EINTR);
	assert(IO(fd, KVM_RUN, 0) == -EINTR);
	fail = OK;
	vma.vm_pgoff = 1;
	assert(file->ops->mmap(file, &vma) == -EINVAL);
	vma.vm_pgoff = 0;
	vma.vm_end *= 2;
	assert(file->ops->mmap(file, &vma) == -EINVAL);
	vma.vm_end = PAGE_SIZE;
	vma.vm_flags = VM_EXEC | VM_SHARED;
	assert(file->ops->mmap(file, &vma) == -EINVAL);
	vma.vm_flags = 0;
	assert(file->ops->mmap(file, &vma) == -EINVAL);
	/* Model the file reference the VFS holds on behalf of an mmap. */
	get_file(file);
	map_run(fd);
	drop(vm);
	assert(get64(fd, PSTATE) == 0x3c5);
	drop(fd);
	assert(owner.refs == 1);
	fput(file);
	assert(!owner.refs);
	puts("PASS ioctl routing, capabilities, allocation rollback, mmap and file lifetimes");
}

static void test_init(void)
{
	int vm = IO(0, KVM_CREATE_VM, 0);
	int fd = IO(vm, KVM_CREATE_VCPU, 0);
	struct kvm_run *run = map_run(fd);
	struct kvm_vcpu_init init = preferred;
	struct kvm_device_attr attr = { 0 };
	unsigned int attrs[] = { KVM_SET_DEVICE_ATTR, KVM_GET_DEVICE_ATTR, KVM_HAS_DEVICE_ATTR };

	run->immediate_exit = 1;
	assert(IO(fd, KVM_RUN, 1) == -EINVAL);
	assert(IO(fd, KVM_RUN, 0) == -ENOEXEC);
	assert(IO(fd, KVM_GET_REG_LIST, 0) == -ENOEXEC);
	assert(IO(fd, KVM_GET_ONE_REG, 0) == -ENOEXEC);
	assert(IO(fd, KVM_SET_ONE_REG, 0) == -ENOEXEC);
	assert(IO(fd, KVM_ARM_VCPU_INIT, 0) == -EFAULT);
	assert(IO(fd, KVM_CREATE_VM, 0) == -ENOTTY);
	for (unsigned int i = 0; i < ARRAY_SIZE(attrs); i++) {
		assert(IO(fd, attrs[i], NULL) == -EFAULT);
		assert(IO(fd, attrs[i], &attr) == -ENXIO);
	}
	for (int pass = 0; pass < 2; pass++) {
		init.target = KVM_ARM_TARGET_CORTEX_A53;
		assert(IO(fd, KVM_ARM_VCPU_INIT, &init) == -EINVAL);
		init = preferred;
		for (unsigned int bit = 0; bit < sizeof(init.features) * 8; bit++) {
			if (!pass && (bit == KVM_ARM_VCPU_POWER_OFF || bit == KVM_ARM_VCPU_PSCI_0_2))
				continue; /* exercised separately with a fresh vCPU */
			init.features[bit / 32] = 1U << (bit % 32);
			assert(IO(fd, KVM_ARM_VCPU_INIT, &init) == (bit < 7 ? -EINVAL : -ENOENT));
			init.features[bit / 32] = 0;
		}
		if (!pass)
			assert(IO(fd, KVM_RUN, 0) == -ENOEXEC);
		else
			assert(get64(fd, X(8)) == 0xaabbccdd);
		assert(!IO(fd, KVM_ARM_VCPU_INIT, &init));
		assert(get64(fd, PSTATE) == 0x3c5 && !get64(fd, PC) && !get64(fd, X(8)));
		assert(get64(fd, SCTLR) == 0xc50078);
		set64(fd, X(8), 0xaabbccdd);
	}
	assert(IO(fd, KVM_RUN, 1) == -EINVAL);
	assert(IO(fd, KVM_RUN, 0) == -EINTR);
	run->immediate_exit = 0;
	assert(IO(fd, KVM_RUN, 0) == -ENOEXEC);
	assert(IO(fd, KVM_GET_REG_LIST, 0) == -EFAULT);
	assert(IO(fd, KVM_GET_ONE_REG, 0) == -EFAULT);
	assert(IO(fd, KVM_SET_ONE_REG, 0) == -EFAULT);
	assert(one(fd, KVM_GET_ONE_REG, X(0), NULL) == -EFAULT);
	assert(one(fd, KVM_SET_ONE_REG, X(0), NULL) == -EFAULT);
	drop(fd);
	assert(IO(vm, KVM_CREATE_VCPU, 0) == -EEXIST);
	drop(vm);
	puts("PASS target, 224 feature bits before/after reset, pre-init errors, immediate_exit");
}

static void test_invalid_registers(int fd)
{
	__u64 invalid[] = {
		X(0) ^ (1ULL << 60), X(1) | (1ULL << 45), X(2) | (1ULL << 29),
		X(3) + 1, X(4) ^ KVM_REG_SIZE_U64 ^ KVM_REG_SIZE_U32,
		CORE(fp_regs.vregs[0]), CORE(fp_regs.fpsr), CORE(spsr[4]) + 2,
		CORE(fp_regs.fpcr) + 0xffff, KVM_REG_ARM_FW_REG(1),
		ARM64_SYS_REG(3, 0, 0, 8, 7), SCTLR ^ KVM_REG_SIZE_U64 ^ KVM_REG_SIZE_U32,
		0x6030000000128012ULL, 0x6030000000128084ULL, 0x603000000012809cULL,
		0, ~0ULL,
	};
	__u64 data[2] = { 1, 2 };
	int ret;

	for (unsigned int i = 0; i < ARRAY_SIZE(invalid); i++) {
		ret = one(fd, KVM_GET_ONE_REG, invalid[i], data);
		assert((ret == -EINVAL || ret == -ENOENT) && data[0] == 1 && data[1] == 2);
		assert(one(fd, KVM_SET_ONE_REG, invalid[i], data) == ret);
	}
	for (__u64 mode = 0; mode < 32; mode++) {
		int expected = mode == 0 || mode == 4 || mode == 5 ? 0 : -EINVAL;
		__u64 old = get64(fd, PSTATE);

		assert(one(fd, KVM_SET_ONE_REG, PSTATE, &mode) == expected);
		assert(get64(fd, PSTATE) == (expected ? old : mode));
	}
	set64(fd, X(4), 0xabcdef0012345678);
	fault = data;
	assert(one(fd, KVM_SET_ONE_REG, X(4), data) == -EFAULT);
	fault = NULL;
	assert(get64(fd, X(4)) == 0xabcdef0012345678);
}

static void test_registers(void)
{
	int vm = IO(0, KVM_CREATE_VM, 0), fd = init_cpu(vm);
	int vm2 = IO(0, KVM_CREATE_VM, 0), fd2 = init_cpu(vm2);
	struct kvm_reg_list *list;
	struct kvm_reg_list probe = { 0 };
	const __u64 sys_ids[] = { ARM64_SYS_REG(3, 2, 0, 0, 0), ARM64_SYS_REG(2, 0, 0, 2, 2),
		ARM64_SYS_REG(2, 0, 1, 0, 4), ARM64_SYS_REG(2, 0, 1, 3, 4),
		KVM_REG_ARM_TIMER_CTL, KVM_REG_ARM_TIMER_CNT, KVM_REG_ARM_TIMER_CVAL,
		KVM_REG_ARM_PTIMER_CTL, KVM_REG_ARM_PTIMER_CNT, KVM_REG_ARM_PTIMER_CVAL };
	unsigned int core = 0, fixed = 0, vectors = 0, words = 0;
	__u64 initial[192][2], written[192][2];
	struct sh_cpu *cpu = ((struct sh_vcpu_file *)fds[fd]->private_data)->cpu;

	assert(IO(fd, KVM_GET_REG_LIST, &probe) == -E2BIG && probe.n == 165);
	assert(probe.n <= ARRAY_SIZE(initial));
	list = calloc(1, sizeof(*list) + (probe.n + 1) * sizeof(*list->reg));
	assert(list);
	list->n = probe.n - 1;
	list->reg[0] = 42;
	assert(IO(fd, KVM_GET_REG_LIST, list) == -E2BIG);
	assert(list->n == probe.n && list->reg[0] == 42);
	fault = list->reg;
	assert(IO(fd, KVM_GET_REG_LIST, list) == -EFAULT);
	fault = NULL;
	list->n = ~0ULL;
	list->reg[probe.n] = 42;
	assert(!IO(fd, KVM_GET_REG_LIST, list));
	assert(list->n == probe.n && list->reg[probe.n] == 42);
	for (unsigned int i = 0; i < list->n; i++) {
		__u64 id = list->reg[i];
		unsigned int size = KVM_REG_SIZE(id);
		__u64 buf[3] = { 0, 0, 0 };
		int ret;

		assert((id & KVM_REG_ARCH_MASK) == KVM_REG_ARM64);
		assert(size == 4 || size == 8 || size == 16);
		for (unsigned int j = 0; j < i; j++)
			assert(list->reg[j] != id);
		if ((id & KVM_REG_ARM_COPROC_MASK) == KVM_REG_ARM_CORE) {
			assert(!(((id & 0xffff) * sizeof(__u32)) % size));
			core++;
			vectors += size == 16;
			words += size == 4;
		} else {
			assert(((id & KVM_REG_ARM_COPROC_MASK) == KVM_REG_ARM64_SYSREG ||
				id == KVM_REG_ARM_PSCI_VERSION) && size == 8);
		}
		memset(buf, 0xa5, sizeof(buf));
		assert(!one(fd, KVM_GET_ONE_REG, id, buf) && last_copy == size);
		for (unsigned int j = size; j < sizeof(buf); j++)
			assert(((unsigned char *)buf)[j] == 0xa5);
		memcpy(initial[i], buf, size);
		if ((id & KVM_REG_ARM_COPROC_MASK) == KVM_REG_ARM_CORE) {
			__u64 reset[2] = { id == PSTATE ? 0x3c5 : 0, 0 };

			assert(!memcmp(initial[i], reset, size));
		}
		assert(!one(fd, KVM_SET_ONE_REG, id, initial[i]) && last_copy == size);
		written[i][0] = id == PSTATE ? 0x3c4 : 0x1234567800001000ULL + i;
		written[i][1] = 0xfedcba9876543210ULL - i;
		/* Both counters precede their future compare values in the list.
		 * ISTATUS changes with the comparison and is never writable.
		 */
		if (id == KVM_REG_ARM_TIMER_CTL || id == KVM_REG_ARM_PTIMER_CTL)
			written[i][0] = id == KVM_REG_ARM_TIMER_CTL ? 1 : 2;
		ret = one(fd, KVM_SET_ONE_REG, id, written[i]);
		if (id >= ARM64_SYS_REG(3, 0, 0, 1, 0) && id <= ARM64_SYS_REG(3, 0, 0, 3, 7)) {
			assert(!ret && !initial[i][0]);
			written[i][0] = 0;
			fixed++;
		} else if (ret) {
			assert(ret == -EINVAL && size == 8);
			memcpy(written[i], initial[i], size);
			fixed++;
		}
	}
	assert(core == 75 && vectors == 32 && words == 2 && fixed == 62);
	/* A second pass catches aliases between different registers or VMs. */
	for (unsigned int i = 0; i < list->n; i++) {
		__u64 id = list->reg[i], data[2];

		assert(!one(fd, KVM_GET_ONE_REG, id, data));
		assert(!memcmp(data, written[i], KVM_REG_SIZE(id)));
		assert(!one(fd2, KVM_GET_ONE_REG, id, data));
		assert(!memcmp(data, initial[i], KVM_REG_SIZE(id)));
	}
	for (unsigned int i = 0; i < ARRAY_SIZE(sys_ids); i++)
		set64(fd, sys_ids[i], 101 + i);
	assert(cpu->sys.csselr == 101 && cpu->sys.mdscr == 102);
	assert(cpu->sys.oslar == 103 && cpu->sys.osdlr == 104);
	assert(get64(fd, KVM_REG_ARM_TIMER_CTL) == 1 && get64(fd, KVM_REG_ARM_TIMER_CNT) == 106);
	assert(get64(fd, KVM_REG_ARM_TIMER_CVAL) == 107);
	assert(get64(fd, KVM_REG_ARM_PTIMER_CTL) == 0 && get64(fd, KVM_REG_ARM_PTIMER_CNT) == 109);
	assert(get64(fd, KVM_REG_ARM_PTIMER_CVAL) == 110);
	assert(get64(fd, ARM64_SYS_REG(3, 0, 0, 0, 0)) == 0x410fd083);
	assert(get64(fd, ARM64_SYS_REG(3, 3, 14, 0, 0)) == 24000000);
	test_invalid_registers(fd);
	assert(!IO(fd, KVM_ARM_VCPU_INIT, &preferred));
	for (unsigned int i = 0; i < list->n; i++) {
		__u64 id = list->reg[i], data[2];

		assert(!one(fd, KVM_GET_ONE_REG, id, data));
		if (id == KVM_REG_ARM_TIMER_CNT || id == KVM_REG_ARM_PTIMER_CNT)
			assert(data[0] == (id == KVM_REG_ARM_TIMER_CNT ? 106 : 109));
		else
			assert(!memcmp(data, initial[i], KVM_REG_SIZE(id)));
	}
	printf("PASS %llu distinct registers (%u core, %u invariant), widths, reset, isolation\n",
	       (unsigned long long)list->n, core, fixed);
	free(list);
	drop(fd);
	drop(fd2);
	drop(vm);
	drop(vm2);
}

/* Android malloc can return tagged addresses. Real user memory slots require
 * an untagged address. Align anonymous mappings for all simulated granules.
 */
static void *new_ram(size_t pages)
{
	size_t len = pages * PAGE_SIZE;
	size_t extra = PAGE_SIZE > getauxval(AT_PAGESZ) ? PAGE_SIZE : 0;
	unsigned char *ptr = mmap(NULL, len + extra, PROT_READ | PROT_WRITE,
				  MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	size_t prefix;

	assert(ptr != MAP_FAILED && !((uintptr_t)ptr >> 56));
	prefix = -(uintptr_t)ptr & (PAGE_SIZE - 1);
	assert(prefix <= extra);
	if (prefix)
		assert(!munmap(ptr, prefix));
	if (extra > prefix)
		assert(!munmap(ptr + prefix + len, extra - prefix));
	return ptr + prefix;
}
static int region(int vm, unsigned int slot, __u64 base, void *ptr, __u64 size, __u32 flags)
{
	struct kvm_userspace_memory_region mem = { .slot = slot, .flags = flags,
		.guest_phys_addr = base, .memory_size = size, .userspace_addr = (uintptr_t)ptr };

	return IO(vm, KVM_SET_USER_MEMORY_REGION, &mem);
}
static void test_slots(void)
{
	int vm = IO(0, KVM_CREATE_VM, 32), fd = init_cpu(vm);
	unsigned char *ram = new_ram(4);
	__u64 high = 1ULL << 32;
	struct kvm_run *run = map_run(fd);

	assert(IO(vm, KVM_SET_USER_MEMORY_REGION, 0) == -EFAULT);
	assert(region(vm, 0, CODE, ram, 0, 0) == -EINVAL);
	assert(region(vm, 0, CODE + 1, ram, PAGE_SIZE, 0) == -EINVAL);
	assert(region(vm, 0, CODE, ram + 1, PAGE_SIZE, 0) == -EINVAL);
	assert(region(vm, 0, CODE, ram, PAGE_SIZE - 1, 0) == -EINVAL);
	assert(region(vm, SH_MEMSLOTS, CODE, ram, PAGE_SIZE, 0) == -EINVAL);
	assert(region(vm, 1U << 16, CODE, ram, PAGE_SIZE, 0) == -EINVAL);
	assert(!region(vm, 0, CODE, ram, PAGE_SIZE, KVM_MEM_LOG_DIRTY_PAGES));
	assert(!region(vm, 0, CODE, ram, 0, 0));
	assert(region(vm, 0, CODE, ram, PAGE_SIZE, 1U << 31) == -EINVAL);
	assert(region(vm, 0, CODE, (void *)((uintptr_t)ram | 1ULL << 60), PAGE_SIZE, 0) == -EINVAL);
	assert(region(vm, 0, high, ram, PAGE_SIZE, 0) == -EINVAL);
	assert(region(vm, 0, high - PAGE_SIZE, ram, PAGE_SIZE * 2, 0) == -EINVAL);
	assert(region(vm, 0, (__u64)-PAGE_SIZE, ram, PAGE_SIZE * 2, 0) == -EINVAL);
	assert(region(vm, 0, CODE, (void *)-PAGE_SIZE, PAGE_SIZE * 2, 0) == -EINVAL);
	assert(!region(vm, 0, high - PAGE_SIZE, ram, PAGE_SIZE, 0));
	assert(!region(vm, 0, CODE, ram, PAGE_SIZE, 0));
	assert(!region(vm, 0, CODE, ram, PAGE_SIZE, 0));
	assert(region(vm, 0, CODE, ram, 2 * PAGE_SIZE, 0) == -EINVAL);
	assert(region(vm, 0, CODE, ram, PAGE_SIZE, KVM_MEM_READONLY) == -EINVAL);
	assert(region(vm, 0, CODE, ram + PAGE_SIZE, PAGE_SIZE, 0) == -EINVAL);
	assert(region(vm, 1, CODE - PAGE_SIZE, ram, 3 * PAGE_SIZE, 0) == -EEXIST);
	assert(!region(vm, 1, CODE + PAGE_SIZE, ram + PAGE_SIZE, PAGE_SIZE, 0));
	assert(region(vm, 0, CODE + PAGE_SIZE, ram, PAGE_SIZE, 0) == -EEXIST);
	/* The failed move must not change slot 0, and RAM faults are not MMIO. */
	set64(fd, PC, CODE);
	fault = ram;
	assert(IO(fd, KVM_RUN, 0) == -EFAULT && !get64(fd, X(0)));
	fault = NULL;
	assert(!IO(fd, KVM_RUN, 0) && run->exit_reason == KVM_EXIT_INTERNAL_ERROR);
	assert(run->internal.suberror == KVM_INTERNAL_ERROR_EMULATION && run->internal.ndata == 3);
	assert(!region(vm, 0, 0, NULL, 0, 0));
	assert(IO(fd, KVM_RUN, 0) == -ENOEXEC);
	assert(!region(vm, 0, CODE, ram, PAGE_SIZE, 0));
	assert(!region(vm, 0, DATA, ram, PAGE_SIZE, 0));
	assert(IO(fd, KVM_RUN, 0) == -ENOEXEC);
	set64(fd, PC, DATA);
	assert(!IO(fd, KVM_RUN, 0) && run->exit_reason == KVM_EXIT_INTERNAL_ERROR);
	for (unsigned int i = 2; i < SH_MEMSLOTS; i++)
		assert(!region(vm, i, DATA + i * PAGE_SIZE, ram, PAGE_SIZE, 0));
	for (unsigned int i = 0; i < SH_MEMSLOTS; i++)
		assert(!region(vm, i, 0, NULL, 0, 0));
	drop(fd);
	drop(vm);
	assert(!munmap(ram, 4 * PAGE_SIZE));
	puts("PASS memory slot bounds, overlap, adjacent ranges, move/delete and RAM faults");
}

static void check_mmio(const struct kvm_run *run, bool write, unsigned int size,
		       __u64 address, __u64 value)
{
	__u64 data;

	assert(run->exit_reason == KVM_EXIT_MMIO && run->mmio.is_write == write);
	assert(run->mmio.len == size && run->mmio.phys_addr == address);
	memcpy(&data, run->mmio.data, sizeof(data));
	assert(data == value);
}
static void test_programs(void)
{
	int vm = IO(0, KVM_CREATE_VM, 0), fd = init_cpu(vm);
	struct kvm_run *run = map_run(fd);
	unsigned char *code = new_ram(1);
	__u32 *data = new_ram(1);

	assert(!region(vm, 0, CODE, code, PAGE_SIZE, 0));
	assert(!region(vm, 1, DATA, data, PAGE_SIZE, 0));
	/* Write the assembled bytes after registration to check live RAM. */
	memcpy(code, sh_program_a, sizeof(sh_program_a));
	memcpy(code + 128, sh_program_b, sizeof(sh_program_b));
	for (unsigned int i = 0; i < 2; i++) {
		__u64 pc = CODE + i * 128;
		__u32 initial = i ? 42 : 5;
		__u32 expected = i ? initial - 2 : initial + 7;
		__u32 reply = i ? 0x5678 : 0x1234;

		assert(!IO(fd, KVM_ARM_VCPU_INIT, &preferred));
		set64(fd, PC, pc);
		set64(fd, X(0), initial);
		set64(fd, X(1), MMIO);
		set64(fd, X(2), ~0ULL);
		set64(fd, X(3), DATA);
		assert(!IO(fd, KVM_RUN, 0));
		check_mmio(run, true, 4, MMIO + 4, expected);
		assert(get64(fd, PC) == pc + 4 && get64(fd, X(0)) == expected);
		assert(!IO(fd, KVM_RUN, 0));
		check_mmio(run, false, 4, MMIO + 8, 0);
		assert(get64(fd, PC) == pc + 8 && get64(fd, X(2)) == ~0ULL);
		memset(run->mmio.data, 0xff, 8);
		memcpy(run->mmio.data, &reply, sizeof(reply));
		/* Shared metadata is not authoritative on reentry. */
		run->mmio.len = 0xffffffff;
		run->mmio.phys_addr = DATA;
		run->mmio.is_write = 1;
		run->exit_reason = KVM_EXIT_UNKNOWN;
		run->immediate_exit = 1;
		assert(IO(fd, KVM_RUN, 1) == -EINVAL && get64(fd, PC) == pc + 8);
		assert(IO(fd, KVM_RUN, 0) == -EINTR);
		assert(get64(fd, PC) == pc + 12 && get64(fd, X(2)) == reply);
		memset(run->mmio.data, 0xaa, 8);
		assert(IO(fd, KVM_RUN, 0) == -EINTR);
		assert(get64(fd, PC) == pc + 12 && get64(fd, X(2)) == reply);
		run->immediate_exit = 0;
		assert(!IO(fd, KVM_RUN, 0));
		check_mmio(run, true, 4, MMIO + 12, reply + 1);
		assert(data[1] == reply + 1 && get64(fd, X(4)) == reply + 1);
		assert(!IO(fd, KVM_RUN, 0));
		assert(run->exit_reason == KVM_EXIT_INTERNAL_ERROR);
		assert(run->internal.suberror == KVM_INTERNAL_ERROR_EMULATION);
		assert(run->internal.ndata == 3 && get64(fd, PC) == pc + 28);
		printf("PASS entry %#llx, w0=%u -> MMIO write %u, reply %#x -> RAM and MMIO %#x\n",
		       (unsigned long long)pc, initial, expected, reply, data[1]);
	}
	drop(fd);
	drop(vm);
	assert(!munmap(code, 1 * PAGE_SIZE));
	assert(!munmap(data, 1 * PAGE_SIZE));
}

static void test_widths(void)
{
	int vm = IO(0, KVM_CREATE_VM, 0), fd = init_cpu(vm);
	struct kvm_run *run = map_run(fd);
	__u32 *ram = new_ram(1);
	const __u64 value = 0xabcd98761235ef89ULL, reply = ~value;

	assert(!region(vm, 2, CODE, ram, PAGE_SIZE, 0));
	memcpy(ram, sh_widths, sizeof(sh_widths));
	set64(fd, PC, CODE);
	set64(fd, X(0), value);
	set64(fd, X(1), MMIO);
	for (unsigned int i = 0; i < 5; i++) {
		unsigned int size = i == 4 ? 8 : 1U << i;
		__u64 mask = ~0ULL >> (64 - size * 8);

		assert(!IO(fd, KVM_RUN, 0));
		check_mmio(run, true, size, MMIO, i == 4 ? 0 : value & mask);
		run->immediate_exit = 1;
		assert(IO(fd, KVM_RUN, 0) == -EINTR && get64(fd, PC) == CODE + i * 8 + 4);
		run->immediate_exit = 0;
		assert(!IO(fd, KVM_RUN, 0));
		check_mmio(run, false, size, MMIO, 0);
		memcpy(run->mmio.data, &reply, 8);
		run->immediate_exit = 1;
		assert(IO(fd, KVM_RUN, 0) == -EINTR && get64(fd, PC) == CODE + (i + 1) * 8);
		assert(get64(fd, X(2)) == (reply & mask));
		run->immediate_exit = 0;
	}
	/* Reset must discard a pending read, even if the run page is stale. */
	set64(fd, PC, CODE + 4);
	assert(!IO(fd, KVM_RUN, 0));
	check_mmio(run, false, 1, MMIO, 0);
	run->mmio.data[0] = 93;
	assert(!IO(fd, KVM_ARM_VCPU_INIT, &preferred));
	run->immediate_exit = 1;
	assert(IO(fd, KVM_RUN, 0) == -EINTR);
	assert(!get64(fd, PC) && !get64(fd, X(2)));
	drop(fd);
	drop(vm);
	assert(!munmap(ram, 1 * PAGE_SIZE));
	puts("PASS 1/2/4/8-byte MMIO, zero register, pending completion and reset");
}

static void test_virtual_id(void)
{
	const __u64 mmfr = ARM64_SYS_REG(3, 0, 0, 7, 0), vbar = ARM64_SYS_REG(3, 0, 12, 0, 0);
	const __u32 unknown[] = { 0xd538ffe9, 0xd518ffe9 }; /* MRS/MSR S3_0_C15_C15_7 */
	int vm = IO(0, KVM_CREATE_VM, 0), fd = init_cpu(vm);
	__u32 *code = new_ram(1);
	__u64 old = 2;

	assert(!region(vm, 0, CODE, code, PAGE_SIZE, 0));
	assert(get64(fd, mmfr) == 0x0f000002);
	assert(one(fd, KVM_SET_ONE_REG, mmfr, &old) == -EINVAL);
	code[0] = 0xd5380709; /* MRS X9, ID_AA64MMFR0_EL1 */
	code[0x200 / 4] = 0xd503207f; /* WFI at the EL1h synchronous vector */
	for (unsigned int i = 0; i < ARRAY_SIZE(unknown); i++) {
		assert(!IO(fd, KVM_ARM_VCPU_INIT, &preferred));
		code[1] = unknown[i];
		set64(fd, PC, CODE);
		set64(fd, vbar, CODE);
		assert(IO(fd, KVM_RUN, 0) == -EAGAIN && get64(fd, PC) == CODE + 0x204);
		assert(get64(fd, X(9)) == 0x0f000002 && get64(fd, mmfr) == get64(fd, X(9)));
		assert(get64(fd, CORE(elr_el1)) == CODE + 4);
		assert(get64(fd, ARM64_SYS_REG(3, 0, 5, 2, 0)) == 1U << 25);
	}
	drop(fd);
	drop(vm);
	assert(!munmap(code, PAGE_SIZE));
	puts("PASS MMFR0 4 KiB only, MRS/ONE_REG and guest UNDEF for absent sysreg reads and writes");
}

static void test_ctr_access(void)
{
	int vm = IO(0, KVM_CREATE_VM, 0), fd = init_cpu(vm);
	__u32 *code = new_ram(1);

	map_run(fd);
	code[0] = 0xd53b0021; /* MRS X1, CTR_EL0 */
	code[1] = 0xd4000001; /* SVC #0 */
	code[0x400 / 4] = 0xd503207f; /* WFI at the guest EL0 vector */
	assert(!region(vm, 0, CODE, code, PAGE_SIZE, 0));
	for (unsigned int uct = 0; uct <= 1; ++uct) {
		assert(!IO(fd, KVM_ARM_VCPU_INIT, &preferred));
		set64(fd, ARM64_SYS_REG(3, 0, 12, 0, 0), CODE);
		set64(fd, SCTLR, 0xc50078 | (uct << 15));
		set64(fd, PSTATE, 0);
		set64(fd, PC, CODE);
		set64(fd, X(1), 0x57);
		assert(IO(fd, KVM_RUN, 0) == -EAGAIN && get64(fd, PC) == CODE + 0x404);
		assert(get64(fd, CORE(elr_el1)) == CODE + (uct ? 8 : 0));
		assert(get64(fd, ARM64_SYS_REG(3, 0, 5, 2, 0)) == (uct ? 0x56000000 : 0x6232c021));
		assert(get64(fd, X(1)) == (uct ? get64(fd, ARM64_SYS_REG(3, 3, 0, 0, 1)) : 0x57));
	}
	drop(fd);
	drop(vm);
	assert(!munmap(code, PAGE_SIZE));
	puts("PASS CTR_EL0 reads obey UCT and preserve ELR, Rt and SYS64 ISS on trap");
}

static void test_base_hints(void)
{
	static const unsigned int hints[] = { 8, 10, 12, 14, 24, 25, 26, 27, 28, 29, 30, 31, 40 };
	int vm = IO(0, KVM_CREATE_VM, 0), fd = init_cpu(vm);
	struct kvm_run *run = map_run(fd);
	__u32 *code = new_ram(1);

	assert(!get64(fd, ARM64_SYS_REG(3, 0, 0, 6, 1))); /* ISAR1 */
	assert(!get64(fd, ARM64_SYS_REG(3, 0, 0, 6, 2))); /* ISAR2 */
	for (unsigned int i = 0; i < ARRAY_SIZE(hints); ++i)
		code[i] = 0xd503201f | (hints[i] << 5);
	code[ARRAY_SIZE(hints)] = 0xd503213f; /* HINT #9, outside these groups */
	assert(!region(vm, 0, CODE, code, PAGE_SIZE, 0));
	for (unsigned int mode = 0; mode <= 5; mode += 5) {
		__u64 sp = mode ? CORE(sp_el1) : CORE(regs.sp);

		assert(!IO(fd, KVM_ARM_VCPU_INIT, &preferred));
		set64(fd, PC, CODE);
		set64(fd, PSTATE, mode | 0x60000000);
		set64(fd, sp, DATA);
		set64(fd, X(16), 0x41);
		set64(fd, X(17), 17);
		set64(fd, X(30), CODE + 4);
		assert(!IO(fd, KVM_RUN, 0) && run->exit_reason == KVM_EXIT_INTERNAL_ERROR);
		assert(get64(fd, PC) == CODE + 4 * ARRAY_SIZE(hints));
		assert(get64(fd, X(16)) == 0x41 && get64(fd, X(17)) == 17);
		assert(get64(fd, X(30)) == CODE + 4 && get64(fd, sp) == DATA);
		assert(get64(fd, PSTATE) == (mode | 0x60000000));
	}
	drop(fd);
	drop(vm);
	assert(!munmap(code, PAGE_SIZE));
	puts("PASS base vCPU HINT groups, EL0/EL1h, GPRs, SP, NZCV and instruction bounds");
}

static void test_run_edges(void)
{
	int vm = IO(0, KVM_CREATE_VM, 0), fd = init_cpu(vm);
	struct kvm_run *run = map_run(fd);
	__u32 *ram = new_ram(2);
	__u32 invalid[] = { 0x52c00000, 0xb1800001, 0x3d000000, 0xb9c00000, 0xd61f03c1 };

	assert(!region(vm, 0, CODE, ram, PAGE_SIZE * 2, 0));
	memcpy(ram, sh_math, sizeof(sh_math));
	for (__u64 mode = 0; mode <= 5; mode += mode ? 1 : 4) {
		__u64 sp = mode == 5 ? CORE(sp_el1) : CORE(regs.sp);

		assert(!IO(fd, KVM_ARM_VCPU_INIT, &preferred));
		set64(fd, PC, CODE);
		set64(fd, PSTATE, mode);
		set64(fd, sp, CODE + PAGE_SIZE);
		set64(fd, X(1), MMIO);
		assert(!IO(fd, KVM_RUN, 0));
		check_mmio(run, true, 8, MMIO, 0x4321000000001000ULL);
		assert(get64(fd, sp) == CODE + PAGE_SIZE);
		assert(get64(fd, X(0)) == 0x12340000 && get64(fd, X(4)) == 0x4321000000001000ULL);
	}
	assert(!IO(fd, KVM_ARM_VCPU_INIT, &preferred));
	set64(fd, PC, CODE + 2);
	assert(IO(fd, KVM_RUN, 0) == -ENOEXEC);
	set64(fd, PC, CODE);
	set64(fd, SCTLR, 1);
	assert(IO(fd, KVM_RUN, 0) == -EOPNOTSUPP);
	set64(fd, SCTLR, 1 << 25);
	assert(IO(fd, KVM_RUN, 0) == -EOPNOTSUPP);
	set64(fd, SCTLR, 0);
	for (unsigned int i = 0; i < ARRAY_SIZE(invalid); i++) {
		ram[0] = invalid[i];
		memset(&run->internal, 0xaa, sizeof(run->internal));
		assert(!IO(fd, KVM_RUN, 0) && run->exit_reason == KVM_EXIT_INTERNAL_ERROR);
		assert(run->internal.ndata == 3 && run->internal.data[0] ==
		       KVM_INTERNAL_ERROR_EMULATION_FLAG_INSTRUCTION_BYTES);
		assert(run->emulation_failure.insn_size == 4);
		assert(!memcmp(run->emulation_failure.insn_bytes, &invalid[i], 4));
		for (size_t j = 4; j < sizeof(run->emulation_failure.insn_bytes); j++)
			assert(!run->emulation_failure.insn_bytes[j]);
		for (size_t j = 3; j < ARRAY_SIZE(run->internal.data); j++)
			assert(!run->internal.data[j]);
		assert(get64(fd, PC) == CODE);
	}
	ram[0] = sh_widths[7];
	set64(fd, X(1), MMIO + 1);
	assert(!IO(fd, KVM_RUN, 0) && run->exit_reason == KVM_EXIT_INTERNAL_ERROR);
	set64(fd, X(1), 1ULL << 40);
	assert(IO(fd, KVM_RUN, 0) == -EFAULT);
	set64(fd, X(1), CODE + PAGE_SIZE);
	set64(fd, X(2), 0xaabbcc);
	fault = (unsigned char *)ram + PAGE_SIZE;
	assert(IO(fd, KVM_RUN, 0) == -EFAULT && get64(fd, X(2)) == 0xaabbcc);
	fault = NULL;
	for (unsigned int i = 0; i < 1024; i++)
		ram[i] = 0xd503201f;
	ram[1024] = sh_widths[4];
	set64(fd, X(1), MMIO);
	assert(IO(fd, KVM_RUN, 0) == -EAGAIN && get64(fd, PC) == CODE + 4096);
	assert(!IO(fd, KVM_RUN, 0));
	check_mmio(run, true, 4, MMIO, 0);
	drop(fd);
	drop(vm);
	assert(!munmap(ram, 2 * PAGE_SIZE));
	puts("PASS SP selection, MOVZ, ADD/SUB, unsupported modes/opcodes, faults and budget");
}

static void test_join(void)
{
	extern const __u32 sh_proto_reply[1];
	int vm = IO(0, KVM_CREATE_VM, 0), fd = init_cpu(vm);
	struct kvm_run *run = map_run(fd);
	__u32 *ram = new_ram(2);
	__u32 *code = ram + PAGE_SIZE / 4 - 1;
	__u64 *data = (__u64 *)((char *)ram + PAGE_SIZE + 16);

	code[0] = sh_widths[7]; /* ldr x2, [x1] at end of first page */
	code[1] = sh_proto_reply[0]; /* str x0, [x6] at start of next page */
	for (unsigned int round = 0; round < 3; round++) {
		if (round == 1) {
			assert(!region(vm, 0, CODE, ram, 2 * PAGE_SIZE, 0));
		} else {
			assert(!region(vm, 0, CODE, ram, PAGE_SIZE, 0));
			assert(!region(vm, 1, CODE + PAGE_SIZE, (char *)ram + PAGE_SIZE, PAGE_SIZE, 0));
		}
		*data = 0x1122334455667788ULL + round;
		set64(fd, X(1), CODE + PAGE_SIZE + 16);
		set64(fd, X(6), MMIO);
		set64(fd, PC, CODE + PAGE_SIZE - 4);
		assert(!IO(fd, KVM_RUN, 0));
		check_mmio(run, true, 8, MMIO, 0);
		assert(get64(fd, X(2)) == *data);
		run->immediate_exit = 1;
		assert(IO(fd, KVM_RUN, 0) == -EINTR);
		run->immediate_exit = 0;
		assert(!region(vm, 0, 0, NULL, 0, 0));
		if (round != 1)
			assert(!region(vm, 1, 0, NULL, 0, 0));
		set64(fd, PC, CODE + PAGE_SIZE - 4);
		assert(IO(fd, KVM_RUN, 0) == -ENOEXEC);
	}
	drop(fd);
	drop(vm);
	assert(!munmap(ram, 2 * PAGE_SIZE));
	puts("PASS adjacent slots -> joined slot -> split slots, cross-boundary fetch and data");
}

static void test_readonly(void)
{
	int vm = IO(0, KVM_CREATE_VM, 0), fd = init_cpu(vm);
	struct kvm_run *run = map_run(fd);
	__u32 *code = new_ram(1);
	__u64 *ro = new_ram(1);

	code[0] = sh_widths[6]; /* str x0, [x1] */
	code[1] = sh_widths[7]; /* ldr x2, [x1] */
	code[2] = sh_math[8];   /* str x4, [x1] */
	*ro = 0xbeef;
	assert(!region(vm, 0, CODE, code, PAGE_SIZE, KVM_MEM_READONLY));
	assert(!region(vm, 1, DATA, ro, PAGE_SIZE, KVM_MEM_READONLY));
	set64(fd, PC, CODE);
	set64(fd, X(0), 42);
	set64(fd, X(1), DATA);
	assert(!IO(fd, KVM_RUN, 0));
	check_mmio(run, true, 8, DATA, 42);
	assert(*ro == 0xbeef);
	assert(!IO(fd, KVM_RUN, 0));
	check_mmio(run, true, 8, DATA, 0);
	assert(get64(fd, X(2)) == 0xbeef && *ro == 0xbeef);
	drop(fd);
	drop(vm);
	assert(!munmap(code, 1 * PAGE_SIZE));
	assert(!munmap(ro, 1 * PAGE_SIZE));
	puts("PASS read-only slots, writes exit as MMIO and reads see unchanged memory");
}

static void test_proto(void)
{
	extern const __u32 sh_proto[12], sh_proto_reply[1], sh_proto_native[2];
	const __u64 tpidr = ARM64_SYS_REG(3, 3, 13, 0, 2);
	const __u64 result[] = { 84, 1047, 1089, 1132 };
	const __u64 state[] = { 5, 47, 89, 132 };
	int vm = IO(0, KVM_CREATE_VM, 0), fd = init_cpu(vm);
	struct kvm_run *run = map_run(fd);
	__u32 *ram = new_ram(2);
	__u64 stack = CODE + PAGE_SIZE * 2;
	__u64 data = 1000;

	memcpy(ram, sh_proto, sizeof(sh_proto));
	memcpy(ram + 16, sh_proto_reply, sizeof(sh_proto_reply));
	memcpy(ram + 32, sh_proto_native, sizeof(sh_proto_native));
	memcpy(ram + 1024, &data, sizeof(data));
	assert(!region(vm, 0, CODE, ram, 2 * PAGE_SIZE, 0));
	set64(fd, CORE(sp_el1), stack);
	set64(fd, X(29), 0xabcdef);
	set64(fd, X(30), CODE + 64);
	set64(fd, X(6), MMIO);
	set64(fd, tpidr, 5);
	for (unsigned int i = 0; i < ARRAY_SIZE(result); i++) {
		if (i == 3)
			ram[2] = 0xd2800560; /* movz x0, #43 */
		set64(fd, PC, i ? CODE : CODE + 128);
		assert(!IO(fd, KVM_RUN, 0));
		check_mmio(run, true, 8, MMIO, result[i]);
		assert(get64(fd, PC) == CODE + 64 && get64(fd, X(0)) == result[i]);
		assert(get64(fd, X(29)) == 0xabcdef && get64(fd, X(30)) == CODE + 64);
		assert(get64(fd, CORE(sp_el1)) == stack && get64(fd, tpidr) == state[i]);
		if (i)
			assert(get64(fd, X(2)) == CODE + 4096 && get64(fd, X(3)) == data);
		run->immediate_exit = 1;
		assert(IO(fd, KVM_RUN, 0) == -EINTR && get64(fd, PC) == CODE + 68);
		run->immediate_exit = 0;
	}
	drop(fd);
	drop(vm);
	assert(!munmap(ram, 2 * PAGE_SIZE));
	puts("PASS Sparse-Henge prototype words, X0 = 84/1047/1089/1132, TPIDR_EL0 = 5/47/89/132");
}

static void test_el1mmio(void)
{
	extern const __u32 sh_mmio[12], sh_proto_reply[1];
	const __u64 vbar = ARM64_SYS_REG(3, 0, 12, 0, 0);
	const __u64 hole = MMIO + 0x1000;
	int vm = IO(0, KVM_CREATE_VM, 0), fd = init_cpu(vm);
	struct kvm_run *run = map_run(fd);
	__u32 *ram = new_ram(1);
	__u64 *data = new_ram(1);

	memcpy(ram, sh_mmio, sizeof(sh_mmio));
	memcpy(ram + 16, sh_proto_reply, sizeof(sh_proto_reply));
	data[0] = CODE + 0x2000;
	data[1] = MMIO;
	data[7] = hole;
	assert(!region(vm, 0, CODE, ram, PAGE_SIZE, KVM_MEM_READONLY));
	assert(!region(vm, 1, DATA, data, PAGE_SIZE, 0));
	set64(fd, X(5), DATA);
	set64(fd, X(30), CODE + 64);
	for (unsigned int i = 0; i < 2; i++) {
		__u32 reply = i ? 0xabcd : 0x5678;
		__u64 second = i ? 0x1234567876543210ULL : 0x33;

		set64(fd, PC, CODE);
		assert(!IO(fd, KVM_RUN, 0));
		check_mmio(run, true, 4, MMIO, 0x5678);
		assert(get64(fd, PC) == CODE + 16 && get64(fd, vbar) == data[0]);
		assert(!IO(fd, KVM_RUN, 0));
		check_mmio(run, false, 4, MMIO, 0);
		memcpy(run->mmio.data, &reply, sizeof(reply));
		assert(!IO(fd, KVM_RUN, 0));
		check_mmio(run, false, 8, hole, 0);
		assert(data[2] == reply && get64(fd, X(3)) == reply);
		memcpy(run->mmio.data, &second, sizeof(second));
		assert(!IO(fd, KVM_RUN, 0));
		check_mmio(run, true, 8, MMIO, 0x55);
		assert(data[3] == second && get64(fd, X(0)) == 0x55);
		run->immediate_exit = 1;
		assert(IO(fd, KVM_RUN, 0) == -EINTR);
		run->immediate_exit = 0;
	}
	set64(fd, PC, CODE + 4);
	set64(fd, PSTATE, PSR_MODE_EL0t);
	set64(fd, X(1), 0);
	assert(!IO(fd, KVM_RUN, 0) && run->exit_reason == KVM_EXIT_INTERNAL_ERROR);
	assert(get64(fd, vbar) == data[0]);
	drop(fd);
	drop(vm);
	assert(!munmap(ram, 1 * PAGE_SIZE));
	assert(!munmap(data, 1 * PAGE_SIZE));
	puts("PASS original el1mmio main program, two different device responses, return 0x55");
}

static void test_ioeventfd(void)
{
	extern int close(int);
	int vm = IO(0, KVM_CREATE_VM, 0), fd = init_cpu(vm);
	struct kvm_run *run = map_run(fd);
	__u32 *ram = new_ram(1);
	int a = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
	int b = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
	struct kvm_ioeventfd event = { .addr = MMIO, .fd = a };
	eventfd_t count;

	assert(a >= 0 && b >= 0);
	assert(IO(vm, KVM_IOEVENTFD, 0) == -EFAULT);
	event.fd = -1;
	assert(IO(vm, KVM_IOEVENTFD, &event) == -EBADF);
	event.fd = a;
	event.len = 3;
	assert(IO(vm, KVM_IOEVENTFD, &event) == -EINVAL);
	event.len = 0;
	event.flags = KVM_IOEVENTFD_FLAG_PIO;
	assert(IO(vm, KVM_IOEVENTFD, &event) == -EINVAL);
	event.flags = KVM_IOEVENTFD_FLAG_DATAMATCH;
	assert(IO(vm, KVM_IOEVENTFD, &event) == -EINVAL);
	event.len = 4;
	event.addr = ~0ULL;
	assert(IO(vm, KVM_IOEVENTFD, &event) == -EINVAL);
	event.addr = MMIO;
	event.datamatch = 42;
	assert(!IO(vm, KVM_IOEVENTFD, &event));
	event.fd = b;
	assert(IO(vm, KVM_IOEVENTFD, &event) == -EEXIST);
	event.flags |= KVM_IOEVENTFD_FLAG_DEASSIGN;
	assert(IO(vm, KVM_IOEVENTFD, &event) == -ENOENT);
	event.flags = KVM_IOEVENTFD_FLAG_DATAMATCH;
	event.datamatch = 43;
	assert(!IO(vm, KVM_IOEVENTFD, &event));
	assert(!region(vm, 0, CODE, ram, PAGE_SIZE, 0));
	ram[0] = sh_widths[4]; /* str w0, [x1] */
	ram[1] = sh_widths[5]; /* ldr w2, [x1] */
	set64(fd, X(1), MMIO);
	for (int i = 0; i < 3; i++) {
		set64(fd, PC, CODE);
		set64(fd, X(0), 0xabcdef000000002aULL + i);
		assert(!IO(fd, KVM_RUN, 0));
		check_mmio(run, i == 2, 4, MMIO, i == 2 ? 44 : 0);
		if (i < 2)
			assert(!eventfd_read(i ? b : a, &count) && count == 1);
		assert(eventfd_read(a, &count) < 0 && errno == EAGAIN);
		assert(eventfd_read(b, &count) < 0 && errno == EAGAIN);
		run->immediate_exit = 1;
		assert(IO(fd, KVM_RUN, 0) == -EINTR);
		run->immediate_exit = 0;
	}
	event.flags |= KVM_IOEVENTFD_FLAG_DEASSIGN;
	assert(!IO(vm, KVM_IOEVENTFD, &event));
	assert(IO(vm, KVM_IOEVENTFD, &event) == -ENOENT);
	event.fd = a;
	event.datamatch = 42;
	assert(!IO(vm, KVM_IOEVENTFD, &event));
	event.flags = 0;
	event.len = 0;
	assert(!IO(vm, KVM_IOEVENTFD, &event));
	event.len = 4;
	assert(IO(vm, KVM_IOEVENTFD, &event) == -EEXIST);
	for (unsigned int i = 0; i < 4; i++)
		ram[i] = sh_widths[2 * i];
	ram[4] = sh_widths[7];
	set64(fd, PC, CODE);
	assert(!IO(fd, KVM_RUN, 0));
	check_mmio(run, false, 8, MMIO, 0);
	assert(!eventfd_read(a, &count) && count == 4);
	for (unsigned int i = 1; i <= SH_IOEVENTS; i++) {
		event.addr = MMIO + 8 * i;
		assert(IO(vm, KVM_IOEVENTFD, &event) == (i == SH_IOEVENTS ? -ENOSPC : 0));
	}
	assert(!close(a) && !close(b));
	drop(vm);
	drop(fd);
	assert(!munmap(ram, PAGE_SIZE));
	puts("PASS IOEVENTFD with real counters, exact data, any length, collision and removal");
}

static void check_timer_exit(int fd, struct kvm_run *run, __u64 level, __u64 pc)
{
	assert(IO(fd, KVM_RUN, 0) == -EINTR);
	assert(run->exit_reason == KVM_EXIT_INTR && !run->flags);
	assert(run->s.regs.device_irq_level == level && get64(fd, PC) == pc);
}

static void test_counter_limit(void)
{
	struct sh_clock clock = {};
	struct sh_cpu cpu = { .clock = &clock };
	__u64 base;

	test_ns = 1000000000;
	clock.virt = SH_CNTFRQ - 100;
	clock.phys = SH_CNTFRQ - 500;
	assert(sh_counter_limit(&cpu, &base) == 512 && base == 100);
	cpu.vtimer.ctl = cpu.ptimer.ctl = 1;
	cpu.vtimer.cval = 100 + 600;
	cpu.ptimer.cval = 500 + 80;
	assert(sh_counter_limit(&cpu, &base) == 16 && base == 100);
	cpu.ptimer.ctl = 3;
	assert(sh_counter_limit(&cpu, &base) == 512);
	cpu.vtimer.cval = 100 + 65;
	assert(sh_counter_limit(&cpu, &base) == 1);
	test_ns += 42;
	assert(!sh_counter_limit(&cpu, &base) && base == 101);
	cpu.vtimer.cval = 101;
	assert(!sh_counter_limit(&cpu, &base));
	cpu.vtimer.ctl = 3;
	cpu.ptimer.ctl = 1;
	cpu.ptimer.cval = 500;
	assert(!sh_counter_limit(&cpu, &base));
	cpu.ptimer.ctl = 0;
	clock.virt = SH_CNTFRQ + 2ULL;
	assert(sh_counter_limit(&cpu, &base) == 512 && base == ~0ULL);
	test_ns += 42;
	assert(sh_counter_limit(&cpu, &base) == 512 && !base);
	test_ns = 0;
	puts("PASS counter window, separate offsets, nearest deadline, guard, masking and wrap");
}

static void test_deadlines(void)
{
	const __u64 start = 999999999, end = start + 2000000;
	struct sh_clock clock = { .virt = 23999990, .phys = 23999980 };
	struct sh_cpu cpu = { .clock = &clock };

	/* At this ns the two counters are 9 and 19. Cross a second
	 * boundary, then assert one output while the other is armed. */
	assert(sh_timer_deadline_ns(&cpu, start, end) == end);
	cpu.vtimer = (struct sh_timer){ .ctl = 1, .cval = 11 };
	cpu.ptimer = (struct sh_timer){ .ctl = 1, .cval = 20 };
	assert(sh_timer_deadline_ns(&cpu, start, end) == 1000000000);
	assert(!sh_timer_deadline_ns(&cpu, 1000000000, end));
	cpu.reported_irqs = KVM_ARM_DEV_EL1_PTIMER;
	assert(sh_timer_deadline_ns(&cpu, 1000000000, end) == 1000000042);
	cpu.vtimer.ctl = 3;
	assert(sh_timer_deadline_ns(&cpu, 1000000000, end) == end);
	cpu.vtimer.ctl = 1;
	cpu.vtimer.cval = ~0ULL;
	assert(sh_timer_deadline_ns(&cpu, 1000000000, end) == end);
	cpu.ptimer.ctl = 0;
	assert(!sh_timer_deadline_ns(&cpu, 1000000000, end));
	cpu.reported_irqs = 0;
	clock.virt = 24000003;
	assert(sh_timer_deadline_ns(&cpu, 1000000000, end) == 1000000084);
	puts("PASS absolute timer deadlines, masks, offset wrap, line changes and slice bound");
}

static void test_timers(void)
{
	const __u64 v = KVM_ARM_DEV_EL1_VTIMER, p = KVM_ARM_DEV_EL1_PTIMER;
	int vm = IO(0, KVM_CREATE_VM, 0), fd, vm2, fd2;
	__u32 *code = new_ram(1);
	struct kvm_run *run;
	__u64 value = ~0ULL;

	/* Exercise the ns conversion beyond the point where ns * Hz overflows. */
	test_ns = 1000000ULL * 1000000000;
	fd = init_cpu(vm);
	vm2 = IO(0, KVM_CREATE_VM, 0);
	fd2 = init_cpu(vm2);
	run = map_run(fd);
	assert(get64(fd, KVM_REG_ARM_TIMER_CNT) == 0);
	assert(get64(fd, KVM_REG_ARM_PTIMER_CNT) == 24000000000000ULL);
	set64(fd, KVM_REG_ARM_TIMER_CNT, 100);
	set64(fd, KVM_REG_ARM_PTIMER_CNT, 500);
	set64(fd, KVM_REG_ARM_TIMER_CVAL, 101);
	set64(fd, KVM_REG_ARM_PTIMER_CVAL, 503);
	set64(fd, KVM_REG_ARM_TIMER_CTL, 5); /* status is read-only */
	set64(fd, KVM_REG_ARM_PTIMER_CTL, ~0ULL);
	assert(get64(fd, KVM_REG_ARM_TIMER_CTL) == 1);
	assert(get64(fd, KVM_REG_ARM_PTIMER_CTL) == 3);
	fault = &value;
	assert(one(fd, KVM_SET_ONE_REG, KVM_REG_ARM_TIMER_CNT, &value) == -EFAULT);
	assert(one(fd, KVM_GET_ONE_REG, KVM_REG_ARM_TIMER_CTL, &value) == -EFAULT);
	fault = NULL;
	assert(!region(vm, 0, CODE, code, PAGE_SIZE, 0));
	code[0] = sh_widths[5]; /* ldr w2, [x1] */
	code[1] = sh_widths[4]; /* str w0, [x1] */
	set64(fd, PC, CODE);
	set64(fd, X(1), MMIO);
	test_ns += 41;
	assert(get64(fd, KVM_REG_ARM_TIMER_CNT) == 100);
	run->s.regs.device_irq_level = ~0ULL;
	assert(!IO(fd, KVM_RUN, 0) && !run->s.regs.device_irq_level);
	check_mmio(run, false, 4, MMIO, 0);
	/* A timer changes while a device read is being serviced. Complete the
	 * pending load exactly once, but do not execute the next instruction.
	 */
	test_ns++;
	assert(get64(fd, KVM_REG_ARM_TIMER_CNT) == 101);
	assert(get64(fd, KVM_REG_ARM_TIMER_CTL) == 5);
	run->mmio.data[0] = 39;
	run->s.regs.device_irq_level = v; /* not an acknowledgement */
	check_timer_exit(fd, run, v, CODE + 4);
	assert(get64(fd, X(2)) == 39);
	run->mmio.data[0] = 71;
	run->s.regs.device_irq_level = ~0ULL;
	assert(!IO(fd, KVM_RUN, 0) && run->s.regs.device_irq_level == v);
	check_mmio(run, true, 4, MMIO, 0);
	assert(get64(fd, X(2)) == 39);
	test_ns += 83;
	assert(get64(fd, KVM_REG_ARM_PTIMER_CNT) == 503);
	assert(get64(fd, KVM_REG_ARM_PTIMER_CTL) == 7); /* masked, expired */
	run->immediate_exit = 1;
	check_timer_exit(fd, run, v, CODE + 8);
	set64(fd, KVM_REG_ARM_PTIMER_CTL, 1);
	check_timer_exit(fd, run, v | p, CODE + 8);
	run->immediate_exit = 0;
	assert(!IO(fd, KVM_RUN, 0) && run->exit_reason == KVM_EXIT_INTERNAL_ERROR);
	assert(run->s.regs.device_irq_level == (v | p));
	set64(fd, KVM_REG_ARM_TIMER_CTL, 3);
	check_timer_exit(fd, run, p, CODE + 8);
	set64(fd, KVM_REG_ARM_PTIMER_CVAL, 504);
	check_timer_exit(fd, run, 0, CODE + 8);
	assert(get64(fd, KVM_REG_ARM_PTIMER_CTL) == 1);
	test_ns += 42;
	check_timer_exit(fd, run, p, CODE + 8);
	assert(get64(fd2, KVM_REG_ARM_TIMER_CNT) == 4);
	assert(get64(fd2, KVM_REG_ARM_PTIMER_CNT) == 24000000000004ULL);
	assert(IO(fd2, KVM_RUN, 0) == -ENOEXEC && !map_run(fd2)->s.regs.device_irq_level);
	assert(!IO(fd, KVM_ARM_VCPU_INIT, &preferred));
	check_timer_exit(fd, run, 0, 0);
	assert(IO(fd, KVM_RUN, 0) == -ENOEXEC);
	assert(get64(fd, KVM_REG_ARM_TIMER_CNT) == 104);
	assert(get64(fd, KVM_REG_ARM_PTIMER_CNT) == 504);
	drop(fd);
	drop(vm);
	drop(fd2);
	drop(vm2);
	assert(!munmap(code, PAGE_SIZE));
	test_ns = 0;
	puts("PASS 24 MHz counter offsets, deadline, ISTATUS, masks, MMIO, immediate_exit and reset");
}

static void test_timer_insns(void)
{
	extern const __u32 sh_timers[16], sh_el0_timer[5];
	const __u64 v = KVM_ARM_DEV_EL1_VTIMER, p = KVM_ARM_DEV_EL1_PTIMER;
	const __u64 cntkctl = ARM64_SYS_REG(3, 0, 14, 1, 0);
	int vm = IO(0, KVM_CREATE_VM, 0), fd = init_cpu(vm);
	struct kvm_run *run = map_run(fd);
	__u32 *code = new_ram(1);

	assert(!region(vm, 0, CODE, code, PAGE_SIZE, 0));
	memcpy(code, sh_timers, sizeof(sh_timers));
	set64(fd, PC, CODE);
	set64(fd, X(0), 1);
	set64(fd, X(1), MMIO);
	set64(fd, X(7), 0xffffffffU); /* signed TVAL = -1 */
	set64(fd, X(11), 10);
	set64(fd, X(13), 400);
	set64(fd, KVM_REG_ARM_TIMER_CNT, 100);
	set64(fd, KVM_REG_ARM_PTIMER_CNT, 300);
	check_timer_exit(fd, run, v, CODE + 20);
	assert(get64(fd, X(2)) == SH_CNTFRQ && get64(fd, X(3)) == 100);
	assert(get64(fd, X(4)) == 300 && !get64(fd, X(5)));
	assert(get64(fd, KVM_REG_ARM_TIMER_CVAL) == 100);
	check_timer_exit(fd, run, v | p, CODE + 40);
	assert(get64(fd, X(5)) == 5 && get64(fd, X(6)) == 100);
	assert(get64(fd, X(8)) == 0xffffffffU && !get64(fd, X(9)));
	check_timer_exit(fd, run, p, CODE + 52);
	assert(get64(fd, X(9)) == 299 && get64(fd, X(10)) == 5);
	assert(get64(fd, KVM_REG_ARM_TIMER_CVAL) == 110 && !get64(fd, X(12)));
	check_timer_exit(fd, run, 0, CODE + 60);
	assert(get64(fd, X(12)) == 10 && get64(fd, KVM_REG_ARM_PTIMER_CVAL) == 400);
	assert(!IO(fd, KVM_RUN, 0));
	check_mmio(run, true, 8, MMIO, 299);
	assert(!IO(fd, KVM_ARM_VCPU_INIT, &preferred));
	memcpy(code, sh_el0_timer, sizeof(sh_el0_timer));
	set64(fd, PC, CODE);
	set64(fd, X(1), MMIO);
	set64(fd, PSTATE, PSR_MODE_EL0t);
	for (unsigned int i = 0; i < 4; i++) {
		const __u64 enables[] = { 2, 1, 256, 512 };

		assert(!IO(fd, KVM_RUN, 0) && run->exit_reason == KVM_EXIT_INTERNAL_ERROR);
		assert(get64(fd, PC) == CODE + 4 * i);
		set64(fd, cntkctl, enables[i]);
	}
	assert(!IO(fd, KVM_RUN, 0));
	check_mmio(run, true, 8, MMIO, 100);
	assert(get64(fd, X(4)) == 300 && get64(fd, X(5)) == 4 && get64(fd, X(6)) == 4);
	drop(fd);
	drop(vm);
	assert(!munmap(code, PAGE_SIZE));
	puts("PASS guest MRS/MSR virtual and physical timers, signed TVAL, EL0 access controls");
}

static int irq_line(int vm, __u32 irq, __u32 level)
{
	struct kvm_irq_level line = { .irq = irq, .level = level };

	return IO(vm, KVM_IRQ_LINE, &line);
}

static void test_irq_lines(void)
{
	extern const __u32 sh_irq_handler[4], sh_unmask[3];
	const __u64 vbar = ARM64_SYS_REG(3, 0, 12, 0, 0);
	const __u64 spsr = CORE(spsr[KVM_SPSR_EL1]);
	const __u32 irq = KVM_ARM_IRQ_CPU_IRQ, fiq = KVM_ARM_IRQ_CPU_FIQ;
	const __u32 modes[] = { PSR_MODE_EL0t, PSR_MODE_EL1t, PSR_MODE_EL1h };
	const __u32 offsets[] = { 0x400, 0, 0x200 };
	int vm = IO(0, KVM_CREATE_VM, 0), fd;
	struct kvm_run *run;
	__u32 *code = new_ram(1);

	assert(IO(vm, KVM_IRQ_LINE, NULL) == -EFAULT);
	assert(irq_line(vm, irq, 1) == -EINVAL);
	fd = init_cpu(vm);
	run = map_run(fd);
	assert(irq_line(vm, 1U << KVM_ARM_IRQ_VCPU_SHIFT, 1) == -EINVAL);
	assert(irq_line(vm, 1U << KVM_ARM_IRQ_VCPU2_SHIFT, 1) == -EINVAL);
	assert(irq_line(vm, 2, 1) == -EINVAL);
	assert(irq_line(vm, 3U << KVM_ARM_IRQ_TYPE_SHIFT, 1) == -EINVAL);
	assert(irq_line(vm, (KVM_ARM_IRQ_TYPE_SPI << KVM_ARM_IRQ_TYPE_SHIFT) | 32, 1) == -ENXIO);
	assert(irq_line(vm, (KVM_ARM_IRQ_TYPE_PPI << KVM_ARM_IRQ_TYPE_SHIFT) | 27, 1) == -ENXIO);
	assert(!region(vm, 0, CODE, code, PAGE_SIZE, 0));
	memcpy(code, sh_unmask, sizeof(sh_unmask));
	for (unsigned int i = 0; i < ARRAY_SIZE(modes); i++) {
		for (unsigned int n = irq; n <= fiq; n++) {
			__u64 vector = CODE + 0x800 + offsets[i] + (n == irq ? 0x80 : 0x100);
			__u64 state = modes[i] | 0xa0000000U;

			memcpy(code + (vector - CODE) / 4, sh_irq_handler, sizeof(sh_irq_handler));
			assert(!IO(fd, KVM_ARM_VCPU_INIT, &preferred));
			set64(fd, PC, CODE + 8);
			set64(fd, vbar, CODE + 0x800);
			set64(fd, X(1), MMIO);
			set64(fd, PSTATE, state);
			assert(!irq_line(vm, n, 1) && !irq_line(vm, n, 1));
			assert(!IO(fd, KVM_RUN, 0) && !run->s.regs.device_irq_level);
			check_mmio(run, true, 8, MMIO + 8, CODE + 8);
			assert(get64(fd, PC) == vector + 8 && get64(fd, X(9)) == state);
			assert(get64(fd, PSTATE) == 0xa00003c5ULL);
			assert(get64(fd, spsr) == state && get64(fd, CORE(elr_el1)) == CODE + 8);
			assert(!irq_line(vm, n, 0) && !irq_line(vm, n, 0));
			assert(!IO(fd, KVM_RUN, 0) && get64(fd, PC) == CODE + 8);
			check_mmio(run, true, 8, MMIO, 0);
			assert(get64(fd, PSTATE) == state);
		}
	}
	/* Both inputs asserted but initially masked. Unmasking takes FIQ first.
	 * Keeping it asserted causes another exception after ERET. A pending
	 * IRQ is taken after the FIQ line drops, before the interrupted store.
	 */
	assert(!IO(fd, KVM_ARM_VCPU_INIT, &preferred));
	set64(fd, PC, CODE);
	set64(fd, vbar, CODE + 0x800);
	set64(fd, X(1), MMIO);
	assert(!irq_line(vm, irq, 1) && !irq_line(vm, fiq, 1));
	for (int i = 0; i < 2; i++) {
		assert(!IO(fd, KVM_RUN, 0));
		check_mmio(run, true, 8, MMIO + 8, CODE + 8);
		assert(get64(fd, PC) == CODE + 0xb08 && get64(fd, spsr) == 0x305);
	}
	assert(!irq_line(vm, fiq, 0));
	assert(!IO(fd, KVM_RUN, 0) && get64(fd, PC) == CODE + 0xa88);
	assert(!irq_line(vm, irq, 0));
	set64(fd, spsr, PSR_MODE_EL2h);
	assert(!IO(fd, KVM_RUN, 0) && run->exit_reason == KVM_EXIT_INTERNAL_ERROR);
	assert(get64(fd, PC) == CODE + 0xa8c && get64(fd, PSTATE) == 0x3c5);
	set64(fd, spsr, 0x305);
	assert(!IO(fd, KVM_RUN, 0));
	check_mmio(run, true, 8, MMIO, 0);
	drop(fd);
	drop(vm);
	assert(!munmap(code, PAGE_SIZE));
	puts("PASS IRQ/FIQ line decoding, masks, six AArch64 vectors, level re-entry and ERET");
}

static __u32 mp_state(int fd)
{
	struct kvm_mp_state mp = { .mp_state = ~0U };

	assert(!IO(fd, KVM_GET_MP_STATE, &mp));
	return mp.mp_state;
}

static void set_mp(int fd, __u32 state)
{
	struct kvm_mp_state mp = { .mp_state = state };

	assert(!IO(fd, KVM_SET_MP_STATE, &mp) && mp_state(fd) == state);
}

static void test_power_init(void)
{
	const __u32 off = 1U << KVM_ARM_VCPU_POWER_OFF;
	const __u32 psci = 1U << KVM_ARM_VCPU_PSCI_0_2;
	const __u32 features[] = { 0, off, psci, off | psci };

	for (unsigned int i = 0; i < ARRAY_SIZE(features); i++) {
		int vm = IO(0, KVM_CREATE_VM, 0), fd = IO(vm, KVM_CREATE_VCPU, 0);
		struct kvm_vcpu_init init = preferred;
		struct kvm_run *run = map_run(fd);
		__u64 version = (features[i] & psci) ? 2 : 1;
		__u32 expected = (features[i] & off) ? KVM_MP_STATE_STOPPED : KVM_MP_STATE_RUNNABLE;

		init.features[0] = features[i];
		assert(!IO(fd, KVM_ARM_VCPU_INIT, &init));
		assert(get64(fd, KVM_REG_ARM_PSCI_VERSION) == version);
		set64(fd, KVM_REG_ARM_PSCI_VERSION, version);
		version = 3 - version;
		assert(one(fd, KVM_SET_ONE_REG, KVM_REG_ARM_PSCI_VERSION, &version) == -EINVAL);
		assert(mp_state(fd) == expected);
		assert(IO(fd, KVM_GET_MP_STATE, NULL) == -EFAULT);
		assert(IO(fd, KVM_SET_MP_STATE, NULL) == -EFAULT);
		for (unsigned int j = 0; j < 16; j++) {
			struct kvm_mp_state mp = { .mp_state = j };

			if (j != KVM_MP_STATE_RUNNABLE && j != KVM_MP_STATE_STOPPED)
				assert(IO(fd, KVM_SET_MP_STATE, &mp) == -EINVAL && mp_state(fd) == expected);
		}
		set64(fd, PC, CODE);
		for (unsigned int j = 0; j < ARRAY_SIZE(features); j++) {
			if (j == i)
				continue;
			init.features[0] = features[j];
			assert(IO(fd, KVM_ARM_VCPU_INIT, &init) == -EINVAL);
			assert(get64(fd, PC) == CODE && mp_state(fd) == expected);
		}
		set_mp(fd, KVM_MP_STATE_STOPPED);
		wait_ns = 0;
		run->immediate_exit = 1;
		check_timer_exit(fd, run, 0, CODE);
		assert(!wait_ns);
		run->immediate_exit = 0;
		assert(IO(fd, KVM_RUN, 0) == -EAGAIN && wait_ns == 10000000);
		assert(!irq_line(vm, KVM_ARM_IRQ_CPU_IRQ, 1));
		assert(IO(fd, KVM_RUN, 0) == -EAGAIN && get64(fd, PC) == CODE);
		set_mp(fd, KVM_MP_STATE_RUNNABLE);
		assert(IO(fd, KVM_RUN, 0) == -ENOEXEC);
		init.features[0] = features[i];
		assert(!IO(fd, KVM_ARM_VCPU_INIT, &init) && mp_state(fd) == expected);
		assert(!get64(fd, PC));
		drop(fd);
		drop(vm);
	}
	test_ns = 0;
	puts("PASS four INIT feature combinations, immutable PSCI version, MP state and reset");
}

static int wake_vm, wake_cpu;
static void wake_with_irq(void)
{
	struct sh_vm_file *vm = fds[wake_vm]->private_data;
	unsigned int wakes = vm->wait[0].wakes;

	assert(!vm->lock.locked && IO(wake_cpu, KVM_RUN, 0) == -EBUSY);
	assert(!irq_line(wake_vm, KVM_ARM_IRQ_CPU_IRQ, 1));
	assert(vm->wait[0].wakes == wakes + 1);
}

static void test_idle(void)
{
	int vm = IO(0, KVM_CREATE_VM, 0), fd = init_cpu(vm);
	struct kvm_run *run = map_run(fd);
	__u32 *code = new_ram(1);

	code[0] = 0xd503207f; /* WFI */
	code[1] = sh_widths[4];
	assert(!region(vm, 0, CODE, code, PAGE_SIZE, 0));
	set64(fd, PC, CODE);
	set64(fd, X(1), MMIO);
	set64(fd, KVM_REG_ARM_PTIMER_CVAL, 24);
	set64(fd, KVM_REG_ARM_PTIMER_CTL, 1);
	set64(fd, KVM_REG_ARM_TIMER_CVAL, 1);
	set64(fd, KVM_REG_ARM_TIMER_CTL, 1);
	wait_ns = 0;
	assert(IO(fd, KVM_RUN, 0) == -EAGAIN && !wait_ns && get64(fd, PC) == CODE + 4);
	check_timer_exit(fd, run, KVM_ARM_DEV_EL1_VTIMER, CODE + 4);
	assert(wait_ns == 42);
	set64(fd, KVM_REG_ARM_TIMER_CTL, 0);
	wait_ns = 0;
	check_timer_exit(fd, run, 0, CODE + 4);
	assert(!wait_ns);
	check_timer_exit(fd, run, KVM_ARM_DEV_EL1_PTIMER, CODE + 4);
	assert(wait_ns == 958 && test_ns == 1000); /* absolute PTIMER tick 24 */
	set64(fd, KVM_REG_ARM_PTIMER_CTL, 0);
	check_timer_exit(fd, run, 0, CODE + 4);
	wake_vm = vm;
	wake_cpu = fd;
	wait_hook = wake_with_irq;
	assert(!IO(fd, KVM_RUN, 0) && wait_ns == 10000000);
	wait_hook = NULL;
	check_mmio(run, true, 4, MMIO, 0);
	drop(fd);
	drop(vm);
	assert(!munmap(code, PAGE_SIZE));
	test_ns = 0;
	puts("PASS bounded WFI retry, earliest timer, CPU line wake, lock release and concurrent RUN");
}

static void test_psci(void)
{
	const struct {
		__u32 fn;
		__u64 target, level;
		__s64 result;
	} cases[] = {
		{ PSCI_0_2_FN_PSCI_VERSION, 0, 0, 2 },
		{ PSCI_0_2_FN_CPU_ON, 1ULL << 32, 0, PSCI_RET_ALREADY_ON },
		{ PSCI_0_2_FN64_CPU_ON, 1ULL << 32, 0, PSCI_RET_INVALID_PARAMS },
		{ PSCI_0_2_FN64_CPU_ON, 0, 0, PSCI_RET_ALREADY_ON },
		{ PSCI_0_2_FN_CPU_ON, 1, 0, PSCI_RET_INVALID_PARAMS },
		{ PSCI_0_2_FN_AFFINITY_INFO, 0, 0, PSCI_0_2_AFFINITY_LEVEL_ON },
		{ PSCI_0_2_FN_AFFINITY_INFO, 1, 1, PSCI_0_2_AFFINITY_LEVEL_ON },
		{ PSCI_0_2_FN64_AFFINITY_INFO, 1, 0, PSCI_RET_INVALID_PARAMS },
		{ PSCI_0_2_FN64_AFFINITY_INFO, 1ULL << 24, 3, PSCI_RET_INVALID_PARAMS },
		{ PSCI_0_2_FN64_AFFINITY_INFO, 0, 4, PSCI_RET_INVALID_PARAMS },
		{ PSCI_0_2_FN_MIGRATE_INFO_TYPE, 0, 0, PSCI_0_2_TOS_MP },
		{ PSCI_0_2_FN_MIGRATE, 0, 0, PSCI_RET_NOT_SUPPORTED },
		{ PSCI_1_0_FN_PSCI_FEATURES, 0, 0, PSCI_RET_NOT_SUPPORTED },
		{ KVM_PSCI_FN_CPU_OFF, 0, 0, PSCI_RET_NOT_SUPPORTED },
	};
	int vm = IO(0, KVM_CREATE_VM, 0), fd = IO(vm, KVM_CREATE_VCPU, 0);
	struct kvm_vcpu_init init = preferred;
	struct kvm_run *run = map_run(fd);
	__u32 *code = new_ram(1);

	code[0] = 0xd4000002; /* HVC #0 */
	code[1] = sh_widths[4]; /* str w0, [x1] where x1 == 0 */
	assert(!region(vm, 0, CODE, code, PAGE_SIZE, 0));
	init.features[0] = 1U << KVM_ARM_VCPU_PSCI_0_2;
	for (unsigned int i = 0; i < ARRAY_SIZE(cases); i++) {
		assert(!IO(fd, KVM_ARM_VCPU_INIT, &init));
		set64(fd, PC, CODE);
		set64(fd, X(0), cases[i].fn);
		set64(fd, X(1), cases[i].target);
		set64(fd, X(2), cases[i].level);
		set64(fd, X(3), ~0ULL);
		assert(!IO(fd, KVM_RUN, 0));
		check_mmio(run, true, 4, 0, (__u32)cases[i].result);
		assert(get64(fd, X(0)) == (__u64)cases[i].result && get64(fd, PC) == CODE + 4);
		assert(!get64(fd, X(1)) && !get64(fd, X(2)) && !get64(fd, X(3)));
	}
	for (int reset = 0; reset <= 1; reset++) {
		assert(!IO(fd, KVM_ARM_VCPU_INIT, &init));
		set64(fd, PC, CODE);
		set64(fd, X(0), reset ? PSCI_0_2_FN_SYSTEM_RESET : PSCI_0_2_FN_SYSTEM_OFF);
		memset(&run->system_event, 0xff, sizeof(run->system_event));
		assert(!IO(fd, KVM_RUN, 0) && run->exit_reason == KVM_EXIT_SYSTEM_EVENT);
		assert(run->system_event.type == (reset ? KVM_SYSTEM_EVENT_RESET : KVM_SYSTEM_EVENT_SHUTDOWN));
		assert(run->system_event.ndata == 1 && get64(fd, PC) == CODE + 4);
		for (unsigned int i = 0; i < ARRAY_SIZE(run->system_event.data); i++)
			assert(!run->system_event.data[i]);
		assert(mp_state(fd) == KVM_MP_STATE_STOPPED && IO(fd, KVM_RUN, 0) == -EAGAIN);
		assert(get64(fd, X(0)) == (__u64)PSCI_RET_INTERNAL_FAILURE);
		set_mp(fd, KVM_MP_STATE_RUNNABLE);
		assert(!IO(fd, KVM_RUN, 0));
		check_mmio(run, true, 4, 0, (__u32)PSCI_RET_INTERNAL_FAILURE);
	}
	for (int wide = 0; wide <= 1; wide++) {
		assert(!IO(fd, KVM_ARM_VCPU_INIT, &init));
		set64(fd, PC, CODE);
		set64(fd, X(0), wide ? PSCI_0_2_FN64_CPU_SUSPEND : PSCI_0_2_FN_CPU_SUSPEND);
		assert(IO(fd, KVM_RUN, 0) == -EAGAIN && mp_state(fd) == KVM_MP_STATE_RUNNABLE);
		assert(!irq_line(vm, KVM_ARM_IRQ_CPU_FIQ, 1));
		assert(!IO(fd, KVM_RUN, 0));
		check_mmio(run, true, 4, 0, PSCI_RET_SUCCESS);
		assert(!irq_line(vm, KVM_ARM_IRQ_CPU_FIQ, 0));
	}
	assert(!IO(fd, KVM_ARM_VCPU_INIT, &init));
	set64(fd, PC, CODE);
	set64(fd, X(0), PSCI_0_2_FN_SYSTEM_OFF);
	set64(fd, PSTATE, PSR_MODE_EL0t);
	assert(!IO(fd, KVM_RUN, 0) && run->exit_reason == KVM_EXIT_INTERNAL_ERROR);
	assert(get64(fd, PC) == CODE && mp_state(fd) == KVM_MP_STATE_RUNNABLE);
	set64(fd, PSTATE, PSR_MODE_EL1h);
	set64(fd, X(0), PSCI_0_2_FN_CPU_OFF);
	assert(IO(fd, KVM_RUN, 0) == -EAGAIN && mp_state(fd) == KVM_MP_STATE_STOPPED);
	assert(get64(fd, PC) == CODE + 4 && !get64(fd, X(0)));
	drop(fd);
	drop(vm);
	vm = IO(0, KVM_CREATE_VM, 0);
	fd = init_cpu(vm);
	run = map_run(fd);
	assert(!region(vm, 0, CODE, code, PAGE_SIZE, 0));
	set64(fd, PC, CODE);
	set64(fd, X(0), PSCI_0_2_FN_SYSTEM_OFF);
	assert(!IO(fd, KVM_RUN, 0));
	check_mmio(run, true, 4, 0, (__u32)PSCI_RET_NOT_SUPPORTED);
	assert(!IO(fd, KVM_ARM_VCPU_INIT, &preferred));
	set64(fd, PC, CODE);
	set64(fd, X(0), KVM_PSCI_FN_CPU_OFF);
	assert(IO(fd, KVM_RUN, 0) == -EAGAIN && mp_state(fd) == KVM_MP_STATE_STOPPED);
	drop(fd);
	drop(vm);
	assert(!munmap(code, PAGE_SIZE));
	test_ns = 0;
	puts("PASS PSCI 0.1/0.2, affinity, standby, CPU_OFF, guest shutdown and reset events");
}

/* Parse the public format without referring to the producer's structures. */
static __u64 read_stat(int fd, const char *name, bool vcpu)
{
	struct file *f = fds[fd];
	struct kvm_stats_header header;
	struct kvm_stats_desc desc;
	loff_t pos = 0, end;
	char text[64];
	__u64 value = 0;
	unsigned int matches = 0;

	assert(f->ops->read(f, (char *)&header, sizeof(header), &pos) == sizeof(header));
	assert(!header.flags && header.name_size && header.name_size <= sizeof(text));
	assert(header.num_desc == (vcpu ? 13 : 3));
	assert(!((header.id_offset | header.desc_offset | header.data_offset) & 7));
	assert(header.id_offset >= sizeof(header));
	assert(header.desc_offset >= header.id_offset + header.name_size);
	assert(header.data_offset >= header.desc_offset + header.num_desc * (sizeof(desc) + header.name_size));
	pos = header.id_offset;
	assert(f->ops->read(f, text, header.name_size, &pos) == header.name_size);
	assert(memchr(text, 0, header.name_size) && !strcmp(text, vcpu ? "kvm-42/vcpu-0" : "kvm-42"));
	end = f->ops->llseek(f, 0, SEEK_END);
	assert(end == (loff_t)(header.data_offset + header.num_desc * sizeof(value)));
	for (unsigned int i = 0; i < header.num_desc; i++) {
		pos = header.desc_offset + i * (sizeof(desc) + header.name_size);
		assert(f->ops->read(f, (char *)&desc, sizeof(desc), &pos) == sizeof(desc));
		assert(f->ops->read(f, text, header.name_size, &pos) == header.name_size);
		assert(memchr(text, 0, header.name_size) && text[0]);
		assert(desc.size == 1 && desc.offset == i * sizeof(value));
		assert(!desc.flags && !desc.exponent && !desc.bucket_size);
		if (!strcmp(text, name)) {
			pos = header.data_offset + desc.offset;
			assert(f->ops->read(f, (char *)&value, sizeof(value), &pos) == sizeof(value));
			matches++;
		}
	}
	assert(matches == 1);
	return value;
}

static void test_smp(void)
{
	const unsigned int id = SH_MAX_VCPUS - 1;
	const __u32 dest = id << KVM_ARM_IRQ_VCPU_SHIFT;
	struct kvm_vcpu_init boot = preferred, secondary;
	int vm = IO(0, KVM_CREATE_VM, 0), a = IO(vm, KVM_CREATE_VCPU, 0);
	struct sh_vm_file *state = fds[vm]->private_data;
	struct kvm_run *first = map_run(a), *last;
	struct kvm_stats_header h;
	char name[SH_STATS_NAME_SIZE];
	__u32 *code = new_ram(1);
	__u64 wrong = 0x80000000;
	unsigned int wakes;
	loff_t pos = 0;
	int b, stats;

	boot.features[0] = 1U << KVM_ARM_VCPU_PSCI_0_2;
	secondary = boot;
	secondary.features[0] |= 1U << KVM_ARM_VCPU_POWER_OFF;
	assert(!IO(a, KVM_ARM_VCPU_INIT, &boot));
	fail = NO_FD;
	assert(IO(vm, KVM_CREATE_VCPU, id) == -EMFILE);
	fail = OK;
	assert(!state->vm.cpus[id] && state->vm.nr_vcpus == 1);
	assert(IO(vm, KVM_CREATE_VCPU, 1UL << 32) == -EINVAL);
	b = IO(vm, KVM_CREATE_VCPU, id);
	assert(b > 0 && IO(vm, KVM_CREATE_VCPU, id) == -EEXIST);
	last = map_run(b);
	assert(first != last && state->vm.nr_vcpus == 2);
	test_ns += 1000000000ULL;
	assert(!IO(b, KVM_ARM_VCPU_INIT, &secondary));
	assert(mp_state(b) == KVM_MP_STATE_STOPPED);
	assert(get64(a, SH_MPIDR) == wrong && get64(b, SH_MPIDR) == (wrong | id));
	assert(one(b, KVM_SET_ONE_REG, SH_MPIDR, &wrong) == -EINVAL);
	assert(get64(b, KVM_REG_ARM_TIMER_CNT) == SH_CNTFRQ);
	set64(a, KVM_REG_ARM_TIMER_CNT, 500);
	set64(b, KVM_REG_ARM_PTIMER_CNT, 300);
	assert(get64(b, KVM_REG_ARM_TIMER_CNT) == 500 && get64(a, KVM_REG_ARM_PTIMER_CNT) == 300);
	set64(b, KVM_REG_ARM_TIMER_CVAL, 123);
	assert(!get64(a, KVM_REG_ARM_TIMER_CVAL));
	set64(b, X(9), 9);
	wakes = state->wait[0].wakes;
	for (unsigned int n = 0; n <= KVM_ARM_IRQ_CPU_FIQ; n++) {
		assert(!irq_line(vm, dest | n, 1));
		assert(state->vm.cpus[id]->irq_lines == (1U << n));
		assert(!state->vm.cpus[0]->irq_lines && state->wait[0].wakes == wakes);
		assert(!irq_line(vm, dest | n, 0));
	}
	code[0] = 0xd4000002; /* HVC */
	code[1] = 0xd503207f; /* WFI */
	code[2] = 0xd53800a8; /* MRS X8, MPIDR_EL1 */
	code[3] = 0xd503207f;
	assert(!region(vm, 0, CODE, code, PAGE_SIZE, 0));
	for (unsigned int pass = 0; pass < 4; pass++) {
		assert(!IO(a, KVM_ARM_VCPU_INIT, &boot));
		set64(a, PC, CODE);
		set64(a, X(0), pass == 0 ? PSCI_0_2_FN64_AFFINITY_INFO :
			      pass == 1 ? PSCI_0_2_FN_CPU_ON :
			      pass == 2 ? PSCI_0_2_FN64_CPU_ON : PSCI_0_2_FN_SYSTEM_RESET);
		set64(a, X(1), id);
		set64(a, X(2), pass ? (1ULL << 32) | (CODE + 8) : 0);
		set64(a, X(3), 0x100000055ULL);
		if (pass == 3) {
			assert(!IO(a, KVM_RUN, 0) && first->exit_reason == KVM_EXIT_SYSTEM_EVENT);
			assert(mp_state(a) == KVM_MP_STATE_STOPPED && mp_state(b) == KVM_MP_STATE_STOPPED);
			break;
		}
		assert(IO(a, KVM_RUN, 0) == -EAGAIN);
		if (pass == 0) {
			assert(get64(a, X(0)) == PSCI_0_2_AFFINITY_LEVEL_OFF);
		} else if (pass == 1) {
			assert(get64(a, X(0)) == PSCI_RET_SUCCESS && mp_state(b) == KVM_MP_STATE_RUNNABLE);
			assert(get64(b, PC) == CODE + 8 && get64(b, X(0)) == 0x55);
			assert(!get64(b, X(9)) && !get64(b, KVM_REG_ARM_TIMER_CVAL));
			assert(IO(b, KVM_RUN, 0) == -EAGAIN && get64(b, X(8)) == (wrong | id));
		} else {
			assert(get64(a, X(0)) == (__u64)PSCI_RET_ALREADY_ON && get64(b, PC) == CODE + 16);
		}
	}
	stats = IO(b, KVM_GET_STATS_FD, 0);
	assert(stats > 0);
	drop(b);
	drop(a);
	drop(vm);
	assert(fds[stats]->ops->read(fds[stats], (char *)&h, sizeof(h), &pos) == sizeof(h));
	pos = h.id_offset;
	assert(fds[stats]->ops->read(fds[stats], name, sizeof(name), &pos) == sizeof(name));
	assert(!strcmp(name, "kvm-42/vcpu-7"));
	drop(stats);
	assert(!owner.refs && !munmap(code, PAGE_SIZE));
	test_ns = 0;
	puts("PASS sparse vCPU IDs, shared clocks, per-CPU lines, PSCI start/reset and stats lifetime");
}

static void test_stats(void)
{
	int vm = IO(0, KVM_CREATE_VM, 0), fd = init_cpu(vm);
	struct kvm_run *run = map_run(fd);
	__u32 *code = new_ram(1);
	struct file *f;
	char bytes[sizeof(struct sh_stats_image) + 1], bulk[sizeof(bytes)];
	loff_t pos = 0, length;
	int vs, cs, cs2;

	fail = NO_MEMORY;
	assert(IO(vm, KVM_GET_STATS_FD, 0) == -ENOMEM);
	fail = NO_FD;
	assert(IO(fd, KVM_GET_STATS_FD, 0) == -EMFILE);
	fail = NO_FILE;
	assert(IO(fd, KVM_GET_STATS_FD, 0) == -ENFILE && !reserved_fd);
	fail = OK;
	assert(fds[fd]->refs == 1 && fds[vm]->refs == 2);
	vs = IO(vm, KVM_GET_STATS_FD, 0);
	cs = IO(fd, KVM_GET_STATS_FD, 0);
	cs2 = IO(fd, KVM_GET_STATS_FD, 0);
	assert(vs > 0 && cs > 0 && cs2 > 0 && cs != cs2);
	assert(!read_stat(vs, "memslot_updates", false) && !read_stat(cs, "instructions", true));
	f = fds[cs];
	fail = NO_MEMORY;
	assert(f->ops->read(f, bytes, sizeof(bytes), &pos) == -ENOMEM && !pos);
	fail = INTERRUPTED;
	assert(f->ops->read(f, bytes, sizeof(bytes), &pos) == -EINTR && !pos);
	fail = OK;
	assert(f->ops->read(f, NULL, 1, &pos) == -EFAULT && !pos);
	assert(!f->ops->read(f, NULL, 0, &pos));
	assert(f->ops->llseek(f, -1, SEEK_SET) == -EINVAL && f->ops->llseek(f, 1, SEEK_END) == -EINVAL);
	length = f->ops->read(f, bulk, sizeof(bulk), &pos);
	assert(length > 0 && length < (loff_t)sizeof(bulk) && pos == length);
	assert(f->ops->llseek(f, 0, SEEK_SET) == 0);
	while (f->pos < length)
		assert(f->ops->read(f, bytes + f->pos, 7, &f->pos) > 0);
	assert(!f->ops->read(f, bytes, 1, &f->pos));
	assert(f->pos == length && !memcmp(bytes, bulk, length));
	code[0] = sh_widths[4];
	assert(!region(vm, 0, CODE, code, PAGE_SIZE, 0));
	assert(region(vm, 0, CODE + 1, code, PAGE_SIZE, 0) == -EINVAL);
	assert(read_stat(vs, "memslot_updates", false) == 1);
	assert(!irq_line(vm, 0, 1) && !irq_line(vm, 0, 1) && !irq_line(vm, 0, 0));
	assert(read_stat(vs, "irq_line_changes", false) == 2);
	set64(fd, PC, CODE);
	set64(fd, X(1), MMIO);
	assert(!IO(fd, KVM_RUN, 0) && run->exit_reason == KVM_EXIT_MMIO);
	assert(read_stat(cs, "mmio_exit_user", true) == 1 && !read_stat(cs2, "instructions", true));
	run->immediate_exit = 1;
	assert(IO(fd, KVM_RUN, 0) == -EINTR && read_stat(cs2, "instructions", true) == 1);
	assert(IO(fd, KVM_RUN, 0) == -EINTR && read_stat(cs, "instructions", true) == 1);
	run->immediate_exit = 0;
	assert(!IO(fd, KVM_RUN, 0) && run->exit_reason == KVM_EXIT_INTERNAL_ERROR);
	assert(!IO(fd, KVM_ARM_VCPU_INIT, &preferred));
	drop(cs2);
	drop(fd);
	drop(vm);
	/* Stats still hold the objects alive, with cumulative data after INIT. */
	assert(owner.refs == 1 && read_stat(cs, "emulation_failures", true) == 1);
	assert(read_stat(cs, "run_calls", true) == 4 && read_stat(cs, "instructions", true) == 1);
	assert(read_stat(vs, "memslot_updates", false) == 1);
	drop(vs);
	assert(owner.refs == 1);
	drop(cs);
	assert(!owner.refs && !munmap(code, PAGE_SIZE));
	puts("PASS stats fd, partial reads, offsets, rollback, MMIO retirement and post-close lifetime");
}

static void test_abort(void)
{
	extern const __u32 sh_mmio[12], sh_handler[16], sh_proto_reply[1];
	const __u64 vbar = ARM64_SYS_REG(3, 0, 12, 0, 0);
	const __u64 esr = ARM64_SYS_REG(3, 0, 5, 2, 0), far = ARM64_SYS_REG(3, 0, 6, 0, 0);
	int vm = IO(0, KVM_CREATE_VM, 0), fd = init_cpu(vm);
	struct kvm_run *run = map_run(fd);
	struct kvm_vcpu_events events = { 0 }, empty = { 0 };
	__u32 *code = new_ram(1);
	__u64 *data = new_ram(1);

	memcpy(code, sh_mmio, sizeof(sh_mmio));
	memcpy(code + 16, sh_proto_reply, sizeof(sh_proto_reply));
	memcpy(code + 0xa00 / 4, sh_handler, sizeof(sh_handler));
	data[0] = CODE + 0x800;
	data[1] = MMIO;
	data[7] = MMIO + 0x1000;
	assert(!region(vm, 0, CODE, code, PAGE_SIZE, KVM_MEM_READONLY));
	assert(!region(vm, 1, DATA, data, PAGE_SIZE, 0));
	set64(fd, PC, CODE);
	set64(fd, X(0), 0xee);
	set64(fd, X(5), DATA);
	set64(fd, X(30), CODE + 64);
	assert(IO(fd, KVM_GET_VCPU_EVENTS, NULL) == -EFAULT);
	assert(IO(fd, KVM_SET_VCPU_EVENTS, NULL) == -EFAULT);
	events.exception.ext_dabt_pending = 1;
	events.exception.serror_pending = 1;
	assert(IO(fd, KVM_SET_VCPU_EVENTS, &events) == -EINVAL);
	assert(!IO(fd, KVM_GET_VCPU_EVENTS, &events) && !memcmp(&events, &empty, sizeof(empty)));
	assert(!IO(fd, KVM_RUN, 0));
	check_mmio(run, true, 4, MMIO, 0x5678);
	assert(!IO(fd, KVM_RUN, 0));
	check_mmio(run, false, 4, MMIO, 0);
	run->mmio.data[0] = 0x78;
	run->mmio.data[1] = 0x56;
	assert(!IO(fd, KVM_RUN, 0));
	check_mmio(run, false, 8, data[7], 0);
	assert(data[2] == 0x5678 && get64(fd, vbar) == data[0]);
	run->mmio.phys_addr = 0xbad;
	memset(run->mmio.data, 0xff, sizeof(run->mmio.data));
	events.exception.ext_dabt_pending = 1;
	for (unsigned int i = 0; i < ARRAY_SIZE(events.exception.pad); i++) {
		events.exception.pad[i] = 1;
		assert(IO(fd, KVM_SET_VCPU_EVENTS, &events) == -EINVAL);
		events.exception.pad[i] = 0;
	}
	for (unsigned int i = 0; i < ARRAY_SIZE(events.reserved); i++) {
		events.reserved[i] = 1;
		assert(IO(fd, KVM_SET_VCPU_EVENTS, &events) == -EINVAL);
		events.reserved[i] = 0;
	}
	assert(!IO(fd, KVM_SET_VCPU_EVENTS, &events));
	assert(IO(fd, KVM_SET_VCPU_EVENTS, &events) == -EINVAL);
	assert(!IO(fd, KVM_GET_VCPU_EVENTS, &events) && !memcmp(&events, &empty, sizeof(empty)));
	assert(get64(fd, esr) == 0x96000010 && get64(fd, far) == data[7]);
	assert(get64(fd, CORE(elr_el1)) == CODE + 32);
	run->immediate_exit = 1;
	check_timer_exit(fd, run, 0, CODE + 0xa00);
	assert(get64(fd, X(0)) == 0xee);
	run->immediate_exit = 0;
	assert(!IO(fd, KVM_RUN, 0));
	check_mmio(run, true, 8, MMIO, 0x55);
	assert(data[3] == 0x33 && data[4] == 0x96000010 && data[5] == CODE + 32 && data[6] == data[7]);
	assert(get64(fd, CORE(elr_el1)) == CODE + 36 && get64(fd, PSTATE) == 0x3c5);
	/* EL0 stores also abort without retiring the instruction. */
	assert(!IO(fd, KVM_ARM_VCPU_INIT, &preferred));
	set64(fd, PC, CODE + 16);
	set64(fd, X(6), MMIO);
	set64(fd, PSTATE, PSR_MODE_EL0t);
	set64(fd, vbar, CODE + 0x800);
	assert(!IO(fd, KVM_RUN, 0));
	check_mmio(run, true, 4, MMIO, 0);
	events.exception.ext_dabt_pending = 1;
	assert(!IO(fd, KVM_SET_VCPU_EVENTS, &events));
	assert(get64(fd, PC) == CODE + 0xc00 && get64(fd, CORE(elr_el1)) == CODE + 16);
	assert(get64(fd, esr) == 0x92000010 && get64(fd, far) == MMIO);
	drop(fd);
	drop(vm);
	assert(!munmap(code, PAGE_SIZE) && !munmap(data, PAGE_SIZE));
	puts("PASS MMIO abort uses private state, original 12+16 words, handler 0x33, return 0x55");
}

static void test_serror(void)
{
	extern const __u32 sh_handler[16];
	int vm = IO(0, KVM_CREATE_VM, 0), fd = init_cpu(vm);
	struct kvm_run *run = map_run(fd);
	struct kvm_vcpu_events events = { 0 }, empty = { 0 };
	__u32 *code = new_ram(1);
	__u64 *data = new_ram(1);

	assert(!region(vm, 0, CODE, code, PAGE_SIZE, 0));
	assert(!region(vm, 1, DATA, data, PAGE_SIZE, 0));
	code[0] = code[1] = code[2] = sh_widths[4];
	memcpy(code + 0xb80 / 4, sh_handler, sizeof(sh_handler));
	set64(fd, PC, CODE);
	set64(fd, ARM64_SYS_REG(3, 0, 12, 0, 0), CODE + 0x800);
	set64(fd, X(1), MMIO);
	set64(fd, X(5), DATA);
	events.exception.serror_pending = 1;
	events.exception.serror_has_esr = 1;
	assert(IO(fd, KVM_SET_VCPU_EVENTS, &events) == -EINVAL);
	assert(!IO(fd, KVM_GET_VCPU_EVENTS, &events) && !memcmp(&events, &empty, sizeof(empty)));
	events.exception.serror_pending = 1;
	assert(!IO(fd, KVM_SET_VCPU_EVENTS, &events));
	assert(!IO(fd, KVM_SET_VCPU_EVENTS, &empty));
	assert(!IO(fd, KVM_RUN, 0));
	check_mmio(run, true, 4, MMIO, 0);
	assert(!IO(fd, KVM_GET_VCPU_EVENTS, &events) && events.exception.serror_pending);
	set64(fd, PSTATE, 0x2c5); /* A = 0 */
	assert(!IO(fd, KVM_RUN, 0));
	check_mmio(run, true, 4, MMIO, 0x77);
	assert(data[3] == 0x77 && data[4] == 0xbe000000 && data[5] == CODE + 4);
	assert(get64(fd, PC) == CODE + 8 && get64(fd, PSTATE) == 0x2c5);
	assert(!IO(fd, KVM_GET_VCPU_EVENTS, &events) && !memcmp(&events, &empty, sizeof(empty)));
	drop(fd);
	drop(vm);
	assert(!munmap(code, PAGE_SIZE) && !munmap(data, PAGE_SIZE));
	puts("PASS SError mask, non-cancellable event, unsupported ESR and alternate handler path 0x77");
}

static void test_nisv(void)
{
	extern const __u32 sh_proto[12];
	int vm = IO(0, KVM_CREATE_VM, 0), fd = init_cpu(vm);
	struct kvm_run *run = map_run(fd);
	struct kvm_enable_cap cap = { .cap = KVM_CAP_ARM_NISV_TO_USER };
	struct kvm_vcpu_events events = { .exception.ext_dabt_pending = 1 };
	__u32 *code = new_ram(1);
	__u64 *data = new_ram(1);

	code[0] = sh_proto[0];  /* STP pre-index */
	code[1] = sh_proto[10]; /* LDP post-index */
	code[2] = sh_widths[4];
	assert(!region(vm, 0, CODE, code, PAGE_SIZE, 0));
	set64(fd, CORE(sp_el1), DATA + 16);
	set64(fd, PC, CODE);
	set64(fd, X(1), MMIO);
	set64(fd, X(29), 0x1234);
	set64(fd, X(30), 0xabcd);
	assert(IO(vm, KVM_ENABLE_CAP, 0) == -EFAULT);
	cap.flags = 1;
	assert(IO(vm, KVM_ENABLE_CAP, &cap) == -EINVAL);
	cap.flags = 0;
	cap.cap = KVM_CAP_ARM_SVE;
	assert(IO(vm, KVM_ENABLE_CAP, &cap) == -EINVAL);
	assert(IO(fd, KVM_RUN, 0) == -ENOSYS && get64(fd, PC) == CODE);
	cap.cap = KVM_CAP_ARM_NISV_TO_USER;
	assert(!IO(vm, KVM_ENABLE_CAP, &cap) && !IO(vm, KVM_ENABLE_CAP, &cap));
	for (int i = 0; i < 2; i++) {
		assert(!IO(fd, KVM_RUN, 0) && run->exit_reason == KVM_EXIT_ARM_NISV);
		assert(run->arm_nisv.esr_iss == 0x47 && run->arm_nisv.fault_ipa == DATA);
		assert(get64(fd, CORE(sp_el1)) == DATA + 16 && get64(fd, PC) == CODE);
	}
	/* Installing a slot retries the original instruction. No MMIO writeback. */
	assert(!region(vm, 1, DATA, data, PAGE_SIZE, 0));
	assert(!IO(fd, KVM_RUN, 0));
	check_mmio(run, true, 4, MMIO, 0);
	assert(data[0] == 0x1234 && data[1] == 0xabcd);
	assert(get64(fd, CORE(sp_el1)) == DATA + 16);
	assert(!region(vm, 1, 0, NULL, 0, 0));
	assert(!IO(fd, KVM_ARM_VCPU_INIT, &preferred));
	set64(fd, CORE(sp_el1), DATA);
	set64(fd, PC, CODE + 4);
	assert(!IO(fd, KVM_RUN, 0) && run->exit_reason == KVM_EXIT_ARM_NISV);
	assert(run->arm_nisv.esr_iss == 7 && run->arm_nisv.fault_ipa == DATA);
	run->arm_nisv.fault_ipa = 0;
	assert(!IO(fd, KVM_SET_VCPU_EVENTS, &events) && get64(fd, CORE(sp_el1)) == DATA);
	assert(get64(fd, ARM64_SYS_REG(3, 0, 6, 0, 0)) == DATA && get64(fd, CORE(elr_el1)) == CODE + 4);
	drop(fd);
	drop(vm);
	assert(!munmap(code, PAGE_SIZE) && !munmap(data, PAGE_SIZE));
	puts("PASS ARM_NISV opt-in, pair load/store, retry after slot repair and abort without writeback");
}

#include "stage1.h"
#include "dirty.h"
#include "alu.h"
#include "compiler.h"

int main(void)
{
	test_files();
	test_init();
	test_registers();
	test_slots();
	test_programs();
	test_widths();
	test_base_hints();
	test_virtual_id();
	test_ctr_access();
	test_run_edges();
	test_join();
	test_readonly();
	test_proto();
	test_el1mmio();
	test_ioeventfd();
	test_counter_limit();
	test_deadlines();
	test_timers();
	test_timer_insns();
	test_irq_lines();
	test_power_init();
	test_idle();
	test_psci();
	test_smp();
	test_stats();
	test_abort();
	test_serror();
	test_nisv();
	test_stage1();
	test_dirty();
	test_alu();
	test_bitmasks();
	test_compiler();
	assert(!owner.refs && !other.refs);
	for (unsigned int i = 0; i < ARRAY_SIZE(fds); i++)
		assert(!fds[i]);
	printf("PASS offline ARM64 KVM ABI, page size %lu, kvm_run %zu, kvm_regs %zu\n",
	       (unsigned long)PAGE_SIZE, sizeof(struct kvm_run), sizeof(struct kvm_regs));
	return 0;
}
