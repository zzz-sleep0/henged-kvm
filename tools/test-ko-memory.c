// SPDX-License-Identifier: GPL-2.0-only
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>

#include "../abi/hosted-memory.h"

int main(void)
{
	struct hosted_map map = {
		.base = HOSTED_GPA_BASE, .capacity = HOSTED_MAX_PAGES,
		.slots = hosted_map_slots(HOSTED_MAX_PAGES),
	};
	unsigned long long hpa, gpa, out = 0;
	unsigned int i;

	assert(!hosted_map_slots(0) && !hosted_map_slots(HOSTED_MAX_PAGES + 1));
	assert(map.slots == 2097152);
	map.g2h = calloc(map.capacity, sizeof(*map.g2h));
	map.h2g = calloc(map.slots, sizeof(*map.h2g));
	assert(hosted_map_valid(&map));
	assert(hosted_map_add(&map, 1) == -EINVAL);
	assert(hosted_map_add(&map, HOSTED_PA_LIMIT) == -ERANGE);
	assert(hosted_gpa_to_hpa(&map, map.base, &out) == -ERANGE);
	for (i = 0; i < map.capacity; i++) {
		hpa = HOSTED_PA_LIMIT - 4096 - (i * 65537ULL % map.capacity) * 8192;
		assert(!hosted_map_add(&map, hpa));
		if (!i)
			assert(hosted_map_add(&map, hpa) == -EEXIST);
	}
	assert(hosted_map_add(&map, 0) == -ENOSPC);
	for (i = 0; i < map.capacity; i++) {
		gpa = map.base + i * 4096ULL;
		hpa = HOSTED_PA_LIMIT - 4096 - (i * 65537ULL % map.capacity) * 8192;
		assert(!hosted_gpa_to_hpa(&map, gpa, &out) && out == hpa);
		assert(!hosted_gpa_to_hpa(&map, gpa + 4095, &out) && out == hpa + 4095);
		assert(!hosted_hpa_to_gpa(&map, hpa, &out) && out == gpa);
		assert(!hosted_hpa_to_gpa(&map, hpa + 4095, &out) && out == gpa + 4095);
		assert(hosted_hpa_to_gpa(&map, hpa - 1, &out) == -ENOENT);
	}
	assert(hosted_gpa_to_hpa(&map, map.base - 1, &out) == -ERANGE);
	assert(hosted_gpa_to_hpa(&map, map.base + (4ULL << 30), &out) == -ERANGE);
	assert(hosted_hpa_to_gpa(&map, HOSTED_PA_LIMIT, &out) == -ERANGE);
	free(map.g2h);
	free(map.h2g);
	puts("PASS 1048576 scattered 4 KiB pages");
	return 0;
}
