/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * hosted ABI: the single contract between the hosted guest kernel (patched
 * mainline) and the KPM that hosts it.
 *
 * Model
 * -----
 * The guest may only ever touch state it owns privately.  Every operation that
 * would otherwise have a *global* effect on the host kernel becomes one `blr`
 * into the loader's hostcall entry.  The loader appends a ledger record and
 * then either applies the request privately to the guest's own block or
 * refuses it.  It never performs the global action.
 *
 * "Global" means: install page tables (TTBR1), install an exception vector
 * base (VBAR_EL1), enable or acknowledge interrupts, allocate host memory,
 * programme host timers, start host CPUs, or emit to the host console.  The
 * guest still does everything it can inside its own private memory: building
 * page tables, mapping its image, probing the FDT, running its scheduler,
 * taking its own locks.
 *
 * Terminal calls never resume this guest image:
 *   HOSTED_CALL_EXIT   normal completion
 *   HOSTED_CALL_RESET  an orderly guest reboot or poweroff request
 *   HOSTED_CALL_FAIL   unwinding a fatal fault; the loader must reap this
 *                      thread instead of letting the host die with it
 * A guest that panics before console_init() has no way to say so otherwise,
 * and the host watchdog then reports a hang that belongs to the guest.
 *
 * Call encoding
 * -------------
 *   x0 = call id (allow-listed)
 *   x1 = argument 0, x2 = argument 1, x3 = argument 2
 *   return in x0
 *
 * The entry is page aligned, sits at offset 0 of the loader's 4-page shared
 * blob (mapped at the same VA->PA in both page tables), and is passed to the
 * guest in x2 at __hosted_entry.  Calls are synchronous, never nested, and
 * waits and yields run on the pinned host worker stack.
 *
 * Ledger
 * ------
 * Each call appends one record, monotonic and never silently overwritten:
 * when the ring is full the oldest is dropped and a lost counter is bumped.
 * A refusal (negative status) is recorded exactly like a success, so the
 * ledger is the proof of what the host did *not* do.
 *
 * ID STABILITY
 * ------------
 * Ids 0-6 and 0xffff predate this header and are compiled into already-built
 * guest images; they must never be renumbered or reused.  New facilities are
 * appended.  A loader that sees an unknown id records it and returns ENOSYS.
 */
#ifndef _HOSTED_ABI_H
#define _HOSTED_ABI_H

/* ---- ids already baked into existing guests: never renumber ---------- */
#define HOSTED_CALL_STAGE_OLD		0	/* arg0 = stage id, arg1 = 1/2  */
#define HOSTED_CALL_HELLO		1	/* boot probe, arg0 = 0x4243/0x45 */
#define HOSTED_CALL_FAULT		2	/* legacy vector uses x2/x3/x4  */
#define HOSTED_CALL_SET_TTBR		3	/* arg0 = root PA, ack required */
#define HOSTED_CALL_IDLE		4	/* arg0 = max ns                */
#define HOSTED_CALL_YIELD		5	/* give the CPU back            */
#define HOSTED_CALL_TRACE		6	/* arg0 = guest trace id        */
#define HOSTED_CALL_EXIT_OLD		0xffff	/* legacy exit request          */

