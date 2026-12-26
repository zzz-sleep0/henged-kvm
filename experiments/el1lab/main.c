// EL1 lab: host vector + sensitive-page PXN + ledger simulation.
// Proves: normal page runs native with zero traps; TPIDR_EL1 MSR/MRS in a PXN
// page enter the module's own EL1 vector, update the ledger, and never touch
// the physical system register.
#include <linux/module.h>
#include <linux/init.h>
#include <linux/kernel.h>
#include <linux/vmalloc.h>
#include <linux/string.h>
#include <asm/ptrace.h>
#include <asm/cacheflush.h>
#include <asm/sysreg.h>
#include "core.h"
#include "hint.h"

extern unsigned long sh_vectors[];
extern long sh_call_asm(void *fn);

struct ledger {
	u64 tpidr;
};

static struct ledger led;
static u64 phys_tpidr_before, phys_tpidr_after;
static unsigned long vpage, epage, vbar_before;
static int (*set_memory_x_fn)(unsigned long addr, int numpages);
static u32 sync_hits, sync_msr, sync_mrs, sync_other, translations;
static unsigned long clone_page;
static u32 clone_version;
static bool clone_valid;
static u64 clone_source_va;

static void put32(void *p, unsigned off, u32 w)
{
	memcpy((u8 *)p + off, &w, 4);
}

static u32 fnv1a(const void *p, size_t n)
{
	const u8 *b = p;
	u32 h = 2166136261u;
	size_t i;

	for (i = 0; i < n; i++)
		h = (h ^ b[i]) * 16777619u;
	return h;
}

static u32 ldr_x_imm(unsigned rt, unsigned rn, unsigned off)
{
	return 0xf9400000u | ((off / 8) << 10) | (rn << 5) | rt;
}
static u32 str_x_imm(unsigned rt, unsigned rn, unsigned off)
{
	return 0xf9000000u | ((off / 8) << 10) | (rn << 5) | rt;
}

/* translate: copy the trapped page into the executable clone; rewrite
 * TPIDR_EL1 MSR/MRS one-for-one into ldr/str through x16, which the trap
 * handler points at the guest ledger. Same instruction count keeps all
 * PC-relative offsets and branch targets valid. */
static void sh_translate(unsigned long src)
{
	const u8 *s = (const u8 *)src;
	u8 *d = (u8 *)clone_page;
	unsigned off;

	memcpy(d, s, 4096);
	for (off = 0; off < 4096; off += 4) {
		u32 w;

		memcpy(&w, d + off, 4);
		if ((w & 0xffffffe0u) == 0xd518d080u) /* MSR TPIDR_EL1, Xt */
			put32(d, off, str_x_imm(w & 31, 16, 0));
		else if ((w & 0xffffffe0u) == 0xd538d080u) /* MRS Xt, TPIDR_EL1 */
			put32(d, off, ldr_x_imm(w & 31, 16, 0));
	}
	caches_clean_inval_pou(clone_page, clone_page + 4096);
	clone_version = fnv1a((const void *)src, 4096);
	clone_source_va = src;
	clone_valid = true;
	translations++;
}

/* called from sh_el1h_sync with frame = pt_regs layout, esr/far from sysregs */
void sh_sync_c(struct pt_regs *f, u64 esr, u64 far)
{
	unsigned long src, off;

	sync_hits++;
	if (((esr >> 26) & 0x3f) != 0x21 || (esr & 0x3c) != 0x0c) {
		sync_other++;
		f->pc += 4;
		return;
	}
	src = f->pc & ~0xfffUL;
	off = f->pc & 0xfffUL;
	if (!clone_valid || clone_source_va != src ||
	    clone_version != fnv1a((const void *)src, 4096))
		sh_translate(src);
	f->regs[16] = (unsigned long)&led; /* ledger base for the clone */
	f->pc = clone_page + off;
}

