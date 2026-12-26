// SPDX-License-Identifier: GPL-2.0
/* Effective addresses, register writeback and device exits. */
#include "execute.h"

/* Do not split an instruction with writeback or multiple registers into
 * device transactions. The VMM may retry it or inject an external abort.
 */
static int sh_nisv(const struct sh_vm *vm, struct sh_cpu *cpu, struct kvm_run *run,
		   __u64 va, __u64 ipa, bool load)
{
	if (!vm->nisv_to_user)
		return -ENOSYS;
	cpu->pending.nisv = true;
	cpu->pending.va = va;
	cpu->pending.next_pc = cpu->core.regs.pc + 4;
	run->arm_nisv.esr_iss = 7 | (load ? 0 : 1U << 6); /* translation fault, WnR */
	run->arm_nisv.fault_ipa = ipa;
	run->exit_reason = KVM_EXIT_ARM_NISV;
	return SH_EXIT;
}

struct sh_operand {
	__u64 *base;
	__u64 addr, next;
	unsigned int size, rt, sign;
	bool read, writeback, vector;
};

/* Only compute the operand here. A positive result is a completed hint.
 * Memory accesses and any updates to the guest registers come later. */
static int sh_decode_operand(struct sh_cpu *cpu, __u32 insn, struct sh_operand *out)
{
	unsigned int size = 1U << (insn >> 30);
	unsigned int rt = insn & 31, rn = (insn >> 5) & 31;
	unsigned int op = (insn >> 22) & 3, sign = op >= 2 ? op : 0;
	bool read = op != 0, writeback = false, vector = insn & (1U << 26);
	__u64 *base = sh_gpr_or_sp(cpu, rn);
	__u64 addr, next = 0;

	if (vector) {
		if (!sh_simd_enabled(cpu) || (op >= 2 && size != 1))
			return -EOPNOTSUPP;
		if (op >= 2)
			size = 16;
		read = op & 1;
		sign = 0;
	}
	if ((insn & 0x3f000000) == 0x18000000) { /* LDR / LDRSW literal */
		__u64 imm = (insn >> 5) & 0x7ffff;

		if ((insn >> 30) == 3)
			return SH_ADVANCE; /* PRFM */
		read = true;
		sign = (insn >> 30) == 2 ? 2 : 0;
		size = (insn >> 30) == 1 ? 8 : 4;
		addr = cpu->core.regs.pc + (((imm ^ 0x40000) - 0x40000) << 2);
	} else if (size == 8 && op == 2 && (insn & (1U << 24))) {
		return SH_ADVANCE; /* PRFM unsigned offset */
	} else if (sign && (size == 8 || (size == 4 && op == 3))) {
		return -EOPNOTSUPP;
	} else if (insn & (1U << 24)) { /* unsigned scaled offset */
		addr = *base + ((insn >> 10) & 0xfff) * size;
	} else if (insn & (1U << 21)) { /* UXTW, LSL, SXTW, SXTX */
		unsigned int option = (insn >> 13) & 7;
		__u64 off = sh_read_x(cpu, (insn >> 16) & 31);

		if (((insn >> 10) & 3) != 2 || !(option & 2))
			return -EOPNOTSUPP;
		if (option == 2)
			off = (__u32)off;
		else if (option == 6)
			off = (__s32)off;
		if (insn & (1U << 12))
			off *= size;
		addr = *base + off;
	} else { /* signed imm9, no writeback, post-index or pre-index */
		unsigned int mode = (insn >> 10) & 3;
		__u64 imm = (insn >> 12) & 0x1ff;

		writeback = mode & 1;
		if ((mode == 2 && !sh_unprivileged(insn)) || (writeback && !vector && rn != 31 && rn == rt))
			return -EOPNOTSUPP;
		next = *base + ((imm ^ 0x100) - 0x100);
		addr = mode == 1 ? *base : next;
	}
	if ((addr & (size - 1)) && (cpu->sys.sctlr & 3) != 1)
		return -EOPNOTSUPP;
	*out = (struct sh_operand){
		.base = base, .addr = addr, .next = next, .size = size, .rt = rt, .sign = sign,
		.read = read, .writeback = writeback, .vector = vector,
	};
	return 0;
}

