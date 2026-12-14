// SPDX-License-Identifier: GPL-2.0-only
/*
 * KO-side EL1 probe runtime.
 *
 * This is deliberately the smallest switch: four private shared pages, one
 * private empty TTBR0 root and a hand-built TTBR1 tree for the shared stub.
 * The guest program only performs HELLO and EXIT calls.  No Linux image is
 * mapped yet, so this can validate state save/restore, hostcall delivery and
 * the __nocfi/KallRecon path without touching the guest kernel.
 */
#include <linux/compiler_types.h>
#include <linux/delay.h>
#include <linux/errno.h>
#include <linux/kernel.h>
#include <linux/mm.h>
#include <linux/firmware.h>
#include <linux/printk.h>
#include <linux/string.h>
#include <linux/types.h>
#include <linux/vmalloc.h>
#include <asm/page.h>
#include <asm/pgtable-hwdef.h>
#include <asm/pgtable-types.h>
#include <asm/sysreg.h>

#include "hosted-abi.h"
#include "ledger.h"
#include "runtime.h"
#include "symbols.h"
#include "../../abi/hosted-memory.h"

#define PROBE_GUEST_DTB_OFF (1ULL << 20)
#define PROBE_GUEST_IMAGE_OFF (2ULL << 20)

#define PROBE_PAGE_SIZE 4096UL
#define PROBE_SHARED_PAGES 4U
#define PROBE_MAX_TABLES 8U
#define PROBE_PA_MASK 0x0000fffffffff000ULL
#define PROBE_PTE_TABLE 0x3ULL
#define PROBE_PTE_TYPE_PAGE 0x3ULL
#define PROBE_PTE_ATTR (PROBE_PTE_TYPE_PAGE | PTE_SHARED | PTE_AF | PTE_DBM | PTE_UXN)

/* Keep in lockstep with switch.S. */
struct sdata {
	u64 host_ttbr;
	u64 host_vbar;
	u64 host_sp;
	u64 host_daif;
	u64 guest_ttbr;
	u64 guest_sp;
	u64 guest_entry;
	u64 guest_lr;
	u64 call_id;
	u64 arg0;
	u64 retval;
	u64 handler;
	u64 exit_flag;
	u64 guest_arg0;
	u64 guest_arg1;
	u64 guest_arg2;
	u64 guest_arg3;
	u64 guest_arg4;
	u64 guest_arg5;
	u64 guest_vbar;
	u64 guest_esr;
	u64 guest_far;
	u64 host_x18;
	u64 guest_x18;
	u64 host_tls0;
	u64 guest_tls0;
	u64 host_tlsr0;
	u64 guest_tlsr0;
	u64 host_tpidr1;
	u64 guest_tpidr1;
	u64 guest_elr;
	u64 exit_reason;
	u64 host_sp_el0;
	u64 guest_sp_el0;
	u64 guest_vbar_save;
	u64 arg1;
	u64 arg2;
	u64 guest_ttbr0;
	u64 in_probe;
	u64 host_ttbr0;
	u64 host_cpacr_el1;
	u64 guest_cpacr_el1;
	u64 host_elr_el1;
	u64 guest_elr_el1;
	u64 host_spsr_el1;
	u64 guest_spsr_el1;
	u64 host_esr_el1;
	u64 guest_esr_el1;
	u64 host_far_el1;
	u64 guest_far_el1;
	u64 host_mdscr_el1;
	u64 guest_mdscr_el1;
	u64 host_tcr_el1;
	u64 guest_tcr_el1;
	u64 host_sctlr_el1;
	u64 guest_sctlr_el1;
	u64 host_mair_el1;
	u64 guest_mair_el1;
};

enum {
	GUEST_EXIT_NONE,
	GUEST_EXIT_REQUESTED,
	GUEST_EXIT_FAULT,
	GUEST_EXIT_REJECTED,
	GUEST_EXIT_FAILED,
	GUEST_EXIT_RESET,
	GUEST_EXIT_STOPPED,
};

