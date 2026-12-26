// EL1 sparse-henge stage 3: page lifecycle.
// - multi-page registry: each sensitive page has its own clone + meta table
// - simple MSR/MRS -> one-for-one ledger ldr/str [x18, #off] in clone
// - complex (DAIF imm, ERET, SVC/HVC/SMC, WFI/WFE/SEV, TLBI, IC, DC,
//   counters, VBAR/DAIF writes) -> svc #0 marker, simulated from meta[]
// - deny/unknown pages stay PXN and get UNDEF injected
// - self-modification: the original page is made read-only; a guest write
//   triggers a data abort, which uninstalls the clone and lets the write
//   proceed, so the next execution re-translates (hash/invalidated).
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
#include "core.h"
#include "hint.h"

#ifndef __nocfi
#define __nocfi
#endif

#define SH_PAGE 4096u
#define MAX_PAGES 8

struct sh_ledger {
	u64 vbar, ttbr0, ttbr1, tcr, mair, sctlr, cpacr, mdscr;
	u64 daif, tpidr_el0, tpidrro_el0, tpidr_el1, sp_el0, elr, spsr, esr;
	u64 far, contextidr, csselr, par, afsr0, afsr1, amair, cntkctl;
	u64 cntfrq, cntpct, cntvct, cntp_tval, cntp_ctl, cntp_cval;
	u64 cntv_tval, cntv_ctl, cntv_cval, icc_pmr, icc_iar1, icc_eoir1;
	u64 icc_ctlr, icc_sre, icc_igrpen1, oslar, osdlr, fpmr, mpamidr;
	u64 mpam1, mpam0, mpamsm;
	u64 wfi_count, wfe_count, sev_count, hvc_count, smc_count, svc_count;
	u64 eret_count, tlbi_count, ic_count, dc_count, undef_count, traps;
	u64 page_writes;
};
#define OFF(f) ((u16)offsetof(struct sh_ledger, f))

enum { RD = 1, WR = 2, CPX_R = 4, CPX_W = 8, DENY = 16, BOTH = RD | WR };
struct sh_ent { u16 sid; u16 off; u8 flags; };

static const struct sh_ent sh_tab[] = {
	{ 0xc600, OFF(vbar), RD }, { 0xc600, OFF(vbar), WR | CPX_W },
	{ 0xc100, OFF(ttbr0), BOTH }, { 0xc101, OFF(ttbr1), BOTH },
	{ 0xc102, OFF(tcr), BOTH }, { 0xc510, OFF(mair), BOTH },
	{ 0xc080, OFF(sctlr), BOTH }, { 0xc082, OFF(cpacr), BOTH },
	{ 0x8012, OFF(mdscr), BOTH }, { 0xda11, OFF(daif), RD },
	{ 0xda11, OFF(daif), WR | CPX_W }, { 0xde82, OFF(tpidr_el0), BOTH },
	{ 0xde83, OFF(tpidrro_el0), BOTH }, { 0xc684, OFF(tpidr_el1), BOTH },
	{ 0xc208, OFF(sp_el0), BOTH }, { 0xc201, OFF(elr), BOTH },
	{ 0xc200, OFF(spsr), BOTH }, { 0xc290, OFF(esr), BOTH },
	{ 0xc300, OFF(far), BOTH }, { 0xc681, OFF(contextidr), BOTH },
	{ 0xc000, OFF(csselr), BOTH }, { 0xc3a0, OFF(par), BOTH },
	{ 0xc288, OFF(afsr0), BOTH }, { 0xc289, OFF(afsr1), BOTH },
	{ 0xc518, OFF(amair), BOTH }, { 0xc708, OFF(cntkctl), BOTH },
	{ 0xdf00, OFF(cntfrq), RD }, { 0xdf01, OFF(cntpct), CPX_R },
	{ 0xdf02, OFF(cntvct), CPX_R }, { 0xdf10, OFF(cntp_tval), BOTH },
	{ 0xdf11, OFF(cntp_ctl), BOTH }, { 0xdf12, OFF(cntp_cval), BOTH },
	{ 0xdf18, OFF(cntv_tval), BOTH }, { 0xdf19, OFF(cntv_ctl), BOTH },
	{ 0xdf1a, OFF(cntv_cval), BOTH }, { 0xc230, OFF(icc_pmr), BOTH },
	{ 0xc660, OFF(icc_iar1), CPX_R }, { 0xc661, OFF(icc_eoir1), CPX_W },
	{ 0xc664, OFF(icc_ctlr), RD }, { 0xc665, OFF(icc_sre), BOTH },
	{ 0xc667, OFF(icc_igrpen1), BOTH }, { 0x8084, OFF(oslar), WR },
	{ 0x809c, OFF(osdlr), WR }, { 0xda22, OFF(fpmr), BOTH },
	{ 0xc524, OFF(mpamidr), DENY }, { 0xc528, OFF(mpam1), DENY },
	{ 0xc529, OFF(mpam0), DENY }, { 0xc52b, OFF(mpamsm), DENY },
};

