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
/* One slot per guest open file description, shared by dup/fork. */
struct model_session {
	struct work_struct fetch;
	long id;
	long length;
	u8 data[HOSTED_MODEL_MAX];
};

static struct model_session sessions[HOSTED_MODEL_SESSIONS];
static long generation;
static DEFINE_MUTEX(source_lock);

static void fetch_model(struct work_struct *work)
{
	struct model_session *s = container_of(work, struct model_session, fetch);
	u8 buf[HOSTED_MODEL_MAX];
	loff_t pos = 0;
	unsigned long flags;
	long n;

	mutex_lock(&source_lock);
	n = model_read_fn(source, buf, sizeof(buf), &pos);
	mutex_unlock(&source_lock);
	raw_spin_lock_irqsave(&model_lock, flags);
	if (s->id && n > 0)
		memcpy(s->data, buf, n);
	s->length = n > 0 ? n : -EIO;
	raw_spin_unlock_irqrestore(&model_lock, flags);
}

int hosted_model_init(void)
{
	typeof(&filp_open) open_fn;
	unsigned int i;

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
	for (i = 0; i < ARRAY_SIZE(sessions); i++)
		INIT_WORK(&sessions[i].fetch, fetch_model);
	return 0;
}

/* Called after all vCPUs have stopped. Never recycle IDs across boots. */
void hosted_model_reset(void)
{
	unsigned int i, reclaimed = 0;

	if (!source)
		return;
	for (i = 0; i < ARRAY_SIZE(sessions); i++) {
		struct model_session *s = &sessions[i];

		cancel_work_sync(&s->fetch);
		reclaimed += !!s->id;
		s->id = 0;
		s->length = 0;
		memset(s->data, 0, sizeof(s->data));
	}
	pr_info("hosted: GPU model sessions reclaimed=%u\n", reclaimed);
}

void hosted_model_exit(void)
{
	if (source) {
		hosted_model_reset();
		filp_close(source, NULL);
		source = NULL;
	}
}

/* A cancelled open retains its slot until its worker has finished. */
static long start_session(void)
{
	unsigned int i;

	if (generation == LONG_MAX)
		return -EOVERFLOW;
	for (i = 0; i < ARRAY_SIZE(sessions); i++) {
		struct model_session *s = &sessions[i];

		if (s->id || s->length == -EAGAIN)
			continue;
		s->id = ++generation;
		s->length = -EAGAIN;
		schedule_work(&s->fetch);
		return s->id;
	}
	return -EMFILE;
}

long hosted_model_call(u64 op, u64 id, u64 off)
{
	unsigned long flags;
	unsigned int i;
	long ret = -EINVAL;

	if (!source)
		return -ENODEV;
	raw_spin_lock_irqsave(&model_lock, flags);
	if (op == HOSTED_MODEL_PROBE && !id && !off) {
		ret = HOSTED_MODEL_SESSIONS;
	} else if (op == HOSTED_MODEL_START && !id && !off) {
		ret = start_session();
	} else if (id && ((op == HOSTED_MODEL_CLOSE && !off) ||
			  (op == HOSTED_MODEL_BYTE && off <= HOSTED_MODEL_MAX))) {
		ret = -ESTALE;
		for (i = 0; i < ARRAY_SIZE(sessions); i++) {
			struct model_session *s = &sessions[i];

			if (id != s->id)
				continue;
			if (op == HOSTED_MODEL_CLOSE) {
				s->id = 0;
				ret = 0;
			} else if (s->length < 0) {
				ret = s->length;
			} else {
				ret = off < s->length ? s->data[off] + 1 : 0;
			}
			break;
		}
	}
	raw_spin_unlock_irqrestore(&model_lock, flags);
	return ret;
}
