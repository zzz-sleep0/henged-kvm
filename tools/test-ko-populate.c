// SPDX-License-Identifier: GPL-2.0-only
/* Run the module's copy and DTB fixup code on shuffled, page-sized buffers. */
#include <assert.h>
#include <endian.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../abi/hosted-memory.h"

struct firmware { size_t size; const unsigned char *data; };
struct file;
#define GUEST_BATCH 256U
#define cpu_to_be64(x) htobe64(x)
#define get_file(x) (x)
#define fput(x) ((void)(x))
#define vzalloc(n) calloc(1, n)
#define vfree free
#define guest_has_room(n) true
#define sysfs_streq(a, b) (!strcmp(a, b))
#define release_firmware(f) ((void)(f))
#define cond_resched() ((void)0)
#define page_address(p) (p)

static unsigned char *pool;
static unsigned int calls, stop_at;
static bool fail_alloc;
static const char *diagnostic;

static void set_diagnostic(const char *stage, const char *name, const char *reason)
{
	(void)stage;
	(void)name;
	diagnostic = reason;
}

static int guest_ram_alloc(struct hosted_map *map, unsigned int pages)
{
	unsigned int i;

	if (fail_alloc)
		return -ENOMEM;
	assert(!pool);
	pool = calloc(pages, HOSTED_PAGE_SIZE);
	assert(pool);
	map->base = HOSTED_GPA_BASE;
	map->capacity = pages;
	map->slots = hosted_map_slots(pages);
	map->g2h = calloc(pages, sizeof(*map->g2h));
	map->h2g = calloc(map->slots, sizeof(*map->h2g));
	assert(map->g2h && map->h2g);
	for (i = 0; i < pages; i++)
		assert(!hosted_map_add(map, (pages - i) * HOSTED_PAGE_SIZE));
	return 0;
}

static void guest_ram_release(struct hosted_map *map)
{
	free(map->g2h);
	free(map->h2g);
	free(pool);
	pool = NULL;
	*map = (struct hosted_map){};
}

static unsigned char *phys_to_page(unsigned long long hpa)
{
	assert(hpa && !(hpa & (HOSTED_PAGE_SIZE - 1)));
	return pool + hpa - HOSTED_PAGE_SIZE;
}

static bool stopping(void)
{
	return ++calls == stop_at;
}

#include "../loader/ko-hosted/control.h"
static bool rng_ready;
static unsigned int generations, cleared;
#define rng_is_initialized() rng_ready

static void get_random_bytes(void *buf, size_t size)
{
	memset(buf, ++generations, size);
}

static void memzero_explicit(void *buf, size_t size)
{
	memset(buf, 0, size);
	cleared++;
}

#include "../loader/ko-hosted/populate.h"

static unsigned char byte_at(const struct hosted_map *map, size_t pos)
{
	return pool[(map->count - 1 - pos / 4096) * 4096 + pos % 4096];
}

int main(void)
{
	unsigned char image[8201], syms[25] = "test symbols", dtb[4152] = {};
	const struct firmware inputs[] = {
		{ sizeof(image), image }, { sizeof(syms), syms }, { sizeof(dtb), dtb },
	};
	struct guest_files staged = { .refs = { inputs, inputs + 1, inputs + 2 } };
	struct hosted_map map = {};
	const size_t end = GUEST_MIN_MIB * (1ULL << 20);
	unsigned long long reg[] = { htobe64(HOSTED_GPA_BASE + GUEST_RAM_OFF),
				     htobe64(end - GUEST_RAM_OFF) };
	unsigned int i;

	for (i = 0; i < sizeof(image); i++)
		image[i] = i * 47 + 3;
	assert(guest_populate(&map, &staged, GUEST_MIN_MIB - 1, 4092) == -EINVAL);
	assert(guest_populate(&map, &staged, GUEST_MIN_MIB, 4140) == -EBADMSG);
	dtb[4096] = 1;
	assert(guest_populate(&map, &staged, GUEST_MIN_MIB, 4092) == -EBADMSG);
	dtb[4096] = 0;
	fail_alloc = true;
	assert(guest_populate(&map, &staged, GUEST_MIN_MIB, 4092) == -ENOMEM);
	assert(!pool && !strcmp(diagnostic, "allocation-failed"));
	fail_alloc = false;
	for (stop_at = 1; stop_at <= 4; stop_at++) {
		calls = 0;
		assert(guest_populate(&map, &staged, GUEST_MIN_MIB, 4092) == -ECANCELED);
		assert(!pool && !map.g2h && !strcmp(diagnostic, "copy-failed"));
	}
	stop_at = 0;
	assert(!guest_populate(&map, &staged, GUEST_MIN_MIB, 4092));
	assert(map.count == 40960);
	staged.ram = map;
	assert(guest_seed_boot(&staged, 4092, 80) == -EAGAIN);
	rng_ready = true;
	assert(guest_seed_boot(&staged, 4092, 4096) == -EBADMSG);
	assert(guest_seed_boot(&staged, 4092, 4140) == -EBADMSG);
	dtb[80] = 1;
	assert(guest_seed_boot(&staged, 4092, 80) == -EBADMSG);
	dtb[80] = 0;
	for (i = 1; i <= 2; i++) {
		assert(!guest_seed_boot(&staged, 4092, 80));
		assert(cleared == i && generations == i);
		for (size_t j = 80; j < 112; j++)
			assert(!dtb[j] && byte_at(&map, GUEST_DTB_OFF + j) == i);
	}
	for (i = 0; i < sizeof(reg); i++) {
		assert(!dtb[i + 4092]);
		assert(byte_at(&map, GUEST_DTB_OFF + 4092 + i) == ((unsigned char *)reg)[i]);
	}
	for (i = 0; i < sizeof(image); i++)
		assert(byte_at(&map, GUEST_IMAGE_OFF + i) == image[i]);
	for (i = 0; i < sizeof(syms); i++)
		assert(byte_at(&map, GUEST_SYMBOLS_OFF + i) == syms[i]);
	assert(!byte_at(&map, GUEST_IMAGE_OFF + sizeof(image)));
	assert(!guest_copy(&map, end - 1, image, 1) && byte_at(&map, end - 1) == image[0]);
	assert(guest_copy(&map, end - 1, image, 2) == -ERANGE);
	assert(guest_copy(&map, ~0ULL, image, 1) == -ERANGE);
	guest_ram_release(&map);
	puts("PASS KO private DTB, scattered file copies, cancellation and bounds");
	return 0;
}
