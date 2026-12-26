// SPDX-License-Identifier: GPL-2.0
/* Measure /dev/kvm on two physical CPUs. No emulated GIC or host signals. */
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
#include <stdlib.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <time.h>
#include <unistd.h>
#include "native_stats.h"

#ifdef NDEBUG
#error Keep assertions enabled for this test
#endif
#define PAGE 4096UL
#define RAM 0x400000UL
#define DEVICE 0x10000000UL
#define CORE(field) (KVM_REG_ARM64 | KVM_REG_ARM_CORE | KVM_REG_SIZE_U64 | KVM_REG_ARM_CORE_REG(field))
#define SAMPLES 256
#define WARMUP 16
#define TICKS 4800 /* 200 us at the virtual 24 MHz */

static uint64_t now(void)
{
	struct timespec ts;

	assert(!clock_gettime(CLOCK_MONOTONIC, &ts));
	return (uint64_t)ts.tv_sec * 1000000000 + ts.tv_nsec;
}

static void pin(int core)
{
	cpu_set_t mask;

	assert(core >= 0 && core < CPU_SETSIZE);
	CPU_ZERO(&mask);
	CPU_SET(core, &mask);
	assert(!sched_setaffinity(0, sizeof(mask), &mask));
}

static void set_reg(int fd, uint64_t id, uint64_t value)
{
	struct kvm_one_reg reg = { .id = id, .addr = (uintptr_t)&value };

	assert(!ioctl(fd, KVM_SET_ONE_REG, &reg));
}

static uint64_t get_reg(int fd, uint64_t id)
{
	uint64_t value;
	struct kvm_one_reg reg = { .id = id, .addr = (uintptr_t)&value };

	assert(!ioctl(fd, KVM_GET_ONE_REG, &reg));
	return value;
}

static int compare(const void *a, const void *b)
{
	uint64_t x = *(const uint64_t *)a, y = *(const uint64_t *)b;

	return (x > y) - (x < y);
}

static void report(const char *label, uint64_t *delays)
{
	qsort(delays, SAMPLES, sizeof(*delays), compare);
	printf("%-20s n=%d p50=%.2f p99=%.2f max=%.2f us\n", label, SAMPLES,
	       delays[(SAMPLES - 1) / 2] / 1e3, delays[SAMPLES * 99 / 100] / 1e3,
	       delays[SAMPLES - 1] / 1e3);
}

struct sender {
	int vm, host, id;
	_Atomic uint64_t *ready;
	atomic_uint done;
	uint64_t start, finish;
};

static void *assert_line(void *arg)
{
	struct sender *s = arg;
	struct kvm_irq_level line = { .irq = (unsigned int)s->id << KVM_ARM_IRQ_VCPU_SHIFT,
				      .level = 1 };

	pin(s->host);
	for (int n = 1; n <= SAMPLES + WARMUP; n++) {
		while (atomic_load_explicit(s->ready, memory_order_acquire) != (uint64_t)n)
			sched_yield();
		/* Allow the target to settle into B . or a WFI wait. */
		usleep(100);
		s->start = now();
		assert(!ioctl(s->vm, KVM_IRQ_LINE, &line));
		s->finish = now();
		atomic_store_explicit(&s->done, n, memory_order_release);
	}
	return NULL;
}

