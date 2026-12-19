// SPDX-License-Identifier: GPL-2.0-only
/* An ordinary Wayland SHM client. No DRM, GPU or Hosted interfaces. */
#define _GNU_SOURCE
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
#include <wayland-client.h>
#include "presentation-time.h"
#include "xdg-shell.h"
enum { SWAPS = 240 };

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "HBUF fail wayland:%d %s\n", \
	__LINE__, #x); exit(1); } } while (0)
enum { W = 1280, H = 720, BYTES = W * H * 4 };
static struct wl_compositor *compositor;
static struct wl_shm *shm;
static struct xdg_wm_base *shell;
static struct wp_presentation *presentation;
static uint32_t clock_id = UINT32_MAX;
static int configured, frames;
static uint64_t previous, last_seq;

static void ping(void *data, struct xdg_wm_base *s, uint32_t serial)
{
	(void)data;
	xdg_wm_base_pong(s, serial);
}

static void clock_event(void *data, struct wp_presentation *p, uint32_t id)
{
	(void)data;
	(void)p;
	clock_id = id;
}

static void global(void *data, struct wl_registry *reg, uint32_t id, const char *name, uint32_t ver)
{
	static const struct xdg_wm_base_listener wm = { .ping = ping };
	static const struct wp_presentation_listener pl = { .clock_id = clock_event };
	(void)data;
	(void)ver;
	if (!strcmp(name, "wl_compositor"))
		compositor = wl_registry_bind(reg, id, &wl_compositor_interface, 1);
	else if (!strcmp(name, "wl_shm"))
		shm = wl_registry_bind(reg, id, &wl_shm_interface, 1);
	else if (!strcmp(name, "xdg_wm_base")) {
		shell = wl_registry_bind(reg, id, &xdg_wm_base_interface, 1);
		CHECK(shell && !xdg_wm_base_add_listener(shell, &wm, NULL));
	} else if (!strcmp(name, "wp_presentation")) {
		presentation = wl_registry_bind(reg, id, &wp_presentation_interface, 1);
		CHECK(presentation && !wp_presentation_add_listener(presentation, &pl, NULL));
	}
}

static void removed(void *data, struct wl_registry *reg, uint32_t id)
{
	(void)data;
	(void)reg;
	(void)id;
}

static void configure(void *data, struct xdg_surface *s, uint32_t serial)
{
	(void)data;
	xdg_surface_ack_configure(s, serial);
	configured = 1;
}

static void resized(void *data, struct xdg_toplevel *t, int32_t w, int32_t h, struct wl_array *states)
{
	(void)data;
	(void)t;
	(void)states;
	CHECK((!w || w == W) && (!h || h == H));
}

static void closed(void *data, struct xdg_toplevel *t)
{
	(void)data;
	(void)t;
	CHECK(0);
}

static void released(void *data, struct wl_buffer *buffer)
{
	(void)buffer;
	*(int *)data = 0;
}

static void output(void *data, struct wp_presentation_feedback *f, struct wl_output *o)
{
	(void)data;
	(void)f;
	(void)o;
}

static void presented(void *data, struct wp_presentation_feedback *f, uint32_t hi,
		      uint32_t lo, uint32_t nsec, uint32_t refresh, uint32_t seq_hi,
		      uint32_t seq_lo, uint32_t flags)
{
	(void)data;
	(void)refresh;
	(void)flags;
	uint64_t stamp = (((uint64_t)hi << 32) | lo) * 1000000000ULL + nsec;
	uint64_t seq = (uint64_t)seq_hi << 32 | seq_lo;
	CHECK(nsec < 1000000000 && stamp > previous);
	/* The protocol permits zero when a presentation counter is unavailable. */
	CHECK(!seq || seq > last_seq);
	last_seq = seq;
	previous = stamp;
	frames++;
	wp_presentation_feedback_destroy(f);
}

static void discarded(void *data, struct wp_presentation_feedback *f)
{
	(void)data;
	wp_presentation_feedback_destroy(f);
	CHECK(0);
}

