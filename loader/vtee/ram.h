/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef VTEE_RAM_H
#define VTEE_RAM_H
#ifdef __KERNEL__
#include <linux/types.h>
#else
#include <stddef.h>
#include <stdint.h>
#endif

/* One zeroed table per VM. The owner serializes updates and lookups. */
#define VT_IPA_LIMIT (1ULL << 40)
struct vt_ram;
size_t vt_ram_size(void);
unsigned int vt_ram_capacity(void);
int vt_ram_set(struct vt_ram *ram, unsigned int id, uint64_t guest,
               uint64_t bytes, uint64_t user, uint64_t page_size);
/* Return a userspace address only for a span wholly within one live slot.
 * The caller must not retain the result across a table update. No page pin. */
int vt_ram_lookup(const struct vt_ram *ram, uint64_t guest, uint64_t bytes,
                  uint64_t *user);
#endif