static void measure_irq(int vm, int cpu, struct kvm_run *run, struct kvm_vcpu_init *init,
			uint32_t *code, int sender, int id, int wfi, int profile)
{
	struct sender s = { .vm = vm, .host = sender, .id = id, .ready = (void *)(code + PAGE / 4) };
	struct kvm_irq_level clear = { .irq = (unsigned int)id << KVM_ARM_IRQ_VCPU_SHIFT };
	uint64_t delays[SAMPLES];
	pthread_t thread;
	struct native_stats stats;
	int wakes = -1, wake = -1, lock = -1, resume = -1;
	struct sample {
		uint64_t submit, total, count, wake, lock, resume;
	} samples[SAMPLES];

	if (profile) {
		stats_open(&stats, cpu);
		wakes = stats_index(&stats, "el1_wait_wakes");
		wake = stats_index(&stats, "el1_wake_ns");
		lock = stats_index(&stats, "el1_wait_lock_ns");
		resume = stats_index(&stats, "el1_resume_ns");
		assert(wakes >= 0 && wake >= 0 && lock >= 0 && resume >= 0);
		stats_snapshot(&stats);
	}
	atomic_store(s.ready, 0);
	code[0] = 0xc89ffc03; /* STLR X3, [X0] */
	code[1] = wfi ? 0xd503207f : 0x14000000; /* WFI or B . */
	code[2] = 0x14000000;
	code[0x280 / 4] = 0xf9000023; /* EL1h IRQ vector: STR X3, [X1] */
	assert(!pthread_create(&thread, NULL, assert_line, &s));
	for (unsigned int n = 1; n <= SAMPLES + WARMUP; n++) {
		uint64_t end;
		int ret;

		assert(!ioctl(cpu, KVM_ARM_VCPU_INIT, init));
		set_reg(cpu, CORE(regs.pc), RAM);
		set_reg(cpu, CORE(regs.pstate), 0x345); /* EL1h, IRQ unmasked */
		set_reg(cpu, ARM64_SYS_REG(3, 0, 12, 0, 0), RAM);
		set_reg(cpu, CORE(regs.regs[0]), RAM + PAGE);
		set_reg(cpu, CORE(regs.regs[1]), DEVICE);
		set_reg(cpu, CORE(regs.regs[3]), n);
		do {
			ret = ioctl(cpu, KVM_RUN, 0);
		} while (ret == -1 && (errno == EAGAIN || errno == EINTR));
		end = now();
		assert(!ret && run->exit_reason == KVM_EXIT_MMIO && run->mmio.is_write &&
		       run->mmio.phys_addr == DEVICE && run->mmio.len == 8);
		assert(get_reg(cpu, CORE(elr_el1)) == RAM + (wfi ? 8 : 4));
		while (atomic_load_explicit(&s.done, memory_order_acquire) != n)
			sched_yield();
		assert(end >= s.start && !ioctl(vm, KVM_IRQ_LINE, &clear));
		if (n > WARMUP)
			delays[n - WARMUP - 1] = end - s.start;
		if (profile) {
			uint64_t a = stats.data[wakes], b = stats.data[wake];
			uint64_t c = stats.data[lock], d = stats.data[resume];

			stats_snapshot(&stats);
			if (n > WARMUP)
				samples[n - WARMUP - 1] = (struct sample){
					s.finish - s.start, end - s.start,
					stats.data[wakes] - a, stats.data[wake] - b,
					stats.data[lock] - c, stats.data[resume] - d,
				};
		}
	}
	assert(!pthread_join(thread, NULL));
	report(wfi ? "WFI IRQ to MMIO" : "busy IRQ to MMIO", delays);
	if (profile) {
		unsigned int matched = 0;

		close(stats.fd);
		puts("# sample sender_ioctl_ns total_ns sleeps wake_ns lock_ns resume_ns");
		for (unsigned int i = 0; i < SAMPLES; i++) {
			const struct sample *p = &samples[i];

			printf("sample %lu %lu %lu %lu %lu %lu\n", p->submit, p->total,
			       p->count, p->wake, p->lock, p->resume);
			matched += p->count == 1;
		}
		assert(matched);
	}
}

