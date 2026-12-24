// SPDX-License-Identifier: GPL-2.0-only
#include "instances.h"
#ifndef __KERNEL__
#include <stddef.h>
#endif

bool vt_open(struct vt_instances *pool, uint64_t hz, int64_t boot_ns,
             uint32_t devices, struct vt_handle *out)
{
    return vt_open_group(pool, 1, hz, boot_ns, devices, out);
}

bool vt_open_group(struct vt_instances *pool, unsigned count, uint64_t hz,
                   int64_t boot_ns, uint32_t devices, struct vt_handle *out)
{
    for (unsigned i = 0; i < VT_SLOTS; i++) {
        struct vt_slot *slot = &pool->slots[i];
        if (slot->occupied || slot->generation == UINT64_MAX)
            continue;
        if (!vt_group_init_clock(&slot->group, count, devices, hz, boot_ns))
            return false;
        slot->occupied = true;
        *out = (struct vt_handle){i, ++slot->generation};
        return true;
    }
    return false;
}

struct vt_group *vt_resolve_group(struct vt_instances *pool, struct vt_handle h)
{
    if (h.slot >= VT_SLOTS)
        return NULL;
    struct vt_slot *slot = &pool->slots[h.slot];
    if (!slot->occupied || slot->generation != h.generation)
        return NULL;
    return &slot->group;
}

struct vtee *vt_resolve(struct vt_instances *pool, struct vt_handle h)
{
    struct vt_group *g = vt_resolve_group(pool, h);
    return g && g->count == 1 ? &g->cpu[0] : NULL;
}

bool vt_check_group(struct vt_instances *pool, struct vt_handle h, struct vt_health *result)
{
    struct vt_group *g = vt_resolve_group(pool, h);
    if (!g)
        return false;
    *result = vt_group_quarantine(g);
    if (result->faults)
        pool->slots[h.slot].occupied = false;
    return true;
}

bool vt_close(struct vt_instances *pool, struct vt_handle h)
{
    struct vt_group *g = vt_resolve_group(pool, h);
    if (!g)
        return false;
    *g = (struct vt_group){0};
    pool->slots[h.slot].occupied = false;
    return true;
}
