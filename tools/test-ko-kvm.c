// SPDX-License-Identifier: GPL-2.0-only
/* Live arm64 UAPI tests for the Henge module. No QEMU or private ioctl. */
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/kvm.h>
#include <pthread.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/eventfd.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

#define HIGH 0x140000000ULL
#define UART 0x09000000ULL
#define GICD 0x08000000ULL
#define GICR 0x080a0000ULL
#define CORE(x) (KVM_REG_ARM64 | KVM_REG_SIZE_U64 | KVM_REG_ARM_CORE | KVM_REG_ARM_CORE_REG(x))
#define PC CORE(regs.pc)
#define X(i) CORE(regs.regs[i])
#define FAILED(expr, code) assert((expr) == -1 && errno == (code))

static int system_fd, vm, cpu, gic;
static struct kvm_run *run;
static uint32_t *ram;
static struct kvm_vcpu_init init;
static int pagesize;

static void set_reg(uint64_t id, uint64_t v)
{
	struct kvm_one_reg reg = { .id = id, .addr = (uintptr_t)&v };

	assert(!ioctl(cpu, KVM_SET_ONE_REG, &reg));
}

static uint64_t get_reg(uint64_t id)
{
	uint64_t v = 0;
	struct kvm_one_reg reg = { .id = id, .addr = (uintptr_t)&v };

	assert(!ioctl(cpu, KVM_GET_ONE_REG, &reg));
	return v;
}

static void test_registers(void)
{
	struct kvm_reg_list header = {}, *list;
	uint64_t bytes[2];
	unsigned int i, j;

	FAILED(ioctl(cpu, KVM_GET_REG_LIST, &header), E2BIG);
	assert(header.n > 64 && header.n < 1024);
	list = calloc(1, sizeof(header) + header.n * 8);
	assert(list);
	list->n = header.n;
	assert(!ioctl(cpu, KVM_GET_REG_LIST, list));
	for (i = 0; i < list->n; i++) {
		struct kvm_one_reg reg = { .id = list->reg[i], .addr = (uintptr_t)bytes };

		for (j = 0; j < i; j++)
			assert(list->reg[j] != list->reg[i]);
		assert(!ioctl(cpu, KVM_GET_ONE_REG, &reg));
		assert(!ioctl(cpu, KVM_SET_ONE_REG, &reg));
	}
	free(list);
	set_reg(CORE(regs.sp), 0x5000);
	set_reg(CORE(sp_el1), 0x6000);
	set_reg(CORE(regs.pstate), 0);
	assert(get_reg(CORE(regs.sp)) == 0x5000 && get_reg(CORE(sp_el1)) == 0x6000);
	set_reg(CORE(regs.pstate), 0x3c5);
	set_reg(KVM_REG_ARM_TIMER_CNT, 200);
	set_reg(KVM_REG_ARM_TIMER_CVAL, 123);
	assert(get_reg(KVM_REG_ARM_TIMER_CVAL) == 123 && get_reg(KVM_REG_ARM_TIMER_CNT) == 200);
	assert(!ioctl(cpu, KVM_ARM_VCPU_INIT, &init));
	assert(get_reg(KVM_REG_ARM_TIMER_CNT) == 0 && get_reg(KVM_REG_ARM_PSCI_VERSION) == 2);
}

static void vgic(void)
{
	uint32_t nr = 288;
	uint64_t dist = GICD, redist = GICR;
	struct kvm_create_device dev = { .type = KVM_DEV_TYPE_ARM_VGIC_V3,
		.flags = KVM_CREATE_DEVICE_TEST };
	struct kvm_device_attr a = { .group = KVM_DEV_ARM_VGIC_GRP_NR_IRQS,
		.addr = (uintptr_t)&nr };

	assert(!ioctl(vm, KVM_CREATE_DEVICE, &dev));
	dev.flags = 0;
	assert(!ioctl(vm, KVM_CREATE_DEVICE, &dev));
	gic = dev.fd;
	assert(!ioctl(gic, KVM_SET_DEVICE_ATTR, &a));
	a.group = KVM_DEV_ARM_VGIC_GRP_CTRL;
	a.attr = KVM_DEV_ARM_VGIC_CTRL_INIT;
	a.addr = 0;
	assert(!ioctl(gic, KVM_SET_DEVICE_ATTR, &a));
	a.group = KVM_DEV_ARM_VGIC_GRP_ADDR;
	a.attr = KVM_VGIC_V3_ADDR_TYPE_DIST;
	a.addr = (uintptr_t)&dist;
	assert(!ioctl(gic, KVM_SET_DEVICE_ATTR, &a));
	a.attr = KVM_VGIC_V3_ADDR_TYPE_REDIST;
	FAILED(ioctl(gic, KVM_SET_DEVICE_ATTR, &a), EINVAL);
	a.addr = (uintptr_t)&redist;
	assert(!ioctl(gic, KVM_SET_DEVICE_ATTR, &a));
}

static void test_slots(void)
{
	struct kvm_userspace_memory_region s = { .slot = 1, .guest_phys_addr = HIGH,
		.memory_size = pagesize, .userspace_addr = (uintptr_t)ram };
	pid_t child;
	int status;

	assert(!ioctl(vm, KVM_SET_USER_MEMORY_REGION, &s));
	s.slot = 2;
	FAILED(ioctl(vm, KVM_SET_USER_MEMORY_REGION, &s), EEXIST);
	s.guest_phys_addr = HIGH + 1;
	FAILED(ioctl(vm, KVM_SET_USER_MEMORY_REGION, &s), EINVAL);
	s.guest_phys_addr = GICR;
	FAILED(ioctl(vm, KVM_SET_USER_MEMORY_REGION, &s), EEXIST);
	s.guest_phys_addr = 1ULL << 40;
	FAILED(ioctl(vm, KVM_SET_USER_MEMORY_REGION, &s), EINVAL);
	s.guest_phys_addr = 0;
	s.flags = KVM_MEM_READONLY;
	s.userspace_addr += pagesize;
	assert(!ioctl(vm, KVM_SET_USER_MEMORY_REGION, &s));
	s.memory_size = 0;
	assert(!ioctl(vm, KVM_SET_USER_MEMORY_REGION, &s));
	s.memory_size = pagesize;
	assert(!ioctl(vm, KVM_SET_USER_MEMORY_REGION, &s));
	child = fork();
	assert(child >= 0);
	if (!child) {
		int rc = ioctl(cpu, KVM_RUN, 0);

		_exit(rc == -1 && errno == EPERM ? 0 : 1);
	}
	assert(waitpid(child, &status, 0) == child && WIFEXITED(status) && WEXITSTATUS(status) == 0);
}

