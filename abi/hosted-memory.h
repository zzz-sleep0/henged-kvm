/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef HOSTED_MEMORY_H
#define HOSTED_MEMORY_H

#ifdef __KERNEL__
#include <linux/errno.h>
#else
#include <errno.h>
#endif

/* The loader and the guest both use 4 KiB pages. */
#define HOSTED_PAGE_SHIFT 12
#define HOSTED_PAGE_SIZE (1ULL << HOSTED_PAGE_SHIFT)
#define HOSTED_MAX_PAGES (1U << 20) /* 4 GiB */
#define HOSTED_MAX_MAP_SLOTS (1U << 20)
#define HOSTED_PA_LIMIT (1ULL << 48)
#define HOSTED_GPA_BASE (1ULL << 30)

/* Private indexes for the loader, immutable after population. */
struct hosted_map {
	unsigned long long base;
	unsigned int capacity, slots, count;
	unsigned long long *g2h;	/* Full physical bases in guest order. */
	unsigned int *h2g;	/* Zero or a one-based index into g2h. */
};

/*
 * The 4 KiB mode4 map is part of the guest image.  The loader owns the
 * contents and initializes the hosted_map pointers to the guest virtual
 * addresses of the two arrays.  The guest reads this area through ordinary
 * loads; it is loader-owned virtual hardware state, not a host-private index.
 */
struct hosted_phys_map_area {
	struct hosted_map map;
	unsigned long long g2h[HOSTED_MAX_PAGES];
	unsigned int h2g[HOSTED_MAX_MAP_SLOTS];
};

static inline unsigned int hosted_map_slots(unsigned int capacity)
{
	if (!capacity || capacity > HOSTED_MAX_PAGES)
		return 0;
	/* Power of two with at most 50% occupancy. */
	return 1U << (32 - __builtin_clz(2 * capacity - 1));
}

static inline int hosted_map_valid(const struct hosted_map *map)
{
	unsigned long long size;

	if (!map || !map->g2h || !map->h2g || !map->slots ||
	    map->slots != hosted_map_slots(map->capacity) ||
	    map->count > map->capacity ||
	    (map->base & (HOSTED_PAGE_SIZE - 1)))
		return 0;
	size = map->capacity * HOSTED_PAGE_SIZE;
	return size <= HOSTED_MAX_PAGES * HOSTED_PAGE_SIZE && map->base <= HOSTED_PA_LIMIT - size;
}

static inline int hosted_find_slot(const struct hosted_map *map, unsigned long long hpa,
				   unsigned int *slot)
{
	unsigned long long key = hpa >> HOSTED_PAGE_SHIFT;
	unsigned int i, idx, pos;

	key ^= key >> 18;
	pos = (key * 0x9e3779b97f4a7c15ULL) >> __builtin_clzll(map->slots - 1);
	for (i = 0; i < map->slots; i++) {
		idx = map->h2g[pos];
		if (idx > map->count)
			return -EINVAL;
		if (!idx || map->g2h[idx - 1] == (hpa & ~(HOSTED_PAGE_SIZE - 1))) {
			*slot = pos;
			return 0;
		}
		pos = (pos + 1) & (map->slots - 1);
	}
	return -ENOSPC;
}

static inline int hosted_map_add(struct hosted_map *map, unsigned long long hpa)
{
	unsigned int slot;
	int rc;

	if (!hosted_map_valid(map) || (hpa & (HOSTED_PAGE_SIZE - 1)))
		return -EINVAL;
	if (hpa >= HOSTED_PA_LIMIT)
		return -ERANGE;
	if (map->count == map->capacity)
		return -ENOSPC;
	rc = hosted_find_slot(map, hpa, &slot);
	if (rc)
		return rc;
	if (map->h2g[slot])
		return -EEXIST;
	map->g2h[map->count] = hpa;
	map->h2g[slot] = ++map->count;
	return 0;
}

static inline int hosted_gpa_to_hpa(const struct hosted_map *map, unsigned long long gpa,
				    unsigned long long *out)
{
	unsigned long long offset, base;
	unsigned int index;

	if (!hosted_map_valid(map) || !out)
		return -EINVAL;
	offset = gpa - map->base;
	if (offset >= map->count * HOSTED_PAGE_SIZE)
		return -ERANGE;
	index = offset >> HOSTED_PAGE_SHIFT;
	base = map->g2h[index];
	if (base >= HOSTED_PA_LIMIT || (base & (HOSTED_PAGE_SIZE - 1)))
		return -EINVAL;
	*out = base | (offset & (HOSTED_PAGE_SIZE - 1));
	return 0;
}

static inline int hosted_hpa_to_gpa(const struct hosted_map *map, unsigned long long hpa,
				    unsigned long long *out)
{
	unsigned int slot, idx;
	int rc;

	if (!hosted_map_valid(map) || !out)
		return -EINVAL;
	if (hpa >= HOSTED_PA_LIMIT)
		return -ERANGE;
	rc = hosted_find_slot(map, hpa, &slot);
	if (rc)
		return rc;
	idx = map->h2g[slot];
	if (!idx)
		return -ENOENT;
	*out = map->base + (idx - 1) * HOSTED_PAGE_SIZE + (hpa & (HOSTED_PAGE_SIZE - 1));
	return 0;
}

#endif /* HOSTED_MEMORY_H */
