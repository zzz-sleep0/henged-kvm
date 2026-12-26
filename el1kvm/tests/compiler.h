/* SPDX-License-Identifier: GPL-2.0 */
/* Test the instruction groups used by the Image stub and freestanding C. */
extern const __u32 sh_control[37], sh_address[20], sh_index[13];

/* Generate every logical mask from its repeating pattern, independently of
 * the decoder's highest-set-bit and rotate implementation. Zero is reserved.
 */
static void test_bitmasks(void)
{
	int vm = IO(0, KVM_CREATE_VM, 0), fd = init_cpu(vm);
	struct kvm_run *run = map_run(fd);
	__u32 *code = new_ram(1);
	unsigned int legal = 0;

	assert(!region(vm, 0, CODE, code, PAGE_SIZE, KVM_MEM_READONLY));
	code[1] = 0xd503207f; /* WFI */
	for (unsigned int width = 32; width <= 64; width += 32) {
		__u64 expected[8192] = { 0 };

		for (unsigned int period = 2; period <= width; period *= 2) {
			for (unsigned int count = 1; count < period; count++) {
				unsigned int s = (count - 1 - 2 * period) & 63;

				for (unsigned int r = 0; r < 64; r++) {
					unsigned int encoding = ((period == 64) << 12) | (r << 6) | s;

					assert(!expected[encoding]);
					for (unsigned int bit = 0; bit < width; bit++)
						if ((bit + r) % period < count)
							expected[encoding] |= 1ULL << bit;
				}
			}
		}
		for (unsigned int e = 0; e < ARRAY_SIZE(expected); e++) {
			/* ORR W0, WZR, #imm / ORR X0, XZR, #imm */
			code[0] = (width == 32 ? 0x320003e0 : 0xb20003e0) | (e << 10);
			assert(!IO(fd, KVM_ARM_VCPU_INIT, &preferred));
			set64(fd, PC, CODE);
			set64(fd, X(0), ~0ULL);
			set64(fd, PSTATE, 0xf00003c5);
			if (expected[e]) {
				assert(IO(fd, KVM_RUN, 0) == -EAGAIN);
				assert(get64(fd, PC) == CODE + 8 && get64(fd, X(0)) == expected[e]);
				legal++;
			} else {
				assert(!IO(fd, KVM_RUN, 0) && run->exit_reason == KVM_EXIT_INTERNAL_ERROR);
				assert(get64(fd, PC) == CODE && get64(fd, X(0)) == ~0ULL);
			}
			assert(get64(fd, PSTATE) == 0xf00003c5);
		}
	}
	assert(legal == 11328);
	drop(fd);
	drop(vm);
	assert(!munmap(code, PAGE_SIZE));
	printf("PASS all 16384 W/X logical immediate encodings, %u valid, %u reserved\n", legal, 16384 - legal);
}

