// SPDX-License-Identifier: GPL-2.0
/* The VM mutex serializes bitmap changes, memslot updates and installation
 * of writable PTEs. Native stores can continue while their bit stays set. */
#ifdef __KERNEL__
#include <linux/kernel.h>
#include <linux/mm.h>
#include <linux/slab.h>
#include <linux/uaccess.h>
#else
#include <stdlib.h>
#include "tests/uaccess.h"
#endif
#include "uapi.h"

static __u64 *sh_alloc_words(size_t n)
{
#ifdef __KERNEL__
	return kvcalloc(n, sizeof(__u64), GFP_KERNEL_ACCOUNT);
#else
	return calloc(n, sizeof(__u64));
#endif
}

static void sh_free_words(__u64 *words)
{
#ifdef __KERNEL__
	kvfree(words);
#else
	free(words);
#endif
}

static size_t sh_word_count(__u64 pages)
{
	return (pages + 63) / 64;
}

void sh_drop_dirty(struct sh_vm *vm)
{
	unsigned int i;

	for (i = 0; i < SH_MEMSLOTS; i++) {
		sh_free_words(vm->dirty[i]);
		vm->dirty[i] = NULL;
	}
}

/* Called only after all slot checks pass. A move preserves the bitmap since
 * its bits are relative to the unchanged backing memory, not absolute IPAs.
 */
int sh_configure_dirty(struct sh_vm *vm, const struct kvm_userspace_memory_region *mem)
{
	__u64 **bitmap = &vm->dirty[mem->slot];
	__u64 pages = mem->memory_size / PAGE_SIZE;
	size_t n = sh_word_count(pages);

	if (!pages || !(mem->flags & KVM_MEM_LOG_DIRTY_PAGES)) {
		sh_free_words(*bitmap);
		*bitmap = NULL;
	} else if (!*bitmap) {
		*bitmap = sh_alloc_words(n);
		if (!*bitmap)
			return -ENOMEM;
		if (vm->dirty_mode & KVM_DIRTY_LOG_INITIALLY_SET) {
			memset(*bitmap, 0xff, n * sizeof(__u64));
			if (pages % 64)
				(*bitmap)[n - 1] = (1ULL << (pages % 64)) - 1;
		}
	}
	return 0;
}

/* Called after a successful user copy. first is a slot-relative page
 * index aligned to 64. Padding bits are always zero in the live bitmap. */
static void sh_clear_words(struct sh_vm *vm, unsigned int slot, __u64 first,
			   size_t n, const __u64 *mask)
{
	__u64 *bitmap = vm->dirty[slot] + first / 64;
	size_t i;

	for (i = 0; i < n; i++) {
		__u64 bits = bitmap[i] & (mask ? mask[i] : ~0ULL);

		if (!bits)
			continue;
#ifdef SH_EL1
		sh_el1_reprotect(vm->el1, (vm->slots[slot].guest_phys_addr >> PAGE_SHIFT) +
				 first + 64 * i, bits);
		cond_resched();
#endif
		bitmap[i] &= ~bits;
	}
}

int sh_get_dirty(struct sh_vm *vm, const struct kvm_dirty_log *log)
{
	__u64 *bitmap;
	size_t n;

	if (log->slot >= SH_MEMSLOTS)
		return -EINVAL;
	bitmap = vm->dirty[log->slot];
	if (!bitmap)
		return -ENOENT;
	n = sh_word_count(vm->slots[log->slot].memory_size / PAGE_SIZE);
	/* A failed copy must not lose a guest write. Manual GET leaves both
	 * the bits and the native mappings alone. */
	if (copy_to_user(log->dirty_bitmap, bitmap, n * sizeof(*bitmap)))
		return -EFAULT;
	if (!(vm->dirty_mode & KVM_DIRTY_LOG_MANUAL_PROTECT_ENABLE))
		sh_clear_words(vm, log->slot, 0, n, NULL);
	return 0;
}

int sh_clear_dirty(struct sh_vm *vm, const struct kvm_clear_dirty_log *log)
{
	__u64 pages, first = log->first_page, count = log->num_pages;
	__u64 *mask;
	size_t n;

	if (log->slot >= SH_MEMSLOTS || (first & 63))
		return -EINVAL;
	if (!vm->dirty[log->slot])
		return -ENOENT;
	pages = vm->slots[log->slot].memory_size / PAGE_SIZE;
	if (first > pages || count > pages - first || (count != pages - first && (count & 63)))
		return -EINVAL;
	if (!count)
		return 0;
	n = sh_word_count(count);
	mask = sh_alloc_words(n);
	if (!mask)
		return -ENOMEM;
	if (copy_from_user(mask, log->dirty_bitmap, n * sizeof(__u64))) {
		sh_free_words(mask);
		return -EFAULT;
	}
	sh_clear_words(vm, log->slot, first, n, mask);
	sh_free_words(mask);
	return 0;
}
