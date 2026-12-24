/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef HENGED_VTEE_SERVICE_H
#define HENGED_VTEE_SERVICE_H
#include "api.h"
#ifdef __KERNEL__
#include <linux/types.h>
#else
#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>
#endif
struct vt_instances;
struct vt_handle;
/* Storage is zeroed by the owner. Only the service interprets its contents. */
size_t vt_service_pool_size(void);
size_t vt_service_session_size(void);
unsigned int vt_service_endpoint_count(struct vt_instances *pool, const struct vt_handle *session);
void vt_service_close(struct vt_instances *pool, const struct vt_handle *session);
/* The owner serializes the complete transaction and controls handle selection. */
int vt_service_open(struct vt_instances *pool, struct vt_handle *out);
int vt_service_cpu_line(struct vt_instances *pool, const struct vt_handle *session,
                        unsigned int id, unsigned int line, bool high);
int vt_service_probe_word(struct vt_instances *pool, const struct vt_handle *session,
                          unsigned int id, uint64_t epoch, uint32_t word, bool *timer);
int vt_service_clock(struct vt_instances *pool, const struct vt_handle *session,
                     uint64_t epoch, unsigned int attr, uint64_t *value);
int vt_service_dispatch(struct vt_instances *pool, const struct vt_handle *session, struct hvtest_msg *m);
#endif
