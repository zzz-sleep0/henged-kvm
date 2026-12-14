// SPDX-License-Identifier: GPL-2.0-only
/* Runtime symbol table discovery using the vendored Dere3046/KallRecon. */
#include <linux/kernel.h>
#include <linux/mm.h>
#include <linux/printk.h>
#include <linux/compiler_types.h>

#include "kallrecon/core.h"
#include "kallrecon/hint.h"
#include "kallrecon/variant.h"
#include "symbols.h"

static struct hosted_symbol_state syms = {
	.layout = -1,
	.fail = KALLRECON_OK,
};

typedef struct page *(*pfn_to_online_page_fn)(unsigned long pfn);
typedef int (*set_memory_x_fn)(unsigned long addr, int numpages);
typedef void (*cache_op_fn)(unsigned long start, unsigned long end);
typedef void (*migrate_fn)(void);

static pfn_to_online_page_fn pfn_to_online_page_addr;
static set_memory_x_fn set_memory_x_addr;
static cache_op_fn dcache_clean_addr;
static cache_op_fn icache_inval_addr;
static migrate_fn migrate_disable_addr;
static migrate_fn migrate_enable_addr;
static bool runtime_prepared;
static const char *runtime_missing = "not-prepared";

/*
 * These targets are resolved dynamically from kallsyms and intentionally
 * bypass the module's KCFI indirect-call check.  Every wrapper must keep the
 * exact kernel prototype; a wrong prototype is still an ABI bug.
 */
__nocfi static struct page *call_pfn_to_online_page(pfn_to_online_page_fn fn,
						     unsigned long pfn)
{
	return fn(pfn);
}

__nocfi static int call_set_memory_x(set_memory_x_fn fn, unsigned long addr,
				     int numpages)
{
	return fn(addr, numpages);
}

__nocfi static void call_dcache_clean(cache_op_fn fn, unsigned long start,
				      unsigned long end)
{
	fn(start, end);
}

__nocfi static void call_icache_inval(cache_op_fn fn, unsigned long start,
				      unsigned long end)
{
	fn(start, end);
}

__nocfi static void call_migrate(migrate_fn fn)
{
	fn();
}

static unsigned long lookup_required(const char *name, const char **missing)
{
	unsigned long addr = hosted_symbols_lookup(name);

	if (!addr && missing && !*missing)
		*missing = name;
	return addr;
}

int hosted_symbols_prepare_runtime(void)
{
	const char *missing = NULL;

	if (!syms.ready)
		return -ENODATA;
	if (runtime_prepared)
		return runtime_missing[0] == '-' ? 0 : -ENOENT;
	pfn_to_online_page_addr = (pfn_to_online_page_fn)lookup_required("pfn_to_online_page", &missing);
	set_memory_x_addr = (set_memory_x_fn)lookup_required("set_memory_x", &missing);
	dcache_clean_addr = (cache_op_fn)lookup_required("dcache_clean_pou", &missing);
	icache_inval_addr = (cache_op_fn)lookup_required("icache_inval_pou", &missing);
	migrate_disable_addr = (migrate_fn)lookup_required("migrate_disable", &missing);
	migrate_enable_addr = (migrate_fn)lookup_required("migrate_enable", &missing);
	if (missing) {
		runtime_missing = missing;
		runtime_prepared = true;
		pr_warn("hosted: missing runtime symbol %s\n", missing);
		return -ENOENT;
	}
	runtime_missing = "-";
	runtime_prepared = true;
	return 0;
}

const char *hosted_runtime_missing(void)
{
	return runtime_missing;
}

struct page *hosted_pfn_to_online_page(unsigned long pfn)
{
	return pfn_to_online_page_addr ?
		call_pfn_to_online_page(pfn_to_online_page_addr, pfn) : NULL;
}

int hosted_memory_set_x(unsigned long addr, int numpages)
{
	return set_memory_x_addr ? call_set_memory_x(set_memory_x_addr, addr, numpages) : -ENOENT;
}

void hosted_dcache_clean(unsigned long start, unsigned long end)
{
	if (dcache_clean_addr)
		call_dcache_clean(dcache_clean_addr, start, end);
}

void hosted_icache_inval(unsigned long start, unsigned long end)
{
	if (icache_inval_addr)
		call_icache_inval(icache_inval_addr, start, end);
}

void hosted_migrate_disable(void)
{
	if (migrate_disable_addr)
		call_migrate(migrate_disable_addr);
}

void hosted_migrate_enable(void)
{
	if (migrate_enable_addr)
		call_migrate(migrate_enable_addr);
}

void __init hosted_symbols_init(void)
{
	struct kallrecon_layout layout = {};

	find_kallsyms_base();
	kallrecon_layout_get(&layout);

	syms.layout = layout.layout ? layout.layout : kl_layout;
	syms.fail = kallrecon_fail_reason();
	syms.count = klnum_val;
	syms.kernel_base = layout.kernel_base ? layout.kernel_base : kernel_base;
	syms.offsets = layout.offsets ? layout.offsets : kloffs_addr;
	syms.names = layout.names ? layout.names : klnames_addr;
	syms.markers = layout.markers ? layout.markers : klmarks_addr;
	syms.seqs = layout.seqs ? layout.seqs : klseqs_addr;
	syms.token_table = layout.token_table ? layout.token_table : kltable_addr;
	syms.token_index = layout.token_index ? layout.token_index : klindex_addr;
	syms.ready = kloffs_addr && klnames_addr && klnum_val &&
		     klindex_addr && kltable_addr;

	if (syms.ready) {
		pr_info("hosted: kallrecon ready layout=%d symbols=%u seqs=%s\n",
			syms.layout, syms.count, syms.seqs ? "yes" : "no");
	} else {
		pr_warn("hosted: kallrecon discovery failed fail=%d layout=%d\n",
			syms.fail, syms.layout);
	}
}

const struct hosted_symbol_state *hosted_symbols_state(void)
{
	return &syms;
}

unsigned long hosted_symbols_lookup(const char *name)
{
	if (!syms.ready || !name || !*name)
		return 0;
	return kallsyms_name_to_addr(name);
}

unsigned long hosted_symbols_variant(const char *name, bool prefer_cfi_jt)
{
	unsigned long addr;

	if (!syms.ready || !name || !*name)
		return 0;
	addr = kallsyms_name_to_addr(name);
	if (addr)
		return addr;
	return kallrecon_find_variant(name, prefer_cfi_jt ? 1 : 0);
}
