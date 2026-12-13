// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * A single CPU0 worker owns the shared stub, test tables and Linux image.
 * Commands enqueue work. Only explicit "run" and "linux run" switch worlds.
 * Stopping a trusted EL1 guest requires it to reach a hostcall.
 */
#include <compiler.h>
#include <kpmodule.h>
#include <linux/printk.h>
#include <linux/string.h>
#include <linux/kernel.h>
#include <linux/errno.h>
#include <common.h>
#include <kallsyms.h>
#include <kstorage.h>

#include "../../abi/hosted-abi.h"
#include "ledger.h"

KPM_NAME("kpm-gtest");
KPM_VERSION("0.4.0");
KPM_LICENSE("GPL v2");
KPM_AUTHOR("dsh");
KPM_DESCRIPTION("single-CPU cooperative hosted Linux experiment");

#define PAGE_SHIFT		12
#define PAGE_BYTES		(1UL << PAGE_SHIFT)
#define HOST_VA_BITS		39
#define BLK_MAGIC		0x475241424D454D31ULL
#define FDT_VA			0xFFFFFFC100000000ULL

#define PTE_TYPE_PAGE		0x3ULL
#define PTE_SH			(0x3ULL << 8)
#define PTE_AF			(1ULL << 10)
#define PTE_DBM			(1ULL << 51)
#define PTE_PXN			(1ULL << 53)
#define PTE_UXN			(1ULL << 54)
#define PAGE_ATTR		(PTE_TYPE_PAGE | PTE_SH | PTE_AF | PTE_DBM | PTE_UXN)

/* Outside both table pools, before the FDT. */
#define EMPTY_ROOT_OFF		(32ULL * PAGE_BYTES)
#define TABLE_PAGES		16

struct page;

struct blk_info {
	uint64_t magic;
	uint64_t pa;
	uint64_t pages;
	uint64_t mb;
	int32_t  src;
	int32_t  pad;
};

struct sdata {
	uint64_t host_ttbr;
	uint64_t host_vbar;
	uint64_t host_sp;
	uint64_t host_daif;
	uint64_t guest_ttbr;
	uint64_t guest_sp;
	uint64_t guest_entry;
	uint64_t guest_lr;
	uint64_t call_id;
	uint64_t arg0;
	uint64_t retval;
	uint64_t handler;
	uint64_t exit_flag;
	uint64_t guest_arg0;
	uint64_t guest_arg1;
	uint64_t guest_arg2;
	uint64_t guest_arg3;
	uint64_t guest_arg4;
	uint64_t guest_arg5;
	uint64_t guest_vbar;
	uint64_t guest_esr;
	uint64_t guest_far;
	uint64_t host_x18;
	uint64_t guest_x18;
	uint64_t host_tls0;
	uint64_t guest_tls0;
	uint64_t host_tlsr0;
	uint64_t guest_tlsr0;
	uint64_t host_tpidr1;
	uint64_t guest_tpidr1;
	uint64_t guest_elr;
	uint64_t exit_reason;
	uint64_t host_sp_el0;
	uint64_t guest_sp_el0;
	uint64_t guest_vbar_save;
	uint64_t arg1;
	uint64_t arg2;
	uint64_t guest_ttbr0;
	uint64_t in_probe;
	uint64_t host_ttbr0;
	uint64_t host_cpacr_el1;
	uint64_t guest_cpacr_el1;
	uint64_t host_elr_el1;
	uint64_t guest_elr_el1;
	uint64_t host_spsr_el1;
	uint64_t guest_spsr_el1;
	uint64_t host_esr_el1;
	uint64_t guest_esr_el1;
	uint64_t host_far_el1;
	uint64_t guest_far_el1;
	uint64_t host_mdscr_el1;
	uint64_t guest_mdscr_el1;
	uint64_t host_tcr_el1;
	uint64_t guest_tcr_el1;
	uint64_t host_sctlr_el1;
	uint64_t guest_sctlr_el1;
	uint64_t host_mair_el1;
	uint64_t guest_mair_el1;
};

enum {
	GUEST_EXIT_NONE,
	GUEST_EXIT_REQUESTED,
	GUEST_EXIT_FAULT,
	GUEST_EXIT_REJECTED,
	/*
	 * The guest asked to die deliberately through HOSTED_CALL_FAIL: a
	 * panic() or machine_restart() that it could not report any other way.
	 * Distinct from FAULT, which is the guest tripping over something.
	 */
	GUEST_EXIT_FAILED,
	GUEST_EXIT_RESET,
	GUEST_EXIT_STOPPED,
};

/* Keep in lockstep with the .equ block at the top of switch.S. */
_Static_assert(__builtin_offsetof(struct sdata, handler) == 88, "sdata handler");
_Static_assert(__builtin_offsetof(struct sdata, guest_arg5) == 144, "sdata arg5");
_Static_assert(__builtin_offsetof(struct sdata, host_x18) == 176, "sdata x18");
_Static_assert(__builtin_offsetof(struct sdata, guest_tpidr1) == 232, "sdata tpidr1");
_Static_assert(__builtin_offsetof(struct sdata, arg1) == 280, "sdata arg1");
_Static_assert(__builtin_offsetof(struct sdata, arg2) == 288, "sdata arg2");
_Static_assert(__builtin_offsetof(struct sdata, guest_ttbr0) == 296,
	       "sdata guest ttbr0");
_Static_assert(__builtin_offsetof(struct sdata, in_probe) == 304,
	       "sdata in_probe");
_Static_assert(sizeof(struct sdata) == 464, "sdata size");
_Static_assert(HOSTED_LEDGER_MAX > 0, "ledger");

struct page;

extern int read_kstorage(int gid, long did, void *data, int offset,
			 int len, bool data_is_user);
extern char switch_blob_start[], switch_blob_end[];
extern char vec_blob_start[], vec_blob_end[];
extern char switch_sdata[], switch_host_enter[], switch_guest_call[];

typedef void *(*vmap_t)(struct page **pages, unsigned int count,
			unsigned long flags, uint64_t prot);
typedef void (*vunmap_t)(const void *addr);
typedef int (*set_memory_x_t)(unsigned long addr, int numpages);
typedef void (*cache_op_t)(unsigned long start, unsigned long end);

static struct page *(*fn_pfn_to_online_page)(unsigned long pfn);
static vmap_t			fn_vmap;
static vunmap_t			fn_vunmap;
static set_memory_x_t		fn_set_memory_x;
static cache_op_t		fn_dcache_clean;
static cache_op_t		fn_icache_inval;
static uint64_t			*var_memstart;
static u64			g_img_size;
static u64			g_img_end;
static u64			g_map_size;
static u64			g_hosted;
static u64			g_text;
static u64			g_stub_va;
static u64			g_fdt_size;
static u64			g_fdt_pa;
static u64			g_swapper_va;
static u64			g_swapper_pa;
static u64			g_linux_lin;
static u64			g_linux_base;
static u64			g_linux_size;
static int			g_linux_active;
static int			g_selftest_ping_seen;
static int			g_test_linux_running;
/* A durable progress marker even when TIME fills the diagnostic ring. */
static u64 g_progress;
static bool hosted_should_stop(void);
static void			(*fn_msleep)(unsigned int msecs);

/* One worker, one software deadline. No callbacks survive a guest exit. */
static u64 counter_hz, timer_deadline;
static bool timer_armed;
static u64 (*fn_realtime_ns)(void);
static void (*fn_usleep_range_state)(unsigned long, unsigned long, unsigned int);