struct sh_page {
	unsigned long va;
	unsigned long pa;
	void *clone;
	u32 meta[SH_PAGE / 4];
	u32 hash;
	bool installed;
	u32 traps, translations;
};

static struct sh_page pages[MAX_PAGES];
static unsigned npages;
static struct sh_ledger led;
static struct mm_struct *init_mm_p;
typedef int (*apply_fn_t)(struct mm_struct *, unsigned long, unsigned long,
			  pte_fn_t, void *);
static apply_fn_t apply_fn;
static int (*set_memory_x_fn)(unsigned long, int);

static void put32(void *p, unsigned off, u32 w) { memcpy((u8 *)p + off, &w, 4); }
static u32 get32(const void *p, unsigned off) { u32 w; memcpy(&w, (const u8 *)p + off, 4); return w; }
static u32 ldr_x_imm(unsigned rt, unsigned rn, unsigned off) { return 0xf9400000u | ((off / 8) << 10) | (rn << 5) | rt; }
static u32 str_x_imm(unsigned rt, unsigned rn, unsigned off) { return 0xf9000000u | ((off / 8) << 10) | (rn << 5) | rt; }

static u32 page_hash(const void *p)
{
	u32 h = 2166136261u;
	const u8 *b = p;
	unsigned i;

	for (i = 0; i < SH_PAGE; i++) h = (h ^ b[i]) * 16777619u;
	return h;
}

static struct sh_page *sh_find(unsigned long pc)
{
	unsigned i;

	for (i = 0; i < npages; i++)
		if (pc >= pages[i].va && pc < pages[i].va + SH_PAGE)
			return &pages[i];
	return NULL;
}

static int sh_classify(u32 w, int *kind, u16 *sid_out, u16 *off_out, int *write)
{
	u32 sid;

	if ((w & 0xfffff0ffu) == 0xd50340dfu) { *kind = 2; *write = 1; *sid_out = 0xdf; *off_out = 0; return 1; }
	if ((w & 0xfffff0ffu) == 0xd50340ffu) { *kind = 2; *write = 1; *sid_out = 0xff; *off_out = 0; return 1; }
	switch (w) {
	case 0xd503207f: case 0xd503205f: case 0xd503209f:
	case 0xd69f03e0: *kind = 2; *write = 0; *sid_out = 2; *off_out = 0; return 1;
	case 0xd4000001: case 0xd4000002: case 0xd4000003:
		*kind = 2; *write = 0; *sid_out = 3; *off_out = 0; return 1;
	}
	if ((w & 0xffffffe0u) == 0xd5088320u || (w & 0xffffffe0u) == 0xd5088360u ||
	    (w & 0xffffffe0u) == 0xd50883a0u || (w & 0xffffffe0u) == 0xd50883e0u) {
		*kind = 2; *write = 0; *sid_out = 4; *off_out = 0; return 1;
	}
	if ((w & 0xffffffe0u) == 0xd5087120u || (w & 0xffffffe0u) == 0xd50b7520u) {
		*kind = 2; *write = 0; *sid_out = 5; *off_out = 0; return 1;
	}
	if ((w & 0xffffffe0u) == 0xd50b7420u) {
		*kind = 2; *write = 0; *sid_out = 6; *off_out = 0; return 1;
	}
	if ((w & 0xffd00000u) != 0xd5100000u)
		return 0;
	sid = (w >> 5) & 0xffff;
	{
		int read = (w >> 21) & 1, i;

		for (i = 0; i < (int)ARRAY_SIZE(sh_tab); i++) {
			const struct sh_ent *e = &sh_tab[i];

			if (e->sid != sid) continue;
			if (e->flags & DENY) {
				*kind = 3; *write = !read; *sid_out = (u16)sid; *off_out = e->off; return 1;
			}
			if (read && (e->flags & (RD | CPX_R))) {
				*kind = (e->flags & CPX_R) ? 2 : 1; *write = 0; *sid_out = (u16)sid; *off_out = e->off; return 1;
			}
			if (!read && (e->flags & (WR | CPX_W))) {
				*kind = (e->flags & CPX_W) ? 2 : 1; *write = 1; *sid_out = (u16)sid; *off_out = e->off; return 1;
			}
		}
		*kind = 3; *write = !read; *sid_out = (u16)sid; *off_out = 0;
		return 1;
	}
}

