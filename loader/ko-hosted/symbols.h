/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef HOSTED_SYMBOLS_H
#define HOSTED_SYMBOLS_H

#include <linux/types.h>

/*
 * Runtime kernel symbol lookup through the vendored KallRecon library.
 *
 * KallRecon rebuilds the kernel kallsyms table from memory in process
 * context.  Callers must not use it from atomic, IRQ or hostcall context.
 * Dynamic function pointers resolved here must only be invoked through a
 * narrow __nocfi wrapper with an ABI-correct prototype.
 */
struct hosted_symbol_state {
	bool ready;
	int layout;
	int fail;
	unsigned int count;
};

void hosted_symbols_init(void);
const struct hosted_symbol_state *hosted_symbols_state(void);

/* Resolve the non-exported runtime helpers used by the probe/switch path. */
struct page;

int hosted_symbols_prepare_runtime(void);
struct page *hosted_pfn_to_online_page(unsigned long pfn);
int hosted_memory_set_x(unsigned long addr, int numpages);
void hosted_dcache_clean(unsigned long start, unsigned long end);
void hosted_icache_inval(unsigned long start, unsigned long end);
void hosted_migrate_disable(void);
void hosted_migrate_enable(void);
const char *hosted_runtime_missing(void);

#endif /* HOSTED_SYMBOLS_H */
