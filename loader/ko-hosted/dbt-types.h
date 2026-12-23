/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef HOSTED_DBT_TYPES_H
#define HOSTED_DBT_TYPES_H

#include <linux/types.h>

/* Private types. RAM and flash size constants apply only to offline tests.
 * All addresses seen by the guest and reported below are guest addresses.
 */
#define HKVM_DBT_BASE (1ULL << 30)
#define HKVM_DBT_DEFAULT_RAM (64U << 20)
#define HKVM_DBT_MAX_RAM (256U << 20)
#define HKVM_DBT_DEFAULT_STEPS (1U << 20)
#define HKVM_DBT_MAX_STEPS (1U << 26) /* explicit long probes, still bounded */

/* Default stop is just before the first write of SCTLR_EL1.M = 1. */
#define HKVM_DBT_F_STAGE1 1U
/* Explicit opt-in. Model a single-CPU GIC, timers and a PL011 UART. */
#define HKVM_DBT_F_BOARD 2U
#define HKVM_DBT_F_PREPARE 4U /* pretranslate reachable boot blocks */
#define HKVM_DBT_F_EXCEPTIONS 8U /* deliver stage 1 aborts, A64 EL0 and SVC */
/* With firmware the input begins with two private flash banks. The
 * remainder is copied into RAM at HKVM_DBT_BASE (the FDT for QEMU virt). */
#define HKVM_DBT_F_FIRMWARE 16U
#define HKVM_DBT_BANK (64U << 20)
#define HKVM_DBT_FLASH (2U * HKVM_DBT_BANK)
#define HKVM_DBT_UART_SIZE 4096U

struct hkvm_dbt_input {
	__aligned_u64 x0;
	__aligned_u64 stop_pc; /* optional VA, zero disables the breakpoint */
	__u32 size, ram_size;
	__u32 entry_offset, budget;
	__u32 flags, reserved;
};

enum hkvm_dbt_exit {
	HKVM_DBT_BUDGET = 1,
	HKVM_DBT_UNSUPPORTED,
	HKVM_DBT_FETCH,
	HKVM_DBT_DATA,
	HKVM_DBT_SYSREG,
	HKVM_DBT_STATE,
	HKVM_DBT_WFI,
	HKVM_DBT_WFE,
	HKVM_DBT_HVC,
	HKVM_DBT_SMC,
	HKVM_DBT_SVC,
	HKVM_DBT_BRK,
	HKVM_DBT_MMU,
	HKVM_DBT_BREAKPOINT,
	HKVM_DBT_STOPPED,
	HKVM_DBT_POWEROFF,
	HKVM_DBT_REBOOT,
};

/* Software walk diagnostics, not architectural exception syndromes. */
enum hkvm_dbt_fault {
	HKVM_DBT_FAULT_NONE,
	HKVM_DBT_FAULT_ALIGNMENT,
	HKVM_DBT_FAULT_ADDRESS,
	HKVM_DBT_FAULT_CONFIG,
	HKVM_DBT_FAULT_TABLE,
	HKVM_DBT_FAULT_DESCRIPTOR,
	HKVM_DBT_FAULT_AF,
	HKVM_DBT_FAULT_PERMISSION,
	HKVM_DBT_FAULT_ATTRIBUTE,
	HKVM_DBT_FAULT_RAM,
};

/* For an intercepted instruction, pc points at it and steps excludes it.
 * On budget exhaustion pc is the next PC. info is the fault address or
 * the proposed SCTLR_EL1 at MMU enable. No result authorizes native entry.
 */
struct hkvm_dbt_result {
	__aligned_u64 x[31];
	__aligned_u64 sp, pc, info;
	__aligned_u64 ttbr0, ttbr1, tcr, sctlr;
	__u32 reason, insn, steps, nzcv;
	__u64 dispatches, decoded_ops;
	__u32 translations, hits, invalidations, stores;
	__u32 patches, linked_hits;
	__u32 walks, fault;
	__aligned_u64 tlb_hits, tlb_rechecks, tlb_flushes;
	__aligned_u64 total_steps, local_steps, neon_steps, neon_runs;
	__aligned_u64 fused_steps, fused_runs, generated_steps, generated_runs, fallback_steps;
	__aligned_u64 emitted_runs, emitted_words, emit_errors, code_flushes, published_runs;
	__aligned_u64 pin_acquires, pin_evictions, pin_upgrades;
	__aligned_u64 exit_steps; /* completed MMIO and blocked waits */
	__u32 prepared, prepared_hits, stack_ops, rejected;
	__u32 irqs, uart_bytes;
	__u32 aborts, syscalls, el0_entries, current_el;
	__aligned_u64 esr, far;
#ifndef __KERNEL__
	__u8 uart[HKVM_DBT_UART_SIZE]; /* test console */
#endif
};

#ifndef __KERNEL__
struct hkvm_dbt_slice {
	__aligned_u64 stop_pc;
	__u32 budget, reserved;
	struct hkvm_dbt_result out;
};

/* Offline test console. All bytes are accepted or none.
 * -EAGAIN means the guest must consume some input before a retry. */
#define HKVM_DBT_RX_SIZE 64U
struct hkvm_dbt_rx {
	__u32 size, reserved;
	__u8 data[HKVM_DBT_RX_SIZE];
};

/* Immutable disk for offline tests. */
#define HKVM_DBT_MAX_DISK (64U << 20)

#endif
#endif
