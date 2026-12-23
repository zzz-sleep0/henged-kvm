// SPDX-License-Identifier: GPL-2.0-only
/* Eventfds are QEMU's descriptors. Every delivery terminates in this VM. */
#include <linux/file.h>
#include <linux/vmalloc.h>
#include "kvm-internal.h"

/* QEMU installs SPI and PCI MSI-X routes together. Commit a validated
 * snapshot so a failed update leaves the old routing table intact. */
int henge_routes(struct henge_vm *vm, void __user *arg)
{
	struct kvm_irq_routing __user *user = arg;
	struct kvm_irq_routing header;
	struct kvm_irq_routing_entry *map, entry;
	unsigned int i;
	int rc = -EINVAL;

	if (copy_from_user(&header, user, sizeof(header)))
		return -EFAULT;
	if (header.flags || header.nr > HENGE_GSIS || !vm->has_gic)
		return -EINVAL;
	map = vzalloc(sizeof(*map) * HENGE_GSIS);
	if (!map)
		return -ENOMEM;
	for (i = 0; i < header.nr; i++) {
		if (copy_from_user(&entry, &user->entries[i], sizeof(entry))) {
			rc = -EFAULT;
			goto fail;
		}
		if (entry.gsi >= HENGE_GSIS || entry.pad || map[entry.gsi].type)
			goto fail;
		switch (entry.type) {
		case KVM_IRQ_ROUTING_IRQCHIP:
			if (entry.flags || entry.u.irqchip.irqchip ||
			    entry.u.irqchip.pin >= vm->num_irqs - 32)
				goto fail;
			break;
		case KVM_IRQ_ROUTING_MSI:
			if (!vm->has_its || entry.flags != KVM_MSI_VALID_DEVID ||
			    entry.u.msi.devid > 65535)
				goto fail;
			break;
		default:
			goto fail;
		}
		map[entry.gsi] = entry;
	}
	vfree(vm->routes);
	vm->routes = map;
	return 0;
fail:
	vfree(map);
	return rc;
}

int henge_msi(struct henge_vm *vm, void __user *arg)
{
	struct kvm_msi msi;
	u64 ipa;
	bool delivered;

	if (copy_from_user(&msi, arg, sizeof(msi)))
		return -EFAULT;
	if (msi.flags != KVM_MSI_VALID_DEVID || msi.devid > 65535 ||
	    memchr_inv(msi.pad, 0, sizeof(msi.pad)))
		return -EINVAL;
	if (!vm->initialized || !vm->bus.its.ready)
		return -ENODEV;
	ipa = ((u64)msi.address_hi << 32) | msi.address_lo;
	vm->memory_error = 0;
	delivered = dbt_its_msi(&vm->cpu, ipa, msi.devid, msi.data);
	henge_unpin(vm);
	if (vm->memory_error)
		return vm->memory_error;
	if (delivered)
		henge_wake(vm);
	return delivered;
}

int henge_irq_line(struct henge_vm *vm, void __user *arg)
{
	struct kvm_irq_level level;
	unsigned int id, type;

	if (!vm->has_gic)
		return -ENXIO;
	if (copy_from_user(&level, arg, sizeof(level)))
		return -EFAULT;
	id = level.irq & KVM_ARM_IRQ_NUM_MASK;
	type = level.irq >> KVM_ARM_IRQ_TYPE_SHIFT;
	if ((level.irq & 0xff0000) || level.level > 1 || id >= vm->num_irqs ||
	    (type == KVM_ARM_IRQ_TYPE_SPI ? id < 32 :
	     type != KVM_ARM_IRQ_TYPE_PPI || id < 16 || id >= 32))
		return -EINVAL;
	hv_gicv3_set_line(&vm->cpu.ledger.gic, id, level.level);
	henge_wake(vm);
	return 0;
}

/* IRQFD without a routing table uses the default GSI -> SPI mapping.
 * The eventfd waitqueue lock serializes this callback with removal. Do
 * not touch a live CPU, block, or take the VM mutex in the callback. */
