// SPDX-License-Identifier: GPL-2.0-only
/*
 * One-shot panic firewall for hosted-guest triage on the host kernel.
 *
 * This is deliberately not a safety mechanism for production.  It turns
 * the first call to panic() into a return to its caller after leaving the
 * existing Oops/BUG report and a fresh stack dump in the kernel log.  The
 * caller (for example arm64 die()) can then finish unwinding the oops and
 * kill the faulting task instead of resetting the device.
 *
 * The Oops/BUG report is printed before die() calls panic, so skipping
 * panic() preserves the useful fault report.  panic()'s own formatted
 * message is only partially reproduced here (its format string is logged,
 * not its variadic arguments), and panic notifiers/reboot are skipped.
 *
 * The first intercepted panic returns through a context that the kernel
 * considers unrecoverable.  To keep that from becoming an uncontrolled
 * reset, a latch records the first use.  Any later panic is held in the
 * hook forever rather than allowed to enter panic's reboot path.  A reboot
 * must therefore be requested explicitly (and may require a manual reset
 * if the held CPU is needed by the normal reboot path).
 */
#include <linux/atomic.h>
#include <linux/init.h>
#include <linux/kprobes.h>
#include <linux/module.h>
#include <linux/percpu.h>
#include <linux/printk.h>
#include <asm/processor.h>
#include <asm/ptrace.h>

static int armed = 1;
module_param(armed, int, 0644);
MODULE_PARM_DESC(armed, "Intercept panic(); first panic returns, later panics are held");

static DEFINE_PER_CPU(bool, in_panic_wall);
static atomic_t panic_tripped = ATOMIC_INIT(0);

static int panic_wall_pre_handler(struct kprobe *p, struct pt_regs *regs)
{
	const char *fmt = (const char *)regs->regs[0];
	unsigned long lr = regs->regs[30];

	/*
	 * A panic raised while this hook is already printing (for example from
	 * a broken console path) must not recurse.  It is also not a useful
	 * second diagnosis; return to its caller as well.
	 */
	if (this_cpu_read(in_panic_wall)) {
		instruction_pointer_set(regs, lr);
		return 1;
	}

	if (!READ_ONCE(armed))
		return 0;

	/*
	 * The first panic is allowed to return so the triage session can
	 * continue.  Once that has happened, never enter panic() again: a
	 * second panic would reset the device while the source tree may be
	 * half fixed.  Hold the faulting CPU instead, leaving the reboot under
	 * the operator's control.
	 */
	if (atomic_cmpxchg(&panic_tripped, 0, 1) != 0) {
		pr_emerg("panic_wall: second panic blocked on CPU%d; manual reboot required\n",
			 raw_smp_processor_id());
		for (;;)
			cpu_relax();
	}

	this_cpu_write(in_panic_wall, true);
	pr_emerg("panic_wall: intercepted panic (fmt: %s), caller %pS, returning to %pS\n",
		 fmt ? fmt : "(null)", (void *)regs->pc, (void *)lr);
	dump_stack();
	this_cpu_write(in_panic_wall, false);

	/*
	 * panic() has not run and its prologue has not modified the caller's
	 * stack.  A return through the original link register therefore lands
	 * at the instruction after the call in the caller.
	 */
	instruction_pointer_set(regs, lr);
	return 1;
}

static struct kprobe panic_kp = {
	.symbol_name = "panic",
	.pre_handler = panic_wall_pre_handler,
};

static int __init panic_wall_init(void)
{
	int rc;

	rc = register_kprobe(&panic_kp);
	if (rc) {
		pr_err("panic_wall: register_kprobe(panic) failed: %d\n", rc);
		return rc;
	}
	pr_info("panic_wall: hook installed on panic at %px; first return, later panics held (armed=%d)\n",
		panic_kp.addr, armed);
	return 0;
}

static void __exit panic_wall_exit(void)
{
	unregister_kprobe(&panic_kp);
}

module_init(panic_wall_init);
module_exit(panic_wall_exit);

MODULE_LICENSE("GPL");
MODULE_AUTHOR("hosted work");
MODULE_DESCRIPTION("One-shot panic() return hook for host-side guest triage");
