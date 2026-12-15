/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef HOSTED_RUNTIME_H
#define HOSTED_RUNTIME_H

#include <linux/types.h>

/*
 * Tiny self-contained probe runtime: build a private guest page table for
 * the shared switch page and a one-page HELLO/EXIT program, enter it once
 * and return to the host.  This is the first KO-side vertical slice; it does
 * not consume the Linux image yet.
 */
bool hosted_stopping(void);
unsigned int hosted_force_reason(void);
void hosted_force_clear(void);
#include <linux/firmware.h>
#include "../../abi/hosted-memory.h"

int hosted_probe(bool dry);
int hosted_irq_probe(void);
int hosted_linux_probe(bool dry, bool boot, const struct hosted_map *ram,
		       const struct firmware *image,
		       const struct firmware *symbols,
		       const struct firmware *dtb);
const char *hosted_probe_detail(void);
u64 hosted_guest_progress(void);
u32 hosted_guest_trace1_seen(void);
u64 hosted_host_irq_count(void);
u64 hosted_guest_masked_calls(void);
u64 hosted_last_guest_daif(void);
u64 hosted_guest_fp_saved_calls(void);
u64 hosted_last_guest_cpacr(void);
u32 hosted_last_fpsimd_saved(void);

#endif /* HOSTED_RUNTIME_H */