static uint64_t monotonic_ns(void)
{
	struct timespec ts;

	assert(!clock_gettime(CLOCK_MONOTONIC, &ts));
	return (uint64_t)ts.tv_sec * 1000000000 + ts.tv_nsec;
}

static void qreg(unsigned int nr, unsigned char data[16], int write)
{
	struct kvm_one_reg reg = {
		.id = KVM_REG_ARM64 | KVM_REG_SIZE_U128 | KVM_REG_ARM_CORE |
		      (KVM_REG_ARM_CORE_REG(fp_regs.vregs[0]) + 4 * nr),
		.addr = (uintptr_t)data,
	};

	assert(!ioctl(cpu, write ? KVM_SET_ONE_REG : KVM_GET_ONE_REG, &reg));
}

/* Put patterns in the same caller-saved registers that the kernel uses.
 * A libc call could clobber them even with correct kernel context handling. */
static void run_with_simd(void)
{
#if defined(__aarch64__)
	unsigned char before[96], after[96];
	uint64_t after_cr, after_sr, cr = 1U << 22, sr = 0x08000001;
	register long arg0 asm("x0") = cpu;
	register long arg1 asm("x1") = KVM_RUN;
	register long arg2 asm("x2") = 0;
	register long nr asm("x8") = SYS_ioctl;

	for (unsigned int i = 0; i < sizeof(before); i++)
		before[i] = 13 * i + 29;
	asm volatile("mrs x9, fpcr\n\tmrs x10, fpsr\n\t"
		     "msr fpcr, %[cr]\n\tmsr fpsr, %[sr]\n\t"
		     "ldp q0, q1, [%[src]]\n\tldp q2, q3, [%[src], #32]\n\t"
		     "ldp q4, q5, [%[src], #64]\n\tsvc #0\n\t"
		     "stp q0, q1, [%[dst]]\n\tstp q2, q3, [%[dst], #32]\n\t"
		     "stp q4, q5, [%[dst], #64]\n\t"
		     "mrs %[outcr], fpcr\n\tmrs %[outsr], fpsr\n\t"
		     "msr fpcr, x9\n\tmsr fpsr, x10"
		     : "+&r"(arg0), [outcr] "=&r"(after_cr), [outsr] "=&r"(after_sr)
		     : [cr] "r"(cr), [sr] "r"(sr), "r"(arg1), "r"(arg2), "r"(nr), [src] "r"(before), [dst] "r"(after)
		     : "memory", "cc", "x9", "x10", "v0", "v1", "v2", "v3", "v4", "v5");
	assert(!arg0 && !memcmp(before, after, sizeof(before)));
	assert(after_cr == cr && after_sr == sr);
#else
	assert(!ioctl(cpu, KVM_RUN, 0));
#endif
}

static void test_henge(void)
{
	const uint32_t code[] = {
		0xd518d092, 0xd538d09e, /* guest TPIDR_EL1, x18 -> x30 */
		0xd51bd05e, 0xd53bd05d, /* guest TPIDR_EL0, x30 -> x29 */
		0xd518c012, 0xd538c004, /* aligned VBAR_EL1 */
		0x6e0307df, 0x4e010282, 0x5e180473, /* Alpine login and wget */
		0xd4000002,
	};
	const uint64_t cpacr = ARM64_SYS_REG(3, 0, 1, 0, 2);
	const uint64_t target = HIGH + 0x429;
	unsigned char input[16], actual[16], index[16], old[16];

	assert(!ioctl(cpu, KVM_ARM_VCPU_INIT, &init));
	memcpy(ram, code, sizeof(code));
	ram[0x200 / 4] = 0xd4000002; /* synchronous FP handler reports PSCI poweroff */
	for (unsigned int i = 0; i < 16; i++) {
		input[i] = 248 - i;
		index[i] = 2 * i;
		old[i] = i + 22;
	}
	qreg(30, input, 1);
	qreg(31, old, 1);
	qreg(1, index, 1);
	qreg(20, input, 1);
	qreg(3, input, 1);
	set_reg(PC, HIGH);
	set_reg(X(18), target);
	set_reg(X(0), 0x84000008);
	set_reg(CORE(regs.pstate), 0x3c0);
	assert(!ioctl(cpu, KVM_RUN, 0) && run->exit_reason == KVM_EXIT_INTERNAL_ERROR);
	assert(get_reg(PC) == HIGH && !get_reg(ARM64_SYS_REG(3, 0, 13, 0, 4)));
	set_reg(CORE(regs.pstate), 0x600003c5);
	set_reg(cpacr, 0);
	assert(!ioctl(cpu, KVM_RUN, 0) && run->exit_reason == KVM_EXIT_SYSTEM_EVENT);
	assert(get_reg(PC) == HIGH + 0x200 && get_reg(CORE(elr_el1)) == HIGH + 24);
	assert(get_reg(ARM64_SYS_REG(3, 0, 5, 2, 0)) == 0x1fe00000);
	set_reg(PC, get_reg(CORE(elr_el1)));
	assert(get_reg(X(29)) == target && get_reg(X(30)) == target);
	assert(get_reg(X(4)) == (target & ~2047ULL));
	qreg(31, actual, 0);
	assert(!memcmp(actual, old, sizeof(old)));
	set_reg(cpacr, 3 << 20);
	run_with_simd();
	assert(run->exit_reason == KVM_EXIT_SYSTEM_EVENT);
	assert(get_reg(CORE(regs.pstate)) == 0x600003c5 && get_reg(PC) == HIGH + 36);
	qreg(31, actual, 0);
	old[1] = input[0];
	assert(!memcmp(actual, old, sizeof(old)));
	qreg(2, actual, 0);
	for (unsigned int i = 0; i < 16; i++)
		assert(actual[i] == (i < 8 ? input[2 * i] : 0));
	qreg(19, actual, 0);
	for (unsigned int i = 0; i < 16; i++)
		assert(actual[i] == (i < 8 ? input[8 + i] : 0));
	assert(!memcmp(ram, code, sizeof(code)));
	assert(!ioctl(cpu, KVM_ARM_VCPU_INIT, &init));
	puts("PASS KVM_RUN private EL1/TLS, CPACR, INS, TBL, scalar DUP and host q0-q5");
}

