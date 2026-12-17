// SPDX-License-Identifier: GPL-2.0-only
/* Transport only. The VMM owns descriptor processing and device emulation. */
#include <linux/mm.h>
#include "virtio.h"

static_assert(HVI_PAGE == PAGE_SIZE);
static_assert(HVI_SLOTS == HOSTED_VIO_SLOTS);
static_assert(HVI_QUEUES == HOSTED_VIO_QUEUES);
static_assert(HVI_SIZE == HOSTED_VIO_SIZE);

/* As in virt/kvm/eventfd.c, the registration holds a reference to the
 * eventfd context. Only the transport endpoint is registered here. */
int hvi_attach(struct hosted_bus *bus, u64 slot, u64 fd)
{
	struct eventfd_ctx *ctx;

	if (slot >= HVI_SLOTS || bus->kick[slot] || fd > INT_MAX)
		return -EINVAL;
	ctx = eventfd_ctx_fdget(fd);
	if (IS_ERR(ctx))
		return PTR_ERR(ctx);
	bus->kick[slot] = ctx;
	return 0;
}

void hvi_release(struct hosted_bus *bus)
{
	int i;

	for (i = 0; i < HVI_SLOTS; i++) {
		if (bus->kick[i])
			eventfd_ctx_put(bus->kick[i]);
		bus->kick[i] = NULL;
	}
}

void hvi_revoke(struct hosted_bus *bus, unsigned int slot)
{
	bus->generation[slot]++;
	bus->enabled &= ~BIT(slot);
	atomic_andnot(BIT(slot), &bus->irq);
}

void hvi_reset(struct hosted_bus *bus)
{
	unsigned int i;

	for (i = 0; i < HVI_SLOTS; i++)
		hvi_revoke(bus, i);
}

static bool active(struct hosted_bus *bus, u64 slot, u64 generation)
{
	return slot < HVI_SLOTS && generation == bus->generation[slot] &&
	       (bus->enabled & BIT(slot));
}

int hvi_interrupt(struct hosted_bus *bus, u64 slot, u64 generation)
{
	if (!active(bus, slot, generation))
		return -ESTALE;
	atomic_or(BIT(slot), &bus->irq);
	return 0;
}

int hvi_access(struct hosted_bus *bus, const struct hosted_map *ram,
	       struct hvi_dma *dma, void *buffer, bool write)
{
	u64 hpa;
	void *p;

	if (!active(bus, dma->slot, dma->generation))
		return -ESTALE;
	if (!dma->len || dma->len > PAGE_SIZE - offset_in_page(dma->gpa) ||
	    hosted_gpa_to_hpa(ram, dma->gpa, &hpa))
		return -ERANGE;
	p = page_address(phys_to_page(hpa)) + offset_in_page(hpa);
	/* Pair Linux's vring barriers with single-copy 16-bit publications.
	 * Queue indices are naturally aligned even on a single-vCPU guest. */
	if (dma->len == sizeof(u16) && IS_ALIGNED(hpa, sizeof(u16))) {
		if (write)
			smp_store_release((u16 *)p, *(u16 *)buffer);
		else
			*(u16 *)buffer = smp_load_acquire((u16 *)p);
	} else if (write)
		memcpy(p, buffer, dma->len);
	else
		memcpy(buffer, p, dma->len);
	return 0;
}
