// SPDX-License-Identifier: GPL-2.0-only
#include "model.h"
/* Validate a paired guest build without mapping or executing guest code. */
#include <crypto/hash.h>
#include <crypto/sha2.h>
#include <linux/cpu.h>
#include <linux/device.h>
#include <linux/delay.h>
#include <linux/file.h>
#include <linux/uaccess.h>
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
module_param(ram_mib, uint, 0);
MODULE_PARM_DESC(ram_mib, "Total guest MiB for populate, including 128 MiB of bootstrap space");
unsigned int hosted_boot_checkpoint;
module_param_named(checkpoint, hosted_boot_checkpoint, uint, 0);
MODULE_PARM_DESC(checkpoint, "Stop at this guest trace id or initcall stage (0 disables)");
unsigned int hosted_guest_spin;
module_param_named(guest_spin, hosted_guest_spin, uint, 0);
MODULE_PARM_DESC(guest_spin, "Return HOSTED_EVENT_SPIN from TRACE 1 for a no-hostcall stop test");
unsigned int hosted_guest_vhw;
module_param_named(guest_vhw, hosted_guest_vhw, uint, 0);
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
/* Rebuild the private boot data on every entry, including guest reboot.
 * The immutable upload outlives the VMM mapping and guest free_initrd_mem(). */
static int guest_boot_data(const struct guest_files *set)
{
	const struct guest_upload *u = set->upload;
	const struct hosted_map *ram = &set->ram;
	u64 size = ram->count * HOSTED_PAGE_SIZE, off;
	__be64 start, end;
	int rc;

	if (!u)
		return 0;
	if (u->append[0]) {
		const unsigned char space = ' ';

		rc = guest_copy(ram, GUEST_DTB_OFF + HOSTED_DTB_APPEND_OFFSET, &space, 1);
		if (!rc)
			rc = guest_copy(ram, GUEST_DTB_OFF + HOSTED_DTB_APPEND_OFFSET + 1,
					(const unsigned char *)u->append, strlen(u->append) + 1);
		if (rc)
			return rc;
	}
	if (!u->initrd_size)
		return 0;
	if (u->initrd_size > size || size - u->initrd_size < GUEST_RAM_OFF + SZ_32M)
		return -ENOSPC;
	off = round_down(size - u->initrd_size, HOSTED_PAGE_SIZE);
	start = cpu_to_be64(ram->base + off);
	end = cpu_to_be64(ram->base + off + u->initrd_size);
	rc = guest_copy(ram, off, u->initrd, u->initrd_size);
	if (!rc)
		rc = guest_copy(ram, GUEST_DTB_OFF + HOSTED_DTB_START_OFFSET,
				(const unsigned char *)&start, sizeof(start));
	if (!rc)
		rc = guest_copy(ram, GUEST_DTB_OFF + HOSTED_DTB_END_OFFSET,
				(const unsigned char *)&end, sizeof(end));
	return rc;
}

static size_t upload_size;

