// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * hosted ledger: the record of every host-wide request the guest made.
 *
 * The guest never performs a global action; it calls the loader, and the
 * loader appends exactly one record here before answering.  The ledger is a
 * complete account of every point where the guest would have touched
 * host-global state, and of what the loader did about it:
 *
 *   status >= 0   the loader applied a private effect inside the guest block;
 *   status <  0   the loader recorded the request and refused it, so the host
 *                 is provably unmodified by that call.
 *
 * That second line is the design's purpose: refusal is not an error path, it
 * is the mechanism that keeps the guest from having global reach.
 *
 * Storage is in the loader's own .bss, never in the guest block: the ledger
 * must survive a guest crash and be readable from the panic notifier, which
 * runs in host context where the guest block may not even be mapped.
 */
#include <compiler.h>
#include <linux/printk.h>
#include <linux/string.h>

#include "ledger.h"

struct hosted_ledger {
	struct hosted_ledger_hdr hdr;
	struct hosted_ledger_rec rec[HOSTED_LEDGER_MAX];
};

static struct hosted_ledger ledger;
static hosted_u64 ledger_seq;
static hosted_u64 ledger_refused;

void hosted_ledger_reset(void)
{
	memset(&ledger, 0, sizeof(ledger));
	ledger_seq = 0;
	ledger_refused = 0;
	ledger.hdr.magic = HOSTED_LEDGER_MAGIC;
}

/*
 * Append one record.  The ring never drops silently: while there is room
 * records append in order, and once full the oldest slot is reused with
 * hdr.lost incremented, so a reader always knows history is missing and how
 * much of it.
 */
void hosted_ledger_record(hosted_u64 call, hosted_u64 a0, hosted_u64 a1,
			  hosted_u64 a2, hosted_s64 status)
{
	struct hosted_ledger_rec *r;
	hosted_u64 slot;

	ledger_seq++;
	ledger.hdr.head = ledger_seq;

	if (ledger.hdr.count < HOSTED_LEDGER_MAX) {
		slot = ledger.hdr.count;
		ledger.hdr.count++;
	} else {
		slot = ledger_seq % HOSTED_LEDGER_MAX;
		ledger.hdr.lost++;
	}

	r = &ledger.rec[slot];
	r->seq = ledger_seq;
	r->call = call;
	r->arg0 = a0;
	r->arg1 = a1;
	r->arg2 = a2;
	r->status = status;
	r->stamp = ledger_seq;

	if (status < 0)
		ledger_refused++;
	ledger.hdr.refused = ledger_refused;
}

hosted_u64 hosted_ledger_calls(void) { return ledger_seq; }
hosted_u64 hosted_ledger_refusals(void) { return ledger_refused; }

/*
 * Dump the tail into the panic trace.  Only the last records matter after a
 * crash - earlier ones were boot noise - and printing the tail keeps the dump
 * inside the panic buffer, which is the only log that survives a watchdog.
 */
void hosted_ledger_dump(int max_records)
{
	const struct hosted_ledger_hdr *h = &ledger.hdr;
	int i, n;

	pr_emerg("hosted: ledger magic=%#x calls=%llu lost=%u refused=%llu\n",
		 h->magic, h->head, h->lost, ledger_refused);

	n = (int)h->count;
	if (max_records > 0 && n > max_records)
		n = max_records;

	for (i = 0; i < n; i++) {
		const struct hosted_ledger_rec *r = &ledger.rec[i];

		if (!r->seq)
			continue;
		pr_emerg("hosted: [%llu] call=%llu a0=%#llx a1=%#llx a2=%#llx -> %lld\n",
			 r->seq, r->call, r->arg0, r->arg1, r->arg2,
			 (long long)r->status);
	}
}
