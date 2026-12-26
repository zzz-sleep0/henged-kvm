// SPDX-License-Identifier: GPL-2.0
/* Guest translation tables are data in registered VM memory. This code
 * never installs guest mappings in the host or uses a guest VA as a pointer.
 */
#ifdef __KERNEL__
#include <linux/uaccess.h>
#include <asm/futex.h>
#endif
#include "execute.h"

/* Misses denote devices only for data accesses. A bad RAM mapping is EFAULT. */
int sh_slot(const struct sh_vm *vm, __u64 addr, unsigned int size, bool write)
{
	unsigned int i;

	if (addr >= vm->ipa_limit || size > vm->ipa_limit - addr)
		return -EFAULT;
	for (i = 0; i < SH_MEMSLOTS; i++) {
		const struct kvm_userspace_memory_region *slot = &vm->slots[i];
		__u64 off;

		if (addr < slot->guest_phys_addr)
			continue;
		off = addr - slot->guest_phys_addr;
		if (off >= slot->memory_size)
			continue;
		if (size > slot->memory_size - off)
			return -EFAULT;
		if (write && (slot->flags & KVM_MEM_READONLY))
			return -ENOENT;
		return i;
	}
	return -ENOENT;
}

void sh_mark_dirty(const struct sh_vm *vm, unsigned int slot, __u64 off)
{
	__u64 page = off / PAGE_SIZE;

	if (vm->dirty[slot])
		vm->dirty[slot][page / 64] |= 1ULL << (page % 64);
}

static int sh_ram(const struct sh_vm *vm, struct sh_cpu *cpu, __u64 addr,
		  void *buf, unsigned int size, bool write)
{
	int i = sh_slot(vm, addr, size, write);
	void __user *hva;
	__u64 off;

	if (i < 0)
		return i;
	off = addr - vm->slots[i].guest_phys_addr;
	hva = (void __user *)(unsigned long)(vm->slots[i].userspace_addr + off);
	if (write) {
		size_t left;
#ifdef SH_EL1
		/* Covers both halves of a split store, and DC ZVA, which can
		 * arrive without taking an ordinary shadow write fault. */
		int ret = sh_shadow_prepare_write(vm, cpu, i, addr);

		if (ret)
			return ret;
#endif
		left = copy_to_user(hva, buf, size);

		/* Even a partial copy may have modified this RAM page. */
		if (left < size)
			sh_mark_dirty(vm, i, off);
		return left ? -EFAULT : 0;
	}
	return copy_from_user(buf, hva, size) ? -EFAULT : 0;
}

/* AArch64 stage 1, 4 KiB granule, up to four levels starting at L0. These
 * constants are guest architectural fields, independent of host PAGE_SIZE.
 */
/* No SVE or SME in this CPU model, hence no non-faulting accesses
 * affected by NFD. TBID restricts top-byte ignore to data accesses. */
#define SH_TCR_AS        (1ULL << 36)
#define SH_TCR_TBI(n)    (1ULL << (37 + (n)))
#define SH_TCR_TBID(n)   (1ULL << (51 + (n)))
#define SH_TCR_NFD(n)    (1ULL << (53 + (n)))
/* TCMA controls tag checks only. Linux may set it even on a CPU
 * without MTE. It never authorizes a tagged address on its own. */
#define SH_TCR_TCMA(n)   (1ULL << (57 + (n)))
#define SH_TCR_HIGH_OK   (SH_TCR_AS | SH_TCR_TBI(0) | SH_TCR_TBI(1) | SH_TCR_TBID(0) | \
			  SH_TCR_TBID(1) | SH_TCR_NFD(0) | SH_TCR_NFD(1) | \
			  SH_TCR_TCMA(0) | SH_TCR_TCMA(1))
#define SH_DESC_BASE     0x0000fffffffff000ULL
#define SH_DESC_USER     (1ULL << 6)
#define SH_DESC_RO       (1ULL << 7)
#define SH_DESC_AF       (1ULL << 10)
#define SH_DESC_PXN      (1ULL << 53)
#define SH_DESC_UXN      (1ULL << 54)
#define SH_TABLE_PXN     (1ULL << 59)
#define SH_TABLE_UXN     (1ULL << 60)
#define SH_TABLE_NO_USER (1ULL << 61)
#define SH_TABLE_RO      (1ULL << 62)
#define SH_SCTLR_M       1ULL
#define SH_SCTLR_WXN     (1ULL << 19)
#define SH_SCTLR_ENDIAN  (3ULL << 24)
#define SH_FSC_SIZE      0x00U
#define SH_FSC_TRANSLATE 0x04U
#define SH_FSC_ACCESS    0x08U
#define SH_FSC_PERM      0x0cU
#define SH_FSC_EXTERNAL  0x10U
#define SH_FSC_WALK      0x14U

