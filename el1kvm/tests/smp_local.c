// SPDX-License-Identifier: GPL-2.0
/* Synchronized, per-vCPU register workload on /dev/kvm. */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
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
#define PAGE 4096
#define BASE 0x400000UL
#define DEVICE 0x10000000UL
#define CORE(member) (KVM_REG_ARM64 | KVM_REG_ARM_CORE | KVM_REG_SIZE_U64 | KVM_REG_ARM_CORE_REG(member))
#define ROUNDS 4096UL
#define COOKIE(id) (((id) + 1UL) << 20)
extern const char local_start[], local_end[];

struct worker {
	int fd, host;
	pthread_t thread;
	struct kvm_run *run;
	uint64_t start, end, cpu_ns;
};
static pthread_barrier_t barrier;

static uint64_t now(clockid_t clock)
{
	struct timespec ts;

	assert(!clock_gettime(clock, &ts));
	return ts.tv_sec * 1000000000UL + ts.tv_nsec;
}

static void set_reg(int fd, uint64_t id, uint64_t value)
{
	struct kvm_one_reg reg = { .id = id, .addr = (uintptr_t)&value };

	assert(!ioctl(fd, KVM_SET_ONE_REG, &reg));
}

static void *enter(void *opaque)
{
	struct worker *w = opaque;
	cpu_set_t mask;
	uint64_t start;
	int ret;

	CPU_ZERO(&mask);
	CPU_SET(w->host, &mask);
	assert(!sched_setaffinity(0, sizeof(mask), &mask));
	ret = pthread_barrier_wait(&barrier);
	assert(!ret || ret == PTHREAD_BARRIER_SERIAL_THREAD);
	w->start = now(CLOCK_MONOTONIC);
	start = now(CLOCK_THREAD_CPUTIME_ID);
	do {
		ret = ioctl(w->fd, KVM_RUN, 0);
	} while (ret == -1 && (errno == EAGAIN || errno == EINTR));
	w->cpu_ns = now(CLOCK_THREAD_CPUTIME_ID) - start;
	w->end = now(CLOCK_MONOTONIC);
	assert(!ret);
	return NULL;
}

static uint64_t metric(struct native_stats *stats, const char *name, int optional)
{
	int idx = stats_index(stats, name);

	assert(idx >= 0 || optional);
	return idx < 0 ? 0 : stats->data[idx];
}

int main(int argc, char **argv)
{
	struct worker workers[8];
	struct kvm_vcpu_init init;
	int n = argc - 1;
	void *ram = mmap(NULL, PAGE, PROT_READ | PROT_WRITE, MAP_ANONYMOUS | MAP_PRIVATE, -1, 0);
	struct kvm_userspace_memory_region slot = {
		.guest_phys_addr = BASE, .userspace_addr = (uintptr_t)ram, .memory_size = PAGE,
	};
	int dev = open("/dev/kvm", O_RDWR | O_CLOEXEC);
	int vm = ioctl(dev, KVM_CREATE_VM, 0);
	size_t size = (uintptr_t)local_end - (uintptr_t)local_start;
	uint64_t first = UINT64_MAX, last = 0, cpu_ns = 0;

	alarm(60);
	assert(1 <= n && n <= 8 && sysconf(_SC_PAGESIZE) == PAGE && dev >= 0 && vm >= 0);
	assert(ram != MAP_FAILED && size && size <= PAGE);
	memcpy(ram, local_start, size);
	assert(!ioctl(vm, KVM_SET_USER_MEMORY_REGION, &slot));
	assert(!ioctl(vm, KVM_ARM_PREFERRED_TARGET, &init));
	assert(!pthread_barrier_init(&barrier, NULL, n));
	for (int i = 0; i < n; ++i) {
		struct worker *w = &workers[i];

		w->host = atoi(argv[i + 1]);
		assert(w->host >= 0 && w->host < CPU_SETSIZE);
		w->fd = ioctl(vm, KVM_CREATE_VCPU, i);
		assert(w->fd >= 0 && !ioctl(w->fd, KVM_ARM_VCPU_INIT, &init));
		w->run = mmap(NULL, PAGE, PROT_READ | PROT_WRITE, MAP_SHARED, w->fd, 0);
		assert(w->run != MAP_FAILED);
		set_reg(w->fd, CORE(regs.pc), BASE);
		set_reg(w->fd, CORE(regs.regs[0]), ROUNDS);
		set_reg(w->fd, CORE(regs.regs[1]), COOKIE(i));
		set_reg(w->fd, CORE(regs.regs[2]), 0x80000000UL + i);
		set_reg(w->fd, CORE(regs.regs[3]), DEVICE);
	}
	for (int i = 0; i < n; ++i)
		assert(!pthread_create(&workers[i].thread, NULL, enter, &workers[i]));
	for (int i = 0; i < n; ++i)
		assert(!pthread_join(workers[i].thread, NULL));
	for (int i = 0; i < n; ++i) {
		struct worker *w = &workers[i];
		struct native_stats stats;
		uint64_t result, entries, local;

		assert(w->run->exit_reason == KVM_EXIT_MMIO && w->run->mmio.is_write &&
		       w->run->mmio.len == 8 && w->run->mmio.phys_addr == DEVICE);
		memcpy(&result, w->run->mmio.data, sizeof(result));
		assert(result == COOKIE(i) + ROUNDS);
		stats_open(&stats, w->fd);
		stats_snapshot(&stats);
		entries = metric(&stats, "el1_entries", 0);
		local = metric(&stats, "el1_local_regs", 1);
		assert(!metric(&stats, "emulation_failures", 0));
		if (n > 1 && stats_index(&stats, "el1_local_regs") >= 0)
			assert(local && local <= ROUNDS * 6);
		assert(metric(&stats, "el1_sys_traps", 0) == 6 * ROUNDS);
		assert(metric(&stats, "el1_fast_mrs", 0) == ROUNDS);
		printf("cpu=%d host=%d entries=%lu local=%lu relocks=%lu contended=%lu wait_ns=%lu cpu_ns=%lu\n",
		       i, w->host, entries, local, metric(&stats, "el1_relocks", 1),
		       metric(&stats, "el1_contended", 1), metric(&stats, "el1_contended_ns", 1), w->cpu_ns);
		if (w->start < first)
			first = w->start;
		if (w->end > last)
			last = w->end;
		cpu_ns += w->cpu_ns;
		close(stats.fd);
		assert(!munmap(w->run, PAGE));
		close(w->fd);
	}
	printf("PASS cpus=%d rounds=%lu traps=%lu wall_ms=%.3f cpu_ms=%.3f Mtraps/s=%.4f\n",
	       n, ROUNDS, n * ROUNDS * 6, (last - first) / 1e6, cpu_ns / 1e6, n * ROUNDS * 6e3 / (last - first));
	assert(!pthread_barrier_destroy(&barrier));
	close(vm);
	close(dev);
	assert(!munmap(ram, PAGE));
	return 0;
}