static struct workqueue_struct *worker;
static DEFINE_MUTEX(lock);
static struct hosted_vm vm;
static struct preflight_state state = { .vm = &vm };
#include "pool.h"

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
	[GUEST_EXIT_REBOOT] = "guest-reboot",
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
	if (smp_processor_id() != vm.vcpus[0].host_cpu) {
		reason = "wrong-host-cpu";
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
		rc = request_firmware_direct(&fw, file->name, hosted_device());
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
				unsigned char count = '0' + vm.nr_vcpus;

				rc = guest_seed_boot(&vm.files, HOSTED_DTB_REG_OFFSET,
						     HOSTED_DTB_SEED_OFFSET);
				if (!rc)
					rc = guest_copy(&vm.files.ram, GUEST_DTB_OFF +
							HOSTED_DTB_CPUS_OFFSET, &count, 1);
				if (!rc)
					rc = guest_boot_data(&vm.files);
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
			    (vm.vcpus[0].exit_reason != GUEST_EXIT_FORCED_RESET &&
			     vm.vcpus[0].exit_reason != GUEST_EXIT_REBOOT)) {
				probe_report = rc != 0;
				break;
			}
			if (vm.io && hosted_io_reset(vm.io)) {
				set_diagnostic("reset", NULL, "device-reset-failed");
				rc = -EIO;
				break;
			}
			hosted_model_reset();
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
		hosted_model_reset();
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
		dev_err(hosted_device(), "op=%s failed rc=%d stage=%s file=%s detail=%s\n",
			operations[state.op], state.rc, state.stage, state.file, state.detail);
	else
		dev_info(hosted_device(), "op=%s complete verified=%u staged=%u ram_pages=%u\n",
			 operations[state.op], state.verified, !!vm.files.refs[0],
			 vm.files.ram.count);
	mutex_unlock(&lock);
}
static DECLARE_WORK(request, preflight);

