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
#include <linux/uaccess.h>
#include <linux/fs.h>
#include <linux/miscdevice.h>
#include <linux/anon_inodes.h>
#include <linux/capability.h>
#include <uapi/linux/kvm.h>
#include <asm/kvm.h>
#include <linux/highmem.h>
#ifndef KVM_REG_ARM_FW
#define KVM_REG_ARM_FW (0x0014ULL << KVM_REG_ARM_COPROC_SHIFT)
#endif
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
	{ 0xd000, OFF(csselr), BOTH }, { 0xc3a0, OFF(par), BOTH },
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

struct kvm_vm {
	struct mutex lock;
	unsigned long userspace_addr;
	unsigned long guest_phys_addr;
	unsigned long memory_size;
	struct page **pages;
	unsigned long npages;
};
struct kvm_vcpu {
	struct kvm_run *run;
	struct kvm_vm *vm;
	unsigned long x[32]; /* x0..x30 + sp at [31] */
	unsigned long pc;
	unsigned long sp_el1, elr_el1, spsr, pstate;
	bool inited;
	bool finished;
	bool mmio_resolved;
	unsigned long mmio_phys;
	u32 mmio_len;
	u8 mmio_is_write;
	unsigned long mmio_reg;
};

#define KVM_ARM_VM_IPA_SIZE 0 /* not used */

static struct kvm_vcpu *kvm_active;
static bool guest_from_userspace;
static unsigned long shadow_slot_addr;
static unsigned long shadow_slot_size;

static int kvm_report_exit(struct kvm_vcpu *vcpu, u32 reason)
{
	if (!vcpu || !vcpu->run)
		return 0;
	vcpu->run->exit_reason = reason;
	return 0;
}

/* guest VA <-> host VA for the 2M window */
static unsigned long guest_to_host_va(unsigned long va)
{
	struct kvm_vm *vm = (guest_from_userspace && kvm_active) ? kvm_active->vm : NULL;

	if (!vm)
		return va;
	if (va < vm->guest_phys_addr || va >= vm->guest_phys_addr + vm->memory_size)
		return va;
	return gva + (va - vm->guest_phys_addr);
}

static unsigned long host_to_guest_va(unsigned long va)
{
	struct kvm_vm *vm = (guest_from_userspace && kvm_active) ? kvm_active->vm : NULL;

	if (!vm)
		return va;
	if (va < gva || va >= gva + 2 * SH_BLOCK)
		return va;
	return vm->guest_phys_addr + (va - gva);
}