static bool sh_access_allowed(const struct sh_cpu *cpu, enum sh_access access,
			      __u64 desc, __u64 tables, bool unprivileged)
{
	bool el0 = unprivileged || (cpu->core.regs.pstate & PSR_MODE_MASK) == PSR_MODE_EL0t;
	bool user = (desc & SH_DESC_USER) && !(tables & SH_TABLE_NO_USER);
	bool ro = (desc & SH_DESC_RO) || (tables & SH_TABLE_RO);

	if (el0 && !user)
		return false;
	if (access == SH_FETCH) {
		if (!ro && (cpu->sys.sctlr & SH_SCTLR_WXN))
			return false;
		if (el0)
			return !(desc & SH_DESC_UXN) && !(tables & SH_TABLE_UXN);
		/* EL1 cannot execute a mapping writable by EL0. */
		return !(user && !ro) && !(desc & SH_DESC_PXN) && !(tables & SH_TABLE_PXN);
	}
	return access != SH_STORE || !ro;
}

/* A small, disposable software TLB cuts repeated four-level walks during
 * firmware decompression. Tags include privilege and access type. Flush on
 * any guest store that might touch a walked page (hash collisions only
 * cause extra flushes). Re-entry discards all entries, so changes to slots
 * or page tables by the VMM never require a separate shootdown ioctl.
 */
static __u64 sh_table_bit(__u64 ipa)
{
	return 1ULL << ((ipa >> 12) & 63);
}

static void sh_check_table_write(struct sh_cpu *cpu, __u64 ipa)
{
	if (cpu->tlb.tables & sh_table_bit(ipa))
		sh_flush_tlb(cpu);
}

static int sh_walk(const struct sh_vm *vm, struct sh_cpu *cpu, enum sh_access access,
		   __u64 va, __u64 *ipa, bool unprivileged)
{
	bool upper = (va >> 55) & 1;
	__u64 tcr = cpu->sys.tcr, ttbr = upper ? cpu->sys.ttbr1 : cpu->sys.ttbr0;
	__u64 table = ttbr & SH_DESC_BASE, address = va;
	unsigned int field = upper ? 16 : 0;
	unsigned int ips = (tcr >> 32) & 7, tsz = (tcr >> field) & 63;
	unsigned int level, fsc = SH_FSC_SIZE;
	__u64 tables = 0, limit;
	struct sh_translation *entry = &cpu->tlb.entries[access][(va >> 12) & 7];
	__u64 tag = (va & ~0xfffULL) | ((cpu->core.regs.pstate & PSR_MODE_MASK) << 1) | 1;

	/* LDTR/STTR use EL0 permissions but an abort must still save the
	 * actual EL1 state. Never reuse a privileged translation for them. */
	if (unprivileged)
		tag |= 1ULL << 8;
	if (entry->tag == tag) {
		*ipa = entry->page | (va & 0xfff);
		return 0;
	}

	/* Treat ASIDs as tags, never as guest-physical address bits. T0SZ
	 * and T1SZ have independent start levels. Linux enables TBI0 and
	 * AS with its kernel mapping even when no tagged pointer is in use. */
	if (tsz < 16 || tsz > 39 || ((tcr >> (field + 14)) & 3) != (upper ? 2 : 0) ||
	    ((tcr >> (field + 12)) & 3) == 1 || (tcr & (upper ? 0x800000ULL : 0xc0ULL)) ||
	    ((tcr & ~SH_TCR_HIGH_OK) >> 35) || ips > 2 || (ttbr & 0xfff) ||
	    (cpu->core.regs.pstate & (3ULL << 22)))
		return -EOPNOTSUPP;
	if ((tcr & SH_TCR_TBI(upper)) && (access != SH_FETCH || !(tcr & SH_TCR_TBID(upper))))
		address = (va & ((1ULL << 56) - 1)) | (upper ? 0xffULL << 56 : 0);
	limit = 1ULL << (32 + ips * 4);
	if (limit > vm->ipa_limit)
		limit = vm->ipa_limit;
	if ((upper ? ~address : address) >> (64 - tsz) || table >= limit)
		goto fault;
	/* Upper canonical sign bits are not part of a partial root index. */
	address &= (1ULL << (64 - tsz)) - 1;
	for (level = (tsz - 16) / 9; level <= 3; level++) {
		unsigned int shift = 12 + (3 - level) * 9;
		__u64 mask = (1ULL << shift) - 1;
		__u64 addr = table + ((address >> shift) & 511) * 8;
		__u64 desc, base;
		int ret = sh_ram(vm, cpu, addr, &desc, sizeof(desc), false);

		/* A missing table is never a VMM device transaction. A failed
		 * host copy, in contrast, must leave architectural state intact.
		 */
		if (ret == -ENOENT) {
			fsc = SH_FSC_WALK + level;
			goto fault;
		}
		if (ret)
			return ret;
		cpu->tlb.tables |= sh_table_bit(table);
		fsc = SH_FSC_TRANSLATE + level;
		if (!(desc & 1) || ((!level || level == 3) && !(desc & 2)))
			goto fault;
		base = desc & SH_DESC_BASE;
		if (base >= limit) {
			fsc = SH_FSC_SIZE + level;
			goto fault;
		}
		if (level < 3 && (desc & 2)) {
			tables |= desc;
			table = base;
			continue;
		}
		/* L1/L2 blocks and L3 pages. Never round a bad block down. */
		if (base & mask)
			goto fault;
		if (!(desc & SH_DESC_AF)) {
			fsc = SH_FSC_ACCESS + level;
			goto fault;
		}
		if (!sh_access_allowed(cpu, access, desc, tables, unprivileged)) {
			fsc = SH_FSC_PERM + level;
			goto fault;
		}
		*ipa = base | (va & mask);
		entry->tag = tag;
		entry->page = *ipa & ~0xfffULL;
		return 0;
	}
fault:
	if (access != SH_FETCH || !cpu->vector_pending)
		cpu->stats.stage1_faults++;
	return sh_memory_abort(cpu, access, va, cpu->core.regs.pc, fsc);
}