static int __init el1lab_init(void)
{
	unsigned long flags;
	unsigned long vr, kf;
	u64 r;
	int rc;

	find_kallsyms_base();
	pr_info("[el1lab] klnum=%u\n", (u32)klnum_val);
	if (!klnum_val)
		return -ENODATA;
	set_memory_x_fn = (void *)kallsyms_name_to_addr("set_memory_x");
	if (!set_memory_x_fn)
		return -ENOENT;

	vpage = (unsigned long)vmalloc(4096); /* left PXN */
	epage = (unsigned long)vmalloc(4096);
	clone_page = (unsigned long)vmalloc(4096);
	if (!vpage || !epage || !clone_page)
		return -ENOMEM;
	rc = set_memory_x_fn(epage, 1);
	if (rc)
		return rc;
	rc = set_memory_x_fn(clone_page, 1);
	if (rc)
		return rc;

	/* normal (executable) page: movz x0,#1; add x0,x0,#2; ret */
	put32((void *)epage, 0, 0xd2800020u);
	put32((void *)epage, 4, 0x91000800u);
	put32((void *)epage, 8, 0xd65f03c0u);
	/* sensitive (PXN) page: movz x0,#42; msr tpidr_el1,x0; mrs x1,tpidr_el1;
	 * add x0,x0,x1; ret */
	put32((void *)vpage, 0, 0xd2800540u);
	put32((void *)vpage, 4, 0xd518d080u);
	put32((void *)vpage, 8, 0xd538d081u);
	put32((void *)vpage, 12, 0x8b010000u);
	put32((void *)vpage, 16, 0xd65f03c0u);
	caches_clean_inval_pou(epage, epage + 4096);
	caches_clean_inval_pou(vpage, vpage + 4096);

	led.tpidr = 5;
	phys_tpidr_before = read_sysreg(tpidr_el1);

	pr_info("[el1lab] epage=%lx vpage=%lx led.tpidr=%llu phys=%llx\n",
		epage, vpage, (unsigned long long)led.tpidr,
		(unsigned long long)phys_tpidr_before);

	/* install our vectors on this CPU only, with IRQs masked */
	local_irq_save(flags);
	vbar_before = read_sysreg_s(SYS_VBAR_EL1);
	write_sysreg_s((unsigned long)sh_vectors, SYS_VBAR_EL1);
	isb();

	r = sh_call_asm((void *)epage);
	pr_info("[el1lab] normal page r=%llu (expect 3) sync_hits=%u\n",
		(unsigned long long)r, sync_hits);
	r = sh_call_asm((void *)vpage);
	pr_info("[el1lab] sensitive page r=%llu (expect 84) hits=%u translations=%u led=%llu\n",
		(unsigned long long)r, sync_hits, translations,
		(unsigned long long)led.tpidr);

	/* second call: clone is cached, no new translation; ledger persists */
	r = sh_call_asm((void *)vpage);
	pr_info("[el1lab] second call r=%llu (expect 84) hits=%u translations=%u led=%llu\n",
		(unsigned long long)r, sync_hits, translations,
		(unsigned long long)led.tpidr);

	write_sysreg_s(vbar_before, SYS_VBAR_EL1);
	isb();
	local_irq_restore(flags);

	phys_tpidr_after = read_sysreg(tpidr_el1);
	pr_info("[el1lab] phys tpidr before=%llx after=%llx %s\n",
		(unsigned long long)phys_tpidr_before,
		(unsigned long long)phys_tpidr_after,
		phys_tpidr_before == phys_tpidr_after ? "UNCHANGED" : "CHANGED!");
	if (r == 84 && led.tpidr == 42 && sync_hits == 2 &&
	    translations == 1 && phys_tpidr_before == phys_tpidr_after)
		pr_info("[el1lab] PASS el1-vector+ledger\n");
	else
		pr_info("[el1lab] FAIL el1-vector+ledger\n");
	return 0;
}

static void __exit el1lab_exit(void)
{
	if (vpage)
		vfree((void *)vpage);
	if (epage)
		vfree((void *)epage);
	if (clone_page)
		vfree((void *)clone_page);
}
module_init(el1lab_init); module_exit(el1lab_exit);
MODULE_LICENSE("GPL");
