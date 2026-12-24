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
#endif
