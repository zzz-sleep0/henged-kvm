// EL1 sparse-henge stage 6: ghost page table + cache invalidation.
// Ghost page table:
//   - reserve an independent 2 MiB kernel VA window with get_vm_area(4M, VM_NO_GUARD)
//     and align inside it; no other vmalloc allocation can live inside this range
//   - create the PTE table once with apply_to_page_range (this also allocates
//     PGD/PUD/PMD/PTE levels) and capture the PTE page pointer
//   - all later changes (RX override, invalidate/revalidate) write PTE entries
//     DIRECTLY into the captured PTE page: no apply_to_page_range walk per trap
//   - guest RAM backing pages stay RW NX by default; first-fetch PXN trap splits
//     to 4K, translates into a clone, and writes one RX PTE directly
// Compat:
//   - equal-length translation only (same VA, same instruction offsets)
//   - TLBI and guest write to code page invalidate cached overrides; a revoked
//     execute bit returns to the caller (no endless trap loop)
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
	u64 page_writes, first_fetch_traps, re_fetch_traps, overrides, invalidations;
	u64 mmu_writes, mmu_enabled, guest_exec_denied, dabt_count;
	u64 mmio_reads, mmio_writes;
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

struct sh_page {
	unsigned long va;
	unsigned long pa;
	void *clone;
	u32 meta[SH_PAGE / 4];
	u32 hash;
	bool installed;
	bool validated;
	u32 traps, translations;
};

#define GUEST_PTE_PER_PAGE 1024

static struct sh_ledger led;
static struct sh_page pages[8];
static unsigned npages;
static unsigned long gva, gra;
static u64 *guest_pt;
static struct mm_struct *init_mm_p;
typedef int (*apply_fn_t)(struct mm_struct *, unsigned long, unsigned long,
			  pte_fn_t, void *);
static apply_fn_t apply_fn;
static int (*set_memory_x_fn)(unsigned long, int);
static struct vm_struct *(*get_vm_area_fn)(unsigned long size, unsigned long flags);
__nocfi static noinline struct vm_struct *call_get_vm_area(unsigned long size, unsigned long flags)
{
	return get_vm_area_fn(size, flags);
}
static struct vm_struct *(*remove_vm_area_fn)(const void *addr);
__nocfi static noinline struct vm_struct *call_remove_vm_area(const void *addr)
{
	return remove_vm_area_fn(addr);
}
static struct vm_struct *ghost_area;
static struct vm_struct *ghost_raw_area;
static pte_t *ghost_pte_base;      /* captured PTE page base for 2M window */
static unsigned long ghost_pte_va; /* VA of ghost_pte_base[0] */
static bool ghost_block_ready;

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
	case 0xd508831f: case 0xd508871f:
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

/* Guest page-table types (guest RAM data, never hardware-walked):
 *   0b01 = block/section, 0b11 = table/page descriptor
 * Bits: [0] valid, [1] table/page, [7] AP[2] (1=RO), [10] AF, [53] PXN, [54] UXN
 */
#define GPT_VALID      1ULL
#define GPT_TABLE      3ULL
#define GPT_BLOCK      1ULL
#define GPT_RO         (1ULL << 7)
#define GPT_AF         (1ULL << 10)
#define GPT_PXN        (1ULL << 53)
#define GPT_UXN        (1ULL << 54)

enum gpt_level { GPT_NONE, GPT_BLOCK2M, GPT_PAGE4K };

struct gpt_result {
	enum gpt_level level;
	unsigned long pa;     /* guest physical */
	u8 attrs;             /* valid/exec/write */
};
#define GPT_F_VALID 1
#define GPT_F_EXEC  2
#define GPT_F_WRITE 4
#define GPT_F_MMIO  8

static u8 *guest_ram;      /* guest RAM base (our vmalloc) */
static unsigned long mmio_va;
static u32 mmio_regs[16];
#define GPT_MMIO (1ULL << 20) /* guest PTE marker: MMIO page (no RAM backing) */
static unsigned long guest_ram_size = 2 * SH_BLOCK;

/* guest physical address -> pointer in our guest RAM */
static void *gpa_ptr(u64 gpa)
{
	if (gpa >= guest_ram_size)
		return NULL;
	return guest_ram + gpa;
}

/* guest page-table entry index helpers for a 39-bit, 4K-granule guest VA
 * (3 levels: PGD[38:30], PMD[29:21], PTE[20:12]) */
#define GPT_PGD_IDX(va) (((va) >> 30) & 0x1ff)
#define GPT_PMD_IDX(va) (((va) >> 21) & 0x1ff)
#define GPT_PTE_IDX(va) (((va) >> 12) & 0x1ff)

