// EL1 sparse-henge prototype, stage 2: sensitive-instruction table.
// Page PXN -> host EL1 vector -> same-VA remap to translated clone.
//   simple MSR/MRS  -> ldr/str [x18, #ledger_off]  (native)
//   complex ops     -> svc #0 + side metadata, simulated in host handler
//   unknown MSR/MRS -> page stays PXN; handler injects UNDEF into guest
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
};

#define OFF(f) ((u16)offsetof(struct sh_ledger, f))

enum { RD = 1, WR = 2, CPX_R = 4, CPX_W = 8, DENY = 16, BOTH = RD | WR };

struct sh_ent {
	u16 sid;
	u16 off;
	u8 flags;
};

/* sensitive system-register table: covers the hosted state contract plus
 * check-hosted-hardware.py classes */
static const struct sh_ent sh_tab[] = {
	{ 0xc600, 0, 0 }, /* placeholder replaced below at init: VBAR both dirs */
};

/* We need both directions for most registers, so the table encodes
 * direction per row and scanning looks for a matching-direction row. */
static const struct sh_ent sh_tab_real[] = {
	{ 0xc600, OFF(vbar),       RD },
	{ 0xc600, OFF(vbar),       WR | CPX_W },
	{ 0xc100, OFF(ttbr0),      BOTH },
	{ 0xc101, OFF(ttbr1),      BOTH },
	{ 0xc102, OFF(tcr),        BOTH },
	{ 0xc510, OFF(mair),       BOTH },
	{ 0xc080, OFF(sctlr),      BOTH },
	{ 0xc082, OFF(cpacr),      BOTH },
	{ 0x8012, OFF(mdscr),      BOTH },
	{ 0xda11, OFF(daif),       RD },
	{ 0xda11, OFF(daif),       WR | CPX_W },
	{ 0xde82, OFF(tpidr_el0),  BOTH },
	{ 0xde83, OFF(tpidrro_el0),BOTH },
	{ 0xc684, OFF(tpidr_el1),  BOTH },
	{ 0xc208, OFF(sp_el0),     BOTH },
	{ 0xc201, OFF(elr),        BOTH },
	{ 0xc200, OFF(spsr),       BOTH },
	{ 0xc290, OFF(esr),        BOTH },
	{ 0xc300, OFF(far),        BOTH },
	{ 0xc681, OFF(contextidr), BOTH },
	{ 0xc000, OFF(csselr),     BOTH },
	{ 0xc3a0, OFF(par),        BOTH },
	{ 0xc288, OFF(afsr0),      BOTH },
	{ 0xc289, OFF(afsr1),      BOTH },
	{ 0xc518, OFF(amair),      BOTH },
	{ 0xc708, OFF(cntkctl),    BOTH },
	{ 0xdf00, OFF(cntfrq),     RD },
	{ 0xdf01, OFF(cntpct),     CPX_R },
	{ 0xdf02, OFF(cntvct),     CPX_R },
	{ 0xdf10, OFF(cntp_tval),  BOTH },
	{ 0xdf11, OFF(cntp_ctl),   BOTH },
	{ 0xdf12, OFF(cntp_cval),  BOTH },
	{ 0xdf18, OFF(cntv_tval),  BOTH },
	{ 0xdf19, OFF(cntv_ctl),   BOTH },
	{ 0xdf1a, OFF(cntv_cval),  BOTH },
	{ 0xc230, OFF(icc_pmr),    BOTH },
	{ 0xc660, OFF(icc_iar1),   CPX_R },
	{ 0xc661, OFF(icc_eoir1),  CPX_W },
	{ 0xc664, OFF(icc_ctlr),   RD },
	{ 0xc665, OFF(icc_sre),    BOTH },
	{ 0xc667, OFF(icc_igrpen1),BOTH },
	{ 0x8084, OFF(oslar),      WR },
	{ 0x809c, OFF(osdlr),      WR },
	{ 0xda22, OFF(fpmr),       BOTH },
	{ 0xc524, OFF(mpamidr),    DENY },
	{ 0xc528, OFF(mpam1),      DENY },
	{ 0xc529, OFF(mpam0),      DENY },
	{ 0xc52b, OFF(mpamsm),     DENY },
};

