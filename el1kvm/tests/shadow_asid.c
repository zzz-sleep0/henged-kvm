// SPDX-License-Identifier: GPL-2.0
/* Real /dev/kvm. Update a guest leaf only between MMIO exits. Guest code
 * issues local, broadcast and whole-context TLBI between break and make. */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <sched.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/mman.h>
#include "native_stats.h"

#ifdef NDEBUG
#error Keep assertions enabled for this test
#endif
#define PAGE 4096UL
#define BASE 0x400000UL
#define DEVICE 0x10000000UL
#define ALIAS 0x60000000UL
#define CORE(member) (KVM_REG_ARM64 | KVM_REG_ARM_CORE | KVM_REG_SIZE_U64 | KVM_REG_ARM_CORE_REG(member))
#define REG(n) ARM64_SYS_REG(3, 0, 2, 0, n)
#define DATA(n) (BASE + (n) * PAGE + 0xf03) /* AF, nG, SH=inner */
extern const char asid_start[], asid_end[];

struct test_cpu {
	int fd, fetch, maps;
	struct kvm_run *run;
	struct native_stats stats;
	uint64_t *alias;
};

static void set_reg(int fd, uint64_t id, uint64_t value)
{
	struct kvm_one_reg reg = { .id = id, .addr = (uintptr_t)&value };

	assert(!ioctl(fd, KVM_SET_ONE_REG, &reg));
}

static void step(struct test_cpu *c, int offset, uint64_t expected, int fetches, int maps)
{
	uint64_t before, data, observed;
	struct kvm_run *r = c->run;
	int ret;

	stats_snapshot(&c->stats);
	before = c->stats.data[c->fetch];
	data = c->stats.data[c->maps];
	do {
		ret = ioctl(c->fd, KVM_RUN, 0);
	} while (ret == -1 && (errno == EAGAIN || errno == EINTR));
	assert(!ret && r->exit_reason == KVM_EXIT_MMIO && r->mmio.is_write && r->mmio.len == 8);
	memcpy(&observed, r->mmio.data, 8);
	assert(r->mmio.phys_addr == DEVICE + offset && observed == expected);
	stats_snapshot(&c->stats);
	before = c->stats.data[c->fetch] - before;
	data = c->stats.data[c->maps] - data;
	if (before != (uint64_t)fetches || data != (uint64_t)maps)
		fprintf(stderr, "MMIO +%d: fetches=%lu maps=%lu, expected %d/%d\n",
			offset, before, data, fetches, maps);
	assert(before == (uint64_t)fetches && data == (uint64_t)maps);
}