/* guest physical address -> pointer in our guest RAM */
static void *gpa_ptr(u64 gpa)
{
	struct kvm_vm *vm = (guest_from_userspace && kvm_active) ? kvm_active->vm : NULL;

	if (vm && vm->pages) {
		u64 base = vm->guest_phys_addr, off;

		if (gpa < base)
			return NULL;
		off = gpa - base;
		if (off >= vm->memory_size)
			return NULL;
		return page_address(vm->pages[off >> PAGE_SHIFT]) + (off & ~PAGE_MASK);
	}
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

	struct kvm_vm *vm = (guest_from_userspace && kvm_active) ? kvm_active->vm : NULL;
	u64 base = vm ? vm->guest_phys_addr : 0;

	if (!guest_ram && !guest_from_userspace)
		return r;
	/* guest PGD is at GPA base + 0x8000 */
	pgd = (u64 *)gpa_ptr(base + 0x8000);
	if (!pgd)
		return r;
	e = pgd[GPT_PGD_IDX(gva_off)];
	if ((e & 3) != GPT_TABLE || !(e & GPT_VALID))
		return r;
	pmd = (u64 *)gpa_ptr(base + (e & ~0xfffULL));
	if (!pmd)
		return r;
	e = pmd[GPT_PMD_IDX(gva_off)];
	if ((e & 3) == GPT_BLOCK && (e & GPT_VALID)) {
		u64 ea = base + (e & ~((1ULL << 21) - 1));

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
	pte = (u64 *)gpa_ptr(base + (e & ~0xfffULL));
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
	r.pa = base + (e & ~0xfffULL);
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
	pr_info("[el1kvm] ghost pt va=%lx pte_base=%px pte_va=%lx\n",
		va, ghost_pte_base, ghost_pte_va);
	return 0;
}

static void add_page(unsigned long va, void *ram_page);
static int shadow_load_guest_tables(void)
{
	unsigned long i;

	if (!ghost_pte_base || !apply_fn)
		return -ENOSYS;
	npages = 0;
	for (i = 0; i < 512; i++) {
		struct gpt_result gr;
		u64 pte_val = 0;
		void *p = NULL;

		gr = gpt_walk(i * SH_PAGE);
		if ((gr.attrs & GPT_F_VALID) && !(gr.attrs & GPT_F_MMIO)) {
			p = gpa_ptr(gr.pa);
		} else if (guest_from_userspace && i < ARRAY_SIZE(pages)) {
			/* no guest page tables (e.g. QEMU-provided raw memory):
			 * identity-map the window pages of the slot RW NX */
			struct kvm_vm *vm = kvm_active->vm;

			if (i * SH_PAGE < vm->memory_size)
				p = page_address(vm->pages[i]);
		}
		if (p) {
			pte_val = page_to_phys(virt_to_page(p))
				| PTE_TYPE_PAGE
				| (pgprot_val(PAGE_KERNEL) &
				   (PTE_ATTRINDX_MASK | PTE_SHARED | PTE_AF));
			if (i < ARRAY_SIZE(pages))
				add_page(gva + i * SH_PAGE, p);
		}
		set_pte(ghost_pte_base + i, __pte(pte_val));
	}
	flush_tlb_kernel_range(gva, gva + 2 * SH_BLOCK);
	isb();
	return 0;
}

static bool shadow_slot_matches(struct kvm_vm *vm)
{
	return vm && shadow_slot_addr == vm->guest_phys_addr &&
	       shadow_slot_size == vm->memory_size;
}

static int shadow_apply_slot(struct kvm_vm *vm)
{
	int rc = shadow_load_guest_tables();

	if (!rc) {
		shadow_slot_addr = vm->guest_phys_addr;
		shadow_slot_size = vm->memory_size;
	}
	return rc;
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


int sh_sync_c(struct pt_regs *f, u64 esr, u64 far)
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
			return 1;
		}
		pg->traps++;
		if (!pg->installed) {
			led.first_fetch_traps++;
			if (!guest_pt_exec(pc)) {
				led.guest_exec_denied++;
				return 1;
			}
			pg->validated = true;
			sh_translate(pg);
			return 0;
		}
		led.re_fetch_traps++;
		if (!guest_pt_exec(pg->va)) {
			sh_invalidate(pg);
			led.guest_exec_denied++;
			return 1;
		}
		flush_tlb_kernel_range(pg->va, pg->va + SH_PAGE);
		return 0;
	}
	if (ec == 0x25) { /* EL1 DABT (current EL) */
		pg = sh_find(far);
		if (fsc == 0x0c && pg && pg->installed) {
			led.page_writes++;
			sh_invalidate(pg);
			return 0;
		}
		if (kvm_active && kvm_active->vm) {
			/* KVM mode: MMIO / unmapped access -> KVM_EXIT_MMIO */
			struct kvm_vcpu *vcpu = kvm_active;
			u32 insn = get32((const void *)pc, 0);
			unsigned rt = insn & 31;
			unsigned size = 1u << ((insn >> 30) & 3);
			int is_load = (insn >> 22) & 1;

			if (!vcpu->mmio_resolved) {
				u64 v = is_load ? 0 : (rt == 31 ? 0 : f->regs[rt]);

				memset(&vcpu->run->mmio, 0, sizeof vcpu->run->mmio);
				vcpu->run->mmio.phys_addr = host_to_guest_va(far);
				vcpu->run->mmio.len = size;
				vcpu->run->mmio.is_write = !is_load;
				memcpy(vcpu->run->mmio.data, &v, 8);
				vcpu->run->exit_reason = KVM_EXIT_MMIO;
				vcpu->mmio_resolved = true;
				vcpu->mmio_phys = far;
				return 1;
			}
			if (is_load) {
				u64 v = 0;

				memcpy(&v, vcpu->run->mmio.data, 8);
				if (size == 1) v &= 0xff;
				else if (size == 2) v &= 0xffff;
				else if (size == 4) v &= 0xffffffffULL;
				if (rt != 31)
					f->regs[rt] = v;
				led.mmio_reads++;
			}
			f->pc = pc + 4;
			return 0;
		}
		if (!led.vbar) {
			kvm_report_exit(kvm_active, KVM_EXIT_INTERNAL_ERROR);
			return 1;
		}
		led.esr = esr;
		led.far = host_to_guest_va(far);
		led.elr = host_to_guest_va(pc);
		led.spsr = f->pstate;
		led.dabt_count++;
		f->pc = guest_to_host_va((led.vbar & ~0x7ffULL) + 0x200);
		f->pstate = (f->pstate & ~0x1fULL) | 0x5ULL | 0x3c0ULL;
		return 0;
	}
	if (ec == 0x15) {
		unsigned long svc_pc = pc - 4;

		pg = sh_find(svc_pc);
		if (!pg) return 0;
		off = svc_pc & (SH_PAGE - 1);
		w = pg->meta[off / 4];
		if (!w) return 0;
		if (sh_classify(w, (int[1]){0}, (u16[1]){0}, (u16[1]){0}, (int[1]){0})) {
			int kind, write; u16 sid, foff;

			sh_classify(w, &kind, &sid, &foff, &write);
			if (kind == 3) {
				led.undef_count++;
				led.elr = svc_pc; led.spsr = f->pstate; led.esr = 0x02000000u;
				f->pc = led.vbar ? guest_to_host_va((led.vbar & ~0x7ffULL) + 0x200) : svc_pc + 4;
				return 0;
			}
		}
		simulate_complex(w, f, svc_pc);
		return 0;
	}
	if (led.traps < 16)
		pr_info("[el1kvm] unexpected esr=%llx pc=%lx\n",
			(unsigned long long)esr, (unsigned long)pc);
	if (kvm_active) {
		kvm_report_exit(kvm_active, KVM_EXIT_INTERNAL_ERROR);
		return 1;
	}
	f->pc += 4;
	return 0;
}

