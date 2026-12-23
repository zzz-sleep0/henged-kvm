// SPDX-License-Identifier: GPL-2.0-only
/* A private, single-threaded placement adapter for the unmodified Henge
 * core. The test maps one RW region and seals it RX before hv_enter(). */
#include <assert.h>
#include <stdint.h>
#include <string.h>
#include "jit_region.h"

int hv_jit_region_open(HvJitRegion *r, size_t len)
{
	(void)r;
	(void)len;
	return -1;
}

int hv_jit_region_attach(HvJitRegion *r, void *rx, void *rw, size_t bytes)
{
	assert(rx == rw && bytes && !(bytes & 7));
	*r = (HvJitRegion){ .base = rw, .capacity = bytes / 4 };
	return 0;
}

void hv_jit_region_close(HvJitRegion *r)
{
	memset(r, 0, sizeof(*r));
}

uint32_t *hv_jit_reserve(HvJitRegion *r, size_t words)
{
	size_t at = r->used;

	words = (words + 1) & ~(size_t)1;
	if (words > r->capacity - at)
		return NULL;
	r->used += words;
	return r->base + at;
}

void hv_jit_reset(HvJitRegion *r)
{
	r->used = 0;
}

void hv_jit_write(HvJitRegion *r, uint32_t *dst, const void *src, size_t bytes)
{
	assert(dst >= r->base && dst <= r->base + r->used);
	assert(bytes <= (r->used - (dst - r->base)) * 4);
	memcpy(dst, src, bytes);
}

void hv_jit_finish(HvJitRegion *r, uint32_t *dst, size_t words)
{
	(void)r;
	__builtin___clear_cache((char *)dst, (char *)(dst + words));
}

/* The corpus has no wall-clock reads or guest devices. */
uint64_t hv_host_ticks_24mhz(void) { return 0; }
uint64_t hv_host_cntfrq(void) { return 24000000; }
void sys_icache_invalidate(void *p, size_t n)
{
	__builtin___clear_cache((char *)p, (char *)p + n);
}

/* QEMU-only trace hooks referenced by upstream dispatch.c. */
#include "cpu.h"
int henge_gic_instr_active(void) { return 0; }
int henge_shadow_bb(HvCpu *cpu) { (void)cpu; return 0; }
