// SPDX-License-Identifier: GPL-2.0
/* Verify same-page data visibility and IC invalidation of shared clones. */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <sched.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <time.h>
#include "native_stats.h"

#ifdef NDEBUG
#error Keep assertions enabled for this test
#endif
#define PAGE 4096UL
#define BASE 0x400000UL
#define DEVICE 0x10000000UL
#define CORE(member) (KVM_REG_ARM64 | KVM_REG_ARM_CORE | KVM_REG_SIZE_U64 | KVM_REG_ARM_CORE_REG(member))
extern const char live_start[], live_end[], live_a[], live_b[], live_literal[];
#define OFFSET(sym) ((uintptr_t)(sym) - (uintptr_t)live_start)

static void set_reg(int fd, uint64_t id, uint64_t value)
{
	struct kvm_one_reg reg = { .id = id, .addr = (uintptr_t)&value };

	assert(!ioctl(fd, KVM_SET_ONE_REG, &reg));
}

static uint64_t now(void)
{
	struct timespec ts;

	assert(!clock_gettime(CLOCK_MONOTONIC, &ts));
	return ts.tv_sec * 1000000000UL + ts.tv_nsec;
}

static uint64_t execute(int cpu, struct kvm_run *run, uint64_t off, uint64_t expected)
{
	uint64_t start = now(), elapsed, result;
	int ret;

	do {
		ret = ioctl(cpu, KVM_RUN, 0);
	} while (ret == -1 && (errno == EAGAIN || errno == EINTR));
	elapsed = now() - start;
	assert(!ret && run->exit_reason == KVM_EXIT_MMIO && run->mmio.is_write && run->mmio.len == 8);
	memcpy(&result, run->mmio.data, 8);
	assert(run->mmio.phys_addr == DEVICE + off && result == expected);
	return elapsed;
}

int main(int argc, char **argv)
{
	int dev = open("/dev/kvm", O_RDWR | O_CLOEXEC);
	int vm = ioctl(dev, KVM_CREATE_VM, 0), cpu[2], host, checks, loads, all, reloads, mixed;
	struct kvm_vcpu_init init;
	struct kvm_run *run[2];
	struct native_stats stats;
	struct kvm_userspace_memory_region slot = { .guest_phys_addr = BASE };
	uint64_t pages, read_ns, ic_ns;
	cpu_set_t mask;
	uint8_t *ram;

	alarm(30);
	assert(argc == 3 && dev >= 0 && vm >= 0 && sysconf(_SC_PAGESIZE) == PAGE);
	host = atoi(argv[1]);
	pages = strtoul(argv[2], NULL, 10);
	assert(host >= 0 && host < CPU_SETSIZE && pages <= 32768);
	CPU_ZERO(&mask);
	CPU_SET(host, &mask);
	assert(!sched_setaffinity(0, sizeof(mask), &mask));
	slot.memory_size = (3 + pages) * PAGE;
	ram = mmap(NULL, slot.memory_size, PROT_READ | PROT_WRITE, MAP_ANONYMOUS | MAP_PRIVATE, -1, 0);
	assert(ram != MAP_FAILED && OFFSET(live_end) < 3 * PAGE);
	assert(OFFSET(live_a) == PAGE && OFFSET(live_b) == 2 * PAGE);
	memcpy(ram, live_start, OFFSET(live_end));
	slot.userspace_addr = (uintptr_t)ram;
	assert(!ioctl(vm, KVM_SET_USER_MEMORY_REGION, &slot));
	assert(!ioctl(vm, KVM_ARM_PREFERRED_TARGET, &init));
	for (int i = 0; i < 2; ++i) {
		cpu[i] = ioctl(vm, KVM_CREATE_VCPU, i);
		assert(cpu[i] >= 0 && !ioctl(cpu[i], KVM_ARM_VCPU_INIT, &init));
		run[i] = mmap(NULL, PAGE, PROT_READ | PROT_WRITE, MAP_SHARED, cpu[i], 0);
		assert(run[i] != MAP_FAILED);
		set_reg(cpu[i], CORE(regs.pc), BASE);
		set_reg(cpu[i], CORE(regs.regs[0]), DEVICE);
		set_reg(cpu[i], CORE(regs.regs[1]), i);
		set_reg(cpu[i], CORE(regs.regs[2]), i ? 0 : pages);
		set_reg(cpu[i], CORE(regs.regs[3]), BASE + 3 * PAGE);
	}
	stats_open(&stats, cpu[0]);
	checks = stats_index(&stats, "el1_ic_checks");
	loads = stats_index(&stats, "el1_local_loads");
	all = stats_index(&stats, "el1_ic_all");
	reloads = stats_index(&stats, "el1_ic_reloads");
	mixed = stats_index(&stats, "el1_mixed_reads");
	assert(reloads >= 0 && mixed >= 0);
	read_ns = execute(cpu[0], run[0], 0, 85);
	execute(cpu[1], run[1], 0, 85);
	for (int i = 0; i < 2; ++i)
		execute(cpu[i], run[i], 8, i);
	*(uint64_t *)(ram + OFFSET(live_literal)) = 92;
	*(uint32_t *)(ram + OFFSET(live_a)) += (2U << 5);
	*(uint32_t *)(ram + OFFSET(live_b)) += (2U << 5);
	for (int i = 0; i < 2; ++i)
		execute(cpu[i], run[i], 16, 89);
	ic_ns = execute(cpu[0], run[0], 24, 89);
	stats_snapshot(&stats);
	assert(stats.data[reloads] == 3 && stats.data[mixed] == 6 * 4096 + 1);
	if (checks >= 0) {
		assert(all >= 0 && stats.data[all] == 257);
		assert(stats.data[checks] == 257 * 3);
	}
	if (loads >= 0)
		assert(stats.data[loads] > 0);
	printf("PASS data_pages=%lu mixed=%lu local_loads=%lu read_ms=%.3f reloads=%lu checks=%lu ic_ms=%.3f\n",
	       pages, stats.data[mixed], loads < 0 ? 0 : stats.data[loads], read_ns / 1e6,
	       stats.data[reloads], checks < 0 ? 0 : stats.data[checks], ic_ns / 1e6);
	close(stats.fd);
	for (int i = 0; i < 2; ++i) {
		assert(!munmap(run[i], PAGE));
		close(cpu[i]);
	}
	close(vm);
	close(dev);
	assert(!munmap(ram, slot.memory_size));
	return 0;
}
