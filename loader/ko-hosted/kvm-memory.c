// SPDX-License-Identifier: GPL-2.0-only
/* KVM memory slots supplied by the creating mm. No host physical address
 * is derived from a guest number. A slot describes a range, not a pin. */
#include <linux/nospec.h>
#include "kvm-internal.h"

bool henge_overlaps_ram(struct henge_vm *vm, u64 addr, u64 size, int skip)
{
	unsigned int i;

	for (i = 0; i < vm->nr_slots; i++) {
		const struct kvm_userspace_memory_region *s = &vm->slots[i];

		if (i != skip && s->memory_size && addr < s->guest_phys_addr + s->memory_size &&
		    s->guest_phys_addr < addr + size)
			return true;
	}
	return false;
}

static bool overlaps(u64 base, u64 len, u64 start, u64 size)
{
	return base != U64_MAX && start < base + len && base < start + size;
}

bool henge_overlaps_devices(struct henge_vm *vm, u64 start, u64 size)
{
	return overlaps(vm->bus.dist, SZ_64K, start, size) ||
	       overlaps(vm->bus.redist, SZ_128K, start, size) ||
	       overlaps(vm->bus.its.base, SZ_128K, start, size);
}

int henge_set_slot(struct henge_vm *vm, void __user *arg)
{
	struct kvm_userspace_memory_region in, *old;
	u64 start, size;

	if (copy_from_user(&in, arg, sizeof(in)))
		return -EFAULT;
	if (in.slot >= HENGE_SLOTS || (in.flags & ~KVM_MEM_READONLY))
		return -EINVAL;
	old = &vm->slots[array_index_nospec(in.slot, HENGE_SLOTS)];
	start = in.guest_phys_addr;
	size = in.memory_size;
	if (!size) {
		if (!old->memory_size)
			return -EINVAL;
		memset(old, 0, sizeof(*old));
		hv_slots_changed(&vm->cpu, &vm->bus);
		return 0;
	}
	if (((start | size | in.userspace_addr) & (PAGE_SIZE - 1)) ||
	    start >= vm->ipa_limit || size > vm->ipa_limit - start ||
	    in.userspace_addr >= TASK_SIZE || size > TASK_SIZE - in.userspace_addr ||
	    !access_ok(u64_to_user_ptr(in.userspace_addr), size))
		return -EINVAL;
	if (old->memory_size && (size != old->memory_size || in.userspace_addr != old->userspace_addr ||
	    in.flags != old->flags))
		return -EINVAL;
	if (henge_overlaps_ram(vm, start, size, in.slot) ||
	    henge_overlaps_devices(vm, start, size))
		return -EEXIST;
	*old = in;
	vm->nr_slots = max(vm->nr_slots, in.slot + 1);
	hv_slots_changed(&vm->cpu, &vm->bus);
	return 0;
}

static void drop_pin(struct dbt_pin *p)
{
	if (p->page) {
		p->base = NULL;
		unpin_user_pages_dirty_lock(&p->page, 1, p->write);
		p->page = NULL;
	}
}

void henge_unpin(struct henge_vm *vm)
{
	unsigned int i;

	for (i = 0; i < DBT_PINS; i++)
		drop_pin(&vm->pins[i]);
	for (i = 0; i < HENGE_RETIRED; i++)
		drop_pin(&vm->retired[i]);
}

static struct kvm_userspace_memory_region *find_slot(struct henge_vm *vm, u64 pa)
{
	struct kvm_userspace_memory_region *s = &vm->slots[vm->last_slot];
	unsigned int i;

	if (pa - s->guest_phys_addr < s->memory_size)
		return s;
	for (i = 0; i < vm->nr_slots; i++) {
		s = &vm->slots[i];
		if (pa - s->guest_phys_addr < s->memory_size) {
			vm->last_slot = i;
			return s;
		}
	}
	return NULL;
}

/* The VM lock protects the cache and slot list. Flush before dropping the
 * lock, including on faults and signals. Never cache a failed lookup. */
unsigned char *henge_map(struct dbt_bus *bus, u64 pa, bool write, bool *mmio)
{
	struct henge_vm *vm = container_of(bus, struct henge_vm, bus);
	u64 gpa = pa & PAGE_MASK;
	struct dbt_pin *pin = dbt_pin_find(bus, gpa);
	struct kvm_userspace_memory_region *s;
	struct page *page;
	unsigned long addr;
	int rc;

	if (pin && (!write || pin->write))
		goto found;
	if (pa >= vm->ipa_limit)
		return NULL;
	s = find_slot(vm, pa);
	if (!s || (write && (s->flags & KVM_MEM_READONLY))) {
		*mmio = true;
		return NULL;
	}
	addr = s->userspace_addr + (gpa - s->guest_phys_addr);
	rc = pin_user_pages_fast(addr, 1, write ? FOLL_WRITE : 0, &page);
	if (rc != 1) {
		if (!vm->cpu.preparing)
			vm->memory_error = rc < 0 ? rc : -EFAULT;
		return NULL;
	}
	if (is_zone_device_page(page)) {
		unpin_user_page(page);
		if (!vm->cpu.preparing)
			vm->memory_error = -EFAULT;
		return NULL;
	}
	vm->result.pin_acquires++;
	if (!pin)
		pin = dbt_pin_replace(bus, gpa);
	if (pin->page) {
		/* A split transfer still needs its first pointer during the
		 * second four-level walk and leaf lookup. Defer eviction for
		 * more than five subsequent lookups, even on hash collisions. */
		struct dbt_pin *retired = &vm->retired[vm->next++ % HENGE_RETIRED];

		if (pin->gpa == gpa)
			vm->result.pin_upgrades++;
		else
			vm->result.pin_evictions++;
		drop_pin(retired);
		*retired = *pin;
	}
	pin->page = page;
	pin->base = page_address(page);
	pin->gpa = gpa;
	pin->write = write;
found:
	return pin->base + offset_in_page(pa);
}
