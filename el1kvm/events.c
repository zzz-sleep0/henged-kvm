// SPDX-License-Identifier: GPL-2.0
/* MMIO-only eventfd routing. The VM lock protects registration and dispatch. */
#ifdef __KERNEL__
#include <linux/eventfd.h>
#include <linux/kernel.h>
#else
#include "tests/uaccess.h"
#include "tests/eventfd.h"
#endif
#include "uapi.h"

static int sh_event_get(int fd, struct eventfd_ctx **ctx)
{
#ifdef __KERNEL__
	*ctx = eventfd_ctx_fdget(fd);
	return IS_ERR(*ctx) ? PTR_ERR(*ctx) : 0;
#else
	return test_eventfd_get(fd, ctx);
#endif
}

int sh_ioeventfd(struct sh_vm *vm, const struct kvm_ioeventfd *args)
{
	bool match = args->flags & KVM_IOEVENTFD_FLAG_DATAMATCH;
	bool remove = args->flags & KVM_IOEVENTFD_FLAG_DEASSIGN;
	struct sh_ioevent *free_slot = NULL;
	struct eventfd_ctx *ctx;
	unsigned int i;
	int ret;

	if (args->flags & ~(KVM_IOEVENTFD_FLAG_DATAMATCH | KVM_IOEVENTFD_FLAG_DEASSIGN))
		return -EINVAL;
	if (args->len != 0 && args->len != 1 && args->len != 2 &&
	    args->len != 4 && args->len != 8)
		return -EINVAL;
	if ((!args->len && match) || args->addr >= vm->ipa_limit ||
	    args->len > vm->ipa_limit - args->addr)
		return -EINVAL;
	ret = sh_event_get(args->fd, &ctx);
	if (ret)
		return ret;

	for (i = 0; i < SH_IOEVENTS; i++) {
		struct sh_ioevent *e = &vm->events[i];

		if (!e->ctx) {
			free_slot = e;
			continue;
		}
		if (e->addr != args->addr)
			continue;
		if (remove) {
			if (e->ctx != ctx || e->length != args->len || e->match != match ||
			    (match && e->value != args->datamatch))
				continue;
			eventfd_ctx_put(e->ctx);
			e->ctx = NULL;
			ret = 0;
			goto put;
		}
		if (!args->len || !e->length || (args->len == e->length &&
		    (!e->match || !match || args->datamatch == e->value))) {
			ret = -EEXIST;
			goto put;
		}
	}
	if (!free_slot || remove) {
		ret = remove ? -ENOENT : -ENOSPC;
		goto put;
	}
	*free_slot = (struct sh_ioevent){ .ctx = ctx, .addr = args->addr,
		.value = args->datamatch, .match = match, .length = args->len };
	return 0;
put:
	eventfd_ctx_put(ctx);
	return ret;
}

bool sh_notify(const struct sh_vm *vm, __u64 addr, unsigned int size, __u64 value)
{
	unsigned int i;

	value &= ~0ULL >> (64 - 8 * size);
	for (i = 0; i < SH_IOEVENTS; i++) {
		const struct sh_ioevent *e = &vm->events[i];

		if (!e->ctx || e->addr != addr || (e->length && size != e->length) ||
		    (e->match && value != e->value))
			continue;
		eventfd_signal(e->ctx, 1);
		return true;
	}
	return false;
}

void sh_clear_events(struct sh_vm *vm)
{
	unsigned int i;

	for (i = 0; i < SH_IOEVENTS; i++) {
		if (vm->events[i].ctx)
			eventfd_ctx_put(vm->events[i].ctx);
		vm->events[i].ctx = NULL;
	}
}
