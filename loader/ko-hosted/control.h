/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef HOSTED_CONTROL_H
#define HOSTED_CONTROL_H

#include "../../abi/hosted-memory.h"

/* The caller serializes these transitions with the same mutex as the worker. */
enum phase { IDLE, QUEUED, RUNNING, STOPPING, DONE };
enum operation { OP_NONE, OP_CHECK, OP_VERIFY, OP_STAGE, OP_POPULATE, OP_RELEASE };
static const char * const operations[] = {
	"none", "check", "verify", "stage", "populate", "release"
};

enum { GUEST_IMAGE, GUEST_SYMBOLS, GUEST_DTB, GUEST_FILE_COUNT };
struct guest_files {
	const struct firmware *refs[GUEST_FILE_COUNT];
	struct hosted_map ram;
};

struct preflight_state {
	enum phase phase;
	enum operation op;
	unsigned int verified;
	int rc;
	bool closing;
	struct guest_files staged;
};

static inline void drop_files(struct guest_files *set)
{
	unsigned int i;

	guest_ram_release(&set->ram);
	for (i = 0; i < GUEST_FILE_COUNT; i++) {
		if (set->refs[i])
			release_firmware(set->refs[i]);
		set->refs[i] = NULL;
	}
}

static inline bool cancelled(const struct preflight_state *s)
{
	return s->closing || s->phase == STOPPING;
}

/* sysfs supplies a NUL-terminated buffer. Reject any embedded terminator. */
static inline int submit(struct preflight_state *s, const char *buf, size_t count,
			 int (*enqueue)(void))
{
	enum operation op;
	bool busy = s->phase != IDLE && s->phase != DONE;
	int rc;

	if (s->closing)
		return -ESHUTDOWN;
	if (!count || memchr(buf, '\0', count))
		return -EINVAL;
	if (sysfs_streq(buf, "stop") || sysfs_streq(buf, "linux stop")) {
		if (!busy)
			return -EALREADY;
		s->phase = STOPPING;
		return 0;
	}
	if (sysfs_streq(buf, "run") || sysfs_streq(buf, "linux run") ||
	    sysfs_streq(buf, "dry") || sysfs_streq(buf, "linux dry") ||
	    sysfs_streq(buf, "linux"))
		return -EOPNOTSUPP;
	for (op = OP_CHECK; op <= OP_RELEASE; op++)
		if (sysfs_streq(buf, operations[op]))
			break;
	if (op > OP_RELEASE)
		return -EINVAL;
	if (busy)
		return -EBUSY;
	if (op == OP_RELEASE) {
		if (!s->staged.refs[0])
			return -EALREADY;
		drop_files(&s->staged);
		s->phase = DONE;
		s->rc = 0;
	} else {
		/* A second request could pick up the same cached firmware. */
		if (op == OP_POPULATE) {
			if (!s->staged.refs[0])
				return -ENODATA;
			if (s->staged.ram.count)
				return -EALREADY;
		} else if (op != OP_CHECK && s->staged.refs[0]) {
			return -EALREADY;
		}
		rc = enqueue();
		if (rc)
			return rc;
		s->phase = QUEUED;
		s->rc = -EINPROGRESS;
	}
	s->op = op;
	s->verified = 0;
	return 0;
}

/* Move all references together, or dispose of every partial acquisition. */
static inline void finish(struct preflight_state *s, struct guest_files *pending, int rc)
{
	unsigned int i;

	if (cancelled(s))
		rc = -ECANCELED;
	if (!rc && s->op == OP_STAGE) {
		for (i = 0; i < GUEST_FILE_COUNT; i++)
			if (!pending->refs[i])
				rc = -ENODATA;
	}
	if (!rc && s->op == OP_STAGE) {
		s->staged = *pending;
		*pending = (struct guest_files){};
	} else {
		if (!rc && s->op == OP_POPULATE) {
			if (hosted_map_valid(&pending->ram) &&
			    pending->ram.count == pending->ram.capacity) {
				s->staged.ram = pending->ram;
				pending->ram = (struct hosted_map){};
			} else {
				rc = -ENODATA;
			}
		}
		drop_files(pending);
	}
	s->rc = rc;
	s->phase = DONE;
}

#endif