static void measure_timer(int cpu, struct kvm_run *run, struct kvm_vcpu_init *init,
			  uint32_t *code, int physical, int idle)
{
	uint64_t delays[SAMPLES];
	uint64_t dev = physical ? KVM_ARM_DEV_EL1_PTIMER : KVM_ARM_DEV_EL1_VTIMER;
	uint64_t count = physical ? KVM_REG_ARM_PTIMER_CNT : KVM_REG_ARM_TIMER_CNT;
	uint64_t cval = physical ? KVM_REG_ARM_PTIMER_CVAL : KVM_REG_ARM_TIMER_CVAL;

	/* Execute both writes in a single KVM_RUN, then stop trapping. */
	code[0] = physical ? 0xd51be200 : 0xd51be300; /* MSR CNTP/V_TVAL_EL0, X0 */
	code[1] = physical ? 0xd51be221 : 0xd51be321; /* MSR CNTP/V_CTL_EL0, X1 */
	code[2] = idle ? 0xd503207f : 0x14000000;
	code[3] = 0x14000000;
	for (int n = 0; n < SAMPLES + WARMUP; n++) {
		uint64_t observed, goal;
		int ret;

		assert(!ioctl(cpu, KVM_ARM_VCPU_INIT, init));
		set_reg(cpu, CORE(regs.pc), RAM);
		set_reg(cpu, CORE(regs.regs[0]), TICKS);
		set_reg(cpu, CORE(regs.regs[1]), 1);
		do {
			ret = ioctl(cpu, KVM_RUN, 0);
			assert(ret == -1 && (errno == EINTR || errno == EAGAIN));
		} while (!run->s.regs.device_irq_level);
		assert(run->s.regs.device_irq_level == dev);
		observed = get_reg(cpu, count);
		goal = get_reg(cpu, cval);
		assert(observed >= goal);
		if (idle) {
			/* A preemption may expire the 200 us timer before WFI. */
			uint64_t pc = get_reg(cpu, CORE(regs.pc));

			assert(pc == RAM + 8 || pc == RAM + 12);
			if (pc == RAM + 8) {
				n--;
				continue;
			}
		} else {
			assert(get_reg(cpu, CORE(regs.pc)) == RAM + 8);
		}
		if (n >= WARMUP)
			delays[n - WARMUP] = (observed - goal) * 1000 / 24;
	}
	if (idle)
		report(physical ? "WFI PTIMER lateness" : "WFI VTIMER lateness", delays);
	else
		report(physical ? "PTIMER lateness" : "VTIMER lateness", delays);
}

int main(int argc, char **argv)
{
	struct kvm_vcpu_init init;
	uint32_t *code = mmap(NULL, 2 * PAGE, PROT_READ | PROT_WRITE, MAP_ANONYMOUS | MAP_PRIVATE, -1, 0);
	struct kvm_userspace_memory_region slot = {
		.guest_phys_addr = RAM, .userspace_addr = (uintptr_t)code, .memory_size = 2 * PAGE,
	};
	int dev = open("/dev/kvm", O_RDWR | O_CLOEXEC);
	int vm = ioctl(dev, KVM_CREATE_VM, 0), target, sender;

	setbuf(stdout, NULL);
	alarm(20);
	assert((argc == 3 || (argc == 4 && !strcmp(argv[3], "--profile"))) &&
	       sysconf(_SC_PAGESIZE) == PAGE && dev >= 0 && vm >= 0 && code != MAP_FAILED);
	target = atoi(argv[1]);
	sender = atoi(argv[2]);
	assert(target != sender);
	pin(target);
	assert(!ioctl(vm, KVM_SET_USER_MEMORY_REGION, &slot));
	assert(!ioctl(vm, KVM_ARM_PREFERRED_TARGET, &init));
	for (int id = 0; id <= 1; id++) {
		int fd = ioctl(vm, KVM_CREATE_VCPU, id);
		struct kvm_run *run = mmap(NULL, PAGE, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);

		assert(fd >= 0 && run != MAP_FAILED);
		printf("vCPUs=%d target=%d host=%d sender=%d\n", id + 1, id, target, sender);
		measure_irq(vm, fd, run, &init, code, sender, id, 0, 0);
		measure_irq(vm, fd, run, &init, code, sender, id, 1, argc == 4);
		if (id) {
			measure_timer(fd, run, &init, code, 0, 0);
			measure_timer(fd, run, &init, code, 1, 0);
			printf("WFI timer slack %d ns\n", prctl(PR_GET_TIMERSLACK, 0L, 0L, 0L, 0L));
			measure_timer(fd, run, &init, code, 0, 1);
			measure_timer(fd, run, &init, code, 1, 1);
			/* Only change this process. Verify the guest timer is
			 * independent of host sleep coalescing policy. */
			assert(!prctl(PR_SET_TIMERSLACK, 1000000L, 0L, 0L, 0L));
			printf("WFI timer slack %d ns\n", prctl(PR_GET_TIMERSLACK, 0L, 0L, 0L, 0L));
			measure_timer(fd, run, &init, code, 0, 1);
			measure_timer(fd, run, &init, code, 1, 1);
		}
		assert(!munmap(run, PAGE));
		close(fd);
	}
	close(vm);
	close(dev);
	assert(!munmap(code, 2 * PAGE));
	return 0;
}