static void test_fp_state(void)
{
	const uint64_t cpacr = ARM64_SYS_REG(3, 0, 1, 0, 2);
	const uint64_t fpcr = KVM_REG_ARM64 | KVM_REG_SIZE_U32 | KVM_REG_ARM_CORE |
		KVM_REG_ARM_CORE_REG(fp_regs.fpcr);
	const uint64_t fpsr = KVM_REG_ARM64 | KVM_REG_SIZE_U32 | KVM_REG_ARM_CORE |
		KVM_REG_ARM_CORE_REG(fp_regs.fpsr);
	const uint32_t code[] = {
		0xd53b4403, 0xd53b4424, /* MRS x3,FPCR / x4,FPSR */
		0xd51b4401, 0xd53b4405, 0xd51b4421, 0xd53b4426,
		0x6e0307df, 0xd4000002,
	};
	const uint32_t handler[] = { 0xd5181042, 0xd5033fdf, 0xd69f03e0 };

	memcpy(ram, code, sizeof(code));
	set_reg(fpcr, ~0ULL);
	set_reg(fpsr, ~0ULL);
	assert(get_reg(fpcr) == 0x07c00000 && get_reg(fpsr) == 0x0800009f);
	set_reg(fpcr, 1U << 24);
	set_reg(fpsr, 2);
	set_reg(PC, HIGH);
	set_reg(X(0), 0x84000008);
	set_reg(X(1), ~0ULL);
	set_reg(X(2), 1U << 20);
	set_reg(cpacr, 2U << 20);
	set_reg(ARM64_SYS_REG(3, 0, 12, 0, 0), HIGH);
	memcpy(ram + 0x200 / 4, handler, sizeof(handler));
	run_with_simd();
	assert(run->exit_reason == KVM_EXIT_SYSTEM_EVENT && get_reg(PC) == HIGH + 28);
	assert(get_reg(ARM64_SYS_REG(3, 0, 5, 2, 0)) == 0x1fe00000);
	assert(get_reg(CORE(elr_el1)) == HIGH && get_reg(cpacr) == (1U << 20));
	assert(get_reg(X(3)) == (1U << 24) && get_reg(X(4)) == 2);
	assert(get_reg(X(1)) == ~0ULL && get_reg(X(5)) == 0x07c00000 && get_reg(X(6)) == 0x0800009f);
	assert(get_reg(fpcr) == get_reg(X(5)) && get_reg(fpsr) == get_reg(X(6)));
	/* A previously permitted block is now denied at the lower EL. */
	ram[0x400 / 4] = 0xd4000002;
	set_reg(PC, HIGH);
	set_reg(CORE(regs.pstate), 0);
	set_reg(X(3), 17);
	run_with_simd();
	assert(run->exit_reason == KVM_EXIT_SYSTEM_EVENT && get_reg(PC) == HIGH + 0x400);
	assert(get_reg(CORE(elr_el1)) == HIGH && !get_reg(CORE(spsr[0])));
	assert(get_reg(X(3)) == 17 && get_reg(ARM64_SYS_REG(3, 0, 5, 2, 0)) == 0x1fe00000);
	assert(!ioctl(cpu, KVM_ARM_VCPU_INIT, &init));
	assert(!get_reg(fpcr) && !get_reg(fpsr));
	puts("PASS KVM_RUN FPEN traps at EL0/EL1, ERET retry, FPCR/FPSR masks and host state");
}

/* Discover offsets by name, exactly as an independent KVM stats reader
 * would. One read per sample gives a consistent VM-lock snapshot. */
static uint64_t stat_field(int fd, const char *name)
{
	union { uint64_t align; unsigned char buf[4096]; } data;
	struct kvm_stats_header h;
	ssize_t got = pread(fd, data.buf, sizeof(data.buf), 0);
	unsigned int i;

	if (got < (ssize_t)sizeof(h))
		fprintf(stderr, "read stats %s: got %zd (%s)\n", name, got, strerror(errno));
	assert(got >= (ssize_t)sizeof(h));
	memcpy(&h, data.buf, sizeof(h));
	assert(!h.flags && h.num_desc && h.name_size && h.name_size <= 64);
	assert(h.id_offset + h.name_size <= h.desc_offset && h.data_offset < got);
	assert(!memcmp(data.buf + h.id_offset, "kvm-", 4));
	for (i = 0; i < h.num_desc; i++) {
		struct kvm_stats_desc desc;
		size_t off = h.desc_offset + i * (sizeof(desc) + h.name_size);
		uint64_t v;

		assert(off + sizeof(desc) + h.name_size <= h.data_offset);
		memcpy(&desc, data.buf + off, sizeof(desc));
		assert(desc.size == 1 && h.data_offset + desc.offset + 8 <= (size_t)got);
		if (!strncmp((char *)data.buf + off + sizeof(desc), name, h.name_size)) {
			memcpy(&v, data.buf + h.data_offset + desc.offset, sizeof(v));
			return v;
		}
	}
	fprintf(stderr, "KVM statistic missing: %s\n", name);
	abort();
}

static void test_banks(void)
{
	const uint32_t code[] = {
		0xd5384201, 0x910043ff, 0xd50041bf, 0xd5384102, 0x910003e3,
		0xd50320bf, 0xd503205f, 0xd503205f, 0xd4000002,
	};
	int sf;

	memcpy(ram, code, sizeof(code));
	set_reg(PC, HIGH);
	set_reg(CORE(regs.sp), 0x9000);
	set_reg(CORE(sp_el1), 0x5000);
	set_reg(CORE(regs.pstate), 0x200003c4);
	set_reg(X(0), 0x84000008);
	set_reg(X(1), 42);
	assert(!ioctl(cpu, KVM_RUN, 0) && run->exit_reason == KVM_EXIT_SYSTEM_EVENT);
	assert(get_reg(CORE(regs.pstate)) == 0x200003c5 && !get_reg(X(1)));
	assert(get_reg(X(2)) == 0x9010 && get_reg(CORE(regs.sp)) == 0x9010);
	assert(get_reg(X(3)) == 0x5000 && get_reg(CORE(sp_el1)) == 0x5000);
	sf = ioctl(cpu, KVM_GET_STATS_FD, 0);
	assert(sf >= 0 && !stat_field(sf, "exit_steps") && stat_field(sf, "total_steps") == 8);
	assert(!close(sf));
	assert(!ioctl(cpu, KVM_ARM_VCPU_INIT, &init));
	puts("PASS KVM_RUN EL1t to EL1h, banked SP, SEVL and local WFE");
}

static void test_joined_branches(void)
{
	const uint32_t code[] = {
		0x910004a5, 0x14000003, 0, 0, 0x10000006, 0x14000002, 0,
		0x910004a7, 0xd4000002,
	};
	int fd = ioctl(cpu, KVM_GET_STATS_FD, 0);

	assert(fd >= 0);
	memcpy(ram, code, sizeof(code));
	set_reg(PC, HIGH);
	set_reg(X(0), 0x84000008);
	assert(!ioctl(cpu, KVM_RUN, 0) && run->exit_reason == KVM_EXIT_SYSTEM_EVENT);
	assert(get_reg(PC) == HIGH + 32 && get_reg(X(6)) == HIGH + 16 && get_reg(X(7)) == 2);
	assert(stat_field(fd, "dispatches") == 1 && stat_field(fd, "total_steps") == 5);
	printf("PASS joined B: 1 dispatch, 5 steps, %llu generated, %llu fallback\n",
	       (unsigned long long)stat_field(fd, "generated_steps"),
	       (unsigned long long)stat_field(fd, "fallback_steps"));
	ram[7] = 0x910010a7;
	set_reg(PC, HIGH);
	assert(!ioctl(cpu, KVM_RUN, 0) && run->exit_reason == KVM_EXIT_SYSTEM_EVENT);
	assert(get_reg(X(7)) == 6 && stat_field(fd, "dispatches") == 2);
	assert(!close(fd));
	assert(!ioctl(cpu, KVM_ARM_VCPU_INIT, &init));
}

