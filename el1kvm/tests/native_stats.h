/* SPDX-License-Identifier: GPL-2.0 */
/* Read a complete binary KVM stats snapshot per sample. Offsets come from
 * the live descriptors, so optional counters may differ across builds. */
#ifndef SH_TEST_NATIVE_STATS_H
#define SH_TEST_NATIVE_STATS_H
#include <assert.h>
#include <linux/kvm.h>
#include <stdint.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

struct native_stats {
	int fd;
	struct kvm_stats_header header;
	uint64_t data[128];
};

static void stats_open(struct native_stats *s, int cpu)
{
	struct kvm_stats_header *h = &s->header;

	s->fd = ioctl(cpu, KVM_GET_STATS_FD, 0);
	assert(s->fd >= 0 && pread(s->fd, h, sizeof(*h), 0) == sizeof(*h));
	assert(h->name_size && h->name_size <= 64 && h->num_desc && h->num_desc <= 128);
}

static int stats_index(struct native_stats *s, const char *key)
{
	const struct kvm_stats_header *h = &s->header;
	struct kvm_stats_desc desc;
	char name[64];

	for (unsigned int i = 0; i < h->num_desc; i++) {
		off_t off = h->desc_offset + i * (sizeof(desc) + h->name_size);

		assert(pread(s->fd, &desc, sizeof(desc), off) == sizeof(desc));
		assert(pread(s->fd, name, h->name_size, off + sizeof(desc)) == h->name_size);
		assert(!name[h->name_size - 1]);
		if (!strcmp(name, key)) {
			assert(desc.size == 1 && !(desc.offset % 8) && desc.offset / 8 < h->num_desc);
			return desc.offset / 8;
		}
	}
	return -1;
}

static void stats_snapshot(struct native_stats *s)
{
	ssize_t bytes = s->header.num_desc * sizeof(s->data[0]);

	assert(pread(s->fd, s->data, bytes, s->header.data_offset) == bytes);
}
#endif
