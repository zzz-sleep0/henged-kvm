// SPDX-License-Identifier: GPL-2.0-only
/* AArch64 userspace W^X publisher. Never linked into henged_kvm.ko. Each
 * thread owns its pages, only one runner can use a page and no entry address
 * resides in the guest or the translation cache. */
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>
#include "../dbt-internal.h"
#include "a64.h"

#define CODE_SLOTS 256U
struct tag {
	__u64 pc;
	__u32 words;
};
static _Thread_local struct {
	void *base;
	size_t page_size;
	struct tag tags[CODE_SLOTS];
	unsigned long long publishes, runs, steps;
} pool;

static void close_pool(void)
{
	if (!pool.base)
		return;
	fprintf(stderr, "A64 W^X: %llu publications, %llu runs, %llu guest instructions\n",
	       pool.publishes, pool.runs, pool.steps);
	munmap(pool.base, pool.page_size * CODE_SLOTS);
	memset(&pool, 0, sizeof(pool));
}

static void page_access(void *page, int permission)
{
	if (mprotect(page, pool.page_size, permission)) {
		perror("mprotect Henge code");
		abort();
	}
}

static void *lookup(struct dbt *d, const struct dbt_block *b, unsigned int first,
		    const __u32 *code)
{
	unsigned int used = b->native[first].words;
	__u64 pc = hv_op_pc(b, first);
	unsigned int index = ((pc >> 2) ^ (pc >> 12)) & (CODE_SLOTS - 1);
	struct tag *tag = &pool.tags[index];
	void *page;

	if (!pool.base) {
		long size = sysconf(_SC_PAGESIZE);

		if (size < (long)(HV_A64_WORDS * sizeof(*code)))
			return NULL;
		pool.page_size = size;
		pool.base = mmap(NULL, pool.page_size * CODE_SLOTS, PROT_NONE,
				 MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
		if (pool.base == MAP_FAILED) {
			perror("mmap Henge code");
			abort();
		}
		if (atexit(close_pool))
			abort();
	}
	page = (unsigned char *)pool.base + index * pool.page_size;
	if (tag->pc == pc && tag->words == used && !memcmp(page, code, used * sizeof(*code)))
		return page;
	tag->words = 0;
	page_access(page, PROT_READ | PROT_WRITE);
	memcpy(page, code, used * sizeof(*code));
	__builtin___clear_cache((char *)page, (char *)page + used * sizeof(*code));
	page_access(page, PROT_READ | PROT_EXEC);
	tag->pc = pc;
	tag->words = used;
	pool.publishes++;
	d->r->published_runs++;
	return page;
}

bool hv_enter_native(struct dbt *d, struct dbt_block *b, unsigned int first)
{
	typedef void (*entry)(struct dbt *, struct hkvm_dbt_result *);
	const __u32 *code = hv_code_at(d, b, first);
	entry fn;

	if (!code && b->generation && b->generation != d->region.generation) {
		hv_translate_place(d, b, hv_translate_emit(d, b));
		code = hv_code_at(d, b, first);
	}
	if (!code)
		return false;
	fn = (entry)lookup(d, b, first, code);
	if (!fn)
		return false;
	fn(d, d->r);
	pool.runs++;
	pool.steps += b->native[first].run.count;
	return true;
}
