/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef VTEE_H
#define VTEE_H
#ifdef __KERNEL__
#include <linux/limits.h>
#ifndef UINT64_C
#define UINT64_C(n) n##ULL
#endif
#ifndef UINT64_MAX
#define UINT64_MAX U64_MAX
#endif
#ifndef UINT32_MAX
#define UINT32_MAX U32_MAX
#endif
#ifndef INT64_MAX
#define INT64_MAX S64_MAX
#endif
#else
#include <stdbool.h>
#include <stdint.h>
#endif

/* The trusted caller selects the instance. No guest-supplied target or address. */
/* Caller-owned storage; only the core writes these fields. Zero is inactive. */
#define VT_VERSION 10U
#define VT_RX_SIZE 16U
/* Device numbering matches Hosted 0021. Only modeled devices are selectable. */
enum vt_device {
    VT_MEMORY, VT_TIME, VT_TIMER, VT_CONSOLE, VT_IRQ, VT_BLOCK, VT_NET, VT_DEVICE_COUNT
};
#define VT_BIT(id) (1U << (id))
#define VT_SUPPORTED (VT_BIT(VT_TIME) | VT_BIT(VT_TIMER) | VT_BIT(VT_CONSOLE) | VT_BIT(VT_IRQ))
/* Software capabilities only, not AArch64 ID register fields. */
enum vt_cpu_cap {
    VT_CPU_TLS = 1, VT_CPU_LOCAL_EVENT = 2, VT_CPU_CYCLES = 4,
    VT_CPU_TIMED_WAIT = 8, VT_CPU_IRQ_WAIT = 16
};
struct vtee {
    uint64_t tls, ticks, compare, resets;
    bool enabled, masked, running, device_line, paused, event_latch;
    bool timer_active;
    uint8_t ipis, cpu_lines;
    uint32_t hz;
    uint64_t boot_ns;
    uint8_t rx[VT_RX_SIZE], head, count;
    bool rx_kick;
    uint32_t devices, revoked;
};
enum vtee_event {
    VT_READ_TLS = 1, VT_WRITE_TLS, VT_READ_TIME, VT_SET_COMPARE,
    VT_ENABLE_TIMER, VT_MASK_IRQ, VT_READ_IRQ, VT_RESET, VT_OFF,
    VT_SIGNAL_LOCAL, VT_WAIT_EVENT, VT_WAIT_EVENT_UNTIL, VT_WAIT_IRQ, VT_WAIT_IRQ_UNTIL,
    VT_CLAIM_TIMER, VT_COMPLETE_TIMER,
    VT_ARM_NS, VT_READ_HZ, VT_READ_CYCLES, VT_READ_BOOT_NS,
    VT_CONSOLE_RX, VT_CLAIM_CONSOLE, VT_QUERY_DEVICE, VT_CPU_CAPS,
};
enum vtee_status { VT_OK, VT_BAD_EVENT, VT_BAD_VALUE, VT_STOPPED, VT_PAUSED, VT_WOULD_WAIT, VT_DENIED };
/* Successful wait replies carry one or more readiness reasons.
 * VT_WOULD_WAIT is nonblocking. The caller owns scheduling and retries. */
enum vt_ready { VT_READY_LOCAL = 1, VT_READY_IRQ = 2, VT_READY_TIMEOUT = 4 };
struct vtee_reply {
    enum vtee_status status;
    uint64_t value;
};
struct vtee_report {
    unsigned int version;
    bool running, timer_pending, irq_asserted;
    uint64_t ticks, resets;
    /* A future comparator transition, even if IRQ delivery is masked. */
    bool deadline_valid;
    uint64_t deadline;
    bool device_pending, paused, event_latched, timer_active;
    bool console_pending;
    uint8_t console_bytes, pending_ipis;
    uint32_t devices, revoked, cpu_caps;
};
/* Serialized host input. The device owner deasserts after draining. */
bool vt_console_push(struct vtee *vm, uint8_t byte);
bool vt_device_line(struct vtee *vm, bool high);
enum vt_lifecycle { VT_HOST_STOP, VT_HOST_RESUME, VT_HOST_RESET, VT_HOST_SHUTDOWN };
bool vt_lifecycle(struct vtee *vm, enum vt_lifecycle event);
/* Immutable clock configuration. Nonpositive boot samples represent absence. */
bool vt_init_profile(struct vtee *vm, uint64_t hz, int64_t boot_ns, uint32_t devices);
bool vt_revoke(struct vtee *vm, uint32_t device);
bool vt_init_clock(struct vtee *vm, uint64_t hz, int64_t boot_ns);
void vt_init(struct vtee *vm);
/* Pure wait budget calculation. No sleep, clock advancement or event consumption. */
uint64_t vt_wait_ns(const struct vtee *vm, uint64_t limit, bool timed, uint64_t deadline);
void vt_clear(struct vtee *vm);
struct vtee_reply vt_submit(struct vtee *vm, uint32_t event, uint64_t value);
/* Host-only test clock. Guest events cannot advance this clock. */
bool vt_tick(struct vtee *vm, uint64_t delta);
struct vtee_report vt_report(const struct vtee *vm);
#endif
