/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef HOSTED_CONTROL_H
#define HOSTED_CONTROL_H

#include "../../abi/hosted-memory.h"
#include "force.h"
#include "upload.h"

/* The caller serializes these transitions with the same mutex as the worker. */
enum phase { IDLE, QUEUED, RUNNING, STOPPING, DONE, UPLOADING };
enum operation { OP_NONE, OP_CHECK, OP_VERIFY, OP_STAGE, OP_POPULATE, OP_RELEASE, OP_UPLOAD, OP_DRY, OP_RUN, OP_LINUX_DRY, OP_LINUX_RUN, OP_LINUX_BOOT_DRY, OP_LINUX_BOOT, OP_IRQ_RUN };
static const char * const operations[] = {
	"none", "check", "verify", "stage", "populate", "release", "upload",
	"dry", "run", "linux-dry", "linux-run", "linux-boot-dry", "linux-boot",
	"irq-run"
};

struct guest_files {
	struct guest_upload *upload;
	const struct firmware *refs[GUEST_FILE_COUNT];
	struct hosted_map ram;
};

struct preflight_state {
	enum phase phase;
	enum operation op;
	unsigned int verified;
	int rc;
	char stage[24];
	char file[32];
	char detail[32];
	bool closing;
	unsigned int force_reason;
	struct guest_upload *incoming;
	struct guest_files staged;
};

static inline void drop_files(struct guest_files *set)
{
	unsigned int i;

	guest_ram_release(&set->ram);
	for (i = 0; i < GUEST_FILE_COUNT; i++) {
		if (!set->upload && set->refs[i])
			release_firmware(set->refs[i]);
		set->refs[i] = NULL;
	}
	discard_upload(set->upload);
	set->upload = NULL;
}

static inline bool cancelled(const struct preflight_state *s)
{
	return s->closing || s->phase == STOPPING;
}

static inline int upload_chunk(struct preflight_state *s, struct file *writer,
			       const struct guest_file *files, size_t total,
			       const char *buf, long long pos, size_t len)
{
	int rc;

	if (s->closing)
		return -ESHUTDOWN;
	if (s->phase != IDLE && s->phase != DONE && s->phase != UPLOADING)
		return -EBUSY;
	if (s->staged.refs[0])
		return -EALREADY;
	rc = append_upload(&s->incoming, writer, files, total, buf, pos, len);
	if (rc)
		return rc;
	s->op = OP_UPLOAD;
	s->phase = UPLOADING;
	s->rc = -EINPROGRESS;
	s->verified = 0;
	return 0;
}

/* A queued verifier owns the whole immutable stream even on cancellation. */
static inline void take_upload(struct preflight_state *s, struct guest_files *pending)
{
	struct guest_upload *u = s->incoming;

	if (u) {
		fput(u->writer);
		u->writer = NULL;
		pending->upload = u;
		s->incoming = NULL;
	}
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
		if (s->force_reason != HOSTED_FORCE_NONE)
			return -EALREADY;
		if (s->phase == UPLOADING) {
			discard_upload(s->incoming);
			s->incoming = NULL;
			s->phase = DONE;
			s->rc = -ECANCELED;
			return 0;
		}
		s->phase = STOPPING;
		s->force_reason = HOSTED_FORCE_STOP;
		return 0;
	}
	if (sysfs_streq(buf, "irq run")) {
		op = OP_IRQ_RUN;
	} else if (sysfs_streq(buf, "linux boot dry")) {
		op = OP_LINUX_BOOT_DRY;
	} else if (sysfs_streq(buf, "linux boot")) {
		op = OP_LINUX_BOOT;
	} else if (sysfs_streq(buf, "linux run")) {
		op = OP_LINUX_RUN;
	} else if (sysfs_streq(buf, "linux dry") || sysfs_streq(buf, "linux")) {
		op = OP_LINUX_DRY;
	} else if (sysfs_streq(buf, "dry")) {
		op = OP_DRY;
	} else if (sysfs_streq(buf, "run")) {
		op = OP_RUN;
	} else {
		for (op = OP_CHECK; op <= OP_RELEASE; op++)
			if (sysfs_streq(buf, operations[op]))
				break;
		if (op > OP_RELEASE)
			return -EINVAL;
	}
	if (s->phase == UPLOADING) {
		if (op != OP_STAGE && op != OP_VERIFY && op != OP_RELEASE)
			return -EBUSY;
		if (op != OP_RELEASE && s->incoming->received != s->incoming->total)
			return -ENODATA;
	} else if (busy) {
		return -EBUSY;
	}
	if (op == OP_RELEASE) {
		if (!s->staged.refs[0] && !s->incoming)
			return -EALREADY;
		discard_upload(s->incoming);
		s->incoming = NULL;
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
		} else if (op == OP_LINUX_DRY || op == OP_LINUX_RUN ||
			   op == OP_LINUX_BOOT_DRY || op == OP_LINUX_BOOT) {
			if (!s->staged.refs[0] || !s->staged.ram.count)
				return -ENODATA;
		} else if (op != OP_CHECK && op != OP_DRY && op != OP_RUN &&
			   op != OP_IRQ_RUN &&
			   s->staged.refs[0]) {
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
	s->force_reason = HOSTED_FORCE_NONE;
}

#endif