#ifdef SH_EL1
/* A scalar read wholly within an already validated code/data page. The
 * live SP is still in the assembly exchange. Never decode an SP base here.
 * Use the exact same address, extension and writeback rules as sh_transfer. */
bool sh_pinned_load(struct sh_cpu *cpu, __u32 insn, __u64 far, const __u8 *ram)
{
	bool literal = (insn & 0x3f000000) == 0x18000000;
	struct sh_operand op;
	__u64 value = 0;
	unsigned int off = far & 0xfff;

	if (!literal && ((insn & 0x3e000000) != 0x38000000 ||
			 ((insn >> 5) & 31) == 31 || sh_unprivileged(insn)))
		return false;
	if (sh_decode_operand(cpu, insn, &op) || !op.read || op.vector || op.addr != far ||
	    op.size > sizeof(value) || op.size > 4096 - off)
		return false;
	memcpy(&value, ram + off, op.size);
	sh_write_x(cpu, op.rt, sh_load_value(value, op.size, op.sign));
	if (op.writeback)
		*op.base = op.next;
	return true;
}
#endif

int sh_transfer(const struct sh_vm *vm, struct sh_cpu *cpu, struct kvm_run *run, __u32 insn)
{
	struct sh_operand op;
	unsigned int size, rt, sign;
	bool read, writeback;
	__u64 *base, addr, next, ipa, value;
	int ret = sh_decode_operand(cpu, insn, &op);

	if (ret)
		return ret;
	size = op.size;
	rt = op.rt;
	sign = op.sign;
	read = op.read;
	writeback = op.writeback;
	base = op.base;
	addr = op.addr;
	next = op.next;
	if (op.vector) {
		__uint128_t v = read ? 0 : cpu->core.fp_regs.vregs[rt];

		ret = sh_access_guest(vm, cpu, read ? SH_LOAD : SH_STORE, addr, &ipa, &v, size);
		if (ret == -ENOENT)
			return sh_nisv(vm, cpu, run, addr, ipa, read);
		if (ret)
			return ret;
		if (read)
			cpu->core.fp_regs.vregs[rt] = v;
		if (writeback)
			*base = next;
		return SH_ADVANCE;
	}
	value = read ? 0 : sh_read_x(cpu, rt);
	if (sh_unprivileged(insn))
		ret = sh_access_user(vm, cpu, read ? SH_LOAD : SH_STORE, addr, &ipa, &value, size);
	else
		ret = sh_access_guest(vm, cpu, read ? SH_LOAD : SH_STORE, addr, &ipa, &value, size);
	if (!ret) {
		if (read)
			sh_write_x(cpu, rt, sh_load_value(value, size, sign));
		if (writeback)
			*base = next;
		return SH_ADVANCE;
	}
	if (ret != -ENOENT)
		return ret;
	if (addr & (size - 1))
		return -EOPNOTSUPP;
	if (writeback)
		return sh_nisv(vm, cpu, run, addr, ipa, read);
	if (!read && sh_notify(vm, ipa, size, value)) {
		cpu->stats.mmio_exit_kernel++;
		return SH_ADVANCE;
	}

	cpu->pending.va = addr;
	cpu->pending.next_pc = cpu->core.regs.pc + 4;
	cpu->pending.rt = rt;
	cpu->pending.sign = sign;
	cpu->pending.read = read;
	cpu->pending.size = size;
	memset(&run->mmio, 0, sizeof(run->mmio));
	run->mmio.phys_addr = ipa;
	run->mmio.len = size;
	run->mmio.is_write = !read;
	if (!read)
		memcpy(run->mmio.data, &value, size);
	cpu->stats.mmio_exit_user++;
	run->exit_reason = KVM_EXIT_MMIO;
	return SH_EXIT;
}

/* Advanced SIMD LD1/ST1, multiple structures. In the little-endian guest
 * the 1..4 consecutive vectors are a single contiguous byte range for all
 * element arrangements. Stage the entire load before changing registers.
 * A device access must never become several independent MMIO operations. */
