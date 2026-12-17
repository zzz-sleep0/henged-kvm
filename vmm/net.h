/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef HOSTED_NET_H
#define HOSTED_NET_H
#include <poll.h>
#include <stdint.h>

struct network;
typedef int (*net_rx_fn)(void *opaque, const void *data, size_t len);
int net_create(struct network **net, int fd, net_rx_fn rx, void *opaque);
int net_open(struct network **net, int fd);
void net_close(struct network *net);
int net_poll(struct network *net, struct pollfd *fds, unsigned count, int timeout);
int net_reset(struct network *net, uint64_t generation);
int net_tx(struct network *net, uint64_t generation, const void *frame, size_t len);
#endif
