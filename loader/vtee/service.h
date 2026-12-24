/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef HENGED_VTEE_SERVICE_H
#define HENGED_VTEE_SERVICE_H
#include "api.h"
#include "instances.h"
/* The owner serializes the complete transaction and controls handle selection. */
int vt_service_open(struct vt_instances *pool, struct vt_handle *out);
int vt_service_dispatch(struct vt_instances *pool, struct vt_handle h, struct hvtest_msg *m);
#endif
