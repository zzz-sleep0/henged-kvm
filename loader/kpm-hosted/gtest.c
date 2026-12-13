// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * kpm-gtest v0.3 - 最小世界切换测试。
 *
 * 只用开机模块 kpm-grabmem 发布的那块内存（kstorage gid=2 did=1）：
 *   页0     共享页（切换桩 + 状态）
 *   页1     guest 代码
 *   页2/3   guest 栈
 *   页4..   页表
 *
 * ctl0 "run"：建 guest 页表 -> 切 TTBR1 -> 跑 guest -> guest 回调打印 -> 退出。
 * 全程关中断，guest 很短；不处理异常，出错就是 panic。
 */
#include <compiler.h>
#include <kpmodule.h>
#include <linux/printk.h>
#include <linux/string.h>
#include <linux/kernel.h>
#include <linux/errno.h>
#include <common.h>
#include <kputils.h>
#include <kallsyms.h>
#include <kstorage.h>

#include "../../abi/hosted-abi.h"
#include "ledger.h"

KPM_NAME("kpm-gtest");
KPM_VERSION("0.3.0");
KPM_LICENSE("GPL v2");
KPM_AUTHOR("dsh");
KPM_DESCRIPTION("manual test: minimal TTBR world switch");

#define PAGE_SHIFT		12
#define PAGE_BYTES		(1UL << PAGE_SHIFT)
#define VABITS_FALLBACK		39
#define STRUCT_PAGE_BYTES	64
#define BLK_MAGIC		0x475241424D454D31ULL
#define FDT_VA			0xFFFFFFC100000000ULL

#define PTE_TYPE_PAGE		0x3ULL
#define PTE_SH			(0x3ULL << 8)
#define PTE_AF			(1ULL << 10)
#define PTE_DBM			(1ULL << 51)
#define PTE_PXN			(1ULL << 53)
#define PTE_UXN			(1ULL << 54)
#define PAGE_ATTR		(PTE_TYPE_PAGE | PTE_SH | PTE_AF | PTE_DBM | PTE_UXN)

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
	uint64_t guest_sp_el0_save;
	uint64_t in_probe;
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
};

#define GUEST_TTBR_ACK	0x47545442ULL

/* Keep in lockstep with the .equ block at the top of switch.S. */
_Static_assert(__builtin_offsetof(struct sdata, handler) == 88, "sdata handler");
_Static_assert(__builtin_offsetof(struct sdata, guest_arg5) == 144, "sdata arg5");
_Static_assert(__builtin_offsetof(struct sdata, host_x18) == 176, "sdata x18");
_Static_assert(__builtin_offsetof(struct sdata, guest_tpidr1) == 232, "sdata tpidr1");
_Static_assert(__builtin_offsetof(struct sdata, arg1) == 280, "sdata arg1");
_Static_assert(__builtin_offsetof(struct sdata, arg2) == 288, "sdata arg2");
_Static_assert(__builtin_offsetof(struct sdata, guest_sp_el0_save) == 296,
	       "sdata sp_el0 save");
_Static_assert(__builtin_offsetof(struct sdata, in_probe) == 304,
	       "sdata in_probe");
_Static_assert(sizeof(struct sdata) == 312, "sdata size");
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
static int			g_idle_calls;
static int			g_yield_calls;
static int			g_irq_set_calls;
static void			(*fn_msleep)(unsigned int msecs);

/*
 * Give the host CPU a bounded window, then come back to the guest.
 *
 * This runs inside host_handler, which switch_guest_call invoked with SP set
 * to HOST_SP: the kthread's own task stack, not guest memory.  So the sleep
 * below is an ordinary kernel-thread sleep.  gtest_guest_park() pins the
 * thread to one CPU, so it resumes on the CPU whose TTBR1/VBAR switch.S saved
 * at entry; without that pin the guest would resume on someone else's tables.
 *
 * Interrupts are masked for the whole guest run by design (0007 routes IRQ
 * enable/disable through the loader), so they are unmasked only across this
 * sleep and restored immediately: that window is the only chance the host has
 * to take interrupts while a hosted guest is live.
 *
 * msleep() rather than schedule_hrtimeout_range(): the latter is a static
 * inline over __schedule_hrtimeout_range and has no symbol for
 * kallsyms_lookup_name to resolve.  msleep is a real exported function, and a
 * 1 ms granularity is well inside the useful range for a booting guest.
 */
static void hosted_idle_host(u64 max_ns)
{
	unsigned int ms;

	if (!fn_msleep)
		return;
	if (!max_ns || max_ns > 20000000ULL)
		max_ns = 20000000ULL;		/* cap a single yield at 20 ms */
	ms = (unsigned int)(max_ns / 1000000ULL);
	if (ms == 0)
		ms = 1;				/* always yield at least a tick */

	asm volatile("msr daifclr, #0xf" ::: "memory");
	fn_msleep(ms);
	asm volatile("msr daifset, #0xf" ::: "memory");
}
/*
 * The guest thread must stay on one host CPU.  switch.S saves TTBR1/VBAR/
 * TPIDR once, at entry, and every hostcall restores exactly those values: if
 * the kthread is migrated mid-run the guest's assumptions about which CPU's
 * page tables and vectors are live stop being true.  pinning is also what lets
 * an idle hostcall sleep without the guest resuming somewhere else.
 */
static int			(*fn_kthread_bind)(void *task, unsigned int cpu);
static int			g_guest_cpu = 0;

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