static struct sh_ledger led;
static unsigned long vpage, epage, clone_page, orig_va;
static struct mm_struct *init_mm_p;
typedef int (*apply_fn_t)(struct mm_struct *, unsigned long, unsigned long, pte_fn_t, void *);
static apply_fn_t apply_fn;
static int (*set_memory_x_fn)(unsigned long, int);

static u32 meta[SH_PAGE / 4];
static bool translated;
static u32 translations, traps, svc_traps, unknown_traps;

static void put32(void *p, unsigned off, u32 w) { memcpy((u8 *)p + off, &w, 4); }
static u32 get32(const void *p, unsigned off) { u32 w; memcpy(&w, (const u8 *)p + off, 4); return w; }

static u32 ldr_x_imm(unsigned rt, unsigned rn, unsigned off)
{
	return 0xf9400000u | ((off / 8) << 10) | (rn << 5) | rt;
}
static u32 str_x_imm(unsigned rt, unsigned rn, unsigned off)
{
	return 0xf9000000u | ((off / 8) << 10) | (rn << 5) | rt;
}

/* returns 1 if sensitive; kind 1 simple, 2 complex, 3 deny/unknown */
static int sh_classify(u32 w, int *kind, u16 *sid_out, u16 *off_out, int *write)
{
	u32 sid;

	if ((w & 0xfffff0ffu) == 0xd50340dfu) { *kind = 2; *write = 1; *sid_out = 0xdf; *off_out = 0; return 1; }
	if ((w & 0xfffff0ffu) == 0xd50340ffu) { *kind = 2; *write = 1; *sid_out = 0xff; *off_out = 0; return 1; }
	switch (w) {
	case 0xd503207f: case 0xd503205f: case 0xd503209f:
	case 0xd69f03e0:
		*kind = 2; *write = 0; *sid_out = 2; *off_out = 0; return 1;
	case 0xd4000001: case 0xd4000002: case 0xd4000003:
		*kind = 2; *write = 0; *sid_out = 3; *off_out = 0; return 1;
	}
	if (!((w >> 21) & 1)) { /* MSR register form family */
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
	}
	if ((w & 0xffd00000u) != 0xd5100000u)
		return 0;
	sid = (w >> 5) & 0xffff;
	{
		int read = (w >> 21) & 1, i;

		for (i = 0; i < (int)ARRAY_SIZE(sh_tab_real); i++) {
			const struct sh_ent *e = &sh_tab_real[i];

			if (e->sid != sid)
				continue;
			if (e->flags & DENY) {
				*kind = 3; *write = !read; *sid_out = (u16)sid; *off_out = e->off;
				return 1;
			}
			if (read && (e->flags & RD)) {
				*kind = 1; *write = 0; *sid_out = (u16)sid; *off_out = e->off;
				return 1;
			}
			if (!read && (e->flags & WR)) {
				*kind = (e->flags & CPX_W) ? 2 : 1;
				*write = 1; *sid_out = (u16)sid; *off_out = e->off;
				return 1;
			}
			if (read && (e->flags & CPX_R)) {
				*kind = 2; *write = 0; *sid_out = (u16)sid; *off_out = e->off;
				return 1;
			}
		}
		/* not in table or direction denied: kind 3 (inject UNDEF) */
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

__nocfi static void install_same_va(unsigned long va, unsigned long phys, pgprot_t prot)
{
	struct pte_install in = { .pa = phys, .prot = prot };

	apply_fn(init_mm_p, va, PAGE_SIZE, replace_pte, &in);
	flush_tlb_kernel_range(va, va + PAGE_SIZE);
	isb();
}

static int page_has_deny(const u8 *p)
{
	unsigned off;
	int kind, write;
	u16 sid, foff;

	for (off = 0; off < SH_PAGE; off += 4) {
		if (!sh_classify(get32(p, off), &kind, &sid, &foff, &write))
			continue;
		if (kind == 3)
			return 1;
	}
	return 0;
}

static void sh_translate(unsigned long src)
{
	const u8 *s = (const u8 *)src;
	u8 *d = (u8 *)clone_page;
	unsigned off;

	memcpy(d, s, SH_PAGE);
	for (off = 0; off < SH_PAGE; off += 4) {
		u32 w = get32(s, off);
		int kind, write;
		u16 sid, foff;

		meta[off / 4] = 0;
		if (!sh_classify(w, &kind, &sid, &foff, &write))
			continue;
		if (kind == 1) {
			unsigned rt = w & 31;

			put32(d, off, write ? str_x_imm(rt, 18, foff)
					    : ldr_x_imm(rt, 18, foff));
		} else if (kind == 2) {
			put32(d, off, 0xd4000001u); /* svc #0 marker */
			meta[off / 4] = w;
		} else {
			put32(d, off, w); /* should not happen: deny pages not cloned */
		}
	}
	caches_clean_inval_pou((unsigned long)d, (unsigned long)d + SH_PAGE);
	translations++;
	translated = true;
	orig_va = src;
	install_same_va(src, virt_to_phys((void *)d), PAGE_KERNEL_ROX);
}

/* returns 1 if handled; for SVC/ERET it sets f->pc; others caller advances */
static int simulate_complex(u32 w, struct pt_regs *f)
{
	if ((w & 0xfffff0ffu) == 0xd50340dfu) { /* DAIFSet */
		led.daif |= ((u64)((w >> 8) & 0xf)) << 6; return 1;
	}
	if ((w & 0xfffff0ffu) == 0xd50340ffu) { /* DAIFClr */
		led.daif &= ~(((u64)((w >> 8) & 0xf)) << 6); return 1;
	}
	if (w == 0xd503207f) { led.wfi_count++; return 1; }
	if (w == 0xd503205f) { led.wfe_count++; return 1; }
	if (w == 0xd503209f) { led.sev_count++; return 1; }
	if (w == 0xd69f03e0) { /* ERET */
		u64 elr = led.elr, spsr = led.spsr;

		led.eret_count++;
		f->pc = elr;
		f->pstate = spsr;
		return 1;
	}
	if (w == 0xd4000001) { /* SVC */
		led.svc_count++;
		led.elr = f->pc + 4;
		led.spsr = f->pstate;
		led.esr = 0x56000000u;
		f->pc = led.vbar ? (led.vbar & ~0x7ffULL) + 0x200 : f->pc + 4;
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

		for (i = 0; i < (int)ARRAY_SIZE(sh_tab_real); i++) {
			const struct sh_ent *e = &sh_tab_real[i];
			u64 *slot;

			if (e->sid != sid)
				continue;
			slot = (u64 *)((u8 *)&led + e->off);
			if (read) {
				if (rt != 31)
					f->regs[rt] = *slot;
				return 1;
			}
			{
				u64 v = rt == 31 ? 0 : f->regs[rt];

				if (sid == 0xc600) v &= ~0x7ffULL; /* VBAR mask */
				else if (sid == 0xda11) v &= 0x3c0ULL; /* DAIF mask */
				*slot = v;
			}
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
	unsigned long src, off;
	u32 w;

	led.traps++;
	if (ec == 0x21 && fsc == 0x0c) { /* EL1 IABT permission */
		src = f->pc & ~0xfffULL;
		off = f->pc & 0xfffULL;
		traps++;
		if (!translated || orig_va != src) {
			if (page_has_deny((const u8 *)src)) {
				unknown_traps++;
				led.undef_count++;
				led.elr = f->pc;
				led.spsr = f->pstate;
				led.esr = 0x02000000u;
				f->pc = led.vbar ? (led.vbar & ~0x7ffULL) + 0x200 : f->pc + 4;
				return;
			}
			sh_translate(src);
		}
		return; /* same VA now points at clone */
	}
	if (ec == 0x15) { /* SVC64: ELR points after the SVC instruction */
		unsigned long svc_pc = f->pc - 4;
		svc_traps++;
		src = svc_pc & ~0xfffULL;
		off = svc_pc & 0xfffULL;
		w = meta[off / 4];
		if (!w) {
			/* not our marker: just skip */
			return;
		}
		/* for non-SVC/non-ERET markers ELR already points past it;
		 * simulate_complex sets pc only for SVC/ERET */
		if (!simulate_complex(w, f))
			return;
		return;
	}
	pr_info("[el1table] unexpected esr=%llx pc=%llx\n",
		(unsigned long long)esr, (unsigned long long)f->pc);
	f->pc += 4;
}

extern long sh_call_asm(void *fn, void *ledger);
extern unsigned long sh_vectors[];

static int __init el1table_init(void)
{
	unsigned long flags, vbar_before;
	u64 r;
	int rc;

	find_kallsyms_base();
	if (!klnum_val) return -ENODATA;
	init_mm_p = (struct mm_struct *)kallsyms_name_to_addr("init_mm");
	apply_fn = (apply_fn_t)kallsyms_name_to_addr("apply_to_page_range");
	set_memory_x_fn = (int (*)(unsigned long, int))kallsyms_name_to_addr("set_memory_x");
	if (!init_mm_p || !apply_fn || !set_memory_x_fn) return -ENOENT;

	vpage = (unsigned long)vmalloc(SH_PAGE);
	epage = (unsigned long)vmalloc(SH_PAGE);
	clone_page = __get_free_pages(GFP_KERNEL | __GFP_ZERO, 0);
	if (!vpage || !epage || !clone_page) return -ENOMEM;
	rc = set_memory_x_fn(epage, 1);
	if (rc) return rc;

	put32((void *)epage, 0, 0xd2800020u); /* movz x0,#1 */
	put32((void *)epage, 4, 0x91000800u); /* add x0,x0,#2 */
	put32((void *)epage, 8, 0xd65f03c0u); /* ret */

	{
		u32 code[] = {
			0xd2824680u, /* movz x0, #0x1234 */
			0xd518d080u, /* msr tpidr_el1, x0 */
			0xd538d081u, /* mrs x1, tpidr_el1 */
			0xd50342ffu, /* msr daifclr, #2 */
			0xd53b4222u, /* mrs x2, daif */
			0xd53be043u, /* mrs x3, cntvct_el0 */
			0xd503207fu, /* wfi */
			0xd4000002u, /* hvc #0 */
			0xd518c004u, /* msr vbar_el1, x4 */
			0xd538c005u, /* mrs x5, vbar_el1 */
			0x8b020020u, /* add x0, x1, x2 */
			0x8b030000u, /* add x0, x0, x3 */
			0xd65f03c0u, /* ret */
		};
		unsigned i;

		for (i = 0; i < ARRAY_SIZE(code); i++)
			put32((void *)vpage, i * 4, code[i]);
	}
	caches_clean_inval_pou(epage, epage + SH_PAGE);
	caches_clean_inval_pou(vpage, vpage + SH_PAGE);

	led.tpidr_el1 = 5;
	led.daif = 0x3c0;
	led.cntvct = 0x1000;
	led.vbar = 0;

	local_irq_save(flags);
	vbar_before = read_sysreg_s(SYS_VBAR_EL1);
	write_sysreg_s((unsigned long)sh_vectors, SYS_VBAR_EL1);
	isb();

	pr_info("[el1table] normal r=%ld\n", sh_call_asm((void *)epage, &led));
	r = sh_call_asm((void *)vpage, &led);
	pr_info("[el1table] call1 r=%llu tpidr=%llu daif=%llx traps=%u svc=%u trans=%u wfi=%llu hvc=%llu\n",
		(unsigned long long)r,
		(unsigned long long)led.tpidr_el1,
		(unsigned long long)led.daif,
		traps, svc_traps, translations,
		(unsigned long long)led.wfi_count,
		(unsigned long long)led.hvc_count);
	r = sh_call_asm((void *)vpage, &led);
	pr_info("[el1table] call2 r=%llu traps=%u svc=%u trans=%u wfi=%llu hvc=%llu\n",
		(unsigned long long)r, traps, svc_traps, translations,
		(unsigned long long)led.wfi_count,
		(unsigned long long)led.hvc_count);

	write_sysreg_s(vbar_before, SYS_VBAR_EL1);
	isb();
	local_irq_restore(flags);

	pr_info("[el1table] %s\n", (traps == 1 && translations == 1 &&
		led.tpidr_el1 == 0x1234 && led.daif == 0x340 &&
		led.wfi_count == 2 && led.hvc_count == 2 &&
		svc_traps == 10 && r == 9588) ? "PASS" : "FAIL");
	return 0;
}

static void __exit el1table_exit(void)
{
	/* restore the original VA->page mapping before freeing the clone */
	if (translated && orig_va && init_mm_p && apply_fn) {
		unsigned long pa = virt_to_phys((void *)orig_va);

		install_same_va(orig_va, pa, PAGE_KERNEL);
	}
	if (vpage) vfree((void *)vpage);
	if (epage) vfree((void *)epage);
	if (clone_page) free_pages(clone_page, 0);
}
module_init(el1table_init);
module_exit(el1table_exit);
MODULE_LICENSE("GPL");
