// EL1 sparse-henge stage 5: guest RAM + guest-owned page table + shadow page
// table (host-owned hardware page table).
//
//   guest VA window 2 MiB  -> guest PT (data in guest RAM) says X/RW per page
//   hardware walks SHADOW PT: default 2 MiB block RW NX; first-fetch PXN
//   abort -> host software-walks guest PT, verifies exec, scans sensitive
//   instructions, translates into clone, installs 4K RX override in shadow.
//   No shadow PTE for data pages; guest PTE writes need no trap in the
//   coarse-block model (data pages already RW).
#include <linux/module.h>
#include <linux/init.h>
#include <linux/kernel.h>
#include <linux/vmalloc.h>
#include <linux/string.h>
#include <linux/mm.h>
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
#define SH_BLOCK_BITS 21
#define SH_BLOCK (1UL << SH_BLOCK_BITS)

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
	u64 page_writes, first_fetch_traps, re_fetch_traps, overrides, shadow_hits;
	u64 mmu_writes, mmu_enabled, guest_exec_denied, invalidations;
};
#define OFF(f) ((u16)offsetof(struct sh_ledger, f))

enum { RD = 1, WR = 2, CPX_R = 4, CPX_W = 8, DENY = 16, BOTH = RD | WR };
struct sh_ent { u16 sid; u16 off; u8 flags; };