static void hosted_clock_init(void)
{
	asm volatile("mrs %0, cntfrq_el0" : "=r"(counter_hz));
	fn_realtime_ns = (void *)kallsyms_lookup_name("ktime_get_real_fast_ns");
	fn_usleep_range_state = (void *)kallsyms_lookup_name("usleep_range_state");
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
		if (fn_realtime_ns)
			return fn_realtime_ns();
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

/* Only called from the pinned worker with host vectors, TLS and SP live.
 * Restore the worker's actual mask for the sleep. Never clear all DAIF bits
 * unconditionally. The requested interval is a hint to the host scheduler.
 */
static long hosted_idle_host(struct sdata *sd, u64 max_ns, bool poll_timer)
{
	u64 us;

	if (!g_test_linux_running || !fn_msleep || (sd->host_daif & (1UL << 7)))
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
	us = (max_ns + 999) / 1000;
	asm volatile("msr daif, %0\n\tisb" :: "r"(sd->host_daif) : "memory");
	if (fn_usleep_range_state)
		fn_usleep_range_state(us, us + 50, 2 /* TASK_UNINTERRUPTIBLE */);
	else
		fn_msleep((us + 999) / 1000);
	asm volatile("msr daifset, #0xf\n\tisb" ::: "memory");
	if (!poll_timer || !timer_armed || (s64)(timer_deadline - hosted_counter()) > 0)
		return HOSTED_OK;
deliver:
	timer_armed = false;
	return HOSTED_EVENT_TIMER;
}

/*
 * KernelPatch 0.13.9 的加载器只把 SHN_UNDEF 解析到它自己的 .kp.symbol
 * 表（KP_EXPORT_SYMBOL），任意内核符号直接 extern 会以 unknown symbol
 * 拒绝加载。官方做法是运行时用 kallsyms_lookup_name() 取地址；这里统一
 * 包一层，并保持函数指针类型由调用点决定。
 */
static unsigned long sym(const char *name)
{
	return kallsyms_lookup_name(name);
}

/* The bootstrap mappings are 4 KiB, three levels, AttrIndx 0. Refuse an
 * incompatible translation regime before deriving *any* host address from
 * the published PA. Repeat on the actual worker CPU before each request. */
static int check_host_layout(void)
{
	u64 el, tcr, mair, sctlr;
	const u64 mmu_caches = (1ULL << 0) | (1ULL << 2) | (1ULL << 12);
	const u64 wxn_ee = (1ULL << 19) | (1ULL << 25);

	asm volatile("mrs %0, CurrentEL" : "=r"(el));
	if (el != (1ULL << 2))
		return -EOPNOTSUPP;
	asm volatile("mrs %0, tcr_el1" : "=r"(tcr));
	asm volatile("mrs %0, mair_el1" : "=r"(mair));
	asm volatile("mrs %0, sctlr_el1" : "=r"(sctlr));
	if ((tcr & 63) != 64 - HOST_VA_BITS || /* T0SZ */
	    ((tcr >> 14) & 3) != 0 || /* TG0 */
	    ((tcr >> 16) & 63) != 64 - HOST_VA_BITS || /* T1SZ */
	    ((tcr >> 30) & 3) != 2 || /* TG1 */
	    (tcr & ((1ULL << 23) | (1ULL << 59))) || /* EPD1, DS */
	    (mair & 0xff) != 0xff || /* normal write-back */
	    (sctlr & mmu_caches) != mmu_caches || (sctlr & wxn_ee))
		return -EOPNOTSUPP;
	return 0;
}

static struct blk_info g_scan_bi;
static int g_scan_found;
static int g_scan_gid;
static long g_scan_did;
static int g_scan_entries;

static int blk_scan_cb(struct kstorage *ks, void *udata)
{
	(void)udata;
	g_scan_entries++;
	if (ks->dlen >= (int)sizeof(struct blk_info)) {
		struct blk_info *bi = (void *)ks->data;

		pr_info("gtest: kstorage gid=%d did=%ld dlen=%d first=%#llx\n",
			ks->gid, ks->did, ks->dlen, *(u64 *)ks->data);
		if (bi->magic == BLK_MAGIC && bi->pa && bi->pages) {
			g_scan_bi = *bi;
			g_scan_found = 1;
			g_scan_gid = ks->gid;
			g_scan_did = ks->did;
			return 1;
		}
	}
	return 0;
}

static int scan_blk(struct blk_info *out)
{
	int gid;

	for (gid = 0; gid < 4; gid++) {
		g_scan_entries = 0;
		on_each_kstorage_elem(gid, blk_scan_cb, NULL);
		if (g_scan_found) {
			*out = g_scan_bi;
			pr_info("gtest: blk from kstorage gid=%d did=%ld\n",
				g_scan_gid, g_scan_did);
			return 0;
		}
	}
	return -ENOENT;
}

/*
 * Only a block published by kpm-grabmem is accepted.  The old pa=/mb= load
 * arguments let a typo turn any physical address into a writable block; that
 * is a guaranteed way to corrupt the kernel, so they are gone.
 */
static int read_blk(struct blk_info *bi)
{
	u64 size, range;

	int rc;

	memset(bi, 0, sizeof(*bi));
	if (scan_blk(bi) == 0)
		goto have_blk;
	rc = read_kstorage(2, 1, bi, 0, sizeof(*bi), false);
	if (rc) {
		pr_err("gtest: read_kstorage rc=%d\n", rc);
		return -ENODATA;
	}
have_blk:
	pr_info("gtest: blk magic=%#llx pa=%#llx pages=%llu mb=%llu src=%d\n",
		bi->magic, bi->pa, bi->pages, bi->mb, bi->src);
	if (bi->magic != BLK_MAGIC || bi->src < 1 || bi->src > 2) {
		pr_err("gtest: blk bad magic/src\n");
		return -ENODATA;
	}
	if (!bi->pa || (bi->pa & (PAGE_BYTES - 1)) || !bi->pages) {
		pr_err("gtest: blk bad pa/pages\n");
		return -ENODATA;
	}
	if (!bi->mb || bi->mb > 16384 || bi->pages != (bi->mb << 8)) {
		pr_err("gtest: blk bad mb=%llu pages=%llu\n",
		       bi->mb, bi->pages);
		return -ENODATA;
	}
	if (!var_memstart) {
		pr_err("gtest: memstart_addr missing\n");
		return -ENODEV;
	}

	size = bi->pages << PAGE_SHIFT;
	range = 1ULL << (HOST_VA_BITS - 1);	/* linear map spans 2^(bits-1) */
	if (bi->pa + size < bi->pa ||
	    bi->pa < *var_memstart ||
	    bi->pa + size > *var_memstart + range) {
		pr_warn("gtest: block pa=%#llx size=%#llx outside linear map\n",
			bi->pa, size);
		return -ENODATA;
	}
	return 0;
}

static int linux_select_ttbr(struct sdata *sd);

static void host_handler(struct sdata *sd)
{
	u64 a0 = sd->arg0, a1 = sd->arg1, a2 = sd->arg2;

	sd->retval = HOSTED_OK;
	switch (sd->call_id) {
	case HOSTED_CALL_STAGE_OLD:
		__atomic_store_n(&g_progress, a0, __ATOMIC_RELAXED);
		/* Both PI roots already include the FDT. Seal the boot-only
		 * table switch service once the final root is live. */
		if (a0 == 0x46) {
			if (!g_linux_active || sd->guest_ttbr != g_swapper_pa) {
				sd->retval = HOSTED_EINVAL;
				sd->exit_reason = GUEST_EXIT_REJECTED;
			}
			g_linux_active = 0;
		}
		break;
	case HOSTED_CALL_STAGE:
	case HOSTED_CALL_TRACE:
		__atomic_store_n(&g_progress, a0, __ATOMIC_RELAXED);
		break;
	case HOSTED_CALL_HELLO:
		if (!g_test_linux_running && a0 == 0x4243)
			g_selftest_ping_seen = 1;
		sd->retval = 0x600d;
		break;
	case HOSTED_CALL_FAULT:
		/* vectors.S uses x2-x4. Normalize it in the ledger. */
		a0 = sd->guest_esr;
		a1 = sd->guest_far;
		a2 = sd->guest_elr;
		sd->arg0 = a0;
		sd->exit_reason = GUEST_EXIT_FAULT;
		break;
	case HOSTED_CALL_SET_TTBR:
		if (linux_select_ttbr(sd)) {
			sd->retval = HOSTED_ERANGE;
			sd->exit_reason = GUEST_EXIT_REJECTED;
		} else {
			sd->retval = HOSTED_TTBR_ACK;
		}
		break;
	case HOSTED_CALL_IDLE:
	case HOSTED_CALL_YIELD:
		if (!hosted_should_stop())
			sd->retval = sd->call_id == HOSTED_CALL_IDLE ?
				hosted_idle_host(sd, a0, true) :
				hosted_idle_host(sd, 1000000ULL, false);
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
		/* Older guests use this for notification only. */
		if (a0 > 1)
			sd->retval = HOSTED_EINVAL;
		break;
	case HOSTED_CALL_TIMER:
		sd->retval = g_test_linux_running ? hosted_arm_timer(a0) : HOSTED_EBUSY;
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
	case HOSTED_CALL_CONSOLE:
	default:
		sd->retval = HOSTED_ENOSYS;
		break;
	}
	if (sd->exit_reason == GUEST_EXIT_NONE && hosted_should_stop())
		sd->exit_reason = GUEST_EXIT_STOPPED;
	if (sd->exit_reason != GUEST_EXIT_NONE) {
		timer_armed = false;
		sd->exit_flag = 1;
	}
	hosted_ledger_record(sd->call_id, a0, a1, a2, (s64)sd->retval);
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

static u64 table_pool_next;
static u64 table_pool_end;
static u64 alloc_table_page(void)
{
	u64 pa = table_pool_next;

	if (pa + PAGE_BYTES > table_pool_end)
		return 0;
	table_pool_next += PAGE_BYTES;
	return pa;
}

static void *lin_pa(u64 lin, u64 base_pa, u64 pa)
{
	return (void *)(lin + (pa - base_pa));
}

/* 在 root 页表里把 va 映射到 pa；attr 里已含权限 */
static int map_page(u64 lin, u64 base_pa, u64 root_pa, u64 va, u64 pa, u64 attr)
{
	u64 *l1 = (u64 *)lin_pa(lin, base_pa, root_pa);
	u64 idx1 = (va >> 30) & 0x1ff;
	u64 l2_pa, l3_pa;
	u64 *l2, *l3;

	if ((l1[idx1] & 0x3) == 0x1)
		return -EEXIST;
	if (!(l1[idx1] & 0x3)) {
		l2_pa = alloc_table_page();
		if (!l2_pa)
			return -ENOMEM;
		memset(lin_pa(lin, base_pa, l2_pa), 0, PAGE_BYTES);
		l1[idx1] = l2_pa | 0x3;
	}
	l2_pa = l1[idx1] & ~0xfffULL;
	l2 = (u64 *)lin_pa(lin, base_pa, l2_pa);

	{
		u64 idx2 = (va >> 21) & 0x1ff;

		if ((l2[idx2] & 0x3) == 0x1)
			return -EEXIST;
		if (!(l2[idx2] & 0x3)) {
			l3_pa = alloc_table_page();
			if (!l3_pa)
				return -ENOMEM;
			memset(lin_pa(lin, base_pa, l3_pa), 0, PAGE_BYTES);
			l2[idx2] = l3_pa | 0x3;
		}
		l3_pa = l2[idx2] & ~0xfffULL;
	}

	l3 = (u64 *)lin_pa(lin, base_pa, l3_pa);
	l3[(va >> 12) & 0x1ff] = pa | attr;
	return 0;
}

/*
 * No untrusted table pointer may escape the reserved physical block.
 */
static int linux_table_pa_valid(u64 pa)
{
	return !(pa & (PAGE_BYTES - 1)) && g_linux_size >= PAGE_BYTES &&
	       pa >= g_linux_base &&
	       pa - g_linux_base <= g_linux_size - PAGE_BYTES;
}

static int linux_resolve_pa(u64 root, u64 va, u64 *pa)
{
	u64 table = root;
	int level;

	for (level = 1; level <= 3; level++) {
		unsigned int shift = PAGE_SHIFT + (3 - level) * 9;
		u64 entry, type;
		u64 *p;

		if (!linux_table_pa_valid(table))
			return -EINVAL;
		p = lin_pa(g_linux_lin, g_linux_base, table);
		entry = p[(va >> shift) & 0x1ff];
		type = entry & 3;
		if (level < 3 && type == 3) {
			table = entry & 0x0000FFFFFFFFF000ULL;
			continue;
		}
		if ((level == 3 && type == 3) || (level < 3 && type == 1)) {
			u64 mask = (1ULL << shift) - 1;
			u64 base = entry & 0x0000FFFFFFFFF000ULL;

			if (base & mask)
				return -EINVAL;
			*pa = base | (va & mask);
			return 0;
		}
		return -EINVAL;
	}
	return -EINVAL;
}

static int linux_select_ttbr(struct sdata *sd)
{
	u64 pa, root = sd->arg0;
	int i;

	if (!g_linux_active || !linux_table_pa_valid(root)) {
		pr_err("gtest: TTBR request outside active guest block\n");
		return -EINVAL;
	}
	for (i = 0; i < 4; i++) {
		if (linux_resolve_pa(root, g_stub_va + i * PAGE_BYTES, &pa) ||
		    pa != g_linux_base + i * PAGE_BYTES) {
			pr_err("gtest: TTBR stub mapping rejected page=%d\n", i);
			return -EINVAL;
		}
	}
	if (linux_resolve_pa(root, g_text, &pa) ||
	    pa != g_linux_base + (2ULL << 20)) {
		pr_err("gtest: TTBR image mapping rejected\n");
		return -EINVAL;
	}
	/* Validate all FDT pages before committing either root. */
	for (i = 0; (u64)i * PAGE_BYTES < g_fdt_size; i++) {
		if (linux_resolve_pa(root, FDT_VA + i * PAGE_BYTES, &pa) ||
		    pa != g_fdt_pa + i * PAGE_BYTES)
			return -EINVAL;
	}
	sd->guest_ttbr = root;
	pr_info("gtest: verified guest TTBR=%#llx\n", root);
	return 0;
}

/* Published together when the worker returns to idle. */
static struct {
	int rc;
	u64 reason;
	u64 arg0;
} g_result;
static bool g_image_consumed;

static const char *guest_exit_name(u64 reason)
{
	switch (reason) {
	case GUEST_EXIT_NONE:      return "none";
	case GUEST_EXIT_REQUESTED: return "requested";
	case GUEST_EXIT_FAULT:     return "fault";
	case GUEST_EXIT_REJECTED:  return "rejected";
	case GUEST_EXIT_FAILED:    return "failed";
	case GUEST_EXIT_RESET:     return "reset";
	case GUEST_EXIT_STOPPED:   return "stopped";
	default:                   return "unknown";
	}
}

static int guest_return_status(const struct sdata *sd, bool selftest)
{
	g_result.reason = sd->exit_reason;
	g_result.arg0 = sd->arg0;
	if (sd->exit_flag != 1)
		return -EIO;
	switch (sd->exit_reason) {
	case GUEST_EXIT_REQUESTED:
		if (selftest && (!g_selftest_ping_seen ||
				 sd->call_id != HOSTED_CALL_EXIT_OLD))
			return -EIO;
		return 0;
	case GUEST_EXIT_FAULT:
		pr_err("gtest: fault esr=%#llx far=%#llx elr=%#llx lr=%#llx\n",
		       sd->guest_esr, sd->guest_far, sd->guest_elr, sd->guest_lr);
		return -EFAULT;
	case GUEST_EXIT_STOPPED:
	case GUEST_EXIT_RESET:
		return -ECANCELED;
	case GUEST_EXIT_FAILED:
	case GUEST_EXIT_REJECTED:
	default:
		return -EIO;
	}
}

/* 返回 guest 页表里 va 的叶子项；表项无效返回 0 */
static u64 walk_pte(u64 lin, u64 base_pa, u64 root_pa, u64 va)
{
	u64 *l1 = (u64 *)lin_pa(lin, base_pa, root_pa);
	u64 e = l1[(va >> 30) & 0x1ff];
	u64 *l2, *l3;

	if ((e & 0x3) != 0x3)
		return 0;
	l2 = (u64 *)lin_pa(lin, base_pa, e & 0x0000FFFFFFFFF000ULL);
	e = l2[(va >> 21) & 0x1ff];
	if ((e & 0x3) != 0x3)
		return 0;
	l3 = (u64 *)lin_pa(lin, base_pa, e & 0x0000FFFFFFFFF000ULL);
	return l3[(va >> 12) & 0x1ff];
}

static int gtest_run(bool dry)
{
	struct sdata *sd;
	u64 lin = g_linux_lin, base_pa = g_linux_base, va = g_stub_va;
	u64 guest_ttbr, code_va, call_va;
	u32 *p, *code;
	u64 sdata_off = switch_sdata - switch_blob_start;
	u64 enter_off = switch_host_enter - switch_blob_start;
	u64 call_off = switch_guest_call - switch_blob_start;
	int i, rc;

	g_selftest_ping_seen = 0;
	sd = (struct sdata *)(va + sdata_off);
	memset(sd, 0, sizeof(*sd));
	sd->handler = (u64)host_handler;
	sd->guest_ttbr0 = base_pa + EMPTY_ROOT_OFF;
	memset((void *)(lin + EMPTY_ROOT_OFF), 0, PAGE_BYTES);
	sd->guest_sp = va + 4 * PAGE_BYTES;
	sd->exit_flag = 0;
	sd->guest_arg0 = 0;
	sd->guest_arg1 = 0;
	sd->guest_arg2 = 0;
	sd->guest_arg3 = 0;
	sd->guest_vbar = va + 0x800;

	/* guest 页表：页4..19 作表池 */
	table_pool_next = base_pa + 4 * PAGE_BYTES;
	table_pool_end = table_pool_next + TABLE_PAGES * PAGE_BYTES;
	guest_ttbr = alloc_table_page();
	if (!guest_ttbr)
		return -ENOMEM;
	memset(lin_pa(lin, base_pa, guest_ttbr), 0, PAGE_BYTES);

	for (i = 0; i < 4; i++) {
		u64 attr = PAGE_ATTR | ((i >= 2) ? PTE_PXN : 0);

		rc = map_page(lin, base_pa, guest_ttbr,
			      va + i * PAGE_BYTES, base_pa + i * PAGE_BYTES, attr);
		if (rc)
			return rc;
	}

	/* guest 代码：调两次 guest_call（1=ping，0xffff=退出） */
	code = (u32 *)(va + PAGE_BYTES);
	code_va = va + PAGE_BYTES;
	sd->guest_entry = code_va;
	call_va = va + call_off;

	/*
	 * 切换前先按 guest 页表走一遍：桩页和代码页必须映射到与 vmap
	 * 相同的物理页。桩页/状态在切换前后会被同一 VA 访问，一旦
	 * 两侧 PA 不一致，switch.S 读到的 HOST_TTBR 就是垃圾值，
	 * 下一步 msr ttbr1_el1 直接 panic。
	 */
	if ((walk_pte(lin, base_pa, guest_ttbr, va) &
	     0x0000FFFFFFFFF000ULL) != base_pa ||
	    (walk_pte(lin, base_pa, guest_ttbr, va + PAGE_BYTES) &
	     0x0000FFFFFFFFF000ULL) != (base_pa + PAGE_BYTES) ||
	    !sd->guest_vbar) {
		pr_err("gtest: page table self-check failed\n");
		return -EINVAL;
	}

	p = code;
	p = emit_movz(p, 0, HOSTED_CALL_HELLO, 0);
	p = emit_movz(p, 1, 0x4243, 0);		/* x1 */
	p = emit_movz(p, 9, (u32)call_va & 0xffff, 0);
	p = emit_movk(p, 9, (u32)(call_va >> 16) & 0xffff, 1);
	p = emit_movk(p, 9, (u32)(call_va >> 32) & 0xffff, 2);
	p = emit_movk(p, 9, (u32)(call_va >> 48) & 0xffff, 3);
	*p++ = 0xD63F0120;			/* blr x9 */
	p = emit_movz(p, 0, HOSTED_CALL_EXIT_OLD, 0);
	p = emit_movz(p, 1, 0, 0);		/* clear caller-saved arguments */
	p = emit_movz(p, 2, 0, 0);
	p = emit_movz(p, 3, 0, 0);
	p = emit_movz(p, 9, (u32)call_va & 0xffff, 0);
	p = emit_movk(p, 9, (u32)(call_va >> 16) & 0xffff, 1);
	p = emit_movk(p, 9, (u32)(call_va >> 32) & 0xffff, 2);
	p = emit_movk(p, 9, (u32)(call_va >> 48) & 0xffff, 3);
	*p++ = 0xD63F0120;			/* blr x9 */
	*p++ = 0;				/* udf #0 if EXIT unexpectedly returns */

	fn_dcache_clean(va, va + 4 * PAGE_BYTES);
	fn_icache_inval(va, va + 4 * PAGE_BYTES);

	pr_info("gtest: switch va=%#llx ttbr=%#llx entry=%#llx call=%#llx dry=%d\n",
		va, guest_ttbr, code_va, call_va, dry);

	if (dry) {
		pr_info("gtest: dry pte stub=%#llx code=%#llx vbar=%#llx\n",
			walk_pte(lin, base_pa, guest_ttbr, va),
			walk_pte(lin, base_pa, guest_ttbr, code_va),
			sd->guest_vbar);
		return hosted_should_stop() ? -ECANCELED : 0;
	}
	if (hosted_should_stop())
		return -ECANCELED;
	((void (*)(u64, u64))(void *)(va + enter_off))(guest_ttbr, code_va);
	return guest_return_status(sd, true);
}

typedef struct file *(*filp_open_t)(const char *name, int flags, unsigned int mode);
typedef long (*kernel_read_t)(struct file *f, void *buf, unsigned long count,
			     long long *pos);
typedef int (*filp_close_t)(struct file *f, void *id);
typedef void *(*kthread_create_t)(int (*threadfn)(void *data), void *data,
				  int node, const char namefmt[], ...);
typedef int (*wake_up_process_t)(void *task);
static kthread_create_t	fn_kthread_create;
static wake_up_process_t fn_wake_up_process;

static filp_open_t	fn_filp_open;
static kernel_read_t	fn_kernel_read;
static filp_close_t	fn_filp_close;

#define KIMAGE_VADDR_39	0xFFFFFFC080000000ULL
#define IMG_OFF		(2ULL << 20)
#define FDT_OFF		(1ULL << 20)
#define MAP_OFF		(96ULL << 20)
#define TBL_OFF		(120ULL << 20)
#define BLK_2M		(2ULL << 20)
/* 前 128 MB 归加载器（桩/镜像/DTB/System.map/表），之后给 guest 当 RAM */
#define RAM_OFF		(128ULL << 20)
#define GUEST_RAM_MIN	(32ULL << 20)

static int read_into(const char *path, u64 dst, u64 max, u64 *out)
{
	struct file *f;
	long long pos = 0;
	long n = 0;
	char extra;
	u64 off = 0;

	if (!fn_filp_open || !fn_kernel_read || !fn_filp_close)
		return -ENOENT;
	f = fn_filp_open(path, 0, 0);
	if (!f)
		return -ENOENT;
	if ((unsigned long)f >= (unsigned long)-4095)
		return (long)f;

	while (off < max) {
		u64 chunk = max - off;

		if (chunk > (4ULL << 20))
			chunk = 4ULL << 20;
		n = fn_kernel_read(f, (void *)(dst + off), chunk, &pos);
		if (n <= 0)
			break;
		off += (u64)n;
	}
	/* Distinguish EOF at the boundary from silently truncating a file. */
	if (off == max)
		n = fn_kernel_read(f, &extra, 1, &pos);
	fn_filp_close(f, NULL);
	if (n < 0)
		return n;
	if (n > 0)
		return -EFBIG;
	if (!off)
		return -ENODATA;
	*out = off;
	return 0;
}

static u64 hexval(const char *p, int len)
{
	u64 v = 0;
	int i;

	for (i = 0; i < len; i++) {
		char c = p[i];

		v <<= 4;
		if (c >= '0' && c <= '9')
			v |= c - '0';
		else if (c >= 'a' && c <= 'f')
			v |= c - 'a' + 10;
		else if (c >= 'A' && c <= 'F')
			v |= c - 'A' + 10;
		else
			break;
	}
	return v;
}

static int find_sym(const char *buf, u64 size, const char *name, u64 *out)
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
			sp = p;
			while (sp < le && *sp != ' ')
				sp++;
			hlen = (int)(sp - p);
			if (hlen > 0 && hlen <= 16) {
				*out = hexval(p, hlen);
				return 0;
			}
		}
		p = le == end ? end : le + 1;
	}
	return -ENOENT;
}

