// SPDX-License-Identifier: GPL-2.0-only
#ifdef __KERNEL__
#include <linux/errno.h>
#else
#include <errno.h>
#endif
#include "ram.h"

#define SLOT_COUNT 64U

struct region {
    uint64_t guest, bytes, user;
};

struct vt_ram {
    struct region slots[SLOT_COUNT];
};

size_t vt_ram_size(void)
{
    return sizeof(struct vt_ram);
}

unsigned int vt_ram_capacity(void)
{
    return SLOT_COUNT;
}

int vt_ram_set(struct vt_ram *ram, unsigned int id, uint64_t guest,
               uint64_t bytes, uint64_t user, uint64_t page_size)
{
    struct region *old;
    unsigned int i;

    if (id >= SLOT_COUNT || !page_size || (page_size & (page_size - 1)))
        return -EINVAL;
    old = &ram->slots[id];
    if (!bytes) {
        if (!old->bytes)
            return -EINVAL;
        *old = (struct region){0};
        return 0;
    }
    if (((guest | bytes | user) & (page_size - 1)) ||
        guest >= VT_IPA_LIMIT || bytes > VT_IPA_LIMIT - guest || user + bytes < user)
        return -EINVAL;
    if (old->bytes && (bytes != old->bytes || user != old->user))
        return -EINVAL;

    for (i = 0; i < SLOT_COUNT; ++i) {
        const struct region *r = &ram->slots[i];
        if (i != id && r->bytes && guest < r->guest + r->bytes &&
            r->guest < guest + bytes)
            return -EEXIST;
    }
    *old = (struct region){guest, bytes, user};
    return 0;
}

int vt_ram_lookup(const struct vt_ram *ram, uint64_t guest, uint64_t bytes,
                  uint64_t *user)
{
    unsigned int i;

    if (!bytes)
        return -EINVAL;
    for (i = 0; i < SLOT_COUNT; ++i) {
        const struct region *r = &ram->slots[i];
        uint64_t offset;

        if (guest < r->guest)
            continue;
        offset = guest - r->guest;
        if (offset < r->bytes && bytes <= r->bytes - offset) {
            *user = r->user + offset;
            return 0;
        }
    }
    return -ENOENT;
}