static void exercise(int dev, int a1, int as)
{
	int vm = ioctl(dev, KVM_CREATE_VM, 0);
	struct test_cpu c[2];
	struct kvm_vcpu_init init;
	struct kvm_userspace_memory_region slot = { .guest_phys_addr = BASE, .memory_size = 14 * PAGE };
	uint8_t *ram = mmap(NULL, slot.memory_size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);

	assert(vm >= 0 && ram != MAP_FAILED && (uintptr_t)asid_end - (uintptr_t)asid_start < PAGE);
	memcpy(ram, asid_start, (uintptr_t)asid_end - (uintptr_t)asid_start);
	for (int i = 0; i < 5; ++i)
		*(uint64_t *)(ram + (9 + i) * PAGE) = 11 * (i + 1);
	slot.userspace_addr = (uintptr_t)ram;
	assert(!ioctl(vm, KVM_SET_USER_MEMORY_REGION, &slot));
	assert(!ioctl(vm, KVM_ARM_PREFERRED_TARGET, &init));
	for (int i = 0; i < 2; ++i) {
		uint64_t root = BASE + (1 + 4 * i) * PAGE;
		uint64_t *l1 = (void *)(ram + root - BASE);
		uint64_t *l2 = l1 + 512, *other = l2 + 512;
		uint64_t a = root | (0x34UL << 48), b = root | (0x12UL << 48);
		uint64_t decoy = root | (0x56UL << 48);
		int fd = ioctl(vm, KVM_CREATE_VCPU, i);

		assert(fd >= 0 && !ioctl(fd, KVM_ARM_VCPU_INIT, &init));
		c[i].fd = fd;
		c[i].run = mmap(NULL, PAGE, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
		assert(c[i].run != MAP_FAILED);
		l1[0] = root + PAGE + 3;
		l2[BASE >> 21] = BASE | 0xf81;
		l2[DEVICE >> 21] = DEVICE | 0xf01;
		l1[1] = root + 2 * PAGE + 3;
		other[(ALIAS >> 21) & 511] = root + 3 * PAGE + 3;
		c[i].alias = other + 512;
		c[i].alias[0] = DATA(9);
		c[i].alias[1] = DATA(10);
		set_reg(fd, REG(0), a1 ? decoy : a);
		set_reg(fd, REG(1), a1 ? a : decoy);
		set_reg(fd, REG(2), 0x280993519UL | ((uint64_t)a1 << 22) | ((uint64_t)as << 36));
		set_reg(fd, ARM64_SYS_REG(3, 0, 10, 2, 0), 0xff);
		set_reg(fd, ARM64_SYS_REG(3, 0, 1, 0, 0), 1);
		set_reg(fd, CORE(regs.pc), BASE);
		set_reg(fd, CORE(regs.regs[0]), DEVICE);
		set_reg(fd, CORE(regs.regs[1]), ALIAS);
		set_reg(fd, CORE(regs.regs[2]), a);
		set_reg(fd, CORE(regs.regs[3]), b);
		set_reg(fd, CORE(regs.regs[4]), 0x34UL << 48);
		set_reg(fd, CORE(regs.regs[5]), i);
		set_reg(fd, CORE(regs.regs[6]), a1);
		stats_open(&c[i].stats, fd);
		c[i].fetch = stats_index(&c[i].stats, "el1_fetch_faults");
		c[i].maps = stats_index(&c[i].stats, "el1_ram_maps");
		assert(c[i].fetch >= 0 && c[i].maps >= 0);
	}
	for (int i = 0; i < 2; ++i)
		step(&c[i], 0, 11, 2, 2);
	c[0].alias[0] = 0;
	for (int i = 0; i < 2; ++i)
		step(&c[i], 8, 22, 0, 0);
	c[0].alias[0] = DATA(11);
	for (int i = 0; i < 2; ++i) {
		step(&c[i], 16, i ? 11 : 33, !i, !i);
		step(&c[i], 24, i, 0, 0);
		c[i].alias[0] = 0;
	}
	step(&c[0], 32, 22, 0, 0);
	for (int i = 0; i < 2; ++i) {
		c[i].alias[0] = DATA(12);
		step(&c[i], 40, 44, 1, 1);
		step(&c[i], 48, 44, 32, 0);
		c[i].alias[0] = 0;
	}
	step(&c[0], 56, 0, 1, 0);
	for (int i = 0; i < 2; ++i) {
		c[i].alias[0] = DATA(13);
		step(&c[i], 64, 55, i, 1);
		close(c[i].stats.fd);
		assert(!munmap(c[i].run, PAGE));
		close(c[i].fd);
	}
	close(vm);
	assert(!munmap(ram, slot.memory_size));
	printf("PASS TCR.A1=%d AS=%d, ASIDE1 local, ASIDE1IS remote, VMALLE1IS and LRU hot view\n", a1, as);
}

int main(void)
{
	int dev = open("/dev/kvm", O_RDWR | O_CLOEXEC);

	alarm(20);
	assert(dev >= 0 && sysconf(_SC_PAGESIZE) == PAGE);
	for (int i = 0; i < 4; ++i)
		exercise(dev, i & 1, i >> 1);
	close(dev);
	return 0;
}