static int map_blocks(u64 lin, u64 base_pa, u64 root_pa, u64 va, u64 pa, u64 size)
{
	u64 *l1 = (u64 *)lin_pa(lin, base_pa, root_pa);
	u64 i1 = (va >> 30) & 0x1ff;
	u64 l2_pa, off;
	u64 *l2;
	u64 attr = 0x1ULL | PTE_SH | PTE_AF | PTE_DBM | PTE_UXN;

	if (!(l1[i1] & 0x3)) {
		l2_pa = alloc_table_page();
		if (!l2_pa)
			return -ENOMEM;
		memset(lin_pa(lin, base_pa, l2_pa), 0, PAGE_BYTES);
		l1[i1] = l2_pa | 0x3;
	}
	l2_pa = l1[i1] & ~0xfffULL;
	l2 = (u64 *)lin_pa(lin, base_pa, l2_pa);

	for (off = 0; off < size; off += BLK_2M) {
		u64 idx = ((va + off) >> 21) & 0x1ff;

		l2[idx] = (pa + off) | attr;
	}
	return 0;
}

static int map_pages_rw(u64 lin, u64 base_pa, u64 root_pa, u64 va, u64 pa, int count)
{
	u64 attr = 0x3ULL | PTE_SH | PTE_AF | PTE_DBM | PTE_UXN | PTE_PXN;
	int i;

	for (i = 0; i < count; i++) {
		int rc = map_page(lin, base_pa, root_pa, va + i * PAGE_BYTES,
				  pa + i * PAGE_BYTES, attr);
		if (rc)
			return rc;
	}
	return 0;
}

