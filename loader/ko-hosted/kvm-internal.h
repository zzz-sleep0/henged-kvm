/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef HOSTED_KVM_INTERNAL_H
#define HOSTED_KVM_INTERNAL_H

#include <linux/capability.h>
#include <linux/slab.h>
#include <linux/sizes.h>
#include <linux/eventfd.h>
#include <linux/fs.h>
#include <linux/kref.h>
#include <linux/mm.h>
#include <linux/mutex.h>
#include <linux/poll.h>
#include <linux/uaccess.h>
#include <uapi/linux/kvm.h>
#include "dbt-internal.h"

#define HENGE_SLOTS 64U
#define HENGE_RETIRED 16U
#define HENGE_EVENTS 256U
#define HENGE_GSIS 512U
#define HENGE_IPA_BITS 48U

struct henge_ioevent {
	struct list_head node;
	struct eventfd_ctx *ctx;
	struct kvm_ioeventfd config;
};

struct henge_irqfd {
	struct list_head node;
	struct henge_vm *vm;
	struct eventfd_ctx *ctx;
	wait_queue_entry_t wait;
	poll_table poll;
	u32 gsi;
};

struct henge_vm {
	struct kref refs;
	struct mm_struct *mm;
	/* Serialize one vCPU, release lock between bounded execution slices
	 * so the QEMU I/O thread can change slots and inject interrupts. */
	struct mutex vcpu, lock;
	wait_queue_head_t wait;
	atomic_t wake, slot_writers, timer_changed;
	unsigned long pulses[BITS_TO_LONGS(HENGE_GSIS)];
	struct kvm_irq_routing_entry *routes;
	struct list_head ioevents, irqfds;
	unsigned int nr_ioevents, nr_irqfds;
	struct kvm_userspace_memory_region slots[HENGE_SLOTS];
	u64 ipa_limit;
	unsigned int nr_slots, last_slot;
	struct dbt_pin pins[DBT_PINS], retired[HENGE_RETIRED];
	unsigned int next;
	int memory_error;
	bool has_vcpu, initialized, has_gic, gic_init, has_its, its_init;
	unsigned int num_irqs;
	struct kvm_vcpu_init init;
	u64 spsr32[KVM_NR_SPSR - 1];
	struct kvm_run *run;
	struct dbt_bus bus;
	struct hkvm_dbt_result result;
	__u64 fallback_counts[OP_EXIT + 1];
	struct dbt cpu;
};

static inline bool henge_owner(const struct henge_vm *vm)
{
	return current->mm == vm->mm && capable(CAP_SYS_ADMIN);
}

static inline void henge_wake(struct henge_vm *vm)
{
	atomic_set(&vm->wake, 1);
	wake_up_interruptible(&vm->wait);
}

int henge_set_slot(struct henge_vm *vm, void __user *arg);
bool henge_overlaps_devices(struct henge_vm *vm, u64 start, u64 size);
bool henge_overlaps_ram(struct henge_vm *vm, u64 addr, u64 size, int skip);
unsigned char *henge_map(struct dbt_bus *bus, u64 pa, bool write, bool *mmio);
void henge_unpin(struct henge_vm *vm);
int henge_reg_ioctl(struct henge_vm *vm, unsigned int cmd, void __user *arg, bool timer_only);
int henge_irq_line(struct henge_vm *vm, void __user *arg);
int henge_routes(struct henge_vm *vm, void __user *arg);
int henge_msi(struct henge_vm *vm, void __user *arg);
int henge_irqfd(struct henge_vm *vm, void __user *arg);
int henge_ioeventfd(struct henge_vm *vm, void __user *arg);
void henge_free_events(struct henge_vm *vm);
bool henge_notify(struct henge_vm *vm);
void henge_pulses(struct henge_vm *vm);
extern const struct file_operations henge_kvm_fops;
#endif
