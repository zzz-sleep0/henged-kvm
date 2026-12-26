// SPDX-License-Identifier: GPL-2.0
/*
 * Process-local QEMU adapter for check.py. The default build refuses RUN.
 * A separate SH_TEST_INTERPRETER build runs only the bounded C interpreter.
 * The control node is a temporary ordinary file. Children get anonymous RAM
 * files so that QEMU can mmap a run page. Never forward a KVM ioctl to Linux.
 */
#define _GNU_SOURCE
#define BIONIC_IOCTL_NO_SIGNEDNESS_OVERLOAD
#include <fcntl.h>
#include <linux/memfd.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>
#include "uaccess.h"
#include "../uapi.h"

/* The ARM host feature probe may open the default node independently of
 * -accel kvm,device=... . Only give it another copy of the test control file.
 */
static int test_openat(int dir, const char *path, int flags, mode_t mode)
{
	if (!strcmp(path, "/dev/kvm")) {
		const char *control = getenv("SH_TEST_CONTROL");
		struct stat st;

		if (!control || lstat(control, &st) || !S_ISREG(st.st_mode)) {
			errno = ENODEV;
			return -1;
		}
		fprintf(stderr, "sh-test default node -> temporary control\n");
		return syscall(SYS_openat, AT_FDCWD, control, O_RDWR | O_CLOEXEC | O_NOFOLLOW, 0);
	}
	return syscall(SYS_openat, dir, path, flags, mode);
}

static bool has_mode(int flags)
{
	return (flags & O_CREAT) || (flags & O_TMPFILE) == O_TMPFILE;
}

int openat(int dir, const char *path, int flags, ...)
{
	va_list ap;
	mode_t mode = 0;

	va_start(ap, flags);
	if (has_mode(flags))
		mode = va_arg(ap, mode_t);
	va_end(ap);
	return test_openat(dir, path, flags, mode);
}

int open(const char *path, int flags, ...)
{
	va_list ap;
	mode_t mode = 0;

	va_start(ap, flags);
	if (has_mode(flags))
		mode = va_arg(ap, mode_t);
	va_end(ap);
	return test_openat(AT_FDCWD, path, flags, mode);
}

int __openat_2(int dir, const char *path, int flags)
{
	if (has_mode(flags)) {
		errno = EINVAL;
		return -1;
	}
	return test_openat(dir, path, flags, 0);
}

int __open_2(const char *path, int flags)
{
	return __openat_2(AT_FDCWD, path, flags);
}

/* Firmware gets a separate process limit without changing the module's
 * per-call bound or the small-image tests.
 */
#ifdef SH_TEST_FIRMWARE
#define SH_TEST_RUN_LIMIT 4000000U
#else
#define SH_TEST_RUN_LIMIT 128U
#endif

enum kind { CONTROL, VM, VCPU };
struct endpoint {
	dev_t device;
	ino_t inode;
	enum kind kind;
	struct sh_vm *parent;
	struct kvm_run *run;
	unsigned int calls;
	int stats_fd;
	union {
		struct sh_vm vm;
		struct sh_cpu cpu;
	};
};

/* Finite, per-process storage includes QEMU's short-lived probe VMs. */
static struct endpoint endpoints[32];
static size_t used;
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;

__u64 sh_test_time_ns(void)
{
	struct timespec now;

	if (clock_gettime(CLOCK_MONOTONIC, &now))
		abort();
	return (__u64)now.tv_sec * 1000000000 + now.tv_nsec;
}

size_t copy_from_user(void *dst, const void *src, size_t len)
{
	if (!src || !dst)
		return len;
	memcpy(dst, src, len);
	return 0;
}
size_t copy_to_user(void *dst, const void *src, size_t len)
{
	return copy_from_user(dst, src, len);
}

#ifndef SH_TEST_INTERPRETER
int sh_run(const struct sh_vm *vm, struct sh_cpu *cpu, struct kvm_run *run)
{
	/* run.c is intentionally not linked into the initialization test. */
	return -EOPNOTSUPP;
}
#endif

static struct endpoint *lookup(int fd)
{
	struct stat st;

	if (!used) {
		const char *path = getenv("SH_TEST_CONTROL");

		if (!path || lstat(path, &st) || !S_ISREG(st.st_mode))
			return NULL;
		endpoints[0].device = st.st_dev;
		endpoints[0].inode = st.st_ino;
		used++;
	}
	if (fstat(fd, &st) || !S_ISREG(st.st_mode))
		return NULL;
	for (size_t i = 0; i < used; i++)
		if (endpoints[i].device == st.st_dev && endpoints[i].inode == st.st_ino)
			return &endpoints[i];
	return NULL;
}

