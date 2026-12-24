/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef HENGED_VTEE_API_H
#define HENGED_VTEE_API_H
#include <linux/ioctl.h>
#include <linux/types.h>

/* Private diagnostic ABI, one group per open file description. */
enum hvtest_op {
    HV_INFO = 1, HV_START, HV_REQUEST, HV_INPUT, HV_IPI, HV_TICK,
    HV_PAUSE, HV_RESUME, HV_RESET, HV_REVOKE, HV_CLAIM_IPI
};
struct hvtest_msg {
    __u32 op, cpu, event, status;
    __aligned_u64 value, epoch;
};
#define HV_IOCTL _IOWR('V', 0x51, struct hvtest_msg)
/* VM-fd diagnostics. The mailbox address is a guest physical address.
 * These operations never execute guest code and are not KVM extensions. */
#define HV_MAILBOX _IOW('V', 0x52, __u64)
struct hvtest_write {
    __aligned_u64 addr, value;
    __u32 len, reserved;
};
#define HV_MMIO_WRITE _IOW('V', 0x53, struct hvtest_write)
/* Diagnostic-only type outside the assigned ARM device range. */
#define HV_DEV_CLOCK 0x76544545U
enum hv_clock_attr { HV_CLOCK_HZ, HV_CLOCK_TICKS, HV_CLOCK_ADVANCE };
#endif