/* ---- appended after the ABI was formalised -------------------------- */
#define HOSTED_CALL_STAGE		16	/* arg0 = stage id             */
#define HOSTED_CALL_EXIT		17	/* arg0 = reason               */
#define HOSTED_CALL_TIME		18	/* arg0 = HOSTED_TIME_*        */
#define HOSTED_CALL_IRQ_SET		19	/* arg0 = 1 enable, 0 disable  */
#define HOSTED_CALL_CONSOLE		20	/* arg0 = va, arg1 = len       */
#define HOSTED_CALL_SMP_CPU		21	/* arg0 = cpu, arg1 = entry    */
#define HOSTED_CALL_TIMER		22	/* arg0 = delta ns, 0 cancels  */
#define HOSTED_CALL_MEMORY		23	/* arg0 = bytes, arg1 = flags  */
#define HOSTED_CALL_RESET		24	/* arg0 = reason               */
#define HOSTED_CALL_FAIL		25	/* arg0 = reason, never returns */
#define HOSTED_CALL_HOST_IRQ		27	/* physical IRQ service trap    */
#define HOSTED_CALL_VHW			28	/* arg0 = virtual device id     */
#define HOSTED_CALL_BLOCK		29	/* arg0 = op, arg1 = block, arg2 = gpa */
#define HOSTED_CALL_EMUEL2_WFE		30	/* guest executed WFE           */
#define HOSTED_CALL_EMUEL2_WFI		31	/* guest executed WFI           */
#define HOSTED_CALL_EMUEL2_SMCCC	32	/* arg0 = guest VA of smccc frame */
/* WFE/WFI take an absolute counter deadline in arg0 if arg1 == 1. */
#define HOSTED_CALL_EVENT_POLL		33	/* arg0 = logical IRQ enabled */
#define HOSTED_CALL_EVENT_EOI		34	/* arg0 = completed event bit */
#define HOSTED_CALL_TLBI		35	/* one vCPU, full local invalidation */
#define HOSTED_CALL_ICACHE		36	/* local instruction cache */
#define HOSTED_CALL_SEV			37	/* set virtual event latch */
#define HOSTED_CALL_CONSOLE_RX		38	/* no args, 0 empty or byte + 1 */
#define HOSTED_CALL_NET			39	/* op, length, page-aligned GPA */
#define HOSTED_CALL_VIRTIO		40	/* op, slot, argument */
#define HOSTED_CALL_LAST		41

/* Fixed split queues, 16-byte alignment, one 4 KiB page per queue. */
#define HOSTED_VIO_SLOTS		2
#define HOSTED_VIO_QUEUES		2
#define HOSTED_VIO_SIZE			128
#define HOSTED_VIO_ID			0
#define HOSTED_VIO_CONFIG		1	/* byte offset */
#define HOSTED_VIO_FEATURES		2
#define HOSTED_VIO_ACCEPT		3
#define HOSTED_VIO_STATUS		4
#define HOSTED_VIO_SET_STATUS		5
#define HOSTED_VIO_BIND			6	/* page GPA | index */
#define HOSTED_VIO_KICK			7
#define HOSTED_NET_QUERY		0	/* 1 when connected */
#define HOSTED_NET_TX			1	/* one Ethernet frame, no FCS */
#define HOSTED_NET_RX			2	/* byte count or zero if empty */
#define HOSTED_NET_MAX			1514

/* HOSTED_CALL_EMUEL2_SMCCC frame kind and version values. */
#define HOSTED_EMUEL2_SMCCC_HVC		0
#define HOSTED_EMUEL2_SMCCC_SMC		1
#define HOSTED_EMUEL2_SMCCC_1_1		1
#define HOSTED_EMUEL2_SMCCC_1_2		2

/* Device ids for HOSTED_CALL_VHW.  The same numbering is the vhw status bit. */
#define HOSTED_VHW_MEMORY		0
#define HOSTED_VHW_TIME			1
#define HOSTED_VHW_TIMER		2
#define HOSTED_VHW_CONSOLE		3
#define HOSTED_VHW_IRQ			4
#define HOSTED_VHW_BLOCK		5
#define HOSTED_VHW_NET			6
#define HOSTED_VHW_COUNT		7

/*
 * Hosted block device operations.  The device is a read-only view of a
 * host-supplied image; WRITE is reserved for a future read-write transport
 * and must be refused for now.  A block is exactly HOSTED_BLOCK_SIZE bytes
 * and arg2 is a guest physical address for a 4 KiB bounce buffer.
 */
#define HOSTED_BLOCK_QUERY		0
#define HOSTED_BLOCK_READ		1
#define HOSTED_BLOCK_WRITE		2
#define HOSTED_BLOCK_SIZE		4096

/* Status codes returned in x0.  Negative values mean the loader recorded the
 * request and refused it; the guest must treat the facility as unavailable
 * rather than retry. */
#define HOSTED_OK			0
#define HOSTED_EPERM			(-1)	/* global action refused       */
#define HOSTED_ENOSYS			(-2)	/* unknown id / unimplemented  */
#define HOSTED_EINVAL			(-3)	/* malformed argument          */
#define HOSTED_EBUSY			(-4)	/* re-entered or not ready     */
#define HOSTED_ERANGE			(-5)	/* outside the guest block     */

