// SPDX-License-Identifier: GPL-2.0-only
/* Exercise the KO allocator with synthetic page descriptors and real indexes. */
#include <assert.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>

#include "../abi/hosted-memory.h"

enum { GFP_KERNEL = 1, __GFP_NORETRY = 16, __GFP_ZERO = 2, __GFP_NOWARN = 4, __GFP_NOMEMALLOC = 8 };
struct page {
	unsigned char order;
	bool live;
};

static struct page pool[HOSTED_MAX_PAGES];
static struct simulator {
	unsigned int allocated, held, single, tables, live_tables;
	unsigned int fail_single, fail_table, bad_address;
	unsigned int stop_after, low_after, sleeps;
	bool persistent;
	void *index[4];
} sim;

static struct page *alloc_pages(unsigned int flags, unsigned int order)
{
	struct page *page;

	assert(flags == (GFP_KERNEL | __GFP_NORETRY | __GFP_ZERO | __GFP_NOWARN | __GFP_NOMEMALLOC));
	assert(sim.live_tables == 2 && order == 0);
	sim.single++;
	if (sim.fail_single && (sim.single == sim.fail_single ||
				(sim.persistent && sim.single > sim.fail_single)))
		return NULL;
	assert(sim.allocated < HOSTED_MAX_PAGES);
	page = &pool[sim.allocated++];
	assert(!page->live);
	*page = (struct page){ .order = order, .live = true };
	sim.held += 1U << order;
	return page;
}

static void __free_pages(struct page *page, unsigned int order)
{
	assert(page->live && page->order == order && sim.held >= (1U << order));
	page->live = false;
	sim.held -= 1U << order;
}

/* Give each allocation a separate slot above 4 GiB, with gaps between pages. */
static unsigned long long page_to_phys(const struct page *page)
{
	assert(page->live);
	if (page - pool + 1 == sim.bad_address)
		return HOSTED_PA_LIMIT;
	return (1ULL << 40) + (page - pool) * 32768ULL + 4096;
}

static struct page *phys_to_page(unsigned long long phys)
{
	unsigned long long i = (phys - (1ULL << 40)) / 32768;

	assert(i < sim.allocated && page_to_phys(&pool[i]) == phys);
	return &pool[i];
}

static void *vzalloc(size_t size)
{
	unsigned int i = sim.tables++;

	assert(i < 4 && size > 0);
	if (sim.tables == sim.fail_table)
		return NULL;
	sim.index[i] = calloc(1, size);
	assert(sim.index[i]);
	sim.live_tables++;
	return sim.index[i];
}

static void vfree(void *ptr)
{
	unsigned int i;

	if (!ptr)
		return;
	for (i = 0; i < sim.tables; i++) {
		if (sim.index[i] == ptr) {
			sim.index[i] = NULL;
			sim.live_tables--;
			free(ptr);
			return;
		}
	}
	assert(0 && "invalid index release");
}

static long si_mem_available(void)
{
	long reserve = 256L << (20 - HOSTED_PAGE_SHIFT);

	return sim.allocated >= sim.low_after ? 0 : HOSTED_MAX_PAGES + reserve + 1;
}

static bool stopping(void)
{
	return sim.allocated >= sim.stop_after;
}

static void msleep(unsigned int ms) { assert(ms == 20); sim.sleeps++; }
static void cond_resched(void) {}

#define pr_warn(...) fprintf(stderr, __VA_ARGS__)
#include "../loader/ko-hosted/ram.h"

static void reset(void)
{
	sim = (struct simulator){ .stop_after = HOSTED_MAX_PAGES + 1,
				  .low_after = HOSTED_MAX_PAGES + 1 };
}

static void check_empty(const struct hosted_map *map)
{
	assert(!map->base && !map->capacity && !map->count && !map->slots);
	assert(!map->g2h && !map->h2g && !sim.held && !sim.live_tables);
}

static void success(unsigned int pages)
{
	struct hosted_map map = {};
	unsigned int i;
	unsigned long long gpa = HOSTED_GPA_BASE, hpa, out;

	reset();
	assert(!guest_ram_alloc(&map, pages));
	assert(hosted_map_valid(&map) && map.base == HOSTED_GPA_BASE);
	assert(map.count == pages && map.capacity == pages && sim.held == pages);
	assert(sim.tables == 2 && sim.live_tables == 2);
	assert(guest_ram_alloc(&map, 1) == -EBUSY);
	for (i = 0; i < pages; i++, gpa += 4096) {
		hpa = page_to_phys(&pool[i]);
		assert(!hosted_gpa_to_hpa(&map, gpa, &out) && out == hpa);
		assert(!hosted_hpa_to_gpa(&map, hpa + 4095, &out) && out == gpa + 4095);
	}
	guest_ram_release(&map);
	check_empty(&map);
	guest_ram_release(&map);
	check_empty(&map);
}

static void reject(unsigned int pages, int expected)
{
	struct hosted_map map = {};

	assert(guest_ram_alloc(&map, pages) == expected);
	check_empty(&map);
}

int main(void)
{
	unsigned int i;

	success(1);
	success(19);
	success(512U << (20 - HOSTED_PAGE_SHIFT));
	success(HOSTED_MAX_PAGES);
	reset();
	reject(0, -EINVAL);
	reject(HOSTED_MAX_PAGES + 1, -EINVAL);
	sim.low_after = 0;
	reject(32, -ENOMEM);
	assert(!sim.tables && !sim.allocated);
	for (i = 1; i <= 2; i++) {
		reset();
		sim.fail_table = i;
		reject(32, -ENOMEM);
		assert(sim.tables == i && sim.allocated == 0);
	}
	reset();
	sim.fail_single = 3;
	{
		struct hosted_map map = {};

		assert(!guest_ram_alloc(&map, 32) && sim.sleeps == 1);
		guest_ram_release(&map);
		check_empty(&map);
	}
	reset();
	sim.fail_single = 3;
	sim.persistent = true;
	reject(32, -ENOMEM);
	assert(sim.allocated == 2 && sim.tables == 2 && sim.sleeps == GUEST_RETRIES);
	reset();
	sim.bad_address = 3;
	reject(32, -ERANGE);
	assert(sim.allocated == 3);
	reset();
	sim.low_after = GUEST_BATCH;
	reject(8 * GUEST_BATCH, -ENOMEM);
	assert(sim.allocated == GUEST_BATCH);
	reset();
	sim.stop_after = 0;
	reject(32, -ECANCELED);
	assert(!sim.tables);
	reset();
	sim.stop_after = GUEST_BATCH;
	reject(8 * GUEST_BATCH, -ECANCELED);
	assert(sim.allocated == GUEST_BATCH);
	puts("PASS KO 4 KiB allocation, rollback, cancellation and release");
	return 0;
}