int sh_struct_transfer(const struct sh_vm *vm, struct sh_cpu *cpu, struct kvm_run *run, __u32 insn)
{
	unsigned int rt = insn & 31, rn = (insn >> 5) & 31, rm = (insn >> 16) & 31;
	unsigned int width = (insn & (1U << 30)) ? 16 : 8;
	unsigned int elem = 1U << ((insn >> 10) & 3), n, i;
	bool load = insn & (1U << 22), post = insn & (1U << 23);
	__u64 *base = sh_gpr_or_sp(cpu, rn), addr = *base, ipa, delta;
	__u8 data[64];
	int ret;

	if (!sh_simd_enabled(cpu) || (!post && rm) || (rn == 31 && (addr & 15)) ||
	    ((addr & (elem - 1)) && (cpu->sys.sctlr & 3) != 1))
		return -EOPNOTSUPP;
	switch ((insn >> 12) & 15) {
	case 7: n = 1; break;
	case 10: n = 2; break;
	case 6: n = 3; break;
	case 2: n = 4; break;
	default: return -EOPNOTSUPP; /* LD2/3/4 are interleaved */
	}
	delta = rm == 31 ? n * width : sh_read_x(cpu, rm);
	if (!load)
		for (i = 0; i < n; ++i)
			memcpy(data + i * width, &cpu->core.fp_regs.vregs[(rt + i) & 31], width);
	ret = sh_access_guest(vm, cpu, load ? SH_LOAD : SH_STORE, addr, &ipa, data, n * width);
	if (ret == -ENOENT)
		return sh_nisv(vm, cpu, run, addr, ipa, load);
	if (ret)
		return ret;
	if (load) {
		for (i = 0; i < n; ++i) {
			__uint128_t v = 0;

			memcpy(&v, data + i * width, width);
			cpu->core.fp_regs.vregs[(rt + i) & 31] = v;
		}
	}
	if (post)
		*base = addr + delta;
	return SH_ADVANCE;
}

/* Integer or SIMD pairs. Validate both
 * destinations and the base before touching RAM or publishing a device exit.
 */
int sh_pair(const struct sh_vm *vm, struct sh_cpu *cpu, struct kvm_run *run, __u32 insn)
{
	unsigned int rn = (insn >> 5) & 31, rt = insn & 31, rt2 = (insn >> 10) & 31;
	bool vector = insn & (1U << 26);
	unsigned int mode = (insn >> 23) & 3;
	unsigned int size = vector ? 4U << (insn >> 30) : (insn >> 31) ? 8 : 4;
	bool load = (insn >> 22) & 1, writeback = mode & 1;
	__u64 *base = sh_gpr_or_sp(cpu, rn);
	__u64 imm = (insn >> 15) & 0x7f;
	__u64 next = *base + ((imm ^ 64) - 64) * size;
	__u64 ipa, addr = mode == 1 ? *base : next;
	__u8 pair[32];
	int ret;

	if (!mode || ((addr & (size - 1)) && (cpu->sys.sctlr & 3) != 1) ||
	    (vector && (size > 16 || !sh_simd_enabled(cpu))) || (load && rt == rt2) ||
	    (writeback && !vector && rn != 31 && (rn == rt || rn == rt2)) ||
	    (rn == 31 && ((*base & 15) || (writeback && (next & 15)))))
		return -EOPNOTSUPP;
	if (!load) {
		__uint128_t a = vector ? cpu->core.fp_regs.vregs[rt] : sh_read_x(cpu, rt);
		__uint128_t b = vector ? cpu->core.fp_regs.vregs[rt2] : sh_read_x(cpu, rt2);

		memcpy(pair, &a, size);
		memcpy(pair + size, &b, size);
	}
	ret = sh_access_guest(vm, cpu, load ? SH_LOAD : SH_STORE, addr, &ipa, pair, size * 2);
	if (ret == -ENOENT)
		return sh_nisv(vm, cpu, run, addr, ipa, load);
	if (ret)
		return ret;
	if (load) {
		__uint128_t a = 0, b = 0;

		memcpy(&a, pair, size);
		memcpy(&b, pair + size, size);
		if (vector) {
			cpu->core.fp_regs.vregs[rt] = a;
			cpu->core.fp_regs.vregs[rt2] = b;
		} else {
			sh_write_x(cpu, rt, a);
			sh_write_x(cpu, rt2, b);
		}
	}
	if (writeback)
		*base = next;
	return SH_ADVANCE;
}
