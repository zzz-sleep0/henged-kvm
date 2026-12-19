// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "profile.h"
void background_start(int *device, int preloaded, int custom_disk, const char *name, const struct profile *profile);
void wait_shutdown(void);
void console_log(void);
void menu_log(const char *name);
void console_send(const char *line);
void check_bundle(void);
void init_bundle(void);
