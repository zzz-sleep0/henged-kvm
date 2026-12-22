// SPDX-License-Identifier: GPL-2.0-only
#pragma once

/* Only the calling thread may change its hint. Copy the ownership tag on
 * fork and pthread_create, alongside the kernel's inherited utilization. */
int util_hint(unsigned *owned, unsigned minimum);