/* The process-local adapter never sleeps in KVM_RUN. */
void sh_wake_cpu(const struct sh_vm *vm, unsigned int id) {}

static int create_file(struct sh_vm *parent, unsigned long arg)
{
	struct endpoint *e;
	struct stat st;
	int fd, ret;

	if (used == ARRAY_SIZE(endpoints))
		return -EMFILE;
	e = &endpoints[used];
	fd = syscall(SYS_memfd_create, "sh-qemu-test", MFD_CLOEXEC);
	if (fd < 0)
		return -errno;
	if (fstat(fd, &st) || (parent && ftruncate(fd, PAGE_SIZE))) {
		ret = -errno;
		goto fail;
	}
#ifdef SH_TEST_INTERPRETER
	if (parent) {
		e->run = mmap(NULL, PAGE_SIZE, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
		if (e->run == MAP_FAILED) {
			ret = -errno;
			goto fail;
		}
	}
#endif
	ret = parent ? sh_claim_vcpu(parent, arg, &e->cpu) : sh_vm_init(&e->vm, arg);
	if (ret)
		goto fail;
	e->device = st.st_dev;
	e->inode = st.st_ino;
	e->kind = parent ? VCPU : VM;
	e->parent = parent;
	e->stats_fd = -1;
	if (!parent)
		e->vm.tgid = getpid();
	used++;
	return fd;
fail:
	if (e->run && e->run != MAP_FAILED)
		munmap(e->run, PAGE_SIZE);
	e->run = NULL;
	close(fd);
	return ret;
}

/* A private writable backing fd lets QEMU use ordinary read/pread on an
 * independent, read-only file description. Keep one backing fd per endpoint
 * for the short lifetime of this test process, even after QEMU closes its fd.
 */
static int refresh_stats(struct endpoint *e)
{
	struct sh_stats_image image;
	size_t len = sh_stats_size(e->kind == VCPU);
	ssize_t n;

	if (e->kind == VCPU)
		sh_build_stats(&image, e->parent, &e->cpu);
	else
		sh_build_stats(&image, &e->vm, NULL);
	n = pwrite(e->stats_fd, &image, len, 0);
	return n == (ssize_t)len ? 0 : n < 0 ? -errno : -EIO;
}

/* Each test runs one QEMU process. Parent objects and the private run
 * mappings remain valid across independent user fd closes until teardown.
 */
__attribute__((destructor)) static void finish_endpoints(void)
{
	pthread_mutex_lock(&lock);
	while (used > 1) {
		struct endpoint *e = &endpoints[--used];

		if (e->stats_fd >= 0)
			close(e->stats_fd);
		if (e->run)
			munmap(e->run, PAGE_SIZE);
		if (e->kind == VM) {
			sh_clear_events(&e->vm);
			sh_drop_dirty(&e->vm);
		}
	}
	pthread_mutex_unlock(&lock);
}

static int stats_fd(struct endpoint *e)
{
	char path[64];
	int fd, ret;

	if (e->stats_fd < 0) {
		e->stats_fd = syscall(SYS_memfd_create, "sh-qemu-stats", MFD_CLOEXEC);
		if (e->stats_fd < 0)
			return -errno;
	}
	ret = refresh_stats(e);
	if (ret)
		return ret;
	snprintf(path, sizeof(path), "/proc/self/fd/%d", e->stats_fd);
	fd = open(path, O_RDONLY | O_CLOEXEC);
	return fd < 0 ? -errno : fd;
}

static long dispatch(struct endpoint *e, unsigned int cmd, unsigned long arg)
{
	if (cmd == KVM_GET_STATS_FD && e->kind != CONTROL)
		return stats_fd(e);
	if (cmd == KVM_RUN) {
#ifndef SH_TEST_INTERPRETER
		return -EOPNOTSUPP;
#else
		if (e->kind != VCPU || !e->run)
			return -ENOTTY;
		__u64 ns = arg ? 0 : sh_idle_deadline_ns(&e->cpu, e->run);

		if (ns) {
			struct timespec end = { .tv_sec = ns / 1000000000, .tv_nsec = ns % 1000000000 };

			pthread_mutex_unlock(&lock);
			clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &end, NULL);
			pthread_mutex_lock(&lock);
		}
		if (++e->calls > SH_TEST_RUN_LIMIT) {
			fprintf(stderr, "sh-test exceeded KVM_RUN limit\n");
			_exit(125);
		}
#endif
	}
	switch (e->kind) {
	case CONTROL:
		if (cmd == KVM_CREATE_VM)
			return create_file(NULL, arg);
		return sh_device_query(cmd, arg, PAGE_SIZE);
	case VM:
		if (cmd == KVM_CREATE_VCPU)
			return create_file(&e->vm, arg);
		if (cmd == KVM_IRQ_LINE) {
			struct kvm_irq_level line;

			if (copy_from_user(&line, (void *)arg, sizeof(line)))
				return -EFAULT;
			return sh_irq_line(&e->vm, &line);
		}
		return sh_vm_ioctl(&e->vm, cmd, arg);
	case VCPU:
		return sh_vcpu_ioctl(e->parent, &e->cpu, e->run, cmd, arg);
	}
	return -ENOTTY;
}

