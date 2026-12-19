/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef HOSTED_VM_H
#define HOSTED_VM_H

#include <linux/types.h>
#ifdef __KERNEL__
#include <linux/sched.h>
#include <linux/wait.h>
#endif

#include "../../abi/hosted-abi.h"
#include "../../abi/hosted-memory.h"
#include "force.h"
#include "events.h"

enum { GUEST_IMAGE, GUEST_SYMBOLS, GUEST_DTB, GUEST_FILE_COUNT };

struct guest_files {
	struct guest_upload *upload;
	const struct firmware *refs[GUEST_FILE_COUNT];
	struct hosted_map ram;
};

enum hosted_exit {
	GUEST_EXIT_NONE,
	GUEST_EXIT_REQUESTED,
	GUEST_EXIT_FAULT,
	GUEST_EXIT_REJECTED,
	GUEST_EXIT_FAILED,
	GUEST_EXIT_RESET,
	GUEST_EXIT_STOPPED,
	GUEST_EXIT_CHECKPOINT,
	GUEST_EXIT_PREEMPTED,
	GUEST_EXIT_FORCED_RESET,
	GUEST_EXIT_REVOKED,
	GUEST_EXIT_VBAR,
	GUEST_EXIT_REBOOT,
	GUEST_EXIT_INVALID,
};

#define PROBE_SHARED_PAGES 4U

struct linux_boot_ctx {
	bool active;
	const struct hosted_map *ram;
	hosted_u64 text_va;
	hosted_u64 image_gpa;
	hosted_u64 image_size;
	hosted_u64 fdt_va;
	hosted_u64 fdt_gpa;
	hosted_u64 fdt_size;
	hosted_u64 hc_va;
	hosted_u64 shared_hpa[PROBE_SHARED_PAGES];
	bool vbar_seen;
};

/* Written by the one run worker. Status samples counters individually. */
struct hosted_vcpu_arch {
	struct linux_boot_ctx boot;
	struct hosted_events events;
	hosted_u64 probe_progress, host_irq_count, guest_masked_calls;
	hosted_u64 last_guest_daif, guest_fp_saved_calls, last_guest_cpacr;
	bool probe_ping_seen, trace1_seen, last_fpsimd_saved;
	bool host_irq_vector_logged, guest_irq_path_logged, host_after_exec;
	unsigned int host_after_exec_irq_logs, host_after_exec_idle_logs;
};

enum hosted_vcpu_state {
	HOSTED_VCPU_IDLE,
	HOSTED_VCPU_RUNNING,
	HOSTED_VCPU_EXITED,
};

#define HOSTED_MAX_VCPUS 8

struct hosted_vcpu {
	unsigned int id, host_cpu;
	unsigned long pending_ipis;
	struct hosted_vm *vm;
	enum hosted_vcpu_state state;
	enum hosted_exit exit_reason;
	enum hosted_force_reason request;
#ifdef __KERNEL__
	wait_queue_head_t wait;
#endif
	hosted_u64 runs;
	char detail[32];
	struct hosted_vcpu_arch arch;
};

/* Control serializes requests. The idle waiter only needs a wake condition.
 * The worker consumes the reason under the control mutex after waking.
 */
static inline void hosted_vcpu_kick(struct hosted_vcpu *vcpu,
				    enum hosted_force_reason reason)
{
#ifdef __KERNEL__
	WRITE_ONCE(vcpu->request, reason);
	wake_up(&vcpu->wait);
#else
	vcpu->request = reason;
#endif
}

struct hosted_vhw {
	unsigned int revoked_mask;
	hosted_u64 reset_count;
};

/* The singleton lives from module insertion until the worker has drained. */
struct hosted_vm {
	struct hosted_pool *pool;
	struct hosted_io *io;
	struct hosted_smp *smp;
	struct guest_files files;
	unsigned int nr_vcpus;
	struct hosted_vcpu vcpus[HOSTED_MAX_VCPUS];
	struct hosted_vhw vhw;
};

/* Initialize before publishing the VM. Only the boot CPU starts runnable. */
static inline void hosted_init_vcpus(struct hosted_vm *vm)
{
	unsigned int id;

	for (id = 0; id < HOSTED_MAX_VCPUS; id++) {
		struct hosted_vcpu *vcpu = &vm->vcpus[id];

		vcpu->host_cpu = id;
		vcpu->id = id;
		vcpu->vm = vm;
#ifdef __KERNEL__
		init_waitqueue_head(&vcpu->wait);
#endif
	}
}

enum hosted_vm_state {
	HOSTED_VM_EMPTY,
	HOSTED_VM_STAGED,
	HOSTED_VM_READY,
};

/* Derive resource state from committed ownership under the control mutex. */
static inline enum hosted_vm_state hosted_vm_state(const struct hosted_vm *vm)
{
	if (!vm->files.refs[GUEST_IMAGE])
		return HOSTED_VM_EMPTY;
	return vm->files.ram.count ? HOSTED_VM_READY : HOSTED_VM_STAGED;
}

/* Serialize send and exit with the control lock. The receiving vCPU
 * atomically takes all pending types, coalescing duplicate notifications.
 */
static inline long hosted_send_ipi(struct hosted_vm *vm, hosted_u64 id, hosted_u64 nr)
{
	struct hosted_vcpu *target;

	if (id >= HOSTED_MAX_VCPUS || nr >= HOSTED_IPI_COUNT)
		return HOSTED_EINVAL;
	target = &vm->vcpus[id];
	if (target->state != HOSTED_VCPU_RUNNING || target->request != HOSTED_FORCE_NONE)
		return HOSTED_EPERM;
#ifdef __KERNEL__
	/* Publish guest writes before the receiver claims the IPI. */
	smp_mb__before_atomic();
	set_bit(nr, &target->pending_ipis);
	wake_up(&target->wait);
#else
	__atomic_fetch_or(&target->pending_ipis, 1UL << nr, __ATOMIC_RELEASE);
#endif
	return HOSTED_OK;
}

static inline unsigned long hosted_claim_ipis(struct hosted_vcpu *vcpu)
{
#ifdef __KERNEL__
	return xchg(&vcpu->pending_ipis, 0UL) << HOSTED_IPI_SHIFT;
#else
	return __atomic_exchange_n(&vcpu->pending_ipis, 0, __ATOMIC_ACQUIRE) << HOSTED_IPI_SHIFT;
#endif
}

/* The worker holds the control mutex for publication, never across entry. */
static inline void hosted_vcpu_enter(struct hosted_vcpu *vcpu)
{
	vcpu->runs++;
	vcpu->exit_reason = GUEST_EXIT_NONE;
	vcpu->state = HOSTED_VCPU_RUNNING;
}

static inline void hosted_vcpu_exit(struct hosted_vcpu *vcpu, hosted_u64 flag,
				    hosted_u64 reason)
{
	vcpu->exit_reason = flag == 1 && reason > GUEST_EXIT_NONE &&
			    reason < GUEST_EXIT_INVALID ? reason : GUEST_EXIT_INVALID;
	vcpu->arch.events = (struct hosted_events){};
	vcpu->pending_ipis = 0;
	vcpu->state = HOSTED_VCPU_EXITED;
}

#endif
