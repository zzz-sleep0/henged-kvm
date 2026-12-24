/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef VT_NOTIFY_H
#define VT_NOTIFY_H
#include <linux/list.h>
#include <linux/types.h>

struct kvm_ioeventfd;
/* Embedded in the owning VM. Caller serializes registration and delivery. */
struct vt_notifications {
    struct list_head routes;
    unsigned int count;
};
int vt_notify_update(struct vt_notifications *bus, const struct kvm_ioeventfd *req);
int vt_notify_write(struct vt_notifications *bus, u64 addr, u32 len, u64 data);
void vt_notify_clear(struct vt_notifications *bus);
#endif
