/* SPDX-License-Identifier: GPL-2.0 */
/* Use mathematical sums/differences in a wider type as an independent
 * oracle for the interpreter's modulo arithmetic and condition decoder.
 */
static void test_alu(void)
{
	static const __u64 inputs[] = { 0, 1, 2, 0x7ffffffe, 0x7fffffff, 0x80000000,
		0x80000001, 0xffffffff, 1ULL << 32, (1ULL << 63) - 1, 1ULL << 63,
		(1ULL << 63) + 1, ~0ULL - 1, ~0ULL };
	int vm = IO(0, KVM_CREATE_VM, 0), fd = init_cpu(vm);
	__u32 *code = new_ram(1);
	unsigned int cases = 0;

	assert(!region(vm, 0, CODE, code, PAGE_SIZE, KVM_MEM_READONLY));
	code[1] = 0xd503207f; /* WFI */
	for (unsigned int op = 0; op < 4; op++) {
		bool wide = op & 2, sub = op & 1;
		__int128 mod = (__int128)1 << (wide ? 64 : 32);
		__u64 mask = mod - 1;

		code[0] = 0x2b020020 | (op << 30); /* ADD/SUB with flags, Rd=0, Rn=1, Rm=2 */
		for (unsigned int i = 0; i < ARRAY_SIZE(inputs); i++) {
			for (unsigned int j = 0; j < ARRAY_SIZE(inputs); j++) {
				__int128 a = inputs[i] & mask, b = inputs[j] & mask;
				__int128 sum = a + (sub ? -b : b);
				__int128 sa = a >= mod / 2 ? a - mod : a;
				__int128 sb = b >= mod / 2 ? b - mod : b;
				__int128 signed_sum = sa + (sub ? -sb : sb);
				__u64 value = (__u64)sum & mask;
				bool carry = sub ? sum >= 0 : sum >= mod;
				bool overflow = signed_sum < -mod / 2 || signed_sum >= mod / 2;
				__u64 flags = (value >= mod / 2 ? 8 : 0) | (!value ? 4 : 0) |
					(carry ? 2 : 0) | overflow;

				assert(!IO(fd, KVM_ARM_VCPU_INIT, &preferred));
				set64(fd, PC, CODE);
				set64(fd, X(0), ~0ULL);
				set64(fd, X(1), inputs[i]);
				set64(fd, X(2), inputs[j]);
				set64(fd, PSTATE, 0xf00003c5);
				assert(IO(fd, KVM_RUN, 0) == -EAGAIN);
				assert(get64(fd, X(0)) == value && get64(fd, PSTATE) == (flags << 28 | 0x3c5));
				cases++;
			}
		}
	}
	/* Every condition against every NZCV combination, including AL/NV.
	 * Both paths stop on WFI, so a taken branch has a different PC.
	 */
	code[2] = code[1];
	for (unsigned int f = 0; f < 16; f++) {
		bool n = f & 8, z = f & 4, c = f & 2, v = f & 1;
		bool taken[] = { z, !z, c, !c, n, !n, v, !v, c && !z, !c || z,
			n == v, n != v, !z && n == v, z || n != v, true, true };

		for (unsigned int cond = 0; cond < ARRAY_SIZE(taken); cond++) {
			code[0] = 0x54000040 | cond; /* B.cond +8 */
			assert(!IO(fd, KVM_ARM_VCPU_INIT, &preferred));
			set64(fd, PC, CODE);
			set64(fd, PSTATE, (__u64)f << 28 | 5);
			assert(IO(fd, KVM_RUN, 0) == -EAGAIN);
			assert(get64(fd, PC) == CODE + (taken[cond] ? 12 : 8));
		}
	}
	code[0] = code[3] = 0xd503207f;
	for (unsigned int op = 0; op < 4; op++) {
		bool wide = op & 2, nonzero = op & 1;

		code[2] = 0x34ffffc0 | (wide ? 1U << 31 : 0) | (nonzero ? 1U << 24 : 0);
		for (unsigned int i = 0; i < ARRAY_SIZE(inputs); i++) {
			bool take = nonzero == !!(wide ? inputs[i] : (__u32)inputs[i]);

			assert(!IO(fd, KVM_ARM_VCPU_INIT, &preferred));
			set64(fd, PC, CODE + 8);
			set64(fd, X(0), inputs[i]);
			assert(IO(fd, KVM_RUN, 0) == -EAGAIN);
			assert(get64(fd, PC) == CODE + (take ? 4 : 16));
		}
	}
	for (unsigned int bit = 0; bit < 64; bit++) {
		for (unsigned int op = 0; op <= 1; op++) {
			/* TBZ/TBNZ -8, bit index split between bits 31 and 23:19. */
			code[2] = 0x3607ffc0 | ((bit >> 5) << 31) | ((bit & 31) << 19) | (op << 24);
			for (unsigned int set = 0; set <= 1; set++) {
				assert(!IO(fd, KVM_ARM_VCPU_INIT, &preferred));
				set64(fd, PC, CODE + 8);
				set64(fd, X(0), set ? 1ULL << bit : ~(1ULL << bit));
				assert(IO(fd, KVM_RUN, 0) == -EAGAIN);
				assert(get64(fd, PC) == CODE + (op == set ? 4 : 16));
			}
		}
	}
	code[2] = 0x97fffffe; /* BL -8 */
	assert(!IO(fd, KVM_ARM_VCPU_INIT, &preferred));
	set64(fd, PC, CODE + 8);
	assert(IO(fd, KVM_RUN, 0) == -EAGAIN && get64(fd, X(30)) == CODE + 12);
	assert(get64(fd, PC) == CODE + 4);
	drop(fd);
	drop(vm);
	assert(!munmap(code, PAGE_SIZE));
	printf("PASS %u arithmetic cases, 256 NZCV conditions, signed CBZ/CBNZ, TBZ/TBNZ and BL offsets\n", cases);
}