static int map_pages_exec(u64 lin, u64 base_pa, u64 root_pa, u64 va, u64 pa, int count)
{
	u64 attr = 0x3ULL | PTE_SH | PTE_AF | PTE_DBM | PTE_UXN;
	int i;

	for (i = 0; i < count; i++) {
		int rc = map_page(lin, base_pa, root_pa, va + i * PAGE_BYTES,
				  pa + i * PAGE_BYTES, attr);
		if (rc)
			return rc;
	}
	return 0;
}

static void dump_pte(u64 lin, u64 base_pa, u64 root_pa, u64 va)
{
	u64 *l1 = (u64 *)lin_pa(lin, base_pa, root_pa);
	u64 e1 = l1[(va >> 30) & 0x1ff];
	u64 l2_pa, e2, l3_pa, e3;

	pr_info("gtest: pte %#llx l1=%#llx\n", va, e1);
	if ((e1 & 0x3) != 0x3)
		return;
	l2_pa = e1 & ~0xfffULL;
	u64 *l2 = (u64 *)lin_pa(lin, base_pa, l2_pa);
	e2 = l2[(va >> 21) & 0x1ff];
	pr_info("gtest: pte %#llx l2=%#llx\n", va, e2);
	if ((e2 & 0x3) != 0x3)
		return;
	l3_pa = e2 & ~0xfffULL;
	u64 *l3 = (u64 *)lin_pa(lin, base_pa, l3_pa);
	e3 = l3[(va >> 12) & 0x1ff];
	pr_info("gtest: pte %#llx l3=%#llx\n", va, e3);
}

