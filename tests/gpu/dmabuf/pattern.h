/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef HBUF_PATTERN_H
#define HBUF_PATTERN_H
#include <stdio.h>
/* Only the disposable test knows the image layout. The VM protocol has
 * no hardcoded gralloc slot or stride conventions. */
enum {
	WIDTH = 1280, HEIGHT = 720, SLOTS = 6, TARGETS = 3,
	STRIDE = WIDTH * 4, BYTES = STRIDE * HEIGHT,
};
static const unsigned order[3][SLOTS] = {
	{0, 1, 2, 4, 5, 3}, {2, 5, 4, 1, 0, 3}, {5, 0, 2, 3, 1, 4},
};

static void seed(unsigned i, void *base)
{
	unsigned char *p = base;
	for (unsigned n = 0; n < WIDTH * HEIGHT; n++, p += 4) {
		p[0] = 207;
		p[1] = 140 + i;
		p[2] = 7;
		p[3] = 255;
	}
}

static unsigned mismatches(unsigned i, unsigned bands, const unsigned char *p, int rgba)
{
	unsigned errors = 0;
	for (unsigned n = 0; n < WIDTH * HEIGHT; n++, p += 4) {
		unsigned band = (n % WIDTH) / (WIDTH / 4);
		unsigned r = 7, g = 140 + i, b = 207;
		if (bands & (1u << band)) {
			unsigned j = 0;
			while (j < SLOTS && order[band][j] != i)
				j++;
			if (j == SLOTS)
				return WIDTH * HEIGHT;
			r = 32 + j;
			g = 80 + i;
			b = 112 + band;
		}
		if (p[rgba ? 0 : 2] != r || p[1] != g || p[rgba ? 2 : 0] != b || p[3] != 255) {
			if (!errors)
				fprintf(stderr, "DMA-BUF mismatch slot=%u x=%u y=%u RGBA=%u,%u,%u,%u expected=%u,%u,%u,255\n",
					i, n % WIDTH, n / WIDTH, p[rgba ? 0 : 2], p[1], p[rgba ? 2 : 0], p[3], r, g, b);
			errors++;
		}
	}
	return errors;
}

#endif