/*
 * The kernel VA layout is build-time selected (CONFIG_ARM64_VA_BITS) but
 * 52-bit kernels fall back to 48-bit on older CPUs, so read vabits_actual
 * instead of assuming 39 bits.
 */
static u64 kernel_vabits(void)
{
	static u64 cached;
	u64 *pv;

	if (cached)
		return cached;
	pv = (u64 *)sym("vabits_actual");
	cached = pv ? *pv : VABITS_FALLBACK;
	if (cached < 36 || cached > 52) {
		pr_warn("gtest: bad vabits_actual=%llu, using %d\n",
			cached, VABITS_FALLBACK);
		cached = VABITS_FALLBACK;
	}
	return cached;
}

static u64 page_offset(void)
{
	return 0ULL - (1ULL << kernel_vabits());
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
	range = 1ULL << (kernel_vabits() - 1);	/* linear map spans 2^(bits-1) */
	if (bi->pa + size < bi->pa ||
	    bi->pa < *var_memstart ||
	    bi->pa + size > *var_memstart + range) {
		pr_warn("gtest: block pa=%#llx size=%#llx outside linear map\n",
			bi->pa, size);
		return -ENODATA;
	}
	return 0;
}

/*
 * 两套调用约定共用这个 handler：
 *   call id 0     guest 内核的 stage 回调（early_map_kernel 的 hc_va(0, stage)），
 *                 必须返回 guest 继续启动；
 *   call id 1     自检的 ping（arg=0x4243 或 0x45）；
 *   call id 0xffff 自检要求退出，设置 exit_flag 后不再回 guest。
 */
static void linux_fdt_fixup(void);
static int linux_select_ttbr(struct sdata *sd);

/* Hostcall trace, printed from the panic notifier: the only log that
 * survives a watchdog panic is the panic dump itself, so the trace goes there. */
#define GUEST_TRACE_MAX 64
static u64 g_trace[GUEST_TRACE_MAX][2];
static int g_trace_count;
static void gtest_trace(u64 call, u64 arg)
{
	int i = g_trace_count;

	if (i < GUEST_TRACE_MAX) {
		g_trace[i][0] = call;
		g_trace[i][1] = arg;
		g_trace_count = i + 1;
	} else {
		for (i = 1; i < GUEST_TRACE_MAX; i++)
			g_trace[i - 1][0] = g_trace[i][0],
			g_trace[i - 1][1] = g_trace[i][1];
		g_trace[GUEST_TRACE_MAX - 1][0] = call;
		g_trace[GUEST_TRACE_MAX - 1][1] = arg;
	}
}

typedef int (*notifier_register_t)(void *head, void *nb);
static notifier_register_t fn_notifier_register;
static void *p_panic_notifier_list;
static int gtest_panic_notify(void *nb, unsigned long val, void *v)
{
	int i;

	(void)nb; (void)val; (void)v;
	pr_emerg("gtest: PANIC trace (%d hostcalls)\n", g_trace_count);
	hosted_ledger_dump(24);
	for (i = 0; i < g_trace_count; i++)
		pr_emerg("gtest: trace[%d] call=%llu arg=%#llx\n",
			 i, g_trace[i][0], g_trace[i][1]);
	return 0;
}
struct gtest_nb {
	int (*notifier_call)(void *nb, unsigned long val, void *v);
	struct gtest_nb *next;
	int priority;
};
static struct gtest_nb g_panic_nb;

/*
 * Decode the reason a guest passed to HOSTED_CALL_FAIL.  The guest cannot
 * print for itself before console_init(), so this name is the only thing that
 * tells a reader of the ledger what happened.
 */
static const char *guest_fail_reason(u64 reason)
{
	switch (reason) {
	case 1:  return "reboot";
	case 2:  return "poweroff";
	case 3:  return "panic with console";
	case 4:  return "fault unwinding";
	case 5:  return "panic before console";
	default: return "unknown";
	}
}

