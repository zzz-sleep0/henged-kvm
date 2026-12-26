/* SPDX-License-Identifier: GPL-2.0 */
/* Drive both bitmap protocols through the VM fd, with real guest stores. */
static int dirty_store(int fd, __u64 pa)
{
	assert(!IO(fd, KVM_ARM_VCPU_INIT, &preferred));
	set64(fd, PC, CODE);
	set64(fd, X(0), 0x8877665544332211ULL);
	set64(fd, X(1), pa);
	return IO(fd, KVM_RUN, 0);
}

static void test_dirty(void)
{
	const __u64 bytes = 131 * PAGE_SIZE, moved = 0x2000000;
	const __u32 flags = KVM_MEM_LOG_DIRTY_PAGES;
	int vm = IO(0, KVM_CREATE_VM, 0), fd = init_cpu(vm);
	struct kvm_run *run = map_run(fd);
	__u64 bits[4] = { 0, 0, 0, 0xfeed };
	__u64 mask[3] = { ~0ULL, ~0ULL, ~0ULL };
	struct kvm_dirty_log log = { .slot = 1, .dirty_bitmap = bits };
	struct kvm_clear_dirty_log clear = { .slot = 1, .dirty_bitmap = mask, .num_pages = 131 };
	struct kvm_enable_cap cap = { .cap = KVM_CAP_MANUAL_DIRTY_LOG_PROTECT2 };
	__u32 *code = new_ram(1);
	unsigned char *ram = new_ram(131);
	const unsigned int offsets[] = { 0, 63, 64, 66, 127, 128, 130 };

	code[0] = sh_widths[6]; /* STR X0, [X1] */
	code[1] = 0xd503207f; /* WFI */
	assert(IO(vm, KVM_CHECK_EXTENSION, cap.cap) == 3);
	assert(!IO(vm, KVM_CHECK_EXTENSION, KVM_CAP_MANUAL_DIRTY_LOG_PROTECT));
	assert(IO(vm, KVM_GET_DIRTY_LOG, NULL) == -EFAULT);
	assert(IO(vm, KVM_CLEAR_DIRTY_LOG, NULL) == -EFAULT);
	assert(IO(fd, KVM_GET_DIRTY_LOG, &log) == -ENOTTY);
	assert(IO(vm, KVM_GET_DIRTY_LOG, &log) == -ENOENT);
	assert(IO(vm, KVM_CLEAR_DIRTY_LOG, &clear) == -ENOENT);
	assert(!region(vm, 0, CODE, code, PAGE_SIZE, KVM_MEM_READONLY | flags));
	assert(!region(vm, 1, DATA, ram, bytes, 0));
	assert(IO(vm, KVM_GET_DIRTY_LOG, &log) == -ENOENT);
	assert(dirty_store(fd, DATA) == -EAGAIN);
	assert(!region(vm, 1, DATA, ram, bytes, flags));
	assert(!IO(vm, KVM_GET_DIRTY_LOG, &log) && !(bits[0] | bits[1] | bits[2]));
	for (unsigned int i = 0; i < ARRAY_SIZE(offsets); i++)
		assert(dirty_store(fd, DATA + offsets[i] * PAGE_SIZE + 24) == -EAGAIN);
	assert(!dirty_store(fd, CODE)); /* read-only memslot exits to the VMM */
	check_mmio(run, true, 8, CODE, 0x8877665544332211ULL);
	log.slot = 0;
	assert(!IO(vm, KVM_GET_DIRTY_LOG, &log) && !bits[0]);
	log.slot = clear.slot = SH_MEMSLOTS;
	assert(IO(vm, KVM_GET_DIRTY_LOG, &log) == -EINVAL);
	assert(IO(vm, KVM_CLEAR_DIRTY_LOG, &clear) == -EINVAL);
	log.slot = clear.slot = 1;
	fault = bits;
	assert(IO(vm, KVM_GET_DIRTY_LOG, &log) == -EFAULT);
	fault = NULL;
	assert(!IO(vm, KVM_GET_DIRTY_LOG, &log) && last_copy == 24);
	assert(bits[0] == (1ULL << 63 | 1) && bits[1] == (1ULL << 63 | 5));
	assert(bits[2] == 5 && bits[3] == 0xfeed);
	assert(!IO(vm, KVM_GET_DIRTY_LOG, &log) && !(bits[0] | bits[1] | bits[2]));
	/* A short host copy can modify the first half of a store. Do not lose
	 * its dirty bit even though the guest instruction will be retried.
	 */
	fault = ram + 3 * PAGE_SIZE;
	assert(dirty_store(fd, DATA + 3 * PAGE_SIZE) == -EFAULT);
	fault = NULL;
	assert(get64(fd, PC) == CODE && !IO(vm, KVM_GET_DIRTY_LOG, &log) && bits[0] == 8);
	assert(IO(fd, KVM_RUN, 0) == -EAGAIN);
	assert(!IO(vm, KVM_GET_DIRTY_LOG, &log) && bits[0] == 8);
	cap.args[0] = 2; /* INITIALLY_SET depends on MANUAL_PROTECT_ENABLE */
	assert(IO(vm, KVM_ENABLE_CAP, &cap) == -EINVAL);
	cap.args[0] = 1ULL << 32;
	assert(IO(vm, KVM_ENABLE_CAP, &cap) == -EINVAL);
	cap.args[0] = 3;
	cap.flags = 1;
	assert(IO(vm, KVM_ENABLE_CAP, &cap) == -EINVAL);
	cap.flags = 0;
	assert(!IO(vm, KVM_ENABLE_CAP, &cap));
	assert(!IO(vm, KVM_GET_DIRTY_LOG, &log) && !bits[0]); /* no retroactive fill */
	assert(!region(vm, 1, DATA, ram, bytes, 0));
	assert(!region(vm, 1, DATA, ram, bytes, flags));
	for (int i = 0; i < 2; i++) {
		assert(!IO(vm, KVM_GET_DIRTY_LOG, &log));
		assert(bits[0] == ~0ULL && bits[1] == ~0ULL && bits[2] == 7 && bits[3] == 0xfeed);
	}
	fault = mask;
	assert(IO(vm, KVM_CLEAR_DIRTY_LOG, &clear) == -EFAULT);
	fault = NULL;
	clear.first_page = 1;
	assert(IO(vm, KVM_CLEAR_DIRTY_LOG, &clear) == -EINVAL);
	clear.first_page = ~63ULL;
	assert(IO(vm, KVM_CLEAR_DIRTY_LOG, &clear) == -EINVAL);
	clear.first_page = 64;
	clear.num_pages = 68;
	assert(IO(vm, KVM_CLEAR_DIRTY_LOG, &clear) == -EINVAL);
	clear.num_pages = 63;
	assert(IO(vm, KVM_CLEAR_DIRTY_LOG, &clear) == -EINVAL);
	clear.num_pages = 0;
	assert(!IO(vm, KVM_CLEAR_DIRTY_LOG, &clear));
	clear.num_pages = 67; /* the tail word contains only three pages */
	mask[0] = 0x81;
	mask[1] = ~2ULL;
	assert(!IO(vm, KVM_CLEAR_DIRTY_LOG, &clear) && last_copy == 16);
	assert(!IO(vm, KVM_GET_DIRTY_LOG, &log));
	assert(bits[0] == ~0ULL && bits[1] == ~0x81ULL && bits[2] == 2);
	assert(!region(vm, 1, moved, ram, bytes, flags));
	assert(region(vm, 1, CODE, ram, bytes, 0) == -EEXIST);
	assert(!IO(vm, KVM_GET_DIRTY_LOG, &log) && bits[1] == ~0x81ULL && bits[2] == 2);
	assert(dirty_store(fd, moved + 64 * PAGE_SIZE) == -EAGAIN);
	assert(!IO(vm, KVM_GET_DIRTY_LOG, &log) && bits[1] == ~0x80ULL);
	cap.args[0] = 0;
	assert(!IO(vm, KVM_ENABLE_CAP, &cap));
	clear.first_page = 0;
	clear.num_pages = 64;
	mask[0] = 0xff;
	assert(!IO(vm, KVM_CLEAR_DIRTY_LOG, &clear)); /* legal in automatic mode too */
	assert(!IO(vm, KVM_GET_DIRTY_LOG, &log) && bits[0] == ~0xffULL);
	assert(!IO(vm, KVM_GET_DIRTY_LOG, &log) && !(bits[0] | bits[1] | bits[2]));
	assert(!region(vm, 1, 0, NULL, 0, flags));
	assert(IO(vm, KVM_GET_DIRTY_LOG, &log) == -ENOENT);
	cap.args[0] = KVM_DIRTY_LOG_MANUAL_PROTECT_ENABLE;
	assert(!IO(vm, KVM_ENABLE_CAP, &cap) && !region(vm, 1, DATA, ram, bytes, flags));
	assert(!IO(vm, KVM_GET_DIRTY_LOG, &log) && !(bits[0] | bits[1] | bits[2]));
	assert(dirty_store(fd, DATA + bytes - 8) == -EAGAIN);
	assert(!IO(vm, KVM_GET_DIRTY_LOG, &log) && bits[2] == 4);
	assert(!IO(vm, KVM_GET_DIRTY_LOG, &log) && bits[2] == 4);
	drop(vm);
	drop(fd);
	assert(!munmap(code, PAGE_SIZE) && !munmap(ram, bytes));
	puts("PASS dirty log auto/manual, 131 pages, tail masks, failed copies, move, disable and delete");
}
