// SPDX-License-Identifier: GPL-2.0-only
/* Short live tests. Reuse exactly the UAPI and counter reader from test-ko-kvm. */
#include <stdbool.h>
#define main kvm_regression_main
#include "test-ko-kvm.c"
#undef main

#define VA 0x40000000ULL
#define GAP (512UL * 4096)
#define ITERS 100000U

enum irq_mode { MASKED, UNMASKED, TIMER, GROUP, GROUP_TIMER, GROUP_MASKED_TIMER };

static void sample(int fd, const char *name, uint32_t word, unsigned int copies,
		   unsigned int data_page, bool mmu, enum irq_mode irq)
{
	struct timespec a, b;
	uint64_t table = HIGH + 8 * 4096, *pt = (uint64_t *)((char *)ram + 8 * 4096);
	uint64_t data = HIGH + data_page * 4096ULL;
	unsigned int i, steps = (copies + 2) * ITERS;
	double ns;

	assert(!ioctl(cpu, KVM_ARM_VCPU_INIT, &init));
	for (i = 0; i < copies; i++)
		ram[i] = word;
	ram[i++] = 0xf1000421; /* subs x1,x1,#1 */
	ram[i] = 0x54000001 | ((-i & 0x7ffff) << 5); /* b.ne loop */
	ram[i + 1] = 0xd4000002;
	if (mmu) {
		pt[0] = (table + 4096) | 3;
		pt[513] = (table + 8192) | 3;
		pt[1024] = (table + 12288) | 3;
		pt[1536] = HIGH | 0x403;
		pt[1537] = data | 0x403;
		set_reg(ARM64_SYS_REG(3, 0, 2, 0, 0), table);
		set_reg(ARM64_SYS_REG(3, 0, 2, 0, 2), 0x580100010ULL);
		set_reg(ARM64_SYS_REG(3, 0, 10, 2, 0), 255);
		set_reg(ARM64_SYS_REG(3, 0, 1, 0, 0), 1);
	}
	if (irq >= GROUP) {
		/* Include a four-instruction GIC setup once, outside the loop. */
		assert(mmu);
		pt[1538] = GICD | 0x407; /* device, MAIR index 1 */
		ram[64] = 0xb90000c5; /* str w5,[x6] (GICD_CTLR) */
		ram[65] = 0xd518cce7; /* msr ICC_IGRPEN1_EL1,x7 */
		ram[66] = 0xd5184608; /* msr ICC_PMR_EL1,x8 */
		ram[67] = 0x17ffffbd; /* b loop */
		set_reg(X(5), 2);
		set_reg(X(6), VA + 8192);
		set_reg(X(7), 1);
		set_reg(X(8), 0xf8);
		set_reg(PC, VA + 256);
		steps += 4;
	} else {
		set_reg(PC, mmu ? VA : HIGH);
	}
	set_reg(CORE(regs.pstate), irq ? 0x345 : 0x3c5);
	if (irq == TIMER || irq == GROUP_TIMER || irq == GROUP_MASKED_TIMER) {
		set_reg(KVM_REG_ARM_TIMER_CVAL, 1ULL << 55);
		set_reg(KVM_REG_ARM_TIMER_CTL, irq == GROUP_MASKED_TIMER ? 3 : 1);
	}
	set_reg(X(0), 0x84000008);
	set_reg(X(1), ITERS);
	set_reg(X(3), mmu ? VA + 4096 : data);
	assert(!clock_gettime(CLOCK_MONOTONIC, &a));
	assert(!ioctl(cpu, KVM_RUN, 0));
	assert(!clock_gettime(CLOCK_MONOTONIC, &b));
	assert(run->exit_reason == KVM_EXIT_SYSTEM_EVENT && get_reg(X(1)) == 0);
	assert(stat_field(fd, "total_steps") == steps);
	ns = (b.tv_sec - a.tv_sec) * 1e9 + b.tv_nsec - a.tv_nsec;
	printf("%-15s %8.2f %llu %llu %llu %llu %llu %llu\n", name, ns / steps,
	       (unsigned long long)stat_field(fd, "fallback_steps"),
	       (unsigned long long)stat_field(fd, "walks"),
	       (unsigned long long)stat_field(fd, "tlb_hits"),
	       (unsigned long long)stat_field(fd, "pin_acquires"),
	       (unsigned long long)stat_field(fd, "pin_evictions"),
	       (unsigned long long)stat_field(fd, "pin_upgrades"));
	fflush(stdout);
}