static int gtest_linux(bool dry)
{
	struct sdata *sd;
	u64 lin = g_linux_lin, base_pa = g_linux_base, va = g_stub_va;
	u64 guest_ttbr, image_size = g_img_size;
	u64 sdata_off = switch_sdata - switch_blob_start;
	u64 enter_off = switch_host_enter - switch_blob_start;
	int rc;

	/*
	 * 与 linux64 的 __hosted_entry 对齐：x0=DTB PA, x1=boot_status,
	 * x2=hc_va（页对齐、blr 入口）, x3=hc_pa, x4=镜像 _text 的 PA,
	 * x5=stage（0 = 只回调最后的 0x46）。
	 */
	sd = (struct sdata *)(va + sdata_off);
	memset(sd, 0, sizeof(*sd));
	sd->handler = (u64)host_handler;
	sd->guest_ttbr0 = base_pa + EMPTY_ROOT_OFF;
	memset((void *)(lin + EMPTY_ROOT_OFF), 0, PAGE_BYTES);
	sd->exit_flag = 0;
	sd->guest_sp = va + 3 * PAGE_BYTES;
	sd->guest_arg0 = g_fdt_pa;
	sd->guest_arg1 = (1ULL << 63) | 0xe11ULL;
	sd->guest_arg2 = va;
	sd->guest_arg3 = base_pa;
	sd->guest_arg4 = base_pa + IMG_OFF;
	/*
	 * stage=1 asks early_map_kernel() to emit its hc_va(0,1) and
	 * hc_va(0,2) diagnostics; stage=3 would suppress the final 0x46
	 * callback that seals the boot-time table switch service.
	 */
	sd->guest_arg5 = 1;
	sd->guest_vbar = va + 0x800;

	if (g_img_end - g_text > image_size)
		image_size = g_img_end - g_text;
	table_pool_next = base_pa + TBL_OFF;
	table_pool_end = table_pool_next + TABLE_PAGES * PAGE_BYTES;
	guest_ttbr = alloc_table_page();
	if (!guest_ttbr)
		return -ENOMEM;
	memset(lin_pa(lin, base_pa, guest_ttbr), 0, PAGE_BYTES);

	rc = map_blocks(lin, base_pa, guest_ttbr, KIMAGE_VADDR_39,
			base_pa + IMG_OFF, (image_size + BLK_2M - 1) & ~(BLK_2M - 1));
	if (!rc)
		rc = map_pages_rw(lin, base_pa, guest_ttbr, FDT_VA,
				  g_fdt_pa, (g_fdt_size + PAGE_BYTES - 1) >> PAGE_SHIFT);
	if (!rc)
		rc = map_pages_exec(lin, base_pa, guest_ttbr, va, base_pa, 4);
	if (rc)
		return rc;

	sd->guest_ttbr = guest_ttbr;
	sd->guest_entry = g_hosted;

	fn_dcache_clean(va, va + 4 * PAGE_BYTES);
	fn_icache_inval(va, va + 4 * PAGE_BYTES);

	if (dry) {
		dump_pte(lin, base_pa, guest_ttbr, KIMAGE_VADDR_39);
		dump_pte(lin, base_pa, guest_ttbr, FDT_VA);
		dump_pte(lin, base_pa, guest_ttbr, va);
		return hosted_should_stop() ? -ECANCELED : 0;
	}

	if (hosted_should_stop())
		return -ECANCELED;
	/* Linux overwrites its initialized data and page tables in place. */
	g_image_consumed = true;
	g_linux_active = 1;
	g_test_linux_running = 1;
	((void (*)(u64, u64))(void *)(va + enter_off))(guest_ttbr, sd->guest_entry);
	g_test_linux_running = 0;
	g_linux_active = 0;
	return guest_return_status(sd, false);
}