static void test_local_calls(void)
{
	const uint32_t code[] = {
		0xd4000002, 0xaa0003e1, 0xd4000003, 0xaa0003e2,
		0xaa0303e0, 0xd4000002, 0x91000484,
	};
	int fd;

	memcpy(ram, code, sizeof(code));
	set_reg(PC, HIGH);
	set_reg(X(0), 0x84000000);
	set_reg(X(3), 0x84000008);
	assert(!ioctl(cpu, KVM_RUN, 0) && run->exit_reason == KVM_EXIT_SYSTEM_EVENT);
	assert(get_reg(X(1)) == 2 && get_reg(X(2)) == UINT64_MAX && !get_reg(X(4)));
	assert(get_reg(PC) == HIGH + 20);
	fd = ioctl(cpu, KVM_GET_STATS_FD, 0);
	assert(fd >= 0 && stat_field(fd, "dispatches") == 1 && !stat_field(fd, "exit_steps"));
	assert(!close(fd));
	assert(!ioctl(cpu, KVM_ARM_VCPU_INIT, &init));
	puts("PASS PSCI query and unsupported SMC in one dispatch through shutdown");
}

static void test_guest_vectors(void)
{
	const uint32_t insn[] = { 0xd4000241, 0xd4200240, 0xd4000002, 0xd4000003 };
	const uint32_t esr[] = { 0x56000012, 0xf2000012, 0x02000000, 0x02000000 };
	unsigned int i;

	for (i = 0; i < 4; i++) {
		unsigned int vector = i >= 2 ? 0x400 : 0x200;

		ram[0] = insn[i];
		ram[1] = 0x91000484; /* must not execute after an EL0 call */
		ram[vector / 4] = 0xd4000002;
		set_reg(PC, HIGH);
		set_reg(CORE(regs.pstate), i >= 2 ? 0x3c0 : 0x3c5);
		set_reg(ARM64_SYS_REG(3, 0, 12, 0, 0), HIGH);
		set_reg(X(0), 0x84000008);
		assert(!ioctl(cpu, KVM_RUN, 0) && run->exit_reason == KVM_EXIT_SYSTEM_EVENT);
		assert(get_reg(PC) == HIGH + vector && !get_reg(X(4)));
		assert(get_reg(CORE(elr_el1)) == HIGH + (i ? 0 : 4));
		assert(get_reg(ARM64_SYS_REG(3, 0, 5, 2, 0)) == esr[i]);
		assert(!ioctl(cpu, KVM_ARM_VCPU_INIT, &init));
	}
	puts("PASS guest SVC, BRK and illegal EL0 firmware calls reach guest vectors");
}

static void test_stats(void)
{
	int sf, vf, param;
	char emit;
	unsigned char buf[12];
	static const uint32_t code[] = {
		0xd5380004, 0xd53800a5, 0xd5380706, 0xd5380607, /* MIDR MPIDR MMFR0 ISAR0 */
		0xd518d092, 0xd538d09e, 0x6e0307df, 0x4e010282, 0x5e180473,
		0x11000c42, 0xf1000421, 0x54ffffc1, 0xd4000002,
	};

	assert(ioctl(vm, KVM_CHECK_EXTENSION, KVM_CAP_BINARY_STATS_FD) == 1);
	FAILED(ioctl(cpu, KVM_GET_STATS_FD, 1), EINVAL);
	sf = ioctl(cpu, KVM_GET_STATS_FD, 0);
	vf = ioctl(vm, KVM_GET_STATS_FD, 0);
	assert(sf >= 0 && vf >= 0 && (fcntl(sf, F_GETFD) & FD_CLOEXEC));
	assert(!stat_field(sf, "total_steps") && !stat_field(vf, "fused_steps"));
	assert(read(sf, buf, sizeof(buf)) == sizeof(buf));
	assert(lseek(sf, 0, SEEK_SET) == 0);
	assert(pread(sf, buf, sizeof(buf), 8192) == 0);
	FAILED(write(sf, buf, sizeof(buf)), EBADF);
	memcpy(ram, code, sizeof(code));
	set_reg(PC, HIGH);
	set_reg(X(0), 0x84000008);
	set_reg(X(1), 16);
	set_reg(ARM64_SYS_REG(3, 0, 1, 0, 2), 3 << 20);
	assert(!ioctl(cpu, KVM_RUN, 0) && run->exit_reason == KVM_EXIT_SYSTEM_EVENT);
	assert(get_reg(X(2)) == 48 && get_reg(X(1)) == 0);
	assert(get_reg(X(4)) == get_reg(ARM64_SYS_REG(3, 0, 0, 0, 0)));
	assert(get_reg(X(5)) == get_reg(ARM64_SYS_REG(3, 0, 0, 0, 5)));
	assert(get_reg(X(6)) == get_reg(ARM64_SYS_REG(3, 0, 0, 7, 0)));
	assert(get_reg(X(7)) == get_reg(ARM64_SYS_REG(3, 0, 0, 6, 0)));
	assert(stat_field(sf, "total_steps") == 57 && stat_field(vf, "total_steps") == 57);
	assert(stat_field(sf, "neon_steps") == 3 && stat_field(sf, "neon_runs") == 1);
	assert(stat_field(sf, "local_steps") == 6 && stat_field(sf, "fused_steps") == 54);
	assert(!stat_field(sf, "generated_steps") && !stat_field(sf, "fallback_steps"));
	assert(stat_field(sf, "dispatches") && stat_field(sf, "decoded_ops"));
	param = open("/sys/module/henged_kvm/parameters/emit_a64", O_RDONLY | O_CLOEXEC);
	assert(param >= 0 && read(param, &emit, 1) == 1);
	close(param);
	if (emit == 'Y')
		assert(stat_field(sf, "emitted_runs") >= 2 && stat_field(sf, "emitted_words") > 20);
	else
		assert(emit == 'N' && !stat_field(sf, "emitted_runs") && !stat_field(sf, "emitted_words"));
	assert(!stat_field(sf, "published_runs") && !stat_field(sf, "emit_errors"));
	printf("A64 emit %llu runs, %llu words, no RX publisher on GKI\n",
	       (unsigned long long)stat_field(sf, "emitted_runs"),
	       (unsigned long long)stat_field(sf, "emitted_words"));
	assert(!ioctl(cpu, KVM_ARM_VCPU_INIT, &init));
	assert(!stat_field(sf, "total_steps") && !stat_field(vf, "fused_steps"));
	assert(!stat_field(sf, "dispatches") && !stat_field(vf, "decoded_ops"));
	assert(!stat_field(sf, "emitted_runs") && !stat_field(vf, "emitted_words"));
	assert(!stat_field(sf, "pin_acquires") && !stat_field(vf, "pin_evictions"));
	/* Fetch pins the page for reading. The first store needs FOLL_WRITE,
	 * the second store on the same page must reuse that writable pin. */
	ram[0] = ram[1] = 0xf9000062; /* str x2,[x3] */
	ram[2] = 0xd4000002;
	set_reg(PC, HIGH);
	set_reg(X(0), 0x84000008);
	set_reg(X(2), 0x12345678);
	set_reg(X(3), HIGH + 128);
	assert(!ioctl(cpu, KVM_RUN, 0) && run->exit_reason == KVM_EXIT_SYSTEM_EVENT);
	assert(ram[32] == 0x12345678 && stat_field(sf, "pin_acquires") == 2);
	assert(stat_field(sf, "pin_upgrades") == 1 && !stat_field(sf, "pin_evictions"));
	assert(!ioctl(cpu, KVM_ARM_VCPU_INIT, &init));
	assert(!stat_field(sf, "pin_upgrades") && !stat_field(sf, "pin_acquires"));
	assert(!close(sf) && !close(vf));
	puts("PASS pin counters, write upgrade, same-page reuse and reset");
	puts("PASS KVM_GET_STATS_FD, 54 fused (4 ID reads) + 3 NEON, zero fallback, reset and read-only access");
}