static void test_compiler(void)
{
	int vm = IO(0, KVM_CREATE_VM, 0), fd = init_cpu(vm);
	struct kvm_run *run = map_run(fd);
	__u32 *code = new_ram(1);
	__u8 *data = new_ram(2);
	const __u64 a = 0xedcbffff4321ffffULL, b = 0x8765dcba, c = 0xbadc6587;
	const __u64 registers[] = { a, b, c, 0xffff2143ffffcbedULL, 0x60000000, 0x90000000,
		(__u32)~c, -c, b + 1, a, 0x80000000, b & c, 0x80000000, b ^ c, b | c, b & c,
		0x40000000, 4, 0x3c0 };
	const __u64 literal = 0x89abcdef12345678ULL;
	const __u32 word = 0xfeedbeef;
	struct kvm_enable_cap cap = { .cap = KVM_CAP_ARM_NISV_TO_USER };
	struct kvm_vcpu_events abort = { .exception.ext_dabt_pending = 1 };

	assert(!region(vm, 0, CODE, code, PAGE_SIZE, KVM_MEM_READONLY));
	assert(!region(vm, 1, DATA, data, PAGE_SIZE * 2, 0));
	memcpy(code, sh_control, sizeof(sh_control));
	set64(fd, PC, CODE);
	assert(IO(fd, KVM_RUN, 0) == -EAGAIN && get64(fd, PC) == CODE + sizeof(sh_control));
	for (unsigned int i = 0; i < ARRAY_SIZE(registers); i++)
		assert(get64(fd, X(i)) == registers[i]);
	assert(get64(fd, X(20)) == CODE + 8 && get64(fd, X(30)) == CODE + 8);
	assert(get64(fd, X(21)) == CODE + 12 && get64(fd, X(22)) == CODE + 36);
	assert(get64(fd, CORE(sp_el1)) == 0xaaaaaaaaaaaaaaaaULL);
	memcpy(code, sh_address, sizeof(sh_address));
	assert(!IO(fd, KVM_ARM_VCPU_INIT, &preferred));
	set64(fd, PC, CODE);
	set64(fd, X(1), DATA + 16);
	set64(fd, X(5), 0xffffffff00000002ULL);
	set64(fd, X(7), 4);
	data[18] = 0x88;
	assert(IO(fd, KVM_RUN, 0) == -EAGAIN && get64(fd, PC) == CODE + 76);
	assert(get64(fd, X(0)) == literal && get64(fd, X(1)) == DATA + 16);
	assert(get64(fd, X(2)) == word && get64(fd, X(3)) == literal && get64(fd, X(4)) == word);
	assert(data[20] == 0xef && data[21] == 0x56 && get64(fd, X(6)) == 0x5678);
	assert(get64(fd, X(8)) == 0x88 && get64(fd, X(9)) == (__u32)literal && get64(fd, X(10)) == word);
	assert(get64(fd, X(11)) == literal && get64(fd, X(12)) == literal);
	assert(!memcmp(data + 28, &literal, 4) && !memcmp(data + 32, &word, 4));
	assert(!memcmp(data + 40, &literal, 8) && !memcmp(data + 48, &literal, 8));

	/* Failure to complete a writeback instruction must preserve the base and
	 * load destinations. No multi-register transfer may straddle a guest page.
	 */
	assert(!IO(vm, KVM_ENABLE_CAP, &cap));
	code[1] = 0xd503207f;
	for (unsigned int i = 0; i < 6; i++) {
		__u64 off = i == 1 ? 8 : 0, size = i == 2 || i == 3 ? 16 : 8;
		bool store = i & 1;

		code[0] = sh_index[i];
		assert(!IO(fd, KVM_ARM_VCPU_INIT, &preferred));
		set64(fd, PC, CODE);
		set64(fd, X(0), literal);
		set64(fd, X(1), DATA + off);
		set64(fd, X(2), 0x22);
		set64(fd, X(3), 0x33);
		fault = data;
		assert(IO(fd, KVM_RUN, 0) == -EFAULT);
		fault = NULL;
		assert(get64(fd, PC) == CODE && get64(fd, X(1)) == DATA + off);
		assert(get64(fd, X(2)) == 0x22 && get64(fd, X(3)) == 0x33);
		if (i >= 2) {
			__u64 va = DATA + 4096 - size / 2;

			set64(fd, X(1), va);
			assert(!IO(fd, KVM_RUN, 0) && run->exit_reason == KVM_EXIT_INTERNAL_ERROR);
			assert(get64(fd, PC) == CODE && get64(fd, X(1)) == va);
			assert(!memcmp(data + 4088, (__u8[16]){ 0 }, 16));
		}
		set64(fd, X(1), MMIO + off);
		assert(!IO(fd, KVM_RUN, 0) && run->exit_reason == KVM_EXIT_ARM_NISV);
		assert(run->arm_nisv.fault_ipa == MMIO && run->arm_nisv.esr_iss == (store ? 0x47 : 7));
		assert(!IO(fd, KVM_SET_VCPU_EVENTS, &abort));
		assert(get64(fd, CORE(elr_el1)) == CODE && get64(fd, S1_FAR) == MMIO);
		assert(get64(fd, X(1)) == MMIO + off && get64(fd, X(2)) == 0x22 && get64(fd, X(3)) == 0x33);
	}
	for (unsigned int i = 6; i < ARRAY_SIZE(sh_index); i++) {
		code[0] = sh_index[i];
		assert(!IO(fd, KVM_ARM_VCPU_INIT, &preferred));
		set64(fd, PC, CODE);
		set64(fd, X(0), 0xffffffff80000012ULL);
		set64(fd, X(1), 0x100000008ULL);
		if (i < 9) {
			set64(fd, PSTATE, 0);
			assert(!IO(fd, KVM_RUN, 0) && run->exit_reason == KVM_EXIT_INTERNAL_ERROR);
			assert(!get64(fd, PSTATE) && get64(fd, PC) == CODE);
			set64(fd, PSTATE, 0x3c5);
		}
		assert(IO(fd, KVM_RUN, 0) == -EAGAIN);
		if (i == 8)
			assert(get64(fd, PSTATE) == 5);
		if (i == 9)
			assert(get64(fd, PSTATE) == 0x800003c5);
		if (i == 11 || i == 12)
			assert(get64(fd, X(2)) == (i == 11 ? 0x900000128ULL : 0x2c));
	}
	drop(fd);
	drop(vm);
	assert(!munmap(code, PAGE_SIZE) && !munmap(data, 2 * PAGE_SIZE));
	puts("PASS Image stub and C instructions, W/X pairs, indexed writeback, faults and NISV");
}