static_assert(__builtin_offsetof(struct sdata, handler) == 88, "sdata handler");
static_assert(__builtin_offsetof(struct sdata, guest_arg5) == 144, "sdata arg5");
static_assert(__builtin_offsetof(struct sdata, host_x18) == 176, "sdata x18");
static_assert(__builtin_offsetof(struct sdata, guest_tpidr1) == 232, "sdata tpidr1");
static_assert(__builtin_offsetof(struct sdata, arg1) == 280, "sdata arg1");
static_assert(__builtin_offsetof(struct sdata, arg2) == 288, "sdata arg2");
static_assert(__builtin_offsetof(struct sdata, guest_ttbr0) == 296, "sdata guest ttbr0");
static_assert(__builtin_offsetof(struct sdata, in_probe) == 304, "sdata in_probe");
static_assert(sizeof(struct sdata) == 464, "sdata size");

extern char switch_blob_start[], switch_blob_end[];
extern char switch_sdata[], switch_host_enter[], switch_guest_call[];
extern char vec_blob_start[], vec_blob_end[];

struct probe_alloc {
	struct page *shared[PROBE_SHARED_PAGES];
	struct page *tables[PROBE_MAX_TABLES];
	unsigned int nr_tables;
	void *map;
	struct sdata *sd;
};

static char probe_detail[32] = "unknown";
static bool probe_ping_seen;
static u64 probe_progress;
static u64 counter_hz, timer_deadline;
static bool timer_armed;

static void set_probe_detail(const char *detail)
{
	strscpy(probe_detail, detail, sizeof(probe_detail));
}

const char *hosted_probe_detail(void)
{
	return probe_detail;
}

static u64 hosted_counter(void)
{
	u64 ticks;

	asm volatile("isb\n\tmrs %0, cntvct_el0" : "=r"(ticks));
	return ticks;
}

static u64 hosted_clock_read(u64 which)
{
	switch (which) {
	case HOSTED_TIME_COUNTER:
		return hosted_counter();
	case HOSTED_TIME_FREQ:
		return counter_hz;
	case HOSTED_TIME_REALTIME:
		return HOSTED_ENOSYS;
	default:
		return HOSTED_EINVAL;
	}
}

static long hosted_arm_timer(u64 ns)
{
	if (!counter_hz || counter_hz > 0xffffffffULL || ns > HOSTED_TIMER_MAX_NS)
		return HOSTED_ERANGE;
	timer_armed = ns != 0;
	if (timer_armed)
		timer_deadline = hosted_counter() +
			(ns * counter_hz + 999999999ULL) / 1000000000ULL;
	return HOSTED_OK;
}

static long hosted_idle_host(struct sdata *sd, u64 max_ns, bool poll_timer)
{
	u64 ms;

	if (!counter_hz || (sd->host_daif & (1UL << 7)))
		return HOSTED_EBUSY;
	if (!max_ns || max_ns > 20000000ULL)
		max_ns = 20000000ULL;
	if (poll_timer && timer_armed) {
		s64 ticks = (s64)(timer_deadline - hosted_counter());
		u64 ns;

		if (ticks <= 0)
			goto deliver;
		ns = ((u64)ticks * 1000000000ULL + counter_hz - 1) / counter_hz;
		if (ns < max_ns)
			max_ns = ns;
	}
	ms = (max_ns + 999999ULL) / 1000000ULL;
	if (!ms)
		ms = 1;
	asm volatile("msr daif, %0\n\tisb" :: "r"(sd->host_daif) : "memory");
	msleep(ms);
	asm volatile("msr daifset, #0xf\n\tisb" ::: "memory");
	if (!poll_timer || !timer_armed ||
	    (s64)(timer_deadline - hosted_counter()) > 0)
		return HOSTED_OK;
deliver:
	timer_armed = false;
	return HOSTED_EVENT_TIMER;
}

static int probe_guest_read(struct sdata *sd, u64 va, void *buf, size_t len)
{
	u64 root = sd->guest_ttbr;

	if (!root || (root & (PROBE_PAGE_SIZE - 1)))
		return -EINVAL;
	while (len) {
		u64 table = root;
		u64 page_off = va & (PROBE_PAGE_SIZE - 1);
		size_t n = min_t(size_t, len, PROBE_PAGE_SIZE - page_off);
		u64 leaf = 0;
		int level;

		for (level = 1; level <= 3; level++) {
			struct page *tp;
			u64 *p;
			u64 e;
			unsigned int shift = 12 + (3 - level) * 9;

			if (!table || (table & (PROBE_PAGE_SIZE - 1)))
				return -EINVAL;
			tp = hosted_pfn_to_online_page(table >> PAGE_SHIFT);
			if (!tp)
				return -EINVAL;
			p = page_address(tp);
			e = p[(va >> shift) & 0x1ff];
			if ((e & 0x3) != PROBE_PTE_TABLE)
				return -EINVAL;
			if (level < 3) {
				table = e & PROBE_PA_MASK;
				continue;
			}
			leaf = e & PROBE_PA_MASK;
		}
		{
			struct page *dp = hosted_pfn_to_online_page(
				(leaf | page_off) >> PAGE_SHIFT);

			if (!dp)
				return -EINVAL;
			memcpy(buf, (char *)page_address(dp) + page_off, n);
		}
		buf = (char *)buf + n;
		va += n;
		len -= n;
	}
	return 0;
}