static void pulse(struct henge_irqfd *irq)
{
	set_bit(irq->gsi, irq->vm->pulses);
	henge_wake(irq->vm);
}

static int irq_wake(wait_queue_entry_t *wait, unsigned int mode, int sync, void *key)
{
	struct henge_irqfd *irq = container_of(wait, struct henge_irqfd, wait);
	u64 count;

	if (key_to_poll(key) & EPOLLIN) {
		eventfd_ctx_do_read(irq->ctx, &count);
		if (count)
			pulse(irq);
	}
	return 0;
}

static void irq_wait(struct file *file, wait_queue_head_t *head, poll_table *pt)
{
	struct henge_irqfd *irq = container_of(pt, struct henge_irqfd, poll);

	add_wait_queue(head, &irq->wait);
}

static void drop_irq(struct henge_irqfd *irq)
{
	u64 count;

	eventfd_ctx_remove_wait_queue(irq->ctx, &irq->wait, &count);
	list_del(&irq->node);
	eventfd_ctx_put(irq->ctx);
	kfree(irq);
}

int henge_irqfd(struct henge_vm *vm, void __user *arg)
{
	struct kvm_irqfd in;
	struct henge_irqfd *irq;
	struct eventfd_ctx *ctx;
	struct file *file;
	int rc = 0;

	if (copy_from_user(&in, arg, sizeof(in)))
		return -EFAULT;
	if (!vm->gic_init || in.gsi >= HENGE_GSIS ||
	    (!vm->routes && in.gsi >= vm->num_irqs - 32) ||
	    (in.flags & ~KVM_IRQFD_FLAG_DEASSIGN))
		return -EINVAL;
	file = fget(in.fd);
	if (!file)
		return -EBADF;
	ctx = eventfd_ctx_fileget(file);
	if (IS_ERR(ctx)) {
		fput(file);
		return PTR_ERR(ctx);
	}
	list_for_each_entry(irq, &vm->irqfds, node) {
		if (irq->ctx != ctx)
			continue;
		if (in.flags & KVM_IRQFD_FLAG_DEASSIGN) {
			if (irq->gsi == in.gsi) {
				drop_irq(irq);
				vm->nr_irqfds--;
			}
		} else {
			rc = -EBUSY;
		}
		goto out;
	}
	if (in.flags & KVM_IRQFD_FLAG_DEASSIGN)
		goto out;
	if (vm->nr_irqfds >= HENGE_EVENTS) {
		rc = -ENOSPC;
		goto out;
	}
	irq = kzalloc(sizeof(*irq), GFP_KERNEL);
	if (!irq) {
		rc = -ENOMEM;
		goto out;
	}
	irq->vm = vm;
	irq->ctx = ctx;
	irq->gsi = in.gsi;
	init_waitqueue_func_entry(&irq->wait, irq_wake);
	init_poll_funcptr(&irq->poll, irq_wait);
	if (vfs_poll(file, &irq->poll) & EPOLLIN)
		pulse(irq);
	list_add_tail(&irq->node, &vm->irqfds);
	vm->nr_irqfds++;
	fput(file);
	return 0;
out:
	eventfd_ctx_put(ctx);
	fput(file);
	return rc;
}

static void route_pulse(struct henge_vm *vm, unsigned int gsi)
{
	const struct kvm_irq_routing_entry *route;
	unsigned int pin = gsi;

	if (vm->routes) {
		route = &vm->routes[gsi];
		if (route->type == KVM_IRQ_ROUTING_MSI) {
			const struct kvm_irq_routing_msi *m = &route->u.msi;
			u64 ipa = ((u64)m->address_hi << 32) | m->address_lo;

			dbt_its_msi(&vm->cpu, ipa, m->devid, m->data);
			return;
		}
		if (route->type != KVM_IRQ_ROUTING_IRQCHIP)
			return;
		pin = route->u.irqchip.pin;
	}
	if (pin < vm->num_irqs - 32) {
		unsigned int id = pin + 32;

		vm->cpu.ledger.gic.latch[id / 64] |= BIT_ULL(id & 63);
	}
}