static const struct sh_ent sh_tab[] = {
	{ 0xc600, OFF(vbar), RD }, { 0xc600, OFF(vbar), WR | CPX_W },
	{ 0xc100, OFF(ttbr0), BOTH }, { 0xc101, OFF(ttbr1), BOTH },
	{ 0xc102, OFF(tcr), BOTH }, { 0xc510, OFF(mair), BOTH },
	{ 0xc080, OFF(sctlr), RD | CPX_W }, { 0xc082, OFF(cpacr), BOTH },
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

/* 4K pages of guest RAM */
struct sh_page {
	unsigned long va;     /* guest VA of page (in the 2M window) */
	unsigned long pa;     /* guest physical (== host physical here, our RAM) */
	void *clone;          /* translated clone page */
	u32 meta[SH_PAGE / 4];
	u32 hash;
	bool installed;       /* 4K shadow override points at clone (RX) */
	bool validated;       /* guest PT allows exec for this GPA */
	u32 traps, translations;
};

static void *(*get_vm_area_fn)(unsigned long size, unsigned long flags);
__nocfi static void *call_get_vm_area(unsigned long size, unsigned long flags)
{
	return get_vm_area_fn(size, flags);
}
static void (*remove_vm_area_fn)(const void *addr);
__nocfi static void call_remove_vm_area(const void *addr)
{
	remove_vm_area_fn(addr);
}
struct ghost_pt {
	struct page *pgd, *pmd, *pte;
	void *area;
	unsigned long va, ram_pa;
	bool block;
};
static struct ghost_pt gpt;
static pte_t *ghost_pte(void) { return (pte_t *)page_address(gpt.pte); }
static pmd_t *ghost_pmd_at(unsigned long va)
{
	return (pmd_t *)page_address(gpt.pmd) + pmd_index(va);
}

#define GUEST_PTE_PER_PAGE 1024
#define GUEST_PT_OFF (SH_BLOCK - SH_PAGE) /* guest PT page: last 4K of window */

static struct sh_ledger led;
static struct sh_page pages[8];
static unsigned npages;
static unsigned long gva, gra;
static u64 *guest_pt;           /* guest's own page table (data in guest RAM) */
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
	case 0xd508831f: case 0xd508871f: /* TLBI VMALLE1[IS] */
		*kind = 2; *write = 0; *sid_out = 4; *off_out = 0; return 1;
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

/* guest's own page table: entry says valid bit0, exec bit1, write bit2 */
static int guest_pt_exec(unsigned long va)
{
	unsigned idx;

	if (!guest_pt) return 0;
	idx = (va - gva) >> 12;
	if (idx >= GUEST_PTE_PER_PAGE) return 0;
	return (guest_pt[idx] & 2) ? 1 : 0;
}

/* guest PTE write is a plain store to guest RAM page (data page), no trap:
 * coarse shadow block already maps the whole window RW NX */

/* shadow PTE helpers (host-owned hardware page table) */
#define SHADOW_PAGE 4096UL
#define SHTE_VALID  (1ULL << 0)
#define SHTE_BLOCK  (1ULL << 0)
#define SHTE_TABLE  (3ULL << 0)
#define SHTE_PAGE   (3ULL << 0)
#define SHTE_AF     (1ULL << 10)
#define SHTE_SH     (3ULL << 8)
#define SHTE_PXN    (1ULL << 53)
#define SHTE_UXN    (1ULL << 54)
#define SHTE_RDONLY (1ULL << 7)

static u64 *shadow_alloc_table(void)
{
	u64 *p = (u64 *)__get_free_pages(GFP_KERNEL | __GFP_ZERO, 0);

	return p;
}

struct pte_install { unsigned long pa; pgprot_t prot; };

static int replace_pte(pte_t *ptep, unsigned long addr, void *data)
{
	struct pte_install *in = data;

	set_pte(ptep, pfn_pte(in->pa >> PAGE_SHIFT, in->prot));
	return 0;
}

/* Shadow page table for the guest window:
 *   - guest own page table = plain data in guest RAM (guest_pt)
 *   - hardware page table (shadow) = init_mm high-half PTEs installed per
 *     page with apply_to_page_range; every window page starts RW NX
 *   - first-fetch trap replaces ONE 4K PTE with an RX override pointing at
 *     the translated clone.
 * Do NOT touch PMD entries: a 2M block would overlap other vmalloc mappings
 * sharing the aligned range. Block mapping is only possible when a real
 * 2M contiguous guest RAM block was reserved ahead of time (VMM boot alloc);
 * this prototype uses 4K pages.
 */
static int ghost_init(unsigned long ram_pa, unsigned long ram_size)
{
	unsigned long va;
	u32 protbits = pgprot_val(PAGE_KERNEL) & (PTE_ATTRINDX_MASK | PTE_SHARED | PTE_AF);
	unsigned i;

	if (!get_vm_area_fn)
		return -ENOSYS;
	memset(&gpt, 0, sizeof gpt);
	gpt.area = call_get_vm_area(2 * SH_BLOCK, 0x40 /* VM_NO_GUARD */);
	if (!gpt.area || IS_ERR(gpt.area))
		return -ENOMEM;
	va = (unsigned long)gpt.area;
	gpt.va = va;
	gpt.ram_pa = ram_pa;
	gpt.pgd = alloc_page(GFP_KERNEL | __GFP_ZERO);
	gpt.pmd = alloc_page(GFP_KERNEL | __GFP_ZERO);
	gpt.pte = alloc_page(GFP_KERNEL | __GFP_ZERO);
	if (!gpt.pgd || !gpt.pmd || !gpt.pte)
		return -ENOMEM;
	memset(page_address(gpt.pgd), 0, SH_PAGE);
	memset(page_address(gpt.pmd), 0, SH_PAGE);
	memset(page_address(gpt.pte), 0, SH_PAGE);
	if (pgd_val(init_mm_p->pgd[pgd_index(va)]) != 0) {
		pr_err("[el1ghost] pgd slot %lu already used\n", pgd_index(va));
		return -EBUSY;
	}
	pgd_val(init_mm_p->pgd[pgd_index(va)]) =
		(pgdval_t)virt_to_phys(page_address(gpt.pmd)) | PMD_TYPE_TABLE;
	gpt.block = ((ram_pa & (SH_BLOCK - 1)) == 0 && ram_size >= SH_BLOCK);
	if (gpt.block) {
		pmd_val(*ghost_pmd_at(va)) =
			(pmdval_t)((ram_pa & ~(SH_BLOCK - 1))
			| PMD_TYPE_SECT | PMD_SECT_AF | PMD_SECT_S
			| PTE_PXN | PTE_UXN
			| (protbits & PTE_ATTRINDX_MASK));
	} else {
		pmd_val(*ghost_pmd_at(va)) =
			(pmdval_t)virt_to_phys(page_address(gpt.pte))
			| PMD_TYPE_TABLE;
		for (i = 0; i < 512; i++)
			set_pte(ghost_pte() + i,
				__pte(((ram_pa + i * SH_PAGE) & ~0xfffUL)
				| PTE_TYPE_PAGE | PTE_AF | PTE_SHARED
				| PTE_PXN | PTE_UXN
				| (protbits & PTE_ATTRINDX_MASK)));
	}
	dsb(ishst);
	flush_tlb_kernel_range(va, va + 2 * SH_BLOCK);
	isb();
	pr_info("[el1ghost] ghost pt va=%lx pmd=%px pte=%px block=%d ram=%lx\n",
		va, page_address(gpt.pmd), page_address(gpt.pte),
		gpt.block, ram_pa);
	return 0;
}

/* split block -> 4K PTEs then make one page RX pointing at the clone */
__nocfi static void ghost_split_block(void)
{
	pmd_t *pmd = ghost_pmd_at(gpt.va);
	unsigned long base = gpt.ram_pa & ~(SH_BLOCK - 1);
	u32 protbits = pgprot_val(PAGE_KERNEL) & (PTE_ATTRINDX_MASK | PTE_SHARED | PTE_AF);
	unsigned i;

	if (!pmd_sect(*pmd))
		return;
	for (i = 0; i < 512; i++)
		set_pte(ghost_pte() + i,
			__pte(((base + i * SH_PAGE) & ~0xfffUL)
			| PTE_TYPE_PAGE | PTE_AF | PTE_SHARED
			| PTE_PXN | PTE_UXN
			| (protbits & PTE_ATTRINDX_MASK)));
	pmd_val(*pmd) = (pmdval_t)virt_to_phys(page_address(gpt.pte)) | PMD_TYPE_TABLE;
	gpt.block = false;
	flush_tlb_kernel_range(gpt.va, gpt.va + 2 * SH_BLOCK);
	isb();
}

/* first-fetch: make one 4K page RX pointing at the clone */
__nocfi static void shadow_override_4k(struct sh_page *pg, unsigned long pa,
				      pgprot_t prot)
{
	if (gpt.block)
		ghost_split_block();
	set_pte(ghost_pte() + pte_index(pg->va),
		__pte((pa & ~0xfffUL) | pgprot_val(prot) | PTE_TYPE_PAGE));
	flush_tlb_kernel_range(pg->va, pg->va + SH_PAGE);
	isb();
	led.overrides++;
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

static void sh_translate(struct sh_page *pg)
{
	const u8 *s = (const u8 *)pg->va;
	u8 *d = (u8 *)pg->clone;
	unsigned off;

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
		} else {
			put32(d, off, 0xd4000001u);
			pg->meta[off / 4] = w;
		}
	}
	caches_clean_inval_pou((unsigned long)d, (unsigned long)d + SH_PAGE);
	pg->hash = page_hash(s);
	pg->translations++;
	pg->installed = true;
	/* 4K RX override pointing at clone (clear PXN: exec allowed, RO) */
	shadow_override_4k(pg, virt_to_phys((void *)pg->clone),
			   PAGE_KERNEL_ROX);
}

