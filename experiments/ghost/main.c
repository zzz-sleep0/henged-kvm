// Step 1: verify a kprobe on die_kernel_fault can redirect an EL1 exec fault
// to a module function. Only the faulting pt_regs (arg3) is modified; the
// kprobe's own regs->pc is set to LR so die_kernel_fault is skipped.
#include <linux/module.h>
#include <linux/init.h>
#include <linux/kernel.h>
#include <linux/kprobes.h>
#include <linux/vmalloc.h>
#include "core.h"
#include "hint.h"

extern long ghost_call_asm(void *fn);
extern long ghost_target_asm(void);

static struct kprobe kp;
static unsigned long fault_va;
static unsigned long target_fn;
static int hits;

static int pre(struct kprobe *p, struct pt_regs *regs)
{
	unsigned long addr = (unsigned long)regs->regs[1];
	unsigned long esr = (unsigned long)regs->regs[2];
	struct pt_regs *fr = (struct pt_regs *)(unsigned long)regs->regs[3];

	if (!fr || addr < fault_va || addr >= fault_va + 4096)
		return 0;
	hits++;
	pr_info("[ghost] hit addr=%lx esr=%lx ec=%lx fsc=%lx frpc=%lx lr=%lx\n",
		addr, esr, (esr >> 26) & 0x3f, esr & 0x3f,
		(unsigned long)fr->pc, (unsigned long)regs->regs[30]);
	fr->pc = target_fn;
	regs->pc = (unsigned long)regs->regs[30]; /* return from die_kernel_fault */
	return 1;
}

static int __init ghost_init(void)
{
	unsigned long a;
	int rc;

	pr_info("[ghost] init\n");
	find_kallsyms_base();
	pr_info("[ghost] kallsyms n=%u\n", (u32)klnum_val);
	if (!klnum_val)
		return -ENODATA;
	a = kallsyms_name_to_addr("die_kernel_fault");
	pr_info("[ghost] die_kernel_fault=%lx\n", a);
	fault_va = (unsigned long)vmalloc(4096);
	target_fn = (unsigned long)ghost_target_asm;
	memset(&kp, 0, sizeof kp);
	kp.addr = (kprobe_opcode_t *)a;
	kp.pre_handler = pre;
	rc = register_kprobe(&kp);
	pr_info("[ghost] register=%d va=%lx target=%lx\n", rc, fault_va, target_fn);
	if (rc)
		return rc;
	{
		long r = ghost_call_asm((void *)fault_va);
		pr_info("[ghost] returned r=%ld hits=%d\n", r, hits);
	}
	unregister_kprobe(&kp);
	pr_info("[ghost] done\n");
	return 0;
}
static void __exit ghost_exit(void) { if (fault_va) vfree((void *)fault_va); }
module_init(ghost_init); module_exit(ghost_exit);
MODULE_LICENSE("GPL");
