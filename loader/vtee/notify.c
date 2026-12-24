// SPDX-License-Identifier: GPL-2.0-only
#include <linux/eventfd.h>
#include <linux/slab.h>
#include <uapi/linux/kvm.h>
#include "notify.h"
#include "ram.h"

struct route {
    struct list_head link;
    struct eventfd_ctx *ctx;
    u64 addr, data;
    u32 len;
    bool match;
};

static void remove_route(struct vt_notifications *bus, struct route *r)
{
    list_del(&r->link);
    bus->count--;
    eventfd_ctx_put(r->ctx);
    kfree(r);
}

void vt_notify_clear(struct vt_notifications *bus)
{
    struct route *r, *next;

    list_for_each_entry_safe(r, next, &bus->routes, link)
        remove_route(bus, r);
}

static bool valid_width(u32 len)
{
    return len == 1 || len == 2 || len == 4 || len == 8;
}

int vt_notify_update(struct vt_notifications *bus, const struct kvm_ioeventfd *req)
{
    struct route *r;
    struct eventfd_ctx *ctx;
    bool match = req->flags & KVM_IOEVENTFD_FLAG_DATAMATCH;
    bool remove = req->flags & KVM_IOEVENTFD_FLAG_DEASSIGN;
    int ret = 0;

    if (req->flags & ~(KVM_IOEVENTFD_FLAG_DATAMATCH | KVM_IOEVENTFD_FLAG_DEASSIGN))
        return -EINVAL;
    if ((req->len ? !valid_width(req->len) : match) ||
        req->addr >= VT_IPA_LIMIT || req->len > VT_IPA_LIMIT - req->addr)
        return -EINVAL;
    ctx = eventfd_ctx_fdget(req->fd);
    if (IS_ERR(ctx))
        return PTR_ERR(ctx);
    list_for_each_entry(r, &bus->routes, link) {
        if (r->addr != req->addr)
            continue;
        if (remove) {
            if (ctx != r->ctx || r->len != req->len || match != r->match ||
                (match && r->data != req->datamatch))
                continue;
            remove_route(bus, r);
            goto put;
        }
        if (r->len && req->len && r->len != req->len)
            continue;
        if (match && r->match && r->data != req->datamatch)
            continue;
        ret = -EEXIST;
        goto put;
    }
    if (remove || bus->count >= 256) {
        ret = remove ? -ENOENT : -ENOSPC;
        goto put;
    }
    r = kzalloc(sizeof(*r), GFP_KERNEL);
    if (!r) {
        ret = -ENOMEM;
        goto put;
    }
    r->ctx = ctx;
    r->addr = req->addr;
    r->len = req->len;
    r->match = match;
    r->data = req->datamatch;
    list_add_tail(&r->link, &bus->routes);
    bus->count++;
    return 0;
put:
    eventfd_ctx_put(ctx);
    return ret;
}

int vt_notify_write(struct vt_notifications *bus, u64 addr, u32 len, u64 data)
{
    struct route *r;

    if (!valid_width(len) || addr >= VT_IPA_LIMIT || len > VT_IPA_LIMIT - addr)
        return -EINVAL;
    if (len < 8 && (data >> (len * 8)))
        return -EINVAL;
    list_for_each_entry(r, &bus->routes, link) {
        if (r->addr == addr && (!r->len || r->len == len) &&
            (!r->match || r->data == data))
            return eventfd_signal(r->ctx, 1) ? 0 : -EAGAIN;
    }
    return -ENOENT;
}
