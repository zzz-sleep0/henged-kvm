/* SPDX-License-Identifier: GPL-2.0 */
#ifndef SH_EL1_H
#define SH_EL1_H

/* Reserve a single 1 GiB L1 slot in TTBR0. Direct branches span at
 * most 128 MiB, so even the nearest guest code cannot reach the gate. */
#define SH_GATE_VA       0x7020000000
#define SH_GATE_ENTER    0x800
#define SH_REG_PC        256
#define SH_REG_FP        336
#define SH_REG_FPSR      848
#define SH_REG_FPCR      852
#define SH_TTBR          0
#define SH_UPPER         8
#define SH_SP            16
#define SH_STATE         24
#define SH_ESR           32
#define SH_FAR           40
#define SH_FPEN          48
#define SH_FAST          56
#define SH_TICKS         64
#define SH_BR_BASE       0x600
#define SH_BLR_BASE      0x620
#define SH_IC_BASE       0x640
#define SH_DAIF_READ     0x660
#define SH_DAIF_WRITE    0x680
#define SH_DAIF_IMM      0x6a0
#define SH_TLS_READ      0x6c0
#define SH_SP_READ       0x6e0
#define SH_SCTLR_READ    0x700
#define SH_TLBI_BASE     0x720
#define SH_CNTVCT_READ   0x740
#define SH_TLBI_VPN_BITS 44  /* operand[43:0] = VA[55:12] */
#define SH_LITERAL_TLS   4096
#define SH_LITERAL_SP    4104
#define SH_LITERAL_SCTLR 4112
#define SH_LITERAL_TLBI_FIRST 4120
#define SH_LITERAL_TLBI_END   4128
#define SH_LITERAL_CNT_BASE  4136
#define SH_LITERAL_CNT_LIMIT 4144
#define SH_WINDOW_BITS   38
#define SH_GATE_BITS     39
#define SH_VA_BITS       48
/* TPIDRRO_EL0 during one hardware entry, from MSB to LSB. Each
 * counter stops at its own high bit, before carrying into its neighbour. */
/* IC uses bits 63:38. TLBI can coexist with MRS. A CNTVCT sample
 * borrows the MRS count for the last returned delta. Test IC, then
 * TLBI before decoding the sample, since their fields overlap. */
#define SH_CNT_SHIFT     58  /* 63:58 completed counter reads, up to 32 */
#define SH_CNT_STAMP     41  /* 57:41 low 17 hardware ticks at entry */
#define SH_CNT_VALID     40
#define SH_TLBI_SHIFT    40  /* 63:40 TLBI count */
#define SH_TLBI_VALID    39
#define SH_MRS_VALID     38
#define SH_IC_VALID      37  /* 63:38 VPN when IC_VALID is set */
#define SH_PENDING       36  /* a virtual IRQ, FIQ or SError is pending */
#define SH_DAIF_BITS     32  /* 35:32 guest D, A, I, F */
#define SH_OP_SHIFT      23  /* 31:23 IC/MRS count or CNTVCT delta */
#define SH_DAIF_SHIFT    15  /* 22:15 DAIF count, 14:0 branch count */
#define SH_VECTOR_SYNC   0
#define SH_VECTOR_IRQ    1
#define SH_VECTOR_OTHER  2
#define SH_VECTOR_FULL   3

#ifndef __ASSEMBLY__
#include <linux/mmu_notifier.h>
#include <linux/wait.h>
#include <linux/xarray.h>
#include "execute.h"

#define SH_VA_LIMIT (1ULL << SH_WINDOW_BITS)
#define SH_MARKER   0xd42a6900U /* BRK with private immediate */

#define SH_UPPER_BASE (~((1ULL << SH_VA_BITS) - 1))

static inline bool sh_guest_va(u64 va)
{
	return (va < (1ULL << SH_VA_BITS) && (va >> 30) != (SH_GATE_VA >> 30)) ||
	       va >= SH_UPPER_BASE;
}

