/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef HOSTED_CONTROL_H
#define HOSTED_CONTROL_H

#include "../../abi/hosted-uapi.h"
#include "vm.h"
#include "upload.h"

/* The caller serializes these transitions with the same mutex as the worker. */
enum phase { IDLE, QUEUED, RUNNING, STOPPING, DONE, UPLOADING };
enum operation { OP_NONE, OP_CHECK, OP_VERIFY, OP_STAGE, OP_POPULATE, OP_RELEASE, OP_UPLOAD, OP_DRY, OP_RUN, OP_LINUX_DRY, OP_LINUX_RUN, OP_LINUX_BOOT_DRY, OP_LINUX_BOOT, OP_IRQ_RUN };
static const char * const operations[] = {
	"none", "check", "verify", "stage", "populate", "release", "upload",
	"dry", "run", "linux-dry", "linux-run", "linux-boot-dry", "linux-boot",
	"irq-run"
};

struct preflight_state {
	hosted_u64 sequence;
	enum phase phase;
	enum operation op;
	unsigned int verified;
	int rc;
	char stage[24];
	char file[32];
	char detail[32];
	bool closing;
	struct hosted_vm *vm;
	struct guest_upload *incoming;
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
	if (hosted_vm_state(s->vm) != HOSTED_VM_EMPTY)
		return -EALREADY;
	rc = append_upload(&s->incoming, writer, files, total, buf, pos, len);
	if (rc)
		return rc;
	if (!pos)
		s->sequence++;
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
		if (u->writer)
			fput(u->writer);
		u->writer = NULL;
		pending->upload = u;
		s->incoming = NULL;
	}
}

/* A VMM may condition a write on the last observed control sequence.
 * Legacy commands share this sequence. Never parse a truncated number.
 */
static inline int control_prefix(const struct preflight_state *s,
				 const char **buf, size_t *count)
{
	const char *p = *buf;
	hosted_u64 seq = 0;
	const size_t prefix = sizeof(HOSTED_CONTROL_PREFIX) - 1;
	size_t i = prefix;

	if (s->closing)
		return -ESHUTDOWN;
	if (!*count || memchr(p, '\0', *count))
		return -EINVAL;
	if (*count < prefix || memcmp(p, HOSTED_CONTROL_PREFIX, prefix))
		return 0;
	while (i < *count && p[i] >= '0' && p[i] <= '9') {
		unsigned int digit = p[i++] - '0';

		if (seq > (~0ULL - digit) / 10)
			return -EINVAL;
		seq = seq * 10 + digit;
	}
	if (i == prefix || i + 1 >= *count || p[i] != ' ')
		return -EINVAL;
	if (seq != s->sequence)
		return -ESTALE;
	*buf += i + 1;
	*count -= i + 1;
	return 0;
}

static inline bool running_guest(const struct preflight_state *s)
{
	return s->phase == RUNNING && s->op == OP_LINUX_BOOT &&
	       s->vm->vcpus[0].state == HOSTED_VCPU_RUNNING &&
	       s->vm->vcpus[0].request == HOSTED_FORCE_NONE;
}

/* Called after control_prefix has validated the management command. */
static inline int submit(struct preflight_state *s, const char *buf,
			 int (*enqueue)(void))
{
	enum operation op;
	bool busy = s->phase != IDLE && s->phase != DONE;
	int rc;

	if (sysfs_streq(buf, "stop") || sysfs_streq(buf, "linux stop")) {
		if (!busy || s->phase == STOPPING)
			return -EALREADY;
		if (s->vm->vcpus[0].request != HOSTED_FORCE_NONE)
			return -EALREADY;
		if (s->phase == UPLOADING) {
			discard_upload(s->incoming);
			s->incoming = NULL;
			s->phase = DONE;
			s->rc = -ECANCELED;
			return 0;
		}
		s->phase = STOPPING;
		if (s->op == OP_RUN || s->op == OP_IRQ_RUN ||
		    s->op == OP_LINUX_RUN || s->op == OP_LINUX_BOOT)
			hosted_vcpu_kick(&s->vm->vcpus[0], HOSTED_FORCE_STOP);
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
		if (hosted_vm_state(s->vm) == HOSTED_VM_EMPTY && !s->incoming)
			return -EALREADY;
		discard_upload(s->incoming);
		s->incoming = NULL;
		drop_files(&s->vm->files);
		s->phase = DONE;
		s->rc = 0;
	} else {
		/* A second request could pick up the same cached firmware. */
		if (op == OP_POPULATE) {
			if (hosted_vm_state(s->vm) == HOSTED_VM_EMPTY)
				return -ENODATA;
			if (hosted_vm_state(s->vm) == HOSTED_VM_READY)
				return -EALREADY;
		} else if (op == OP_LINUX_DRY || op == OP_LINUX_RUN ||
			   op == OP_LINUX_BOOT_DRY || op == OP_LINUX_BOOT) {
			if (hosted_vm_state(s->vm) != HOSTED_VM_READY)
				return -ENODATA;
		} else if (op != OP_CHECK && op != OP_DRY && op != OP_RUN &&
			   op != OP_IRQ_RUN &&
			   hosted_vm_state(s->vm) != HOSTED_VM_EMPTY) {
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

/* Check, dispatch and advance the sequence in one critical section. */
static inline int control_write(struct preflight_state *s, const char *buf, size_t len,
				int (*force)(const char *, size_t), int (*enqueue)(void))
{
	int rc = control_prefix(s, &buf, &len);

	if (rc)
		return rc;
	rc = force ? force(buf, len) : -ENOENT;
	if (rc == -ENOENT)
		rc = submit(s, buf, enqueue);
	if (!rc)
		s->sequence++;
	return rc;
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
		s->vm->files = *pending;
		*pending = (struct guest_files){};
	} else {
		if (!rc && s->op == OP_POPULATE) {
			if (hosted_map_valid(&pending->ram) &&
			    pending->ram.count == pending->ram.capacity) {
				s->vm->files.ram = pending->ram;
				pending->ram = (struct hosted_map){};
			} else {
				rc = -ENODATA;
			}
		}
		drop_files(pending);
	}
	s->rc = rc;
	s->phase = DONE;
	s->vm->vcpus[0].request = HOSTED_FORCE_NONE;
}

#endif
