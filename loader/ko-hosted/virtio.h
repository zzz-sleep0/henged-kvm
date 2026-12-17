/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef HOSTED_KO_VIRTIO_H
#define HOSTED_KO_VIRTIO_H

#include "io.h"

struct hosted_device {
	struct hvi_device config;
	struct hvi_state state;
	u64 generation;
};

struct hosted_bus {
	struct hosted_device dev[HVI_SLOTS];
	unsigned int changed;
	atomic_t irq;
};

/* Serialized by the owning hosted_io lock. */
int hvi_attach(struct hosted_bus *bus, u64 slot, const struct hvi_device *cfg);
void hvi_reset(struct hosted_bus *bus);
long hvi_call(struct hosted_bus *bus, const struct hosted_map *ram,
	      u64 op, u64 slot, u64 arg);
int hvi_interrupt(struct hosted_bus *bus, u64 slot, u64 generation);
int hvi_access(struct hosted_bus *bus, const struct hosted_map *ram,
	       struct hvi_dma *dma, void *buffer, bool write);
void hvi_snapshot(struct hosted_bus *bus, struct hosted_io_header *h, u8 *data);
#endif