struct sh_exchange {
	u64 root, upper, sp, state, esr, far, fpen, fast;
#ifdef SH_TIMING
	u64 ticks;
#endif
};

struct sh_watch {
	struct mmu_interval_notifier interval;
	struct sh_el1 *el1;
	unsigned long gfn;
};

/* A private zero-filled page with only guest values. Keep host pointers
 * and other VM state out of the read-only EL1 literal mapping. */
struct sh_literals {
	u64 tls, sp_el0, sctlr;
	u64 tlbi_first, tlbi_end; /* guest VPNs, end exclusive */
	u64 cnt_base, cnt_limit; /* guest CNTVCT and exclusive delta in guest ticks */
};

/* KPTI, software PAN and EL0/EL1 transitions repeatedly alternate
 * between a small set of roots. A view belongs to one complete pair
 * of guest TTBRs (including ASIDs) and one privilege level. */
#define SH_VIEWS 8
struct sh_view {
	/* The transition page detaches TTBR1 using an aligned pair. */
	u64 *root, *empty, *upper;
	u64 ttbr0, ttbr1, last_used;
	struct xarray bindings;
#ifdef SH_TIMING
	struct sh_window *owner;
#endif
	unsigned int tables; /* includes the three roots and the gate path */
	bool lower, high, valid;
};

struct sh_window {
	struct sh_cpu *cpu;
	struct sh_literals *literals;
	struct sh_view views[SH_VIEWS], *view;
	u64 view_clock;
	/* Most recent native interval longer than the overlap threshold. */
	u64 last_start, last_end;
	unsigned int last_cpu;
	bool native_zva;
	u64 entry_hint; /* IC page, empty TLBI range or CNTVCT poll, one entry only */
};

/* window_lock protects the task from publication until detach. A task
 * cannot finish KVM_RUN or release its VM while it is in this array. */
struct sh_runner {
	struct task_struct *task;
	unsigned int requests;
};
#define SH_REQ_IRQ   1U
#define SH_REQ_DRAIN 2U

struct sh_el1 {
	struct mutex *lock;
	struct sh_window *windows[SH_MAX_VCPUS];
	/* Snapshots, reverse mappings and pins span every vCPU and view. */
	struct xarray frames, backing;
	struct hlist_head executable; /* one node per clone with at least one live alias */
	unsigned long pins, clones; /* per unique backing page, under VM mutex */
#ifdef SH_TIMING
	/* MMU notification can drain windows without the VM mutex. */
	atomic64_t drains, drain_ns;
#endif
	/* Notifier counters share window_lock with stale. Pin counters are
	 * serialized by the VM mutex. Count the first cause of each reset. */
	u64 notifier_calls, notifier_hits, notifier_stale;
	u64 notifier_clear, notifier_unmap, notifier_protect;
	u64 pin_retries, pin_stale;
	struct sh_watch watch[SH_MEMSLOTS];
	raw_spinlock_t window_lock;
	struct sh_runner runners[SH_MAX_VCPUS];
	wait_queue_head_t idle;
	unsigned int active; /* registered native windows, including entry preparation */
	bool stale;
};

extern const u8 sh_el1_gate[], sh_el1_gate_end[];
int sh_el1_enter(struct kvm_regs *regs, struct sh_exchange *x);
void sh_select_view(struct sh_window *e, const struct sh_cpu *cpu, bool lower);
int sh_shadow_ic(const struct sh_vm *vm, struct sh_cpu *cpu, u32 insn);
void sh_shadow_asid(const struct sh_vm *vm, struct sh_cpu *cpu, u64 operand, bool broadcast);
void sh_shadow_unmap(const struct sh_vm *vm, struct sh_cpu *cpu, u64 operand, bool broadcast);
int sh_shadow_fault(const struct sh_vm *vm, struct sh_cpu *cpu, struct kvm_run *run,
		    enum sh_access access, u64 va);
bool sh_shadow_mixed(struct sh_window *w, u64 far);
int sh_shadow_word(const struct sh_vm *vm, struct sh_cpu *cpu, u32 *insn);
#endif
#endif