void henge_pulses(struct henge_vm *vm)
{
	unsigned int n;

	/* Only the vCPU thread walks guest ITS tables and pins guest pages. */
	for (n = 0; n < ARRAY_SIZE(vm->pulses); n++) {
		unsigned long bits;

		if (!READ_ONCE(vm->pulses[n]))
			continue;
		bits = xchg(&vm->pulses[n], 0UL);
		for (; bits; bits &= bits - 1)
			route_pulse(vm, n * BITS_PER_LONG + __ffs(bits));
	}
}

static void drop_ioevent(struct henge_ioevent *io)
{
	list_del(&io->node);
	eventfd_ctx_put(io->ctx);
	kfree(io);
}

int henge_ioeventfd(struct henge_vm *vm, void __user *arg)
{
	struct kvm_ioeventfd in;
	struct eventfd_ctx *ctx;
	struct henge_ioevent *io;
	bool match, remove;
	int rc;

	if (copy_from_user(&in, arg, sizeof(in)))
		return -EFAULT;
	match = in.flags & KVM_IOEVENTFD_FLAG_DATAMATCH;
	remove = in.flags & KVM_IOEVENTFD_FLAG_DEASSIGN;
	if (in.flags & ~(KVM_IOEVENTFD_FLAG_DATAMATCH | KVM_IOEVENTFD_FLAG_DEASSIGN) ||
	    (in.len & (in.len - 1)) || in.len > 8 || (!in.len && match) ||
	    in.addr >= vm->ipa_limit || in.len > vm->ipa_limit - in.addr)
		return -EINVAL;
	ctx = eventfd_ctx_fdget(in.fd);
	if (IS_ERR(ctx))
		return PTR_ERR(ctx);
	list_for_each_entry(io, &vm->ioevents, node) {
		const struct kvm_ioeventfd *old = &io->config;
		bool oldmatch = old->flags & KVM_IOEVENTFD_FLAG_DATAMATCH;

		if (old->addr != in.addr)
			continue;
		if (remove) {
			if (io->ctx != ctx || old->len != in.len || oldmatch != match ||
			    (match && old->datamatch != in.datamatch))
				continue;
			drop_ioevent(io);
			vm->nr_ioevents--;
			rc = 0;
			goto out;
		}
		if ((in.len && old->len && in.len != old->len) ||
		    (match && oldmatch && old->datamatch != in.datamatch))
			continue;
		rc = -EEXIST;
		goto out;
	}
	if (remove || vm->nr_ioevents >= HENGE_EVENTS) {
		rc = remove ? -ENOENT : -ENOSPC;
		goto out;
	}
	io = kzalloc(sizeof(*io), GFP_KERNEL);
	if (!io) {
		rc = -ENOMEM;
		goto out;
	}
	io->config = in;
	io->ctx = ctx;
	list_add_tail(&io->node, &vm->ioevents);
	vm->nr_ioevents++;
	return 0;
out:
	eventfd_ctx_put(ctx);
	return rc;
}

bool henge_notify(struct henge_vm *vm)
{
	struct henge_ioevent *io;
	struct dbt_bus *b = &vm->bus;

	if (!b->io.write)
		return false;
	list_for_each_entry(io, &vm->ioevents, node) {
		const struct kvm_ioeventfd *e = &io->config;

		if (e->addr != b->io.pa || (e->len && b->io.len != e->len) ||
		    ((e->flags & KVM_IOEVENTFD_FLAG_DATAMATCH) && b->io.value != e->datamatch))
			continue;
		eventfd_signal(io->ctx, 1);
		return true;
	}
	return false;
}

void henge_free_events(struct henge_vm *vm)
{
	struct henge_irqfd *irq, *irq_next;
	struct henge_ioevent *io, *io_next;

	vfree(vm->routes);
	list_for_each_entry_safe(irq, irq_next, &vm->irqfds, node)
		drop_irq(irq);
	list_for_each_entry_safe(io, io_next, &vm->ioevents, node)
		drop_ioevent(io);
}
