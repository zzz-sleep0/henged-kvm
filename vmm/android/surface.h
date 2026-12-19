/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef HOSTED_SURFACE_H
#define HOSTED_SURFACE_H
#include <android/hardware_buffer.h>
#include <android/surface_control.h>
#include "../../abi/hosted-display.h"

/* API 36+. Called by the owner of the Android layer on its receive thread.
 * The parent controls placement and scale. The caller retains the parent,
 * the buffer table and the connected socket while this stream is active.
 * Start with *layer = NULL. Disconnect on error and destroy any remaining
 * layer. Never recycle the pool across a transport failure.
 */
int hosted_present(int socket, ASurfaceControl *parent, ASurfaceControl **layer,
		   AHardwareBuffer *const *pool, unsigned count, const struct hd_message *frame);
int hosted_replay(int socket, ASurfaceControl *parent, ASurfaceControl **layer,
		   AHardwareBuffer *const *pool, unsigned count, const struct hd_message *frame);
void hosted_hide(ASurfaceControl **layer);
#endif
