// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * Keep the most recent hostcalls in loader-owned .bss, accessible even
 * when the guest's memory is no longer mapped. A negative status records
 * a refusal. Serialize concurrent vCPU writers. Diagnostic readers may
 * interrupt it and must never wait for an in-progress update.
 */
#include <linux/compiler.h>
#include <linux/kernel.h>
#include <linux/printk.h>
#include <linux/string.h>
#include <linux/spinlock.h>
#include <asm/barrier.h>

#include "ledger.h"

struct hosted_ledger {
	struct hosted_ledger_hdr hdr;
	struct hosted_ledger_rec rec[HOSTED_LEDGER_MAX];
};

static DEFINE_RAW_SPINLOCK(ledger_lock);
static struct hosted_ledger ledger;
/* The newest started write. hdr.head is the newest completed write. */
static hosted_u64 started;

void hosted_ledger_reset(void)
{
	memset(&ledger, 0, sizeof(ledger));
	started = 0;
	ledger.hdr.magic = HOSTED_LEDGER_MAGIC;
}

static struct hosted_ledger_rec *ledger_slot(hosted_u64 seq)
{
	/* Sequence numbers are one-based, slots are zero-based. */
	return &ledger.rec[(seq - 1) % HOSTED_LEDGER_MAX];
}

void hosted_ledger_record(hosted_u64 call, hosted_u64 a0, hosted_u64 a1,
			  hosted_u64 a2, hosted_s64 status)
{
	struct hosted_ledger_hdr *h = &ledger.hdr;
	hosted_u64 seq;
	unsigned long flags;
	struct hosted_ledger_rec *r;

	raw_spin_lock_irqsave(&ledger_lock, flags);
	seq = started + 1;
	r = ledger_slot(seq);

	/* Invalidate both snapshots before replacing any of their fields. */
	WRITE_ONCE(started, seq);
	WRITE_ONCE(r->seq, 0);
	smp_wmb();
	WRITE_ONCE(r->call, call);
	WRITE_ONCE(r->arg0, a0);
	WRITE_ONCE(r->arg1, a1);
	WRITE_ONCE(r->arg2, a2);
	WRITE_ONCE(r->status, status);
	WRITE_ONCE(r->stamp, seq);
	smp_store_release(&r->seq, seq);

	if (h->count < HOSTED_LEDGER_MAX)
		h->count++;
	else
		WRITE_ONCE(h->lost, h->lost + 1);
	if (status < 0)
		WRITE_ONCE(h->refused, h->refused + 1);
	smp_store_release(&h->head, seq);
	raw_spin_unlock_irqrestore(&ledger_lock, flags);
}

hosted_u64 hosted_ledger_calls(void)
{
	return smp_load_acquire(&ledger.hdr.head);
}

hosted_u64 hosted_ledger_refusals(void)
{
	return READ_ONCE(ledger.hdr.refused);
}

/* Copy only one record to the stack. A writer can lap a slow printk. */
static void ledger_dump_record(hosted_u64 seq)
{
	struct hosted_ledger_rec *r = ledger_slot(seq);
	hosted_u64 call, a0, a1, a2;
	hosted_s64 status;

	if (smp_load_acquire(&r->seq) != seq)
		return;
	call = READ_ONCE(r->call);
	a0 = READ_ONCE(r->arg0);
	a1 = READ_ONCE(r->arg1);
	a2 = READ_ONCE(r->arg2);
	status = READ_ONCE(r->status);
	/* Pair with the writer's invalidation before trusting the copy. */
	smp_rmb();
	if (READ_ONCE(r->seq) != seq)
		return;
	pr_emerg("hosted: [%llu] call=%llu a0=%#llx a1=%#llx a2=%#llx -> %lld\n",
		 seq, call, a0, a1, a2, status);
}

void hosted_ledger_dump(int max_records)
{
	const struct hosted_ledger_hdr *h = &ledger.hdr;
	hosted_u64 head = hosted_ledger_calls();
	hosted_u64 refused = hosted_ledger_refusals();
	__u32 lost = READ_ONCE(h->lost);
	hosted_u64 n = head < HOSTED_LEDGER_MAX ? head : HOSTED_LEDGER_MAX;

	/* An interrupted writer can leave the counters ahead of head. */
	smp_rmb();
	if (READ_ONCE(started) == head)
		pr_emerg("hosted: ledger magic=%#x calls=%llu lost=%u refused=%llu\n",
			 h->magic, head, lost, refused);
	else
		pr_emerg("hosted: ledger magic=%#x calls=%llu counters updating\n",
			 h->magic, head);

	if (max_records > 0 && n > (hosted_u64)max_records)
		n = max_records;
	for (; n; n--)
		ledger_dump_record(head - n + 1);
}