/* walk: guest VA (relative to guest's 2M window base) -> leaf PTE/PMD */
static struct gpt_result gpt_walk(unsigned long gva_off)
{
	struct gpt_result r = { .level = GPT_NONE, .pa = 0, .attrs = 0 };
	u64 *pgd, *pmd, *pte;
	u64 e;

	if (!guest_ram)
		return r;
	/* guest PGD is at guest PA 0x8000 */
	pgd = (u64 *)gpa_ptr(0x8000);
	if (!pgd)
		return r;
	e = pgd[GPT_PGD_IDX(gva_off)];
	if ((e & 3) != GPT_TABLE || !(e & GPT_VALID))
		return r;
	pmd = (u64 *)gpa_ptr(e & ~0xfffULL);
	if (!pmd)
		return r;
	e = pmd[GPT_PMD_IDX(gva_off)];
	if ((e & 3) == GPT_BLOCK && (e & GPT_VALID)) {
		u64 ea = e & ~((1ULL << 21) - 1);

		r.level = GPT_BLOCK2M;
		r.pa = ea + (gva_off & ((1UL << 21) - 1));
		if (!(e & GPT_PXN))
			r.attrs |= GPT_F_EXEC;
		if (!(e & GPT_RO))
			r.attrs |= GPT_F_WRITE;
		r.attrs |= GPT_F_VALID;
		return r;
	}
	if ((e & 3) != GPT_TABLE || !(e & GPT_VALID))
		return r;
	pte = (u64 *)gpa_ptr(e & ~0xfffULL);
	if (!pte)
		return r;
	e = pte[GPT_PTE_IDX(gva_off)];
	if ((e & 3) != GPT_TABLE)
		return r;
	r.level = GPT_PAGE4K;
	if (e & GPT_MMIO) {
		r.pa = 0;
		r.attrs = GPT_F_VALID | GPT_F_MMIO;
		return r;
	}
	r.pa = (e & ~0xfffULL);
	if (!(e & GPT_PXN))
		r.attrs |= GPT_F_EXEC;
	if (!(e & GPT_RO))
		r.attrs |= GPT_F_WRITE;
	r.attrs |= GPT_F_VALID;
	return r;
}

static int guest_pt_exec(unsigned long va)
{
	unsigned long off = va - gva;
	struct gpt_result r;

	if (off >= SH_BLOCK * 2)
		return 0;
	r = gpt_walk(off & (SH_BLOCK * 2 - 1));
	return (r.attrs & GPT_F_VALID) && (r.attrs & GPT_F_EXEC);
}

struct pte_install { unsigned long pa; pgprot_t prot; };
static int replace_pte(pte_t *ptep, unsigned long addr, void *data)
{
	struct pte_install *in = data;

	set_pte(ptep, pfn_pte(in->pa >> PAGE_SHIFT, in->prot));
	return 0;
}

static int capture_pte(pte_t *ptep, unsigned long addr, void *data)
{
	struct pte_install *in = data;

	if (!ghost_pte_base) {
		ghost_pte_base = ptep - pte_index(addr);
		ghost_pte_va = addr & ~(SH_BLOCK - 1);
	}
	if (pgprot_val(in->prot) == 0)
		set_pte(ptep, __pte(0));
	else
		set_pte(ptep, pfn_pte(in->pa >> PAGE_SHIFT, in->prot));
	return 0;
}

/* Setup the ghost page table: reserve VA with get_vm_area (no VMA inside the
 * 2M aligned sub-range) and let apply_to_page_range create the page-table
 * levels once. The PTE page pointer is captured and used for all later direct
 * PTE writes. */
