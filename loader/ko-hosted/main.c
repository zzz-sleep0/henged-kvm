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
#include <linux/random.h>
#include <linux/sizes.h>
#include <linux/string.h>
#include <linux/vmalloc.h>
#include <linux/workqueue.h>
#include <asm/pgtable-hwdef.h>
#include <asm/ptrace.h>
#include <asm/sysreg.h>

#include "hosted-abi.h"
#include "ledger.h"
#include "io.h"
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
static struct hosted_vm vm;
static struct preflight_state state = { .vm = &vm };

static const char * const vm_states[] = {
	[HOSTED_VM_EMPTY] = "empty",
	[HOSTED_VM_STAGED] = "staged",
	[HOSTED_VM_READY] = "ready",
};

static const char * const vcpu_states[] = {
	[HOSTED_VCPU_IDLE] = "idle",
	[HOSTED_VCPU_RUNNING] = "running",
	[HOSTED_VCPU_EXITED] = "exited",
};

static const char * const exit_names[] = {
	[GUEST_EXIT_NONE] = "none",
	[GUEST_EXIT_REQUESTED] = "requested",
	[GUEST_EXIT_FAULT] = "fault",
	[GUEST_EXIT_REJECTED] = "rejected",
	[GUEST_EXIT_FAILED] = "failed",
	[GUEST_EXIT_RESET] = "guest-reset",
	[GUEST_EXIT_STOPPED] = "stopped",
	[GUEST_EXIT_CHECKPOINT] = "checkpoint",
	[GUEST_EXIT_PREEMPTED] = "preempted",
	[GUEST_EXIT_FORCED_RESET] = "forced-reset",
	[GUEST_EXIT_REVOKED] = "revoked",
	[GUEST_EXIT_VBAR] = "vbar",
	[GUEST_EXIT_INVALID] = "invalid",
};

bool hosted_queue_secondary(unsigned int id, struct work_struct *work)
{
	bool queued;

	cpus_read_lock();
	queued = cpu_online(id) && queue_work_on(id, worker, work);
	cpus_read_unlock();
	return queued;
}

void hosted_abort_group(struct hosted_vcpu *cpu)
{
	struct hosted_vcpu *boot = &cpu->vm->vcpus[0];

	mutex_lock(&lock);
	if (boot->state == HOSTED_VCPU_RUNNING && !boot->request)
		hosted_vcpu_kick(boot, HOSTED_FORCE_STOP);
	mutex_unlock(&lock);
}

void hosted_stop_peers(struct hosted_vm *group)
{
	unsigned int i;

	mutex_lock(&lock);
	for (i = 1; i < HOSTED_MAX_VCPUS; i++)
		hosted_vcpu_kick(&group->vcpus[i], HOSTED_FORCE_STOP);
	mutex_unlock(&lock);
}

long hosted_route_ipi(struct hosted_vm *target, u64 id, u64 nr)
{
	long rc;

	mutex_lock(&lock);
	rc = hosted_send_ipi(target, id, nr);
	mutex_unlock(&lock);
	return rc;
}

int hosted_run_begin(struct hosted_vcpu *vcpu)
{
	mutex_lock(&lock);
	if (cancelled(&state) || vcpu->request) {
		mutex_unlock(&lock);
		return -ECANCELED;
	}
	hosted_vcpu_enter(vcpu);
	mutex_unlock(&lock);
	return 0;
}

void hosted_run_end(struct hosted_vcpu *vcpu, u64 flag, u64 reason)
{
	mutex_lock(&lock);
	hosted_vcpu_exit(vcpu, flag, reason);
	mutex_unlock(&lock);
}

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
	       vm.vcpus[0].request != HOSTED_FORCE_NONE;
	mutex_unlock(&lock);
	return stop;
}

enum hosted_force_reason hosted_pending_request(const struct hosted_vcpu *vcpu)
{
	enum hosted_force_reason reason;

	mutex_lock(&lock);
	reason = vcpu->request;
	if (reason == HOSTED_FORCE_NONE && cancelled(&state))
		reason = HOSTED_FORCE_STOP;
	mutex_unlock(&lock);
	return reason;
}

