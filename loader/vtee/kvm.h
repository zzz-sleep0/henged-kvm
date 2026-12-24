/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef VTEE_KVM_H
#define VTEE_KVM_H
struct vt_instances;
struct mutex;
int vt_kvm_register(struct vt_instances *pool, struct mutex *lock);
void vt_kvm_unregister(void);
#endif
