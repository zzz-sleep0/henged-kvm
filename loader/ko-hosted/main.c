// SPDX-License-Identifier: GPL-2.0-only
/* Validate a paired guest build without mapping or executing guest code. */
#include <crypto/hash.h>
#include <crypto/sha2.h>
#include <linux/cpu.h>
#include <linux/device.h>
#include <linux/file.h>
#include <linux/firmware.h>
#include <linux/mm.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/sizes.h>
#include <linux/string.h>
#include <linux/vmalloc.h>
#include <linux/workqueue.h>
#include <asm/pgtable-hwdef.h>
#include <asm/ptrace.h>
#include <asm/sysreg.h>

#include "hosted-abi.h"
#include "ledger.h"
#include "rootfs.h"
#include "runtime.h"
#include "symbols.h"
#include "vhw.h"

static bool stopping(void);
static void set_diagnostic(const char *stage, const char *file, const char *detail);

#include "ram.h"
#include "control.h"
#include "populate.h"

static unsigned int ram_mib = GUEST_MIN_MIB;
module_param(ram_mib, uint, 0400);
MODULE_PARM_DESC(ram_mib, "Total guest MiB for populate, including 128 MiB of bootstrap space");
static unsigned int rootfs_bytes;
module_param(rootfs_bytes, uint, 0400);
MODULE_PARM_DESC(rootfs_bytes, "Optional size in bytes of a sysfs-uploaded rootfs image");
unsigned int hosted_boot_checkpoint;
module_param_named(checkpoint, hosted_boot_checkpoint, uint, 0644);
MODULE_PARM_DESC(checkpoint, "Stop at this guest trace id or initcall stage (0 disables)");
unsigned int hosted_guest_spin;
module_param_named(guest_spin, hosted_guest_spin, uint, 0644);
MODULE_PARM_DESC(guest_spin, "Return HOSTED_EVENT_SPIN from TRACE 1 for a no-hostcall stop test");
unsigned int hosted_guest_vhw;
module_param_named(guest_vhw, hosted_guest_vhw, uint, 0644);
MODULE_PARM_DESC(guest_vhw, "Return HOSTED_EVENT_VHW from TRACE 1 for the guest-visible vhw query test");
static_assert(sizeof(struct hosted_ledger_rec) == 56);
static_assert(sizeof(struct hosted_ledger_hdr) == 32);

/* Fixed layout lets the packaging step check the actual linked records. */
static_assert(sizeof(struct guest_file) == 72);
static_assert(SHA256_DIGEST_SIZE == 32);
static const struct guest_file files[] __used __section(".hosted_files") = {
#include "guest-files.h"
};
static_assert(ARRAY_SIZE(files) == GUEST_FILE_COUNT);

static const char * const phases[] = { "idle", "queued", "running", "stopping", "done", "uploading" };
static size_t upload_size;
static struct device *host;
static struct workqueue_struct *worker;
static DEFINE_MUTEX(lock);
static struct preflight_state state;

static void set_diagnostic(const char *stage, const char *file, const char *detail)
{
	mutex_lock(&lock);
	strscpy(state.stage, stage, sizeof(state.stage));
	strscpy(state.file, file ?: "-", sizeof(state.file));
	strscpy(state.detail, detail, sizeof(state.detail));
	mutex_unlock(&lock);
}

