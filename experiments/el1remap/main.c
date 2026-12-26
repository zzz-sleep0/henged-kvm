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
#include <asm/pgtable.h>
#include <asm/pgtable-prot.h>
#include <asm/tlbflush.h>
#include <asm/io.h>
#ifndef __nocfi
#define __nocfi
#endif
#include "core.h"
#include "hint.h"

extern unsigned long sh_vectors[];
extern long sh_call_asm(void *fn, void *ledger);

struct ledger {
	u64 tpidr;
};

static struct ledger led;
static u64 phys_tpidr_before, phys_tpidr_after;
static unsigned long vpage, epage, vbar_before;
static int (*set_memory_x_fn)(unsigned long addr, int numpages);
static u32 sync_hits, sync_msr, sync_mrs, sync_other, translations;
static unsigned long clone_page; /* physical page, installed at same VA */
static unsigned long orig_page;
static u32 clone_version;
static bool clone_valid;
static struct mm_struct *init_mm_p;
typedef int (*apply_fn_t)(struct mm_struct *, unsigned long, unsigned long, pte_fn_t, void *);
static apply_fn_t apply_fn;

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

struct pte_install {
	unsigned long pa;
	pgprot_t prot;
};

static int replace_pte(pte_t *ptep, unsigned long addr, void *data)
{
	struct pte_install *in = data;
	pte_t pte = pfn_pte(in->pa >> PAGE_SHIFT, in->prot);

	set_pte(ptep, pte);
	return 0;
}

__nocfi static void install_same_va(unsigned long va, unsigned long phys, pgprot_t prot)
{
	struct pte_install in = { .pa = phys, .prot = prot };

	apply_fn(init_mm_p, va, PAGE_SIZE, replace_pte, &in);
	flush_tlb_kernel_range(va, va + PAGE_SIZE);
	isb();
}

/* translate: copy the trapped page into the clone physical page; rewrite
 * TPIDR_EL1 MSR/MRS one-for-one into ldr/str through x16. Same instruction
 * count keeps all PC-relative offsets and branch targets valid. The clone is
 * installed at the SAME virtual address, so ADRP/LR/PAC stay correct. */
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
			put32(d, off, str_x_imm(w & 31, 19, 0));
		else if ((w & 0xffffffe0u) == 0xd538d080u) /* MRS Xt, TPIDR_EL1 */
			put32(d, off, ldr_x_imm(w & 31, 19, 0));
	}
	caches_clean_inval_pou((unsigned long)d, (unsigned long)d + 4096);
	clone_version = fnv1a((const void *)src, 4096);
	clone_valid = true;
	translations++;
	/* remap the same VA to the clone, now executable (ROX) */
	install_same_va(src, virt_to_phys((void *)d), PAGE_KERNEL_ROX);
}

/* called from sh_el1h_sync with frame = pt_regs layout, esr/far from sysregs */
void sh_sync_c(struct pt_regs *f, u64 esr, u64 far)
{
	unsigned long src, off;

	sync_hits++;
	if (sync_hits < 8)
		pr_info("[el1remap] trap#%u esr=%llx pc=%llx x19=%llx clone_valid=%d\n",
			sync_hits, (unsigned long long)esr,
			(unsigned long long)f->pc, (unsigned long long)f->regs[19],
			clone_valid);
	if (((esr >> 26) & 0x3f) != 0x21 || (esr & 0x3c) != 0x0c) {
		sync_other++;
		f->pc += 4;
		return;
	}
	src = f->pc & ~0xfffUL;
	off = f->pc & 0xfffUL;
	if (!clone_valid || fnv1a((const void *)src, 4096) != clone_version)
		sh_translate(src);
	/* f->pc stays: the same VA now maps to the executable clone.
	 * The ledger pointer lives in callee-saved x19 (set by the caller). */
	(void)off;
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
	init_mm_p = (struct mm_struct *)kallsyms_name_to_addr("init_mm");
	apply_fn = (apply_fn_t)kallsyms_name_to_addr("apply_to_page_range");
	if (!apply_fn)
		return -ENOENT;
	clone_page = __get_free_pages(GFP_KERNEL | __GFP_ZERO, 0);
	orig_page = vpage;
	if (!vpage || !epage || !clone_page || !init_mm_p)
		return -ENOMEM;
	rc = set_memory_x_fn(epage, 1);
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

	r = sh_call_asm((void *)epage, &led);
	pr_info("[el1lab] normal page r=%llu (expect 3) sync_hits=%u\n",
		(unsigned long long)r, sync_hits);
	r = sh_call_asm((void *)vpage, &led);
	pr_info("[el1lab] sensitive page r=%llu (expect 84) hits=%u translations=%u led=%llu\n",
		(unsigned long long)r, sync_hits, translations,
		(unsigned long long)led.tpidr);

	/* second call: clone is cached, no new translation; ledger persists */
	r = sh_call_asm((void *)vpage, &led);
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
	if (r == 84 && led.tpidr == 42 && sync_hits == 1 &&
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
		free_pages(clone_page, 0);
}
module_init(el1lab_init); module_exit(el1lab_exit);
MODULE_LICENSE("GPL");
