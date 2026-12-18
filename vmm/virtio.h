/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef HOSTED_VMM_VIRTIO_H
#define HOSTED_VMM_VIRTIO_H
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include "../abi/hosted-io.h"

struct network;
#define HVI_READY 15
struct hvi_device {
	uint64_t features;
	unsigned id, queues;
	uint8_t config[64];
};
struct hvi_state {
	uint64_t ring[HVI_QUEUES], accepted;
	unsigned status;
};
struct vio_queue {
	uint64_t base;
	uint16_t cursor;
};
struct vio_device {
	uint64_t generation;
	bool ready;
	struct vio_queue q[HVI_QUEUES];
};
struct vio_bus {
	struct vio_device device[HVI_SLOTS];
	struct hvi_device cfg[HVI_SLOTS];
	struct hvi_state state[HVI_SLOTS];
	int kick[HVI_SLOTS];
	struct network *net;
	uint64_t bytes, data_offset;
	/* Session totals survive the driver's reset during shutdown. */
	uint64_t completed[HVI_SLOTS][HVI_QUEUES];
	uint64_t discards, zeroes;
	int fd, disk;
	bool writable;
};
int vio_attach(struct vio_bus *bus);
int vio_dispatch(struct vio_bus *bus, unsigned slot);
int vio_service(struct vio_bus *bus, const struct hosted_io_header *h, const void *payload);
int vio_receive(void *opaque, const void *pkt, size_t n);
void vio_report(struct vio_bus *bus);
#endif