static void test_revoke(void)
{
	struct kvm_userspace_memory_region slot = {
		.slot = 1, .guest_phys_addr = HIGH, .userspace_addr = (uintptr_t)ram,
	};

	ram[0] = 0x52800542; /* mov w2, #42 */
	ram[1] = 0xd4000002;
	set_reg(PC, HIGH);
	set_reg(X(0), 0x84000008);
	assert(!ioctl(cpu, KVM_RUN, 0) && run->exit_reason == KVM_EXIT_SYSTEM_EVENT);
	assert(get_reg(X(2)) == 42);
	assert(!ioctl(vm, KVM_SET_USER_MEMORY_REGION, &slot));
	set_reg(PC, HIGH);
	set_reg(X(2), 17);
	assert(!ioctl(cpu, KVM_RUN, 0) && run->exit_reason == KVM_EXIT_INTERNAL_ERROR);
	assert(get_reg(X(2)) == 17 && get_reg(PC) == HIGH);
	slot.memory_size = pagesize;
	slot.userspace_addr += pagesize;
	ram[pagesize / 4] = 0x52800682; /* mov w2, #52 */
	ram[pagesize / 4 + 1] = 0xd4000002;
	assert(!ioctl(vm, KVM_SET_USER_MEMORY_REGION, &slot));
	assert(!ioctl(cpu, KVM_RUN, 0) && run->exit_reason == KVM_EXIT_SYSTEM_EVENT);
	assert(get_reg(X(2)) == 52);
	slot.memory_size = 0;
	assert(!ioctl(vm, KVM_SET_USER_MEMORY_REGION, &slot));
	slot.userspace_addr = (uintptr_t)ram;
	slot.memory_size = pagesize;
	assert(!ioctl(vm, KVM_SET_USER_MEMORY_REGION, &slot));
	memset(ram + pagesize / 4, 0, pagesize);
	assert(!ioctl(cpu, KVM_ARM_VCPU_INIT, &init));
	puts("PASS KVM_RUN refuses removed code slot and rechecks replacement at identical IPA");
}

static void test_timer(void)
{
	/* CNTV_TVAL for 125 ms. Keep PSTATE.I set and poll ISTATUS after WFI.
	 * Both virtual counter registers must include the same idle time. */
	const uint32_t code[] = {
		0xd53be044, 0xd53be025, 0xd51be301, 0xd51be322, 0xd503207f,
		0xd53be326, 0xd53be007, 0xd53be048, 0xd53be029, 0xd4000002,
	};
	uint64_t start, end, count, elapsed, ticks;

	memcpy(ram, code, sizeof(code));
	set_reg(PC, HIGH);
	set_reg(X(0), 0x84000008);
	set_reg(X(1), 12500000);
	set_reg(X(2), 1);
	start = monotonic_ns();
	assert(!ioctl(cpu, KVM_RUN, 0) && run->exit_reason == KVM_EXIT_SYSTEM_EVENT);
	end = monotonic_ns();
	elapsed = end - start;
	ticks = get_reg(X(8)) - get_reg(X(4));
	assert(get_reg(X(7)) == 100000000 && get_reg(X(6)) == 5);
	assert(ticks >= 12500000 && get_reg(X(9)) - get_reg(X(5)) >= 12500000);
	assert(elapsed >= 124000000 && elapsed < 2000000000 && ticks * 10 <= elapsed + 1000);
	set_reg(KVM_REG_ARM_TIMER_CNT, 300);
	count = get_reg(KVM_REG_ARM_TIMER_CNT);
	assert(count >= 300 && count < 10000000);
	usleep(30000);
	assert(get_reg(KVM_REG_ARM_TIMER_CNT) - count >= 2900000);
	printf("PASS 125 ms WFI, host %llu us, guest %llu us\n",
	       (unsigned long long)(elapsed / 1000), (unsigned long long)(ticks / 100));
	assert(!ioctl(cpu, KVM_ARM_VCPU_INIT, &init));
}

static void test_completion(void)
{
	const uint32_t code[] = { 0x38801420, 0xb9000040, 0xaa0303e0, 0xd4000002 };
	uint32_t word;

	memcpy(ram, code, sizeof(code));
	set_reg(PC, HIGH);
	set_reg(X(1), UART);
	set_reg(X(2), 0); /* read-only slot, writes exit to QEMU */
	set_reg(X(3), 0x84000008);
	assert(!ioctl(cpu, KVM_RUN, 0) && run->exit_reason == KVM_EXIT_MMIO);
	assert(!run->mmio.is_write && run->mmio.len == 1 && run->mmio.phys_addr == UART);
	assert(get_reg(PC) == HIGH && get_reg(X(1)) == UART);
	ram[0] = 0xd503201f;
	run->mmio.data[0] = 0x80;
	run->immediate_exit = 1;
	FAILED(ioctl(cpu, KVM_RUN, 0), EINTR);
	assert(get_reg(PC) == HIGH + 4 && get_reg(X(1)) == UART + 1 && get_reg(X(0)) == ~127ULL);
	run->immediate_exit = 0;
	assert(!ioctl(cpu, KVM_RUN, 0) && run->exit_reason == KVM_EXIT_MMIO);
	assert(run->mmio.is_write && run->mmio.len == 4 && run->mmio.phys_addr == 0);
	memcpy(&word, run->mmio.data, sizeof(word));
	assert(word == 0xffffff80 && ram[pagesize / 4] == 0);
	assert(!ioctl(cpu, KVM_RUN, 0) && run->exit_reason == KVM_EXIT_SYSTEM_EVENT);
	assert(run->system_event.type == KVM_SYSTEM_EVENT_SHUTDOWN);
}

