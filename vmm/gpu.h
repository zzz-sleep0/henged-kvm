/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef HOSTED_VMM_GPU_H
#define HOSTED_VMM_GPU_H
#include <sys/types.h>
#include "../abi/hosted-gpu.h"

struct buffer_table;
struct gpu_backend;
int gpu_probe_device(void);
struct gpu_backend *gpu_backend_new(int transport, const struct buffer_table *buffers);
int gpu_request(struct gpu_backend *gpu, struct hgpu_packet *p, __u64 serial);
unsigned gpu_worker_pids(const struct gpu_backend *gpu, pid_t *pids, unsigned capacity);
void gpu_foreground_hint(struct gpu_backend *gpu, unsigned minimum);
int gpu_backend_free(struct gpu_backend *gpu);
#endif
