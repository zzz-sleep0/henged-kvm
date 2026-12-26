// SPDX-License-Identifier: GPL-2.0
/* Two native vCPUs run from the same code page during live HVA replacement.
 * Each writes its own guest page, so both translations must be reprotected. */
#define _GNU_SOURCE
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/kvm.h>
#include <pthread.h>
#include <sched.h>
#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>
#include "native_stats.h"

#ifdef NDEBUG
#error Keep assertions enabled for this test
#endif
#define PAGE 4096
#define BASE 0x400000UL
#define CORE(member) (KVM_REG_ARM64 | KVM_REG_ARM_CORE | KVM_REG_SIZE_U64 |                      KVM_REG_ARM_CORE_REG(member))

struct worker {
	int fd, host;
	pthread_t thread;
	_Atomic uint64_t *word;
};

static atomic_bool stop;
static int mixed;

static void set_reg(int fd, uint64_t id, uint64_t value)
{
	struct kvm_one_reg reg = { .id = id, .addr = (uintptr_t)&value };

	assert(!ioctl(fd, KVM_SET_ONE_REG, &reg));
}

static void *enter(void *opaque)
{
	struct worker *w = opaque;
	cpu_set_t mask;

	CPU_ZERO(&mask);
	CPU_SET(w->host, &mask);
	assert(!sched_setaffinity(0, sizeof(mask), &mask));
	while (!atomic_load(&stop)) {
		int ret = ioctl(w->fd, KVM_RUN, 0);

		assert(ret == -1 && (errno == EAGAIN || errno == EINTR));
	}
	return NULL;
}

static void *allocate(size_t n)
{
	void *p = mmap(NULL, n, PROT_READ | PROT_WRITE, MAP_ANONYMOUS | MAP_PRIVATE, -1, 0);

	assert(p != MAP_FAILED);
	return p;
}

static void program(uint32_t *p, unsigned int generation)
{
	if (mixed) {
		/* Exercise re-entry with a live execution alias during both
		 * replacement and dirty-page revocation. All PCs remain valid. */
		p[0] = 0x180000a1; /* LDR W1, .+20 */
		p[1] = 0xd51bd041; /* MSR TPIDR_EL0, X1 */
		p[2] = 0xd53bd041; /* MRS X1, TPIDR_EL0 */
		p[3] = 0xf9000001; /* STR X1, [X0] */
		p[4] = 0x17fffffc; /* B .-16 */
		p[5] = generation;
		return;
	}
	p[0] = 0xd2800001 | (generation << 5); /* MOV X1, #generation */
	p[1] = 0xf9000001;                    /* STR X1, [X0] */
	p[2] = 0x17fffffe;                    /* B .-8 */
}

static void wait_writes(struct worker *workers, unsigned int generation)
{
	for (int i = 0; i < 2; i++) {
		atomic_store(workers[i].word, 0);
		for (int n = 0; atomic_load(workers[i].word) != generation; n++) {
			assert(n < 10000);
			usleep(100);
		}
	}
}

static void check_writes(int vm, struct worker *workers, unsigned int generation)
{
	uint64_t bits = 0;
	struct kvm_dirty_log log = { .slot = 0, .dirty_bitmap = &bits };

	wait_writes(workers, generation);
	assert(!ioctl(vm, KVM_GET_DIRTY_LOG, &log));
	assert(bits == 6); /* pages 1 and 2, never the code page */
}

int main(int argc, char **argv)
{
	struct worker workers[2];
	struct native_stats stats;
	int calls, hits, stale, conflicts;
	struct kvm_vcpu_init init;
	uint8_t *ram = allocate(3 * PAGE);
	struct kvm_userspace_memory_region slot = {
		.guest_phys_addr = BASE, .userspace_addr = (uintptr_t)ram,
		.memory_size = 3 * PAGE, .flags = KVM_MEM_LOG_DIRTY_PAGES,
	};
	int dev = open("/dev/kvm", O_RDWR | O_CLOEXEC);
	int vm = ioctl(dev, KVM_CREATE_VM, 0);

	mixed = argc == 4 && !strcmp(argv[3], "--mixed");
	assert((argc == 3 || mixed) && sysconf(_SC_PAGESIZE) == PAGE && dev >= 0 && vm >= 0);
	stats_open(&stats, vm);
	calls = stats_index(&stats, "el1_notifier_calls");
	hits = stats_index(&stats, "el1_notifier_hits");
	stale = stats_index(&stats, "el1_notifier_stale");
	conflicts = stats_index(&stats, "el1_pin_stale");
	assert(calls >= 0 && hits >= 0 && stale >= 0 && conflicts >= 0);
	program((uint32_t *)ram, 1);
	assert(!ioctl(vm, KVM_SET_USER_MEMORY_REGION, &slot));
	assert(!ioctl(vm, KVM_ARM_PREFERRED_TARGET, &init));
	for (int i = 0; i < 2; i++) {
		struct worker *w = workers + i;

		w->host = atoi(argv[i + 1]);
		assert(w->host >= 0 && w->host < CPU_SETSIZE);
		w->word = (_Atomic uint64_t *)(ram + (i + 1) * PAGE);
		w->fd = ioctl(vm, KVM_CREATE_VCPU, i);
		assert(w->fd >= 0 && !ioctl(w->fd, KVM_ARM_VCPU_INIT, &init));
		set_reg(w->fd, CORE(regs.pc), BASE);
		set_reg(w->fd, CORE(regs.regs[0]), BASE + (i + 1) * PAGE);
	}
	for (int i = 0; i < 2; i++)
		assert(!pthread_create(&workers[i].thread, NULL, enter, workers + i));
	for (unsigned int generation = 1; generation <= 16; generation++) {
		if (generation > 1) {
			void *next = allocate(PAGE);

			/* Publish a complete replacement, never a partial instruction. */
			program(next, generation);
			wait_writes(workers, generation - 1);
			assert(mremap(next, PAGE, PAGE, MREMAP_MAYMOVE | MREMAP_FIXED, ram) == ram);
		}
		check_writes(vm, workers, generation);
		check_writes(vm, workers, generation);
	}
	atomic_store(&stop, 1);
	for (int i = 0; i < 2; i++) {
		assert(!pthread_join(workers[i].thread, NULL));
		close(workers[i].fd);
	}
	stats_snapshot(&stats);
	assert(stats.data[calls] >= stats.data[hits] && stats.data[hits] >= stats.data[stale]);
	assert(stats.data[stale] >= 15);
	printf("MMU callbacks %lu, hits %lu, notifier resets %lu, pin resets %lu\n",
	       stats.data[calls], stats.data[hits], stats.data[stale], stats.data[conflicts]);
	close(stats.fd);
	close(vm);
	close(dev);
	assert(!munmap(ram, 3 * PAGE));
	printf("PASS two live KVM_RUN threads, 15 code remaps and 32 dirty bitmap checks%s\n",
	       mixed ? " with same-page loads and TLS" : "");
	return 0;
}