static void host_handler(struct sdata *sd)
{
	u64 a0 = sd->arg0, a1 = sd->arg1, a2 = sd->arg2;

	sd->retval = HOSTED_OK;
	switch (sd->call_id) {
	case HOSTED_CALL_STAGE_OLD:
	case HOSTED_CALL_STAGE:
	case HOSTED_CALL_TRACE:
		probe_progress = a0;
		break;
	case HOSTED_CALL_HELLO:
		if (a0 == 0x4243 || a0 == 0x45)
			probe_ping_seen = true;
		sd->retval = 0x600d;
		break;
	case HOSTED_CALL_FAULT:
		sd->exit_reason = GUEST_EXIT_FAULT;
		break;
	case HOSTED_CALL_SET_TTBR:
		/* The probe does not own a persistent Linux table yet. */
		sd->retval = HOSTED_ENOSYS;
		break;
	case HOSTED_CALL_IDLE:
		sd->retval = hosted_idle_host(sd, a0, true);
		break;
	case HOSTED_CALL_YIELD:
		sd->retval = hosted_idle_host(sd, 1000000ULL, false);
		break;
	case HOSTED_CALL_EXIT_OLD:
		sd->retval = 0x600d;
		sd->exit_reason = GUEST_EXIT_REQUESTED;
		break;
	case HOSTED_CALL_EXIT:
		sd->exit_reason = GUEST_EXIT_REQUESTED;
		break;
	case HOSTED_CALL_TIME:
		sd->retval = hosted_clock_read(a0);
		break;
	case HOSTED_CALL_IRQ_SET:
		if (a0 > 1)
			sd->retval = HOSTED_EINVAL;
		break;
	case HOSTED_CALL_TIMER:
		sd->retval = hosted_arm_timer(a0);
		break;
	case HOSTED_CALL_RESET:
		sd->exit_reason = GUEST_EXIT_RESET;
		break;
	case HOSTED_CALL_FAIL:
		sd->exit_reason = GUEST_EXIT_FAILED;
		break;
	case HOSTED_CALL_SMP_CPU:
	case HOSTED_CALL_MEMORY:
		sd->retval = HOSTED_EPERM;
		break;
	case HOSTED_CALL_CONSOLE: {
		char buf[256];
		u64 va = a0, len = a1;

		if (!len || len > sizeof(buf)) {
			sd->retval = HOSTED_EINVAL;
			break;
		}
		if (probe_guest_read(sd, va, buf, len)) {
			sd->retval = HOSTED_EINVAL;
			break;
		}
		pr_info("hosted: guest console: %.*s\n", (int)len, buf);
		sd->retval = HOSTED_OK;
		break;
	}
	default:
		sd->retval = HOSTED_ENOSYS;
		break;
	}
	if (sd->exit_reason != GUEST_EXIT_NONE) {
		timer_armed = false;
		sd->exit_flag = 1;
	}
	hosted_ledger_record(sd->call_id, a0, a1, a2, (s64)sd->retval);
}

typedef void (*switch_enter_fn)(u64 guest_ttbr, u64 guest_entry);

__nocfi static void probe_switch_enter(switch_enter_fn fn, u64 guest_ttbr,
				       u64 guest_entry)
{
	fn(guest_ttbr, guest_entry);
}

static struct page *probe_alloc_page(void)
{
	struct page *page = alloc_pages(GFP_KERNEL | __GFP_ZERO, 0);

	return page;
}

static void probe_release(struct probe_alloc *a)
{
	unsigned int i;

	if (a->map) {
		vunmap(a->map);
		a->map = NULL;
	}
	for (i = 0; i < PROBE_SHARED_PAGES; i++) {
		if (a->shared[i]) {
			__free_pages(a->shared[i], 0);
			a->shared[i] = NULL;
		}
	}
	for (i = 0; i < a->nr_tables; i++) {
		if (a->tables[i]) {
			__free_pages(a->tables[i], 0);
			a->tables[i] = NULL;
		}
	}
	a->nr_tables = 0;
}