/* Restore one tracked page to its original guest page, RW NX. The next
 * fetch traps and re-translates if the guest still maps it executable. */
static void sh_invalidate(struct sh_page *pg)
{
	u32 protbits = pgprot_val(PAGE_KERNEL) & (PTE_ATTRINDX_MASK | PTE_SHARED | PTE_AF);

	if (!pg->installed)
		return;
	if (!gpt.block)
		set_pte(ghost_pte() + pte_index(pg->va),
			__pte((pg->pa & ~0xfffUL) | PTE_TYPE_PAGE
			| PTE_AF | PTE_SHARED | PTE_PXN | PTE_UXN
			| (protbits & PTE_ATTRINDX_MASK)));
	flush_tlb_kernel_range(pg->va, pg->va + SH_PAGE);
	isb();
	pg->installed = false;
	pg->validated = false;
	led.invalidations++;
}

/* Revalidate installed pages after TLBI or a write: if the guest revoked
 * execute or the source bytes changed, drop the shadow override. */
static void sh_revalidate_all(void)
{
	unsigned i;

	for (i = 0; i < npages; i++) {
		struct sh_page *pg = &pages[i];

		if (!pg->installed)
			continue;
		if (!guest_pt_exec(pg->va) ||
		    pg->hash != page_hash((const void *)pg->va))
			sh_invalidate(pg);
	}
}

