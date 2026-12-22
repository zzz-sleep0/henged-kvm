/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef HOSTED_DISPLAY_H
#define HOSTED_DISPLAY_H
#include <stdbool.h>
#include <stdint.h>
#include <sys/types.h>

struct buffer_table;
struct hgpu_packet;
struct display;
int pool_prepare(int dev, uint64_t seq, struct buffer_table *t, bool run);
int display_pool(struct buffer_table *t, int fd, pid_t child, int viewer);
int display_viewer(const struct display *d, pid_t *child);
void display_reap(pid_t child);

/* On success the display owns the socket. The VM borrows the display. */
int display_take(struct buffer_table *table, int fd);
int display_request(struct display *d, uint32_t epoch, struct hgpu_packet *p);
bool display_held(const struct display *d, uint64_t token);
int display_drain(struct display *d);
void display_close(struct display *d);
#endif