/* Inspect the actual worker CPU without modifying host translation state. */
static int check_host(void)
{
	const u64 mask = TCR_T0SZ_MASK | TCR_T1SZ_MASK | TCR_TG0_MASK |
		TCR_TG1_MASK | TCR_EPD1_MASK | BIT_ULL(59); /* DS */
	const u64 tcr = TCR_TxSZ(39) | TCR_TG0_4K | TCR_TG1_4K;
	const u64 caches = SCTLR_ELx_M | SCTLR_ELx_C | SCTLR_ELx_I;
	u64 freq;
	const char *reason = "unknown";
	int rc = -EOPNOTSUPP;

	preempt_disable();
	if (smp_processor_id() != 0) {
		reason = "worker-not-cpu0";
		goto out;
	}
	if (read_sysreg(CurrentEL) != CurrentEL_EL1) {
		reason = "not-el1";
		goto out;
	}
	freq = read_sysreg(cntfrq_el0);
	if (PAGE_SIZE != SZ_4K) {
		reason = "page-size-not-4k";
		goto out;
	}
	if (VA_BITS != 39) {
		reason = "va-bits-not-39";
		goto out;
	}
	if (!freq || freq > U32_MAX) {
		reason = "counter-frequency";
		goto out;
	}
	if ((read_sysreg(tcr_el1) & mask) != tcr) {
		reason = "tcr-mismatch";
		goto out;
	}
	if ((read_sysreg(mair_el1) & 0xff) != 0xff) {
		reason = "mair-mismatch";
		goto out;
	}
	if ((read_sysreg(sctlr_el1) & (caches | SCTLR_ELx_WXN | SCTLR_ELx_EE)) != caches) {
		reason = "sctlr-mismatch";
		goto out;
	}
	rc = 0;
out:
	preempt_enable();
	if (rc)
		set_diagnostic("host-check", NULL, reason);
	return rc;
}

static bool stopping(void)
{
	bool stop;

	mutex_lock(&lock);
	stop = cancelled(&state) ||
	       state.force_reason != HOSTED_FORCE_NONE;
	mutex_unlock(&lock);
	return stop;
}

bool hosted_stopping(void)
{
	return stopping();
}

unsigned int hosted_force_reason(void)
{
	unsigned int reason;

	mutex_lock(&lock);
	reason = state.force_reason;
	mutex_unlock(&lock);
	return reason;
}

void hosted_force_clear(void)
{
	mutex_lock(&lock);
	state.force_reason = HOSTED_FORCE_NONE;
	mutex_unlock(&lock);
}

static bool full_guest_op(enum operation op)
{
	return op == OP_LINUX_BOOT;
}

static int parse_vhw_name(const char *buf, size_t count, size_t prefix,
			  char *name, size_t name_len)
{
	size_t len = count - prefix;

	if (!len)
		return -EINVAL;
	if (buf[count - 1] == '\n')
		len--;
	if (!len || len >= name_len ||
	    memchr(buf + prefix, '\0', len) || memchr(buf + prefix, '\n', len))
		return -EINVAL;
	memcpy(name, buf + prefix, len);
	name[len] = '\0';
	return 0;
}

/* Called with lock held, before the generic submit parser. */
static int force_command(const char *buf, size_t count)
{
	char name[24];
	int rc;

	if (sysfs_streq(buf, "reset")) {
		if (state.phase != RUNNING || !full_guest_op(state.op) ||
		    state.force_reason != HOSTED_FORCE_NONE)
			return -EALREADY;
		hosted_vhw_reset();
		state.force_reason = HOSTED_FORCE_RESET;
		strscpy(state.stage, "reset", sizeof(state.stage));
		strscpy(state.file, "-", sizeof(state.file));
		strscpy(state.detail, "reset-requested", sizeof(state.detail));
		pr_info("hosted: force reset requested\n");
		return 0;
	}
	if (count > 7 && !strncmp(buf, "revoke ", 7)) {
		if (state.phase != RUNNING || !full_guest_op(state.op) ||
		    state.force_reason != HOSTED_FORCE_NONE)
			return -EALREADY;
		rc = parse_vhw_name(buf, count, 7, name, sizeof(name));
		if (rc)
			return rc;
		rc = hosted_vhw_revoke(name);
		if (rc && rc != -EALREADY)
			return rc;
		state.force_reason = HOSTED_FORCE_REVOKE;
		strscpy(state.stage, "revoke", sizeof(state.stage));
		strscpy(state.file, "-", sizeof(state.file));
		strscpy(state.detail, "revoke-requested", sizeof(state.detail));
		pr_info("hosted: force revoke of %s requested\n", name);
		return 0;
	}
	if (count > 5 && !strncmp(buf, "deny ", 5)) {
		if (state.phase != RUNNING || !full_guest_op(state.op) ||
		    state.force_reason != HOSTED_FORCE_NONE)
			return -EALREADY;
		rc = parse_vhw_name(buf, count, 5, name, sizeof(name));
		if (rc)
			return rc;
		rc = hosted_vhw_revoke(name);
		if (rc)
			return rc;
		strscpy(state.stage, "deny", sizeof(state.stage));
		strscpy(state.file, "-", sizeof(state.file));
		strscpy(state.detail, "device-denied", sizeof(state.detail));
		pr_info("hosted: deny %s requested\n", name);
		return 0;
	}
	return -ENOENT;
}