static int shadow_init(unsigned long va, void *ram)
{
	unsigned long i;

	if (!get_vm_area_fn)
		return -ENOSYS;
	ghost_raw_area = call_get_vm_area(2 * SH_BLOCK, 0x40 /* VM_NO_GUARD */);
	if (ghost_raw_area) ghost_area = ghost_raw_area;
	if (!ghost_area || IS_ERR(ghost_area))
		return -ENOMEM;
	va = (unsigned long)ghost_area->addr;
	gva = va;
	ghost_pte_base = NULL;

	/* Create page-table levels + initial RW NX PTEs for the whole 2M
	 * window, capturing the PTE page pointer on the first callback. */
	for (i = 0; i < 512; i++) {
		void *p = (u8 *)ram + i * SH_PAGE;
		struct pte_install in;
		struct gpt_result gr;
		pte_t *ptep;

		if (!apply_fn)
			return -ENOSYS;
		gr = gpt_walk(i * SH_PAGE);
		if (gr.attrs & GPT_F_MMIO) {
			/* MMIO page (guest PTE has GPT_MMIO): leave shadow invalid */
			in.pa = 0;
			in.prot = __pgprot(0);
		} else if (!(gr.attrs & GPT_F_VALID)) {
			/* guest PT says invalid: leave shadow PTE 0 so hardware
			 * raises a translation fault -> host injects DABT */
			in.pa = 0;
			in.prot = __pgprot(0);
		} else {
			in.pa = page_to_phys(vmalloc_to_page(p));
			in.prot = PAGE_KERNEL;
		}
		/* apply_to_page_range allocates PUD/PMD/PTE as needed; first
		 * call also creates the PTE page. We use a direct-walk capture
		 * callback for each 4K page. */
		apply_fn(init_mm_p, va + i * SH_PAGE, SH_PAGE, capture_pte, &in);
		(void)ptep;
	}
	flush_tlb_kernel_range(va, va + 2 * SH_BLOCK);
	isb();
	pr_info("[el1mmio] ghost pt va=%lx pte_base=%px pte_va=%lx\n",
		va, ghost_pte_base, ghost_pte_va);
	return 0;
}

