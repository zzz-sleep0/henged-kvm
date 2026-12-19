/* SPDX-License-Identifier: GPL-2.0-only */
#include <linux/dma-buf.h>
#include "../../abi/hosted-pool.h"
MODULE_IMPORT_NS(DMA_BUF);

struct hosted_pool {
	struct hkvm_pool desc;
	struct dma_buf *buf[HKVM_POOL_COUNT][2];
};

static void pool_free(struct hosted_pool *p)
{
	unsigned int i, j;

	if (!p)
		return;
	for (i = 0; i < HKVM_POOL_COUNT; i++)
		for (j = 0; j < 2; j++)
			if (p->buf[i][j])
				dma_buf_put(p->buf[i][j]);
	kfree(p);
}

static int pool_register(struct hosted_pool *p)
{
	unsigned int i, j, k;

	if (vm.pool)
		return -EEXIST;
	if (p->desc.count != HKVM_POOL_COUNT || p->desc.width != 1280 ||
	    p->desc.height != 720 || p->desc.pitch != 5120)
		return -EINVAL;
	for (i = 0; i < HKVM_POOL_COUNT; i++) {
		struct hkvm_slot *s = &p->desc.slot[i];

		if (!s->length || s->length > sizeof(s->data))
			return -EINVAL;
		for (j = 0; j < 2; j++) {
			struct dma_buf *b = dma_buf_get(s->fd[j]);

			if (IS_ERR(b))
				return PTR_ERR(b);
			p->buf[i][j] = b;
			s->fd[j] = -1;
			if (!b->size || b->size > SZ_32M ||
			    (!j && b->size < 720 * 5120))
				return -EINVAL;
			for (k = 0; k < 2 * i + j; k++)
				if (p->buf[k / 2][k % 2] == b)
					return -EINVAL;
		}
	}
	vm.pool = p;
	return 0;
}

static int pool_export(struct hkvm_pool *out, void __user *arg)
{
	unsigned int n = 0, k;
	int rc;

	if (!vm.pool)
		return -ENOENT;
	*out = vm.pool->desc;
	out->seq = state.sequence;
	for (; n < 2 * HKVM_POOL_COUNT; n++) {
		rc = get_unused_fd_flags(O_CLOEXEC);
		if (rc < 0)
			goto undo;
		out->slot[n / 2].fd[n % 2] = rc;
	}
	rc = -EFAULT;
	if (copy_to_user(arg, out, sizeof(*out)))
		goto undo;
	for (k = 0; k < n; k++) {
		struct dma_buf *b = vm.pool->buf[k / 2][k % 2];

		get_dma_buf(b);
		fd_install(out->slot[k / 2].fd[k % 2], b->file);
	}
	return 0;
undo:
	while (n) {
		n--;
		put_unused_fd(out->slot[n / 2].fd[n % 2]);
	}
	return rc;
}

static int manage_pool(unsigned int cmd, void __user *arg)
{
	struct hosted_pool *p = kzalloc(sizeof(*p), GFP_KERNEL);
	int rc = -EFAULT;

	if (!p)
		return -ENOMEM;
	if (copy_from_user(&p->desc, arg, sizeof(p->desc)))
		goto out;
	mutex_lock(&lock);
	if (p->desc.seq != state.sequence)
		rc = -ESTALE;
	else if (state.phase != DONE || state.closing ||
		 hosted_vm_state(&vm) != HOSTED_VM_READY)
		rc = -EBUSY;
	else if (cmd == HKVM_POOL_REGISTER) {
		rc = pool_register(p);
		if (!rc)
			p = NULL;
	} else if (cmd == HKVM_POOL_EXPORT) {
		rc = pool_export(&p->desc, arg);
	} else {
		memset(&p->desc, 0, sizeof(p->desc));
		if (vm.pool)
			memcpy(&p->desc, &vm.pool->desc, offsetof(struct hkvm_pool, slot));
		p->desc.seq = state.sequence;
		rc = copy_to_user(arg, &p->desc, sizeof(p->desc)) ? -EFAULT : 0;
	}
	mutex_unlock(&lock);
out:
	pool_free(p);
	return rc;
}