/* One address/permission check shared by slow accesses and shadow faults. */
int sh_resolve(const struct sh_vm *vm, struct sh_cpu *cpu, enum sh_access access,
	       __u64 va, __u64 *ipa)
{
	if (cpu->sys.sctlr & SH_SCTLR_ENDIAN)
		return -EOPNOTSUPP;
	if (cpu->sys.sctlr & SH_SCTLR_M)
		return sh_walk(vm, cpu, access, va, ipa, false);
	*ipa = va;
	return 0;
}

static int sh_access_mode(const struct sh_vm *vm, struct sh_cpu *cpu, enum sh_access access,
			  __u64 va, __u64 *ipa, void *buf, unsigned int size, bool unprivileged)
{
	unsigned int first = 4096 - (va & 0xfff);
	int ret;

	/* LD1/ST1 with three registers transfers 24 or 48 bytes. */
	if (!size || size > 64 || ((size & (size - 1)) && size != 24 && size != 48))
		return -EOPNOTSUPP;
	if (unprivileged && (cpu->sys.sctlr & SH_SCTLR_M)) {
		if (cpu->sys.sctlr & SH_SCTLR_ENDIAN)
			return -EOPNOTSUPP;
		ret = sh_walk(vm, cpu, access, va, ipa, true);
	} else {
		ret = sh_resolve(vm, cpu, access, va, ipa);
	}
	if (ret)
		return ret;
	if (access == SH_STORE) {
		cpu->exclusive.valid = false;
		sh_check_table_write(cpu, *ipa);
	}
	if (size > first) {
		__u64 second;
		bool write = access == SH_STORE;

		/* An MMU-off access uses Device memory semantics. Never split an
		 * access into multiple MMIO exits. Translate and check both RAM
		 * ranges before committing anything to the first page.
		 */
		if (!(cpu->sys.sctlr & SH_SCTLR_M) || access == SH_FETCH)
			return -EOPNOTSUPP;
		ret = sh_walk(vm, cpu, access, va + first, &second, unprivileged);
		if (ret)
			return ret;
		ret = sh_slot(vm, *ipa, first, write);
		if (ret >= 0)
			ret = sh_slot(vm, second, size - first, write);
		if (ret < 0)
			return ret == -ENOENT ? -EOPNOTSUPP : ret;
		if (write) {
			sh_check_table_write(cpu, *ipa);
			sh_check_table_write(cpu, second);
		}
		ret = sh_ram(vm, cpu, *ipa, buf, first, write);
		if (ret)
			return ret;
		return sh_ram(vm, cpu, second, (__u8 *)buf + first, size - first, write);
	}
	ret = sh_ram(vm, cpu, *ipa, buf, size, access == SH_STORE);
	if (ret == -ENOENT && access == SH_FETCH) {
		if (!(cpu->sys.sctlr & SH_SCTLR_M))
			return -ENOEXEC;
		return sh_memory_abort(cpu, access, va, cpu->core.regs.pc, SH_FSC_EXTERNAL);
	}
	return ret;
}