static const char *command_name(unsigned int cmd)
{
#define CMD(name) case name: return #name
	switch (cmd) {
	CMD(KVM_GET_API_VERSION);
	CMD(KVM_CHECK_EXTENSION);
	CMD(KVM_CREATE_VM);
	CMD(KVM_CREATE_VCPU);
	CMD(KVM_GET_VCPU_MMAP_SIZE);
	CMD(KVM_SET_USER_MEMORY_REGION);
	CMD(KVM_GET_DIRTY_LOG);
	CMD(KVM_CLEAR_DIRTY_LOG);
	CMD(KVM_IOEVENTFD);
	CMD(KVM_ARM_PREFERRED_TARGET);
	CMD(KVM_ARM_VCPU_INIT);
	CMD(KVM_CREATE_DEVICE);
	CMD(KVM_GET_REG_LIST);
	CMD(KVM_GET_ONE_REG);
	CMD(KVM_SET_ONE_REG);
	CMD(KVM_GET_MP_STATE);
	CMD(KVM_SET_MP_STATE);
	CMD(KVM_GET_VCPU_EVENTS);
	CMD(KVM_SET_VCPU_EVENTS);
	CMD(KVM_ENABLE_CAP);
	CMD(KVM_IRQ_LINE);
	CMD(KVM_GET_STATS_FD);
	CMD(KVM_RUN);
	default:
		return "OTHER";
	}
#undef CMD
}