static ssize_t format_status(char *buf)
{
	const struct hosted_map *ram = &vm.files.ram;
	ssize_t n;

	mutex_lock(&lock);
	{
		const struct hosted_symbol_state *syms = hosted_symbols_state();
		unsigned int running = 0;

		for (unsigned int i = 0; i < vm.nr_vcpus; i++)
			if (vm.vcpus[i].state == HOSTED_VCPU_RUNNING)
				running |= BIT(i);

		n = scnprintf(buf, sizeof(struct hkvm_status), "mode=preflight state=%s op=%s rc=%d verified=%u staged=%u "
			       "ram_mib=%llu pages_4k=%u index_bytes=%zu "
			       "received=%zu expected=%zu kernel_bytes=%zu stage=%s file=%s detail=%s "
			       "sym_ready=%u sym_layout=%d sym_count=%u sym_fail=%d "
			       "calls=%llu refused=%llu vhw_revoked=%#x vhw_resets=%llu "
			       "progress=%#llx trace1=%u host_irqs=%llu "
			       "masked_calls=%llu last_guest_daif=%#llx "
			       "fp_saves=%llu last_guest_cpacr=%#llx "
			       "last_fp_saved=%u kgsl=1 "
			       "hosted_uapi=" HOSTED_UAPI_VERSION " seq=%llu vm=%s vcpu=%s "
			       "runs=%llu exit_reason=%s "
			       "io=%s",
			       phases[state.phase], operations[state.op], state.rc, state.verified,
			       !!vm.files.refs[0], ram->count * HOSTED_PAGE_SIZE >> 20,
			       ram->count,
			       ram->capacity * sizeof(*ram->g2h) + ram->slots * sizeof(*ram->h2g),
			       state.incoming ? state.incoming->received : 0, upload_size, files[GUEST_IMAGE].size,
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
		n += scnprintf(buf + n, 4096 - n, " cpus=%u pin=", vm.nr_vcpus);
		for (unsigned int i = 0; i < vm.nr_vcpus; i++)
			n += scnprintf(buf + n, 4096 - n, "%s%u", i ? "," : "",
				       vm.vcpus[i].host_cpu);
		n += scnprintf(buf + n, 4096 - n, " running_mask=%#x\n", running);
	}
	mutex_unlock(&lock);
	return n;
}


static int enqueue_preflight(void)
{
	int rc = 0;

	cpus_read_lock();
	if (!cpu_online(vm.vcpus[0].host_cpu))
		rc = -ENODEV;
	else if (!queue_work_on(vm.vcpus[0].host_cpu, worker, &request))
		rc = -EBUSY;
	cpus_read_unlock();
	return rc;
}

/* Publish transport and queue entry under the control mutex. */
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

static int manage_command(const char *buf, size_t count, bool owner)
{
	static const char * const allowed[] = {
		"stop", "reset", "release",
		"check", "run", "irq run", "stage", "populate",
		"linux run", "linux boot dry",
	};
	const char *cmd = buf;
	size_t len = count;
	unsigned int i;
	int rc;

	mutex_lock(&lock);
	rc = control_prefix(&state, &cmd, &len);
	if (rc)
		goto out;
	for (i = 0; i < ARRAY_SIZE(allowed); i++)
		if (len == strlen(allowed[i]) && !memcmp(cmd, allowed[i], len))
			break;
	if (i == ARRAY_SIZE(allowed) || (!owner && i >= 3)) {
		rc = -EPERM;
		goto out;
	}
	rc = control_write(&state, buf, count, force_command, enqueue_preflight);
	if (rc) {
		dev_err(hosted_device(), "control rejected rc=%d bytes=%zu\n", rc, count);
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
		pool_free(vm.pool);
		vm.pool = NULL;
		strscpy(state.stage, "release", sizeof(state.stage));
		strscpy(state.file, "-", sizeof(state.file));
		strscpy(state.detail, "complete", sizeof(state.detail));
	}
out:
	mutex_unlock(&lock);
	return rc;
}

/* Publish a complete immutable upload or nothing. No file reference may
 * remain on the upload: this misc fd itself pins the module. */
static int manage_image(struct file *file, const struct hkvm_boot *boot)
{
	const struct hkvm_image *image = &boot->image;
	void *data, *initrd = NULL;
	int rc;

	if (boot->length > HKVM_INITRD_MAX ||
	    !!boot->length != !!boot->initrd ||
	    !memchr(boot->append, 0, sizeof(boot->append)))
		return -EINVAL;
	if (image->size != upload_size)
		return -EMSGSIZE;
	data = vmalloc(upload_size);
	if (!data)
		return -ENOMEM;
	if (copy_from_user(data, u64_to_user_ptr(image->address), upload_size)) {
		vfree(data);
		return -EFAULT;
	}
	if (boot->length) {
		if (!guest_has_room(DIV_ROUND_UP(boot->length, HOSTED_PAGE_SIZE))) {
			vfree(data);
			return -ENOMEM;
		}
		initrd = vmalloc(boot->length);
		if (!initrd || copy_from_user(initrd, u64_to_user_ptr(boot->initrd), boot->length)) {
			rc = initrd ? -EFAULT : -ENOMEM;
			vfree(initrd);
			vfree(data);
			return rc;
		}
	}
	mutex_lock(&lock);
	rc = image->seq != state.sequence ? -ESTALE :
		upload_chunk(&state, file, files, upload_size, data, 0, upload_size);
	if (!rc) {
		state.incoming->initrd = initrd;
		state.incoming->initrd_size = boot->length;
		strscpy(state.incoming->append, boot->append, sizeof(state.incoming->append));
		initrd = NULL;
		fput(state.incoming->writer);
		state.incoming->writer = NULL;
		strscpy(state.stage, "upload", sizeof(state.stage));
		strscpy(state.detail, "ready-for-verification", sizeof(state.detail));
	}
	mutex_unlock(&lock);
	vfree(initrd);
	vfree(data);
	return rc;
}

static int manage_config(const struct hkvm_config *cfg)
{
	unsigned int i, j;
	int rc = 0;

	static_assert(HKVM_MAX_CPUS == HOSTED_MAX_VCPUS);
	if (!cfg->count || cfg->count > HOSTED_MAX_VCPUS ||
	    cfg->ram_mib < GUEST_MIN_MIB || cfg->ram_mib > GUEST_MAX_MIB)
		return -EINVAL;
	mutex_lock(&lock);
	if (state.sequence != cfg->seq)
		rc = -ESTALE;
	else if ((state.phase != IDLE && state.phase != DONE) ||
		 hosted_vm_state(&vm) != HOSTED_VM_EMPTY || state.closing)
		rc = -EBUSY;
	cpus_read_lock();
	for (i = 0; !rc && i < cfg->count; i++) {
		unsigned int cpu = cfg->host_cpu[i];

		if (cpu >= nr_cpu_ids || !cpu_online(cpu))
			rc = -ENODEV;
		for (j = 0; j < i; j++)
			if (cfg->host_cpu[j] == cpu)
				rc = -EINVAL;
	}
	if (!rc) {
		for (i = 0; i < cfg->count; i++)
			vm.vcpus[i].host_cpu = cfg->host_cpu[i];
		vm.nr_vcpus = cfg->count;
		ram_mib = cfg->ram_mib;
		state.sequence++;
	}
	cpus_read_unlock();
	mutex_unlock(&lock);
	return rc;
}

long hosted_manage(struct file *file, unsigned int cmd, void __user *arg)
{
	struct hkvm_command request;
	struct hkvm_status *status;
	struct hkvm_boot *boot;
	struct hkvm_config cfg;
	size_t n;
	int rc;

	if (cmd == HKVM_STATUS) {
		status = kzalloc(sizeof(*status), GFP_KERNEL);
		if (!status)
			return -ENOMEM;
		format_status(status->text);
		rc = copy_to_user(arg, status, sizeof(*status)) ? -EFAULT : 0;
		kfree(status);
		return rc;
	}
	if (!(file->f_mode & FMODE_WRITE))
		return -EBADF;
	if (cmd == HKVM_COMMAND) {
		if (copy_from_user(&request, arg, sizeof(request)))
			return -EFAULT;
		n = strnlen(request.text, sizeof(request.text));
		if (n == sizeof(request.text) || strncmp(request.text, HOSTED_CONTROL_PREFIX,
						       sizeof(HOSTED_CONTROL_PREFIX) - 1))
			return -EINVAL;
		return manage_command(request.text, n, !!file->private_data);
	}
	if (!file->private_data)
		return -EBADF;
	if (cmd == HKVM_POOL_QUERY || cmd == HKVM_POOL_REGISTER || cmd == HKVM_POOL_EXPORT)
		return manage_pool(cmd, arg);
	if (cmd == HKVM_IMAGE || cmd == HKVM_BOOT) {
		boot = kzalloc(sizeof(*boot), GFP_KERNEL);
		if (!boot)
			return -ENOMEM;
		rc = copy_from_user(boot, arg, _IOC_SIZE(cmd)) ? -EFAULT : manage_image(file, boot);
		kfree(boot);
		return rc;
	}
	if (cmd == HKVM_CONFIG) {
		if (copy_from_user(&cfg, arg, sizeof(cfg)))
			return -EFAULT;
		return manage_config(&cfg);
	}
	return -ENOTTY;
}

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
	if (!IS_ENABLED(CONFIG_FW_LOADER))
		return -EOPNOTSUPP;
	hosted_symbols_init();
	hosted_ledger_reset();
	hosted_init_vcpus(&vm);
	vm.nr_vcpus = 1;
	hosted_vhw_init(&vm.vhw);
	worker = alloc_workqueue(KBUILD_MODNAME, 0, 1);
	if (!worker)
		return -ENOMEM;
	rc = hosted_model_init();
	if (!rc) {
		rc = hosted_io_register(&vm);
		if (rc)
			hosted_model_exit();
	}
	if (rc)
		destroy_workqueue(worker);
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
	destroy_workqueue(worker);
	hosted_io_unregister();
	pool_free(vm.pool);
	hosted_model_exit();
	discard_upload(state.incoming);
	drop_files(&vm.files);
}
module_init(hosted_init);
module_exit(hosted_exit);
MODULE_DESCRIPTION("Hosted Linux ARM64 cooperative VM backend");
MODULE_LICENSE("GPL");
MODULE_FIRMWARE("hosted-linux-guest/Image");
MODULE_FIRMWARE("hosted-linux-guest/System.map");
MODULE_FIRMWARE("hosted-linux-guest/guest.dtb");