static void test_events(void)
{
	int tx = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
	int rx = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
	struct kvm_ioeventfd io = { .fd = tx, .addr = UART, .len = 4,
		.flags = KVM_IOEVENTFD_FLAG_DATAMATCH, .datamatch = 42 };
	struct kvm_irqfd irq = { .fd = rx, .gsi = 255 };
	struct kvm_irq_level level = { .irq = (KVM_ARM_IRQ_TYPE_SPI << KVM_ARM_IRQ_TYPE_SHIFT) | 286,
		.level = 1 };
	uint64_t count = 1;

	assert(tx >= 0 && rx >= 0);
	assert(!ioctl(vm, KVM_IOEVENTFD, &io));
	assert(!ioctl(vm, KVM_IRQFD, &irq));
	assert(!ioctl(vm, KVM_IRQ_LINE, &level));
	assert(write(rx, &count, 8) == 8);
	ram[0] = 0x52800540; /* mov w0,#42 */
	ram[1] = 0xb9000020; /* str w0,[x1] */
	ram[2] = 0xb9400040; /* ldr w0,[x2] */
	ram[3] = 0xb9000060; /* str w0,[x3] */
	set_reg(PC, HIGH);
	set_reg(X(1), UART);
	set_reg(X(2), GICD + 0x220); /* ISPENDR8, lines 286 and 287 */
	set_reg(X(3), UART + 4);
	assert(!ioctl(cpu, KVM_RUN, 0) && run->exit_reason == KVM_EXIT_MMIO);
	assert(run->mmio.phys_addr == UART + 4 && get_reg(X(0)) == 0xc0000000U);
	assert(read(tx, &count, 8) == 8 && count == 1);
	io.flags |= KVM_IOEVENTFD_FLAG_DEASSIGN;
	irq.flags = KVM_IRQFD_FLAG_DEASSIGN;
	assert(!ioctl(vm, KVM_IOEVENTFD, &io));
	assert(!ioctl(vm, KVM_IRQFD, &irq));
	assert(!close(tx) && !close(rx));
	assert(!ioctl(cpu, KVM_ARM_VCPU_INIT, &init));
}

#define GITS 0x8080000ULL
#define TABLES (HIGH + 0x10000)
#define VALID (1ULL << 63)

/* Finish with a guest PSCI exit. Neither a physical IRQ nor a host power
 * operation is involved. PSTATE.I stays set for manual acknowledgement. */
static void guest_op(uint32_t op, uint64_t data, uint64_t addr)
{
	ram[0] = op;
	ram[1] = 0xd4000002;
	set_reg(PC, HIGH);
	set_reg(X(0), 0x84000008);
	set_reg(X(1), data);
	set_reg(X(2), addr);
	assert(!ioctl(cpu, KVM_RUN, 0) && run->exit_reason == KVM_EXIT_SYSTEM_EVENT);
}

static void test_timer_irq(void)
{
	const uint32_t code[] = {
		0xd51be31f, 0xd51be321, /* CNTV_TVAL = 0, CNTV_CTL = 1 */
		0xd50342ff,             /* DAIFClr #2: deliver before the ADD */
		0x910004c6, 0xd4000002,
	};
	const uint32_t handler[] = {
		0xd538cc04, 0xd51be33f, /* read IAR1, disable timer */
		0xd518cc24, 0xd5384025, /* EOI, read ELR */
		0xd69f03e0,             /* ERET must not take a stale PPI */
	};
	int fd;

	assert(!ioctl(cpu, KVM_ARM_VCPU_INIT, &init));
	guest_op(0xb9000041, 2, GICD);
	guest_op(0xb9000041, 1U << 27, GICR + 0x10080);
	guest_op(0xb9000041, 1U << 27, GICR + 0x10100);
	guest_op(0xd518cce1, 1, 0);
	guest_op(0xd5184601, 0xf8, 0);
	memcpy(ram, code, sizeof(code));
	memcpy(ram + 0x280 / 4, handler, sizeof(handler));
	set_reg(ARM64_SYS_REG(3, 0, 12, 0, 0), HIGH);
	set_reg(X(1), 1);
	set_reg(PC, HIGH);
	assert(!ioctl(cpu, KVM_RUN, 0) && run->exit_reason == KVM_EXIT_SYSTEM_EVENT);
	assert(get_reg(X(4)) == 27 && get_reg(X(5)) == HIGH + 12 && get_reg(X(6)) == 1);
	fd = ioctl(cpu, KVM_GET_STATS_FD, 0);
	assert(fd >= 0 && stat_field(fd, "irqs") == 1);
	assert(!close(fd));
	assert(!ioctl(cpu, KVM_ARM_VCPU_INIT, &init));
	puts("PASS expired timer IRQ at DAIFClr, acknowledge, disable, EOI and ERET");
}

