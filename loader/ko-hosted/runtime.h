/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef HOSTED_RUNTIME_H
#define HOSTED_RUNTIME_H

#include <linux/types.h>
#include "vm.h"

/* Control publishes run boundaries under the same lock as sysfs status. */
enum hosted_force_reason hosted_pending_request(const struct hosted_vcpu *vcpu);
struct work_struct;
bool hosted_queue_secondary(unsigned int id, struct work_struct *work);
void hosted_abort_group(struct hosted_vcpu *cpu);
void hosted_stop_peers(struct hosted_vm *vm);
long hosted_route_ipi(struct hosted_vm *vm, u64 id, u64 nr);
int hosted_run_begin(struct hosted_vcpu *vcpu);
void hosted_run_end(struct hosted_vcpu *vcpu, u64 flag, u64 reason);

int hosted_probe(struct hosted_vcpu *vcpu, bool dry);
int hosted_irq_probe(struct hosted_vcpu *vcpu);
int hosted_linux_probe(struct hosted_vcpu *vcpu, bool dry, bool boot);

#endif