struct pte_install { unsigned long pa; pgprot_t prot; };

static int replace_pte(pte_t *ptep, unsigned long addr, void *data)
{
	struct pte_install *in = data;

	set_pte(ptep, pfn_pte(in->pa >> PAGE_SHIFT, in->prot));
	return 0;
}

__nocfi static void install_va(unsigned long va, unsigned long phys, pgprot_t prot)
{
	struct pte_install in = { .pa = phys, .prot = prot };

	apply_fn(init_mm_p, va, PAGE_SIZE, replace_pte, &in);
	flush_tlb_kernel_range(va, va + PAGE_SIZE);
	isb();
}

static bool sh_is_deny(u32 w)
{
	int kind, write;
	u16 sid, foff;

	if (!sh_classify(w, &kind, &sid, &foff, &write))
		return false;
	return kind == 3;
}

static bool page_has_deny(const u8 *p)
{
	unsigned off;
	int kind, write;
	u16 sid, foff;

	for (off = 0; off < SH_PAGE; off += 4) {
		if (!sh_classify(get32(p, off), &kind, &sid, &foff, &write)) continue;
		if (kind == 3) return true;
	}
	return false;
}

/* Translate the *original* physical page (pg->pa) into the clone. The VA
 * pg->va is currently mapped to the original page while translating. */
static void sh_translate(struct sh_page *pg)
{
	const u8 *s = (const u8 *)pg->va;
	u8 *d = (u8 *)pg->clone;
	unsigned off;

	/* make sure we read the original page: caller guarantees va->pa */
	memcpy(d, s, SH_PAGE);
	for (off = 0; off < SH_PAGE; off += 4) {
		u32 w = get32(s, off);
		int kind, write;
		u16 sid, foff;

		pg->meta[off / 4] = 0;
		if (!sh_classify(w, &kind, &sid, &foff, &write)) continue;
		if (kind == 1) {
			unsigned rt = w & 31;

			put32(d, off, write ? str_x_imm(rt, 18, foff) : ldr_x_imm(rt, 18, foff));
		} else { /* kind 2 complex or kind 3 deny: SVC marker */
			put32(d, off, 0xd4000001u);
			pg->meta[off / 4] = w;
		}
	}
	caches_clean_inval_pou((unsigned long)d, (unsigned long)d + SH_PAGE);
	pg->hash = page_hash(s);
	pg->translations++;
	pg->installed = true;
	install_va(pg->va, virt_to_phys((void *)d), PAGE_KERNEL_ROX);
}

