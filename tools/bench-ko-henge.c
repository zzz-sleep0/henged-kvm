// SPDX-License-Identifier: GPL-2.0-only
/* Single-vCPU, CPU-only KVM_RUN microbenchmarks. They deliberately exclude
 * QEMU, devices and firmware. No generated code is executed by this tool. */
#include <assert.h>
#include <fcntl.h>
#include <linux/kvm.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

#define BASE 0x40000000ULL
#define PAGE 4096U
#define COUNT 1000000U
#define SAMPLES 7U
#define CORE(x) (KVM_REG_ARM64 | KVM_REG_SIZE_U64 | KVM_REG_ARM_CORE | KVM_REG_ARM_CORE_REG(x))
#define X(i) CORE(regs.regs[i])
#define SYS(a,b,c,d) ARM64_SYS_REG(3,a,b,c,d)
#define OFF 0xd4000002U

static int cpu, stats;
static struct kvm_vcpu_init init;
static struct kvm_run *run;
static uint32_t *ram;

static void set(uint64_t id, uint64_t v)
{
	struct kvm_one_reg reg = { .id = id, .addr = (uintptr_t)&v };

	assert(!ioctl(cpu, KVM_SET_ONE_REG, &reg));
}

static uint64_t get(uint64_t id)
{
	uint64_t v;
	struct kvm_one_reg reg = { .id = id, .addr = (uintptr_t)&v };

	assert(!ioctl(cpu, KVM_GET_ONE_REG, &reg));
	return v;
}

static uint64_t now(void)
{
	struct timespec t;

	assert(!clock_gettime(CLOCK_MONOTONIC, &t));
	return t.tv_sec * 1000000000ULL + t.tv_nsec;
}

static void counters(void)
{
	unsigned char buf[4096];
	struct kvm_stats_header h;
	ssize_t bytes;

	if (stats < 0)
		return;
	bytes = pread(stats, buf, sizeof(buf), 0);
	assert(bytes >= (ssize_t)sizeof(h));
	memcpy(&h, buf, sizeof(h));
	assert(h.name_size > 0 && h.name_size < 128 && h.data_offset < (unsigned int)bytes);
	for (unsigned int i = 0; i < h.num_desc; i++) {
		struct kvm_stats_desc desc;
		unsigned int off = h.desc_offset + i * (sizeof(desc) + h.name_size);
		uint64_t v;

		assert(off + sizeof(desc) + h.name_size <= h.data_offset);
		memcpy(&desc, buf + off, sizeof(desc));
		assert(h.data_offset + desc.offset + sizeof(v) <= (unsigned int)bytes);
		memcpy(&v, buf + h.data_offset + desc.offset, sizeof(v));
		if (v)
			printf(" %.*s=%llu", (int)h.name_size, buf + off + sizeof(desc), (unsigned long long)v);
	}
}

static int compare(const void *a, const void *b)
{
	uint64_t x = *(const uint64_t *)a, y = *(const uint64_t *)b;
	return (x > y) - (x < y);
}

static void report(const char *name, uint64_t times[SAMPLES], unsigned int words, int guest)
{
	qsort(times, SAMPLES, sizeof(times[0]), compare);
	printf("%s n=%u median_ns=%llu ns/insn=%.3f", name, COUNT,
	       (unsigned long long)times[SAMPLES / 2], (double)times[SAMPLES / 2] / (COUNT * words));
	if (guest)
		counters();
	puts("");
}