/* ===================== KVM UAPI prototype ===================== */
static struct miscdevice kvm_misc;
static unsigned long kvm_mmap_size;
static int kvm_mode;


static int kvm_vcpu_mmap(struct file *f, struct vm_area_struct *vma)
{
	struct kvm_vcpu *vcpu = f->private_data;

	if (vma->vm_pgoff || (vma->vm_end - vma->vm_start) != PAGE_SIZE)
		return -EINVAL;
	vm_flags_set(vma, VM_DONTEXPAND | VM_DONTDUMP);
	return remap_vmalloc_range(vma, vcpu->run, 0);
}

static int kvm_guest_setup_and_run(struct kvm_vcpu *vcpu);

/* sysreg IDs QEMU probes (KVM_REG_ARM64 | KVM_REG_SIZE_U64 | |SYSREG|sid) */
struct probe_reg { const char *name; u64 id; };
static const struct probe_reg probe_regs[] = {
	{ "MIDR_EL1", 0x603000000013c000ULL },
	{ "MPIDR_EL1", 0x603000000013c005ULL },
	{ "ID_AA64PFR0_EL1", 0x603000000013c020ULL },
	{ "ID_AA64PFR1_EL1", 0x603000000013c021ULL },
	{ "ID_AA64ZFR0_EL1", 0x603000000013c024ULL },
	{ "ID_AA64SMFR0_EL1", 0x603000000013c025ULL },
	{ "ID_AA64DFR0_EL1", 0x603000000013c028ULL },
	{ "ID_AA64DFR1_EL1", 0x603000000013c029ULL },
	{ "ID_AA64ISAR0_EL1", 0x603000000013c030ULL },
	{ "ID_AA64ISAR1_EL1", 0x603000000013c031ULL },
	{ "ID_AA64ISAR2_EL1", 0x603000000013c032ULL },
	{ "ID_AA64MMFR0_EL1", 0x603000000013c038ULL },
	{ "ID_AA64MMFR1_EL1", 0x603000000013c039ULL },
	{ "ID_AA64MMFR2_EL1", 0x603000000013c03aULL },
	{ "CTR_EL0", 0x603000000013d801ULL },
	{ "DCZID_EL0", 0x603000000013d807ULL },
	{ "CNTFRQ_EL0", 0x603000000013df00ULL },
	{ "CNTPCT_EL0", 0x603000000013df01ULL },
	{ "CNTVCT_EL0", 0x603000000013df02ULL },
	{ "CNTKCTL_EL1", 0x603000000013c708ULL },
	{ "CNTV_CTL_EL0", 0x603000000013df19ULL },
	{ "CNTV_CVAL_EL0", 0x603000000013df1aULL },
	{ "CNTV_TVAL_EL0", 0x603000000013df18ULL },
	{ "CNTP_CTL_EL0", 0x603000000013df11ULL },
	{ "CNTP_CVAL_EL0", 0x603000000013df12ULL },
	{ "CNTP_TVAL_EL0", 0x603000000013df10ULL },
	{ "SCTLR_EL1", 0x603000000013c080ULL },
	{ "CPACR_EL1", 0x603000000013c082ULL },
	{ "TTBR0_EL1", 0x603000000013c100ULL },
	{ "TTBR1_EL1", 0x603000000013c101ULL },
	{ "TCR_EL1", 0x603000000013c102ULL },
	{ "MAIR_EL1", 0x603000000013c510ULL },
	{ "VBAR_EL1", 0x603000000013c600ULL },
	{ "TPIDR_EL0", 0x603000000013de82ULL },
	{ "TPIDRRO_EL0", 0x603000000013de83ULL },
	{ "TPIDR_EL1", 0x603000000013c684ULL },
	{ "SP_EL0", 0x603000000013c208ULL },
	{ "ELR_EL1", 0x603000000013c201ULL },
	{ "SPSR_EL1", 0x603000000013c200ULL },
	{ "ESR_EL1", 0x603000000013c290ULL },
	{ "FAR_EL1", 0x603000000013c300ULL },
	{ "CONTEXTIDR_EL1", 0x603000000013c681ULL },
	{ "CSSELR_EL1", 0x603000000013c000ULL },
	{ "PAR_EL1", 0x603000000013c3a0ULL },
	{ "AFSR0_EL1", 0x603000000013c288ULL },
	{ "AFSR1_EL1", 0x603000000013c289ULL },
	{ "AMAIR_EL1", 0x603000000013c518ULL },
	{ "MDSCR_EL1", 0x6030000000128012ULL },
	{ "ICC_PMR_EL1", 0x603000000013c230ULL },
	{ "ICC_IAR1_EL1", 0x603000000013c660ULL },
	{ "ICC_EOIR1_EL1", 0x603000000013c661ULL },
	{ "ICC_CTLR_EL1", 0x603000000013c664ULL },
	{ "ICC_SRE_EL1", 0x603000000013c665ULL },
	{ "ICC_IGRPEN1_EL1", 0x603000000013c667ULL },
	{ "OSLAR_EL1", 0x6030000000128084ULL },
	{ "OSDLR_EL1", 0x603000000012809cULL },
};

