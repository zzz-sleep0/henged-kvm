/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef HOSTED_UPLOAD_H
#define HOSTED_UPLOAD_H

#include "vm.h"

/* The complete firmware stays with the VM, including across a warm reset.
 * Views point into this allocation and survive ownership transfers.
 */
struct guest_upload {
	size_t total;
	struct hkvm_layout layout;
	void *initrd;
	size_t initrd_size;
	char append[HKVM_APPEND_MAX];
	struct firmware views[GUEST_FILE_COUNT];
	unsigned char bytes[];
};

static inline void discard_upload(struct guest_upload *u)
{
	if (!u)
		return;
	if (u->initrd)
		vfree(u->initrd);
	vfree(u);
}

static inline int allocate_upload(struct guest_upload **out, unsigned long long total)
{
	struct guest_upload *u;
	size_t bytes;

	if (total < sizeof(struct hkvm_layout) || total > HKVM_INPUT_MAX)
		return -EMSGSIZE;
	bytes = sizeof(*u) + total;
	if (!guest_has_room((bytes + HOSTED_PAGE_SIZE - 1) >> HOSTED_PAGE_SHIFT))
		return -ENOMEM;
	u = vzalloc(bytes);
	if (!u)
		return -ENOMEM;
	u->total = total;
	*out = u;
	return 0;
}

/* Bound the three reserved RAM slots and every write into the private DTB.
 * The trailer can be unaligned, in particular after a text System.map.
 */
static inline int split_upload(struct guest_upload *u)
{
	struct hkvm_layout *l = &u->layout;
	const unsigned char *p = u->bytes;

	memcpy(l, p + u->total - sizeof(*l), sizeof(*l));
	if (l->image < HOSTED_PAGE_SIZE || l->image > HKVM_IMAGE_MAX ||
	    !l->symbols || l->symbols > HKVM_SYMBOLS_MAX ||
	    l->dtb < HKVM_APPEND_MAX + 1 || l->dtb > HKVM_DTB_MAX ||
	    l->image + l->symbols + l->dtb + sizeof(*l) != u->total)
		return -EMSGSIZE;
	if (l->reg > l->dtb - 16 || l->seed > l->dtb - 32 ||
	    l->start > l->dtb - 8 || l->end > l->dtb - 8 ||
	    l->append > l->dtb - HKVM_APPEND_MAX - 1 || l->cpus >= l->dtb)
		return -ERANGE;
	u->views[GUEST_IMAGE] = (struct firmware){ .data = p, .size = l->image };
	p += l->image;
	u->views[GUEST_SYMBOLS] = (struct firmware){ .data = p, .size = l->symbols };
	p += l->symbols;
	u->views[GUEST_DTB] = (struct firmware){ .data = p, .size = l->dtb };
	return 0;
}

#endif /* HOSTED_UPLOAD_H */
