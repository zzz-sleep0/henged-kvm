/* SPDX-License-Identifier: GPL-2.0 */
/* Included by check.c to exercise stage 1 through the same fd/ioctl boundary. */
#define S1_ROOT 0x200000ULL
#define S1_VA   0x4000200000ULL /* L1[256], L2[1] */
#define S1_TCR  ARM64_SYS_REG(3, 0, 2, 0, 2)
#define S1_TTBR ARM64_SYS_REG(3, 0, 2, 0, 0)
#define S1_TTBR1 ARM64_SYS_REG(3, 0, 2, 0, 1)
#define S1_MAIR ARM64_SYS_REG(3, 0, 10, 2, 0)
#define S1_VBAR ARM64_SYS_REG(3, 0, 12, 0, 0)
#define S1_ESR  ARM64_SYS_REG(3, 0, 5, 2, 0)
#define S1_FAR  ARM64_SYS_REG(3, 0, 6, 0, 0)
#define S1_TCR_VALUE 0x280993519ULL
#define S1_DATA (S1_VA + 0x1000)
#define S1_DEV  (S1_VA + 0x2000)
#define S1_VEC  (S1_VA + 0x3000)

static void stage1_reset(int fd, __u64 state, __u64 pc, __u64 addr)
{
	assert(!IO(fd, KVM_ARM_VCPU_INIT, &preferred));
	set64(fd, S1_TTBR, S1_ROOT | (0x42ULL << 48)); /* ASID is not an address bit */
	set64(fd, S1_TCR, S1_TCR_VALUE);
	set64(fd, S1_MAIR, 0xff);
	set64(fd, S1_VBAR, S1_VEC);
	set64(fd, SCTLR, 1);
	set64(fd, PSTATE, state);
	set64(fd, PC, pc);
	set64(fd, X(1), addr);
	set64(fd, X(0), 0x123456789abcdef0ULL);
	set64(fd, X(2), 0x55);
}

/* A WFI in each vector gives us a stop point with no extra VMM accesses. */
static void stage1_abort(int fd, __u64 esr, __u64 va)
{
	__u64 pc = get64(fd, PC), state = get64(fd, PSTATE);
	__u64 mode = state & PSR_MODE_MASK;
	__u64 vector = S1_VEC + (mode == PSR_MODE_EL0t ? 0x400 : mode == PSR_MODE_EL1h ? 0x200 : 0);

	assert(IO(fd, KVM_RUN, 0) == -EAGAIN);
	assert(get64(fd, PC) == vector + 4 && get64(fd, CORE(elr_el1)) == pc);
	assert(get64(fd, CORE(spsr[0])) == state && get64(fd, S1_ESR) == esr);
	assert(get64(fd, S1_FAR) == va && get64(fd, X(2)) == 0x55);
	assert(get64(fd, PSTATE) == ((state & 0xf0000000ULL) | 0x3c5));
}