static long kvm_vcpu_ioctl(struct file *f, unsigned int cmd, unsigned long arg)
{
	struct kvm_vcpu *vcpu = f->private_data;
	void __user *ptr = (void __user *)arg;

	if (!capable(CAP_SYS_ADMIN))
		return -EPERM;
	switch (cmd) {
	case KVM_ARM_VCPU_INIT: {
		struct kvm_vcpu_init init;

		if (copy_from_user(&init, ptr, sizeof init))
			return -EFAULT;
		if (init.target != KVM_ARM_TARGET_GENERIC_V8)
			return -EINVAL;
		vcpu->inited = true;
		vcpu->finished = false;
		vcpu->mmio_resolved = false;
		vcpu->pstate = 0x3c0;
		return 0;
	}
	case KVM_SET_ONE_REG:
	case KVM_GET_ONE_REG: {
		struct kvm_one_reg reg;
		u64 val = 0;
		unsigned long idx;
		bool rw = cmd == KVM_GET_ONE_REG;

		if (copy_from_user(&reg, ptr, sizeof reg))
			return -EFAULT;
		pr_info("[el1kvm] one_reg %s id=%llx addr=%llx\n", rw ? "get" : "set", (unsigned long long)reg.id, (unsigned long long)reg.addr);
		if ((reg.id & KVM_REG_ARM_COPROC_MASK) == KVM_REG_ARM_CORE) {
			unsigned long off = (reg.id & 0xffff) * 4; /* byte offset in kvm_regs */
			u64 *src = NULL, val = 0;

			if (off < 31 * 8) {
				if (rw) val = vcpu->x[off / 8];
				else { if (copy_from_user(&val, (void __user *)reg.addr, sizeof val)) return -EFAULT; vcpu->x[off / 8] = val; }
				src = &val;
			} else if (off == 248) { /* regs.sp */
				if (rw) val = vcpu->x[31] /* sp */; else { if (copy_from_user(&val, (void __user *)reg.addr, sizeof val)) return -EFAULT; vcpu->x[31] = val; }
			} else if (off == 256) { /* regs.pc */
				if (rw) val = vcpu->pc; else { if (copy_from_user(&val, (void __user *)reg.addr, sizeof val)) return -EFAULT; vcpu->pc = val; }
			} else if (off == 264) { /* regs.pstate */
				if (rw) val = vcpu->pstate; else { if (copy_from_user(&val, (void __user *)reg.addr, sizeof val)) return -EFAULT; vcpu->pstate = val; }
			} else if (off == 272) { /* sp_el1 */
				if (rw) val = vcpu->sp_el1; else { if (copy_from_user(&val, (void __user *)reg.addr, sizeof val)) return -EFAULT; vcpu->sp_el1 = val; }
			} else if (off == 280) { /* elr_el1 */
				if (rw) val = vcpu->elr_el1; else { if (copy_from_user(&val, (void __user *)reg.addr, sizeof val)) return -EFAULT; vcpu->elr_el1 = val; }
			} else if (off >= 288 && off < 288 + 5 * 8) { /* spsr[0..4] */
				if (rw) val = vcpu->spsr; else { if (copy_from_user(&val, (void __user *)reg.addr, sizeof val)) return -EFAULT; vcpu->spsr = val; }
			} else if (off >= 328) {
				/* fp_regs: user_fpsimd_state 32*16 + 8 = 520 bytes */
				if (rw) val = 0; else { if (copy_from_user(&val, (void __user *)reg.addr, sizeof val)) return -EFAULT; }
			} else {
				pr_info("[el1kvm] core reg bad off=%lu id=%llx\n", off, (unsigned long long)reg.id);
				return -EINVAL;
			}
			if (rw) {
				if (copy_to_user((void __user *)reg.addr, &val, sizeof val))
					return -EFAULT;
			}
			return 0;
		}
		if ((reg.id & KVM_REG_ARM_COPROC_MASK) == KVM_REG_ARM64_SYSREG) {
			u32 op0 = (reg.id & KVM_REG_ARM64_SYSREG_OP0_MASK) >> KVM_REG_ARM64_SYSREG_OP0_SHIFT;
			u32 op1 = (reg.id & KVM_REG_ARM64_SYSREG_OP1_MASK) >> KVM_REG_ARM64_SYSREG_OP1_SHIFT;
			u32 crn = (reg.id & KVM_REG_ARM64_SYSREG_CRN_MASK) >> KVM_REG_ARM64_SYSREG_CRN_SHIFT;
			u32 crm = (reg.id & KVM_REG_ARM64_SYSREG_CRM_MASK) >> KVM_REG_ARM64_SYSREG_CRM_SHIFT;
			u32 op2 = (reg.id & KVM_REG_ARM64_SYSREG_OP2_MASK) >> KVM_REG_ARM64_SYSREG_OP2_SHIFT;
			u32 sid = (op0 << 14) | (op1 << 11) | (crn << 7) | (crm << 3) | op2;
			int i;
			for (i = 0; i < (int)ARRAY_SIZE(sh_tab); i++) {
				u64 *slot;

				if (sh_tab[i].sid != sid)
					continue;
				slot = (u64 *)((u8 *)&led + sh_tab[i].off);
				if (rw) {
					if (copy_to_user((void __user *)reg.addr, slot, sizeof *slot))
						return -EFAULT;
				} else {
					if (copy_from_user(slot, (void __user *)reg.addr, sizeof *slot))
						return -EFAULT;
				}
				return 0;
			}
			/* read-only ID / identification registers for QEMU's
			 * host feature probe: return a minimal generic v8 profile */
			if (rw) {
				u64 v = 0;

				switch (sid) {
				case 0xc000: /* MIDR_EL1 */
					v = 0x410fd083; break;
				case 0xc005: /* MPIDR_EL1 */
					v = 0x80000000; break;
				case 0xc020: /* ID_AA64PFR0_EL1 */
					v = 0x00110011; break;
				case 0xc021: /* ID_AA64PFR1_EL1 */
					v = 0; break;
				case 0xc030: /* ID_AA64ISAR0_EL1 */
					v = 0; break;
				case 0xc031: /* ID_AA64ISAR1_EL1 */
					v = 0; break;
				case 0xc038: /* ID_AA64MMFR0_EL1 */
					v = 0x0000000000000002; break;
				case 0xc039: /* ID_AA64MMFR1_EL1 */
					v = 0; break;
				case 0xc028: /* ID_AA64DFR0_EL1 */
					v = 0x0000000000000006; break; /* 6 breakpoints, 4 watchpoints */
				case 0xc029: /* ID_AA64DFR1_EL1 */
					v = 0; break;
				case 0xc024: /* ID_AA64ZFR0_EL1 */
					v = 0; break;
				case 0xc025: /* ID_AA64SMFR0_EL1 */
					v = 0; break;
				case 0xd801: /* CTR_EL0 */
					v = 0x84448004; break;
				case 0xd807: /* DCZID_EL0 */
					v = 0x4; break;
				case 0xdf00: /* CNTFRQ_EL0 */
					v = 24000000; break;
				case 0xdf01: /* CNTPCT_EL0 */
					v = 0; break;
				case 0xdf02: /* CNTVCT_EL0 */
					v = 0; break;
				default:
					if (crn == 0) /* ID_AA64* family */
						v = 0;
					else {
						pr_info("[el1kvm] sysreg miss sid=%x\n", sid);
						return -EINVAL;
					}
				}
				if (copy_to_user((void __user *)reg.addr, &v, sizeof v))
					return -EFAULT;
				return 0;
			}

			if (rw) {
				u64 v = 0;

				pr_info("[el1kvm] sysreg zero sid=%x id=%llx\n", sid, (unsigned long long)reg.id);
				if (copy_to_user((void __user *)reg.addr, &v, sizeof v))
					return -EFAULT;
				return 0;
			}
			return 0; /* ignore writes to unknown regs */
		}
		/* KVM_REG_ARM_FW_REG(r): pseudo-register for firmware/PSCI */
		if ((reg.id & KVM_REG_ARM_COPROC_MASK) == KVM_REG_ARM_FW) {
			u64 v = 0;
			u32 r = reg.id & 0xffff;

			if (rw) {
				if (r == 0) v = 0x00010000; /* PSCI_VERSION 1.0 */
				else if (r == 1) v = 0; /* SMCCC workaround 1 */
				if (copy_to_user((void __user *)reg.addr, &v, sizeof v))
					return -EFAULT;
			}
			return 0;
		}
		pr_info("[el1kvm] unknown reg id=%llx\n", (unsigned long long)reg.id);
		if (rw) {
			u64 v = 0;

			if (copy_to_user((void __user *)reg.addr, &v, sizeof v))
				return -EFAULT;
		}
		return 0;
	}
	case KVM_GET_REG_LIST: {
		struct kvm_reg_list list;
		unsigned n_core = 37; /* x0-x30, sp, pc, pstate, sp_el1, elr, spsr[0] */
		unsigned n_all = n_core + ARRAY_SIZE(probe_regs);
		unsigned i;
		u64 *arr;

		if (copy_from_user(&list, ptr, sizeof list))
			return -EFAULT;
		if (list.n < n_all) {
			list.n = n_all;
			if (copy_to_user(ptr, &list, sizeof list))
				return -EFAULT;
			return -E2BIG;
		}
		arr = kcalloc(n_all, sizeof *arr, GFP_KERNEL);
		if (!arr)
			return -ENOMEM;
		for (i = 0; i < 31; i++)
			arr[i] = KVM_REG_ARM64 | KVM_REG_SIZE_U64 | KVM_REG_ARM_CORE |
				 KVM_REG_ARM_CORE_REG(regs.regs[i]);
		arr[31] = KVM_REG_ARM64 | KVM_REG_SIZE_U64 | KVM_REG_ARM_CORE | KVM_REG_ARM_CORE_REG(regs.sp);
		arr[32] = KVM_REG_ARM64 | KVM_REG_SIZE_U64 | KVM_REG_ARM_CORE | KVM_REG_ARM_CORE_REG(regs.pc);
		arr[33] = KVM_REG_ARM64 | KVM_REG_SIZE_U64 | KVM_REG_ARM_CORE | KVM_REG_ARM_CORE_REG(regs.pstate);
		arr[34] = KVM_REG_ARM64 | KVM_REG_SIZE_U64 | KVM_REG_ARM_CORE | KVM_REG_ARM_CORE_REG(sp_el1);
		arr[35] = KVM_REG_ARM64 | KVM_REG_SIZE_U64 | KVM_REG_ARM_CORE | KVM_REG_ARM_CORE_REG(elr_el1);
		arr[36] = KVM_REG_ARM64 | KVM_REG_SIZE_U64 | KVM_REG_ARM_CORE | KVM_REG_ARM_CORE_REG(spsr[0]);
		for (i = 0; i < ARRAY_SIZE(probe_regs); i++)
			arr[n_core + i] = probe_regs[i].id;
		list.n = n_all;
		if (copy_to_user(ptr, &list, sizeof list) ||
		    copy_to_user((void __user *)((u8 *)ptr + sizeof(list)), arr,
				 n_all * sizeof *arr)) {
			kfree(arr);
			return -EFAULT;
		}
		kfree(arr);
		return 0;
	}
	case KVM_SET_DEVICE_ATTR:
	case KVM_GET_DEVICE_ATTR:
		return 0;
	case KVM_RUN:
		return kvm_guest_setup_and_run(vcpu);
	default:
		pr_info("[el1kvm] vcpu unknown cmd=%x arg=%lx\n", cmd, arg);
		return -ENOTTY;
	}
}

