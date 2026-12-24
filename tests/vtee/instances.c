// SPDX-License-Identifier: GPL-2.0-only
#include "instances.h"
#include <stddef.h>

bool vt_open(struct vt_instances *pool, uint64_t hz, int64_t boot_ns,
             uint32_t devices, struct vt_handle *out)
{
    for (unsigned i = 0; i < VT_SLOTS; i++) {
        struct vt_slot *slot = &pool->slots[i];
        if (slot->occupied || slot->generation == UINT64_MAX)
            continue;
        if (!vt_init_profile(&slot->vm, hz, boot_ns, devices))
            return false;
        slot->occupied = true;
        *out = (struct vt_handle){i, ++slot->generation};
        return true;
    }
    return false;
}

struct vtee *vt_resolve(struct vt_instances *pool, struct vt_handle h)
{
    if (h.slot >= VT_SLOTS)
        return NULL;
    struct vt_slot *slot = &pool->slots[h.slot];
    if (!slot->occupied || slot->generation != h.generation)
        return NULL;
    return &slot->vm;
}

bool vt_close(struct vt_instances *pool, struct vt_handle h)
{
    struct vtee *vm = vt_resolve(pool, h);
    if (!vm)
        return false;
    vt_clear(vm);
    pool->slots[h.slot].occupied = false;
    return true;
}
