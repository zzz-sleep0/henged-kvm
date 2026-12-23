/* SPDX-License-Identifier: GPL-2.0-only */
/* Henge GICv3, single CPU port. See UPSTREAM. */
#ifndef HENGEVM_GICV3_H
#define HENGEVM_GICV3_H
#include <linux/types.h>
#ifndef __KERNEL__
#include <stdbool.h>
#endif

#define HV_GIC_NUM_IRQS 64U /* 16 SGIs, 16 PPIs and 32 SPIs */
#define HV_GIC_MAX_IRQS 288U /* QEMU virt supplies 256 SPIs */
#define HV_GIC_BANKS ((HV_GIC_MAX_IRQS + 63) / 64)
#define HV_GIC_SPURIOUS 1023U
#define HV_LPI_BASE 8192U
#define HV_LPI_COUNT 8192U /* 14-bit INTIDs when a virtual ITS is attached */

typedef struct {
	__u64 group[HV_GIC_BANKS], enabled[HV_GIC_BANKS], latch[HV_GIC_BANKS];
	__u64 level[HV_GIC_BANKS], active[HV_GIC_BANKS], edge[HV_GIC_BANKS];
	__u64 route[HV_GIC_MAX_IRQS - 32];
	__u8 priority[HV_GIC_MAX_IRQS];
	unsigned int num_irqs;
	__u32 ctlr, waker, pmr, bpr[2], icc_ctlr, igrpen[2], apr[2];
	struct {
		__u16 id;
		__u8 prio, group;
	} stack[32];
	unsigned int depth;
	struct {
		bool present, enabled;
		__u64 prop, pend, pending[HV_LPI_COUNT / 64];
		__u8 config[HV_LPI_COUNT];
		unsigned int best;
	} lpi;
} HvGic;

void hv_gicv3_init(HvGic *g);
void hv_gicv3_refresh_lpis(HvGic *g);
void hv_gicv3_lpi(HvGic *g, unsigned int id, __u8 config, int pending);
void hv_gicv3_set_line(HvGic *g, unsigned int id, bool level);
unsigned int hv_gicv3_pending(HvGic *g); /* 0, IRQ (1) or FIQ (2) */
bool hv_gicv3_icc(HvGic *g, __u32 key, bool read, __u64 *v);
bool hv_gicv3_mmio(HvGic *g, bool redist, unsigned int off, unsigned int bytes, bool write,
		   __u64 *v);
#endif
