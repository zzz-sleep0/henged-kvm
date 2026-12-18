/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef HOSTED_UPLOAD_H
#define HOSTED_UPLOAD_H

#include "vm.h"

/* Fixed layout checked in the final ELF by scripts/bundle-ko.py. */
struct guest_file {
	char name[32];
	size_t size;
	unsigned char digest[32];
};

/* Pointers in views must stay valid when a guest_files set changes owners. */
struct guest_upload {
	struct file *writer;
	size_t received, total;
	void *initrd;
	size_t initrd_size;
	char append[HKVM_APPEND_MAX];
	struct firmware views[GUEST_FILE_COUNT];
	unsigned char bytes[];
};

static inline void discard_upload(struct guest_upload *upload)
{
	if (!upload)
		return;
	if (upload->writer)
		fput(upload->writer);
	if (upload->initrd)
		vfree(upload->initrd);
	vfree(upload);
}

/* The caller holds the control mutex. Only the module supplies the sizes. */
static inline int append_upload(struct guest_upload **incoming, struct file *writer,
				const struct guest_file *files, size_t total,
				const char *data, long long pos, size_t len)
{
	struct guest_upload *u = *incoming;
	unsigned int i;
	size_t off = 0;

	if (u && u->writer != writer)
		return -EBUSY;
	if (!len || pos < 0 || (size_t)pos != (u ? u->received : 0))
		return -EINVAL;
	if ((size_t)pos > total || len > total - (size_t)pos)
		return -EFBIG;
	if (!u) {
		if (!guest_has_room((total + HOSTED_PAGE_SIZE - 1) >> HOSTED_PAGE_SHIFT))
			return -ENOMEM;
		u = vzalloc(sizeof(*u) + total);
		if (!u)
			return -ENOMEM;
		for (i = 0; i < GUEST_FILE_COUNT; i++) {
			u->views[i].size = files[i].size;
			u->views[i].data = u->bytes + off;
			off += files[i].size;
		}
		u->total = total;
		u->writer = get_file(writer);
		*incoming = u;
	}
	memcpy(u->bytes + u->received, data, len);
	u->received += len;
	return 0;
}

#endif /* HOSTED_UPLOAD_H */
