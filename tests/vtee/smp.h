/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef VT_SMP_H
#define VT_SMP_H
#include "vtee.h"
#define VT_MAX_CPUS 8U
#define VT_IPI_COUNT 8U
#define VT_IPI_SHIFT 8U

/* Single owner or external group lock. Each member is a logical endpoint.
 * No guest entry addresses, physical cores or native CPU execution. */
struct vt_group {
    struct vtee cpu[VT_MAX_CPUS];
    unsigned count;
};
enum vt_fault {
    VT_BAD_COUNT = 1, VT_BAD_LIFECYCLE = 2, VT_BAD_PROFILE = 4,
    VT_BAD_QUEUE = 8, VT_BAD_TIMER = 16, VT_BAD_IRQ = 32
};
struct vt_health {
    unsigned faults, affected, online;
};
struct vt_health vt_group_audit(const struct vt_group *g);
/* Explicit owner operation. Invalid groups are retired, never resumed. */
struct vt_health vt_group_quarantine(struct vt_group *g);
bool vt_group_init_clock(struct vt_group *g, unsigned count, uint32_t profile,
                         uint64_t hz, int64_t boot_ns);
bool vt_group_init(struct vt_group *g, unsigned count, uint32_t profile, uint64_t hz);
enum vtee_status vt_secondary(struct vt_group *g, unsigned caller, unsigned target);
enum vtee_status vt_ipi_send(struct vt_group *g, unsigned target, unsigned number);
uint32_t vt_ipi_claim(struct vtee *cpu);
struct vtee_reply vt_wait_local(struct vtee *cpu, bool accept_ipi, bool timed, uint64_t deadline);
struct vtee_reply vt_group_submit(struct vt_group *g, unsigned id, uint32_t event, uint64_t value);
bool vt_group_lifecycle(struct vt_group *g, enum vt_lifecycle event);
bool vt_group_revoke(struct vt_group *g, unsigned device);
#endif