/*
 * ctl0 runs under KernelPatch's RCU read lock. It only submits work, requests
 * cancellation or takes a snapshot. A single worker owns all guest memory,
 * even for dry runs. Only IDLE has bit zero set, so it doubles as the wait bit.
 * Release/acquire on phase publishes the request and then the complete result.
 */
enum guest_op { OP_NONE, OP_DRY, OP_RUN, OP_LINUX_DRY, OP_LINUX_RUN };
enum guest_phase { QUEUED = 0, IDLE = 1, RUNNING = 2, STOPPING = 4 };
static unsigned long g_phase = IDLE;
static enum guest_op g_op;
static bool g_ctl_busy, g_closing;
static void *g_guest_task;
static const unsigned long *g_per_cpu_offset;

struct wait_bit_key;
typedef int wait_action_t(struct wait_bit_key *key, int mode);
static int (*fn_wait_on_bit)(void *word, int bit, wait_action_t *action, unsigned int mode);
static void (*fn_schedule)(void);
static void (*fn_kthread_bind)(void *task, unsigned int cpu);
static bool (*fn_kthread_should_stop)(void);
static int (*fn_kthread_stop)(void *task);
static void (*fn_migrate_disable)(void);
static void (*fn_migrate_enable)(void);
static void (*fn_synchronize_rcu)(void);
static long (*fn_copy_to_user_nofault)(void __user *, const void *, size_t);

static const char *op_name(enum guest_op op)
{
	switch (op) {
	case OP_DRY:       return "dry";
	case OP_RUN:       return "run";
	case OP_LINUX_DRY: return "linux-dry";
	case OP_LINUX_RUN: return "linux-run";
	default:           return "none";
	}
}

/* Only called from the guest kthread with host current restored. */
static bool hosted_should_stop(void)
{
	return __atomic_load_n(&g_closing, __ATOMIC_ACQUIRE) ||
	       __atomic_load_n(&g_phase, __ATOMIC_ACQUIRE) == STOPPING ||
	       fn_kthread_should_stop();
}

/* prepare_to_wait has already set the task state. kthread_stop wakes the
 * task without clearing the wait bit, so check its flag before every sleep. */
static int guest_wait(struct wait_bit_key *key, int mode)
{
	(void)key;
	(void)mode;
	if (fn_kthread_should_stop())
		return -EINTR;
	fn_schedule();
	return 0;
}

static int run_request(void)
{
	u64 offset;
	int rc;

	asm volatile("mrs %0, tpidr_el1" : "=r"(offset));
	if (offset != g_per_cpu_offset[0])
		return -ENODEV;
	rc = check_host_layout();
	if (rc)
		return rc;
	if (hosted_should_stop())
		return -ECANCELED;
	if (g_op == OP_LINUX_DRY || g_op == OP_LINUX_RUN)
		return gtest_linux(g_op == OP_LINUX_DRY);
	return gtest_run(g_op == OP_DRY);
}

