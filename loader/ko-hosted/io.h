/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef HOSTED_KO_IO_H
#define HOSTED_KO_IO_H

#include "vm.h"
#include "hosted-io.h"
#include "hosted-uapi.h"

struct device *hosted_device(void);
long hosted_manage(struct file *file, unsigned int cmd, void __user *arg);

struct hosted_io;
int hosted_io_register(struct hosted_vm *vm);
void hosted_io_unregister(void);
int hosted_io_start(struct hosted_io *io, u64 seq);
void hosted_io_detach(struct hosted_io *io);
bool hosted_io_started(struct hosted_io *io);
void hosted_io_begin(struct hosted_io *io);
int hosted_io_reset(struct hosted_io *io);
void hosted_io_end(struct hosted_io *io);
void hosted_io_tx(struct hosted_io *io, const char *buf, unsigned int len);
bool hosted_io_rx_pending(struct hosted_io *io);
bool hosted_io_claim_rx(struct hosted_io *io);
long hosted_io_virtio(struct hosted_io *io, u64 op, u64 slot, u64 arg);
bool hosted_io_vio_pending(struct hosted_io *io);
bool hosted_io_vio_claim(struct hosted_io *io);
long hosted_io_gpu(struct hosted_io *io, u64 op, u64 gpa, u64 pages);
long hosted_io_gpu_info(struct hosted_io *io, u64 index);
long hosted_io_rx(struct hosted_io *io);
#endif
