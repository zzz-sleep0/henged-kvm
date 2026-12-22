// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "manager.h"

struct profile {
	char disk[4096], kernel[4096], initrd[4096], append[HKVM_APPEND_MAX];
	char dns[HOSTED_DNS_SIZE], pins[128];
	unsigned ram, rw;
	bool kgsl, vdrm;
};

int runtime_write(int fd, const char *name, const struct profile *p);
int runtime_read(long owner, char name[66], struct profile *p);
int runtime_import(long owner, const char *name, const struct profile *p);
bool profile_references(const char *path);
int profile_save(const char *name, const struct profile *p, bool replace);
int profile_load(const char *name, struct profile *p);
unsigned profile_uclamp(const char *name);
int profile_remove(const char *name);
int profile_list(void);