static const struct file_operations kvm_vcpu_fops = {
	.owner = THIS_MODULE,
	.unlocked_ioctl = kvm_vcpu_ioctl,
	.mmap = kvm_vcpu_mmap,
	.llseek = noop_llseek,
};

static long kvm_vm_ioctl(struct file *f, unsigned int cmd, unsigned long arg)
{
	struct kvm_vm *vm = f->private_data;
	void __user *ptr = (void __user *)arg;

	switch (cmd) {
	case KVM_CREATE_VCPU: {
		struct kvm_vcpu *vcpu;
		int fd;

		if (arg != 0)
			return -EINVAL;
		vcpu = kzalloc(sizeof *vcpu, GFP_KERNEL);
		if (!vcpu)
			return -ENOMEM;
		vcpu->run = vmalloc_user(kvm_mmap_size);
		if (!vcpu->run) {
			kfree(vcpu);
			return -ENOMEM;
		}
		fd = anon_inode_getfd("kvm-vcpu", &kvm_vcpu_fops, vcpu, O_RDWR | O_CLOEXEC);
		if (fd < 0) {
			vfree(vcpu->run);
			kfree(vcpu);
		}
		return fd;
	}
	case KVM_SET_USER_MEMORY_REGION: {
		struct kvm_userspace_memory_region mem;

		if (copy_from_user(&mem, ptr, sizeof mem))
			return -EFAULT;
		mutex_lock(&vm->lock);
		vm->guest_phys_addr = mem.guest_phys_addr;
		vm->memory_size = mem.memory_size;
		mutex_unlock(&vm->lock);
		return 0;
	}
	case KVM_CHECK_EXTENSION:
		switch (arg) {
		case KVM_CAP_ARM_PSCI_0_2:
		case KVM_CAP_ARM_PMU_V3:
		case KVM_CAP_ARM_VM_IPA_SIZE:
			return arg == KVM_CAP_ARM_VM_IPA_SIZE ? 40 : 1;
		default:
			return 0;
		}
	case KVM_ARM_PREFERRED_TARGET: {
		struct kvm_vcpu_init init = { .target = KVM_ARM_TARGET_GENERIC_V8 };

		init.features[0] = 1 << KVM_ARM_VCPU_PSCI_0_2;
		if (copy_to_user(ptr, &init, sizeof init))
			return -EFAULT;
		return 0;
	}
	default:
		pr_info("[el1kvm] vm unknown cmd=%x arg=%lx\n", cmd, arg);
		return -ENOTTY;
	}
}

