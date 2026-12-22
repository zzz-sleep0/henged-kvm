// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include <stdbool.h>
#include <sys/types.h>

struct gpu_backend;
struct placement {
	char group[2][256];
};

struct foreground {
	struct gpu_backend *gpu;
	pid_t broker;
	int viewer;
	unsigned util_min;
	bool visible, moved;
	struct placement original;
};

void foreground_init(struct foreground *fg, struct gpu_backend *gpu, pid_t broker, int viewer);
void foreground_event(struct foreground *fg);
void foreground_finish(struct foreground *fg);