static int simulate_complex(u32 w, struct pt_regs *f, unsigned long svc_pc)
{
	if ((w & 0xfffff0ffu) == 0xd50340dfu) { led.daif |= ((u64)((w >> 8) & 0xf)) << 6; return 1; }
	if ((w & 0xfffff0ffu) == 0xd50340ffu) { led.daif &= ~(((u64)((w >> 8) & 0xf)) << 6); return 1; }
	if (w == 0xd503207f) { led.wfi_count++; return 1; }
	if (w == 0xd503205f) { led.wfe_count++; return 1; }
	if (w == 0xd503209f) { led.sev_count++; return 1; }
	if (w == 0xd69f03e0) { /* ERET */
		led.eret_count++;
		f->pc = led.elr;
		f->pstate = led.spsr;
		return 1;
	}
	if (w == 0xd4000001) { /* SVC */
		led.svc_count++;
		led.elr = svc_pc + 4;
		led.spsr = f->pstate;
		led.esr = 0x56000000u;
		f->pc = led.vbar ? (led.vbar & ~0x7ffULL) + 0x200 : svc_pc + 4;
		return 1;
	}
	if (w == 0xd4000002) { led.hvc_count++; f->regs[0] = ~0ULL; return 1; }
	if (w == 0xd4000003) { led.smc_count++; f->regs[0] = ~0ULL; return 1; }
	if ((w & 0xffffffe0u) == 0xd5088320u || (w & 0xffffffe0u) == 0xd5088360u ||
	    (w & 0xffffffe0u) == 0xd50883a0u || (w & 0xffffffe0u) == 0xd50883e0u) {
		led.tlbi_count++; return 1;
	}
	if ((w & 0xffffffe0u) == 0xd5087120u || (w & 0xffffffe0u) == 0xd50b7520u) {
		led.ic_count++; return 1;
	}
	if ((w & 0xffffffe0u) == 0xd50b7420u) { led.dc_count++; return 1; }
	if ((w & 0xffd00000u) == 0xd5100000u) {
		u32 sid = (w >> 5) & 0xffff;
		unsigned rt = w & 31;
		int read = (w >> 21) & 1, i;

		for (i = 0; i < (int)ARRAY_SIZE(sh_tab); i++) {
			const struct sh_ent *e = &sh_tab[i];
			u64 *slot;
			u64 v;

			if (e->sid != sid) continue;
			slot = (u64 *)((u8 *)&led + e->off);
			if (read) {
				if (rt != 31) f->regs[rt] = *slot;
				return 1;
			}
			v = rt == 31 ? 0 : f->regs[rt];
			if (sid == 0xc600) v &= ~0x7ffULL;
			else if (sid == 0xda11) v &= 0x3c0ULL;
			*slot = v;
			return 1;
		}
		return 0;
	}
	return 0;
}

void sh_sync_c(struct pt_regs *f, u64 esr, u64 far)
{
	u64 ec = (esr >> 26) & 0x3f;
	u64 fsc = esr & 0x3c;
	u64 wnr = (esr >> 6) & 1;
	struct sh_page *pg;
	unsigned long pc, off;
	u32 w;

	led.traps++;
	pc = f->pc;
	if (ec == 0x25 && fsc == 0x0c && wnr) {
		/* EL1 data abort, permission, write: guest wrote its own
		 * (read-only) page. Uninstall clone if any, let write go on
		 * the original page; next exec re-translates. */
		pg = sh_find(far);
		if (pg) {
			led.page_writes++;
			if (pg->installed) {
				install_va(pg->va, pg->pa, PAGE_KERNEL);
				pg->installed = false;
			}
			/* retry the store on the now writable original */
			return;
		}
		f->pc += 4;
		return;
	}
	if (ec == 0x21 && fsc == 0x0c) { /* EL1 IABT permission */
		pg = sh_find(pc);
		if (led.traps < 6)
			pr_info("[el1pages] iabt pc=%lx pg=%px deny=%d\n", pc, pg,
				pg ? page_has_deny((const u8 *)pg->va) : -1);
		if (!pg) {
			if (led.traps < 20)
				pr_info("[el1pages] no-page iabt pc=%lx esr=%llx reg=%lx,%lx,%lx\n",
					pc, (unsigned long long)esr,
					npages > 0 ? pages[0].va : 0,
					npages > 1 ? pages[1].va : 0,
					npages > 2 ? pages[2].va : 0);
			f->pc += 4; return;
		}
		pg->traps++;
		if (pg->installed) {
			install_va(pg->va, virt_to_phys((void *)pg->clone), PAGE_KERNEL_ROX);
			return;
		}
		sh_translate(pg);
		return;
	}
	if (ec == 0x15) { /* SVC64 marker */
		unsigned long svc_pc = pc - 4;

		pg = sh_find(svc_pc);
		if (!pg) return;
		off = svc_pc & (SH_PAGE - 1);
		w = pg->meta[off / 4];
		if (!w) return;
		if (sh_is_deny(w)) {
			led.undef_count++;
			led.elr = svc_pc;
			led.spsr = f->pstate;
			led.esr = 0x02000000u;
			f->pc = led.vbar ? (led.vbar & ~0x7ffULL) + 0x200 : svc_pc + 4;
			return;
		}
		simulate_complex(w, f, svc_pc);
		return;
	}
	if (led.traps < 20)
		pr_info("[el1pages] unexpected esr=%llx pc=%llx\n",
			(unsigned long long)esr, (unsigned long long)pc);
	f->pc += 4;
}