/* Refresh the same guest allocation for an in-place reset. */
static int reset_guest_ram(void)
{
	struct hosted_map fresh = {};
	struct hosted_map old;
	int rc;

	mutex_lock(&lock);
	old = state.staged.ram;
	state.staged.ram = (struct hosted_map){};
	mutex_unlock(&lock);
	guest_ram_release(&old);
	if (stopping())
		return -ECANCELED;
	rc = guest_populate(&fresh, &state.staged, ram_mib, HOSTED_DTB_REG_OFFSET);
	if (rc)
		return rc;
	mutex_lock(&lock);
	state.staged.ram = fresh;
	mutex_unlock(&lock);
	return 0;
}

/* Only transfer ownership of bytes that passed the complete digest check. */
static int verify_file(const struct guest_file *file, const struct firmware *uploaded,
		       const struct firmware **keep)
{
	const struct firmware *fw = uploaded;
	const char *source = uploaded ? "upload" : "firmware";
	struct crypto_shash *tfm;
	SHASH_DESC_ON_STACK(desc, tfm);
	u8 digest[SHA256_DIGEST_SIZE];
	size_t pos, len;
	int rc;

	if (!uploaded) {
		rc = request_firmware_direct(&fw, file->name, host);
		if (rc) {
			set_diagnostic(source, file->name, "request-failed");
			return rc;
		}
	}
	if (fw->size != file->size) {
		rc = -EBADMSG;
		set_diagnostic(source, file->name, "size-mismatch");
		goto out;
	}
	tfm = crypto_alloc_shash("sha256", 0, 0);
	if (IS_ERR(tfm)) {
		rc = PTR_ERR(tfm);
		set_diagnostic("sha256", file->name, "allocate-failed");
		goto out;
	}
	desc->tfm = tfm;
	rc = crypto_shash_init(desc);
	if (rc) {
		set_diagnostic("sha256", file->name, "init-failed");
		goto free_hash;
	}
	for (pos = 0; pos < fw->size; pos += len) {
		if (stopping()) {
			rc = -ECANCELED;
			set_diagnostic("sha256", file->name, "cancelled");
			goto free_hash;
		}
		len = min_t(size_t, SZ_64K, fw->size - pos);
		rc = crypto_shash_update(desc, fw->data + pos, len);
		if (rc) {
			set_diagnostic("sha256", file->name, "update-failed");
			goto free_hash;
		}
		cond_resched();
	}
	rc = crypto_shash_final(desc, digest);
	if (rc) {
		set_diagnostic("sha256", file->name, "final-failed");
	} else if (memcmp(digest, file->digest, sizeof(digest))) {
		rc = -EBADMSG;
		set_diagnostic(source, file->name, "sha256-mismatch");
	}
free_hash:
	crypto_free_shash(tfm);
out:
	if (!rc && keep)
		*keep = fw;
	else if (!uploaded)
		release_firmware(fw);
	return rc;
}