static void host_handler(struct sdata *sd)
{
	gtest_trace(sd->call_id, sd->arg0);
	switch (sd->call_id) {
	case 0:
		pr_info("gtest: hostcall stage=%#llx\n", sd->arg0);
		if (sd->arg0 == 0x46)
			linux_fdt_fixup();
		sd->retval = 0;
		break;
	case 1:
		pr_info("gtest: guest ping arg=%#llx\n", sd->arg0);
		if (!g_linux_active && sd->arg0 == 0x4243)
			g_selftest_ping_seen = 1;
		sd->retval = 0x600d;
		break;
	case 2:
		pr_info("gtest: guest fault esr=%#llx far=%#llx elr=%#llx lr=%#llx\n",
			sd->guest_esr, sd->guest_far, sd->guest_elr,
			sd->guest_lr);
		sd->retval = 0;
		sd->exit_reason = GUEST_EXIT_FAULT;
		sd->exit_flag = 1;
		break;
	case 3:
		if (linux_select_ttbr(sd)) {
			pr_err("gtest: rejecting guest TTBR root=%#llx\n", sd->arg0);
			sd->retval = 0;
			sd->exit_reason = GUEST_EXIT_REJECTED;
			sd->exit_flag = 1;
		} else {
			sd->retval = GUEST_TTBR_ACK;
		}
		break;
	case 4:
		if (g_idle_calls < 8) {
			pr_info("gtest: guest idle max_ns=%llu\n", sd->arg0);
			g_idle_calls++;
		}
		if (g_test_linux_running)
			hosted_idle_host(sd->arg0);
		sd->retval = 0;
		break;
	case 5:
		if (g_yield_calls < 8) {
			pr_info("gtest: guest yield\n");
			g_yield_calls++;
		}
		if (g_test_linux_running)
			hosted_idle_host(0);	/* one tick, then back */
		sd->retval = 0;
		break;
	case 6:
		pr_emerg("gtest: sk=%llu\n", sd->arg0);
		sd->retval = 0;
		break;
	case 0xffff:
		pr_info("gtest: guest exit request\n");
		sd->retval = 0x600d;
		sd->exit_reason = GUEST_EXIT_REQUESTED;
		sd->exit_flag = 1;
		break;
	/*
	 * HOSTED_CALL_IRQ_SET (19)
	 *
	 * The guest no longer touches DAIF.I; "enable interrupts" is this
	 * request.  There is nothing for the host to do: the guest owns no
	 * interrupt controller, and events reach it as hostcalls at its own
	 * yield points.  Record the intent and answer 0 (handled privately),
	 * which is what makes the guest's irqflags.h path quiet instead of
	 * warning on every enable.
	 */
	case 16:
		pr_info("gtest: stage=%#llx\n", sd->arg0);
		sd->retval = 0;
		break;
	case 18:
		/*
		 * HOSTED_CALL_TIME (18).  This loader does not read the host
		 * clock; say so with ENOSYS rather than inventing a value.  The
		 * guest's time_init() now sign-checks the answer and panics with
		 * a clear message instead of running on a fabricated frequency.
		 */
		sd->retval = (u64)HOSTED_ENOSYS;
		break;
	case 19:
		if (g_irq_set_calls < 4) {
			pr_info("gtest: guest irq_set(%llu)\n", sd->arg0);
			g_irq_set_calls++;
		}
		sd->retval = 0;
		break;
	/*
	 * HOSTED_CALL_FAIL (25)
	 *
	 * The guest is dying on purpose: panic() or machine_restart() with no
	 * console to say it on.  Set exit_flag so switch.S returns to the host
	 * world instead of re-entering the guest, which is what keeps a guest
	 * fault from becoming a host watchdog bite.
	 *
	 * The ledger record is written after this switch, below, so the reason
	 * is on record before control leaves.  Control does not go back to the
	 * guest: hosted_fail() never returns, and switch.S takes exit_flag.
	 */
	case 25:
		pr_emerg("gtest: guest FAILED reason=%llu (%s); guest is stopping\n",
			 sd->arg0, guest_fail_reason(sd->arg0));
		sd->retval = 0;
		sd->exit_reason = GUEST_EXIT_FAILED;
		sd->exit_flag = 1;
		break;
	default:
		pr_info("gtest: guest call id=%llu arg=%#llx\n",
			sd->call_id, sd->arg0);
		sd->retval = (u64)HOSTED_ENOSYS;
		break;
	}

	/*
	 * Every call ends here with exactly one ledger record.  This is the
	 * single audit point: whatever the switch above decided, the ledger
	 * holds what the guest asked for and what it got.
	 */
	hosted_ledger_record(sd->call_id, sd->arg0, sd->arg1, sd->arg2,
			     (s64)sd->retval);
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
 * stage 0x46：guest 的 map_kernel() 已经把 swapper_pg_dir 换上去了，
 * 但 hosted 模式跳过了 map_fdt()，FDT_VA 在最终页表里没有映射。
 * 用块内线性别名把 FDT 页写进 guest 的 swapper_pg_dir。
 */
static void linux_fdt_fixup(void)
{
	u64 attr = PAGE_ATTR | PTE_DBM | PTE_UXN | PTE_PXN;
	u64 n = (g_fdt_size + PAGE_BYTES - 1) >> PAGE_SHIFT;
	u64 i;

	if (!g_linux_active || !g_swapper_pa || !g_fdt_pa || !g_fdt_size)
		return;

	for (i = 0; i < n; i++) {
		if (map_page(g_linux_lin, g_linux_base, g_swapper_pa,
			     FDT_VA + i * PAGE_BYTES,
			     g_fdt_pa + i * PAGE_BYTES, attr)) {
			pr_err("gtest: fdt fixup failed at %#llx\n",
			       FDT_VA + i * PAGE_BYTES);
			return;
		}
	}
	pr_info("gtest: fdt mapped %#llx -> %#llx (%llu page) into swapper_pg_dir\n",
		FDT_VA, g_fdt_pa, n);
	g_linux_active = 0;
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
	sd->guest_ttbr = root;
	pr_info("gtest: verified guest TTBR=%#llx\n", root);
	return 0;
}

static int guest_return_status(const struct sdata *sd, const char *name,
			       char *buf, unsigned long size, int *status)
{
	if (sd->exit_reason == GUEST_EXIT_FAULT) {
		*status = -EFAULT;
		return snprintf(buf, size,
			"%s fault: esr=%#llx far=%#llx elr=%#llx lr=%#llx\n",
			name, sd->guest_esr, sd->guest_far, sd->guest_elr,
			sd->guest_lr);
	}
	if (sd->exit_reason == GUEST_EXIT_REJECTED) {
		*status = -EIO;
		return snprintf(buf, size, "%s failed: rejected TTBR root=%#llx\n",
				name, sd->arg0);
	}
	/*
	 * The guest stopped itself on purpose.  That is not a host fault: report
	 * the reason the guest chose, and keep status distinct from FAULT.
	 */
	if (sd->exit_reason == GUEST_EXIT_FAILED) {
		*status = -ECANCELED;
		return snprintf(buf, size, "%s stopped by guest: reason=%llu (%s)\n",
				name, sd->arg0, guest_fail_reason(sd->arg0));
	}
	*status = -EIO;
	return snprintf(buf, size, "%s failed: exit_reason=%llu exit_flag=%llu\n",
			name, sd->exit_reason, sd->exit_flag);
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

static long gtest_run(char __user *out_msg, int outlen, int dry)
{
	struct blk_info bi;
	struct sdata *sd;
	struct page *pg[4];
	struct page *page0;
	u64 lin, vmbase, base_pa, va, guest_ttbr, code_va, call_va;
	u32 *p;
	u32 *code;
	char buf[192];
	void *map = NULL;
	u64 blob_size, sdata_off, enter_off, call_off, vec_size, vec_off;
	int n, i;

	if (read_blk(&bi) < 0 || !var_memstart) {
		n = snprintf(buf, sizeof(buf), "no block info\n");
		goto out;
	}
	if (!fn_vmap || !fn_vunmap || !fn_set_memory_x ||
	    !fn_dcache_clean || !fn_icache_inval) {
		n = snprintf(buf, sizeof(buf), "missing symbols\n");
		goto out;
	}
	if (bi.pages < 32) {
		n = snprintf(buf, sizeof(buf), "block too small\n");
		goto out;
	}

	base_pa = bi.pa;
	lin = page_offset() + (base_pa - *var_memstart);

	/* struct page for block pages 0..3 */
	vmbase = (0ULL - (1ULL << (kernel_vabits() - 6))) -
		 ((*var_memstart >> PAGE_SHIFT) * STRUCT_PAGE_BYTES);
	page0 = (struct page *)(vmbase + ((base_pa >> PAGE_SHIFT) * STRUCT_PAGE_BYTES));
	for (i = 0; i < 4; i++)
		pg[i] = (struct page *)((char *)page0 + i * STRUCT_PAGE_BYTES);

	map = fn_vmap(pg, 4, 6 /* VM_ALLOC|VM_MAP */, 0x48000000000703ULL);
	if (!map) {
		n = snprintf(buf, sizeof(buf), "vmap failed\n");
		goto out;
	}
	va = (u64)map;
	if (fn_set_memory_x(va, 4)) {
		n = snprintf(buf, sizeof(buf), "set_memory_x failed\n");
		goto out;
	}

	/* 共享页放桩 + 状态 */
	blob_size = (u64)(switch_blob_end - switch_blob_start);
	sdata_off = (u64)(switch_sdata - switch_blob_start);
	enter_off = (u64)(switch_host_enter - switch_blob_start);
	call_off = (u64)(switch_guest_call - switch_blob_start);

	if (blob_size > PAGE_BYTES - 256) {
		n = snprintf(buf, sizeof(buf), "blob too big\n");
		goto out;
	}
	memcpy((void *)va, switch_blob_start, blob_size);
	memset((void *)(va + blob_size), 0, PAGE_BYTES - blob_size);

	/* guest 向量页：放在同一页的 0x800，异常时回调 switch_guest_call */
	vec_off = 0x800;
	vec_size = (u64)(vec_blob_end - vec_blob_start);
	if (vec_off + vec_size > PAGE_BYTES) {
		n = snprintf(buf, sizeof(buf), "vectors too big\n");
		goto out;
	}
	call_va = va + call_off;
	memcpy((char *)va + vec_off, vec_blob_start, vec_size);
	for (i = 0; i < 16; i++)
		*(u64 *)((char *)va + vec_off + i * 0x80 + 24) = call_va;

	sd = (struct sdata *)(va + sdata_off);
	memset(sd, 0, sizeof(*sd));
	sd->handler = (u64)host_handler;
	sd->guest_sp = va + 4 * PAGE_BYTES;
	sd->exit_flag = 0;
	sd->guest_arg0 = 0;
	sd->guest_arg1 = 0;
	sd->guest_arg2 = 0;
	sd->guest_arg3 = 0;
	sd->guest_vbar = va + vec_off;

	/* guest 页表：页4..19 作表池 */
	table_pool_next = base_pa + 4 * PAGE_BYTES;
	table_pool_end = table_pool_next + TABLE_PAGES * PAGE_BYTES;
	guest_ttbr = alloc_table_page();
	if (!guest_ttbr) {
		n = snprintf(buf, sizeof(buf), "no table pages\n");
		goto out;
	}
	memset(lin_pa(lin, base_pa, guest_ttbr), 0, PAGE_BYTES);

	for (i = 0; i < 4; i++) {
		u64 attr = PAGE_ATTR | ((i >= 2) ? PTE_PXN : 0);

		if (map_page(lin, base_pa, guest_ttbr,
			     va + i * PAGE_BYTES, base_pa + i * PAGE_BYTES, attr)) {
				n = snprintf(buf, sizeof(buf), "map failed\n");
			goto out;
		}
	}

	/* guest 代码：调两次 guest_call（1=ping，0xffff=退出） */
	code = (u32 *)(lin + PAGE_BYTES);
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
		n = snprintf(buf, sizeof(buf), "page table self-check failed\n");
		goto out;
	}

	p = code;
	p = emit_movz(p, 0, 1, 0);		/* x0 = 1 */
	p = emit_movz(p, 1, 0x4243, 0);		/* x1 */
	p = emit_movz(p, 9, (u32)call_va & 0xffff, 0);
	p = emit_movk(p, 9, (u32)(call_va >> 16) & 0xffff, 1);
	p = emit_movk(p, 9, (u32)(call_va >> 32) & 0xffff, 2);
	p = emit_movk(p, 9, (u32)(call_va >> 48) & 0xffff, 3);
	*p++ = 0xD63F0120;			/* blr x9 */
	p = emit_movz(p, 0, 0xffff, 0);		/* x0 = 0xffff: exit */
	p = emit_movz(p, 9, (u32)call_va & 0xffff, 0);
	p = emit_movk(p, 9, (u32)(call_va >> 16) & 0xffff, 1);
	p = emit_movk(p, 9, (u32)(call_va >> 32) & 0xffff, 2);
	p = emit_movk(p, 9, (u32)(call_va >> 48) & 0xffff, 3);
	*p++ = 0xD63F0120;			/* blr x9 */
	*p++ = 0x14000000;			/* b . */

	fn_dcache_clean(va, va + 4 * PAGE_BYTES);
	fn_icache_inval(va, va + 4 * PAGE_BYTES);

	pr_info("gtest: switch va=%#llx ttbr=%#llx entry=%#llx call=%#llx dry=%d\n",
		va, guest_ttbr, code_va, call_va, dry);

	if (dry) {
		pr_info("gtest: dry pte stub=%#llx code=%#llx vbar=%#llx\n",
			walk_pte(lin, base_pa, guest_ttbr, va),
			walk_pte(lin, base_pa, guest_ttbr, code_va),
			sd->guest_vbar);
	} else {
		((void (*)(u64, u64))(void *)(va + enter_off))(guest_ttbr, code_va);
		pr_info("gtest: guest returned, exit_flag=%llu\n", sd->exit_flag);
	}

	n = snprintf(buf, sizeof(buf),
		     dry ? "dry ok: tables/code built, not switched\n"
			 : "switch ok: guest call id=1 arg=0x4243, id=0xffff exit\n");
out:
	if (map)
		fn_vunmap(map);
	if (n < 0)
		return n;
	if (n >= outlen)
		n = outlen - 1;
	if (n > 0)
		compat_copy_to_user(out_msg, buf, n);
	return 0;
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

static long read_into(const char *path, u64 dst, u64 max, u64 *out)
{
	struct file *f;
	long long pos = 0;
	long n;
	u64 off = 0;

	if (!fn_filp_open || !fn_kernel_read || !fn_filp_close)
		return -ENOENT;
	f = fn_filp_open(path, 0, 0);
	if (!f || (unsigned long)f >= (unsigned long)-4095)
		return -ENOENT;

	while (off < max) {
		u64 chunk = max - off;

		if (chunk > (4ULL << 20))
			chunk = 4ULL << 20;
		n = fn_kernel_read(f, (void *)(dst + off), chunk, &pos);
		if (n <= 0)
			break;
		off += (u64)n;
	}
	fn_filp_close(f, NULL);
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
		p = le + 1;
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
		if (map_page(lin, base_pa, root_pa, va + i * PAGE_BYTES,
			     pa + i * PAGE_BYTES, attr))
			return -ENOMEM;
	}
	return 0;
}

static int map_pages_exec(u64 lin, u64 base_pa, u64 root_pa, u64 va, u64 pa, int count)
{
	u64 attr = 0x3ULL | PTE_SH | PTE_AF | PTE_DBM | PTE_UXN;
	int i;

	for (i = 0; i < count; i++) {
		if (map_page(lin, base_pa, root_pa, va + i * PAGE_BYTES,
			     pa + i * PAGE_BYTES, attr))
			return -ENOMEM;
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

static long gtest_linux(char __user *out_msg, int outlen, int do_switch)
{
	struct blk_info bi;
	struct sdata *sd;
	u64 lin, base_pa, va, guest_ttbr, image_size;
	u64 hosted = 0, sdata_off, enter_off;
	char buf[192];
	int n;

	if (read_blk(&bi) < 0 || !var_memstart) {
		n = snprintf(buf, sizeof(buf), "no block info\n");
		goto out;
	}
	if (!fn_vmap || !fn_vunmap || !fn_set_memory_x || !fn_dcache_clean ||
	    !fn_icache_inval || !fn_filp_open || !fn_kernel_read || !fn_filp_close) {
		n = snprintf(buf, sizeof(buf), "missing symbols\n");
		goto out;
	}
	if (bi.mb < 160) {
		n = snprintf(buf, sizeof(buf), "block too small (%llu MB)\n", bi.mb);
		goto out;
	}

	base_pa = bi.pa;
	lin = page_offset() + (base_pa - *var_memstart);

	/* map_blocks() installs 2 MB blocks: the image base must be aligned */
	if ((base_pa + IMG_OFF) & (BLK_2M - 1)) {
		n = snprintf(buf, sizeof(buf), "image base not 2 MB aligned\n");
		goto out;
	}
	if (!g_stub_va) {
		n = snprintf(buf, sizeof(buf), "stub not ready\n");
		goto out;
	}
	va = g_stub_va;
	g_fdt_pa = base_pa + FDT_OFF;
	g_linux_size = bi.pages << PAGE_SHIFT;
	g_linux_lin = lin;
	g_linux_base = base_pa;
	g_linux_active = g_swapper_pa ? 1 : 0;
	sdata_off = (u64)(switch_sdata - switch_blob_start);
	enter_off = (u64)(switch_host_enter - switch_blob_start);

	/*
	 * 与 linux64 的 __hosted_entry 对齐：x0=dTB VA, x1=boot_status,
	 * x2=hc_va（页对齐、blr 入口）, x3=hc_pa, x4=镜像 _text 的 PA,
	 * x5=stage（0 = 只回调最后的 0x46）。
	 */
	sd = (struct sdata *)(va + sdata_off);
	memset(sd, 0, sizeof(*sd));
	sd->handler = (u64)host_handler;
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
	 * callback that linux_fdt_fixup() depends on. Use 1 so the early
	 * stages report and the 0x46 fixup still runs.
	 */
	sd->guest_arg5 = 1;
	sd->guest_vbar = va + 0x800;

	image_size = g_img_size;
	if (g_img_end > g_text + image_size)
		image_size = g_img_end - g_text;
	hosted = g_hosted;
	if (!image_size || !hosted) {
		n = snprintf(buf, sizeof(buf), "no image loaded\n");
		goto out;
	}
	table_pool_next = base_pa + TBL_OFF;
	table_pool_end = table_pool_next + TABLE_PAGES * PAGE_BYTES;
	guest_ttbr = alloc_table_page();
	if (!guest_ttbr) {
		n = snprintf(buf, sizeof(buf), "no table pages\n");
		goto out;
	}
	memset(lin_pa(lin, base_pa, guest_ttbr), 0, PAGE_BYTES);

	pr_info("gtest: mapping image %llu MB\n", ((image_size + BLK_2M - 1) & ~(BLK_2M - 1)) >> 20);
	if (map_blocks(lin, base_pa, guest_ttbr, KIMAGE_VADDR_39,
		       base_pa + IMG_OFF, (image_size + BLK_2M - 1) & ~(BLK_2M - 1)) ||
	    map_pages_rw(lin, base_pa, guest_ttbr, FDT_VA,
			 base_pa + FDT_OFF, (g_fdt_size + PAGE_BYTES - 1) >> PAGE_SHIFT) ||
	    map_pages_exec(lin, base_pa, guest_ttbr, va, base_pa, 4)) {
		n = snprintf(buf, sizeof(buf), "mapping failed\n");
		goto out;
	}

	sd->guest_ttbr = guest_ttbr;
	sd->guest_entry = hosted;

	fn_dcache_clean(va, va + 4 * PAGE_BYTES);
	fn_icache_inval(va, va + 4 * PAGE_BYTES);

	if (!do_switch) {
		dump_pte(lin, base_pa, guest_ttbr, KIMAGE_VADDR_39);
		dump_pte(lin, base_pa, guest_ttbr, FDT_VA);
		dump_pte(lin, base_pa, guest_ttbr, va);
		n = snprintf(buf, sizeof(buf), "check done\n");
		goto out;
	}

	pr_info("gtest: linux image=%llu MB image_pa=%#llx entry=%#llx ttbr=%#llx stub=%#llx\n",
		image_size >> 20, base_pa + IMG_OFF, hosted, guest_ttbr, va);

	((void (*)(u64, u64))(void *)(va + enter_off))(guest_ttbr, sd->guest_entry);

	pr_info("gtest: linux guest entry returned\n");

	n = snprintf(buf, sizeof(buf),
		     "linux entry ok: image %llu MB, entry %#llx\n",
		     image_size >> 20, (unsigned long long)hosted);
	pr_info("gtest: %s", buf);
out:
	if (n < 0)
		return n;
	if (n >= outlen)
		n = outlen - 1;
	if (out_msg && n > 0)
		compat_copy_to_user(out_msg, buf, n);
	return 0;
}

/*
 * Guest execution context.
 *
 * Why a parked thread instead of kthread_create in ctl0:
 * KernelPatch calls a module's ctl0 from kp_module_control0() while holding
 * rcu_read_lock().  kthread_create() blocks in wait_for_completion_killable()
 * until kthreadd picks the request up, so creating the thread inside ctl0
 * sleeps inside a host RCU read-side critical section:
 *
 *     Voluntary context switch within RCU read-side critical section!
 *
 * The thread is therefore created once at init (no RCU constraint there) and
 * parks on a request flag.  ctl0 only stores a request and bumps a counter,
 * which never sleeps, so it stays safe under the lock.
 */
#define GUEST_REQ_NONE   0
#define GUEST_REQ_LINUX  1

static void *g_guest_task;
static volatile int g_guest_req;	/* written by ctl0, read by the park */
static volatile int g_guest_done;	/* set by the park when it finishes */

static int gtest_guest_thread(void *arg)
{
	(void)arg;

	for (;;) {
		int req;

		if (g_guest_req == GUEST_REQ_NONE) {
			fn_msleep(100);
			continue;
		}

		req = g_guest_req;
		g_guest_req = GUEST_REQ_NONE;

		if (req == GUEST_REQ_LINUX) {
			g_test_linux_running = 1;
			gtest_linux(NULL, 1, 1);
			g_test_linux_running = 0;
		}
		g_guest_done = req;
	}
	return 0;
}

/* Called once from gtest_init, where sleeping is allowed. */
static long gtest_guest_park(void)
{
	void *task;

	if (!fn_kthread_create || !fn_msleep)
		return -ENOENT;
	if (g_guest_task)
		return 0;

	task = fn_kthread_create(gtest_guest_thread, NULL, -1, "%s",
				 "kpm-gtest-guest");
	if (!task || (unsigned long)task >= (unsigned long)-4095) {
		g_guest_task = NULL;
		return -ENOMEM;
	}
	/*
	 * Pin before the first wake.  kthread_bind() sets the affinity mask and
	 * requires the task to be stopped; it is still fresh here, so this is the
	 * only safe window.  Without it the guest can be rescheduled onto another
	 * CPU after an idle hostcall, and switch.S would then restore page tables
	 * and vectors that belong to the CPU it left.
	 */
	if (fn_kthread_bind) {
		int cpu = g_guest_cpu;

		/*
		 * cpu_online() is a per-CPU mask read, not a symbol that
		 * kallsyms_lookup_name can resolve, so it cannot be probed
		 * here.  CPUs 0..N-1 of an already-booted Android device are
		 * online by the time a module loads; 0 is always safe.
		 */
		if (cpu < 0 || cpu >= 64)
			cpu = 0;
		fn_kthread_bind(task, (unsigned int)cpu);
		pr_info("gtest: guest thread bound to cpu%d\n", cpu);
	} else {
		pr_warn("gtest: kthread_bind unavailable, guest may migrate\n");
	}
	g_guest_task = task;
	fn_wake_up_process(task);
	return 0;
}

/*
 * Request guest execution.  Strictly non-blocking: under KernelPatch this
 * runs inside rcu_read_lock(), so it must not sleep, allocate, or wait.
 */
static long gtest_guest_start(void)
{
	if (!g_guest_task)
		return -ENOENT;
	if (g_guest_req != GUEST_REQ_NONE)
		return -EBUSY;
	g_guest_req = GUEST_REQ_LINUX;
	return 0;
}

static int setup_stub(struct blk_info *bi)
{
	u64 vmbase, base_pa = bi->pa;
	struct page *pg[4], *page0;
	void *map;
	u64 blob_size;
	int i;

	vmbase = (0ULL - (1ULL << (kernel_vabits() - 6))) -
		 ((*var_memstart >> PAGE_SHIFT) * STRUCT_PAGE_BYTES);
	page0 = (struct page *)(vmbase + ((base_pa >> PAGE_SHIFT) * STRUCT_PAGE_BYTES));
	for (i = 0; i < 4; i++)
		pg[i] = (struct page *)((char *)page0 + i * STRUCT_PAGE_BYTES);

	map = fn_vmap(pg, 4, 6, 0x48000000000703ULL);
	if (!map)
		return -ENOMEM;
	if (fn_set_memory_x((u64)map, 4)) {
		fn_vunmap(map);
		return -EIO;
	}

	blob_size = (u64)(switch_blob_end - switch_blob_start);
	memcpy(map, switch_blob_start, blob_size);
	memset((char *)map + blob_size, 0, PAGE_BYTES - blob_size);

	{
		u64 vec_off = 0x800;
		u64 vec_size = (u64)(vec_blob_end - vec_blob_start);
		u64 i, call_va = (u64)map + (u64)(switch_guest_call - switch_blob_start);

		if (vec_off + vec_size > PAGE_BYTES)
			return -EINVAL;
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

	(void)event;
	(void)reserved;
	(void)args;

	/* No hostcall can arrive before the module is loaded, so this is the
	 * first and only place the ledger needs resetting. */
	hosted_ledger_reset();

	fn_vmap = (vmap_t)sym("vmap");
	fn_vunmap = (vunmap_t)sym("vunmap");
	fn_set_memory_x = (set_memory_x_t)sym("set_memory_x");
	fn_dcache_clean = (cache_op_t)sym("dcache_clean_pou");
	fn_icache_inval = (cache_op_t)sym("icache_inval_pou");
	var_memstart = (uint64_t *)sym("memstart_addr");
	fn_filp_open = (filp_open_t)sym("filp_open");
	fn_kernel_read = (kernel_read_t)sym("kernel_read");
	fn_filp_close = (filp_close_t)sym("filp_close");
	fn_kthread_create = (kthread_create_t)sym("kthread_create_on_node");
	fn_kthread_bind = (int (*)(void *, unsigned int))sym("kthread_bind");
	fn_wake_up_process = (wake_up_process_t)sym("wake_up_process");
	fn_msleep = (void (*)(unsigned int))sym("msleep");
	fn_notifier_register = (notifier_register_t)sym("atomic_notifier_chain_register");
	p_panic_notifier_list = (void *)sym("panic_notifier_list");

	/* 任何一个为空都会在下面变成 NULL 调用，直接 panic */
	if (!fn_vmap || !fn_vunmap || !fn_set_memory_x ||
	    !fn_dcache_clean || !fn_icache_inval) {
		pr_err("gtest: missing cache/vmap symbols\n");
		return -ENOENT;
	}
	if (!fn_filp_open || !fn_kernel_read || !fn_filp_close) {
		pr_err("gtest: missing file symbols\n");
		return -ENOENT;
	}

	if (read_blk(&bi) < 0) {
		pr_err("gtest: no block info\n");
		return -ENODATA;
	}
	pr_info("gtest: block pa=%#llx mb=%llu pages=%llu\n",
		bi.pa, bi.mb, bi.pages);

	/*
	 * The image path needs Image + dtb + System.map + page tables inside
	 * the block.  Only touch the block once we know it is large enough;
	 * reading 120 MB into a smaller block is an instant corruption.
	 */
	if (bi.mb < 160 ||
	    bi.pages << PAGE_SHIFT < TBL_OFF + TABLE_PAGES * PAGE_BYTES) {
		pr_warn("gtest: block only %llu MB, image path disabled\n",
			bi.mb);
		return 0;
	}

	/* File I/O must happen here: the ctl0 path holds an RCU read lock. */
	if (var_memstart) {
		u64 lin = page_offset() + (bi.pa - *var_memstart);

		/* Image must stay below System.map at MAP_OFF. */
		if (read_into("/sdcard/Download/DSH-Go/guest/Image",
			      lin + IMG_OFF, MAP_OFF - IMG_OFF, &g_img_size) ||
		    !g_img_size || g_img_size > MAP_OFF - IMG_OFF) {
			pr_err("gtest: image read failed\n");
			return -ENODATA;
		}
		pr_info("gtest: image read %llu bytes\n", g_img_size);

		if (read_into("/sdcard/Download/DSH-Go/guest/guest.dtb",
			      lin + FDT_OFF, 1ULL << 20, &g_fdt_size) ||
		    !g_fdt_size || g_fdt_size > (1ULL << 20)) {
			pr_err("gtest: dtb read failed\n");
			return -ENODATA;
		}
		pr_info("gtest: dtb read %llu bytes\n", g_fdt_size);

		{
			u64 ram_pa = bi.pa + RAM_OFF;
			u64 ram_size = (bi.mb << 20) - RAM_OFF;

			if (ram_size < GUEST_RAM_MIN) {
				pr_err("gtest: only %llu MB left for guest RAM\n",
				       ram_size >> 20);
				return -ENODATA;
			}
			if (fdt_patch_memory((void *)(lin + FDT_OFF),
					     g_fdt_size, ram_pa, ram_size)) {
				pr_err("gtest: dtb memory patch failed\n");
				return -ENODATA;
			}
			pr_info("gtest: guest ram %#llx+%#llx\n",
				ram_pa, ram_size);
		}

		if (read_into("/sdcard/Download/DSH-Go/guest/System.map",
			      lin + MAP_OFF, 24ULL << 20, &g_map_size) ||
		    !g_map_size || g_map_size > (24ULL << 20)) {
			pr_err("gtest: map read failed\n");
			return -ENODATA;
		}
		pr_info("gtest: map read %llu bytes\n", g_map_size);

		if (find_sym((char *)(lin + MAP_OFF), g_map_size, "_end",
			     &g_img_end))
			g_img_end = 0;
		if (find_sym((char *)(lin + MAP_OFF), g_map_size, "_text", &g_text) ||
		    find_sym((char *)(lin + MAP_OFF), g_map_size,
			     "__hosted_entry", &g_hosted)) {
			pr_err("gtest: symbols not found\n");
			return -ENODATA;
		}
		pr_info("gtest: symbols text=%#llx hosted=%#llx\n", g_text, g_hosted);

		if (!find_sym((char *)(lin + MAP_OFF), g_map_size,
			      "swapper_pg_dir", &g_swapper_va) &&
		    g_swapper_va >= g_text) {
			g_swapper_pa = bi.pa + IMG_OFF +
				       (g_swapper_va - g_text);
			pr_info("gtest: swapper_pg_dir %#llx pa=%#llx\n",
				g_swapper_va, g_swapper_pa);
		} else {
			pr_warn("gtest: swapper_pg_dir not found\n");
		}

		if (setup_stub(&bi)) {
			pr_err("gtest: stub setup failed\n");
			return -ENODEV;
		}
		pr_info("gtest: stub va=%#llx\n", g_stub_va);

		/* Guest will execute the image through a different VA alias;
		 * make sure the I-cache sees the bytes we just wrote.
		 */
		fn_dcache_clean(lin + IMG_OFF, lin + IMG_OFF + g_img_size);
		fn_icache_inval(lin + IMG_OFF, lin + IMG_OFF + g_img_size);
		fn_dcache_clean(lin + FDT_OFF, lin + FDT_OFF + g_fdt_size);
		fn_icache_inval(lin + FDT_OFF, lin + FDT_OFF + g_fdt_size);
		pr_info("gtest: image cache sync done\n");
	}
	if (fn_notifier_register && p_panic_notifier_list) {
		g_panic_nb.notifier_call = gtest_panic_notify;
		fn_notifier_register(p_panic_notifier_list, &g_panic_nb);
		pr_info("gtest: panic notifier registered\n");
	} else {
		pr_warn("gtest: panic notifier unavailable\n");
	}

	/*
	 * Create the guest execution context here, not in ctl0: this runs in
	 * module-init context where sleeping is legal, while ctl0 runs under
	 * KernelPatch's rcu_read_lock() and must never sleep.
	 */
	if (gtest_guest_park())
		pr_warn("gtest: guest park thread unavailable\n");
	else
		pr_info("gtest: guest park thread ready\n");

	return 0;
}

static long gtest_ctl0(const char *ctl_args, char *__user out_msg, int outlen)
{
	/*
	 * 只有显式 "run" 才会切 TTBR；默认走 dry，避免一条手滑的 ctl0
	 * 就把手机打进 panic。dry 不会切换，只建表并打印校验结果。
	 *
	 *   ctl0 dry           最小世界切换：只建表/自检
	 *   ctl0 run           最小世界切换：真正切换并回调
	 *   ctl0 linux         装入 guest 镜像后的 Linux 路径：只查页表
	 *   ctl0 linux run     同上：真正跳进 guest 镜像
	 */
	if (ctl_args && !strncmp(ctl_args, "linux", 5)) {
		int run = !strncmp(ctl_args + 5, " run", 4);

		if (run)
			return gtest_guest_start();
		return gtest_linux(out_msg, outlen, 0);
	}

	return gtest_run(out_msg, outlen,
			 !(ctl_args && !strncmp(ctl_args, "run", 3)));
}

static long gtest_exit(void *reserved)
{
	(void)reserved;
	if (g_stub_va && fn_vunmap) {
		fn_vunmap((void *)g_stub_va);
		g_stub_va = 0;
	}
	return 0;
}

KPM_INIT(gtest_init);
KPM_CTL0(gtest_ctl0);
KPM_EXIT(gtest_exit);