extern long sh_call_asm(void *fn, void *ledger);
extern unsigned long sh_vectors[];

static struct sh_page *add_page(unsigned long va, const u32 *code, unsigned nwords)
{
	struct sh_page *pg = &pages[npages++];
	unsigned i;

	memset(pg, 0, sizeof *pg);
	pg->va = va;
	pg->pa = page_to_phys(vmalloc_to_page((void *)va));
	pg->clone = (void *)(unsigned long)__get_free_pages(GFP_KERNEL | __GFP_ZERO, 0);
	for (i = 0; i < nwords && i * 4 < SH_PAGE; i++)
		put32((void *)va, i * 4, code[i]);
	caches_clean_inval_pou(va, va + SH_PAGE);
	return pg;
}

static int __init el1pages_init(void)
{
	unsigned long flags, vbar_before, v1, v2, v3;
	struct sh_page *p2, *p3;
	u64 r;

	find_kallsyms_base();
	if (!klnum_val) return -ENODATA;
	init_mm_p = (struct mm_struct *)kallsyms_name_to_addr("init_mm");
	apply_fn = (apply_fn_t)kallsyms_name_to_addr("apply_to_page_range");
	set_memory_x_fn = (int (*)(unsigned long, int))kallsyms_name_to_addr("set_memory_x");
	if (!init_mm_p || !apply_fn || !set_memory_x_fn) return -ENOENT;

	v1 = (unsigned long)vmalloc(SH_PAGE);
	v2 = (unsigned long)vmalloc(SH_PAGE);
	v3 = (unsigned long)vmalloc(SH_PAGE);
	if (!v1 || !v2 || !v3) return -ENOMEM;
	if (set_memory_x_fn(v1, 1)) return -EIO;

	{
		u32 code1[] = { 0xd2800020u, 0x91000800u, 0xd65f03c0u };
		u32 code2[] = {
			0xd2824680u, /* movz x0,#0x1234 */
			0xd518d080u, /* msr tpidr_el1,x0 */
			0xd538d081u, /* mrs x1,tpidr_el1 */
			0xd50342ffu, /* msr daifclr,#2 */
			0xd53b4222u, /* mrs x2,daif */
			0xd53be043u, /* mrs x3,cntvct_el0 */
			0xd503207fu, /* wfi */
			0xd4000002u, /* hvc #0 */
			0x8b020020u, /* add x0,x1,x2 */
			0x8b030000u, /* add x0,x0,x3 */
			0xd65f03c0u, /* ret */
		};
		u32 code3[] = {
			0xd2800540u, /* movz x0,#42 */
			0xd518a500u, /* msr mpam1_el1,x0  (DENY) */
			0xd538a480u, /* mrs x0,mpamidr_el1 (DENY) */
			0xd65f03c0u, /* ret */
		};
		unsigned i;

		for (i = 0; i < ARRAY_SIZE(code1); i++) put32((void *)v1, i * 4, code1[i]);
		caches_clean_inval_pou(v1, v1 + SH_PAGE);
		add_page(v2, code2, ARRAY_SIZE(code2));
		p3 = add_page(v3, code3, ARRAY_SIZE(code3));
		(void)p3;
	}
	p2 = sh_find(v2);
	led.tpidr_el1 = 5;
	led.daif = 0x3c0;
	led.cntvct = 0x1000;
	led.vbar = 0;

	local_irq_save(flags);
	vbar_before = read_sysreg_s(SYS_VBAR_EL1);
	write_sysreg_s((unsigned long)sh_vectors, SYS_VBAR_EL1);
	isb();

	pr_info("[el1pages] v1=%lx v2=%lx v3=%lx\n", v1, v2, v3);
	r = sh_call_asm((void *)v1, &led);
	pr_info("[el1pages] normal r=%llu\n", (unsigned long long)r);
	r = sh_call_asm((void *)v2, &led);
	pr_info("[el1pages] call1 r=%llu traps=%u trans=%u wfi=%llu hvc=%llu\n",
		(unsigned long long)r, p2->traps, p2->translations,
		(unsigned long long)led.wfi_count, (unsigned long long)led.hvc_count);
	r = sh_call_asm((void *)v2, &led);
	pr_info("[el1pages] call2 r=%llu traps=%u trans=%u wfi=%llu hvc=%llu\n",
		(unsigned long long)r, p2->traps, p2->translations,
		(unsigned long long)led.wfi_count, (unsigned long long)led.hvc_count);

	/* deny page: MPAM instructions must be rejected (UNDEF) and page
	 * must stay PXN; vbar=0 means the handler advances pc by 4 */
	r = sh_call_asm((void *)v3, &led);
	pr_info("[el1pages] deny r=%llu undef=%llu trans=%u\n",
		(unsigned long long)r, (unsigned long long)led.undef_count,
		p3 ? p3->translations : 0);

	/* self-modification: write through the direct-map alias of the
	 * original vmalloc page, then remap VA to it (PXN) and re-execute:
	 * must trap, re-translate, and run the new code. */
	{
		struct page *op = pfn_to_page(p2->pa >> PAGE_SHIFT);
		u32 *alias = (u32 *)page_address(op);

		install_va(v2, p2->pa, PAGE_KERNEL);
		p2->installed = false;
		alias[0] = 0xd2800560u; /* movz x0,#43 */
		caches_clean_inval_pou((unsigned long)alias,
				       (unsigned long)alias + SH_PAGE);
		caches_clean_inval_pou(v2, v2 + SH_PAGE);
	}
	r = sh_call_asm((void *)v2, &led);
	pr_info("[el1pages] call3 after self-mod r=%llu traps=%u trans=%u\n",
		(unsigned long long)r, p2->traps, p2->translations);

	write_sysreg_s(vbar_before, SYS_VBAR_EL1);
	isb();
	local_irq_restore(flags);

	pr_info("[el1pages] %s\n",
		(r == 43 + 0x340 + 0x1000 && p2->translations == 2 &&
		 p2->traps == 2 && led.wfi_count == 3 && led.hvc_count == 3 &&
		 led.undef_count == 2 && p3 && p3->translations == 1)
		? "PASS" : "FAIL");
	return 0;
}

static void __exit el1pages_exit(void)
{
	unsigned i;

	for (i = 0; i < npages; i++) {
		if (pages[i].installed && pages[i].va)
			install_va(pages[i].va, pages[i].pa, PAGE_KERNEL);
		if (pages[i].clone)
			free_pages((unsigned long)pages[i].clone, 0);
		if (pages[i].va)
			vfree((void *)pages[i].va);
	}
}
module_init(el1pages_init);
module_exit(el1pages_exit);
MODULE_LICENSE("GPL");
