/* SPDX-License-Identifier: GPL-2.0-only */
/* Henge EL1 front end. See UPSTREAM and docs/HENGE-EL1.zh-CN.md. */
#ifndef HENGE_TRANSLATE_H
#define HENGE_TRANSLATE_H

#include <linux/types.h>
#ifndef __KERNEL__
#include <stdbool.h>
#endif

struct dbt;
struct dbt_block;
void hv_translate_block(struct dbt *d, struct dbt_block *b, const unsigned char *p,
                        unsigned int avail);

/* Only the translator can choose an offset. The two bases are the current
 * CPU and its architectural result, never a guest register or guest RAM. */
#define HV_RESULT_BASE 0x8000U

enum hv_effect {
	HV_LOCAL_READ, HV_LOCAL_WRITE, HV_LOCAL_CONST,
	HV_LOCAL_DAIF_SET, HV_LOCAL_DAIF_CLEAR, HV_LOCAL_MASK_WRITE,
	HV_LOCAL_VBAR_WRITE, HV_LOCAL_NZCV_READ, HV_LOCAL_NZCV_WRITE,
	HV_LOCAL_SP_IMM, HV_LOCAL_SP_WRITE, HV_LOCAL_EVENT,
};

/* All requirements in a run must hold. FPEN restricts EL1 too. */
enum hv_access {
	HV_EL0_OK = 0, HV_PRIVILEGED = 1, HV_CHECK_UMA = 2, HV_CHECK_FPEN = 4,
	HV_CHECK_SPX = 8, HV_CHECK_VTIMER = 16, HV_CHECK_PTIMER = 32,
};

/* Base A64 FP. No FP16, alternate FP behavior or trapping exceptions. */
#define HV_FPCR_MASK 0x07c00000U /* AHP, DN, FZ, RMode */
#define HV_FPSR_MASK 0x0800009fU /* QC, IDC and IXC..IOC */

/* AdvSIMD structure transfers, resolved before any memory access. */
struct hv_structure {
	__u8 regs, element, bytes, offset;
	__u8 interleaved, lane, replicate, post;
};

bool hv_translate_structure(__u32 word, struct hv_structure *v);

struct hv_patch {
	__u16 offset;
	__u8 effect, access;
	__u32 value;
};

/* A nonzero result replaces this instruction in the block. A possible
 * unmask ends the block, so normal arbitration precedes the next PC. */
enum hv_flow { HV_SLOW, HV_INLINE, HV_RECHECK };
enum hv_flow hv_translate_timer(__u32 w, struct hv_patch *p);
enum hv_flow hv_translate_sysreg(__u32 word, struct hv_patch *p);
#endif