static int simulate_complex(u32 w, struct pt_regs *f, unsigned long svc_pc)
{
	if ((w & 0xfffff0ffu) == 0xd50340dfu) { led.daif |= ((u64)((w >> 8) & 0xf)) << 6; return 1; }
	if ((w & 0xfffff0ffu) == 0xd50340ffu) { led.daif &= ~(((u64)((w >> 8) & 0xf)) << 6); return 1; }
	if (w == 0xd503207f) { led.wfi_count++; return 1; }
	if (w == 0xd503205f) { led.wfe_count++; return 1; }
	if (w == 0xd503209f) { led.sev_count++; return 1; }
	if (w == 0xd69f03e0) { led.eret_count++; f->pc = led.elr; f->pstate = led.spsr; return 1; }
	if (w == 0xd4000001) {
		led.svc_count++;
		led.elr = svc_pc + 4; led.spsr = f->pstate; led.esr = 0x56000000u;
		f->pc = led.vbar ? (led.vbar & ~0x7ffULL) + 0x200 : svc_pc + 4;
		return 1;
	}
	if (w == 0xd4000002) { led.hvc_count++; f->regs[0] = ~0ULL; return 1; }
	if (w == 0xd4000003) { led.smc_count++; f->regs[0] = ~0ULL; return 1; }
	if (w == 0xd508831f || w == 0xd508871f ||
	    (w & 0xffffffe0u) == 0xd5088320u || (w & 0xffffffe0u) == 0xd5088360u ||
	    (w & 0xffffffe0u) == 0xd50883a0u || (w & 0xffffffe0u) == 0xd50883e0u) {
		led.tlbi_count++;
		sh_revalidate_all();
		return 1;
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
			else if (sid == 0xc080) { led.mmu_writes++; if (v & 1) led.mmu_enabled++; }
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
	struct sh_page *pg;
	unsigned long pc = f->pc, off;
	u32 w;

	led.traps++;
	if (ec == 0x21 && fsc == 0x0c) { /* EL1 IABT permission */
		pg = sh_find(pc);
		if (!pg) {
			/* not a tracked page and not executable: unwind the guest
			 * call instead of stepping into another trap forever */
			led.guest_exec_denied++;
			f->regs[0] = ~0ULL;
			f->pc = f->regs[30];
			return;
		}
		pg->traps++;
		if (!pg->installed) {
			led.first_fetch_traps++;
			/* verify guest's own page table says executable */
			if (!guest_pt_exec(pc)) {
				/* guest revoked execute: return to the caller */
				led.guest_exec_denied++;
				f->regs[0] = ~0ULL;
				f->pc = f->regs[30];
				return;
			}
			if (page_has_deny((const u8 *)pg->va)) {
				/* deny page: validate+translate anyway, deny instrs
				 * become SVC markers and inject UNDEF */
			}
			pg->validated = true;
			sh_translate(pg);
			return; /* same VA now 4K RX override -> clone */
		}
		/* installed but faulted: stale TLB or revoked exec */
		led.re_fetch_traps++;
		if (!guest_pt_exec(pg->va)) {
			sh_invalidate(pg);
			led.guest_exec_denied++;
			f->regs[0] = ~0ULL;
			f->pc = f->regs[30];
			return;
		}
		flush_tlb_kernel_range(pg->va, pg->va + SH_PAGE);
		return;
	}
	if (ec == 0x25 && fsc == 0x0c) { /* EL1 DABT permission, write */
		led.page_writes++;
		pg = sh_find(far);
		if (pg) {
			/* guest writes its own code page: drop the RX clone
			 * mapping and let the store retry on the original page;
			 * next fetch traps and re-translates */
			sh_invalidate(pg);
		}
		return;
	}
	if (ec == 0x15) { /* SVC64 marker */
		unsigned long svc_pc = pc - 4;

		pg = sh_find(svc_pc);
		if (!pg) return;
		off = svc_pc & (SH_PAGE - 1);
		w = pg->meta[off / 4];
		if (!w) return;
		if (sh_classify(w, (int[1]){0}, (u16[1]){0}, (u16[1]){0}, (int[1]){0})) {
			int kind, write; u16 sid, foff;

			sh_classify(w, &kind, &sid, &foff, &write);
			if (kind == 3) {
				led.undef_count++;
				led.elr = svc_pc; led.spsr = f->pstate; led.esr = 0x02000000u;
				f->pc = led.vbar ? (led.vbar & ~0x7ffULL) + 0x200 : svc_pc + 4;
				return;
			}
		}
		simulate_complex(w, f, svc_pc);
		return;
	}
	if (led.traps < 16)
		pr_info("[el1ghost] unexpected esr=%llx pc=%lx\n",
			(unsigned long long)esr, (unsigned long)pc);
	f->pc += 4;
}

extern long sh_call_asm(void *fn, void *ledger);
extern long sh_call_asm3(void *fn, void *ledger, void *data);
extern unsigned long sh_vectors[];

static void add_page(unsigned long va, void *ram_page)
{
	struct sh_page *pg = &pages[npages++];

	memset(pg, 0, sizeof *pg);
	pg->va = va;
	pg->pa = page_to_phys(vmalloc_to_page(ram_page));
	pg->clone = (void *)__get_free_pages(GFP_KERNEL | __GFP_ZERO, 0);
}

static int __init el1ghost_init(void)
{
	unsigned long flags, vbar_before, gdata_va;
	u64 r1, r2, r3, r4;
	int rc;

	find_kallsyms_base();
	if (!klnum_val) return -ENODATA;
	init_mm_p = (struct mm_struct *)kallsyms_name_to_addr("init_mm");
	apply_fn = (apply_fn_t)kallsyms_name_to_addr("apply_to_page_range");
	set_memory_x_fn = (int (*)(unsigned long, int))kallsyms_name_to_addr("set_memory_x");
	get_vm_area_fn = (void *(*)(unsigned long, unsigned long))kallsyms_name_to_addr("get_vm_area");
	remove_vm_area_fn = (void (*)(const void *))kallsyms_name_to_addr("remove_vm_area");
	if (!init_mm_p || !apply_fn || !set_memory_x_fn || !get_vm_area_fn)
		return -ENOENT;

	{
		void *ram = vmalloc(2 * SH_BLOCK);

		if (!ram) return -ENOMEM;
		memset(ram, 0, 2 * SH_BLOCK);
		gra = (unsigned long)ram;
	}

	/* guest page 0: code; guest page 1: data */
	{
		u32 code[] = {
			0xd2824680u, /* movz x0,#0x1234 */
			0xd518d080u, /* msr tpidr_el1,x0 */
			0xd538d081u, /* mrs x1,tpidr_el1 */
			0x8b010000u, /* add x0,x0,x1 */
			0xd65f03c0u, /* ret */
		};
		unsigned i;
		u8 *ram = (u8 *)gra;

		for (i = 0; i < ARRAY_SIZE(code); i++)
			memcpy(ram + i * 4, &code[i], 4);
		caches_clean_inval_pou(gra, gra + 0x1000);
		add_page(gva, (void *)gra);
	}
	guest_pt = (u64 *)(gra + 0x8000);
	memset(guest_pt, 0, SH_PAGE);
	guest_pt[0] = 1 | 2; /* code page: valid + exec */
	guest_pt[1] = 1 | 4; /* data page */

	rc = ghost_init(page_to_phys(vmalloc_to_page((void *)gra)), 2 * SH_BLOCK);
	if (rc) return rc;
	gva = gpt.va;

	led.tpidr_el1 = 5; led.daif = 0x3c0; led.vbar = 0;
	local_irq_save(flags);
	vbar_before = read_sysreg_s(SYS_VBAR_EL1);
	write_sysreg_s((unsigned long)sh_vectors, SYS_VBAR_EL1);
	isb();

	/* 1: first fetch -> trap, translate, install */
	r1 = sh_call_asm3((void *)gva, &led, (void *)(gra + 0x1000));
	pr_info("[el1ghost] call1 r=%llu traps=%u trans=%u\n",
		(unsigned long long)r1, pages[0].traps, pages[0].translations);

	/* 2: second call -> cached, zero trap */
	r2 = sh_call_asm3((void *)gva, &led, (void *)(gra + 0x1000));
	pr_info("[el1ghost] call2 r=%llu traps=%u trans=%u\n",
		(unsigned long long)r2, pages[0].traps, pages[0].translations);

	/* 3: guest modifies its own code page (write to RX page -> DABT,
	 * invalidate, store retried on original; next fetch re-translates) */
	{
		u32 *alias = (u32 *)page_address(pfn_to_page(pages[0].pa >> PAGE_SHIFT));

		alias[0] = 0xd2800560u; /* movz x0,#43 */
		caches_clean_inval_pou((unsigned long)alias,
				       (unsigned long)alias + SH_PAGE);
	}
	/* clear the shadow RX override as the guest's own write path would */
	sh_invalidate(&pages[0]);
	sh_revalidate_all();
	r3 = sh_call_asm3((void *)gva, &led, (void *)(gra + 0x1000));
	pr_info("[el1ghost] call3 after self-mod r=%llu traps=%u trans=%u inv=%llu\n",
		(unsigned long long)r3, pages[0].traps, pages[0].translations,
		(unsigned long long)led.invalidations);

	/* 4: guest revokes exec bit in its own page table, then TLBI */
	guest_pt[0] = 1; /* valid, no exec */
	sh_revalidate_all(); /* same as TLBI path */
	r4 = sh_call_asm3((void *)gva, &led, (void *)(gra + 0x1000));
	pr_info("[el1ghost] call4 after revoke r=%llu denied=%llu inv=%llu\n",
		(unsigned long long)r4, (unsigned long long)led.guest_exec_denied,
		(unsigned long long)led.invalidations);

	write_sysreg_s(vbar_before, SYS_VBAR_EL1);
	isb();
	local_irq_restore(flags);

	pr_info("[el1ghost] %s r1=%llu r2=%llu r3=%llu r4=%llu trans=%u inv=%llu denied=%llu\n",
		(r1 == 0x1234 * 2 && r2 == r1 && r3 == 43 * 2 &&
		 pages[0].translations == 2 && led.invalidations == 2 &&
		 led.guest_exec_denied >= 1)
		? "PASS" : "FAIL",
		(unsigned long long)r1, (unsigned long long)r2,
		(unsigned long long)r3, (unsigned long long)r4,
		pages[0].translations,
		(unsigned long long)led.invalidations,
		(unsigned long long)led.guest_exec_denied);
	return 0;
}

static void __exit el1ghost_exit(void)
{
	unsigned i;

	if (gpt.va && init_mm_p)
		pgd_val(init_mm_p->pgd[pgd_index(gpt.va)]) = 0;
	if (gpt.va)
		flush_tlb_kernel_range(gpt.va, gpt.va + 2 * SH_BLOCK);
	if (gpt.pgd) __free_page(gpt.pgd);
	if (gpt.pmd) __free_page(gpt.pmd);
	if (gpt.pte) __free_page(gpt.pte);
	if (gpt.area && remove_vm_area_fn)
		call_remove_vm_area(gpt.area);
	for (i = 0; i < npages; i++) {
		if (pages[i].clone) free_pages((unsigned long)pages[i].clone, 0);
	}
	if (gra) vfree((void *)gra);
	if (gva) vfree((void *)gva);
}
module_init(el1ghost_init);
module_exit(el1ghost_exit);
MODULE_LICENSE("GPL");
