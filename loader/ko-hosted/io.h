/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef HOSTED_KO_IO_H
#define HOSTED_KO_IO_H

#include "vm.h"
#include "hosted-io.h"

struct hosted_io;
int hosted_io_register(struct hosted_vm *vm);
void hosted_io_unregister(void);
int hosted_io_start(struct hosted_io *io, u64 seq, u64 blocks);
void hosted_io_detach(struct hosted_io *io);
bool hosted_io_started(struct hosted_io *io);
void hosted_io_begin(struct hosted_io *io, u64 blocks);
void hosted_io_reset(struct hosted_io *io);
void hosted_io_end(struct hosted_io *io);
u64 hosted_io_capacity(struct hosted_io *io);
const void *hosted_io_read_block(struct hosted_vcpu *vcpu, u64 block);
void hosted_io_tx(struct hosted_io *io, const char *buf, unsigned int len);
bool hosted_io_rx_pending(struct hosted_io *io);
bool hosted_io_claim_rx(struct hosted_io *io);
bool hosted_net_pending(struct hosted_io *io);
bool hosted_net_claim(struct hosted_io *io);
long hosted_net_io(struct hosted_io *io, u64 op, void *page, u64 len);
long hosted_io_virtio(struct hosted_io *io, u64 op, u64 slot, u64 arg);
bool hosted_io_vio_pending(struct hosted_io *io);
bool hosted_io_vio_claim(struct hosted_io *io);
bool hosted_io_vio_disk(struct hosted_io *io);
long hosted_io_rx(struct hosted_io *io);
#endif
