// SPDX-License-Identifier: GPL-2.0
/* Freestanding /dev/kvm checks. Only the test initramfs builds the PID 1 code. */
#include <stddef.h>
#include <asm/unistd.h>
#include <linux/errno.h>
#include <linux/fcntl.h>
#include <linux/kvm.h>
#include <linux/mman.h>
#include <linux/reboot.h>
#include <linux/utsname.h>
#include <linux/stat.h>
#ifndef SH_DEVICE
#include <generated/utsrelease.h>
#else
#include <linux/perf_event.h>
#endif

#define PAGE 4096UL
#define RAM 0x400000UL
#define DEVICE 0x10000000UL
#define CORE(member) (KVM_REG_ARM64 | KVM_REG_ARM_CORE | KVM_REG_SIZE_U64 | \
		      KVM_REG_ARM_CORE_REG(member))

static long sys6(long nr, long a, long b, long c, long d, long e, long f)
{
	register long x0 asm("x0") = a, x1 asm("x1") = b, x2 asm("x2") = c;
	register long x3 asm("x3") = d, x4 asm("x4") = e, x5 asm("x5") = f;
	register long x8 asm("x8") = nr;

	asm volatile("svc #0" : "+r"(x0) : "r"(x1), "r"(x2), "r"(x3), "r"(x4),
		     "r"(x5), "r"(x8) : "memory", "cc");
	return x0;
}
#define SYS(name, a, b, c) sys6(__NR_##name, (long)(a), (long)(b), (long)(c), 0, 0, 0)
#define IO(fd, cmd, ptr) SYS(ioctl, fd, cmd, ptr)
#define OPEN(name, mode) SYS(openat, AT_FDCWD, name, mode)
#define CLOSE(fd) CHECK(SYS(close, fd, 0, 0), 0)

static int equal(const char *a, const char *b)
{
	while (*a && *a == *b)
		a++, b++;
	return *a == *b;
}

static void print(const char *s)
{
	unsigned long n = 0;

	while (s[n])
		n++;
	SYS(write, 1, s, n);
}

static void number(long n)
{
	char buf[24], *s = buf + sizeof(buf);
	unsigned long v = n < 0 ? 0UL - n : (unsigned long)n;

	*--s = 0;
	do {
		*--s = '0' + v % 10;
		v /= 10;
	} while (v);
	if (n < 0)
		*--s = '-';
	print(s);
}

static __attribute__((noreturn)) void finish(void)
{
#ifndef SH_DEVICE
	SYS(reboot, LINUX_REBOOT_MAGIC1, LINUX_REBOOT_MAGIC2, LINUX_REBOOT_CMD_POWER_OFF);
#endif
	SYS(exit_group, 1, 0, 0);
	__builtin_unreachable();
}