static int gtest_guest_thread(void *arg)
{
	(void)arg;
	while (!fn_kthread_should_stop()) {
		unsigned long expected = QUEUED;
		int rc = -ECANCELED;

		fn_wait_on_bit(&g_phase, 0, guest_wait, 1 /* TASK_INTERRUPTIBLE */);
		if (fn_kthread_should_stop())
			break;
		/* A stop may have won while the request was queued. */
		if (__atomic_compare_exchange_n(&g_phase, &expected, RUNNING,
						false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
			g_result.reason = GUEST_EXIT_NONE;
			g_result.arg0 = 0;
			/* Keep the host CPU fixed even across a sleeping hostcall. */
			fn_migrate_disable();
			rc = run_request();
			fn_migrate_enable();
		} else if (expected == STOPPING) {
			g_result.reason = GUEST_EXIT_STOPPED;
			g_result.arg0 = 0;
		} else {
			continue;
		}
		if (rc == -ECANCELED && g_result.reason == GUEST_EXIT_NONE)
			g_result.reason = GUEST_EXIT_STOPPED;
		g_result.rc = rc;
		pr_info("gtest: op=%s rc=%d exit=%s arg0=%#llx consumed=%d\n",
			op_name(g_op), rc, guest_exit_name(g_result.reason),
			g_result.arg0, g_image_consumed);
		if (rc && g_result.reason != GUEST_EXIT_STOPPED &&
		    g_result.reason != GUEST_EXIT_NONE)
			hosted_ledger_dump(24);
		__atomic_store_n(&g_phase, IDLE, __ATOMIC_RELEASE);
	}
	return 0;
}

static int gtest_guest_park(void)
{
	void *task = fn_kthread_create(gtest_guest_thread, NULL, -1, "%s",
				       "kpm-gtest-guest");

	if (!task)
		return -ENOMEM;
	if ((unsigned long)task >= (unsigned long)-4095)
		return (long)task;
	fn_kthread_bind(task, 0);
	g_guest_task = task;
	fn_wake_up_process(task);
	return 0;
}

static int setup_stub(struct blk_info *bi)
{
	struct page *pg[4];
	void *map;
	u64 blob_size = switch_blob_end - switch_blob_start;
	u64 vec_size = vec_blob_end - vec_blob_start;
	int i;

	if (blob_size > 0x800 || vec_size != 0x800)
		return -EINVAL;

	for (i = 0; i < 4; i++) {
		pg[i] = fn_pfn_to_online_page((bi->pa >> PAGE_SHIFT) + i);
		if (!pg[i])
			return -ENODEV;
	}

	map = fn_vmap(pg, 4, 6 /* VM_ALLOC | VM_MAP */, PAGE_ATTR | PTE_PXN);
	if (!map)
		return -ENOMEM;
	/* Only the switch page executes through the host mapping. */
	if (fn_set_memory_x((u64)map, 1)) {
		fn_vunmap(map);
		return -EIO;
	}

	memcpy(map, switch_blob_start, blob_size);
	memset((char *)map + blob_size, 0, PAGE_BYTES - blob_size);

	{
		u64 vec_off = 0x800;
		u64 i, call_va = (u64)map + (u64)(switch_guest_call - switch_blob_start);

		memcpy((char *)map + vec_off, vec_blob_start, vec_size);
		for (i = 0; i < 16; i++)
			*(u64 *)((char *)map + vec_off + i * 0x80 + 24) = call_va;
	}
	g_stub_va = (u64)map;
	return 0;
}


static u32 fdt_get_be32(const u8 *p)
{
	return ((u32)p[0] << 24) | ((u32)p[1] << 16) |
	       ((u32)p[2] << 8) | (u32)p[3];
}

static void fdt_put_be32(u8 *p, u32 v)
{
	p[0] = v >> 24;
	p[1] = v >> 16;
	p[2] = v >> 8;
	p[3] = v;
}

static u32 fdt_align4(u32 v)
{
	return (v + 3) & ~3U;
}

/*
 * 把 /memory@.../reg 改成实际的 guest RAM 区间。
 * 根节点 #address-cells=2、#size-cells=2，所以 reg 必须是 4 个 cell（16 字节）。
 * FDT 全部大端。
 */
static int fdt_patch_memory(void *fdt, u64 fdt_size, u64 base, u64 ram)
{
	u8 *p = fdt;
	u32 totalsize, off_struct, off_strings, size_struct, size_strings;
	u32 off, end;
	int depth = 0, mem_depth = -1, found = 0;

	if (fdt_size < 40 || fdt_get_be32(p) != 0xd00dfeed)
		return -EINVAL;
	totalsize = fdt_get_be32(p + 4);
	off_struct = fdt_get_be32(p + 8);
	off_strings = fdt_get_be32(p + 12);
	size_strings = fdt_get_be32(p + 32);
	size_struct = fdt_get_be32(p + 36);
	if (totalsize > fdt_size ||
	    off_struct + size_struct > totalsize ||
	    off_strings + size_strings > totalsize)
		return -EINVAL;

	off = off_struct;
	end = off_struct + size_struct;
	while (off + 4 <= end) {
		u32 tok = fdt_get_be32(p + off);

		off += 4;
		if (tok == 1) {			/* FDT_BEGIN_NODE */
			const char *name = (const char *)(p + off);
			u32 nlen = 0;

			while (off + nlen < end && p[off + nlen])
				nlen++;
			if (off + nlen + 1 > end)
				return -EINVAL;
			depth++;
			if (mem_depth < 0 && nlen >= 6 &&
			    !strncmp(name, "memory", 6))
				mem_depth = depth;
			off += fdt_align4(nlen + 1);
		} else if (tok == 2) {		/* FDT_END_NODE */
			if (mem_depth == depth)
				mem_depth = -1;
			depth--;
		} else if (tok == 3) {		/* FDT_PROP */
			u32 len, nameoff;
			const char *pname;

			if (off + 8 > end)
				return -EINVAL;
			len = fdt_get_be32(p + off);
			nameoff = fdt_get_be32(p + off + 4);
			if (off_strings + nameoff >= totalsize)
				return -EINVAL;
			pname = (const char *)(p + off_strings + nameoff);
			if (mem_depth == depth && !strcmp(pname, "reg")) {
				u8 *val = p + off + 8;

				if (len != 16 || off + 8 + len > end)
					return -EINVAL;
				fdt_put_be32(val, base >> 32);
				fdt_put_be32(val + 4, base);
				fdt_put_be32(val + 8, ram >> 32);
				fdt_put_be32(val + 12, ram);
				found = 1;
			}
			off += 8 + fdt_align4(len);
		} else if (tok == 4) {		/* FDT_NOP */
			continue;
		} else if (tok == 9) {		/* FDT_END */
			break;
		} else {
			return -EINVAL;
		}
		if (off > end)
			return -EINVAL;
	}
	return found ? 0 : -ENOENT;
}

static long gtest_init(const char *args, const char *event, void *reserved)
{
	struct blk_info bi;
	u64 lin;
	const char *map;
	int rc;

	(void)event;
	(void)reserved;
	(void)args;

	rc = check_host_layout();
	if (rc) {
		pr_err("gtest: incompatible host EL or translation regime\n");
		return rc;
	}

	/* No hostcall can arrive before the module is loaded, so this is the
	 * first and only place the ledger needs resetting. */
	hosted_ledger_reset();

	fn_pfn_to_online_page = (typeof(fn_pfn_to_online_page))sym("pfn_to_online_page");
	fn_vmap = (vmap_t)sym("vmap");
	fn_vunmap = (vunmap_t)sym("vunmap");
	fn_set_memory_x = (set_memory_x_t)sym("set_memory_x");
	fn_dcache_clean = (cache_op_t)sym("dcache_clean_pou");
	fn_icache_inval = (cache_op_t)sym("icache_inval_pou");
	var_memstart = (uint64_t *)sym("memstart_addr");
	fn_filp_open = (filp_open_t)sym("filp_open");
	fn_kernel_read = (kernel_read_t)sym("kernel_read");
	fn_filp_close = (filp_close_t)sym("filp_close");
	g_per_cpu_offset = (const unsigned long *)sym("__per_cpu_offset");
	fn_kthread_create = (kthread_create_t)sym("kthread_create_on_node");
	fn_kthread_bind = (typeof(fn_kthread_bind))sym("kthread_bind");
	fn_kthread_stop = (typeof(fn_kthread_stop))sym("kthread_stop");
	fn_kthread_should_stop = (typeof(fn_kthread_should_stop))sym("kthread_should_stop");
	fn_wait_on_bit = (typeof(fn_wait_on_bit))sym("out_of_line_wait_on_bit");
	fn_schedule = (typeof(fn_schedule))sym("schedule");
	fn_migrate_disable = (typeof(fn_migrate_disable))sym("migrate_disable");
	fn_migrate_enable = (typeof(fn_migrate_enable))sym("migrate_enable");
	fn_synchronize_rcu = (typeof(fn_synchronize_rcu))sym("synchronize_rcu");
	fn_copy_to_user_nofault = (typeof(fn_copy_to_user_nofault))sym("copy_to_user_nofault");
	fn_wake_up_process = (wake_up_process_t)sym("wake_up_process");
	fn_msleep = (void (*)(unsigned int))sym("msleep");
	hosted_clock_init();
	if (!fn_msleep || !counter_hz || counter_hz > 0xffffffffULL)
		return -ENODEV;
	if (!g_per_cpu_offset || !fn_kthread_create || !fn_kthread_bind || !fn_kthread_stop ||
	    !fn_kthread_should_stop || !fn_wake_up_process || !fn_wait_on_bit ||
	    !fn_schedule || !fn_migrate_disable || !fn_migrate_enable ||
	    !fn_synchronize_rcu || !fn_copy_to_user_nofault) {
		pr_err("gtest: missing worker or control symbols\n");
		return -ENOENT;
	}

	/* 任何一个为空都会在下面变成 NULL 调用，直接 panic */
	if (!fn_pfn_to_online_page || !fn_vmap || !fn_vunmap || !fn_set_memory_x ||
	    !fn_dcache_clean || !fn_icache_inval) {
		pr_err("gtest: missing cache/vmap symbols\n");
		return -ENOENT;
	}
	if (!fn_filp_open || !fn_kernel_read || !fn_filp_close) {
		pr_err("gtest: missing file symbols\n");
		return -ENOENT;
	}

	rc = read_blk(&bi);
	if (rc)
		return rc;
	g_linux_size = bi.pages << PAGE_SHIFT;
	if (g_linux_size < RAM_OFF + GUEST_RAM_MIN ||
	    g_linux_size < TBL_OFF + TABLE_PAGES * PAGE_BYTES)
		return -ENOSPC;
	if ((bi.pa + IMG_OFF) & (BLK_2M - 1))
		return -EINVAL;
	g_linux_base = bi.pa;
	lin = (0ULL - (1ULL << HOST_VA_BITS)) + (bi.pa - *var_memstart);
	g_linux_lin = lin;
	g_fdt_pa = bi.pa + FDT_OFF;

	/* File I/O and mapping are confined to init. */
	rc = read_into("/sdcard/Download/DSH-Go/guest/Image",
		       lin + IMG_OFF, MAP_OFF - IMG_OFF, &g_img_size);
	if (rc) {
		pr_err("gtest: image read failed rc=%d\n", rc);
		return rc;
	}
	rc = read_into("/sdcard/Download/DSH-Go/guest/guest.dtb",
		       lin + FDT_OFF, IMG_OFF - FDT_OFF, &g_fdt_size);
	if (rc) {
		pr_err("gtest: dtb read failed rc=%d\n", rc);
		return rc;
	}
	rc = fdt_patch_memory((void *)(lin + FDT_OFF), g_fdt_size,
			      bi.pa + RAM_OFF, g_linux_size - RAM_OFF);
	if (rc) {
		pr_err("gtest: dtb memory patch failed rc=%d\n", rc);
		return rc;
	}
	rc = read_into("/sdcard/Download/DSH-Go/guest/System.map",
		       lin + MAP_OFF, TBL_OFF - MAP_OFF, &g_map_size);
	if (rc) {
		pr_err("gtest: map read failed rc=%d\n", rc);
		return rc;
	}
	map = (const char *)(lin + MAP_OFF);
	if (find_sym(map, g_map_size, "_text", &g_text) ||
	    find_sym(map, g_map_size, "_end", &g_img_end) ||
	    find_sym(map, g_map_size, "__hosted_entry", &g_hosted) ||
	    find_sym(map, g_map_size, "swapper_pg_dir", &g_swapper_va)) {
		pr_err("gtest: incomplete System.map\n");
		return -ENODATA;
	}
	/* Reject mismatched arm64 headers before creating an executable mapping. */
	if (g_img_size < 64 || *(u32 *)(lin + IMG_OFF + 56) != 0x644d5241 ||
	    *(u64 *)(lin + IMG_OFF + 8) != 0 ||
	    (*(u64 *)(lin + IMG_OFF + 24) & 7) != 2 ||
	    *(u64 *)(lin + IMG_OFF + 16) != g_img_end - g_text ||
	    g_text != KIMAGE_VADDR_39 || g_img_end <= g_text ||
	    g_img_end - g_text > MAP_OFF - IMG_OFF || (g_hosted & 3) ||
	    g_hosted < g_text || g_hosted - g_text > g_img_size - 4 ||
	    g_swapper_va < g_text || (g_swapper_va & (PAGE_BYTES - 1)) ||
	    g_swapper_va > g_img_end - PAGE_BYTES) {
		pr_err("gtest: invalid guest image layout\n");
		return -EINVAL;
	}
	g_swapper_pa = bi.pa + IMG_OFF + (g_swapper_va - g_text);
	rc = setup_stub(&bi);
	if (rc)
		return rc;
	fn_dcache_clean(lin + IMG_OFF, lin + IMG_OFF + g_img_size);
	fn_icache_inval(lin + IMG_OFF, lin + IMG_OFF + g_img_size);
	fn_dcache_clean(lin + FDT_OFF, lin + FDT_OFF + g_fdt_size);
	fn_icache_inval(lin + FDT_OFF, lin + FDT_OFF + g_fdt_size);
	/* KernelPatch also invokes exit on a failing init. It owns cleanup. */
	rc = gtest_guest_park();
	if (rc)
		pr_err("gtest: worker creation failed rc=%d\n", rc);
	return rc;
}

static long guest_status(unsigned long phase, char __user *out_msg, int outlen)
{
	char buf[224];
	u64 progress = __atomic_load_n(&g_progress, __ATOMIC_RELAXED);
	u64 calls = hosted_ledger_calls();
	int n;

	if (phase == IDLE && g_op != OP_NONE) {
		n = snprintf(buf, sizeof(buf),
			     "state=done op=%s rc=%d exit=%s arg0=%#llx consumed=%d progress=%#llx calls=%llu\n",
			     op_name(g_op), g_result.rc, guest_exit_name(g_result.reason),
			     g_result.arg0, g_image_consumed, progress, calls);
	} else {
		const char *state = phase == QUEUED ? "queued" :
			phase == RUNNING ? "running" : phase == STOPPING ? "stopping" : "idle";

		n = snprintf(buf, sizeof(buf), "state=%s op=%s progress=%#llx calls=%llu\n",
			     state, op_name(g_op), progress, calls);
	}
	if (n < 0 || n >= (int)sizeof(buf))
		return -EOVERFLOW;
	pr_info("gtest: %s", buf);
	if (!out_msg || outlen == 0)
		return 0;
	if (outlen <= n)
		return -ENOSPC;
	return fn_copy_to_user_nofault(out_msg, buf, n + 1);
}

static long guest_control(const char *cmd, char __user *out_msg, int outlen)
{
	unsigned long phase = __atomic_load_n(&g_phase, __ATOMIC_ACQUIRE);
	enum guest_op op;

	if (!cmd || outlen < 0)
		return -EINVAL;
	if (!strcmp(cmd, "status") || !strcmp(cmd, "linux status"))
		return guest_status(phase, out_msg, outlen);
	if (!strcmp(cmd, "stop") || !strcmp(cmd, "linux stop")) {
		/* The only competing transitions are QUEUED -> RUNNING -> IDLE. */
		while (phase == QUEUED || phase == RUNNING) {
			if (__atomic_compare_exchange_n(&g_phase, &phase, STOPPING,
					false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
				return 0;
		}
		return phase == STOPPING ? 0 : -EALREADY;
	}
	if (!strcmp(cmd, "dry"))
		op = OP_DRY;
	else if (!strcmp(cmd, "run"))
		op = OP_RUN;
	else if (!strcmp(cmd, "linux") || !strcmp(cmd, "linux dry"))
		op = OP_LINUX_DRY;
	else if (!strcmp(cmd, "linux run"))
		op = OP_LINUX_RUN;
	else
		return -EINVAL;
	if (phase != IDLE)
		return -EBUSY;
	if (g_image_consumed)
		return -EALREADY;
	__atomic_store_n(&g_progress, 0, __ATOMIC_RELAXED);
	g_op = op;
	__atomic_store_n(&g_phase, QUEUED, __ATOMIC_RELEASE);
	/* Wake our sole waiter. The wake pairs with prepare_to_wait's barrier. */
	fn_wake_up_process(g_guest_task);
	return 0;
}

static long gtest_ctl0(const char *ctl_args, char *__user out_msg, int outlen)
{
	long rc;

	if (__atomic_exchange_n(&g_ctl_busy, true, __ATOMIC_ACQUIRE))
		return -EBUSY;
	if (__atomic_load_n(&g_closing, __ATOMIC_ACQUIRE))
		rc = -ESHUTDOWN;
	else
		rc = guest_control(ctl_args, out_msg, outlen);
	__atomic_store_n(&g_ctl_busy, false, __ATOMIC_RELEASE);
	return rc;
}

static long gtest_exit(void *reserved)
{
	(void)reserved;
	__atomic_store_n(&g_closing, true, __ATOMIC_RELEASE);
	if (g_guest_task) {
		/* KernelPatch unlinks first, drops RCU and calls exit before it
		 * drains readers. Wait here for ctl0 callers holding the task.
		 * A timeout cannot make unloading live worker code safe. */
		fn_synchronize_rcu();
		fn_kthread_stop(g_guest_task);
		g_guest_task = NULL;
	}
	if (g_stub_va) {
		fn_vunmap((void *)g_stub_va);
		g_stub_va = 0;
	}
	/* kpm-grabmem owns the backing block throughout this KPM's lifetime. */
	return 0;
}

KPM_INIT(gtest_init);
KPM_CTL0(gtest_ctl0);
KPM_EXIT(gtest_exit);
