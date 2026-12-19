/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef HBUF_FRAMES_H
#define HBUF_FRAMES_H

/* Reverse direction partway through. These are producer choices only.
 * The owner independently checks the identity and contents it received. */
enum { POOL = 3, FRAMES = 12, HOLD_MS = 80, SWAPS = 60 };
static const unsigned sequence[FRAMES] = { 2, 0, 1, 2, 0, 1, 0, 2, 1, 0, 2, 1 };

static inline void color(unsigned n, unsigned band, unsigned char *rgba)
{
	rgba[0] = 24 + n * 17;
	rgba[1] = 64 + 61 * sequence[n];
	rgba[2] = 48 + 59 * band;
	rgba[3] = 255;
}

static inline void window_color(unsigned n, unsigned band, unsigned char *rgba)
{
	rgba[0] = 8 + n * 4;
	rgba[1] = 51 + band * 43;
	rgba[2] = 249 - n * 3;
	rgba[3] = 255;
}
#endif