static struct page *probe_new_table(struct probe_alloc *a)
{
	struct page *page;

	if (a->nr_tables >= PROBE_MAX_TABLES)
		return NULL;
	page = probe_alloc_page();
	if (!page)
		return NULL;
	a->tables[a->nr_tables++] = page;
	return page;
}

static u64 *probe_table_ptr(u64 pa)
{
	return page_address(phys_to_page(pa));
}

static int probe_map_page(struct probe_alloc *a, u64 root_pa, u64 va,
			  u64 pa, u64 attr)
{
	u64 *root = probe_table_ptr(root_pa);
	u64 *l2, *l3;
	u64 e;
	u64 l1i = (va >> 30) & 0x1ff;
	u64 l2i = (va >> 21) & 0x1ff;
	u64 l3i = (va >> 12) & 0x1ff;
	struct page *page;

	e = root[l1i];
	if (!(e & 0x3)) {
		page = probe_new_table(a);
		if (!page)
			return -ENOMEM;
		root[l1i] = page_to_phys(page) | PROBE_PTE_TABLE;
	} else if ((e & 0x3) != PROBE_PTE_TABLE) {
		return -EINVAL;
	}
	l2 = probe_table_ptr(root[l1i] & PROBE_PA_MASK);
	e = l2[l2i];
	if (!(e & 0x3)) {
		page = probe_new_table(a);
		if (!page)
			return -ENOMEM;
		l2[l2i] = page_to_phys(page) | PROBE_PTE_TABLE;
	} else if ((e & 0x3) != PROBE_PTE_TABLE) {
		return -EINVAL;
	}
	l3 = probe_table_ptr(l2[l2i] & PROBE_PA_MASK);
	if (l3[l3i] & 0x3)
		return -EEXIST;
	l3[l3i] = pa | attr;
	return 0;
}

static u64 probe_walk_leaf(u64 root_pa, u64 va)
{
	u64 *p = probe_table_ptr(root_pa);
	u64 e = p[(va >> 30) & 0x1ff];

	if ((e & 0x3) != PROBE_PTE_TABLE)
		return 0;
	p = probe_table_ptr(e & PROBE_PA_MASK);
	e = p[(va >> 21) & 0x1ff];
	if ((e & 0x3) != PROBE_PTE_TABLE)
		return 0;
	p = probe_table_ptr(e & PROBE_PA_MASK);
	e = p[(va >> 12) & 0x1ff];
	return (e & 0x3) == 3 ? e : 0;
}

static u32 *emit_movz(u32 *p, int rd, u32 imm, int hw)
{
	*p++ = 0xD2800000 | ((imm & 0xffff) << 5) | ((hw & 3) << 21) | rd;
	return p;
}

static u32 *emit_movk(u32 *p, int rd, u32 imm, int hw)
{
	*p++ = 0xF2800000 | ((imm & 0xffff) << 5) | ((hw & 3) << 21) | rd;
	return p;
}

static u32 *emit_mov64(u32 *p, int rd, u64 value)
{
	p = emit_movz(p, rd, (u32)value & 0xffff, 0);
	p = emit_movk(p, rd, (u32)(value >> 16) & 0xffff, 1);
	p = emit_movk(p, rd, (u32)(value >> 32) & 0xffff, 2);
	p = emit_movk(p, rd, (u32)(value >> 48) & 0xffff, 3);
	return p;
}

static const char probe_console_msg[] = "hosted probe console\r\n";