/* TIME returns ticks, Unix time in ns (optional), or ticks per second. */
#define HOSTED_TIME_COUNTER	0
#define HOSTED_TIME_REALTIME	1
#define HOSTED_TIME_FREQ	2

/* Read-only hint relative to hosted_hc_va. Only IDLE/POLL can claim it. */
#define HOSTED_EVENT_HINT_OFF	0x1ea0
/* Loader return gate at hc_va + 2 pages + 0x100. x21=PC, x22=PSTATE. */
#define HOSTED_RETURN_PAGE	0x2000
#define HOSTED_RETURN_OFFSET	0x100
/* TIMER replaces the deadline and unclaimed event. EOI retires a claim. */
#define HOSTED_TIMER_MAX_NS	0x7fffffffUL
#define HOSTED_EVENT_TIMER	1
#define HOSTED_EVENT_VIRTIO	32
#define HOSTED_EVENT_NET_RX	16
#define HOSTED_EVENT_CONSOLE_RX	8	/* wake hvc, no timer EOI */
/* TRACE may return this event bit for a loader-requested no-hostcall spin. */
#define HOSTED_EVENT_SPIN	2
/* TRACE may return this event bit for the guest-visible vhw query test. */
#define HOSTED_EVENT_VHW	4

/* Reasons reported with HOSTED_CALL_RESET / HOSTED_CALL_FAIL.  They are
 * distinct from errno on purpose: the loader's ledger is the only record a
 * pre-console failure leaves behind, so the number has to say what happened. */
#define HOSTED_STOP_REBOOT	1	/* orderly reboot()                 */
#define HOSTED_STOP_POWEROFF	2	/* orderly poweroff                 */
#define HOSTED_STOP_PANIC	3	/* panic() with console up          */
#define HOSTED_STOP_FAULT	4	/* BUG/Oops unwinding               */
#define HOSTED_STOP_HANG	5	/* panic() with console unavailable */

#ifndef __ASSEMBLY__

/*
 * Self-contained types on purpose: this header is included both by the guest
 * kernel (which has <linux/types.h>) and by the KPM (which has the
 * KernelPatch ktypes.h).  Pulling either one in here makes the two define
 * __be64/__u64 with conflicting underlying types and the KPM build fails.
 * Both targets are LP64 aarch64, so the plain C types below are exact.
 */
typedef unsigned long long	hosted_u64;
typedef long long		hosted_s64;

/*
 * HOSTED_CALL_EMUEL2_SMCCC passes a guest VA to this frame.  The loader
 * validates the VA, fills res[] and quirk_state, and returns a negative
 * status if it cannot complete the call.  The guest keeps the frame on its
 * stack; args/res are x0..x17 for SMCCC v1.1/v1.2.
 */
struct hosted_emuel2_smccc_frame {
	hosted_u64 kind;
	hosted_u64 version;
	hosted_u64 args[18];
	hosted_u64 res[18];
	hosted_u64 quirk_id;
	hosted_u64 quirk_state;
};

/* Acknowledgement of a page-table install: exactly this value means the
 * loader switched TTBR1 to the requested root.  Anything else means the
 * guest must stop instead of running on the wrong tables. */
#define HOSTED_TTBR_ACK			0x47545442UL

/* Ledger record.  Fixed size, naturally aligned, dumpable from a panic
 * notifier without allocating. */
struct hosted_ledger_rec {
	hosted_u64 seq;		/* stable record number, starts at 1      */
	hosted_u64 call;		/* HOSTED_CALL_*                          */
	hosted_u64 arg0;
	hosted_u64 arg1;
	hosted_u64 arg2;
	hosted_s64 status;		/* signed x0 result, including payloads   */
	hosted_u64 stamp;		/* loader stamp at the time of the call   */
};

struct hosted_ledger_hdr {
	__u32 magic;		/* HOSTED_LEDGER_MAGIC                    */
	__u32 lost;		/* records dropped before seq resumed     */
	hosted_u64 head;		/* total calls seen                       */
	hosted_u64 count;		/* valid records currently held           */
	hosted_u64 refused;		/* records with a negative return value   */
};

#define HOSTED_LEDGER_MAGIC		0x48444c47U	/* "HDLG" */
#define HOSTED_LEDGER_MAX		128

#endif /* __ASSEMBLY__ */

#endif /* _HOSTED_ABI_H */