static void hosted_force_clear(void)
{
	mutex_lock(&lock);
	vm.vcpus[0].request = HOSTED_FORCE_NONE;
	mutex_unlock(&lock);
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
		if (!running_guest(&state))
			return -EALREADY;
		hosted_vhw_reset(&vm.vhw);
		hosted_vcpu_kick(&vm.vcpus[0], HOSTED_FORCE_RESET);
		strscpy(state.stage, "reset", sizeof(state.stage));
		strscpy(state.file, "-", sizeof(state.file));
		strscpy(state.detail, "reset-requested", sizeof(state.detail));
		pr_info("hosted: force reset requested\n");
		return 0;
	}
	if (count > 7 && !strncmp(buf, "revoke ", 7)) {
		if (!running_guest(&state))
			return -EALREADY;
		rc = parse_vhw_name(buf, count, 7, name, sizeof(name));
		if (rc)
			return rc;
		rc = hosted_vhw_revoke(&vm.vhw, name);
		if (rc && rc != -EALREADY)
			return rc;
		hosted_vcpu_kick(&vm.vcpus[0], HOSTED_FORCE_REVOKE);
		strscpy(state.stage, "revoke", sizeof(state.stage));
		strscpy(state.file, "-", sizeof(state.file));
		strscpy(state.detail, "revoke-requested", sizeof(state.detail));
		pr_info("hosted: force revoke of %s requested\n", name);
		return 0;
	}
	if (count > 5 && !strncmp(buf, "deny ", 5)) {
		if (!running_guest(&state))
			return -EALREADY;
		rc = parse_vhw_name(buf, count, 5, name, sizeof(name));
		if (rc)
			return rc;
		rc = hosted_vhw_revoke(&vm.vhw, name);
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
	old = vm.files.ram;
	vm.files.ram = (struct hosted_map){};
	mutex_unlock(&lock);
	guest_ram_release(&old);
	if (stopping())
		return -ECANCELED;
	rc = guest_populate(&fresh, &vm.files, ram_mib, HOSTED_DTB_REG_OFFSET);
	if (rc)
		return rc;
	mutex_lock(&lock);
	vm.files.ram = fresh;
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
		rc = guest_populate(&pending.ram, &vm.files, ram_mib,
				    HOSTED_DTB_REG_OFFSET);
	}
	if (!rc && (op == OP_DRY || op == OP_RUN)) {
		set_diagnostic("probe", NULL, "in-progress");
		rc = hosted_probe(&vm.vcpus[0], op == OP_DRY);
		if (rc)
			set_diagnostic("probe", NULL, vm.vcpus[0].detail);
	}
	if (!rc && op == OP_IRQ_RUN) {
		set_diagnostic("irq-probe", NULL, "in-progress");
		rc = hosted_irq_probe(&vm.vcpus[0]);
		if (rc)
			set_diagnostic("irq-probe", NULL, vm.vcpus[0].detail);
	}
	if (!rc && (op == OP_LINUX_DRY || op == OP_LINUX_RUN ||
		    op == OP_LINUX_BOOT_DRY || op == OP_LINUX_BOOT)) {
		bool boot = op == OP_LINUX_BOOT;
		bool probe_report = false;

		for (;;) {
			if (boot) {
				rc = guest_seed_boot(&vm.files, HOSTED_DTB_REG_OFFSET,
						     HOSTED_DTB_SEED_OFFSET);
				if (rc) {
					set_diagnostic("linux-boot", "guest.dtb", "seed-failed");
					break;
				}
			}
			set_diagnostic("linux-probe", NULL, "in-progress");
			rc = hosted_linux_probe(&vm.vcpus[0],
						op == OP_LINUX_DRY || op == OP_LINUX_BOOT_DRY,
						op == OP_LINUX_BOOT_DRY || boot);
			if (!boot || rc != -EINTR ||
			    vm.vcpus[0].exit_reason != GUEST_EXIT_FORCED_RESET) {
				probe_report = rc != 0;
				break;
			}
			if (vm.io)
				hosted_io_reset(vm.io);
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
			set_diagnostic("linux-probe", NULL, vm.vcpus[0].detail);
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
	if (vm.io) {
		hosted_io_end(vm.io);
		vm.io = NULL;
	}
	if (!state.rc && state.op == OP_POPULATE)
		hosted_vhw_reset(&vm.vhw);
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
			 operations[state.op], state.verified, !!vm.files.refs[0],
			 vm.files.ram.count);
	mutex_unlock(&lock);
}
static DECLARE_WORK(request, preflight);

