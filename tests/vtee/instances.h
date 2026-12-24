/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef VTEE_INSTANCES_H
#define VTEE_INSTANCES_H
#include "smp.h"

/* Serialized test harness. A handle identifies an incarnation, not authority.
 * The owner chooses the handle, never a guest request. Initialize to zero. */
#define VT_SLOTS 4U
struct vt_handle { unsigned slot; uint64_t generation; };
struct vt_slot { struct vt_group group; uint64_t generation; bool occupied; };
struct vt_instances { struct vt_slot slots[VT_SLOTS]; };

bool vt_open_group(struct vt_instances *pool, unsigned count, uint64_t hz,
                   int64_t boot_ns, uint32_t devices, struct vt_handle *out);
struct vt_group *vt_resolve_group(struct vt_instances *pool, struct vt_handle h);
/* Audit under the pool lock. Faults retire the entire binding. */
bool vt_check_group(struct vt_instances *pool, struct vt_handle h, struct vt_health *result);
/* Single-endpoint compatibility API. */
bool vt_open(struct vt_instances *pool, uint64_t hz, int64_t boot_ns,
             uint32_t devices, struct vt_handle *out);
bool vt_close(struct vt_instances *pool, struct vt_handle h);
/* Resolve immediately before each delivery. Never retain across close. */
struct vtee *vt_resolve(struct vt_instances *pool, struct vt_handle h);
#endif