static void preflight(struct work_struct *work)
{
	unsigned int i;
	struct guest_files pending = {};
	enum operation op;
	int rc = -ECANCELED;

	mutex_lock(&lock);
	take_upload(&state, &pending);
	if (cancelled(&state))
		goto done;
	state.phase = RUNNING;
	op = state.op;
	strscpy(state.stage, "starting", sizeof(state.stage));
	strscpy(state.file, "-", sizeof(state.file));
	strscpy(state.detail, "in-progress", sizeof(state.detail));
	mutex_unlock(&lock);

	set_diagnostic("host-check", NULL, "in-progress");
	rc = check_host();
	if (!rc && op == OP_POPULATE) {
		/* release is excluded until finish(), including during shutdown. */
		set_diagnostic("populate", NULL, "in-progress");
		rc = guest_populate(&pending.ram, &state.staged, ram_mib,
				    HOSTED_DTB_REG_OFFSET);
		if (!rc)
			hosted_vhw_reset();
	}
	if (!rc && (op == OP_DRY || op == OP_RUN)) {
		set_diagnostic("probe", NULL, "in-progress");
		rc = hosted_probe(op == OP_DRY);
		if (rc)
			set_diagnostic("probe", NULL, hosted_probe_detail());
	}
	if (!rc && op == OP_IRQ_RUN) {
		set_diagnostic("irq-probe", NULL, "in-progress");
		rc = hosted_irq_probe();
		if (rc)
			set_diagnostic("irq-probe", NULL, hosted_probe_detail());
	}
	if (!rc && (op == OP_LINUX_DRY || op == OP_LINUX_RUN ||
		    op == OP_LINUX_BOOT_DRY || op == OP_LINUX_BOOT)) {
		bool boot = op == OP_LINUX_BOOT;
		bool probe_report = false;

		for (;;) {
			set_diagnostic("linux-probe", NULL, "in-progress");
			rc = hosted_linux_probe(op == OP_LINUX_DRY || op == OP_LINUX_BOOT_DRY,
						op == OP_LINUX_BOOT_DRY || op == OP_LINUX_BOOT,
						&state.staged.ram,
						state.staged.refs[GUEST_IMAGE],
						state.staged.refs[GUEST_SYMBOLS],
						state.staged.refs[GUEST_DTB]);
			if (!rc || !boot ||
			    rc != -EINTR ||
			    strcmp(hosted_probe_detail(), "forced-reset")) {
				probe_report = rc != 0;
				break;
			}
			hosted_force_clear();
			if (stopping()) {
				rc = -ECANCELED;
				break;
			}
			set_diagnostic("reset", NULL, "repopulating");
			rc = reset_guest_ram();
			if (rc) {
				set_diagnostic("reset", NULL, "repopulate-failed");
				break;
			}
		}
		if (rc && probe_report)
			set_diagnostic("linux-probe", NULL, hosted_probe_detail());
	}
	for (i = 0; (op == OP_VERIFY || op == OP_STAGE) && !rc && i < ARRAY_SIZE(files); i++) {
		const struct firmware *view = pending.upload ? &pending.upload->views[i] : NULL;

		if (stopping())
			break;
		set_diagnostic(view ? "upload" : "firmware", files[i].name, "in-progress");
		rc = verify_file(&files[i], view, op == OP_STAGE ? &pending.refs[i] : NULL);
		if (!rc) {
			mutex_lock(&lock);
			state.verified++;
			mutex_unlock(&lock);
		}
	}
	mutex_lock(&lock);
done:
	finish(&state, &pending, rc);
	if (state.rc == -ECANCELED) {
		strscpy(state.stage, "cancelled", sizeof(state.stage));
		strscpy(state.file, "-", sizeof(state.file));
		strscpy(state.detail, "request-cancelled", sizeof(state.detail));
	} else if (!state.rc) {
		strscpy(state.stage, "complete", sizeof(state.stage));
		strscpy(state.file, "-", sizeof(state.file));
		strscpy(state.detail, "ok", sizeof(state.detail));
	}
	if (state.rc)
		dev_err(host, "op=%s failed rc=%d stage=%s file=%s detail=%s\n",
			operations[state.op], state.rc, state.stage, state.file, state.detail);
	else
		dev_info(host, "op=%s complete verified=%u staged=%u ram_pages=%u\n",
			 operations[state.op], state.verified, !!state.staged.refs[0],
			 state.staged.ram.count);
	mutex_unlock(&lock);
}
static DECLARE_WORK(request, preflight);

