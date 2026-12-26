/* SPDX-License-Identifier: GPL-2.0 */
#ifndef SH_KVM_EXECUTE_H
#define SH_KVM_EXECUTE_H
#ifdef __KERNEL__
#include <linux/kernel.h>
#include <linux/errno.h>
#include <linux/string.h>
#else
#include "tests/uaccess.h"
#endif
#include "uapi.h"

static inline __u64 *sh_gpr_or_sp(struct sh_cpu *cpu, unsigned int reg)
{
	if (reg != 31)
		return &cpu->core.regs.regs[reg];
	if ((cpu->core.regs.pstate & PSR_MODE_MASK) == PSR_MODE_EL1h)
		return &cpu->core.sp_el1;
	return &cpu->core.regs.sp;
}

static inline __u64 sh_read_x(const struct sh_cpu *cpu, unsigned int reg)
{
	return reg == 31 ? 0 : cpu->core.regs.regs[reg];
}

static inline void sh_write_x(struct sh_cpu *cpu, unsigned int reg, __u64 value)
{
	if (reg != 31)
		cpu->core.regs.regs[reg] = value;
}

/* LDRSB/H may target a 32-bit W register (opc=3) or a 64-bit X (opc=2).
 * LDRSW always targets X. Apply the same extension after an MMIO exit.
 */
static inline __u64 sh_load_value(__u64 value, unsigned int size, unsigned int sign)
{
	if (sign) {
		__u64 bit = 1ULL << (8 * size - 1);

		value = (value ^ bit) - bit;
	}
	return sign == 3 ? (__u32)value : value;
}

static inline void sh_flush_tlb(struct sh_cpu *cpu)
{
	memset(&cpu->tlb, 0, sizeof(cpu->tlb));
}

static inline bool sh_simd_enabled(const struct sh_cpu *cpu)
{
	unsigned int fpen = (cpu->sys.cpacr >> 20) & 3;

	return fpen == 3 || (fpen == 1 && (cpu->core.regs.pstate & PSR_MODE_MASK) != PSR_MODE_EL0t);
}

static inline bool sh_tlbi_asid(__u32 w)
{
	return (w & ~0x41fU) == 0xd5088340; /* ASIDE1 / ASIDE1IS */
}

static inline bool sh_tlbi_all(__u32 w)
{
	return (w & ~0x400U) == 0xd508831f; /* VMALLE1 / VMALLE1IS */
}

static inline bool sh_tlbi_va(__u32 w)
{
	/* VAE1, VAAE1, VALE1 and VAALE1, including the IS forms. */
	return (w & ~0x4dfU) == 0xd5088320;
}

static inline bool sh_ic_all(__u32 w)
{
	return w == 0xd508751f || w == 0xd508711f; /* IALLU / IALLUIS */
}

static inline bool sh_dc_maint(__u32 w)
{
	__u32 op = w & ~31U;

	return op == 0xd50b7b20 || op == 0xd50b7a20 || /* CVAU / CVAC */
	       op == 0xd50b7e20 || op == 0xd5087620;   /* CIVAC / IVAC */
}

static inline bool sh_guest_hint(__u32 w)
{
	/* No BTI, PAuth or event streams in the virtual ID registers. A WFE may
	 * wake spuriously. WFI retains its timer and interrupt semantics. */
	/* Only the backward-compatible HINT encodings use the base ISA
	 * semantics here. Keep the non-HINT encodings out of this path.
	 * Revisit with the ID registers if the vCPU ever gains PAuth. */
	return w == 0xd503251f || /* CHKFEAT X16, no GCS: leave X16 unchanged */
	       (w & ~0xe0U) == 0xd503231f || /* HINT #24..31 (Z/SP) */
	       (w & ~0xc0U) == 0xd503211f || /* HINT #8,10,12,14 (1716) */
	       (w & ~0xc0U) == 0xd503241f || w == 0xd503203f || w == 0xd503205f ||
	       w == 0xd503209f || w == 0xd50320bf || w == 0xd50320ff; /* XPACLRI */
}

static inline bool sh_unprivileged(__u32 insn)
{
	return (insn & 0x3f200c00U) == 0x38000800U; /* LDTR / STTR */
}

int sh_access_user(const struct sh_vm *vm, struct sh_cpu *cpu, enum sh_access access,
		   __u64 va, __u64 *ipa, void *buf, unsigned int size);
int sh_slot(const struct sh_vm *vm, __u64 addr, unsigned int size, bool write);
void sh_mark_dirty(const struct sh_vm *vm, unsigned int slot, __u64 off);
#ifdef SH_EL1
bool sh_local_sysreg(struct sh_cpu *cpu, __u32 insn);
bool sh_pinned_load(struct sh_cpu *cpu, __u32 insn, __u64 far, const __u8 *ram);
int sh_shadow_prepare_write(const struct sh_vm *vm, struct sh_cpu *cpu, unsigned int slot, __u64 ipa);
#endif
int sh_resolve(const struct sh_vm *vm, struct sh_cpu *cpu, enum sh_access access,
	       __u64 va, __u64 *ipa);
int sh_prepare_entry(const struct sh_vm *vm, struct sh_cpu *cpu, const struct kvm_run *run);
int sh_execution_error(struct sh_cpu *cpu, struct kvm_run *run, __u32 insn);
int sh_trap_insn(const struct sh_vm *vm, struct sh_cpu *cpu, struct kvm_run *run, __u32 insn);
int sh_execute(const struct sh_vm *vm, struct sh_cpu *cpu, struct kvm_run *run);
int sh_simd(const struct sh_vm *vm, struct sh_cpu *cpu, __u32 insn);
bool sh_condition(__u64 state, unsigned int cond);
int sh_integer(struct sh_cpu *cpu, __u32 insn);
int sh_exclusive(const struct sh_vm *vm, struct sh_cpu *cpu, __u32 insn);
int sh_transfer(const struct sh_vm *vm, struct sh_cpu *cpu, struct kvm_run *run, __u32 insn);
int sh_struct_transfer(const struct sh_vm *vm, struct sh_cpu *cpu, struct kvm_run *run, __u32 insn);
int sh_pair(const struct sh_vm *vm, struct sh_cpu *cpu, struct kvm_run *run, __u32 insn);
#endif
