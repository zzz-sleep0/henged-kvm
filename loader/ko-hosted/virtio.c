// SPDX-License-Identifier: GPL-2.0-only
/* Transport only. The VMM owns descriptor processing and device emulation. */
#include <linux/mm.h>
#include "virtio.h"

static_assert(HVI_PAGE == PAGE_SIZE);
static_assert(HVI_SLOTS == HOSTED_VIO_SLOTS);
static_assert(HVI_QUEUES == HOSTED_VIO_QUEUES);
static_assert(HVI_SIZE == HOSTED_VIO_SIZE);

int hvi_attach(struct hosted_bus *bus, u64 slot, const struct hvi_device *cfg)
{
	if (slot >= HVI_SLOTS || bus->dev[slot].config.id)
		return -EINVAL;
	if (cfg->id != (slot == HVI_NET ? 1 : 2) ||
	    cfg->queues != (slot == HVI_NET ? 2 : 1) ||
	    !(cfg->features & BIT_ULL(32)) ||
	    !(cfg->features & BIT_ULL(5)) || /* RO for blk, MAC for net */
	    cfg->features & ~(BIT_ULL(32) | (slot == HVI_NET ? BIT_ULL(5) :
					     BIT_ULL(5) | BIT_ULL(2) | BIT_ULL(1))))
		return -EINVAL;
	bus->dev[slot].config = *cfg;
	return 0;
}

static void reset_slot(struct hosted_bus *bus, unsigned int slot)
{
	struct hosted_device *dev = &bus->dev[slot];

	dev->generation++;
	memset(&dev->state, 0, sizeof(dev->state));
	atomic_andnot(BIT(slot), &bus->irq);
	bus->changed |= BIT(slot);
}

void hvi_reset(struct hosted_bus *bus)
{
	unsigned int i;

	for (i = 0; i < HVI_SLOTS; i++)
		if (bus->dev[i].config.id)
			reset_slot(bus, i);
}

long hvi_call(struct hosted_bus *bus, const struct hosted_map *ram,
	      u64 op, u64 slot, u64 arg)
{
	struct hosted_device *dev;
	struct hvi_state *state;
	u64 hpa, addr = arg & PAGE_MASK;
	unsigned int q = arg & ~PAGE_MASK;
	int i;

	if (slot >= HVI_SLOTS)
		return HOSTED_EINVAL;
	dev = &bus->dev[slot];
	state = &dev->state;
	if (op == HOSTED_VIO_ID)
		return dev->config.id;
	if (!dev->config.id)
		return HOSTED_ENOSYS;
	switch (op) {
	case HOSTED_VIO_CONFIG:
		if (arg < sizeof(dev->config.config))
			return dev->config.config[arg];
		break;
	case HOSTED_VIO_FEATURES:
		return dev->config.features;
	case HOSTED_VIO_STATUS:
		return state->status;
	case HOSTED_VIO_ACCEPT:
		if (state->status != 3 || arg & ~dev->config.features ||
		    !(arg & BIT_ULL(32)))
			break;
		state->accepted = arg;
		return 0;
	case HOSTED_VIO_SET_STATUS:
		if (!arg) {
			reset_slot(bus, slot);
			return 0;
		}
		if (arg > 255 || (arg & state->status) != state->status)
			break;
		if (!(arg & 128)) {
			if (arg != state->status &&
			    !((state->status == 0 && arg == 1) ||
			      (state->status == 1 && arg == 3) ||
			      (state->status == 3 && arg == 11) ||
			      (state->status == 11 && arg == HVI_READY)))
				break;
			if ((arg & 8) && !state->accepted)
				break;
			if (arg == HVI_READY)
				for (i = 0; i < dev->config.queues; i++)
					if (!state->ring[i])
						return HOSTED_EINVAL;
		}
		state->status = arg;
		bus->changed |= BIT(slot);
		return 0;
	case HOSTED_VIO_BIND:
		if (state->status != 11 || q >= dev->config.queues ||
		    state->ring[q] || !addr || hosted_gpa_to_hpa(ram, addr, &hpa))
			break;
		state->ring[q] = addr;
		return 0;
	case HOSTED_VIO_KICK:
		if (arg >= dev->config.queues || !state->ring[arg] ||
		    (state->status != 11 && state->status != HVI_READY))
			break;
		state->kicks |= BIT(arg);
		if (state->status == HVI_READY)
			bus->changed |= BIT(slot);
		return 0;
	}
	return HOSTED_EINVAL;
}

void hvi_snapshot(struct hosted_bus *bus, struct hosted_io_header *h, u8 *data)
{
	unsigned int slot = __ffs(bus->changed);
	struct hosted_device *dev = &bus->dev[slot];

	h->type = HIO_VIO_STATE;
	h->id = dev->generation;
	h->block = slot;
	h->len = sizeof(dev->state);
	memcpy(data, &dev->state, h->len);
	dev->state.kicks = 0;
	bus->changed &= ~BIT(slot);
}

static bool active(struct hosted_bus *bus, u64 slot, u64 generation)
{
	return slot < HVI_SLOTS && generation == bus->dev[slot].generation &&
	       bus->dev[slot].state.status == HVI_READY;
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