static const struct file_operations kvm_vm_fops = {
	.owner = THIS_MODULE,
	.unlocked_ioctl = kvm_vm_ioctl,
	.llseek = noop_llseek,
};

static long kvm_dev_ioctl(struct file *f, unsigned int cmd, unsigned long arg)
{
	switch (cmd) {
	case KVM_GET_API_VERSION:
		return KVM_API_VERSION;
	case KVM_GET_VCPU_MMAP_SIZE:
		return kvm_mmap_size;
	case KVM_CHECK_EXTENSION:
		switch (arg) {
		case KVM_CAP_USER_MEMORY:
		case KVM_CAP_ARM_USER_IRQ:
		case KVM_CAP_ONE_REG:
		case KVM_CAP_IMMEDIATE_EXIT:
		case KVM_CAP_INTERNAL_ERROR_DATA:
		case KVM_CAP_DESTROY_MEMORY_REGION_WORKS:
		case KVM_CAP_JOIN_MEMORY_REGIONS_WORKS:
		case KVM_CAP_IOEVENTFD:
		case KVM_CAP_IOEVENTFD_ANY_LENGTH:
		case KVM_CAP_DEVICE_CTRL:
		case KVM_CAP_ARM_IRQ_LINE_LAYOUT_2:
		case KVM_CAP_ARM_SET_DEVICE_ADDR:
			return 1;
		default:
			return 0;
		}
	case KVM_CREATE_VM: {
		struct kvm_vm *vm;
		int fd;

		if (!capable(CAP_SYS_ADMIN))
			return -EPERM;
		vm = kzalloc(sizeof *vm, GFP_KERNEL);
		if (!vm)
			return -ENOMEM;
		mutex_init(&vm->lock);
		fd = anon_inode_getfd("kvm-vm", &kvm_vm_fops, vm, O_RDWR | O_CLOEXEC);
		if (fd < 0)
			kfree(vm);
		return fd;
	}
	default:
		pr_info("[el1kvm] dev unknown cmd=%x arg=%lx\n", cmd, arg);
		return -ENOTTY;
	}
}

