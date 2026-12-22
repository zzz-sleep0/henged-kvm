// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
bool squash_disk(const char *path);
int image_offset(int fd, uint64_t *bytes, uint64_t *base);
int disk_command(int argc, char **argv);
int selected_disk(char path[128]);
int disk_initrd(int fd, void **archive, size_t *length);
int root_view(int fd, uint64_t *bytes, uint64_t *base);
int rootfs_export(const char *src, const char *out);
int rootfs_import(const char *src, const char *out, const char *size, bool account);
struct stat;
int lock_import(int fd);
int check_import(int fd, const struct stat *before);
int rootfs_account(void);
bool disk_name_valid(const char *name);
int change_shadow(const char *path,const char *user,const char *secret);
int disk_command_print(int argc,char **argv,const char *active,void (*print)(const char *,...));
bool disk_library_private(void);