static ssize_t status_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	const struct hosted_map *ram = &state.staged.ram;
	ssize_t n;

	mutex_lock(&lock);
	{
		const struct hosted_symbol_state *syms = hosted_symbols_state();

		n = sysfs_emit(buf, "mode=preflight state=%s op=%s rc=%d verified=%u staged=%u "
			       "ram_mib=%llu pages_4k=%u index_bytes=%zu "
			       "received=%zu expected=%zu stage=%s file=%s detail=%s "
			       "sym_ready=%u sym_layout=%d sym_count=%u sym_fail=%d "
				       "calls=%llu refused=%llu vhw_revoked=%#x vhw_resets=%llu "
				       "progress=%#llx trace1=%u host_irqs=%llu "
				       "masked_calls=%llu last_guest_daif=%#llx "
				       "fp_saves=%llu last_guest_cpacr=%#llx "
				       "last_fp_saved=%u\n",
			       phases[state.phase], operations[state.op], state.rc, state.verified,
			       !!state.staged.refs[0], ram->count * HOSTED_PAGE_SIZE >> 20,
			       ram->count,
			       ram->capacity * sizeof(*ram->g2h) + ram->slots * sizeof(*ram->h2g),
			       state.incoming ? state.incoming->received : 0, upload_size,
			       state.stage[0] ? state.stage : "-",
			       state.file[0] ? state.file : "-",
			       state.detail[0] ? state.detail : "-",
			       syms->ready, syms->layout, syms->count, syms->fail,
			       (unsigned long long)hosted_ledger_calls(),
			       (unsigned long long)hosted_ledger_refusals(),
			       hosted_vhw_revoked_mask(),
			       (unsigned long long)hosted_vhw_reset_count(),
			       (unsigned long long)hosted_guest_progress(),
			       hosted_guest_trace1_seen(),
				       (unsigned long long)hosted_host_irq_count(),
				       (unsigned long long)hosted_guest_masked_calls(),
				       (unsigned long long)hosted_last_guest_daif(),
				       (unsigned long long)hosted_guest_fp_saved_calls(),
				       (unsigned long long)hosted_last_guest_cpacr(),
				       hosted_last_fpsimd_saved());
	}
	mutex_unlock(&lock);
	return n;
}
static DEVICE_ATTR_ADMIN_RO(status);

static int enqueue_preflight(void)
{
	int rc = 0;

	cpus_read_lock();
	if (!cpu_online(0))
		rc = -ENODEV;
	else if (!queue_work_on(0, worker, &request))
		rc = -EBUSY;
	cpus_read_unlock();
	return rc;
}

static ssize_t control_store(struct device *dev, struct device_attribute *attr,
			     const char *buf, size_t count)
{
	int rc;

	mutex_lock(&lock);
	rc = force_command(buf, count);
	if (rc == -ENOENT)
		rc = submit(&state, buf, count, enqueue_preflight);
	if (rc) {
		dev_err(host, "control rejected rc=%d bytes=%zu\n", rc, count);
	} else if (state.phase == QUEUED) {
		strscpy(state.stage, "queued", sizeof(state.stage));
		strscpy(state.file, "-", sizeof(state.file));
		strscpy(state.detail, "accepted", sizeof(state.detail));
	} else if (state.phase == STOPPING) {
		strscpy(state.stage, "stopping", sizeof(state.stage));
		strscpy(state.file, "-", sizeof(state.file));
		strscpy(state.detail, "cancellation-requested", sizeof(state.detail));
	} else if (state.op == OP_UPLOAD) {
		strscpy(state.stage, "cancelled", sizeof(state.stage));
		strscpy(state.file, "-", sizeof(state.file));
		strscpy(state.detail, "upload-cancelled", sizeof(state.detail));
	} else if (state.op == OP_RELEASE) {
		strscpy(state.stage, "release", sizeof(state.stage));
		strscpy(state.file, "-", sizeof(state.file));
		strscpy(state.detail, "complete", sizeof(state.detail));
	}
	mutex_unlock(&lock);
	if (rc)
		return rc;
	return count;
}
static DEVICE_ATTR_WO(control);

/* Leave i_size at zero so sysfs cannot silently truncate a write at EOF. */
static ssize_t upload_write(struct file *writer, struct kobject *kobj,
			    struct bin_attribute *attr, char *buf, loff_t pos, size_t count)
{
	int rc;

