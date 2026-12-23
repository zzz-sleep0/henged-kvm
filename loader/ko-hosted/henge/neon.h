/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef HENGE_NEON_H
#define HENGE_NEON_H
#include <linux/types.h>

struct dbt;
struct dbt_op;

/* The shape is a build-time instruction with all register fields rebound.
 * The module never jumps to this data. */
__u32 hv_translate_neon(__u32 w);
#if defined(__aarch64__) && !defined(HENGE_REFERENCE)
#define HV_NATIVE_NEON 1
unsigned int hv_neon_run(struct dbt *d, const struct dbt_op *op, unsigned int count);
#else
#define HV_NATIVE_NEON 0
#endif
#endif