static void probe_emit_program(void *map, u64 call_va)
{
	u32 *p = (u32 *)((char *)map + PROBE_PAGE_SIZE);
	u64 page_va = (u64)map + PROBE_PAGE_SIZE;

	memcpy((char *)map + PROBE_PAGE_SIZE + 0x200, probe_console_msg,
	       sizeof(probe_console_msg));
	p = emit_movz(p, 0, HOSTED_CALL_HELLO, 0);
	p = emit_movz(p, 1, 0x4243, 0);
	p = emit_mov64(p, 9, call_va);
	*p++ = 0xD63F0120; /* blr x9 */
	p = emit_movz(p, 0, HOSTED_CALL_TRACE, 0);
	p = emit_movz(p, 1, 0x33, 0);
	p = emit_mov64(p, 9, call_va);
	*p++ = 0xD63F0120; /* blr x9 */
	p = emit_movz(p, 0, HOSTED_CALL_TIME, 0);
	p = emit_movz(p, 1, HOSTED_TIME_FREQ, 0);
	p = emit_mov64(p, 9, call_va);
	*p++ = 0xD63F0120; /* blr x9 */
	p = emit_movz(p, 0, HOSTED_CALL_TIME, 0);
	p = emit_movz(p, 1, HOSTED_TIME_COUNTER, 0);
	p = emit_mov64(p, 9, call_va);
	*p++ = 0xD63F0120; /* blr x9 */
	p = emit_movz(p, 0, HOSTED_CALL_TIMER, 0);
	p = emit_mov64(p, 1, 1000000ULL); /* 1 ms */
	p = emit_mov64(p, 9, call_va);
	*p++ = 0xD63F0120; /* blr x9 */
	p = emit_movz(p, 0, HOSTED_CALL_IDLE, 0);
	p = emit_mov64(p, 1, 10000000ULL); /* 10 ms cap, timer due at 1 ms */
	p = emit_mov64(p, 9, call_va);
	*p++ = 0xD63F0120; /* blr x9 */
	p = emit_movz(p, 0, HOSTED_CALL_YIELD, 0);
	p = emit_movz(p, 1, 0, 0);
	p = emit_mov64(p, 9, call_va);
	*p++ = 0xD63F0120; /* blr x9 */
	p = emit_movz(p, 0, HOSTED_CALL_CONSOLE, 0);
	p = emit_mov64(p, 1, page_va + 0x200);
	p = emit_movz(p, 2, sizeof(probe_console_msg) - 1, 0);
	p = emit_movz(p, 3, 0, 0);
	p = emit_mov64(p, 9, call_va);
	*p++ = 0xD63F0120; /* blr x9 */
	p = emit_movz(p, 0, HOSTED_CALL_EXIT_OLD, 0);
	p = emit_movz(p, 1, 0, 0);
	p = emit_movz(p, 2, 0, 0);
	p = emit_movz(p, 3, 0, 0);
	p = emit_mov64(p, 9, call_va);
	*p++ = 0xD63F0120; /* blr x9 */
	*p++ = 0;          /* udf if EXIT unexpectedly returns */
}

static int probe_setup(struct probe_alloc *a, u64 extra_va, u64 extra_pa,
			u64 *va_out)
{
	u64 blob_size = switch_blob_end - switch_blob_start;
	u64 vec_size = vec_blob_end - vec_blob_start;
	u64 va, root_pa, empty_pa, call_va;
	unsigned int i;
	int rc;

	if (blob_size > 0x800 || vec_size != 0x800)
		return -EINVAL;

	for (i = 0; i < PROBE_SHARED_PAGES; i++) {
		a->shared[i] = probe_alloc_page();
		if (!a->shared[i])
			return -ENOMEM;
	}

	a->map = vmap(a->shared, PROBE_SHARED_PAGES, VM_MAP | VM_ALLOC,
		      __pgprot(PROBE_PTE_ATTR | PTE_PXN));
	if (!a->map)
		return -ENOMEM;
	va = (u64)a->map;
	rc = hosted_memory_set_x(va, 1);
	if (rc)
		return rc;

	memcpy(a->map, switch_blob_start, blob_size);
	memset((char *)a->map + blob_size, 0, PROBE_PAGE_SIZE - blob_size);
	memcpy((char *)a->map + 0x800, vec_blob_start, vec_size);
	call_va = va + (u64)(switch_guest_call - switch_blob_start);
	for (i = 0; i < 16; i++)
		*(u64 *)((char *)a->map + 0x800 + i * 0x80 + 24) = call_va;

	/* Root TTBR1 page and private empty TTBR0 root. */
	{
		struct page *p = probe_new_table(a);
		struct page *q;

		if (!p)
			return -ENOMEM;
		root_pa = page_to_phys(p);
		q = probe_new_table(a);
		if (!q)
			return -ENOMEM;
		empty_pa = page_to_phys(q);
	}

	for (i = 0; i < PROBE_SHARED_PAGES; i++) {
		u64 attr = PROBE_PTE_ATTR | (i >= 2 ? PTE_PXN : 0);

		rc = probe_map_page(a, root_pa, va + i * PROBE_PAGE_SIZE,
				    page_to_phys(a->shared[i]), attr);
		if (rc)
			return rc;
		if ((probe_walk_leaf(root_pa, va + i * PROBE_PAGE_SIZE) &
		     PROBE_PA_MASK) != page_to_phys(a->shared[i]))
			return -EIO;
	}
	if (extra_va) {
		rc = probe_map_page(a, root_pa, extra_va, extra_pa, PROBE_PTE_ATTR);
		if (rc)
			return rc;
		if ((probe_walk_leaf(root_pa, extra_va) & PROBE_PA_MASK) != extra_pa)
			return -EIO;
	}

	a->sd = (struct sdata *)((char *)a->map + (switch_sdata - switch_blob_start));
	memset(a->sd, 0, sizeof(*a->sd));
	a->sd->handler = (u64)host_handler;
	a->sd->guest_ttbr0 = empty_pa;
	a->sd->guest_ttbr = root_pa;
	a->sd->guest_sp = va + PROBE_SHARED_PAGES * PROBE_PAGE_SIZE;
	a->sd->guest_vbar = va + 0x800;
	a->sd->guest_entry = va + PROBE_PAGE_SIZE;
	*va_out = va;
	pr_info("hosted: probe table va=%#llx ttbr=%#llx\n", va, root_pa);
	return 0;
}

