// SPDX-License-Identifier: GPL-2.0-only
/* Single-VM experiment. No guest paths, pointers or host file IDs. */
#include <linux/fs.h>
#include <linux/module.h>
#include <linux/spinlock.h>
#include <linux/workqueue.h>
#include "hosted-abi.h"
#include "model.h"
#include "symbols.h"
#include "kallrecon/core.h"
#include "kallrecon/hint.h"

static typeof(&kernel_read) model_read_fn;

static bool gpu_model;
module_param(gpu_model, bool, 0);
MODULE_PARM_DESC(gpu_model, "Expose KGSL model read-only to the guest");

static struct file *source;
static DEFINE_RAW_SPINLOCK(model_lock);
static u8 data[HOSTED_MODEL_MAX];
static long length;
static long generation;

static void fetch_model(struct work_struct *work)
{
	u8 buf[HOSTED_MODEL_MAX];
	loff_t pos = 0;
	unsigned long flags;
	long n = model_read_fn(source, buf, sizeof(buf), &pos);

	raw_spin_lock_irqsave(&model_lock, flags);
	if (n > 0)
		memcpy(data, buf, n);
	length = n > 0 ? n : -EIO;
	raw_spin_unlock_irqrestore(&model_lock, flags);
}
static DECLARE_WORK(fetch, fetch_model);

int hosted_model_init(void)
{
	typeof(&filp_open) open_fn;

	if (!gpu_model)
		return 0;
	/* Resolve once with the module loader's credentials and namespace. */
	if (!hosted_symbols_state()->ready)
		return -ENODATA;
	open_fn = (typeof(open_fn))kallsyms_name_to_addr("filp_open");
	model_read_fn = (typeof(model_read_fn))kallsyms_name_to_addr("kernel_read");
	if (!open_fn || !model_read_fn)
		return -ENOENT;
	source = open_fn("/sys/class/kgsl/kgsl-3d0/gpu_model",
			   O_RDONLY | O_NOFOLLOW | O_NONBLOCK, 0);
	if (IS_ERR(source))
		return PTR_ERR(source);
	if (!S_ISREG(file_inode(source)->i_mode)) {
		filp_close(source, NULL);
		source = NULL;
		return -EINVAL;
	}
	return 0;
}

void hosted_model_exit(void)
{
	cancel_work_sync(&fetch);
	if (source)
		filp_close(source, NULL);
}

/* Guest serializes snapshot collection. A stale reader cannot mix frames.
 * Never wait for filesystem I/O on the vCPU exit path. */
long hosted_model_call(u64 op, u64 id, u64 off)
{
	unsigned long flags;
	long ret = -EINVAL;

	if (!source)
		return -ENODEV;
	raw_spin_lock_irqsave(&model_lock, flags);
	if (op == HOSTED_MODEL_PROBE && !id && !off) {
		ret = 0;
	} else if (op == HOSTED_MODEL_START && !id && !off) {
		if (length == -EAGAIN) {
			ret = -EBUSY;
		} else {
			generation = generation == LONG_MAX ? 1 : generation + 1;
			length = -EAGAIN;
			ret = generation;
			schedule_work(&fetch);
		}
	} else if (op == HOSTED_MODEL_BYTE && id && off <= sizeof(data)) {
		if (id != generation)
			ret = -ESTALE;
		else if (length < 0)
			ret = length;
		else
			ret = off < length ? data[off] + 1 : 0;
	}
	raw_spin_unlock_irqrestore(&model_lock, flags);
	return ret;
}
