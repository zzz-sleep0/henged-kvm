// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include <stdint.h>
int image_offset(int fd, uint64_t *bytes, uint64_t *base);
int disk_command(int argc, char **argv);
int selected_disk(char path[128]);
#include <stddef.h>
int disk_initrd(int fd, void **archive, size_t *length);