static void test_stage1(void)
{
	extern const __u32 sh_proto[12], sh_s1_regs[5], sh_s1_user[5];
	extern const __u32 sh_exc_main[6], sh_exc_handler[8], sh_guest_main[10], sh_guest_handler[15];
	extern const __u32 sh_fault_main[7], sh_handler[16];
	extern int close(int);
	int vm = IO(0, KVM_CREATE_VM, 0), fd = init_cpu(vm);
	struct kvm_run *run = map_run(fd);
	__u64 bits[2] = { 0, ~0ULL };
	struct kvm_dirty_log log = { .slot = 0, .dirty_bitmap = bits };
	struct kvm_vcpu_events events = { .exception.ext_dabt_pending = 1 };
	struct kvm_enable_cap cap = { .cap = KVM_CAP_ARM_NISV_TO_USER };
	unsigned char *ram = new_ram(8);
	__u64 *l1 = (void *)ram, *l2 = (void *)(ram + 4096), *l3 = (void *)(ram + 8192);
	__u32 *code = (void *)(ram + 0x3000), *vectors = (void *)(ram + 0x5000);
	__u64 *data = (void *)(ram + 0x4000);
	const __u64 invalid_tcr[] = { 0, 15, 40, 25 | 1 << 6, 25 | 1 << 7, 25 | 1 << 12,
		25 | 1 << 14, 25 | 2 << 14, 25 | 3 << 14, 25 | 3ULL << 32, 25 | 1ULL << 35,
		25 | 1ULL << 39, 25 | 1ULL << 40, 25 | 1ULL << 59 };
	int counter = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
	struct kvm_ioeventfd ioevent = { .addr = MMIO + 8, .len = 8, .fd = counter };
	eventfd_t count;

	assert(counter >= 0 && !region(vm, 0, S1_ROOT, ram, 8 * PAGE_SIZE, KVM_MEM_LOG_DIRTY_PAGES));
	l1[256] = 0x201003;
	l2[1] = 0x202003;
	l3[0] = 0x203783; /* code RO */
	l3[1] = 0x204703; /* data RW */
	l3[2] = MMIO | 0x0060000000000407ULL; /* device RW XN */
	l3[3] = 0x205783; /* vectors RO */
	vectors[0] = vectors[0x200 / 4] = vectors[0x400 / 4] = 0xd503207f; /* WFI */
	code[0] = sh_widths[6]; /* str x0, [x1] */
	code[1] = sh_widths[7]; /* ldr x2, [x1] */
	code[2] = 0xd503207f;
	code[3] = sh_proto[0]; /* STP pre-index */
	code[4] = sh_proto[10]; /* LDP post-index */
	code[5] = 0xd503207f;
	memcpy(code + 8, sh_s1_regs, sizeof(sh_s1_regs));
	stage1_reset(fd, 5, S1_VA + 32, S1_DATA);
	assert(IO(fd, KVM_RUN, 0) == -EAGAIN);
	assert(get64(fd, X(3)) == 1 && get64(fd, X(4)) == get64(fd, S1_TTBR));
	assert(get64(fd, X(5)) == S1_TCR_VALUE && get64(fd, X(6)) == 0xff);
	/* The low and high windows have matching table indices but different
	 * roots. A canonical high PC must use TTBR1, including the ASID case. */
	{
		const __u64 high = 0xffffff8000000000ULL | S1_VA;
		__u64 *upper = (void *)(ram + 0x7000);

		upper[256] = l1[256];
		stage1_reset(fd, 5, high + 4, high + 4096);
		set64(fd, S1_TTBR, S1_ROOT + 0x6000);
		set64(fd, S1_TTBR1, 0x1234000000207000ULL);
		set64(fd, S1_TCR, 0x32b5593519ULL);
		data[0] = 0x4242;
		assert(IO(fd, KVM_RUN, 0) == -EAGAIN && get64(fd, X(2)) == data[0]);
		assert(get64(fd, PC) == high + 12);
		stage1_reset(fd, 5, S1_VA + 4, S1_DATA | (0xabULL << 56));
		set64(fd, S1_TCR, S1_TCR_VALUE | (1ULL << 37));
		assert(IO(fd, KVM_RUN, 0) == -EAGAIN && get64(fd, X(2)) == data[0]);
		/* Replay the 4-level geometry from Debian's EFI boot. Separate
		 * L0 indices for the root, a low vector and a tagged high load. */
		const __u64 wide = 0xffffa38000000000ULL | S1_VA;
		const __u64 tagged = (wide & 0x00ffffffffffffffULL) | 0x1200000000001000ULL;
		const __u64 tcr = 0x500072b5503510ULL;
		__u64 *root = (void *)(ram + 0x6000);

		root[0] = S1_ROOT | 3;
		root[(wide >> 39) & 511] = S1_ROOT | 3;
		stage1_reset(fd, 5, wide + 4, tagged);
		set64(fd, S1_TTBR1, S1_ROOT + 0x6000);
		set64(fd, S1_TCR, tcr);
		assert(IO(fd, KVM_RUN, 0) == -EAGAIN && get64(fd, X(2)) == data[0]);
		assert(get64(fd, PC) == wide + 12);
		/* TBID1 permits a tagged data address but not a tagged fetch. */
		stage1_reset(fd, 5, tagged - 4096, 0);
		set64(fd, S1_TTBR, S1_ROOT + 0x6000);
		set64(fd, S1_TTBR1, S1_ROOT + 0x6000);
		set64(fd, S1_TCR, tcr);
		stage1_abort(fd, 0x86000000, tagged - 4096);
		/* Ubuntu 26.04.1 sets TCMA1 at MMU enable. Check a low fetch,
		 * high tagged load, and that TCMA cannot replace TBI or defeat TBID. */
		stage1_reset(fd, 5, S1_VA + 4, tagged);
		set64(fd, S1_TTBR, S1_ROOT + 0x6000);
		set64(fd, S1_TTBR1, S1_ROOT + 0x6000);
		set64(fd, S1_TCR, 0x04500072b5503510ULL);
		assert(IO(fd, KVM_RUN, 0) == -EAGAIN && get64(fd, X(2)) == data[0]);
		assert(get64(fd, PC) == S1_VA + 12);
		stage1_reset(fd, 5, tagged - 4096, 0);
		set64(fd, S1_TTBR, S1_ROOT + 0x6000);
		set64(fd, S1_TTBR1, S1_ROOT + 0x6000);
		set64(fd, S1_TCR, tcr | (1ULL << 58));
		stage1_abort(fd, 0x86000000, tagged - 4096);
		stage1_reset(fd, 5, S1_VA + 4, S1_DATA | (0xabULL << 56));
		set64(fd, S1_TCR, S1_TCR_VALUE | (1ULL << 57));
		stage1_abort(fd, 0x96000000, S1_DATA | (0xabULL << 56));
		root[0] = root[(wide >> 39) & 511] = 0;
		data[0] = 0;
	}
	/* LDTR/STTR must check EL0 permissions even with a hot EL1 TLB
	 * entry. An EL1 fault still targets the current-EL vector. */
	memcpy(code + 32, sh_s1_user, sizeof(sh_s1_user));
	stage1_reset(fd, 5, S1_VA + 128, S1_DATA);
	assert(IO(fd, KVM_RUN, 0) == -EAGAIN && get64(fd, PC) == S1_VEC + 0x204);
	assert(get64(fd, CORE(elr_el1)) == S1_VA + 132 && get64(fd, S1_ESR) == 0x9600000f);
	assert(get64(fd, X(2)) == 0x55 && get64(fd, S1_FAR) == S1_DATA);
	l3[1] = 0x2047c3; /* EL0 RO */
	stage1_reset(fd, 5, S1_VA + 136, S1_DATA);
	stage1_abort(fd, 0x9600004f, S1_DATA + 8);
	l3[1] = 0x204743; /* EL0 RW */
	stage1_reset(fd, 5, S1_VA + 128, S1_DATA);
	assert(IO(fd, KVM_RUN, 0) == -EAGAIN && get64(fd, PC) == S1_VA + 148);
	assert(get64(fd, X(3)) == data[1] && data[1] == get64(fd, X(0)));
	assert(!IO(vm, KVM_GET_DIRTY_LOG, &log) && bits[0] == (1ULL << (0x4000 / PAGE_SIZE)));
	data[1] = 0;
	l3[1] = 0x204703;
	for (unsigned int i = 0; i < ARRAY_SIZE(invalid_tcr); i++) {
		stage1_reset(fd, 5, S1_VA, S1_DATA);
		set64(fd, S1_TCR, invalid_tcr[i]);
		assert(IO(fd, KVM_RUN, 0) == -EOPNOTSUPP && get64(fd, PC) == S1_VA);
	}
	stage1_reset(fd, 5, S1_VA, S1_DATA);
	set64(fd, S1_TTBR, S1_ROOT + 8);
	assert(IO(fd, KVM_RUN, 0) == -EOPNOTSUPP && !get64(fd, S1_ESR));
	/* Leaf changes are visible between accesses. Bit 20 belongs to the
	 * output address. The last naturally aligned word stays in one page.
	 */
	stage1_reset(fd, 5, S1_VA, S1_DATA + 4088);
	assert(IO(fd, KVM_RUN, 0) == -EAGAIN && data[511] == get64(fd, X(0)));
	assert(get64(fd, X(2)) == data[511]);
	assert(!IO(vm, KVM_GET_DIRTY_LOG, &log) && bits[0] == (1ULL << (0x4000 / PAGE_SIZE)));
	assert(bits[1] == ~0ULL);
	l3[1] = 0x206703;
	stage1_reset(fd, 5, S1_VA, S1_DATA);
	assert(IO(fd, KVM_RUN, 0) == -EAGAIN && !data[0]);
	assert(*(__u64 *)(ram + 0x6000) == get64(fd, X(0)));
	l3[1] = 0x204703;
	/* Valid L1/L2 blocks use the full offset, including a nonzero L3 index. */
	l1[1] = 0x701;
	l2[2] = 0x200701;
	for (int i = 0; i < 2; i++) {
		stage1_reset(fd, 5, S1_VA, i ? S1_VA + 0x204008 : 0x40204008);
		data[1] = 0;
		assert(IO(fd, KVM_RUN, 0) == -EAGAIN && data[1] == get64(fd, X(0)));
		assert(get64(fd, X(2)) == data[1]);
	}
	stage1_reset(fd, 5, S1_VA + 12, S1_DATA);
	set64(fd, CORE(sp_el1), S1_DATA + 16);
	set64(fd, X(29), 55);
	set64(fd, X(30), 77);
	assert(IO(fd, KVM_RUN, 0) == -EAGAIN && data[0] == 55 && data[1] == 77);
	assert(get64(fd, CORE(sp_el1)) == S1_DATA + 16);
	assert(!IO(vm, KVM_GET_DIRTY_LOG, &log));
	assert(bits[0] == ((1ULL << (0x4000 / PAGE_SIZE)) | (1ULL << (0x6000 / PAGE_SIZE))));
	/* No translation, no device transaction. Faulting loads/stores keep
	 * the destination, stack and RAM untouched. Check all three levels.
	 */
	stage1_reset(fd, 5, S1_VA + 4, 0);
	stage1_abort(fd, 0x96000005, 0);
	stage1_reset(fd, 4, S1_VA + 4, S1_VA - 4096);
	stage1_abort(fd, 0x96000006, S1_VA - 4096);
	stage1_reset(fd, 0xa0000005, S1_VA, S1_VA + 0x4000);
	stage1_abort(fd, 0x96000047, S1_VA + 0x4000);
	stage1_reset(fd, 5, S1_VA + 4, 1ULL << 39);
	stage1_abort(fd, 0x96000000, 1ULL << 39);
	l2[2] = 0x201701; /* bad 2 MiB alignment */
	stage1_reset(fd, 5, S1_VA, S1_VA + 0x200000);
	stage1_abort(fd, 0x96000046, S1_VA + 0x200000);
	l2[2] = MMIO | 3; /* no RAM for the L3 table */
	stage1_reset(fd, 5, S1_VA + 4, S1_VA + 0x200000);
	stage1_abort(fd, 0x96000017, S1_VA + 0x200000);
	l3[4] = 0x204701; /* reserved L3 block encoding */
	stage1_reset(fd, 5, S1_VA + 4, S1_VA + 0x4000);
	stage1_abort(fd, 0x96000007, S1_VA + 0x4000);
	l3[4] = (1ULL << 40) | 0x703;
	stage1_reset(fd, 5, S1_VA + 4, S1_VA + 0x4000);
	stage1_abort(fd, 0x96000003, S1_VA + 0x4000);
	l3[4] = (1ULL << 32) | 0x703;
	stage1_reset(fd, 5, S1_VA + 4, S1_VA + 0x4000);
	set64(fd, S1_TCR, 25);
	stage1_abort(fd, 0x96000003, S1_VA + 0x4000);
	l3[4] = 0;
	l3[1] = 0x204383; /* AF clear and RO, access flag fault first */
	stage1_reset(fd, 5, S1_VA, S1_DATA);
	stage1_abort(fd, 0x9600004b, S1_DATA);
	l3[1] = 0x204783;
	stage1_reset(fd, 5, S1_VA + 12, S1_DATA);
	set64(fd, CORE(sp_el1), S1_DATA + 16);
	stage1_abort(fd, 0x9600004f, S1_DATA);
	assert(data[0] == 55 && data[1] == 77 && get64(fd, CORE(sp_el1)) == S1_DATA + 16);
	l3[1] = 0x204703;
	l2[1] |= 1ULL << 62; /* APTable RO */
	stage1_reset(fd, 5, S1_VA, S1_DATA);
	stage1_abort(fd, 0x9600004f, S1_DATA);
	assert(data[0] == 55);
	l2[1] = 0x202003;
	l3[0] |= 1ULL << 53; /* PXN */
	stage1_reset(fd, 5, S1_VA, S1_DATA);
	stage1_abort(fd, 0x8600000f, S1_VA);
	l3[0] = 0x203703; /* WXN */
	stage1_reset(fd, 5, S1_VA, S1_DATA);
	set64(fd, SCTLR, 1 | (1 << 19));
	stage1_abort(fd, 0x8600000f, S1_VA);
	l3[0] = 0x203743; /* EL0 writable */
	stage1_reset(fd, 5, S1_VA, S1_DATA);
	stage1_abort(fd, 0x8600000f, S1_VA);
	l3[0] = 0x2037c3; /* EL0 can execute but cannot access data */
	/* UCI disabled traps before the inaccessible address is resolved.
	 * With UCI, the data abort reports CM and retains the original VA. */
	for (int ic = 0; ic < 2; ++ic) {
		code[40] = ic ? 0xd50b7521 : 0xd50b7b21; /* IC IVAU / DC CVAU, X1 */
		stage1_reset(fd, 0, S1_VA + 160, S1_DATA);
		assert(IO(fd, KVM_RUN, 0) == -EAGAIN && get64(fd, PC) == S1_VEC + 0x404);
		assert(get64(fd, S1_ESR) == (ic ? 0x6212dc2a : 0x6212dc36));
		assert(get64(fd, CORE(elr_el1)) == S1_VA + 160);
		stage1_reset(fd, 0, S1_VA + 160, S1_DATA);
		set64(fd, SCTLR, 1 | (1 << 26));
		stage1_abort(fd, 0x9200010f, S1_DATA);
	}
	stage1_reset(fd, 0, S1_VA + 4, S1_DATA);
	stage1_abort(fd, 0x9200000f, S1_DATA);
	l3[0] |= 1ULL << 54; /* UXN */
	stage1_reset(fd, 0, S1_VA, S1_DATA);
	stage1_abort(fd, 0x8200000f, S1_VA);
	l3[0] = 0x2037c3;
	for (unsigned int bit = 60; bit <= 61; bit++) {
		l1[256] = 0x201003 | (1ULL << bit); /* UXNTable, APTable no EL0 */
		stage1_reset(fd, 0, S1_VA, S1_DATA);
		stage1_abort(fd, 0x8200000f, S1_VA);
	}
	l1[256] = 0x201003;
	l3[0] = 0x203783;
	l2[2] = 0x202003 | (1ULL << 59); /* PXNTable on the alias only */
	stage1_reset(fd, 5, S1_VA + 0x200000, S1_DATA);
	stage1_abort(fd, 0x8600000f, S1_VA + 0x200000);
	/* A fault on the very first vector fetch preserves the first fault,
	 * including FAR and ELR. Repair without reinitializing the vCPU.
	 */
	l3[3] = 0;
	stage1_reset(fd, 5, S1_VA + 4, S1_VA + 0x4000);
	for (int i = 0; i < 2; i++) {
		assert(IO(fd, KVM_RUN, 0) == -ENOEXEC && get64(fd, PC) == S1_VEC + 0x200);
		assert(get64(fd, S1_ESR) == 0x96000007 && get64(fd, S1_FAR) == S1_VA + 0x4000);
		assert(get64(fd, CORE(elr_el1)) == S1_VA + 4);
	}
	l3[3] = 0x205783;
	assert(IO(fd, KVM_RUN, 0) == -EAGAIN && get64(fd, PC) == S1_VEC + 0x204);
	/* Partial host reads of descriptors, instructions and data never count
	 * as MMIO, guest faults, nor successful register writebacks.
	 */
	stage1_reset(fd, 5, S1_VA + 4, S1_DATA);
	const void *failures[] = { l1 + 256, l2 + 1, l3, code + 1, l3 + 1, data };
	for (size_t i = 0; i < ARRAY_SIZE(failures); i++) {
		fault = failures[i];
		assert(IO(fd, KVM_RUN, 0) == -EFAULT && run->exit_reason == KVM_EXIT_UNKNOWN);
		fault = NULL;
		assert(get64(fd, PC) == S1_VA + 4 && !get64(fd, S1_ESR) && get64(fd, X(2)) == 0x55);
	}
	assert(IO(fd, KVM_RUN, 0) == -EAGAIN && get64(fd, X(2)) == 55);
	/* The VMM sees IPA. An injected abort uses the original VA even if
	 * the guest descriptors and shared run page are changed meanwhile.
	 */
	assert(!IO(vm, KVM_IOEVENTFD, &ioevent));
	stage1_reset(fd, 5, S1_VA, S1_DEV + 8);
	assert(!IO(fd, KVM_RUN, 0));
	check_mmio(run, false, 8, MMIO + 8, 0);
	assert(!eventfd_read(counter, &count) && count == 1);
	l3[2] = 0;
	run->mmio.phys_addr = 0;
	assert(!IO(fd, KVM_SET_VCPU_EVENTS, &events));
	assert(get64(fd, S1_ESR) == 0x96000010 && get64(fd, S1_FAR) == S1_DEV + 8);
	assert(get64(fd, CORE(elr_el1)) == S1_VA + 4 && get64(fd, X(2)) == 0x55);
	assert(!IO(vm, KVM_ENABLE_CAP, &cap));
	stage1_reset(fd, 5, S1_VA + 16, S1_DATA);
	set64(fd, CORE(sp_el1), S1_DEV + 32);
	stage1_abort(fd, 0x96000007, S1_DEV + 32); /* no NISV for a stage 1 miss */
	l3[2] = MMIO | 0x0060000000000407ULL;
	stage1_reset(fd, 5, S1_VA + 16, S1_DATA);
	set64(fd, CORE(sp_el1), S1_DEV + 32);
	assert(!IO(fd, KVM_RUN, 0) && run->exit_reason == KVM_EXIT_ARM_NISV);
	assert(run->arm_nisv.fault_ipa == MMIO + 32 && run->arm_nisv.esr_iss == 7);
	run->arm_nisv.fault_ipa = 1;
	assert(!IO(fd, KVM_SET_VCPU_EVENTS, &events));
	assert(get64(fd, S1_FAR) == S1_DEV + 32 && get64(fd, CORE(sp_el1)) == S1_DEV + 32);
	assert(get64(fd, CORE(elr_el1)) == S1_VA + 16);
	assert(!IO(vm, KVM_GET_DIRTY_LOG, &log) && !bits[0]); /* faults, MMIO and eventfd */
	/* Contiguous SIMD structures. A 24-byte load straddles distinct
	 * physical pages. A missing second page must leave the base intact.
	 * A post-indexed device load/store produces one NISV exit. */
	{
		const __u64 fp = ARM64_SYS_REG(3, 0, 1, 0, 2);
		__u8 *lo = (void *)data, *hi = ram + 0x6000;

		code[40] = 0x0cdf603f; /* LD1 {V31.8B,V0.8B,V1.8B}, [X1], #24 */
		code[41] = 0x0c9f607f; /* ST1 {V31.8B,V0.8B,V1.8B}, [X3], #24 */
		code[42] = 0xd503207f;
		for (int i = 0; i < 8; ++i)
			lo[4088 + i] = 0x40 + i;
		for (int i = 0; i < 16; ++i)
			hi[i] = 0x48 + i;
		l3[2] = 0;
		stage1_reset(fd, 5, S1_VA + 160, S1_DATA + 4088);
		set64(fd, fp, 3 << 20);
		stage1_abort(fd, 0x96000007, S1_DEV);
		assert(get64(fd, X(1)) == S1_DATA + 4088);
		l3[2] = 0x206703;
		stage1_reset(fd, 5, S1_VA + 160, S1_DATA + 4088);
		set64(fd, fp, 3 << 20);
		set64(fd, X(3), S1_DATA + 512);
		assert(IO(fd, KVM_RUN, 0) == -EAGAIN && get64(fd, PC) == S1_VA + 172);
		assert(get64(fd, X(1)) == S1_DEV + 16 && get64(fd, X(3)) == S1_DATA + 536);
		for (int i = 0; i < 24; ++i)
			assert(lo[512 + i] == 0x40 + i);
		assert(!IO(vm, KVM_GET_DIRTY_LOG, &log) && bits[0] == (1ULL << (0x4000 / PAGE_SIZE)));
		l3[2] = MMIO | 0x0060000000000407ULL;
		for (int store = 0; store <= 1; ++store) {
			code[40] = store ? 0x4c9f2c72 : 0x4cdf2c32; /* V18..V21, post #64 */
			stage1_reset(fd, 5, S1_VA + 160, S1_DEV);
			set64(fd, fp, 3 << 20);
			set64(fd, X(3), S1_DEV);
			assert(!IO(fd, KVM_RUN, 0) && run->exit_reason == KVM_EXIT_ARM_NISV);
			assert(run->arm_nisv.fault_ipa == MMIO && run->arm_nisv.esr_iss == (7U | (store << 6)));
			assert(get64(fd, PC) == S1_VA + 160 && get64(fd, X(1)) == S1_DEV);
			assert(get64(fd, X(3)) == S1_DEV);
		}
		puts("PASS LD1/ST1 split 24-byte RAM, fault and 64-byte device NISV without writeback");
	}
	/* Replay the exact EL1 experiments. An ordinary RET goes to a guest
	 * WFI stub. The exception handler takes its ELR from SVC or adjusts
	 * the address of a faulting load itself.
	 */
	code[16] = 0xd503207f;
	for (int which = 0; which < 3; which++) {
		const __u32 *body[] = { sh_exc_main, sh_guest_main, sh_fault_main };
		const __u32 *handler[] = { sh_exc_handler, sh_guest_handler, sh_handler };
		size_t sizes[] = { sizeof(sh_exc_main), sizeof(sh_guest_main), sizeof(sh_fault_main) };
		size_t lengths[] = { sizeof(sh_exc_handler), sizeof(sh_guest_handler), sizeof(sh_handler) };

		memcpy(code, body[which], sizes[which]);
		memcpy(vectors + 0x200 / 4, handler[which], lengths[which]);
		for (int i = 0; i < 2; i++) {
			stage1_reset(fd, 0x600003c5, S1_VA, 0);
			set64(fd, X(5), S1_DATA);
			set64(fd, X(30), S1_VA + 64);
			set64(fd, S1_VBAR, 0); /* programmed by the guest */
			memset(data, 0, 64);
			data[0] = S1_VEC;
			if (which == 1)
				data[2] = S1_DATA + 32;
			if (which == 2)
				data[1] = S1_VA + 0x4000;
			assert(IO(fd, KVM_RUN, 0) == -EAGAIN && get64(fd, PC) == S1_VA + 68);
			assert(get64(fd, PSTATE) == 0x600003c5 && get64(fd, S1_VBAR) == S1_VEC);
			assert(get64(fd, X(0)) == (which ? 0x55 : 42));
			assert(get64(fd, CORE(elr_el1)) == S1_VA + 16);
			if (which < 2) {
				assert(get64(fd, S1_ESR) == 0x56000000 && data[1] == 42);
				if (which == 1)
					assert(data[3] == 42 && data[4] == 42 && data[5] == S1_VA + 16);
			} else {
				assert(data[2] == 0x33 && data[3] == 0x33 && data[4] == 0x96000007);
				assert(data[5] == S1_VA + 12 && data[6] == data[1]);
			}
		}
	}
	assert(!close(counter));
	drop(fd);
	drop(vm);
	assert(!munmap(ram, 8 * PAGE_SIZE));
	puts("PASS original el1exc, el1guest, el1fault words twice, SVC #0 result 42, abort 0x33");
	puts("PASS 39/48-bit TTBR0/TTBR1, TBI0/TBI1, TBID1, LDTR/STTR, L1/L2 blocks, L3 pages, AF/AP/PXN/UXN, vector repair, MMIO/NISV VA vs IPA");
}
