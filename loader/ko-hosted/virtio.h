/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef HOSTED_KO_VIRTIO_H
#define HOSTED_KO_VIRTIO_H

#include "io.h"

#include <linux/eventfd.h>

struct hosted_bus {
	struct eventfd_ctx *kick[HVI_SLOTS];
	u64 generation[HVI_SLOTS];
	unsigned int enabled;
	atomic_t irq;
};

int hvi_attach(struct hosted_bus *bus, u64 slot, u64 fd);
void hvi_release(struct hosted_bus *bus);
void hvi_reset(struct hosted_bus *bus);
void hvi_revoke(struct hosted_bus *bus, unsigned int slot);
int hvi_interrupt(struct hosted_bus *bus, u64 slot, u64 generation);
int hvi_access(struct hosted_bus *bus, const struct hosted_map *ram,
	       struct hvi_dma *dma, void *buffer, bool write);
#endif
