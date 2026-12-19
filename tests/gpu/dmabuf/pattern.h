/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef HBUF_PATTERN_H
#define HBUF_PATTERN_H
/* Only the disposable test knows the image layout. The VM protocol has
 * no hardcoded gralloc slot or stride conventions. */
enum { SIDE = 256, SLOTS = 6, STRIDE = SIDE * 4, BYTES = STRIDE * SIDE };
static const unsigned order[3][SLOTS] = {
	{0, 1, 2, 4, 5, 3}, {2, 5, 4, 1, 0, 3}, {5, 0, 2, 3, 1, 4},
};
#endif