static const struct file_operations kvm_dev_fops = {
	.owner = THIS_MODULE,
	.unlocked_ioctl = kvm_dev_ioctl,
	.llseek = noop_llseek,
};



extern unsigned long sh_vectors[];
extern long sh_call_asm3(void *fn, void *ledger, void *data);

static int kvm_guest_setup_and_run(struct kvm_vcpu *vcpu)
{
	unsigned long flags, vbar_before;
	u64 r;
	struct kvm_run *run = vcpu->run;

	run->exit_reason = 0;
	led.mmio_reads = 0;
	led.mmio_writes = 0;
	led.tpidr_el1 = 5;
	led.daif = 0x3c0;
	led.vbar = 0;
	kvm_active = vcpu;
	local_irq_save(flags);
	vbar_before = read_sysreg_s(SYS_VBAR_EL1);
	write_sysreg_s((unsigned long)sh_vectors, SYS_VBAR_EL1);
	isb();
	r = sh_call_asm3((void *)gva, &led, (void *)(gra + 0x1000));
	write_sysreg_s(vbar_before, SYS_VBAR_EL1);
	isb();
	local_irq_restore(flags);
	kvm_active = NULL;
	if (!run->exit_reason) {
		run->exit_reason = KVM_EXIT_SYSTEM_EVENT;
		run->system_event.type = KVM_SYSTEM_EVENT_SHUTDOWN;
		}
	(void)r;
	return 0;
}


static void add_page(unsigned long va, void *ram_page)
{
	struct sh_page *pg;

	if (npages >= ARRAY_SIZE(pages))
		return;
	pg = &pages[npages++];
	memset(pg, 0, sizeof *pg);
	pg->va = va;
	pg->pa = page_to_phys(virt_to_page(ram_page));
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

static int setup_guest(void)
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

	return 0;
}

static int __init el1kvm_init(void)
{
	int rc = setup_guest();
	if (rc) return rc;
	kvm_mmap_size = PAGE_SIZE;
	kvm_misc.minor = MISC_DYNAMIC_MINOR;
	kvm_misc.name = "kvm";
	kvm_misc.fops = &kvm_dev_fops;
	kvm_misc.mode = 0600;
	rc = misc_register(&kvm_misc);
	if (rc) return rc;
	pr_info("[el1kvm] /dev/kvm registered api=%d\n", KVM_API_VERSION);
	return 0;
}

static void __exit el1kvm_exit(void)
{
	unsigned i;

	misc_deregister(&kvm_misc);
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
module_init(el1kvm_init);
module_exit(el1kvm_exit);
MODULE_LICENSE("GPL");
