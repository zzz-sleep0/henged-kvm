/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef _HOSTED_LEDGER_H
#define _HOSTED_LEDGER_H

/*
 * No <linux/types.h> here: the KPM build uses KernelPatch's ktypes.h and the
 * two disagree on __be64/__le64, so this header stays on the ABI's own fixed
 * width types.
 */
#include "../../abi/hosted-abi.h"

/* Reset at initialization, before readers or the sole writer start. */
void hosted_ledger_reset(void);
void hosted_ledger_record(hosted_u64 call, hosted_u64 a0, hosted_u64 a1,
			  hosted_u64 a2, hosted_s64 status);
hosted_u64 hosted_ledger_calls(void);
hosted_u64 hosted_ledger_refusals(void);

/*
 * Print the latest records oldest first. A nonpositive limit means all.
 * A concurrent overwrite may cause a record to be skipped.
 */
void hosted_ledger_dump(int max_records);

#endif