static ssize_t status_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	const struct hosted_map *ram = &vm.files.ram;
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
			       "last_fp_saved=%u "
			       "hosted_uapi=" HOSTED_UAPI_VERSION " seq=%llu vm=%s vcpu=%s "
			       "runs=%llu exit_reason=%s "
			       "io=%s\n",
			       phases[state.phase], operations[state.op], state.rc, state.verified,
			       !!vm.files.refs[0], ram->count * HOSTED_PAGE_SIZE >> 20,
			       ram->count,
			       ram->capacity * sizeof(*ram->g2h) + ram->slots * sizeof(*ram->h2g),
			       state.incoming ? state.incoming->received : 0, upload_size,
			       state.stage[0] ? state.stage : "-",
			       state.file[0] ? state.file : "-",
			       state.detail[0] ? state.detail : "-",
			       syms->ready, syms->layout, syms->count, syms->fail,
			       (unsigned long long)hosted_ledger_calls(),
			       (unsigned long long)hosted_ledger_refusals(),
			       hosted_vhw_revoked_mask(&vm.vhw),
			       (unsigned long long)hosted_vhw_reset_count(&vm.vhw),
			       READ_ONCE(vm.vcpus[0].arch.probe_progress),
			       READ_ONCE(vm.vcpus[0].arch.trace1_seen),
			       READ_ONCE(vm.vcpus[0].arch.host_irq_count),
			       READ_ONCE(vm.vcpus[0].arch.guest_masked_calls),
			       READ_ONCE(vm.vcpus[0].arch.last_guest_daif),
			       READ_ONCE(vm.vcpus[0].arch.guest_fp_saved_calls),
			       READ_ONCE(vm.vcpus[0].arch.last_guest_cpacr),
			       READ_ONCE(vm.vcpus[0].arch.last_fpsimd_saved),
			       state.sequence, vm_states[hosted_vm_state(&vm)],
			       vcpu_states[vm.vcpus[0].state],
			       vm.vcpus[0].runs, exit_names[vm.vcpus[0].exit_reason],
			       vm.io ? "vmm" : "none");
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

/* Publish transport and queue entry under the same lock as sysfs. */
int hosted_io_start(struct hosted_io *io, u64 seq)
{
	int rc;

	mutex_lock(&lock);
	if (state.closing)
		rc = -ESHUTDOWN;
	else if (state.sequence != seq)
		rc = -ESTALE;
	else if (vm.io || hosted_io_started(io))
		rc = -EBUSY;
	else if (state.phase != DONE || state.op != OP_LINUX_BOOT_DRY || state.rc)
		rc = -EINVAL;
	else {
		rc = submit(&state, "linux boot", enqueue_preflight);
		if (!rc) {
			state.sequence++;
			hosted_io_begin(io);
			vm.io = io;
		}
	}
	mutex_unlock(&lock);
	return rc;
}

void hosted_io_detach(struct hosted_io *io)
{
	mutex_lock(&lock);
	if (vm.io == io && state.phase != STOPPING) {
		state.phase = STOPPING;
		state.sequence++;
		hosted_vcpu_kick(&vm.vcpus[0], HOSTED_FORCE_STOP);
	}
	mutex_unlock(&lock);
}

static ssize_t control_store(struct device *dev, struct device_attribute *attr,
			     const char *buf, size_t count)
{
	int rc;

	mutex_lock(&lock);
	rc = control_write(&state, buf, count, force_command, enqueue_preflight);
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

static struct bin_attribute *hosted_bin_attrs[] = {
	&bin_attr_upload,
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
	hosted_init_vcpus(&vm);
	hosted_vhw_init(&vm.vhw);
	host = root_device_register(KBUILD_MODNAME);
	if (IS_ERR(host))
		return PTR_ERR(host);
	worker = alloc_workqueue(KBUILD_MODNAME, 0, 1);
	if (!worker) {
		rc = -ENOMEM;
		goto unregister;
	}
	rc = sysfs_create_group(&host->kobj, &hosted_group);
	if (!rc) {
		rc = hosted_io_register(&vm);
		if (!rc)
			return 0;
		sysfs_remove_group(&host->kobj, &hosted_group);
	}
	destroy_workqueue(worker);
unregister:
	root_device_unregister(host);
	return rc;
}

static void __exit hosted_exit(void)
{
	mutex_lock(&lock);
	state.closing = true;
	if (vm.vcpus[0].state == HOSTED_VCPU_RUNNING &&
	    vm.vcpus[0].request == HOSTED_FORCE_NONE)
		hosted_vcpu_kick(&vm.vcpus[0], HOSTED_FORCE_STOP);
	mutex_unlock(&lock);
	hosted_io_unregister();
	/* Drain sysfs callbacks before flushing the private queue. */
	sysfs_remove_group(&host->kobj, &hosted_group);
	destroy_workqueue(worker);
	discard_upload(state.incoming);
	drop_files(&vm.files);
	root_device_unregister(host);
}
module_init(hosted_init);
module_exit(hosted_exit);
MODULE_DESCRIPTION("Hosted Linux ARM64 cooperative VM backend");
MODULE_LICENSE("GPL");
MODULE_FIRMWARE("hosted-linux-guest/Image");
MODULE_FIRMWARE("hosted-linux-guest/System.map");
MODULE_FIRMWARE("hosted-linux-guest/guest.dtb");
