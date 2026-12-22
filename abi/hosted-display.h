/* SPDX-License-Identifier: GPL-2.0 WITH Linux-syscall-note */
#ifndef HOSTED_DISPLAY_PROTOCOL_H
#define HOSTED_DISPLAY_PROTOCOL_H
#include <stdint.h>

/* Private, connected AF_UNIX SOCK_SEQPACKET between the trusted Android
 * buffer owner and a foreground VMM. One message per packet, native endian.
 * Unused fields are zero. No strings, native handles or Guest addresses.
 */
#define HD_VERSION 1U
#define HD_FENCE 1U /* exactly one SCM_RIGHTS sync_file, otherwise already done */
#define HD_POST_LATCH 2U /* HD_LATCH with a fence for presentation after a confirmed latch */

enum hd_type {
	HD_INPUT = 6, /* width=event, height and pitch=arguments */
	HD_HELLO = 1,   /* owner -> VMM, before exec: linear BGRA8888 layout */
	HD_PRESENT = 2, /* VMM -> owner, token zero means detach */
	HD_LATCH = 3,   /* owner -> VMM, new (serial, token) has taken effect */
	HD_REPLAY = 5,  /* initial headless front, release only */
	HD_RELEASE = 4, /* owner -> VMM, retired (serial, token) safe to write */
};

struct hd_message {
	uint32_t version, type;
	uint64_t serial;
	union {
		uint64_t token; /* boot epoch << 32 | (slot index + 1) */
		uint64_t refresh_hz; /* HD_HELLO only, zero for the default mode */
	};
	uint32_t width, height, pitch, count; /* HELLO only, pitch in bytes */
	uint32_t flags, reserved;
};
_Static_assert(sizeof(struct hd_message) == 48, "display wire layout");
#endif
