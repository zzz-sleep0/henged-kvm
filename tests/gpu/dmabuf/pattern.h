/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef HBUF_PATTERN_H
#define HBUF_PATTERN_H
/* Only the disposable test knows the image layout. The VM protocol has
 * no hardcoded gralloc slot or stride conventions. */
enum {
	WIDTH = 1280, HEIGHT = 720, SLOTS = 6, TARGETS = 3,
	STRIDE = WIDTH * 4, BYTES = STRIDE * HEIGHT,
};
static const unsigned order[3][SLOTS] = {
	{0, 1, 2, 4, 5, 3}, {2, 5, 4, 1, 0, 3}, {5, 0, 2, 3, 1, 4},
};
#endif