int main(int argc, char **argv)
{
	static const struct wl_registry_listener registry = { .global = global, .global_remove = removed };
	static const struct xdg_surface_listener surface = { .configure = configure };
	static const struct xdg_toplevel_listener top = { .configure = resized, .close = closed };
	static const struct wl_buffer_listener bl = { .release = released };
	static const struct wp_presentation_feedback_listener listener = {
		.sync_output = output, .presented = presented, .discarded = discarded,
	};
	struct wl_display *d = wl_display_connect(NULL);
	CHECK(d);
	struct wl_registry *r = wl_display_get_registry(d);
	CHECK(r && !wl_registry_add_listener(r, &registry, NULL));
	CHECK(wl_display_roundtrip(d) >= 0 && compositor && shm && shell && presentation);
	struct wl_surface *s = wl_compositor_create_surface(compositor);
	CHECK(s);
	struct xdg_surface *xs = xdg_wm_base_get_xdg_surface(shell, s);
	CHECK(xs && !xdg_surface_add_listener(xs, &surface, NULL));
	struct xdg_toplevel *t = xdg_surface_get_toplevel(xs);
	CHECK(t && !xdg_toplevel_add_listener(t, &top, NULL));
	xdg_toplevel_set_fullscreen(t, NULL);
	wl_surface_commit(s);
	while (!configured)
		CHECK(wl_display_dispatch(d) >= 0);
	CHECK(clock_id == CLOCK_MONOTONIC);

	int fd = memfd_create("color-bars", MFD_CLOEXEC);
	CHECK(fd >= 0 && !ftruncate(fd, 2 * BYTES));
	uint32_t *map = mmap(NULL, 2 * BYTES, PROT_WRITE, MAP_SHARED, fd, 0);
	CHECK(map != MAP_FAILED);
	struct wl_shm_pool *pool = wl_shm_create_pool(shm, fd, 2 * BYTES);
	CHECK(pool);
	close(fd);
	struct wl_buffer *bo[2];
	int busy[2] = {0};
	for (int i = 0; i < 2; i++) {
		bo[i] = wl_shm_pool_create_buffer(pool, i * BYTES, W, H, W * 4, WL_SHM_FORMAT_XRGB8888);
		CHECK(bo[i] && !wl_buffer_add_listener(bo[i], &bl, &busy[i]));
	}
	wl_shm_pool_destroy(pool);
	int total = argc > 1 ? atoi(argv[1]) : SWAPS;
	int delay_ms = argc > 2 ? atoi(argv[2]) : 0;
	int hold_ms = argc > 3 ? atoi(argv[3]) : 0;
	CHECK(argc <= 4 && total >= 1 && total <= 4096 && delay_ms >= 0 && delay_ms <= 500);
	CHECK(hold_ms >= 0 && hold_ms <= 30000);
	for (int n = 0; n < total; n++) {
		int i = n % 2;
		while (busy[i])
			CHECK(wl_display_dispatch(d) >= 0);
		uint32_t *base = map + i * W * H;
		/* Each frame has a different RGB background. The two bars
		 * sweep along different axes, exposing partial damage and stale tiles. */
		for (int band = 0; band < 4; band++) {
			uint32_t color = 0xff000000u | ((n * 5u + 32) % 192 + 32) << 16 |
				(43u * band + 60) << 8 | ((n * 7u + 152) % 211 + 32);
			for (int x = band * W / 4; x < (band + 1) * W / 4; x++)
				base[x] = color;
		}
		int col = (n * 13) % (W - 16);
		for (int x = col; x < col + 16; x++)
			base[x] = 0xfff4f4f4;
		for (int y = 1; y < H; y++)
			memcpy(base + y * W, base, W * 4);
		int row = (n * 7) % (H - 12);
		for (int x = W * row; x < W * (row + 12); x++)
			base[x] = 0xff142036;
		busy[i] = 1;
		wl_surface_attach(s, bo[i], 0, 0);
		wl_surface_damage(s, 0, 0, W, H);
		struct wp_presentation_feedback *f = wp_presentation_feedback(presentation, s);
		CHECK(f && !wp_presentation_feedback_add_listener(f, &listener, NULL));
		wl_surface_commit(s);
		while (frames == n)
			CHECK(wl_display_dispatch(d) >= 0);
		if (!(frames % 60))
			fprintf(stderr, "wayland sample frame=%d monotonic_ns=%llu\n", frames,
				(unsigned long long)previous);
		if (hold_ms && frames == 60)
			usleep(hold_ms * 1000);
		if (delay_ms)
			usleep(delay_ms * 1000);
	}
	xdg_toplevel_destroy(t);
	xdg_surface_destroy(xs);
	wl_surface_destroy(s);
	for (int i = 0; i < 2; i++)
		wl_buffer_destroy(bo[i]);
	munmap(map, 2 * BYTES);
	wp_presentation_destroy(presentation);
	xdg_wm_base_destroy(shell);
	wl_shm_destroy(shm);
	wl_compositor_destroy(compositor);
	wl_registry_destroy(r);
	CHECK(wl_display_roundtrip(d) >= 0);
	wl_display_disconnect(d);
	printf("HBUF-WAYLAND-PASS feedback=%d discarded=0 last_seq=%llu\n",
	       frames, (unsigned long long)last_seq);
	return 0;
}