static __attribute__((noreturn)) void fail(int line, const char *expr, long got)
{
	print("FAIL el1kvm Linux test line ");
	number(line);
	print("  ");
	print(expr);
	print(" returned ");
	number(got);
	print("\n");
	finish();
}
#define CHECK(expr, expected) do { long result_ = (long)(expr); \
	if (result_ != (long)(expected)) fail(__LINE__, #expr, result_); } while (0)
#define FD(expr) ({ long fd_ = (expr); if (fd_ < 0) fail(__LINE__, #expr, fd_); (int)fd_; })

static void set_reg(int fd, __u64 id, __u64 value)
{
	struct kvm_one_reg reg = { .id = id, .addr = (unsigned long)&value };

	CHECK(IO(fd, KVM_SET_ONE_REG, &reg), 0);
}

static __u64 get_reg(int fd, __u64 id)
{
	__u64 value;
	struct kvm_one_reg reg = { .id = id, .addr = (unsigned long)&value };

	CHECK(IO(fd, KVM_GET_ONE_REG, &reg), 0);
	return value;
}

static long pread_at(int fd, void *p, unsigned long size, unsigned long offset)
{
	return sys6(__NR_pread64, fd, (long)p, size, offset, 0, 0);
}

static __u64 metric(int fd, const char *name)
{
	struct kvm_stats_header h;
	struct kvm_stats_desc desc;
	char key[64];
	__u64 value;

	CHECK(pread_at(fd, &h, sizeof(h), 0), sizeof(h));
	CHECK(h.name_size && h.name_size <= sizeof(key) && h.num_desc <= 128, 1);
	for (unsigned int i = 0; i < h.num_desc; i++) {
		unsigned long offset = h.desc_offset + i * (sizeof(desc) + h.name_size);

		CHECK(pread_at(fd, &desc, sizeof(desc), offset), sizeof(desc));
		CHECK(pread_at(fd, key, h.name_size, offset + sizeof(desc)), h.name_size);
		CHECK(key[h.name_size - 1], 0);
		if (!equal(key, name))
			continue;
		CHECK(desc.size, 1);
		CHECK(pread_at(fd, &value, sizeof(value), h.data_offset + desc.offset), sizeof(value));
		return value;
	}
	fail(__LINE__, name, -ENOENT);
}

static void check_owner(int vm, int cpu)
{
	long pid = SYS(clone, 17 /* SIGCHLD */, 0, 0);
	int status;

	if (!pid) {
		int ok = IO(vm, KVM_CHECK_EXTENSION, KVM_CAP_ONE_REG) == -EIO &&
			 IO(cpu, KVM_RUN, 0) == -EIO;

		SYS(exit_group, !ok, 0, 0);
		__builtin_unreachable();
	}
	CHECK(pid > 0, 1);
	CHECK(SYS(wait4, pid, &status, 0), pid);
	CHECK(status, 0);
}

/* Only retry an expired EL1 time slice. WFI is a separate, checked exit. */
static unsigned int slices;

static long run_until_exit(int cpu, int stats)
{
	long ret;

	for (;;) {
		ret = IO(cpu, KVM_RUN, 0);
#if SH_NATIVE
		if (ret == -EAGAIN && metric(stats, "el1_timeslices") == slices + 1) {
			print("KVM_RUN slice ended at offset ");
			number(get_reg(cpu, CORE(regs.pc)) - RAM);
			print(" entries ");
			number(metric(stats, "el1_entries"));
			print(" fetches ");
			number(metric(stats, "el1_fetch_faults"));
			print(" data faults ");
			number(metric(stats, "el1_data_faults"));
			print("\n");
			CHECK(++slices <= 16, 1);
			continue;
		}
#else
		(void)stats;
#endif
		return ret;
	}
}

static void exercise(void)
{
	extern const __u32 payload[10];
	__u32 *ram = (void *)sys6(__NR_mmap, 0, 2 * PAGE, PROT_READ | PROT_WRITE,
				  MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	struct kvm_userspace_memory_region region = {
		.flags = KVM_MEM_LOG_DIRTY_PAGES, .guest_phys_addr = RAM,
		.userspace_addr = (unsigned long)ram, .memory_size = 2 * PAGE,
	};
	struct kvm_vcpu_init init;
	struct kvm_irq_level irq = { .irq = KVM_ARM_IRQ_CPU_IRQ, .level = 1 };
	__u64 bits, count;
	struct kvm_dirty_log log = { .dirty_bitmap = &bits };
	struct kvm_ioeventfd event = { .flags = KVM_IOEVENTFD_FLAG_DATAMATCH,
		.datamatch = 12, .addr = DEVICE + 4, .len = 4 };
	struct kvm_run *run;
	int dev, vm, cpu, stats;

	if ((long)ram < 0)
		fail(__LINE__, "RAM mmap", (long)ram);
	dev = FD(OPEN("/dev/kvm", O_RDWR | O_CLOEXEC));
	CHECK(IO(dev, KVM_GET_API_VERSION, 0), 12);
	CHECK(IO(dev, KVM_GET_VCPU_MMAP_SIZE, 0), PAGE);
	vm = FD(IO(dev, KVM_CREATE_VM, 0));
	CLOSE(dev);
	CHECK(IO(vm, KVM_ARM_PREFERRED_TARGET, &init), 0);
	init.features[0] = 1U << KVM_ARM_VCPU_PSCI_0_2;
	cpu = FD(IO(vm, KVM_CREATE_VCPU, 0));
	CHECK(IO(cpu, KVM_ARM_VCPU_INIT, &init), 0);
	stats = FD(IO(cpu, KVM_GET_STATS_FD, 0));
	run = (void *)sys6(__NR_mmap, 0, PAGE, PROT_READ | PROT_WRITE, MAP_SHARED, cpu, 0);
	if ((long)run < 0)
		fail(__LINE__, "mmap", (long)run);
	check_owner(vm, cpu);
	for (unsigned int i = 0; i < sizeof(payload) / 4; i++)
		ram[i] = payload[i];
	CHECK(IO(vm, KVM_SET_USER_MEMORY_REGION, &region), 0);
	event.fd = FD(SYS(eventfd2, 0, O_NONBLOCK | O_CLOEXEC, 0));
	CHECK(IO(vm, KVM_IOEVENTFD, &event), 0);
	set_reg(cpu, CORE(regs.pc), RAM);
	set_reg(cpu, CORE(regs.regs[0]), 5);
	set_reg(cpu, CORE(regs.regs[1]), DEVICE);
	set_reg(cpu, CORE(regs.regs[3]), RAM + PAGE);
	CHECK(run_until_exit(cpu, stats), 0);
	CHECK(run->exit_reason, KVM_EXIT_MMIO);
	CHECK(run->mmio.phys_addr, DEVICE + 8);
	CHECK(run->mmio.len, 4);
	CHECK(run->mmio.is_write, 0);
	CHECK(SYS(read, event.fd, &count, sizeof(count)), sizeof(count));
	CHECK(count, 1);
	event.flags |= KVM_IOEVENTFD_FLAG_DEASSIGN;
	CHECK(IO(vm, KVM_IOEVENTFD, &event), 0);
	CLOSE(event.fd);
	run->mmio.data[0] = 0x34;
	run->mmio.data[1] = 0x12;
	run->immediate_exit = 1;
	CHECK(IO(cpu, KVM_RUN, 0), -EINTR);
	CHECK(get_reg(cpu, CORE(regs.regs[2])), 0x1234);
	CHECK(get_reg(cpu, CORE(regs.pc)), RAM + 12);
	run->immediate_exit = 0;
	CHECK(run_until_exit(cpu, stats), 0);
	CHECK(run->exit_reason, KVM_EXIT_MMIO);
	CHECK(run->mmio.phys_addr, DEVICE + 12);
	CHECK(run->mmio.is_write, 1);
	CHECK(run->mmio.len, 4);
	CHECK(run->mmio.data[0] | run->mmio.data[1] << 8, 0x1235);
	CHECK(ram[PAGE / 4 + 1], 0x1235);
	CHECK(IO(vm, KVM_GET_DIRTY_LOG, &log), 0);
	CHECK(bits, 2);
	CHECK(IO(vm, KVM_GET_DIRTY_LOG, &log), 0);
	CHECK(bits, 0);
	CHECK(run_until_exit(cpu, stats), -EAGAIN);
	CHECK(metric(stats, "wfi_exit_stat"), 1);
	CHECK(get_reg(cpu, CORE(regs.pc)), RAM + 28);
	/* The WFI page is pinned and executable. Replace the HVA without
	 * changing memslots, PC or any register, then resume on the new bytes. */
#if SH_NATIVE
	{
		extern const __u32 replacement[4];

		CHECK(metric(stats, "el1_host_invalidations"), 0);
		CHECK(sys6(__NR_mmap, (long)ram, PAGE, PROT_READ | PROT_WRITE,
			   MAP_FIXED | MAP_PRIVATE | MAP_ANONYMOUS, -1, 0), ram);
		for (unsigned int i = 0; i < sizeof(replacement) / 4; i++)
			ram[7 + i] = replacement[i];
	}
#endif
	CHECK(IO(vm, KVM_IRQ_LINE, &irq), 0);
	CLOSE(vm);
	CHECK(run_until_exit(cpu, stats), 0);
	CHECK(run->exit_reason, KVM_EXIT_SYSTEM_EVENT);
	CHECK(run->system_event.type, KVM_SYSTEM_EVENT_SHUTDOWN);
#if SH_NATIVE
	CHECK(get_reg(cpu, CORE(regs.regs[4])), 0x5a7e);
	CHECK(metric(stats, "el1_host_invalidations"), 1);
	print("PASS el1kvm live code remap at unchanged HVA, GPA and PC\n");
#endif
	CLOSE(cpu);
	CHECK(run->system_event.type, KVM_SYSTEM_EVENT_SHUTDOWN);
	CHECK(SYS(munmap, run, PAGE, 0), 0);
#if SH_NATIVE
	CHECK(metric(stats, "el1_entries") > 0, 1);
	CHECK(metric(stats, "el1_code_pages"), 2);
	CHECK(metric(stats, "el1_sys_traps"), 2);
#else
	CHECK(metric(stats, "instructions"), 10);
#endif
	CHECK(metric(stats, "run_calls"), 5 + slices);
	CHECK(metric(stats, "mmio_exit_kernel"), 1);
	CHECK(metric(stats, "mmio_exit_user"), 2);
	CHECK(metric(stats, "system_events"), 1);
	CLOSE(stats);
	CHECK(SYS(munmap, ram, 2 * PAGE, 0), 0);
	print("PASS el1kvm real ioctl, mmap, mm ownership, IOEVENTFD, MMIO, dirty RAM, WFI, PSCI and stats\n");
}

#if SH_NATIVE
/* Hold two views warm across bitmap ioctls. A real MMIO exit advances
 * the loop without resetting either vCPU or invalidating its mappings. */
struct dirty_cpu {
	int fd, stats;
	struct kvm_run *run;
	__u64 fetch, maps, auto_fetch, auto_maps;
};

static void dirty_pair(struct dirty_cpu *cpus)
{
	for (int i = 0; i < 2; ++i) {
		struct dirty_cpu *c = &cpus[i];

		slices = metric(c->stats, "el1_timeslices");
		CHECK(run_until_exit(c->fd, c->stats), 0);
		CHECK(c->run->exit_reason, KVM_EXIT_MMIO);
		CHECK(c->run->mmio.phys_addr, DEVICE);
		CHECK(c->run->mmio.is_write, 1);
		CHECK(c->run->mmio.len, 8);
		CHECK(c->run->mmio.data[0], i + 1);
	}
}

static void dirty_bits(int vm, __u64 first, __u64 tail, __u64 alias)
{
	__u64 bits[2];
	struct kvm_dirty_log log = { .dirty_bitmap = bits };

	CHECK(IO(vm, KVM_GET_DIRTY_LOG, &log), 0);
	CHECK(bits[0], first);
	CHECK(bits[1], tail);
	log.slot = 1;
	CHECK(IO(vm, KVM_GET_DIRTY_LOG, &log), 0);
	CHECK(bits[0], alias);
}

static void exercise_dirty(void)
{
	extern const __u32 dirty_loop[5];
	struct dirty_cpu cpus[2];
	__u64 empty_tables;
	int stats;
	struct kvm_vcpu_init init;
	static struct kvm_enable_cap cap = { .cap = KVM_CAP_MANUAL_DIRTY_LOG_PROTECT2,
		.args = { KVM_DIRTY_LOG_MANUAL_PROTECT_ENABLE | KVM_DIRTY_LOG_INITIALLY_SET } };
	__u64 mask[2] = { ~0ULL, ~0ULL };
	struct kvm_clear_dirty_log clear = { .num_pages = 67, .dirty_bitmap = mask };
	struct kvm_dirty_log bad = { 0 };
	__u32 *ram = (void *)sys6(__NR_mmap, 0, 67 * PAGE, PROT_READ | PROT_WRITE,
				 MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	struct kvm_userspace_memory_region slot = { .guest_phys_addr = RAM,
		.userspace_addr = (unsigned long)ram, .memory_size = 67 * PAGE, .flags = KVM_MEM_LOG_DIRTY_PAGES };
	int dev = FD(OPEN("/dev/kvm", O_RDWR | O_CLOEXEC)), vm = FD(IO(dev, KVM_CREATE_VM, 0));

	CLOSE(dev);
	CHECK((long)ram >= 0, 1);
	for (int i = 0; i < 5; ++i)
		ram[i] = dirty_loop[i];
	CHECK(IO(vm, KVM_ENABLE_CAP, &cap), 0);
	CHECK(IO(vm, KVM_SET_USER_MEMORY_REGION, &slot), 0);
	slot.slot = 1;
	slot.guest_phys_addr = RAM + 128 * PAGE;
	slot.userspace_addr += 65 * PAGE;
	slot.memory_size = PAGE;
	CHECK(IO(vm, KVM_SET_USER_MEMORY_REGION, &slot), 0);
	dirty_bits(vm, ~0ULL, 7, 1);
	CHECK(IO(vm, KVM_CLEAR_DIRTY_LOG, &clear), 0);
	clear.slot = 1;
	clear.num_pages = 1;
	CHECK(IO(vm, KVM_CLEAR_DIRTY_LOG, &clear), 0);
	dirty_bits(vm, 0, 0, 0);
	CHECK(IO(vm, KVM_ARM_PREFERRED_TARGET, &init), 0);
	for (int i = 0; i < 2; ++i) {
		struct dirty_cpu *c = &cpus[i];
		int fd = FD(IO(vm, KVM_CREATE_VCPU, i));

		CHECK(IO(fd, KVM_ARM_VCPU_INIT, &init), 0);
		c->fd = fd;
		c->stats = FD(IO(fd, KVM_GET_STATS_FD, 0));
		c->run = (void *)sys6(__NR_mmap, 0, PAGE, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
		CHECK((long)c->run >= 0, 1);
		set_reg(fd, CORE(regs.pc), RAM);
		set_reg(fd, CORE(regs.regs[0]), RAM + 65 * PAGE);
		set_reg(fd, CORE(regs.regs[1]), slot.guest_phys_addr);
		set_reg(fd, CORE(regs.regs[2]), RAM + 66 * PAGE);
		set_reg(fd, CORE(regs.regs[3]), i + 1);
		set_reg(fd, CORE(regs.regs[4]), DEVICE);
	}
	stats = FD(IO(vm, KVM_GET_STATS_FD, 0));
	empty_tables = metric(stats, "el1_pt_pages");
	CHECK(empty_tables > 0, 1);
	CHECK(metric(stats, "el1_pinned_pages"), 0);
	CHECK(metric(stats, "el1_ghost_pages"), 0);
	dirty_pair(cpus);
	CHECK(ram[65 * PAGE / 4], 2);
	CHECK(ram[66 * PAGE / 4], 2);
	dirty_bits(vm, 0, 6, 1);
	dirty_bits(vm, 0, 6, 1);
	clear.slot = 0;
	clear.first_page = 64;
	clear.num_pages = 3;
	clear.dirty_bitmap = NULL;
	CHECK(IO(vm, KVM_CLEAR_DIRTY_LOG, &clear), -EFAULT);
	clear.dirty_bitmap = mask;
	mask[0] = ~7ULL; /* ignored tail bits */
	CHECK(IO(vm, KVM_CLEAR_DIRTY_LOG, &clear), 0);
	dirty_bits(vm, 0, 6, 1);
	dirty_pair(cpus);
	mask[0] |= 2; /* only page 65, including every writable alias */
	CHECK(IO(vm, KVM_CLEAR_DIRTY_LOG, &clear), 0);
	dirty_bits(vm, 0, 4, 1);
	dirty_pair(cpus);
	dirty_bits(vm, 0, 6, 1);
	cap.args[0] = 0;
	CHECK(IO(vm, KVM_ENABLE_CAP, &cap), 0);
	CHECK(IO(vm, KVM_GET_DIRTY_LOG, &bad), -EFAULT);
	for (int i = 0; i < 2; ++i) {
		cpus[i].fetch = metric(cpus[i].stats, "el1_fetch_faults");
		cpus[i].maps = metric(cpus[i].stats, "el1_ram_maps");
	}
	for (int pass = 0; pass < 16; pass++) {
		dirty_bits(vm, 0, 6, 1);
		dirty_bits(vm, 0, 0, 0);
		dirty_pair(cpus);
	}
	dirty_bits(vm, 0, 6, 1);
	for (int i = 0; i < 2; ++i) {
		struct dirty_cpu *c = &cpus[i];

		c->auto_fetch = metric(c->stats, "el1_fetch_faults") - c->fetch;
		c->auto_maps = metric(c->stats, "el1_ram_maps") - c->maps;
		print("CPU"); number(i);
		print(" manual fetch="); number(c->fetch);
		print(" maps="); number(c->maps);
		print(", 16 auto rounds +fetch="); number(c->auto_fetch);
		print(" +maps="); number(c->auto_maps); print("\n");
		CHECK(SYS(munmap, c->run, PAGE, 0), 0);
		CLOSE(c->stats);
		CLOSE(c->fd);
	}
	/* Two GPAs alias one page. Two vCPUs share one code pair. */
	CHECK(metric(stats, "el1_pinned_pages"), 3);
	CHECK(metric(stats, "el1_ghost_pages"), 2);
	CHECK(metric(stats, "el1_pt_pages") > empty_tables, 1);
	slot.memory_size = 0;
	CHECK(IO(vm, KVM_SET_USER_MEMORY_REGION, &slot), 0);
	CHECK(metric(stats, "el1_pinned_pages"), 0);
	CHECK(metric(stats, "el1_ghost_pages"), 0);
	CHECK(metric(stats, "el1_pt_pages"), empty_tables);
	CLOSE(stats);
	CLOSE(vm);
	CHECK(SYS(munmap, ram, 67 * PAGE, 0), 0);
	slices = 0;
	for (int i = 0; i < 2; ++i) {
		CHECK(cpus[i].fetch, 1);
		CHECK(cpus[i].maps, 3 + 2);
		CHECK(cpus[i].auto_fetch, 0);
		CHECK(cpus[i].auto_maps, 16 * 3);
	}
	print("PASS el1kvm selective dirty reprotection, aliases, partial tail, failed copies and retained code\n");
}

static void exercise_ic(void)
{
	extern const __u32 ic_driver[], ic_driver_end[], ic_functions[5];
	__u32 *ram = (void *)sys6(__NR_mmap, 0, 3 * PAGE, PROT_READ | PROT_WRITE,
				  MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	struct kvm_userspace_memory_region region = {
		.guest_phys_addr = RAM, .userspace_addr = (unsigned long)ram, .memory_size = 3 * PAGE,
	};
	struct kvm_vcpu_init init;
	struct kvm_run *run;
	int dev, vm, cpu, stats;

	CHECK((long)ram >= 0, 1);
	slices = 0;
	dev = FD(OPEN("/dev/kvm", O_RDWR | O_CLOEXEC));
	vm = FD(IO(dev, KVM_CREATE_VM, 0));
	CLOSE(dev);
	CHECK(IO(vm, KVM_ARM_PREFERRED_TARGET, &init), 0);
	init.features[0] = 1U << KVM_ARM_VCPU_PSCI_0_2;
	cpu = FD(IO(vm, KVM_CREATE_VCPU, 0));
	CHECK(IO(cpu, KVM_ARM_VCPU_INIT, &init), 0);
	stats = FD(IO(cpu, KVM_GET_STATS_FD, 0));
	run = (void *)sys6(__NR_mmap, 0, PAGE, PROT_READ | PROT_WRITE, MAP_SHARED, cpu, 0);
	CHECK((long)run >= 0, 1);
	CHECK((unsigned long)ic_driver_end - (unsigned long)ic_driver <= PAGE, 1);
	for (unsigned int i = 0; i < ((unsigned long)ic_driver_end - (unsigned long)ic_driver) / 4; i++)
		ram[i] = ic_driver[i];
	ram[PAGE / 4] = ic_functions[0];
	ram[PAGE / 4 + 1] = ic_functions[1];
	CHECK(IO(vm, KVM_SET_USER_MEMORY_REGION, &region), 0);
	region.userspace_addr += PAGE;
	region.memory_size = PAGE;
	for (region.slot = 1; region.slot <= 2; region.slot++) {
		region.guest_phys_addr = RAM + (2 + region.slot) * PAGE;
		CHECK(IO(vm, KVM_SET_USER_MEMORY_REGION, &region), 0);
	}
	set_reg(cpu, CORE(regs.pc), RAM);
	set_reg(cpu, CORE(regs.regs[0]), RAM + 2 * PAGE);
	set_reg(cpu, CORE(regs.regs[1]), RAM + 2 * PAGE + 64);
	set_reg(cpu, CORE(regs.regs[2]), RAM + PAGE);
	set_reg(cpu, CORE(regs.regs[3]), RAM + 3 * PAGE);
	set_reg(cpu, CORE(regs.regs[4]), RAM + 4 * PAGE);
	set_reg(cpu, CORE(regs.regs[5]), DEVICE);
	set_reg(cpu, CORE(regs.regs[10]), ic_functions[4]);
	for (unsigned int i = 0; i < 2; i++) {
		CHECK(run_until_exit(cpu, stats), 0);
		CHECK(run->exit_reason, KVM_EXIT_MMIO);
		CHECK(run->mmio.phys_addr, DEVICE);
		CHECK(run->mmio.is_write, 1);
		CHECK(run->mmio.len, 4);
		CHECK(run->mmio.data[0], 22 * (i + 1));
		CHECK(get_reg(cpu, CORE(regs.regs[0])), RAM + 2 * PAGE);
		CHECK(get_reg(cpu, CORE(regs.regs[1])), RAM + 2 * PAGE + 64);
		ram[PAGE / 4] = ic_functions[2 + i];
	}
	CHECK(run_until_exit(cpu, stats), 0);
	CHECK(run->exit_reason, KVM_EXIT_SYSTEM_EVENT);
	CHECK(run->system_event.type, KVM_SYSTEM_EVENT_SHUTDOWN);
	CHECK(get_reg(cpu, CORE(regs.regs[8])), 66);
	CHECK(get_reg(cpu, CORE(regs.regs[11])), 88);
	CHECK(ram[PAGE / 4], ic_functions[4]);
	CHECK(metric(stats, "el1_ic_reloads"), 2);
	CHECK(metric(stats, "el1_code_writes"), 1);
	CHECK(metric(stats, "el1_fast_ic") > 0, 1);
	CHECK(metric(stats, "el1_fast_ic") + metric(stats, "el1_sys_ic"), 69);
	CHECK(metric(stats, "el1_fast_tlbi") + metric(stats, "el1_sys_tlbi"), 2);
	CHECK(metric(stats, "el1_sys_tlbi") >= 1, 1);
	CHECK(metric(stats, "el1_fast_indirect"), 16);
	CHECK(metric(stats, "el1_host_invalidations"), 0);
	CHECK(SYS(munmap, run, PAGE, 0), 0);
	CLOSE(stats);
	CLOSE(cpu);
	CLOSE(vm);
	CHECK(SYS(munmap, ram, 3 * PAGE, 0), 0);
	print("PASS el1kvm IC IVAU / IALLU, in-place VMM writes and guest stores across three GPAs\n");
}

static void exercise_tlbi(int cpu, int stats, struct kvm_vcpu_init *init, __u64 *ram, __u64 va)
{
	extern const __u32 tlbi_driver[], tlbi_driver_end[];
	unsigned long len = (unsigned long)tlbi_driver_end - (unsigned long)tlbi_driver;
	__u64 operand = 0xa55a000000000000ULL | (((va >> 12) + 2) & ((1ULL << 44) - 1));
	__u64 slow = metric(stats, "el1_sys_tlbi"), fast = metric(stats, "el1_fast_tlbi");
	__u64 data = metric(stats, "el1_data_faults");
	__u64 mrs = metric(stats, "el1_fast_mrs"), slow_mrs = metric(stats, "el1_sys_mrs");

	CHECK(IO(cpu, KVM_ARM_VCPU_INIT, init), 0);
	CHECK(len < PAGE, 1);
	for (unsigned int i = 0; i < len / 4; ++i)
		((__u32 *)ram)[3 * PAGE / 4 + i] = tlbi_driver[i];
	ram[1025] = ram[1028] = RAM + 4 * PAGE + 0x703;
	ram[1029] = RAM + 2 * PAGE + 0x703;
	ram[2048] = 0x1111;
	ram[2560] = 0x2222;
	set_reg(cpu, ARM64_SYS_REG(3, 0, 2, 0, 1), RAM);
	set_reg(cpu, ARM64_SYS_REG(3, 0, 2, 0, 2), 0x32b5593519ULL);
	set_reg(cpu, ARM64_SYS_REG(3, 0, 1, 0, 0), 1);
	set_reg(cpu, CORE(regs.pc), va);
	set_reg(cpu, CORE(regs.regs[1]), operand);
	set_reg(cpu, CORE(regs.regs[2]), va);
	set_reg(cpu, CORE(regs.regs[3]), va + 5 * PAGE);
	set_reg(cpu, CORE(regs.regs[4]), RAM + 5 * PAGE + 0x703);
	set_reg(cpu, CORE(regs.regs[6]), RAM);
	CHECK(run_until_exit(cpu, stats), 0);
	CHECK(get_reg(cpu, CORE(regs.regs[8])), 0x1111);
	CHECK(get_reg(cpu, CORE(regs.regs[9])), 0x2222);
	CHECK(get_reg(cpu, CORE(regs.regs[10])), 0x2222);
	CHECK(get_reg(cpu, CORE(regs.regs[11])), 0x2222);
	CHECK(get_reg(cpu, CORE(regs.regs[13])), 1); /* NZCV */
	CHECK(get_reg(cpu, CORE(regs.regs[14])), operand + 1);
	CHECK(get_reg(cpu, CORE(regs.regs[15])), operand);
	CHECK(get_reg(cpu, CORE(regs.regs[16])), 1);
	CHECK(get_reg(cpu, CORE(regs.regs[30])), operand + 2);
	CHECK(metric(stats, "el1_data_faults") - data, 6);
	fast = metric(stats, "el1_fast_tlbi") - fast;
	slow = metric(stats, "el1_sys_tlbi") - slow;
	mrs = metric(stats, "el1_fast_mrs") - mrs;
	slow_mrs = metric(stats, "el1_sys_mrs") - slow_mrs;
	/* Allow physical interrupts to split a run. Sharing a counter would
	 * force every alternating pair down the slow path. */
	CHECK(fast > 135 && mrs > 135, 1);
	CHECK(fast + slow, 6 + 273 + 4 + 1);
	CHECK(mrs + slow_mrs, 270);
	CHECK(metric(stats, "el1_fast_ic"), 0);
	CHECK(metric(stats, "system_events"), 2);
	CHECK(metric(stats, "emulation_failures"), 0);
	print("PASS el1kvm TLBI across inactive roots, range bounds, guest PTE replacement, refault, NZCV and counts\n");
}

static void exercise_high(void)
{
	extern const __u32 high_driver[], high_driver_end[];
	const __u64 va = 0xffffffc008000000ULL;
	__u64 *ram = (void *)sys6(__NR_mmap, 0, 6 * PAGE, PROT_READ | PROT_WRITE,
				  MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	struct kvm_userspace_memory_region region = {
		.guest_phys_addr = RAM, .userspace_addr = (unsigned long)ram, .memory_size = 6 * PAGE,
	};
	struct kvm_vcpu_init init;
	int dev, vm, cpu, stats;

	CHECK((long)ram >= 0, 1);
	slices = 0;
	dev = FD(OPEN("/dev/kvm", O_RDWR | O_CLOEXEC));
	vm = FD(IO(dev, KVM_CREATE_VM, 0));
	CLOSE(dev);
	CHECK(IO(vm, KVM_ARM_PREFERRED_TARGET, &init), 0);
	init.features[0] = 1U << KVM_ARM_VCPU_PSCI_0_2;
	cpu = FD(IO(vm, KVM_CREATE_VCPU, 0));
	CHECK(IO(cpu, KVM_ARM_VCPU_INIT, &init), 0);
	stats = FD(IO(cpu, KVM_GET_STATS_FD, 0));
	ram[(va >> 30) & 511] = RAM + PAGE + 3;
	ram[512 + ((va >> 21) & 511)] = RAM + 2 * PAGE + 3;
	ram[1024] = RAM + 3 * PAGE + 0x783;
	ram[1025] = RAM + 4 * PAGE + 0x703;
	CHECK((unsigned long)high_driver_end - (unsigned long)high_driver < PAGE, 1);
	for (unsigned int i = 0; i < ((unsigned long)high_driver_end - (unsigned long)high_driver) / 4; i++)
		((__u32 *)ram)[3 * PAGE / 4 + i] = high_driver[i];
	CHECK(IO(vm, KVM_SET_USER_MEMORY_REGION, &region), 0);
	set_reg(cpu, ARM64_SYS_REG(3, 0, 2, 0, 1), RAM);
	set_reg(cpu, ARM64_SYS_REG(3, 0, 2, 0, 2), 0x32b5593519ULL);
	set_reg(cpu, ARM64_SYS_REG(3, 0, 1, 0, 0), 1);
	set_reg(cpu, CORE(regs.pc), va);
	set_reg(cpu, CORE(regs.regs[1]), va + PAGE);
	set_reg(cpu, CORE(regs.regs[2]), va + 64);
	set_reg(cpu, CORE(regs.regs[3]), ((va + PAGE) >> 12) & ((1ULL << 44) - 1));
	set_reg(cpu, CORE(regs.regs[4]), 0xacabffcc000004d2ULL);
	set_reg(cpu, CORE(regs.sp), 0x123456789abcdef0ULL);
	set_reg(cpu, CORE(regs.regs[5]), 0xfedcba9876543210ULL);
	CHECK(run_until_exit(cpu, stats), 0);
	CHECK(get_reg(cpu, CORE(regs.regs[8])), 0xacabffcc000004d3ULL);
	CHECK(get_reg(cpu, CORE(regs.regs[9])), 0x123456789abcdef0ULL);
	CHECK(get_reg(cpu, CORE(regs.regs[10])), 0xacabffcc000004d3ULL);
	CHECK(get_reg(cpu, CORE(regs.regs[18])), 0xfedcba9876543210ULL);
	CHECK(get_reg(cpu, CORE(regs.sp)), 0xfedcba9876543210ULL);
	CHECK(ram[2048], 0xacabffcc000004d3ULL);
	/* A full counter can hand a read back to C, never to the IC count. */
	CHECK(metric(stats, "el1_fast_mrs") > 0, 1);
	CHECK(metric(stats, "el1_fast_mrs") + metric(stats, "el1_sys_tls"), 274 + 2);
	CHECK(metric(stats, "el1_fast_ic"), 0);
	CHECK(metric(stats, "el1_fast_daif"), 0);
	CHECK(metric(stats, "el1_fast_indirect"), 2);
	CHECK(metric(stats, "el1_sys_tlbi"), 1);
	CHECK(metric(stats, "el1_data_faults"), 2);
	CHECK(metric(stats, "system_events"), 1);
	CHECK(metric(stats, "emulation_failures"), 0);
	exercise_tlbi(cpu, stats, &init, ram, va);
	CLOSE(stats);
	CLOSE(cpu);
	CLOSE(vm);
	CHECK(SYS(munmap, ram, 6 * PAGE, 0), 0);
	print("PASS el1kvm TTBR1 kernel VA, indirect calls, TLS, TLBI and refault\n");
}

static void exercise_sysregs(int cpu, int stats, struct kvm_vcpu_init *init, __u32 *ram)
{
	extern const __u32 sys_driver[], sys_driver_end[];
	const __u64 sctlr = ARM64_SYS_REG(3, 0, 1, 0, 0);
	const __u64 dczid = ARM64_SYS_REG(3, 3, 0, 0, 7);
	unsigned long len = (unsigned long)sys_driver_end - (unsigned long)sys_driver;

	CHECK(len < PAGE, 1);
	for (unsigned int h = 0; h < 2; ++h) {
		__u64 slow = metric(stats, "el1_sys_mrs"), fast = metric(stats, "el1_fast_mrs");
		__u64 before = 0xc50078ULL | (1ULL << 35), after = before ^ 4;

		CHECK(IO(cpu, KVM_ARM_VCPU_INIT, init), 0);
		for (unsigned int i = 0; i < len / 4; ++i)
			ram[i] = sys_driver[i];
		set_reg(cpu, CORE(regs.pc), RAM);
		set_reg(cpu, CORE(regs.pstate), 0x3c4 | h);
		set_reg(cpu, sctlr, before);
		set_reg(cpu, CORE(regs.regs[6]), after);
		CHECK(run_until_exit(cpu, stats), 0);
		CHECK(get_reg(cpu, CORE(regs.regs[7])), before);
		CHECK(get_reg(cpu, CORE(regs.regs[18])), after);
		CHECK(get_reg(cpu, sctlr), after);
		CHECK(get_reg(cpu, CORE(regs.regs[30])), get_reg(cpu, dczid));
		CHECK(get_reg(cpu, CORE(regs.regs[9])), 0xd53b00fe); /* MRS X30, DCZID_EL0 */
		CHECK(get_reg(cpu, CORE(regs.regs[10])), 1); /* NZCV preserved */
		CHECK(metric(stats, "el1_sys_mrs") - slow, h ? 0 : 3);
		CHECK(metric(stats, "el1_fast_mrs") - fast, h ? 3 : 0);
	}
	print("PASS el1kvm SCTLR refresh, DCZID constant, original bytes and EL1t/EL1h accounting\n");
}

static void exercise_el0_query(int cpu, int stats, struct kvm_vcpu_init *init, __u32 *ram)
{
	extern const __u32 el0_query[], el0_query_end[], absent_sysreg[], absent_sysreg_end[];
	unsigned long len = (unsigned long)el0_query_end - (unsigned long)el0_query;
	struct kvm_run *run = (void *)sys6(__NR_mmap, 0, PAGE, PROT_READ | PROT_WRITE, MAP_SHARED, cpu, 0);
	__u64 failures = metric(stats, "emulation_failures"), eret = metric(stats, "el1_sys_eret");

	CHECK((long)run >= 0 && len < PAGE, 1);
	CHECK(IO(cpu, KVM_ARM_VCPU_INIT, init), 0);
	for (unsigned int i = 0; i < len / 4; ++i)
		ram[i] = el0_query[i];
	set_reg(cpu, ARM64_SYS_REG(3, 0, 12, 0, 0), RAM);
	set_reg(cpu, CORE(regs.pc), RAM);
	set_reg(cpu, CORE(regs.pstate), 0x600003c0);
	set_reg(cpu, CORE(regs.regs[2]), DEVICE);
	set_reg(cpu, CORE(regs.regs[9]), 0x1234);
	CHECK(run_until_exit(cpu, stats), 0);
	CHECK(run->exit_reason, KVM_EXIT_MMIO);
	CHECK(run->mmio.phys_addr, DEVICE);
	CHECK(run->mmio.is_write, 1);
	CHECK(run->mmio.data[0], 0x93);
	CHECK(get_reg(cpu, CORE(regs.regs[10])), 1 << 25);
	CHECK(get_reg(cpu, CORE(regs.regs[11])), RAM);
	CHECK(get_reg(cpu, CORE(regs.regs[12])), 0x600003c0);
	CHECK(get_reg(cpu, CORE(regs.regs[13])), 0x1234);
	CHECK(get_reg(cpu, CORE(regs.pstate)), 0x600003c0);
	CHECK(metric(stats, "emulation_failures"), failures);
	CHECK(metric(stats, "el1_sys_eret") - eret, 1);
	print("PASS el1kvm EL0 ID read, guest EL1 undefined vector, original ELR and ERET\n");

	len = (unsigned long)absent_sysreg_end - (unsigned long)absent_sysreg;
	CHECK(len < PAGE, 1);
	CHECK(IO(cpu, KVM_ARM_VCPU_INIT, init), 0);
	for (unsigned int i = 0; i < len / 4; ++i)
		ram[i] = absent_sysreg[i];
	set_reg(cpu, ARM64_SYS_REG(3, 0, 12, 0, 0), RAM);
	set_reg(cpu, CORE(regs.pc), RAM);
	set_reg(cpu, CORE(regs.regs[2]), DEVICE);
	CHECK(run_until_exit(cpu, stats), 0);
	CHECK(run->exit_reason, KVM_EXIT_MMIO);
	CHECK(run->mmio.phys_addr, DEVICE);
	CHECK(run->mmio.is_write, 1);
	CHECK(get_reg(cpu, ARM64_SYS_REG(3, 0, 0, 7, 0)), 0x0f000002);
	CHECK(get_reg(cpu, CORE(regs.regs[9])), 0x0f000002);
	CHECK(get_reg(cpu, CORE(regs.regs[10])), 1 << 25);
	CHECK(get_reg(cpu, CORE(regs.regs[11])), RAM + 8);
	CHECK(get_reg(cpu, CORE(regs.regs[12])), 0x3c5);
	CHECK(get_reg(cpu, CORE(regs.regs[13])), 2);
	CHECK(metric(stats, "emulation_failures"), failures);
	CHECK(metric(stats, "el1_sys_eret") - eret, 3);
	CHECK(SYS(munmap, run, PAGE, 0), 0);
	print("PASS el1kvm MMFR0 4 KiB, absent MRS/MSR, two guest UNDEF returns and MMIO\n");
}

static void exercise_el0_cache(int cpu, int stats, struct kvm_vcpu_init *init, __u32 *ram)
{
	/* Compare the exact trapped ISS, including CRm and Rt. Never let UCI
	 * grant access to the privileged by-VA or whole-cache operations. */
	static const __u32 ops[] = { 0xd50b7b22, 0xd50b7a22, 0xd50b7e22, 0xd50b7522,
				     0xd5087622, 0xd508751f, 0xd508711f };
	struct kvm_run *run = (void *)sys6(__NR_mmap, 0, PAGE, PROT_READ | PROT_WRITE, MAP_SHARED, cpu, 0);
	__u64 failures = metric(stats, "emulation_failures");

	CHECK((long)run >= 0, 1);
	for (unsigned int i = 0; i < sizeof(ops) / sizeof(*ops); ++i) {
		for (unsigned int uci = 0; uci < 2; ++uci) {
			__u32 iss = 0x6212dc40 | (((ops[i] >> 8) & 15) << 1);
			int completed = uci && i < 4;

			CHECK(IO(cpu, KVM_ARM_VCPU_INIT, init), 0);
			ram[0] = ops[i];
			ram[1] = 0xd4000001; /* SVC #0 if maintenance completed */
			ram[0x400 / 4] = 0xf9000062; /* STR X2, [X3] in the EL0 vector */
			set_reg(cpu, ARM64_SYS_REG(3, 0, 12, 0, 0), RAM);
			set_reg(cpu, ARM64_SYS_REG(3, 0, 1, 0, 0), 0xc50078 | (uci << 26));
			set_reg(cpu, CORE(regs.pc), RAM);
			set_reg(cpu, CORE(regs.pstate), 0x3c0);
			set_reg(cpu, CORE(regs.regs[2]), RAM + 64);
			set_reg(cpu, CORE(regs.regs[3]), DEVICE);
			CHECK(run_until_exit(cpu, stats), 0);
			CHECK(run->exit_reason, KVM_EXIT_MMIO);
			CHECK(run->mmio.phys_addr, DEVICE);
			CHECK(get_reg(cpu, CORE(elr_el1)), RAM + (completed ? 8 : 0));
			CHECK(get_reg(cpu, ARM64_SYS_REG(3, 0, 5, 2, 0)),
			      i >= 4 ? 1U << 25 : completed ? 0x56000000 : iss);
			CHECK(get_reg(cpu, CORE(regs.regs[2])), RAM + 64);
		}
	}
	CHECK(metric(stats, "emulation_failures"), failures);
	CHECK(SYS(munmap, run, PAGE, 0), 0);
	print("PASS el1kvm EL0 UCI, DC CVAU/CVAC/CIVAC, IC IVAU, SYS64 and privileged UNDEF\n");
}

static void exercise_el0_ld1(int cpu, int stats, struct kvm_vcpu_init *init, __u32 *ram)
{
	extern const __u32 el0_ld1[], el0_ld1_end[];
	unsigned long len = (unsigned long)el0_ld1_end - (unsigned long)el0_ld1;
	struct kvm_run *run = (void *)sys6(__NR_mmap, 0, PAGE, PROT_READ | PROT_WRITE, MAP_SHARED, cpu, 0);
	__u64 failures = metric(stats, "emulation_failures");
	__u64 mixed = metric(stats, "el1_mixed_reads");

	CHECK((long)run >= 0 && len < 128, 1);
	CHECK(IO(cpu, KVM_ARM_VCPU_INIT, init), 0);
	for (unsigned int i = 0; i < len / 4; ++i)
		ram[i] = el0_ld1[i];
	CHECK(ram[0], 0x4c402d52);
	for (unsigned int i = 0; i < 20; ++i)
		ram[32 + i] = 0xd503207f + i; /* first word is WFI, rewritten on fetch */
	for (unsigned int i = 0; i < 40; ++i)
		ram[64 + i] = ~0U;
	set_reg(cpu, ARM64_SYS_REG(3, 0, 1, 0, 2), 3 << 20);
	set_reg(cpu, CORE(regs.pc), RAM);
	set_reg(cpu, CORE(regs.pstate), 0x3c0);
	set_reg(cpu, CORE(regs.regs[2]), DEVICE);
	set_reg(cpu, CORE(regs.regs[10]), RAM + 128);
	set_reg(cpu, CORE(regs.regs[11]), RAM + 256);
	set_reg(cpu, CORE(regs.regs[12]), 32);
	CHECK(run_until_exit(cpu, stats), 0);
	CHECK(run->exit_reason, KVM_EXIT_MMIO);
	CHECK(run->mmio.phys_addr, DEVICE);
	CHECK(run->mmio.is_write, 1);
	CHECK(get_reg(cpu, CORE(regs.regs[10])), RAM + 192);
	CHECK(get_reg(cpu, CORE(regs.regs[11])), RAM + 400);
	for (unsigned int i = 0; i < 16; ++i)
		CHECK(ram[64 + i], ram[32 + i]);
	for (unsigned int i = 0; i < 12; ++i)
		CHECK(ram[80 + i], i % 4 < 2 ? ram[32 + i / 4 * 2 + i % 4] : 0);
	for (unsigned int i = 0; i < 8; ++i)
		CHECK(ram[92 + i], ram[40 + i]);
	for (unsigned int i = 0; i < 4; ++i)
		CHECK(ram[100 + i], i < 2 ? ram[48 + i] : 0);
	CHECK(metric(stats, "emulation_failures"), failures);
	CHECK(metric(stats, "el1_mixed_reads") - mixed, 4);
	CHECK(SYS(munmap, run, PAGE, 0), 0);
	print("PASS el1kvm EL0 same-page LD1/ST1, 1..4 registers, wrap, zero extension and writeback\n");
}

static void exercise_el0_zero(int cpu, int stats, struct kvm_vcpu_init *init, __u32 *ram)
{
	extern const __u32 el0_zero[], el0_zero_end[];
	unsigned long len = (unsigned long)el0_zero_end - (unsigned long)el0_zero;
	struct kvm_run *run = (void *)sys6(__NR_mmap, 0, PAGE, PROT_READ | PROT_WRITE, MAP_SHARED, cpu, 0);

	CHECK((long)run >= 0 && len < 128, 1);
	for (unsigned int dze = 0; dze <= 1; dze++) {
		__u64 zva = metric(stats, "el1_sys_zva");
		__u64 fast = metric(stats, "el1_fast_mrs");

		CHECK(IO(cpu, KVM_ARM_VCPU_INIT, init), 0);
		for (unsigned int i = 0; i < len / 4; ++i)
			ram[i] = el0_zero[i];
		for (unsigned int i = 31; i <= 48; i++)
			ram[i] = 0x12345678;
		set_reg(cpu, ARM64_SYS_REG(3, 0, 1, 0, 0), 0xc50078 | (dze << 14));
		set_reg(cpu, CORE(regs.pc), RAM);
		set_reg(cpu, CORE(regs.pstate), 0x3c0);
		set_reg(cpu, CORE(regs.regs[2]), DEVICE);
		set_reg(cpu, CORE(regs.regs[4]), RAM + 159);
		set_reg(cpu, CORE(regs.regs[8]), 0x1234);
		set_reg(cpu, ARM64_SYS_REG(3, 3, 13, 0, 2), 0x7654);
		set_reg(cpu, ARM64_SYS_REG(3, 0, 13, 0, 4), 0xabcd);
		set_reg(cpu, CORE(regs.regs[30]), RAM + 4);
		CHECK(run_until_exit(cpu, stats), 0);
		CHECK(run->exit_reason, KVM_EXIT_MMIO);
		CHECK(run->mmio.phys_addr, DEVICE);
		CHECK(run->mmio.is_write, 1);
		CHECK(run->mmio.data[0], dze ? 4 : 20);
		CHECK(get_reg(cpu, CORE(regs.regs[5])), dze ? 4 : 20);
		CHECK(get_reg(cpu, CORE(regs.regs[6])), 1);
		CHECK(get_reg(cpu, CORE(regs.regs[30])), RAM + 4);
		CHECK(metric(stats, "el1_sys_zva") - zva, dze);
		CHECK(metric(stats, "el1_fast_mrs") - fast, 2);
		CHECK(get_reg(cpu, CORE(regs.regs[0])), 0x7654);
		CHECK(get_reg(cpu, CORE(regs.regs[7])), 0x1234);
		CHECK(get_reg(cpu, ARM64_SYS_REG(3, 0, 13, 0, 4)), 0xabcd);
		for (unsigned int i = 31; i <= 48; i++)
			CHECK(ram[i], dze && i >= 32 && i < 48 ? 0 : 0x12345678);
	}
	CHECK(SYS(munmap, run, PAGE, 0), 0);
	print("PASS el1kvm EL0 TLS refresh, HINTs, DCZID.DZP, DZE and aligned 64-byte DC ZVA\n");
}

static void exercise_counter(int cpu, int stats, struct kvm_vcpu_init *init, __u32 *ram)
{
	extern const __u32 counter_driver[], counter_driver_end[];
	extern const __u32 deadline_driver[], deadline_driver_end[], deadline_poll[];
	unsigned long len = (unsigned long)counter_driver_end - (unsigned long)counter_driver;
	const __u64 voff = 1ULL << 44, poff = 1ULL << 49, loops = 256;
	__u64 fast = metric(stats, "el1_fast_counter"), full = metric(stats, "el1_sys_counter");
	__u64 fast_mrs = metric(stats, "el1_fast_mrs"), mrs = fast_mrs + metric(stats, "el1_sys_mrs");
	struct kvm_run *run;

	CHECK(len < PAGE, 1);
	run = (void *)sys6(__NR_mmap, 0, PAGE, PROT_READ | PROT_WRITE, MAP_SHARED, cpu, 0);
	CHECK((long)run >= 0, 1);
	CHECK(IO(cpu, KVM_ARM_VCPU_INIT, init), 0);
	for (unsigned int i = 0; i < len / 4; ++i)
		ram[i] = counter_driver[i];
	set_reg(cpu, CORE(regs.pc), RAM);
	set_reg(cpu, CORE(regs.regs[4]), loops);
	set_reg(cpu, KVM_REG_ARM_TIMER_CNT, voff);
	set_reg(cpu, KVM_REG_ARM_PTIMER_CNT, poff);
	CHECK(run_until_exit(cpu, stats), 0);
	CHECK(run->exit_reason, KVM_EXIT_SYSTEM_EVENT);
	CHECK(get_reg(cpu, CORE(regs.regs[4])), 0);
	CHECK(get_reg(cpu, CORE(regs.regs[5])) >= voff, 1);
	CHECK(get_reg(cpu, CORE(regs.regs[6])) >= get_reg(cpu, CORE(regs.regs[5])), 1);
	CHECK(get_reg(cpu, CORE(regs.regs[9])), 0xc50078);
	CHECK(get_reg(cpu, CORE(regs.regs[30])) > get_reg(cpu, CORE(regs.regs[6])), 1);
	CHECK(get_reg(cpu, CORE(regs.regs[30])) <= get_reg(cpu, KVM_REG_ARM_TIMER_CNT), 1);
	CHECK(get_reg(cpu, CORE(regs.regs[7])), 0xc50078);
	CHECK(get_reg(cpu, CORE(regs.regs[8])) >= poff, 1);
	CHECK(get_reg(cpu, CORE(regs.regs[8])) <= get_reg(cpu, KVM_REG_ARM_PTIMER_CNT), 1);
	CHECK(metric(stats, "el1_fast_mrs") - fast_mrs, 2);
	CHECK(metric(stats, "el1_fast_mrs") + metric(stats, "el1_sys_mrs") - mrs, 2);
	fast = metric(stats, "el1_fast_counter") - fast;
	full = metric(stats, "el1_sys_counter") - full;
	CHECK(fast + full, 4 * loops + 3);
	CHECK(full >= (4 * loops) / 33 + 3, 1); /* includes the physical read */
	print("PASS el1kvm CNTVCT monotonicity, NZCV, offsets and accounting, fast ");
	number(fast);
	print(" full ");
	number(full);
	print("\n");

	len = (unsigned long)deadline_driver_end - (unsigned long)deadline_driver;
	CHECK(len < PAGE, 1);
	for (int p = 0; p < 2; ++p) {
		__u64 poll = RAM + (unsigned long)deadline_poll - (unsigned long)deadline_driver;
		__u64 ctl = p ? KVM_REG_ARM_PTIMER_CTL : KVM_REG_ARM_TIMER_CTL;
		__u64 pc;

		CHECK(IO(cpu, KVM_ARM_VCPU_INIT, init), 0);
		for (unsigned int i = 0; i < len / 4; ++i)
			ram[i] = deadline_driver[i];
		set_reg(cpu, CORE(regs.pc), RAM);
		set_reg(cpu, CORE(regs.regs[2]), p);
		CHECK(run_until_exit(cpu, stats), -EINTR);
		CHECK(run->exit_reason, KVM_EXIT_INTR);
		CHECK(run->s.regs.device_irq_level, p ? KVM_ARM_DEV_EL1_PTIMER : KVM_ARM_DEV_EL1_VTIMER);
		CHECK(get_reg(cpu, ctl), 5);
		pc = get_reg(cpu, CORE(regs.pc));
		CHECK(pc == poll || pc == poll + 4 || (!p && pc == poll - 12), 1);
		set_reg(cpu, ctl, 0);
		CHECK(run_until_exit(cpu, stats), -EINTR);
		CHECK(run->exit_reason, KVM_EXIT_INTR);
		CHECK(run->s.regs.device_irq_level, 0);
		CHECK(get_reg(cpu, CORE(regs.pc)), pc);
	}
	CHECK(SYS(munmap, run, PAGE, 0), 0);
	print("PASS el1kvm virtual and physical timer assertions and deassertions while polling\n");
}

/* Run the same code below and above the 38-bit vector shortcut.
 * Both addresses are valid guest IPAs with the stage-1 MMU off. */
static void exercise_branches(int vm, int cpu, int stats, struct kvm_vcpu_init *init, __u32 *ram)
{
	extern const __u32 branch_driver[], branch_driver_end[], branch_zero[], branch_zero_ops[];
	unsigned long len = (unsigned long)branch_driver_end - (unsigned long)branch_driver;
	struct kvm_userspace_memory_region alias = {
		.slot = 1, .guest_phys_addr = 1ULL << 38,
		.userspace_addr = (unsigned long)ram, .memory_size = PAGE,
	};

	CHECK(len < PAGE, 1);
	CHECK(IO(vm, KVM_SET_USER_MEMORY_REGION, &alias), 0);
	for (int slow = 0; slow < 2; slow++) {
		__u64 all = metric(stats, "el1_indirect"), fast = metric(stats, "el1_fast_indirect");

		CHECK(IO(cpu, KVM_ARM_VCPU_INIT, init), 0);
		for (unsigned int i = 0; i < len / 4; ++i)
			ram[i] = branch_driver[i];
		set_reg(cpu, CORE(regs.pc), slow ? alias.guest_phys_addr : RAM);
		CHECK(run_until_exit(cpu, stats), 0);
		CHECK(get_reg(cpu, CORE(regs.regs[5])), 93);
		CHECK(metric(stats, "el1_indirect") - all, 93);
		CHECK(metric(stats, "el1_fast_indirect") - fast, slow ? 0 : 93);
	}
	/* XZR targets IPA zero. Keep the branch itself at RAM so a link
	 * relative to the destination alias would be caught. */
	alias.guest_phys_addr = 0;
	CHECK(IO(vm, KVM_SET_USER_MEMORY_REGION, &alias), 0);
	for (unsigned int i = 0; i < 3; i++) {
		__u64 fast = metric(stats, "el1_fast_indirect");
		__u64 pc = RAM + (unsigned long)&branch_zero_ops[i] - (unsigned long)branch_zero;

		CHECK(IO(cpu, KVM_ARM_VCPU_INIT, init), 0);
		for (unsigned int j = 0; j < (pc - RAM) / 4 + 1; j++)
			ram[j] = branch_zero[j];
		set_reg(cpu, CORE(regs.pc), pc);
		set_reg(cpu, CORE(regs.regs[30]), 37);
		CHECK(run_until_exit(cpu, stats), 0);
		CHECK(get_reg(cpu, CORE(regs.regs[5])), 17);
		CHECK(get_reg(cpu, CORE(regs.regs[6])), 0);
		CHECK(get_reg(cpu, CORE(regs.regs[30])), i == 2 ? pc + 4 : 37);
		CHECK(metric(stats, "el1_fast_indirect") - fast, 1);
	}
	print("PASS el1kvm BR/RET/BLR X0-X30 and XZR, link, NZCV, vector and 39-bit fallback\n");
}

static void exercise_mask(void)
{
	extern const __u32 mask_driver[], mask_driver_end[], mask_resume[];
	extern const __u32 restricted_ops[7];
	__u32 *ram = (void *)sys6(__NR_mmap, 0, PAGE, PROT_READ | PROT_WRITE,
				  MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	struct kvm_userspace_memory_region region = {
		.guest_phys_addr = RAM, .userspace_addr = (unsigned long)ram, .memory_size = PAGE,
	};
	struct kvm_irq_level irq = { .irq = KVM_ARM_IRQ_CPU_IRQ, .level = 1 };
	struct kvm_vcpu_init init;
	unsigned long len = (unsigned long)mask_driver_end - (unsigned long)mask_driver;
	int dev, vm, cpu, stats;

	CHECK((long)ram >= 0 && len < PAGE, 1);
	slices = 0;
	dev = FD(OPEN("/dev/kvm", O_RDWR | O_CLOEXEC));
	vm = FD(IO(dev, KVM_CREATE_VM, 0));
	CLOSE(dev);
	CHECK(IO(vm, KVM_ARM_PREFERRED_TARGET, &init), 0);
	init.features[0] = 1U << KVM_ARM_VCPU_PSCI_0_2;
	cpu = FD(IO(vm, KVM_CREATE_VCPU, 0));
	CHECK(IO(cpu, KVM_ARM_VCPU_INIT, &init), 0);
	stats = FD(IO(cpu, KVM_GET_STATS_FD, 0));
	for (unsigned int i = 0; i < len / 4; ++i)
		ram[i] = mask_driver[i];
	CHECK(IO(vm, KVM_SET_USER_MEMORY_REGION, &region), 0);
	set_reg(cpu, CORE(regs.pc), RAM);
	set_reg(cpu, ARM64_SYS_REG(3, 0, 12, 0, 0), RAM + 0x800);
	CHECK(run_until_exit(cpu, stats), -EAGAIN);
	CHECK(metric(stats, "wfi_exit_stat"), 1);
	CHECK(get_reg(cpu, CORE(regs.pstate)) & 0x3c0, 0x280);
	CHECK(get_reg(cpu, CORE(regs.regs[1])), 0xcafe);
	CHECK(metric(stats, "el1_fast_daif"), 5 + 62 + 3 + 140 + 1);
	CHECK(metric(stats, "el1_fast_indirect"), 0);
	CHECK(metric(stats, "el1_fast_ic"), 0);
	CHECK(IO(vm, KVM_IRQ_LINE, &irq), 0);
	CHECK(run_until_exit(cpu, stats), 0);
	CHECK(get_reg(cpu, CORE(regs.regs[4])), 0x1111);
	CHECK(get_reg(cpu, CORE(regs.regs[5])), 0);
	CHECK(get_reg(cpu, CORE(regs.regs[6])), RAM + (unsigned long)mask_resume - (unsigned long)mask_driver);
	CHECK(get_reg(cpu, CORE(regs.regs[7])) & 0x3c0, 0x200);
	CHECK(get_reg(cpu, CORE(regs.regs[8])), 0x3c0);
	CHECK(metric(stats, "el1_sys_daif"), 1);
	CHECK(metric(stats, "el1_fast_daif"), 212);
	CHECK(metric(stats, "irq_injections"), 1);
	CHECK(metric(stats, "system_events"), 1);
	CHECK(metric(stats, "emulation_failures"), 0);
	irq.level = 0;
	CHECK(IO(vm, KVM_IRQ_LINE, &irq), 0);
	/* SP_EL0 is unavailable when selected as the EL1t stack. EL0 must
	 * never consume the virtual EL1h literal page or the DAIF shortcut. */
	for (unsigned int i = 0; i < sizeof(restricted_ops) / sizeof(*restricted_ops); ++i) {
		struct kvm_run *run;

		CHECK(IO(cpu, KVM_ARM_VCPU_INIT, &init), 0);
		ram[0] = restricted_ops[i];
		set_reg(cpu, CORE(regs.pc), RAM);
		set_reg(cpu, CORE(regs.pstate), 0x3c0 | (i ? 0 : 4));
		set_reg(cpu, CORE(regs.regs[4]), 0x5555);
		run = (void *)sys6(__NR_mmap, 0, PAGE, PROT_READ | PROT_WRITE, MAP_SHARED, cpu, 0);
		CHECK((long)run >= 0, 1);
		CHECK(run_until_exit(cpu, stats), 0);
		CHECK(run->exit_reason, KVM_EXIT_INTERNAL_ERROR);
		CHECK(run->internal.suberror, KVM_INTERNAL_ERROR_EMULATION);
		CHECK(get_reg(cpu, CORE(regs.pc)), RAM);
		CHECK(get_reg(cpu, CORE(regs.regs[4])), 0x5555);
		CHECK(SYS(munmap, run, PAGE, 0), 0);
	}
	CHECK(metric(stats, "el1_fast_daif"), 212);
	CHECK(metric(stats, "el1_fast_mrs"), 0);
	CHECK(metric(stats, "el1_fast_tlbi"), 0);
	CHECK(metric(stats, "el1_fast_counter"), 0);
	CHECK(metric(stats, "emulation_failures"), 7);
	print("PASS el1kvm EL1t and EL0 register and TLBI access checks\n");
	exercise_sysregs(cpu, stats, &init, ram);
	exercise_counter(cpu, stats, &init, ram);
	exercise_el0_query(cpu, stats, &init, ram);
	exercise_el0_zero(cpu, stats, &init, ram);
	exercise_el0_ld1(cpu, stats, &init, ram);
	exercise_el0_cache(cpu, stats, &init, ram);
	exercise_branches(vm, cpu, stats, &init, ram);
	CLOSE(stats);
	CLOSE(cpu);
	CLOSE(vm);
	CHECK(SYS(munmap, ram, PAGE, 0), 0);
	print("PASS el1kvm DAIF X0-X30, ZR, immediate masks, NZCV, packed counts and pending IRQ\n");
}
#endif

#ifdef SH_DEVICE
static long thread_ns(void)
{
	long t[2];

	CHECK(SYS(clock_gettime, 3 /* CLOCK_THREAD_CPUTIME_ID */, t, 0), 0);
	return t[0] * 1000000000L + t[1];
}

/* Separate freestanding entry selected by --branches. Keep setup, stats
 * and result validation outside the timed KVM_RUN loop. */
void branch_benchmark(void)
{
	extern const __u32 branch_loops[], branch_loops_end[], loop_direct[], loop_ret[];
	extern const __u32 loop_br3[], loop_br29[], loop_blr3[], loop_blr29[];
	static const struct {
		const char *name;
		const __u32 *entry;
	} cases[] = {
		{ "direct", loop_direct }, { "ret", loop_ret }, { "br3", loop_br3 },
		{ "br29", loop_br29 }, { "blr3", loop_blr3 }, { "blr29", loop_blr29 },
	};
	const unsigned int count = sizeof(cases) / sizeof(*cases), loops = 262144;
	/* Count this thread in both EL0 and EL1. Skip the cycle metric if
	 * unavailable, and never extrapolate multiplexed samples. */
	static struct perf_event_attr attr = {
		.size = sizeof(attr), .type = PERF_TYPE_HARDWARE, .config = PERF_COUNT_HW_CPU_CYCLES,
		.read_format = PERF_FORMAT_TOTAL_TIME_ENABLED | PERF_FORMAT_TOTAL_TIME_RUNNING,
		.disabled = 1,
	};
	int pmu = sys6(__NR_perf_event_open, (long)&attr, 0, -1, -1, 0, 0);
	unsigned long len = (unsigned long)branch_loops_end - (unsigned long)branch_loops;
	__u32 *ram = (void *)sys6(__NR_mmap, 0, PAGE, PROT_READ | PROT_WRITE,
				  MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	struct kvm_userspace_memory_region region = {
		.guest_phys_addr = RAM, .userspace_addr = (unsigned long)ram, .memory_size = PAGE,
	};
	struct kvm_vcpu_init init;
	int dev = FD(OPEN("/dev/kvm", O_RDWR | O_CLOEXEC));
	int vm = FD(IO(dev, KVM_CREATE_VM, 0));
	int cpu = FD(IO(vm, KVM_CREATE_VCPU, 0));
	int stats = FD(IO(cpu, KVM_GET_STATS_FD, 0));
	struct kvm_run *run = (void *)sys6(__NR_mmap, 0, PAGE, PROT_READ | PROT_WRITE, MAP_SHARED, cpu, 0);

	CHECK((long)ram >= 0 && (long)run >= 0 && len < PAGE, 1);
	CHECK(IO(vm, KVM_ARM_PREFERRED_TARGET, &init), 0);
	init.features[0] = 1U << KVM_ARM_VCPU_PSCI_0_2;
	for (unsigned int i = 0; i < len / 4; ++i)
		ram[i] = branch_loops[i];
	CHECK(IO(vm, KVM_SET_USER_MEMORY_REGION, &region), 0);
	for (unsigned int round = 0; round < 7; ++round) {
		for (unsigned int i = 0; i < count; ++i) {
			unsigned int k = (i + round) % count;
			unsigned long offset = (unsigned long)cases[k].entry - (unsigned long)branch_loops;
			__u64 initial = metric(stats, "el1_fast_indirect"), all = metric(stats, "el1_indirect");
			__u64 timeslices = metric(stats, "el1_timeslices"), cycles = 0;
			long start, ns, ret, retries = 0;

			CHECK(IO(cpu, KVM_ARM_VCPU_INIT, &init), 0);
			CHECK(offset < len, 1);
			set_reg(cpu, CORE(regs.pc), RAM + offset);
			set_reg(cpu, CORE(regs.regs[4]), loops);
			if (pmu >= 0)
				CHECK(IO(pmu, PERF_EVENT_IOC_ENABLE, 0), 0);
			start = thread_ns();
			do {
				ret = IO(cpu, KVM_RUN, 0);
			} while (ret == -EAGAIN && ++retries < 1000);
			ns = thread_ns() - start;
			if (pmu >= 0) {
				struct { __u64 value, enabled, running; } sample;

				CHECK(IO(pmu, PERF_EVENT_IOC_DISABLE, 0), 0);
				CHECK(SYS(read, pmu, &sample, sizeof(sample)), sizeof(sample));
				if (sample.enabled == sample.running)
					cycles = sample.value;
				CHECK(IO(pmu, PERF_EVENT_IOC_RESET, 0), 0);
			}
			CHECK(ret, 0);
			CHECK(run->exit_reason, KVM_EXIT_SYSTEM_EVENT);
			CHECK(get_reg(cpu, CORE(regs.regs[4])), 0);
			CHECK(metric(stats, "el1_timeslices") - timeslices, retries);
			CHECK(metric(stats, "el1_indirect") - all, k ? loops : 0);
			CHECK(metric(stats, "el1_fast_indirect") - initial, k ? loops : 0);
			print(round ? "sample " : "warmup ");
			number(round);
			print(" ");
			print(cases[k].name);
			print(" loops ");
			number(loops);
			print(" thread_ns ");
			number(ns);
			print(" cycles ");
			number(cycles);
			print("\n");
		}
	}
	SYS(exit_group, 0, 0, 0);
	__builtin_unreachable();
}

void _start(void)
{
	exercise();
	exercise_dirty();
	exercise_ic();
	exercise_high();
	exercise_mask();
	SYS(exit_group, 0, 0, 0);
	__builtin_unreachable();
}
#else
/* The generated array contains only the arguments for this test case.
 * The child has its own Linux /dev/kvm. No adapter or alternate device.
 */
static void nested(void)
{
	static char *env[] = { "LD_LIBRARY_PATH=/lib", "HOME=/tmp", "TMPDIR=/tmp", 0 };
	static char *argv[] = {
#include "qemu_args.h"
		0
	};
	long pid;
	int status;

	CHECK(SYS(mount, "sysfs", "/sys", "sysfs"), 0);
	pid = SYS(clone, 17 /* SIGCHLD */, 0, 0);
	if (!pid) {
		long ret = SYS(execve, "/qemu", argv, env);

		print("execve returned ");
		number(ret);
		print("\n");
		SYS(exit_group, 127, 0, 0);
		__builtin_unreachable();
	}
	CHECK(pid > 0, 1);
	CHECK(SYS(wait4, pid, &status, 0), pid);
	CHECK(status, 0);
}

void _start(void)
{
	struct new_utsname uts;
	struct statx st;
	int module;

	/* This program belongs only in our generated test initramfs. */
	if (SYS(getpid, 0, 0, 0) != 1 || SYS(uname, &uts, 0, 0) || !equal(uts.release, UTS_RELEASE)) {
		SYS(exit_group, 126, 0, 0);
		__builtin_unreachable();
	}
	print("Linux test guest " UTS_RELEASE "\n");
	CHECK(SYS(mount, "devtmpfs", "/dev", "devtmpfs"), 0);
	CHECK(SYS(mount, "proc", "/proc", "proc"), 0);
	CHECK(OPEN("/dev/kvm", O_RDONLY), -ENOENT);
	module = FD(OPEN("/el1kvm.ko", O_RDONLY | O_CLOEXEC));
	CHECK(SYS(finit_module, module, "", 0), 0);
	CLOSE(module);
	CHECK(sys6(__NR_statx, AT_FDCWD, (long)"/dev/kvm", AT_SYMLINK_NOFOLLOW,
		   STATX_BASIC_STATS, (long)&st, 0), 0);
	CHECK(st.stx_mode, S_IFCHR | 0600);
	CHECK(st.stx_rdev_major, 10);
	CHECK(st.stx_rdev_minor, 232);
	print("PASS /dev/kvm direct character device 10:232 mode 0600\n");
	exercise();
#if SH_NATIVE
	exercise_dirty();
	exercise_ic();
	exercise_high();
	exercise_mask();
#endif
	nested();
	CHECK(SYS(delete_module, "el1kvm", O_NONBLOCK, 0), 0);
	CHECK(OPEN("/dev/kvm", O_RDONLY), -ENOENT);
	print("PASS el1kvm unloaded in test guest\n");
	finish();
}
#endif