__nocfi static void shadow_override_4k(struct sh_page *pg, unsigned long pa,
				      pgprot_t prot)
{
	unsigned long idx;

	if (!ghost_pte_base)
		return;
	idx = pte_index(pg->va);
	set_pte(ghost_pte_base + idx,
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
	shadow_override_4k(pg, virt_to_phys((void *)pg->clone), PAGE_KERNEL_ROX);
}

static void sh_invalidate(struct sh_page *pg)
{
	unsigned long idx;
	u32 protbits = pgprot_val(PAGE_KERNEL) & (PTE_ATTRINDX_MASK | PTE_SHARED | PTE_AF);

	if (!pg->installed)
		return;
	if (ghost_pte_base) {
		idx = pte_index(pg->va);
		set_pte(ghost_pte_base + idx,
			__pte((pg->pa & ~0xfffUL) | PTE_TYPE_PAGE
			| PTE_AF | PTE_SHARED | PTE_PXN | PTE_UXN
			| (protbits & PTE_ATTRINDX_MASK)));
	}
	flush_tlb_kernel_range(pg->va, pg->va + SH_PAGE);
	isb();
	pg->installed = false;
	pg->validated = false;
	led.invalidations++;
}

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
		if (led.vbar) {
			f->pc = (led.vbar & ~0x7ffULL) + 0x200;
			f->pstate = (f->pstate & ~0x1fULL) | 0x5ULL | 0x3c0ULL;
		} else {
			f->pc = svc_pc + 4;
		}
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
	if (ec == 0x21 && fsc == 0x0c) {
		pg = sh_find(pc);
		if (!pg) {
			led.guest_exec_denied++;
			f->regs[0] = ~0ULL;
			f->pc = f->regs[30];
			return;
		}
		pg->traps++;
		if (!pg->installed) {
			led.first_fetch_traps++;
			if (!guest_pt_exec(pc)) {
				led.guest_exec_denied++;
				f->regs[0] = ~0ULL;
				f->pc = f->regs[30];
				return;
			}
			pg->validated = true;
			sh_translate(pg);
			return;
		}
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
	if (ec == 0x25) { /* EL1 DABT (current EL) */
		pg = sh_find(far);
		if (led.vbar && mmio_va && far >= mmio_va && far < mmio_va + SH_PAGE) {
			/* MMIO window: decode the faulting load/store and emulate it
			 * against the register array instead of injecting into guest */
			u32 insn = get32((const void *)pc, 0);
			unsigned rt = insn & 31, rn = (insn >> 5) & 31;
			unsigned size = 1u << ((insn >> 30) & 3);
			int is_load = (insn >> 22) & 1;
			unsigned long off = far - mmio_va;
			unsigned reg = (off >> 2) & 15;

			if (mmio_regs[0] == 0)
				mmio_regs[0] = 0x1234; /* default value */
			if (is_load) {
				u64 v = mmio_regs[reg];
				u64 addr = rt == 31 ? 0 : f->regs[rt];

				if (size == 1) v &= 0xff;
				else if (size == 2) v &= 0xffff;
				else if (size == 4) v &= 0xffffffffULL;
				if (rt != 31)
					f->regs[rt] = v;
				led.mmio_reads++;
				(void)addr;
			} else {
				u64 v = rt == 31 ? 0 : f->regs[rt];

				if (size == 1) v &= 0xff;
				else if (size == 2) v &= 0xffff;
				else if (size == 4) v &= 0xffffffffULL;
				mmio_regs[reg] = (u32)v;
				led.mmio_writes++;
			}
			f->pc = pc + 4;
			(void)rn;
			return;
		}
		if (fsc == 0x0c && pg && pg->installed) {
			/* guest wrote its own RX code page: invalidate + retry */
			led.page_writes++;
			sh_invalidate(pg);
			return;
		}
		/* translation/permission fault on an unmapped page or MMIO:
		 * inject the guest's own DABT into its handler (ledger VBAR) */
		if (!led.vbar) {
			f->pc += 4;
			return;
		}
		led.esr = esr;
		led.far = far;
		led.elr = pc;
		led.spsr = f->pstate;
		led.dabt_count++;
		f->pc = (led.vbar & ~0x7ffULL) + 0x200;
		f->pstate = (f->pstate & ~0x1fULL) | 0x5ULL | 0x3c0ULL;
		return;
	}
	if (ec == 0x15) {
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
		pr_info("[el1mmio] unexpected esr=%llx pc=%lx\n",
			(unsigned long long)esr, (unsigned long)pc);
	f->pc += 4;
}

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

static const u32 guest_main[] = { 0xf94000a1u, 0xd518c001u, 0xf94004a6u, 0x528acf02u, 0xb90000c2u, 0xb94000c3u, 0xf90008a3u, 0xf9401ca7u, 0xf94000e0u, 0xf9000ca0u, 0xd2800aa0u, 0xd65f03c0u };
static const u32 guest_handler[] = {
	0xd5385209u, 0xd538402au, 0xd538600bu,
	0xf90010a9u, 0xf90014aau, 0xf90018abu,
	0xd35afd2cu, 0xf100959fu, 0x54000061u,
	0xd2800660u, 0x14000002u, 0xd2800ee0u,
	0xf9000ca0u, 0x9100114au, 0xd518402au, 0xd69f03e0u,
};

static int __init el1mmio_init(void)
{
	unsigned long flags, vbar_before;
	u64 r1, r2;
	int rc, i;

	find_kallsyms_base();
	if (!klnum_val) return -ENODATA;
	init_mm_p = (struct mm_struct *)kallsyms_name_to_addr("init_mm");
	apply_fn = (apply_fn_t)kallsyms_name_to_addr("apply_to_page_range");
	set_memory_x_fn = (int (*)(unsigned long, int))kallsyms_name_to_addr("set_memory_x");
	get_vm_area_fn = (struct vm_struct *(*)(unsigned long, unsigned long))kallsyms_name_to_addr("get_vm_area");
	remove_vm_area_fn = (struct vm_struct *(*)(const void *))kallsyms_name_to_addr("remove_vm_area");
	if (!init_mm_p || !apply_fn || !set_memory_x_fn || !get_vm_area_fn)
		return -ENOENT;

	{
		void *ram = vmalloc(2 * SH_BLOCK);

		if (!ram) return -ENOMEM;
		memset(ram, 0, 2 * SH_BLOCK);
		gra = (unsigned long)ram;
	}
	guest_ram = (u8 *)gra;
	guest_ram_size = 2 * SH_BLOCK;

	{
		u8 *ram = (u8 *)gra;

		for (i = 0; i < (int)ARRAY_SIZE(guest_main); i++)
			memcpy(ram + i * 4, &guest_main[i], 4);
		for (i = 0; i < (int)ARRAY_SIZE(guest_handler); i++)
			memcpy(ram + 0x2200 + i * 4, &guest_handler[i], 4);
		caches_clean_inval_pou(gra, gra + 0x1000);
		caches_clean_inval_pou(gra + 0x2000, gra + 0x3000);
	}

	{
		u64 *pgd = (u64 *)gpa_ptr(0x8000);
		u64 *pmd = (u64 *)gpa_ptr(0x9000);
		u64 *pte = (u64 *)gpa_ptr(0xa000);

		memset(pgd, 0, SH_PAGE);
		memset(pmd, 0, SH_PAGE);
		memset(pte, 0, SH_PAGE);
		pgd[0] = 0x9000ULL | GPT_TABLE | GPT_VALID | GPT_AF;
		pmd[0] = 0xa000ULL | GPT_TABLE | GPT_VALID | GPT_AF;
		for (i = 0; i < 512; i++)
			pte[i] = ((u64)i * SH_PAGE) | GPT_TABLE | GPT_VALID
			       | GPT_AF | GPT_PXN | GPT_UXN;
		pte[0] = 0x0000ULL | GPT_TABLE | GPT_VALID | GPT_AF | GPT_RO;
		pte[1] = 0x1000ULL | GPT_TABLE | GPT_VALID | GPT_AF | GPT_PXN | GPT_UXN;
		pte[2] = 0x2000ULL | GPT_TABLE | GPT_VALID | GPT_AF | GPT_RO;
		pte[3] = 0x3000ULL | GPT_TABLE | GPT_VALID | GPT_AF | GPT_PXN | GPT_UXN;
		pte[30] = 0x1e000ULL | GPT_TABLE | GPT_VALID | GPT_AF | GPT_MMIO; /* MMIO window */
		pte[31] = 0; /* hole: guest VA gva+0x1f000 unmapped */
	}
	guest_pt = (u64 *)gra;

	rc = shadow_init(0, (void *)gra);
	if (rc) return rc;
	{
		u8 *ram = (u8 *)gra;

		mmio_va = gva + 0x1e000;
		*(u64 *)(ram + 0x1000) = gva + 0x2000; /* vbar */
		*(u64 *)(ram + 0x1008) = mmio_va;      /* MMIO base */
		*(u64 *)(ram + 0x1038) = gva + 0x1f000; /* invalid hole */
	}
	add_page(gva, (void *)gra);
	add_page(gva + 0x1000, (void *)(gra + 0x1000));
	add_page(gva + 0x2000, (void *)(gra + 0x2000));
	add_page(gva + 0x3000, (void *)(gra + 0x3000));

	led.tpidr_el1 = 5; led.daif = 0x3c0; led.vbar = 0;
	local_irq_save(flags);
	vbar_before = read_sysreg_s(SYS_VBAR_EL1);
	write_sysreg_s((unsigned long)sh_vectors, SYS_VBAR_EL1);
	isb();

	r1 = sh_call_asm3((void *)gva, &led, (void *)(gra + 0x1000));
	pr_info("[el1mmio] call1 r=%llu mmio_r=%llu mmio_w=%llu res_mmio=%llu res_dabt=%llu\n",
		(unsigned long long)r1,
		(unsigned long long)led.mmio_reads,
		(unsigned long long)led.mmio_writes,
		(unsigned long long)*(u64 *)(gra + 0x1010),
		(unsigned long long)*(u64 *)(gra + 0x1018));
	pr_info("[el1mmio] dabt=%llu esr=%llx far=%llx mmio_reg0=%x\n",
		(unsigned long long)led.dabt_count,
		(unsigned long long)led.esr, (unsigned long long)led.far,
		mmio_regs[0]);

	r2 = sh_call_asm3((void *)gva, &led, (void *)(gra + 0x1000));
	pr_info("[el1mmio] call2 r=%llu mmio_r=%llu mmio_w=%llu\n",
		(unsigned long long)r2,
		(unsigned long long)led.mmio_reads,
		(unsigned long long)led.mmio_writes);

	write_sysreg_s(vbar_before, SYS_VBAR_EL1);
	isb();
	local_irq_restore(flags);

	pr_info("[el1mmio] %s r1=%llu r2=%llu mmio_r=%llu mmio_w=%llu res_mmio=%llx res_dabt=%llu\n",
		(r1 == 0x55 && r2 == 0x55 && led.mmio_writes == 2 && led.mmio_reads == 2 &&
		 *(u64 *)(gra + 0x1010) == 0x5678 && *(u64 *)(gra + 0x1018) == 0x33)
		? "PASS" : "FAIL",
		(unsigned long long)r1, (unsigned long long)r2,
		(unsigned long long)led.mmio_reads, (unsigned long long)led.mmio_writes,
		(unsigned long long)*(u64 *)(gra + 0x1010),
		(unsigned long long)*(u64 *)(gra + 0x1018));
	return 0;
}

static void __exit el1mmio_exit(void)
{
	unsigned i;

	if (gva && init_mm_p) {
		/* restore guest page PTEs before freeing */
		for (i = 0; i < 512; i++) {
			struct pte_install in = {
				.pa = page_to_phys(vmalloc_to_page((u8 *)gra + i * SH_PAGE)),
				.prot = PAGE_KERNEL,
			};

			apply_fn(init_mm_p, gva + i * SH_PAGE, SH_PAGE, replace_pte, &in);
		}
		flush_tlb_kernel_range(gva, gva + 2 * SH_BLOCK);
	}
	for (i = 0; i < npages; i++)
		if (pages[i].clone)
			free_pages((unsigned long)pages[i].clone, 0);
	if (gra) vfree((void *)gra);
	if (ghost_area && remove_vm_area_fn)
		call_remove_vm_area(ghost_area);
}
module_init(el1mmio_init);
module_exit(el1mmio_exit);
MODULE_LICENSE("GPL");