int sh_access_guest(const struct sh_vm *vm, struct sh_cpu *cpu, enum sh_access access,
		    __u64 va, __u64 *ipa, void *buf, unsigned int size)
{
	return sh_access_mode(vm, cpu, access, va, ipa, buf, size, false);
}

int sh_access_user(const struct sh_vm *vm, struct sh_cpu *cpu, enum sh_access access,
		   __u64 va, __u64 *ipa, void *buf, unsigned int size)
{
	return sh_access_mode(vm, cpu, access, va, ipa, buf, size, true);
}

#ifndef SH_EL1
/* A local, word-sized reservation for the single vCPU. A competing change
 * to guest RAM must not be overwritten by a stale read/modify/write. Linux
 * provides a fault-aware user-word compare/exchange on arm64.
 */
static int sh_store_exclusive(const struct sh_vm *vm, struct sh_cpu *cpu,
			      __u64 va, __u32 value, unsigned int rs)
{
	__u64 ipa = va, off;
	__u32 __user *word;
	__u32 observed = cpu->exclusive.value;
	bool failed = true;
	int i, ret;

	if (cpu->sys.sctlr & SH_SCTLR_M) {
		ret = sh_walk(vm, cpu, SH_STORE, va, &ipa, false);
		if (ret)
			return ret;
	}
	i = sh_slot(vm, ipa, sizeof(value), true);
	if (i < 0)
		return i == -ENOENT ? -EOPNOTSUPP : i;
	if (cpu->exclusive.valid && cpu->exclusive.ipa == ipa &&
	    cpu->exclusive.generation == vm->stats.memslot_updates) {
		off = ipa - vm->slots[i].guest_phys_addr;
		word = (__u32 __user *)(unsigned long)(vm->slots[i].userspace_addr + off);
#ifdef __KERNEL__
		ret = futex_atomic_cmpxchg_inatomic(&observed, word, cpu->exclusive.value, value);
		if (ret && ret != -EAGAIN)
			return ret;
		failed = ret || observed != cpu->exclusive.value;
#else
		if (copy_from_user(&observed, word, sizeof(observed)))
			return -EFAULT;
		observed = cpu->exclusive.value;
		failed = !__atomic_compare_exchange_n(word, &observed, value, false,
						      __ATOMIC_SEQ_CST, __ATOMIC_RELAXED);
#endif
		if (!failed) {
			sh_mark_dirty(vm, i, off);
			sh_check_table_write(cpu, ipa);
		}
	}
	cpu->exclusive.valid = false;
	sh_write_x(cpu, rs, failed);
	return SH_ADVANCE;
}

int sh_exclusive(const struct sh_vm *vm, struct sh_cpu *cpu, __u32 insn)
{
	unsigned int rn = (insn >> 5) & 31, rt = insn & 31, rs = (insn >> 16) & 31;
	bool load = insn & (1U << 22), exclusive = !(insn & (1U << 23));
	__u64 va = *sh_gpr_or_sp(cpu, rn), ipa;
	__u32 value = sh_read_x(cpu, rt);
	int ret;

	if (va & 3)
		return -EOPNOTSUPP;
	if (exclusive && !load) {
		if (rs == rt || (rn != 31 && rs == rn))
			return -EOPNOTSUPP;
		return sh_store_exclusive(vm, cpu, va, value, rs);
	}
	if (!load)
		__atomic_thread_fence(__ATOMIC_RELEASE);
	ret = sh_access_guest(vm, cpu, load ? SH_LOAD : SH_STORE, va, &ipa, &value, sizeof(value));
	if (ret)
		return ret == -ENOENT ? -EOPNOTSUPP : ret;
	if (load) {
		if (insn & (1U << 15))
			__atomic_thread_fence(__ATOMIC_ACQUIRE);
		sh_write_x(cpu, rt, value);
		if (exclusive) {
			cpu->exclusive.ipa = ipa;
			cpu->exclusive.value = value;
			cpu->exclusive.generation = vm->stats.memslot_updates;
			cpu->exclusive.valid = true;
		}
	}
	return SH_ADVANCE;
}
#endif
