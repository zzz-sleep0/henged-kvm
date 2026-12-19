/* SPDX-License-Identifier: GPL-2.0-only */
#pragma once
#include <stdbool.h>
#include "../abi/hosted-uapi.h"

#define HOSTED_DEFAULT_MIB 512U
#define HOSTED_DNS_SIZE 64

struct launch {
	struct hkvm_config cfg;
	const char *device, *input, *disk, *dns;
	bool writable;
	const char *kernel, *initrd, *append;
	bool kgsl;
	struct buffer_table *buffers;
	const char *vm_name;
};

struct snapshot {
	char line[sizeof(struct hkvm_status)];
	unsigned long long seq;
};

int read_snapshot(int fd, struct snapshot *s);
const char *status_value(const struct snapshot *s, const char *key);
bool status_is(const struct snapshot *s, const char *key, const char *expected);
bool topology(struct hkvm_config *cfg, const char *pins);
int default_network(char server[HOSTED_DNS_SIZE]);
int hosted_action(const struct launch *options, const char *action, const struct snapshot *guard);
int hosted_menu(const char *device);
unsigned viewer_uid(void);
void hosted_usage(void);
int manage_disk(const char *device, bool grow);
int vm_command(const char *action, const char *name);