/* Keep the dynamic instruction count fixed while varying code footprint. */
static void block_sample(int fd, unsigned int blocks, unsigned int width)
{
	struct timespec a, b;
	unsigned int i, n = width * blocks, loops = 524288 / n;
	double ns;

	assert(!ioctl(cpu, KVM_ARM_VCPU_INIT, &init));
	for (i = 0; i < n; i++)
		ram[i] = (i + 1) % width ? 0x91000442 : 0x14000001; /* add or b .+4 */
	ram[n - 2] = 0xf1000421;
	ram[n - 1] = 0x54000001 | ((-(n - 1) & 0x7ffff) << 5);
	ram[n] = 0xd4000002;
	set_reg(PC, HIGH);
	set_reg(CORE(regs.pstate), 0x3c5);
	set_reg(X(0), 0x84000008);
	set_reg(X(1), loops);
	set_reg(X(2), 0);
	assert(!clock_gettime(CLOCK_MONOTONIC, &a));
	assert(!ioctl(cpu, KVM_RUN, 0));
	assert(!clock_gettime(CLOCK_MONOTONIC, &b));
	assert(run->exit_reason == KVM_EXIT_SYSTEM_EVENT && !get_reg(X(1)));
	assert(get_reg(X(2)) == (n - blocks - 1) * loops);
	assert(stat_field(fd, "total_steps") == n * loops);
	assert(!stat_field(fd, "generated_steps") && !stat_field(fd, "emit_errors"));
	ns = (b.tv_sec - a.tv_sec) * 1e9 + b.tv_nsec - a.tv_nsec;
	printf("%ux%u %.2f %llu %llu %llu %llu %llu %llu %llu\n", blocks, width, ns / (n * loops),
	       (unsigned long long)stat_field(fd, "dispatches"),
	       (unsigned long long)stat_field(fd, "translations"),
	       (unsigned long long)stat_field(fd, "decoded_ops"),
	       (unsigned long long)stat_field(fd, "hits"),
	       (unsigned long long)stat_field(fd, "linked_hits"),
	       (unsigned long long)stat_field(fd, "fallback_steps"),
	       (unsigned long long)stat_field(fd, "emitted_words"));
}

int main(int argc, char **argv)
{
	struct kvm_userspace_memory_region s = { .guest_phys_addr = HIGH, .memory_size = GAP + 8192 };
	int fd, round;

	alarm(30);
	assert(!access("/sys/module/henged_kvm", F_OK));
	pagesize = sysconf(_SC_PAGESIZE);
	assert(pagesize == 4096);
	system_fd = open("/dev/kvm", O_RDWR | O_CLOEXEC);
	assert(system_fd >= 0);
	vm = ioctl(system_fd, KVM_CREATE_VM, 40);
	assert(vm >= 0);
	cpu = ioctl(vm, KVM_CREATE_VCPU, 0);
	assert(cpu >= 0 && !ioctl(vm, KVM_ARM_PREFERRED_TARGET, &init));
	init.features[0] |= 1U << KVM_ARM_VCPU_PSCI_0_2;
	assert(!ioctl(cpu, KVM_ARM_VCPU_INIT, &init));
	run = mmap(NULL, pagesize, PROT_READ | PROT_WRITE, MAP_SHARED, cpu, 0);
	ram = mmap(NULL, s.memory_size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	assert(run != MAP_FAILED && ram != MAP_FAILED);
	memset(ram, 0, s.memory_size);
	s.userspace_addr = (uintptr_t)ram;
	assert(!ioctl(vm, KVM_SET_USER_MEMORY_REGION, &s));
	vgic();
	fd = ioctl(cpu, KVM_GET_STATS_FD, 0);
	assert(fd >= 0);
	if (argc == 2 && !strcmp(argv[1], "--blocks")) {
		puts("blocksxwidth ns/insn dispatches translations decoded_ops hits linked_hits fallback words");
		for (round = 0; round < 3; round++) {
			block_sample(fd, 8, 4);
			block_sample(fd, 8, 8);
			block_sample(fd, 64, 4);
			block_sample(fd, 64, 8);
			block_sample(fd, 2048, 4);
			block_sample(fd, 2048, 8);
		}
		return 0;
	}
	assert(argc == 1);
	puts("case ns/insn fallback walks tlb_hits pins evictions upgrades");
	for (round = 0; round < 3; round++) {
		sample(fd, "add", 0x91000442, 1, 1, false, MASKED);
		sample(fd, "add-mmu", 0x91000442, 1, 1, true, MASKED);
		sample(fd, "add-mmu-irq", 0x91000442, 1, 1, true, UNMASKED);
		sample(fd, "add-timer", 0x91000442, 1, 1, true, TIMER);
		sample(fd, "group", 0x91000442, 1, 1, true, GROUP);
		sample(fd, "group-timer", 0x91000442, 1, 1, true, GROUP_TIMER);
		sample(fd, "group-masked", 0x91000442, 1, 1, true, GROUP_MASKED_TIMER);
		sample(fd, "add-long", 0x91000442, 12, 1, true, UNMASKED);
		sample(fd, "movz-long", 0xd2800022, 12, 1, true, UNMASKED);
		sample(fd, "nop-long", 0xd503201f, 12, 1, true, UNMASKED);
		sample(fd, "load", 0xf9400062, 1, 513, true, UNMASKED);
		sample(fd, "load-2M", 0xf9400062, 1, 512, true, UNMASKED);
		sample(fd, "load-timer", 0xf9400062, 1, 513, true, TIMER);
		sample(fd, "load-2M-timer", 0xf9400062, 1, 512, true, TIMER);
		sample(fd, "load-1M-timer", 0xf9400062, 1, 256, true, TIMER);
		sample(fd, "load-same-set", 0xf9400062, 1, 257, true, TIMER);
		sample(fd, "store-2M", 0xf9000062, 1, 512, true, TIMER);
		sample(fd, "store", 0xf9000062, 1, 513, true, UNMASKED);
	}
	return 0;
}