#ifdef __ANDROID__
int ioctl(int fd, int op, ...)
#else
int ioctl(int fd, unsigned long op, ...)
#endif
{
	unsigned int cmd = op;
	va_list ap;
	unsigned long arg;
	struct endpoint *e;
	__u64 start_pc = 0;
	long ret;

	va_start(ap, op);
	arg = va_arg(ap, unsigned long);
	va_end(ap);
	if (_IOC_TYPE(cmd) != KVMIO)
		return syscall(SYS_ioctl, fd, cmd, arg);
	pthread_mutex_lock(&lock);
	e = lookup(fd);
	if (cmd == KVM_RUN && e && e->kind == VCPU)
		start_pc = e->cpu.core.regs.pc;
	ret = e ? dispatch(e, cmd, arg) : -ENOTTY;
	if (e && e->kind != CONTROL && e->stats_fd >= 0 &&
	    (cmd == KVM_RUN || cmd == KVM_SET_USER_MEMORY_REGION ||
	     cmd == KVM_IRQ_LINE || cmd == KVM_IOEVENTFD) && refresh_stats(e))
		_exit(126);
#ifdef SH_TEST_FIRMWARE
	if (cmd == KVM_RUN && e && e->run && e->calls > 8 && (e->calls & 0x3fff) &&
	    (ret == -EAGAIN || ret == -EINTR || (!ret && e->run->exit_reason == KVM_EXIT_MMIO)))
		goto done;
	if (cmd == KVM_RUN && e && e->run)
		fprintf(stderr, "firmware calls=%u tcr=%#llx ttbr=%#llx esr=%#llx far=%#llx\n",
			e->calls, (unsigned long long)e->cpu.sys.tcr, (unsigned long long)e->cpu.sys.ttbr0,
			(unsigned long long)e->cpu.sys.esr, (unsigned long long)e->cpu.sys.far);
#endif
	fprintf(stderr, "sh-test kind=%d cmd=%#x op=%s", e ? (int)e->kind : -1, cmd,
		command_name(cmd));
	if (cmd == KVM_CHECK_EXTENSION)
		fprintf(stderr, " cap=%lu", arg);
	if ((cmd == KVM_GET_ONE_REG || cmd == KVM_SET_ONE_REG) && arg && e && e->kind == VCPU)
		fprintf(stderr, " id=%#llx", (unsigned long long)((struct kvm_one_reg *)arg)->id);
	if (cmd == KVM_GET_REG_LIST && arg && e && e->kind == VCPU)
		fprintf(stderr, " n=%llu", (unsigned long long)((struct kvm_reg_list *)arg)->n);
	if (cmd == KVM_ARM_VCPU_INIT && arg && !ret)
		fprintf(stderr, " features=%#x", e->cpu.features);
	if (cmd == KVM_SET_USER_MEMORY_REGION && arg && !ret) {
		struct kvm_userspace_memory_region *mem = (void *)arg;

		fprintf(stderr, " slot=%u gpa=%#llx size=%#llx flags=%#x", mem->slot,
			(unsigned long long)mem->guest_phys_addr, (unsigned long long)mem->memory_size,
			mem->flags);
	}
	if (cmd == KVM_GET_DIRTY_LOG && arg && !ret) {
		struct kvm_dirty_log *log = (void *)arg;
		unsigned long pages = e->vm.slots[log->slot].memory_size / PAGE_SIZE;
		unsigned long n = 0, last = 0;

		for (unsigned long i = 0; i < (pages + 63) / 64; i++) {
			__u64 word;

			memcpy(&word, (char *)log->dirty_bitmap + i * sizeof(word), sizeof(word));
			if (word) {
				n += __builtin_popcountll(word);
				last = i * 64 + 63 - __builtin_clzll(word);
			}
		}
		fprintf(stderr, " slot=%u dirty=%lu last=%lu", log->slot, n, last);
	}
	if (cmd == KVM_CLEAR_DIRTY_LOG && arg && !ret) {
		struct kvm_clear_dirty_log *clear = (void *)arg;

		fprintf(stderr, " slot=%u first=%llu count=%u", clear->slot,
			(unsigned long long)clear->first_page, clear->num_pages);
	}
	if (cmd == KVM_IOEVENTFD && arg && !ret) {
		struct kvm_ioeventfd *event = (void *)arg;

		fprintf(stderr, " addr=%#llx len=%u flags=%#x match=%#llx",
			(unsigned long long)event->addr, event->len, event->flags,
			(unsigned long long)event->datamatch);
	}
	if (cmd == KVM_ENABLE_CAP && arg && !ret)
		fprintf(stderr, " cap=%u opts=%llu", ((struct kvm_enable_cap *)arg)->cap,
			(unsigned long long)((struct kvm_enable_cap *)arg)->args[0]);
	if (cmd == KVM_SET_VCPU_EVENTS && arg && !ret)
		fprintf(stderr, " dabt=%u", ((struct kvm_vcpu_events *)arg)->exception.ext_dabt_pending);
	if (cmd == KVM_IRQ_LINE && arg && !ret) {
		struct kvm_irq_level *irq = (void *)arg;

		fprintf(stderr, " irq=%u level=%u", irq->irq, irq->level);
	}
	if (cmd == KVM_RUN && e && e->run) {
		struct kvm_run *run = e->run;

		fprintf(stderr, " entry=%#llx pc=%#llx reason=%u levels=%llu",
			(unsigned long long)start_pc,
			(unsigned long long)e->cpu.core.regs.pc, run->exit_reason,
			(unsigned long long)run->s.regs.device_irq_level);
		if (run->exit_reason == KVM_EXIT_MMIO) {
			__u64 data;

			memcpy(&data, run->mmio.data, sizeof(data));
			fprintf(stderr, " addr=%#llx write=%u len=%u data=%#llx",
				(unsigned long long)run->mmio.phys_addr, run->mmio.is_write,
				run->mmio.len, (unsigned long long)data);
		} else if (run->exit_reason == KVM_EXIT_ARM_NISV) {
			fprintf(stderr, " ipa=%#llx iss=%#llx", (unsigned long long)run->arm_nisv.fault_ipa,
				(unsigned long long)run->arm_nisv.esr_iss);
		} else if (run->exit_reason == KVM_EXIT_SYSTEM_EVENT) {
			fprintf(stderr, " event=%u", run->system_event.type);
		} else if (run->exit_reason == KVM_EXIT_INTERNAL_ERROR) {
			__u32 insn;

			memcpy(&insn, run->emulation_failure.insn_bytes, sizeof(insn));
			fprintf(stderr, " insn=%#x", insn);
		}
	}
	fprintf(stderr, " ret=%ld\n", ret);
#ifdef SH_TEST_FIRMWARE
done:
#endif
	pthread_mutex_unlock(&lock);
	if (ret < 0) {
		errno = -ret;
		return -1;
	}
	return ret;
}