static void sample(const char *name, const uint32_t *code, unsigned int n, int mmu)
{
	uint64_t times[SAMPLES];
	uint64_t *tables = (uint64_t *)(ram + PAGE / 4);

	memset(ram, 0, PAGE * 5);
	memcpy(ram, code, 4 * (n + 1));
	tables[0] = (BASE + 2 * PAGE) | 3;
	tables[513] = (BASE + 3 * PAGE) | 3;
	tables[1024] = (BASE + 4 * PAGE) | 3;
	tables[1536] = BASE | 0x403;
	for (unsigned int i = 0; i <= SAMPLES; i++) {
		uint64_t start, elapsed;

		assert(!ioctl(cpu, KVM_ARM_VCPU_INIT, &init));
		set(CORE(regs.pc), BASE);
		set(X(0), 0x84000008);
		set(X(1), COUNT);
		if (mmu) {
			set(SYS(0,2,0,0), BASE + PAGE);
			set(SYS(0,2,0,2), 0x580100010ULL);
			set(SYS(0,10,2,0), 255);
			set(SYS(0,1,0,0), 1);
		}
		start = now();
		assert(!ioctl(cpu, KVM_RUN, 0));
		elapsed = now() - start;
		assert(run->exit_reason == KVM_EXIT_SYSTEM_EVENT && !get(X(1)) && get(X(2)) == COUNT * 3);
		assert(get(CORE(regs.pc)) == BASE + 4 * n);
		if (i)
			times[i - 1] = elapsed;
	}
	report(name, times, n, 1);
}

int main(void)
{
	const uint32_t add[] = { 0x11000c42, 0xf1000421, 0x54ffffc1, OFF };
	const uint32_t fields[] = { 0xd518d082, 0xd538d082, 0x11000c42, 0xf1000421, 0x54ffff81, OFF };
	const uint32_t mix[] = { 0x11000c42, 0xca020063, 0x8b030084, 0x9b021885, 0xca0500c6,
		0xf1000421, 0x54ffff41, OFF };
	int kvm, vm;
	struct kvm_userspace_memory_region s = { .guest_phys_addr = BASE, .memory_size = PAGE * 5 };

	alarm(40);
	assert(!access("/sys/module/henged_kvm", F_OK) && sysconf(_SC_PAGESIZE) == PAGE);
	kvm = open("/dev/kvm", O_RDWR | O_CLOEXEC);
	assert(kvm >= 0);
	vm = ioctl(kvm, KVM_CREATE_VM, 40);
	assert(vm >= 0);
	cpu = ioctl(vm, KVM_CREATE_VCPU, 0);
	assert(cpu >= 0);
	assert(!ioctl(vm, KVM_ARM_PREFERRED_TARGET, &init));
	init.features[0] |= 1U << KVM_ARM_VCPU_PSCI_0_2;
	run = mmap(NULL, PAGE, PROT_READ | PROT_WRITE, MAP_SHARED, cpu, 0);
	ram = mmap(NULL, s.memory_size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	assert(ram != MAP_FAILED && run != MAP_FAILED);
	s.userspace_addr = (uintptr_t)ram;
	assert(!ioctl(vm, KVM_SET_USER_MEMORY_REGION, &s));
	stats = ioctl(cpu, KVM_GET_STATS_FD, 0);
	sample("add", add, 3, 0);
	sample("add_mmu", add, 3, 1);
	sample("tls_mmu", fields, 5, 1);
	sample("mixed_mmu", mix, 7, 1);
#if defined(__aarch64__)
	{
		uint64_t times[SAMPLES];

		for (unsigned int i = 0; i <= SAMPLES; i++) {
			uint64_t start, elapsed, x1 = COUNT, x2 = 0;

			start = now();
			asm volatile("1: add %w0,%w0,#3\n\tsubs %1,%1,#1\n\tb.ne 1b"
				     : "+r"(x2), "+r"(x1) :: "cc", "memory");
			elapsed = now() - start;
			assert(!x1 && x2 == COUNT * 3);
			if (i)
				times[i - 1] = elapsed;
		}
		report("native_add", times, 3, 0);
	}
#endif
	assert(!munmap(ram, s.memory_size) && !munmap(run, PAGE));
	assert(!close(cpu) && !close(vm) && !close(kvm));
	if (stats >= 0) {
		counters(); /* the final fd owns a reference to the stopped VM */
		puts("");
		assert(!close(stats));
	}
	return 0;
}