static void test_its(void)
{
	const uint32_t strw = 0xb9000041, strx = 0xf9000041;
	const uint32_t iar = 0xd538cc04, eoi = 0xd518cc24;
	struct kvm_create_device dev = { .type = KVM_DEV_TYPE_ARM_VGIC_ITS,
		.flags = KVM_CREATE_DEVICE_TEST };
	struct kvm_device_attr a = { .group = KVM_DEV_ARM_VGIC_GRP_CTRL,
		.attr = KVM_DEV_ARM_VGIC_CTRL_INIT };
	uint64_t base = GICR, count = 1;
	struct kvm_userspace_memory_region slot = { .slot = 3, .guest_phys_addr = GITS,
		.memory_size = 0x60000 };
	struct kvm_msi msi = { .address_lo = GITS + 0x10040, .devid = 8 };
	struct kvm_irq_routing *map = calloc(1, sizeof(*map) + 2 * sizeof(map->entries[0]));
	struct kvm_irqfd irq = { .fd = eventfd(0, EFD_NONBLOCK), .gsi = 256 };
	unsigned char *pages = mmap(NULL, slot.memory_size, PROT_READ | PROT_WRITE,
				    MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	uint64_t *queue = (uint64_t *)pages;
	int its;

	assert(pages != MAP_FAILED && map && (int)irq.fd >= 0);
	assert(ioctl(vm, KVM_CHECK_EXTENSION, KVM_CAP_IRQ_ROUTING) > 256);
	assert(ioctl(vm, KVM_CHECK_EXTENSION, KVM_CAP_SIGNAL_MSI) == 1);
	assert(ioctl(vm, KVM_CHECK_EXTENSION, KVM_CAP_MSI_DEVID) == 1);
	assert(!ioctl(vm, KVM_CREATE_DEVICE, &dev));
	dev.flags = 0;
	assert(!ioctl(vm, KVM_CREATE_DEVICE, &dev));
	its = dev.fd;
	FAILED(ioctl(vm, KVM_CREATE_DEVICE, &dev), EEXIST);
	assert(!ioctl(its, KVM_SET_DEVICE_ATTR, &a));
	a.group = KVM_DEV_ARM_VGIC_GRP_ITS_REGS;
	FAILED(ioctl(its, KVM_HAS_DEVICE_ATTR, &a), ENXIO);
	a.group = KVM_DEV_ARM_VGIC_GRP_ADDR;
	a.attr = KVM_VGIC_ITS_ADDR_TYPE;
	a.addr = (uintptr_t)&base;
	FAILED(ioctl(its, KVM_SET_DEVICE_ATTR, &a), EINVAL);
	base = GITS;
	assert(!ioctl(its, KVM_SET_DEVICE_ATTR, &a));
	base = 0;
	assert(!ioctl(its, KVM_GET_DEVICE_ATTR, &a) && base == GITS);
	slot.userspace_addr = (uintptr_t)pages;
	FAILED(ioctl(vm, KVM_SET_USER_MEMORY_REGION, &slot), EEXIST);
	slot.guest_phys_addr = TABLES;
	assert(!ioctl(vm, KVM_SET_USER_MEMORY_REGION, &slot));
	guest_op(strx, VALID | (TABLES + 0x10000), GITS + 0x100);
	guest_op(strx, VALID | (TABLES + 0x20000), GITS + 0x108);
	guest_op(strx, VALID | TABLES, GITS + 0x80);
	guest_op(strw, 1, GITS);
	guest_op(strw, 2, GICD);
	guest_op(strx, (TABLES + 0x40000) | 13, GICR + 0x70);
	guest_op(strx, TABLES + 0x50000, GICR + 0x78);
	guest_op(strw, 1, GICR);
	guest_op(0xd518cce1, 1, 0); /* ICC_IGRPEN1_EL1 */
	guest_op(0xd5184601, 255, 0); /* ICC_PMR_EL1 */
	pages[0x40000] = 0x83;
	queue[0] = 9; /* MAPC */
	queue[2] = VALID;
	queue[4] = (8ULL << 32) | 8; /* MAPD */
	queue[5] = 1;
	queue[6] = VALID | (TABLES + 0x30000);
	queue[8] = (8ULL << 32) | 10; /* MAPTI */
	queue[9] = 8192ULL << 32;
	guest_op(strx, 96, GITS + 0x88);
	FAILED(ioctl(vm, KVM_SIGNAL_MSI, &msi), EINVAL);
	msi.flags = KVM_MSI_VALID_DEVID;
	assert(ioctl(vm, KVM_SIGNAL_MSI, &msi) == 1);
	guest_op(iar, 0, 0);
	assert(get_reg(X(4)) == 8192);
	guest_op(eoi, 0, 0);
	guest_op(iar, 0, 0);
	assert(get_reg(X(4)) == 1023);
	map->nr = 1;
	map->entries[0].gsi = irq.gsi;
	map->entries[0].type = KVM_IRQ_ROUTING_MSI;
	map->entries[0].flags = KVM_MSI_VALID_DEVID;
	map->entries[0].u.msi.address_lo = msi.address_lo;
	map->entries[0].u.msi.devid = msi.devid;
	assert(!ioctl(vm, KVM_SET_GSI_ROUTING, map));
	map->nr = 2;
	map->entries[1] = map->entries[0];
	FAILED(ioctl(vm, KVM_SET_GSI_ROUTING, map), EINVAL);
	assert(!ioctl(vm, KVM_IRQFD, &irq));
	assert(write(irq.fd, &count, sizeof(count)) == sizeof(count));
	guest_op(iar, 0, 0);
	assert(get_reg(X(4)) == 8192);
	guest_op(eoi, 0, 0);
	irq.flags = KVM_IRQFD_FLAG_DEASSIGN;
	assert(!ioctl(vm, KVM_IRQFD, &irq));
	assert(!close(irq.fd));
	a.group = KVM_DEV_ARM_VGIC_GRP_CTRL;
	a.attr = KVM_DEV_ARM_ITS_CTRL_RESET;
	a.addr = 0;
	assert(!ioctl(its, KVM_SET_DEVICE_ATTR, &a));
	assert(!ioctl(vm, KVM_SIGNAL_MSI, &msi));
	assert(!close(its));
	slot.memory_size = 0;
	assert(!ioctl(vm, KVM_SET_USER_MEMORY_REGION, &slot));
	assert(!munmap(pages, 0x60000));
	free(map);
}

static void *stop_thread(void *arg)
{
	(void)arg;
	usleep(20000);
	__atomic_store_n(&run->immediate_exit, 1, __ATOMIC_RELEASE);
	return NULL;
}

static void test_timer_access(void)
{
	const uint64_t cntkctl = ARM64_SYS_REG(3, 0, 14, 1, 0);
	const uint64_t esr = ARM64_SYS_REG(3, 0, 5, 2, 0);

	assert(!ioctl(cpu, KVM_ARM_VCPU_INIT, &init));
	ram[0] = 0xd51be341; /* msr CNTV_CVAL_EL0,x1 */
	ram[1] = 0xd4000001; /* svc #0 */
	ram[0x400 / 4] = 0xd4000002;
	set_reg(ARM64_SYS_REG(3, 0, 12, 0, 0), HIGH);
	set_reg(X(0), 0x84000008);
	set_reg(X(1), 77);
	set_reg(cntkctl, 1U << 8);
	set_reg(CORE(regs.pstate), 0x3c0);
	set_reg(PC, HIGH);
	assert(!ioctl(cpu, KVM_RUN, 0) && run->exit_reason == KVM_EXIT_SYSTEM_EVENT);
	assert(get_reg(KVM_REG_ARM_TIMER_CVAL) == 77 && get_reg(esr) == 0x56000000);
	set_reg(X(1), 88);
	set_reg(cntkctl, 1U << 9);
	set_reg(CORE(regs.pstate), 0x3c0);
	set_reg(PC, HIGH);
	assert(!ioctl(cpu, KVM_RUN, 0) && run->exit_reason == KVM_EXIT_SYSTEM_EVENT);
	assert(get_reg(CORE(elr_el1)) == HIGH && get_reg(esr) == 0x6234f826);
	assert(get_reg(KVM_REG_ARM_TIMER_CVAL) == 77);
	puts("PASS CNTKCTL revoke on cached EL0 write, guest SYS64 vector and intact ledger");
}

static void *override_timer(void *arg)
{
	int fd = *(int *)arg;
	uint64_t value = 42;
	struct kvm_one_reg reg = { .id = X(1), .addr = (uintptr_t)&value };
	unsigned int i;

	/* Wait for WFI retirement, without depending on host scheduling. */
	for (i = 0; i < 500 && !stat_field(fd, "exit_steps"); i++)
		usleep(1000);
	assert(i < 500);
	FAILED(ioctl(cpu, KVM_SET_ONE_REG, &reg), EBUSY);
	set_reg(KVM_REG_ARM_TIMER_CVAL, 2000000000);
	usleep(20000);
	FAILED(ioctl(cpu, KVM_SET_ONE_REG, &reg), EBUSY);
	set_reg(KVM_REG_ARM_TIMER_CVAL, 0);
	return NULL;
}

static void test_timer_override(void)
{
	const uint32_t code[] = {
		0xd51be341, 0xd51be322, 0xd503207f, /* CNTV_CVAL, CNTV_CTL, WFI */
		0xd53be343, 0xd53be324, 0xd4000002,
	};
	pthread_t thread;
	uint64_t start;
	int fd;

	assert(!ioctl(cpu, KVM_ARM_VCPU_INIT, &init));
	memcpy(ram, code, sizeof(code));
	set_reg(PC, HIGH);
	set_reg(X(0), 0x84000008);
	set_reg(X(1), 1000000000);
	set_reg(X(2), 1);
	fd = ioctl(cpu, KVM_GET_STATS_FD, 0);
	assert(fd >= 0);
	start = monotonic_ns();
	assert(!pthread_create(&thread, NULL, override_timer, &fd));
	assert(!ioctl(cpu, KVM_RUN, 0) && run->exit_reason == KVM_EXIT_SYSTEM_EVENT);
	assert(!pthread_join(thread, NULL));
	assert(monotonic_ns() - start < 2000000000);
	assert(get_reg(X(1)) == 1000000000 && !get_reg(X(3)) && get_reg(X(4)) == 5);
	assert(stat_field(fd, "exit_steps") == 1 && stat_field(fd, "local_steps") == 3);
	assert(!close(fd));
	puts("PASS live timer override, postponed WFI, guest readback and busy GPR");
}

static void test_idle_stop(void)
{
	pthread_t thread;
	uint64_t start;

	assert(!ioctl(cpu, KVM_ARM_VCPU_INIT, &init));
	ram[0] = 0xd503207f; /* WFI, with a deadline 10 seconds away */
	ram[1] = 0xd4000002;
	set_reg(PC, HIGH);
	set_reg(X(0), 0x84000008);
	set_reg(KVM_REG_ARM_TIMER_CVAL, 1000000000);
	set_reg(KVM_REG_ARM_TIMER_CTL, 1);
	start = monotonic_ns();
	assert(!pthread_create(&thread, NULL, stop_thread, NULL));
	FAILED(ioctl(cpu, KVM_RUN, 0), EINTR);
	assert(!pthread_join(thread, NULL));
	assert(monotonic_ns() - start < 1000000000);
	assert(get_reg(PC) == HIGH + 4 && get_reg(KVM_REG_ARM_TIMER_CTL) == 1);
	run->immediate_exit = 0;
	assert(!ioctl(cpu, KVM_RUN, 0) && run->exit_reason == KVM_EXIT_SYSTEM_EVENT);
}

static void test_stop(void)
{
	pthread_t thread;

	ram[0] = 0x14000000; /* b . */
	set_reg(PC, HIGH);
	assert(!pthread_create(&thread, NULL, stop_thread, NULL));
	FAILED(ioctl(cpu, KVM_RUN, 0), EINTR);
	assert(!pthread_join(thread, NULL));
	assert(get_reg(PC) == HIGH);
	run->immediate_exit = 0;
	ram[0] = 0; /* rewriting shared code forces a fresh translation */
	assert(!ioctl(cpu, KVM_RUN, 0) && run->exit_reason == KVM_EXIT_INTERNAL_ERROR);
	assert(run->internal.ndata >= 3 && run->internal.data[1] == HIGH);
}

int main(void)
{
	alarm(15);
	assert(!access("/sys/module/henged_kvm", F_OK));
	pagesize = sysconf(_SC_PAGESIZE);
	system_fd = open("/dev/kvm", O_RDWR | O_CLOEXEC);
	assert(system_fd >= 0);
	assert(ioctl(system_fd, KVM_GET_API_VERSION, 0) == KVM_API_VERSION);
	assert(ioctl(system_fd, KVM_GET_VCPU_MMAP_SIZE, 0) == pagesize);
	assert(ioctl(system_fd, KVM_CHECK_EXTENSION, KVM_CAP_MAX_VCPUS) == 1);
	assert(!ioctl(system_fd, KVM_CHECK_EXTENSION, KVM_CAP_ARM_SVE));
	vm = ioctl(system_fd, KVM_CREATE_VM, 40);
	assert(vm >= 0);
	cpu = ioctl(vm, KVM_CREATE_VCPU, 0);
	assert(cpu >= 0);
	FAILED(ioctl(vm, KVM_CREATE_VCPU, 0), EEXIST);
	FAILED(ioctl(vm, KVM_CREATE_VCPU, 1), EINVAL);
	assert(!ioctl(vm, KVM_ARM_PREFERRED_TARGET, &init));
	init.features[0] |= 1U << KVM_ARM_VCPU_PSCI_0_2;
	assert(!ioctl(cpu, KVM_ARM_VCPU_INIT, &init));
	run = mmap(NULL, pagesize, PROT_READ | PROT_WRITE, MAP_SHARED, cpu, 0);
	ram = mmap(NULL, 2 * pagesize, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	assert(run != MAP_FAILED && ram != MAP_FAILED);
	test_registers();
	vgic();
	test_slots();
	test_henge();
	test_fp_state();
	test_banks();
	test_joined_branches();
	test_local_calls();
	test_guest_vectors();
	test_stats();
	test_revoke();
	test_timer();
	test_timer_irq();
	test_completion();
	test_events();
	test_its();
	test_timer_access();
	test_timer_override();
	test_idle_stop();
	assert(!close(gic) && !close(vm) && !close(system_fd));
	test_stop();
	assert(!close(cpu));
	assert(!munmap(run, pagesize) && !munmap(ram, 2 * pagesize));
	puts("PASS Henge KVM UAPI, registers, slots, ownership, MMIO, IRQFD, IOEVENTFD, ITS, MSI routing and stop");
	return 0;
}