	mutex_lock(&lock);
	rc = upload_chunk(&state, writer, files, upload_size, buf, pos, count);
	if (!rc && (!pos || state.incoming->received == upload_size)) {
		strscpy(state.stage, "upload", sizeof(state.stage));
		strscpy(state.file, "-", sizeof(state.file));
		strscpy(state.detail, state.incoming->received == upload_size ?
			"ready-for-verification" : "receiving", sizeof(state.detail));
	}
	mutex_unlock(&lock);
	if (rc)
		return rc;
	return count;
}
static BIN_ATTR_WO(upload, 0);

static ssize_t rootfs_write(struct file *file, struct kobject *kobj,
			    struct bin_attribute *attr, char *buf,
			    loff_t pos, size_t count)
{
	int rc;

	if (!count)
		return 0;
	rc = hosted_rootfs_upload(pos, buf, count);
	return rc ? rc : count;
}
static BIN_ATTR_WO(rootfs, 0);

static struct bin_attribute *hosted_bin_attrs[] = {
	&bin_attr_upload,
	&bin_attr_rootfs,
	NULL,
};

static struct attribute *hosted_attrs[] = {
	&dev_attr_status.attr,
	&dev_attr_control.attr,
	NULL,
};
static const struct attribute_group hosted_group = {
	.attrs = hosted_attrs,
	.bin_attrs = hosted_bin_attrs,
};

static int __init hosted_init(void)
{
	int rc;

	/* Bound the sum and allocation before publishing the upload interface. */
	if (!files[GUEST_IMAGE].size || files[GUEST_IMAGE].size > GUEST_SYMBOLS_OFF - GUEST_IMAGE_OFF ||
	    !files[GUEST_SYMBOLS].size || files[GUEST_SYMBOLS].size > GUEST_TABLES_OFF - GUEST_SYMBOLS_OFF ||
	    !files[GUEST_DTB].size || files[GUEST_DTB].size > GUEST_IMAGE_OFF - GUEST_DTB_OFF)
		return -EINVAL;
	upload_size = files[GUEST_IMAGE].size + files[GUEST_SYMBOLS].size + files[GUEST_DTB].size;
	if (ram_mib < GUEST_MIN_MIB || ram_mib > GUEST_MAX_MIB)
		return -EINVAL;
	if (!IS_ENABLED(CONFIG_SYSFS) || !IS_ENABLED(CONFIG_FW_LOADER))
		return -EOPNOTSUPP;
	hosted_symbols_init();
	hosted_ledger_reset();
	hosted_vhw_init();
	host = root_device_register(KBUILD_MODNAME);
	if (IS_ERR(host))
		return PTR_ERR(host);
	worker = alloc_workqueue(KBUILD_MODNAME, 0, 1);
	if (!worker) {
		rc = -ENOMEM;
		goto unregister;
	}
	rc = hosted_rootfs_reserve(rootfs_bytes);
	if (rc) {
		destroy_workqueue(worker);
		goto unregister;
	}
	rc = sysfs_create_group(&host->kobj, &hosted_group);
	if (!rc)
		return 0;
	hosted_rootfs_release();
	destroy_workqueue(worker);
unregister:
	root_device_unregister(host);
	return rc;
}

static void __exit hosted_exit(void)
{
	mutex_lock(&lock);
	state.closing = true;
	mutex_unlock(&lock);
	/* Drain sysfs callbacks before flushing the private queue. */
	sysfs_remove_group(&host->kobj, &hosted_group);
	destroy_workqueue(worker);
	discard_upload(state.incoming);
	drop_files(&state.staged);
	hosted_rootfs_release();
	root_device_unregister(host);
}
module_init(hosted_init);
module_exit(hosted_exit);
MODULE_DESCRIPTION("Hosted Linux ARM64 guest preflight");
MODULE_LICENSE("GPL");
MODULE_FIRMWARE("hosted-linux-guest/Image");
MODULE_FIRMWARE("hosted-linux-guest/System.map");
MODULE_FIRMWARE("hosted-linux-guest/guest.dtb");
