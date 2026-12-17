/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef HOSTED_RAM_H
#define HOSTED_RAM_H

#include "../../abi/hosted-memory.h"

#define GUEST_BATCH 256U
#define GUEST_RETRIES 64U

/* Leave headroom for the host and metadata. This estimate reserves nothing. */
static bool guest_has_room(unsigned int pages)
{
	return si_mem_available() >= (long)pages + (256L << (20 - HOSTED_PAGE_SHIFT));
}

static void guest_index_release(struct hosted_map *map)
{
	vfree(map->h2g);
	vfree(map->g2h);
	*map = (struct hosted_map){};
}

static void guest_ram_release(struct hosted_map *map)
{
	while (map->count) {
		unsigned int i = --map->count;

		__free_pages(phys_to_page(map->g2h[i]), 0);
		if (!(i % GUEST_BATCH))
			cond_resched();
	}
	guest_index_release(map);
}

static int guest_ram_alloc(struct hosted_map *map, unsigned int pages)
{
	unsigned int retries = 0;
	int rc;

	if (!pages || pages > HOSTED_MAX_PAGES)
		return -EINVAL;
	if (map->g2h || map->h2g || map->count)
		return -EBUSY;
	if (stopping())
		return -ECANCELED;
	if (!guest_has_room(pages)) {
		pr_warn("hkvm: insufficient headroom for %u guest pages\n", pages);
		return -ENOMEM;
	}
	map->base = HOSTED_GPA_BASE;
	map->capacity = pages;
	map->slots = hosted_map_slots(pages);
	map->g2h = vzalloc(pages * sizeof(*map->g2h));
	if (map->g2h)
		map->h2g = vzalloc(map->slots * sizeof(*map->h2g));
	if (!map->h2g) {
		pr_warn("hkvm: guest %s index allocation failed for %u pages\n",
			map->g2h ? "reverse" : "forward", pages);
		guest_index_release(map);
		return -ENOMEM;
	}
	while (map->count < pages) {
		struct page *page;

		if (!(map->count % GUEST_BATCH)) {
			cond_resched();
			if (stopping()) {
				rc = -ECANCELED;
				goto fail;
			}
			if (!guest_has_room(0)) {
				pr_warn("hkvm: host reserve reached at %u/%u pages\n",
					map->count, pages);
				rc = -ENOMEM;
				goto fail;
			}
		}
		/* The populate worker may sleep. Allow light direct reclaim
		 * without invoking the OOM killer or using emergency reserves.
		 */
		page = alloc_pages(GFP_KERNEL | __GFP_NORETRY | __GFP_ZERO |
				   __GFP_NOWARN | __GFP_NOMEMALLOC, 0);
		if (!page && retries < GUEST_RETRIES && guest_has_room(0)) {
			/* Share one backoff budget across the entire VM. */
			retries++;
			msleep(20);
			if (stopping()) {
				rc = -ECANCELED;
				goto fail;
			}
			if (guest_has_room(0))
				continue;
		}
		if (!page) {
			pr_warn("hkvm: page allocation failed at %u/%u, available=%ld pages\n",
				map->count, pages, (long)si_mem_available());
			rc = -ENOMEM;
			goto fail;
		}
		rc = hosted_map_add(map, page_to_phys(page));
		if (rc) {
			__free_pages(page, 0);
			goto fail;
		}
	}
	return 0;
fail:
	guest_ram_release(map);
	return rc;
}

#endif /* HOSTED_RAM_H */