static int probe_prepare(void)
{
	set_probe_detail("in-progress");
	probe_ping_seen = false;
	probe_progress = 0;
	timer_armed = false;
	counter_hz = read_sysreg(cntfrq_el0);
	if (!counter_hz || counter_hz > 0xffffffffULL) {
		set_probe_detail("bad-counter-frequency");
		return -EINVAL;
	}
	if (!hosted_symbols_state()->ready) {
		set_probe_detail("no-symbols");
		return -ENODATA;
	}
	if (hosted_symbols_prepare_runtime()) {
		set_probe_detail(hosted_runtime_missing());
		return -ENOENT;
	}
	if (smp_processor_id() != 0) {
		set_probe_detail("not-cpu0");
		return -EOPNOTSUPP;
	}
	if (hosted_stopping()) {
		set_probe_detail("cancelled");
		return -ECANCELED;
	}
	return 0;
}

static int probe_flush_and_enter(struct probe_alloc *a, bool dry)
{
	int rc;

	hosted_dcache_clean((u64)a->map,
			    (u64)a->map + PROBE_SHARED_PAGES * PROBE_PAGE_SIZE);
	hosted_icache_inval((u64)a->map,
			    (u64)a->map + PROBE_SHARED_PAGES * PROBE_PAGE_SIZE);
	pr_info("hosted: probe entry=%#llx ttbr=%#llx dry=%d\n",
		a->sd->guest_entry, a->sd->guest_ttbr, dry);
	if (dry) {
		set_probe_detail("dry-ok");
		return 0;
	}
	a->sd->exit_reason = GUEST_EXIT_NONE;
	a->sd->exit_flag = 0;
	hosted_migrate_disable();
	probe_switch_enter((switch_enter_fn)((char *)a->map +
			    (switch_host_enter - switch_blob_start)),
			   a->sd->guest_ttbr, a->sd->guest_entry);
	hosted_migrate_enable();
	if (a->sd->exit_flag != 1) {
		set_probe_detail("no-exit");
		return -EIO;
	}
	if (a->sd->exit_reason == GUEST_EXIT_REQUESTED && probe_ping_seen) {
		set_probe_detail("ok");
		return 0;
	}
	if (a->sd->exit_reason == GUEST_EXIT_FAULT) {
		set_probe_detail("fault");
		return -EFAULT;
	}
	set_probe_detail("rejected");
	return -EIO;
}

int hosted_probe(bool dry)
{
	struct probe_alloc a = {};
	u64 va = 0, call_va;
	int rc;

	rc = probe_prepare();
	if (rc)
		return rc;
	rc = probe_setup(&a, 0, 0, &va);
	if (rc) {
		if (!strcmp(probe_detail, "in-progress"))
			set_probe_detail("setup-failed");
		goto out;
	}
	call_va = va + (u64)(switch_guest_call - switch_blob_start);
	probe_emit_program(a.map, call_va);
	a.sd->guest_entry = va + PROBE_PAGE_SIZE;
	rc = probe_flush_and_enter(&a, dry);
out:
	probe_release(&a);
	if (rc) {
		pr_err("hosted: probe failed rc=%d detail=%s\n", rc, probe_detail);
		hosted_ledger_dump(16);
	} else {
		pr_info("hosted: probe %s complete calls=%llu refused=%llu progress=%#llx\n",
			dry ? "dry" : "run", hosted_ledger_calls(),
			hosted_ledger_refusals(), probe_progress);
	}
	return rc;
}

static int probe_find_sym(const char *buf, size_t size, const char *name,
			  u64 *out)
{
	size_t nlen = strlen(name);
	const char *p = buf, *end = buf + size;

	while (p < end) {
		const char *le = p;
		const char *sp;
		int hlen;

		while (le < end && *le != '\n')
			le++;
		if ((size_t)(le - p) > nlen &&
		    !strncmp(le - nlen, name, nlen) && le[-nlen - 1] == ' ') {
			u64 v = 0;

			sp = p;
			while (sp < le && *sp != ' ')
				sp++;
			hlen = (int)(sp - p);
			if (hlen <= 0 || hlen > 16)
				return -EINVAL;
			for (int i = 0; i < hlen; i++) {
				char c = p[i];

				v <<= 4;
				if (c >= '0' && c <= '9')
					v |= c - '0';
				else if (c >= 'a' && c <= 'f')
					v |= c - 'a' + 10;
				else if (c >= 'A' && c <= 'F')
					v |= c - 'A' + 10;
				else
					return -EINVAL;
			}
			*out = v;
			return 0;
		}
		p = le == end ? end : le + 1;
	}
	return -ENOENT;
}

int hosted_linux_probe(bool dry, const struct hosted_map *ram,
		       const struct firmware *image,
		       const struct firmware *symbols)
{
	struct probe_alloc a = {};
	u64 text, entry, entry_pa, gpa, image_hpa, va;
	const struct page *dummy;
	int rc;

	if (!ram || !image || !symbols || !image->data || !symbols->data ||
	    !image->size || !symbols->size || !hosted_map_valid(ram))
		return -EINVAL;
	if (probe_find_sym((const char *)symbols->data, symbols->size, "_text", &text) ||
	    probe_find_sym((const char *)symbols->data, symbols->size,
			   "__hosted_entry", &entry))
		return -ENODATA;
	if (!text || entry < text || (entry & (PROBE_PAGE_SIZE - 1)) ||
	    entry - text > image->size - PROBE_PAGE_SIZE)
		return -EINVAL;

	gpa = ram->base + PROBE_GUEST_IMAGE_OFF + (entry - text);
	rc = hosted_gpa_to_hpa(ram, gpa, &image_hpa);
	if (rc)
		return rc;
	image_hpa &= ~(PROBE_PAGE_SIZE - 1);
	entry_pa = image_hpa;
	if (!entry_pa || entry_pa >= HOSTED_PA_LIMIT)
		return -EINVAL;

	rc = probe_prepare();
	if (rc)
		return rc;
	rc = probe_setup(&a, entry, entry_pa, &va);
	if (rc) {
		if (!strcmp(probe_detail, "in-progress"))
			set_probe_detail("setup-failed");
		goto out;
	}
	a.sd->guest_entry = entry;
	a.sd->guest_arg0 = ram->base + PROBE_GUEST_DTB_OFF;
	a.sd->guest_arg1 = (1ULL << 63) | 0xe11ULL;
	a.sd->guest_arg2 = va;
	a.sd->guest_arg3 = page_to_phys(a.shared[0]);
	a.sd->guest_arg4 = ram->base + PROBE_GUEST_IMAGE_OFF;
	a.sd->guest_arg5 = 0x4b4f;
	/* The image page was copied by populate; make it visible before entry. */
	dummy = phys_to_page(entry_pa);
	if (dummy) {
		hosted_dcache_clean((u64)page_address(dummy),
				    (u64)page_address(dummy) + PROBE_PAGE_SIZE);
		hosted_icache_inval((u64)page_address(dummy),
				    (u64)page_address(dummy) + PROBE_PAGE_SIZE);
	}
	rc = probe_flush_and_enter(&a, dry);
out:
	probe_release(&a);
	if (rc) {
		pr_err("hosted: linux probe failed rc=%d detail=%s\n", rc, probe_detail);
		hosted_ledger_dump(16);
	} else {
		pr_info("hosted: linux probe %s complete calls=%llu refused=%llu\n",
			dry ? "dry" : "run", hosted_ledger_calls(),
			hosted_ledger_refusals());
	}
	return rc;
}
