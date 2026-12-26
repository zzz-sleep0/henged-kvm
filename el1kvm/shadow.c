// SPDX-License-Identifier: GPL-2.0
/* Sparse-Henge EL1 experiment. Both guest windows use private 48-bit roots.
 * The VM mutex serializes all mapping changes, and the root is detached and
 * locally invalidated before any C handler runs. Never change init_mm or a
 * QEMU PTE. No guest RAM frame is ever executable in the window.
 */
#include <linux/mm.h>
#include <linux/sched.h>
#include <linux/slab.h>
#include <linux/vmalloc.h>
#include <asm/cacheflush.h>
#include <asm/pgtable-hwdef.h>
#include <asm/pgtable-prot.h>
#include "el1.h"
#include "gki.h"

#define SH_ALLOC (GFP_KERNEL_ACCOUNT | __GFP_ZERO)
#define SH_ADDR  0x0000fffffffff000ULL
#define SH_ATTR  (PTE_TYPE_PAGE | PTE_AF | PTE_SHARED | PTE_NG | PTE_ATTRINDX(MT_NORMAL))
#define SH_DATA  (SH_ATTR | PTE_PXN | PTE_UXN)
#define SH_CODE  (SH_ATTR | PTE_RDONLY | PTE_UXN)

/* Originals survive installation. A marker is always decoded from the
 * immutable snapshot, never from memory concurrently writable by a VMM. */
struct sh_frame {
	struct page *ram;
	u32 *original, *clone;
	struct hlist_head aliases;
	struct hlist_node executable;
	bool dirty, lower, native_zva;
};

/* Only executable copies and writable aliases need reverse mappings.
 * Read-only data views point directly at the pinned RAM and can coexist
 * with either. With a clone present every binding is executable, otherwise
 * every binding is writable. Only the VM mutex holder edits these lists. */
struct sh_binding {
	struct hlist_node link;
	struct sh_frame *frame;
	struct sh_view *view;
	u64 *pte;
	unsigned long vpn;
	bool readable; /* same-view SH_LOAD resolved to this exact execution frame */
};

static void sh_unbind(struct sh_view *v, unsigned long vpn)
{
	struct sh_binding *b = xa_erase(&v->bindings, vpn);

	if (b) {
		*b->pte = 0;
		hlist_del(&b->link);
		if (b->frame->clone && hlist_empty(&b->frame->aliases))
			hlist_del_init(&b->frame->executable);
		kfree(b);
	}
}

/* No sleeping or waiting for the remote task under window_lock. The
 * first request sends the IPI. Further requests share the same exit. */
static void sh_request_exit(struct sh_runner *r, unsigned int reason)
{
	unsigned int old = r->requests;

	if (!r->task)
		return;
	smp_store_release(&r->requests, old | reason);
	if (!old)
		kick_process(r->task);
}

void sh_el1_kick(struct sh_el1 *e, unsigned int id)
{
	unsigned long flags;

	raw_spin_lock_irqsave(&e->window_lock, flags);
	sh_request_exit(&e->runners[id], SH_REQ_IRQ);
	raw_spin_unlock_irqrestore(&e->window_lock, flags);
}

/* Either the VM mutex or a stale notifier blocks new entries. A running
 * vCPU drops its active reference before reacquiring the VM mutex. */
void sh_el1_drain(struct sh_el1 *e)
{
	unsigned long flags;
	unsigned int i;
#ifdef SH_TIMING
	u64 start;
#endif

	if (!e || !smp_load_acquire(&e->active))
		return;
#ifdef SH_TIMING
	start = ktime_get_ns();
#endif
	raw_spin_lock_irqsave(&e->window_lock, flags);
	for (i = 0; i < SH_MAX_VCPUS; ++i)
		sh_request_exit(&e->runners[i], SH_REQ_DRAIN);
	raw_spin_unlock_irqrestore(&e->window_lock, flags);
	wait_event(e->idle, !smp_load_acquire(&e->active));
#ifdef SH_TIMING
	atomic64_add(ktime_get_ns() - start, &e->drain_ns);
	atomic64_inc(&e->drains);
#endif
}

/* Snapshot bounded by the number of roots, independent of guest RAM size.
 * Only completed allocations count. The original snapshot and its executable
 * copy each occupy one page. Neither is the pinned page owned by the VMM. */
void sh_el1_snapshot(struct sh_el1 *e, struct sh_vm_stats *out)
{
	unsigned int cpu, i;
	unsigned long flags;

	if (!e)
		return;
	raw_spin_lock_irqsave(&e->window_lock, flags);
	out->el1_notifier_calls = e->notifier_calls;
	out->el1_notifier_hits = e->notifier_hits;
	out->el1_notifier_stale = e->notifier_stale;
	out->el1_notifier_clear = e->notifier_clear;
	out->el1_notifier_unmap = e->notifier_unmap;
	out->el1_notifier_protect = e->notifier_protect;
	raw_spin_unlock_irqrestore(&e->window_lock, flags);
	out->el1_pin_stale = e->pin_stale;
	out->el1_pin_retries = e->pin_retries;
	out->el1_pinned_pages = e->pins;
	out->el1_ghost_pages = 2 * e->clones;
	out->el1_pt_pages = 0;
	for (cpu = 0; cpu < SH_MAX_VCPUS; ++cpu) {
		const struct sh_window *w = e->windows[cpu];

		if (w)
			for (i = 0; i < SH_VIEWS; ++i)
				out->el1_pt_pages += w->views[i].tables;
	}
#ifdef SH_TIMING
	out->el1_drains = atomic64_read(&e->drains);
	out->el1_drain_ns = atomic64_read(&e->drain_ns);
#endif
}

static void sh_revoke_aliases(struct sh_el1 *e, struct sh_frame *f)
{
	struct sh_binding *b;
	struct hlist_node *next;

	if (hlist_empty(&f->aliases))
		return;
	sh_el1_drain(e);
	hlist_for_each_entry_safe(b, next, &f->aliases, link)
		sh_unbind(b->view, b->vpn);
}

/* The VM mutex prevents new writable bindings. A dirty bit is set on
 * installation, before the first native store. Drain before removing the
 * first live writable PTE, then revoke all views of its backing page,
 * including those reached through a second GFN. Keep executable clones,
 * read-only PTEs and the host page's independent dirty state intact. */
void sh_el1_reprotect(struct sh_el1 *e, unsigned long first, u64 bits)
{
	unsigned long index;
	struct sh_frame *f;

	if (!e || !bits)
		return;
	/* INITIALLY_SET can describe an almost entirely unpopulated slot. */
	xa_for_each_range(&e->frames, index, f, first + __ffs64(bits), first + __fls(bits)) {
		if ((bits & BIT_ULL(index - first)) && !f->clone)
			sh_revoke_aliases(e, f);
	}
}

static int sh_bind(struct sh_el1 *e, struct sh_view *v, struct sh_frame *f, u64 va, u64 *pte)
{
#ifdef SH_TIMING
	u64 start = ktime_get_ns();
#endif
	struct sh_binding *b = kmalloc(sizeof(*b), GFP_KERNEL_ACCOUNT);
	int ret;

	if (!b)
		return -ENOMEM;
	b->frame = f;
	b->view = v;
	b->pte = pte;
	b->vpn = va >> PAGE_SHIFT;
	b->readable = false;
	sh_unbind(v, b->vpn);
	ret = xa_insert(&v->bindings, b->vpn, b, GFP_KERNEL_ACCOUNT);
	if (ret) {
		kfree(b);
		return ret;
	}
	if (f->clone && hlist_empty(&f->aliases))
		hlist_add_head(&f->executable, &e->executable);
	hlist_add_head(&b->link, &f->aliases);
#ifdef SH_TIMING
	v->owner->cpu->stats.el1_bind_ns += ktime_get_ns() - start;
#endif
	return 0;
}

static u64 *sh_leaf(struct sh_view *v, u64 va)
{
	u64 *table = va >= SH_UPPER_BASE ? v->upper : v->root;
	int shift;

	if (va >= SH_UPPER_BASE)
		v->high = true;
	for (shift = SH_VA_BITS - 9; shift >= 21; shift -= 9) {
		u64 *desc = table + ((va >> shift) & 511);

		if (!*desc) {
			unsigned long page = __get_free_page(SH_ALLOC);

			if (!page)
				return NULL;
			*desc = virt_to_phys((void *)page) | 3;
			v->tables++;
		}
		table = phys_to_virt(*desc & SH_ADDR);
	}
	return table + ((va >> 12) & 511);
}

/* All affected views are detached. Revoke a VA regardless of its ASID and
 * intersect the empty ranges so a vector shortcut can never skip a
 * translation in an inactive view. Do not allocate a missing table. */
static unsigned int sh_unmap_view(struct sh_view *v, u64 va, unsigned int first,
				  unsigned int end)
{
	u64 *table = va >= SH_UPPER_BASE ? v->upper : v->root;
	int shift;

	for (shift = SH_VA_BITS - 9; shift >= 21; shift -= 9) {
		u64 desc = table[(va >> shift) & 511];

		if (!desc)
			return end;
		table = phys_to_virt(desc & SH_ADDR);
	}
	if (table[first]) {
		table[first] = 0;
		sh_unbind(v, va >> PAGE_SHIFT);
	}
	while (++first < end && !table[first])
		;
	return first;
}

void sh_shadow_unmap(const struct sh_vm *vm, struct sh_cpu *cpu, u64 operand, bool broadcast)
{
	struct sh_el1 *e = vm->el1;
	u64 vpn = operand & GENMASK_ULL(SH_TLBI_VPN_BITS - 1, 0);
	u64 va = (u64)sign_extend64(vpn, SH_TLBI_VPN_BITS - 1) << PAGE_SHIFT;
	unsigned int first = vpn & 511, i, id;
	/* Only a single-vCPU VM uses an empty-range hint in the gate. */
	unsigned int end = vm->nr_vcpus == 1 ? 512 : first + 1;

	if (!sh_guest_va(va))
		return;
	if (broadcast && vm->nr_vcpus > 1)
		sh_el1_drain(e);
	for (id = 0; id < SH_MAX_VCPUS; id++) {
		struct sh_window *w = e->windows[id];

		if (!w || (!broadcast && id != cpu->id))
			continue;
		for (i = 0; i < SH_VIEWS; ++i)
			if (w->views[i].valid)
				end = sh_unmap_view(&w->views[i], va, first, end);
		/* Another vCPU could fill this range during a vector shortcut. */
		if (vm->nr_vcpus == 1) {
			w->literals->tlbi_first = vpn;
			w->literals->tlbi_end = vpn + (end - first);
			w->entry_hint = BIT_ULL(SH_TLBI_VALID);
		}
	}
}

/* Recurse only through table descriptors, never through leaf PTEs.
 * Keep the gate's L1 slot and its parent, not the whole first 512 GiB. */
static void sh_zap_level(struct sh_view *v, u64 *table, unsigned int shift, bool keep_gate)
{
	unsigned int i;

	for (i = 0; i < 512; i++) {
		bool keep = keep_gate && i == ((SH_GATE_VA >> shift) & 511);
		u64 *child;

		if (!table[i] || (keep && shift == 30))
			continue;
		child = phys_to_virt(table[i] & SH_ADDR);
		if (shift > 21)
			sh_zap_level(v, child, shift - 9, keep);
		if (!keep) {
			table[i] = 0;
			free_page((unsigned long)child);
			v->tables--;
		}
	}
}

static void sh_drop_clone(struct sh_el1 *e, struct sh_frame *f)
{
	if (f->clone && f->original)
		e->clones--;
	free_page((unsigned long)f->clone);
	free_page((unsigned long)f->original);
	f->clone = NULL;
	f->original = NULL;
}

static void sh_clear_view(struct sh_window *w, struct sh_view *v)
{
	struct sh_binding *b;
	unsigned long idx;
#ifdef SH_TIMING
	u64 start;
#endif

	if (!v->valid)
		return;
#ifdef SH_TIMING
	start = ktime_get_ns();
	w->cpu->stats.el1_view_clears++;
#endif
	xa_for_each(&v->bindings, idx, b) {
#ifdef SH_TIMING
		w->cpu->stats.el1_view_unbinds++;
#endif
		sh_unbind(v, idx);
		cond_resched();
	}
	xa_destroy(&v->bindings);
	sh_zap_level(v, v->root, SH_VA_BITS - 9, true);
	if (v->high)
		sh_zap_level(v, v->upper, SH_VA_BITS - 9, false);
	v->high = false;
	v->valid = false;
#ifdef SH_TIMING
	w->cpu->stats.el1_view_clear_ns += ktime_get_ns() - start;
#endif
}

/* Only called with this vCPU detached. A software-PAN guest switches
 * back to a common kernel view between short-lived TTBR pairs. Prefer a
 * free slot, then the least recently selected view. Counter wrap affects
 * replacement order only. The lookup key is always the complete pair. */
void sh_select_view(struct sh_window *e, const struct sh_cpu *cpu, bool lower)
{
	struct sh_view *v, *victim = e->views;
	unsigned int i;

	e->entry_hint = 0;
	for (i = 0; i < SH_VIEWS; ++i) {
		v = &e->views[i];
		if (v->valid && v->lower == lower && v->ttbr0 == cpu->sys.ttbr0 &&
		    v->ttbr1 == cpu->sys.ttbr1) {
#ifdef SH_TIMING
			e->cpu->stats.el1_view_hits++;
#endif
			v->last_used = ++e->view_clock;
			e->view = v;
			return;
		}
		if (victim->valid && (!v->valid || v->last_used < victim->last_used))
			victim = v;
	}
	v = victim;
#ifdef SH_TIMING
	e->cpu->stats.el1_view_misses++;
	e->cpu->stats.el1_view_evictions += v->valid;
#endif
	sh_clear_view(e, v);
	v->ttbr0 = cpu->sys.ttbr0;
	v->ttbr1 = cpu->sys.ttbr1;
	v->lower = lower;
	v->last_used = ++e->view_clock;
	v->valid = true;
	e->view = v;
}

/* ID_AA64MMFR0_EL1.ASIDBits advertises eight bits. The ASID is held in
 * bits 55:48 even when the guest sets TCR.AS. A1 selects which TTBR
 * provides it for BOTH halves. TCR changes reset every saved view.
 * Invalidate both privilege levels and all matching TTBR pairs, including
 * any global entries in those views. VA invalidations still cover every
 * ASID. The common handler has already flushed the software walk caches.
 *
 * All selection and unbinding is serialized by the VM mutex. No running
 * peer changes its TTBRs locally. Drain before the first remote active
 * view is touched. Inactive views cannot become active under this lock. */
void sh_shadow_asid(const struct sh_vm *vm, struct sh_cpu *cpu, u64 operand, bool broadcast)
{
	struct sh_el1 *e = vm->el1;
	bool drained = false;
	unsigned int i, id;

	for (id = 0; id < SH_MAX_VCPUS; ++id) {
		struct sh_window *w = e->windows[id];

		if (!w || (!broadcast && id != cpu->id))
			continue;
		for (i = 0; i < SH_VIEWS; ++i) {
			struct sh_view *v = &w->views[i];
			u64 tag = w->cpu->sys.tcr & BIT_ULL(22) ? v->ttbr1 : v->ttbr0;

			if (!v->valid || ((tag ^ operand) & GENMASK_ULL(55, 48)))
				continue;
			if (v == w->view) {
				if (id != cpu->id && !drained) {
					sh_el1_drain(e);
					drained = true;
				}
				w->entry_hint = 0;
				w->view = NULL;
			}
			sh_clear_view(w, v);
		}
	}
}

/* Caller owns the local CPU or has already drained remote entries. */
void sh_el1_reset(struct sh_el1 *e, unsigned int id)
{
	struct sh_window *w = e->windows[id];
	unsigned int i;

	if (!w)
		return;
	sh_flush_tlb(w->cpu);
	w->entry_hint = 0;
	w->view = NULL;
	w->view_clock = 0;
#ifdef SH_TIMING
	w->cpu->stats.el1_view_resets++;
#endif
	for (i = 0; i < SH_VIEWS; ++i)
		sh_clear_view(w, &w->views[i]);
}

void sh_el1_invalidate(struct sh_el1 *e, bool release)
{
	unsigned long idx;
	struct sh_frame *f;
	unsigned int i;

	if (!e)
		return;
	sh_el1_drain(e);
	for (i = 0; i < SH_MAX_VCPUS; i++)
		sh_el1_reset(e, i);
	if (!release)
		return;
	for (i = 0; i < SH_MEMSLOTS; ++i) {
		struct sh_watch *watch = &e->watch[i];

		if (watch->el1) {
			sh_mmu_interval_notifier_remove(&watch->interval);
			watch->el1 = NULL;
		}
	}
	/* Removal has synchronized with callbacks. No stale root can be
	 * reactivated. The physical page cache owns the pins. */
	WRITE_ONCE(e->stale, false);
	xa_destroy(&e->frames);
	xa_for_each(&e->backing, idx, f) {
		xa_erase(&e->backing, idx);
		sh_drop_clone(e, f);
		unpin_user_pages_dirty_lock(&f->ram, 1, f->dirty);
		kfree(f);
		cond_resched();
	}
	xa_destroy(&e->backing);
	e->pins = 0;
}

void sh_el1_remove(struct sh_el1 *e, unsigned int id)
{
	struct sh_window *w = e->windows[id];
	unsigned int i;

	if (!w)
		return;
	for (i = 0; i < SH_VIEWS; ++i) {
		struct sh_view *v = &w->views[i];

		if (v->root)
			sh_zap_level(v, v->root, SH_VA_BITS - 9, false);
		free_page((unsigned long)v->root);
		free_pages((unsigned long)v->empty, 1);
	}
	free_page((unsigned long)w->literals);
	kfree(w);
	e->windows[id] = NULL;
}

void sh_el1_free(struct sh_el1 *e)
{
	unsigned int i;

	if (!e)
		return;
	sh_el1_invalidate(e, true);
	for (i = 0; i < SH_MAX_VCPUS; i++)
		sh_el1_remove(e, i);
	kfree(e);
}

struct sh_el1 *sh_el1_alloc(struct mutex *lock)
{
	struct sh_el1 *e;

	if (PAGE_SIZE != 4096 || VA_BITS != 39 || !IS_ALIGNED((unsigned long)sh_el1_gate, PAGE_SIZE) ||
	    sh_el1_gate_end - sh_el1_gate != PAGE_SIZE)
		return ERR_PTR(-EOPNOTSUPP);
	e = kzalloc(sizeof(*e), GFP_KERNEL_ACCOUNT);
	if (!e)
		return ERR_PTR(-ENOMEM);
	xa_init(&e->frames);
	xa_init(&e->backing);
	INIT_HLIST_HEAD(&e->executable);
	raw_spin_lock_init(&e->window_lock);
	init_waitqueue_head(&e->idle);
	e->lock = lock;
	return e;
}

int sh_el1_add(struct sh_el1 *e, struct sh_cpu *cpu)
{
	struct sh_window *w = kzalloc(sizeof(*w), GFP_KERNEL_ACCOUNT);
	unsigned int i;

	if (!w)
		return -ENOMEM;
	w->cpu = cpu;
	e->windows[cpu->id] = w;
	w->literals = (struct sh_literals *)__get_free_page(SH_ALLOC);
	if (!w->literals)
		goto fail;
	for (i = 0; i < SH_VIEWS; ++i) {
		struct sh_view *v = &w->views[i];
		u64 *gate;

		xa_init(&v->bindings);
#ifdef SH_TIMING
		v->owner = w;
#endif
		v->root = (u64 *)__get_free_page(SH_ALLOC);
		v->empty = (u64 *)__get_free_pages(SH_ALLOC, 1);
		if (!v->root || !v->empty)
			goto fail;
		v->upper = v->empty + PAGE_SIZE / sizeof(*v->empty);
		v->tables = 3;
		gate = sh_leaf(v, SH_GATE_VA);
		if (!gate)
			goto fail;
		*gate = page_to_phys(vmalloc_to_page(sh_el1_gate)) | SH_CODE;
		/* Private EL1 read-only literals sit in the same leaf table. */
		BUILD_BUG_ON((SH_GATE_VA & ((1 << 21) - 1)) != 0);
		gate[1] = virt_to_phys(w->literals) | SH_DATA | PTE_RDONLY;
	}
	return 0;
fail:
	sh_el1_remove(e, cpu->id);
	return -ENOMEM;
}

/* The VM mutex cannot be acquired from a notifier: the vCPU may be
 * faulting in a user page under that mutex. Instead revoke publication,
 * wait for the detached root and defer disposal to the vCPU. The only
 * wait here is for a hardware entry, never for a user memory access. */
static bool sh_revoke(struct mmu_interval_notifier *mn,
		      const struct mmu_notifier_range *range, unsigned long seq)
{
	struct sh_watch *w = container_of(mn, struct sh_watch, interval);
	struct sh_el1 *e = w->el1;
	unsigned long base = mn->interval_tree.start;
	unsigned long first = max(base, range->start), last = min(mn->interval_tree.last, range->end - 1);
	unsigned long index = w->gfn + ((first - base) >> PAGE_SHIFT);
	unsigned long end = w->gfn + ((last - base) >> PAGE_SHIFT);
	unsigned long flags;
	bool busy = false;

	raw_spin_lock_irqsave(&e->window_lock, flags);
	mmu_interval_set_seq(mn, seq);
	e->notifier_calls++;
	if (xa_find(&e->frames, &index, end, XA_PRESENT)) {
		/* Hits may coalesce. Classify the first cause only, even if
		 * a pin collision already requested a reset in this epoch. */
		e->notifier_hits++;
		if (!e->stale) {
			e->notifier_stale++;
			e->notifier_clear += range->event == MMU_NOTIFY_CLEAR;
			e->notifier_unmap += range->event == MMU_NOTIFY_UNMAP;
			e->notifier_protect += range->event == MMU_NOTIFY_PROTECTION_VMA ||
					       range->event == MMU_NOTIFY_PROTECTION_PAGE;
		}
		WRITE_ONCE(e->stale, true);
		busy = e->active;
	}
	raw_spin_unlock_irqrestore(&e->window_lock, flags);
	if (!busy)
		return true;
	if (!mmu_notifier_range_blockable(range))
		return false;
	sh_el1_drain(e);
	return true;
}

static const struct mmu_interval_notifier_ops sh_watch_ops = {
	.invalidate = sh_revoke,
};

static struct sh_frame *sh_pin(const struct sh_vm *vm, unsigned int slot, u64 ipa)
{
	const struct kvm_userspace_memory_region *mem = &vm->slots[slot];
	struct sh_el1 *e = vm->el1;
	struct sh_watch *w = &e->watch[slot];
	unsigned long index = ipa >> PAGE_SHIFT;
	unsigned long hva = mem->userspace_addr + ((ipa & PAGE_MASK) - mem->guest_phys_addr);
	struct sh_frame *f = xa_load(&e->frames, index);
	unsigned int flags = (mem->flags & KVM_MEM_READONLY) ? 0 : FOLL_WRITE;
	unsigned long irqflags, seq, pfn;
	struct page *page;
	bool fresh, retried = false;
	int ret;

	if (f)
		return f;
	if (!w->el1) {
		w->el1 = e;
		w->gfn = mem->guest_phys_addr >> PAGE_SHIFT;
		ret = sh_mmu_interval_notifier_insert(&w->interval, current->mm, mem->userspace_addr,
						   mem->memory_size, &sh_watch_ops);
		if (ret) {
			w->el1 = NULL;
			return ERR_PTR(ret);
		}
	}
retry_pin:
	seq = sh_mmu_interval_read_begin(&w->interval);
	ret = pin_user_pages_fast(hva, 1, flags | FOLL_LONGTERM, &page);
	if (ret != 1)
		return ERR_PTR(ret < 0 ? ret : -EFAULT);
	/* A long-term pin can move its own backing page. If the sequence
	 * already changed before publication, discard just this pin and
	 * retry once. A notification covering an existing frame still sets
	 * stale in sh_revoke(). Keep the locked post-insert check below for
	 * late races, repeated collisions and false negatives here. */
	if (unlikely(!retried && mmu_interval_check_retry(&w->interval, seq) &&
		     !READ_ONCE(e->stale))) {
		unpin_user_page(page);
		e->pin_retries++;
		retried = true;
		goto retry_pin;
	}
	pfn = page_to_pfn(page);
	f = xa_load(&e->backing, pfn);
	fresh = !f;
	if (fresh) {
		f = kzalloc(sizeof(*f), GFP_KERNEL_ACCOUNT);
		if (!f) {
			ret = -ENOMEM;
			goto unpin;
		}
		f->ram = page;
		INIT_HLIST_HEAD(&f->aliases);
		ret = xa_insert(&e->backing, pfn, f, GFP_KERNEL_ACCOUNT);
		if (ret)
			goto free_frame;
	}
	/* This entry is visible to sh_revoke before checking for collisions.
	 * A racing invalidation either sees it or changes the sequence. */
	ret = xa_insert(&e->frames, index, f, GFP_KERNEL_ACCOUNT);
	if (ret) {
		if (!fresh)
			goto unpin;
		xa_erase(&e->backing, pfn);
		goto free_frame;
	}
	if (!fresh)
		unpin_user_page(page);
	else
		e->pins++;
	raw_spin_lock_irqsave(&e->window_lock, irqflags);
	if (mmu_interval_read_retry(&w->interval, seq)) {
		e->pin_stale += !e->stale;
		WRITE_ONCE(e->stale, true);
	}
	raw_spin_unlock_irqrestore(&e->window_lock, irqflags);
	return f;
free_frame:
	kfree(f);
unpin:
	unpin_user_page(page);
	return ERR_PTR(ret);
}

/* A second guest frame can name this backing page without ever having
 * been mapped by a hardware fault. Resolve that alias before a software
 * write, and retire code even if copy_to_user later only partly succeeds. */
int sh_shadow_prepare_write(const struct sh_vm *vm, struct sh_cpu *cpu, unsigned int slot, u64 ipa)
{
	struct sh_frame *f = sh_pin(vm, slot, ipa);

	if (IS_ERR(f))
		return PTR_ERR(f);
	if (unlikely(READ_ONCE(vm->el1->stale)))
		return SH_TRAP;
	if (f->clone) {
		sh_revoke_aliases(vm->el1, f);
		sh_drop_clone(vm->el1, f);
		cpu->stats.el1_code_writes++;
	}
	return 0;
}

/* A VMM can modify a pinned page in place without changing its VMA.
 * Retire the snapshot as a unit, including all VA and GPA aliases. Inactive
 * snapshots are already compared with RAM by sh_install_code on refetch. */
static void sh_check_code(const struct sh_vm *vm, struct sh_cpu *cpu, struct sh_frame *f)
{
	if (f->clone && !hlist_empty(&f->aliases) &&
	    memcmp(f->original, page_address(f->ram), PAGE_SIZE)) {
		sh_revoke_aliases(vm->el1, f);
		sh_drop_clone(vm->el1, f);
		cpu->stats.el1_ic_reloads++;
	}
}

int sh_shadow_ic(const struct sh_vm *vm, struct sh_cpu *cpu, u32 insn)
{
	struct sh_el1 *e = vm->el1;
	struct sh_frame *f;
	u64 va, ipa;
	int slot, ret;

	if (sh_ic_all(insn)) {
		struct hlist_node *next;
#ifdef SH_TIMING
		u64 start = ktime_get_ns();
#endif

		/* Inactive clones are compared on every install. Only live
		 * code needs checking now. Revoking the last alias removes
		 * the current node, so save its successor before comparing. */
		cpu->stats.el1_ic_all++;
		hlist_for_each_entry_safe(f, next, &e->executable, executable) {
			cpu->stats.el1_ic_checks++;
			sh_check_code(vm, cpu, f);
			cond_resched();
		}
#ifdef SH_TIMING
		cpu->stats.el1_ic_all_ns += ktime_get_ns() - start;
#endif
		return SH_ADVANCE;
	}
	va = sh_read_x(cpu, insn & 31);
	ret = sh_resolve(vm, cpu, SH_LOAD, va, &ipa);
	if (ret) {
		if (ret == SH_TRAP)
			cpu->sys.esr |= BIT(8); /* Data Abort, CM */
		return ret;
	}
	slot = sh_slot(vm, ipa & PAGE_MASK, PAGE_SIZE, false);
	if (slot < 0)
		return slot == -ENOENT ? SH_ADVANCE : slot;
	/* Even a never-fetched GPA can alias a page executing elsewhere. */
	f = sh_pin(vm, slot, ipa);
	if (IS_ERR(f))
		return PTR_ERR(f);
	if (unlikely(READ_ONCE(e->stale)))
		return SH_TRAP;
	sh_check_code(vm, cpu, f);
	/* Only a detached vCPU can install a new execution mapping. With no
	 * live code on this physical page, all remaining lines on this VA
	 * page are redundant until the next exit. Never cache a live clone. */
	if (vm->nr_vcpus == 1 && !e->windows[cpu->id]->view->lower && va < SH_VA_LIMIT &&
	    (!f->clone || hlist_empty(&f->aliases)))
		e->windows[cpu->id]->entry_hint = ((va >> PAGE_SHIFT) << (SH_IC_VALID + 1)) | BIT_ULL(SH_IC_VALID);
	return SH_ADVANCE;
}

/* The ARMv8-A system/exception and indirect branch groups never pass
 * through unchecked. This includes ERET, WFx, SP selection and all TLS.
 * CurrentEL deliberately executes on the CPU. Guest-readable DAIF and
 * the other virtual registers live in struct sh_cpu, not a reserved GPR.
 */
static u32 sh_rewrite(const struct sh_frame *f, u32 w)
{
	/* LDTR/STTR use unprivileged permissions even at EL1. Never let
	 * them read an execute copy using the user data permission. */
	if (sh_unprivileged(w))
		return SH_MARKER;
	if ((w & 0xfc000000U) != 0xd4000000U)
		return w;
	/* Stores already revoke all executable aliases, and the
	 * kernel synchronizes every new clone to PoU before installing it.
	 * Never issue a guest DC CVAU against host caches. IC IVAU retains
	 * its own invalidation path for code written by the VMM. */
	if (sh_guest_hint(w) || (!f->lower && sh_dc_maint(w)))
		return 0xd503201fU; /* NOP */
	if (!f->lower && (w & ~31U) == 0xd50b7520U)
		return 0xd4200000U | ((SH_IC_BASE + (w & 31)) << 5);
	if (!f->lower && sh_tlbi_va(w))
		return 0xd4200000U | ((SH_TLBI_BASE + (w & 31)) << 5);
	/* Keep the EL0 CNTKCTL check and all physical reads in timer.c. */
	if (!f->lower && (w & ~31U) == 0xd53be040U)
		return 0xd4200000U | ((SH_CNTVCT_READ + (w & 31)) << 5);
	/* At EL1 DCZID is constant. EL0 reads must derive the current DZP
	 * from the virtual SCTLR.DZE in sh_sysreg(). */
	if (!f->lower && (w & ~31U) == 0xd53b00e0U)
		return 0xd2800000U | (SH_DCZID << 5) | (w & 31);
	/* Guest writes always exit, so these values are constant throughout
	 * an entry. EL0 copies only use the TLS field, refreshed at entry. */
	if (!f->lower && (w & ~31U) == 0xd5381000U)
		return 0xd4200000U | ((SH_SCTLR_READ + (w & 31)) << 5);
	if ((w & ~31U) == (f->lower ? 0xd53bd040U : 0xd538d080U))
		return 0xd4200000U | ((SH_TLS_READ + (w & 31)) << 5);
	if (!f->lower && (w & ~31U) == 0xd5384100U)
		return 0xd4200000U | ((SH_SP_READ + (w & 31)) << 5);
	/* DAIF is always virtual. EL0 must go through the privilege check.
	 * A guest BRK with one of these immediates still becomes SH_MARKER. */
	if (!f->lower && (w & 0xffdfffe0U) == 0xd51b4220U) {
		u32 base = (w & BIT(21)) ? SH_DAIF_READ : SH_DAIF_WRITE;

		return 0xd4200000U | ((base + (w & 31)) << 5);
	}
	if (!f->lower && (w & 0xfffff0dfU) == 0xd50340dfU) {
		u32 imm = ((w >> 8) & 15) | ((w & 32) >> 1);

		return 0xd4200000U | ((SH_DAIF_IMM + imm) << 5);
	}
	/* DC ZVA obeys the private root's normal write permissions. EL0 still
	 * requires the virtual SCTLR.DZE check, even on a matching CPU. */
	if (!f->lower && f->native_zva && (w & ~31U) == 0xd50b7420U)
		return w;
	/* A private BRK carries the source GPR and link bit. Every guest
	 * BRK, including matching immediates, becomes SH_MARKER instead. */
	if ((w & 0xfffffc1fU) == 0xd65f0000U || (w & 0xffdffc1fU) == 0xd61f0000U) {
		u32 base = (w & (1U << 21)) ? SH_BLR_BASE : SH_BR_BASE;

		return 0xd4200000U | (base << 5) | (w & (31U << 5));
	}
	if (w == 0xd503201f || w == 0xd503229f || w == 0xd5033fdf || (w & 0xfffff0dfU) == 0xd503309f ||
	    (w & ~31U) == 0xd5384240 || (w & 0xffdfffe0U) == 0xd51b4200 ||
	    (w & 0xffdfffc0U) == 0xd51b4400 || (w & 0xfffff0ffU) == 0xd503305f)
		return w;
	return SH_MARKER;
}

static int sh_install_code(const struct sh_vm *vm, struct sh_cpu *cpu, struct sh_frame *f,
			   u64 *pte)
{
	struct sh_window *w = vm->el1->windows[cpu->id];
	unsigned int i;
	int ret;

#ifdef SH_TIMING
	u64 start = ktime_get_ns();
#endif
	if (f->clone && (f->lower != w->view->lower || f->native_zva != w->native_zva ||
			 memcmp(f->original, page_address(f->ram), PAGE_SIZE))) {
		sh_revoke_aliases(vm->el1, f);
		sh_drop_clone(vm->el1, f);
	}
	if (!f->clone) {
		/* No writable alias may outlive the snapshot of this frame. */
		sh_revoke_aliases(vm->el1, f);
		f->original = (u32 *)__get_free_page(GFP_KERNEL_ACCOUNT);
		f->clone = (u32 *)__get_free_page(GFP_KERNEL_ACCOUNT);
		if (!f->original || !f->clone) {
			sh_drop_clone(vm->el1, f);
			return -ENOMEM;
		}
		vm->el1->clones++;
		f->lower = w->view->lower;
		f->native_zva = w->native_zva;
		memcpy(f->original, page_address(f->ram), PAGE_SIZE);
		for (i = 0; i < PAGE_SIZE / sizeof(u32); ++i)
			f->clone[i] = sh_rewrite(f, f->original[i]);
		caches_clean_inval_pou((unsigned long)f->clone, (unsigned long)f->clone + PAGE_SIZE);
		cpu->stats.el1_code_pages++;
	} else {
#ifdef SH_TIMING
		cpu->stats.el1_compare_ns += ktime_get_ns() - start;
#endif
		cpu->stats.el1_cache_hits++;
	}
	ret = sh_bind(vm->el1, w->view, f, cpu->core.regs.pc, pte);
	if (ret)
		return ret;
	/* EL1t runs with PAN set. A read-only user-accessible UXN mapping
	 * permits EL1 fetch but faults on privileged data reads. EL0 gets
	 * the inverse: user fetch, no user data access. A data read must
	 * observe the original page even when firmware relocates itself. */
	*pte = virt_to_phys(f->clone) | SH_ATTR | PTE_RDONLY |
		(w->view->lower ? PTE_PXN : PTE_USER | PTE_UXN);
	if (cpu->sys.sctlr & 1) {
		if (!cpu->stats.el1_mmu_fetches)
			pr_info("el1kvm: first MMU fetch PC=%#llx\n", cpu->core.regs.pc);
		cpu->stats.el1_mmu_fetches++;
	}
	cpu->vector_pending = false;
	return SH_TRAP; /* retry the faulting fetch */
}

int sh_shadow_word(const struct sh_vm *vm, struct sh_cpu *cpu, u32 *insn)
{
	u64 va = cpu->core.regs.pc;
	/* Decode exactly the snapshot that trapped, even if a guest page
	 * table changed between the fetch and the exception. */
	struct sh_binding *b = xa_load(&vm->el1->windows[cpu->id]->view->bindings, va >> PAGE_SHIFT);
	struct sh_frame *f = b ? b->frame : NULL;

	/* A peer may revoke this instruction while we reacquire the mutex.
	 * The faulting instruction has not retired. Fetch its new mapping. */
	if (!f || !f->original)
		return vm->nr_vcpus > 1 ? SH_TRAP : -ENOEXEC;
	*insn = f->original[(va & ~PAGE_MASK) / 4];
	return 0;
}

/* Called only with an active reference. The guest load reads the pinned
 * RAM bytes, even if the VMM modified them after the executable snapshot
 * was made. Instruction decode always uses the immutable snapshot. */
bool sh_shadow_mixed(struct sh_window *w, u64 far)
{
	struct sh_cpu *cpu = w->cpu;
	u64 pc = cpu->core.regs.pc;
	struct sh_binding *b;
	u32 insn;

	if ((pc ^ far) & PAGE_MASK)
		return false;
	b = xa_load(&w->view->bindings, pc >> PAGE_SHIFT);
	if (!b || !b->readable || !b->frame->original)
		return false;
	insn = b->frame->original[offset_in_page(pc) / 4];
	return sh_pinned_load(cpu, insn, far, page_address(b->frame->ram));
}

/* Only MMIO and writes into a live execution copy need an instruction
 * decoder here. All ordinary memory misses map RAM and retry in hardware. */
static int sh_data_slow(const struct sh_vm *vm, struct sh_cpu *cpu, struct kvm_run *run)
{
	u32 insn;
	int ret = sh_shadow_word(vm, cpu, &insn);

	if (ret)
		return ret;
	if ((insn & ~31U) == 0xd50b7420) {
		/* A write to an execution page, or an unsupported device. */
		cpu->stats.el1_zva_faults++;
		return sh_trap_insn(vm, cpu, run, insn);
	}
	if ((insn & 0xbf200000) == 0x0c000000)
		return sh_struct_transfer(vm, cpu, run, insn);
	if ((insn & 0x7e000000) == 0x28000000 || (insn & 0x3e000000) == 0x2c000000)
		return sh_pair(vm, cpu, run, insn);
	if ((insn & 0x3a000000) == 0x38000000 || (insn & 0x3f000000) == 0x18000000)
		return sh_transfer(vm, cpu, run, insn);
	return -EOPNOTSUPP;
}

int sh_shadow_fault(const struct sh_vm *vm, struct sh_cpu *cpu, struct kvm_run *run,
		    enum sh_access access, u64 va)
{
	struct sh_el1 *e = vm->el1;
	struct sh_window *w = e->windows[cpu->id];
	struct sh_frame *f;
	u64 ipa, *pte, flags = SH_DATA;
	bool write = access == SH_STORE;
	int slot, ret;

#ifdef SH_TIMING
	u64 start = ktime_get_ns();
#endif
	if (access == SH_FETCH)
		cpu->stats.el1_fetch_faults++;
	else
		cpu->stats.el1_data_faults++;
	ret = sh_resolve(vm, cpu, access, va, &ipa);
#ifdef SH_TIMING
	cpu->stats.el1_walk_ns += ktime_get_ns() - start;
	if (access == SH_FETCH) {
		cpu->stats.el1_fetch_upper += va >= SH_UPPER_BASE;
		cpu->stats.el1_fetch_el0 += w->view->lower;
	}
#endif
	if (ret)
		return ret;
	/* Hardware top-byte ignore stays off. Only a successful guest walk
	 * can authorize tagged data. Never install a tagged hardware alias. */
	if (!sh_guest_va(va)) {
		if (access != SH_FETCH && (cpu->sys.sctlr & 1) &&
		    sh_guest_va(sign_extend64(va, 55)))
			return sh_data_slow(vm, cpu, run);
		return -ERANGE;
	}
	slot = sh_slot(vm, ipa & PAGE_MASK, PAGE_SIZE, write);
	if (slot == -ENOENT && access != SH_FETCH)
		return sh_data_slow(vm, cpu, run);
	if (slot == -ENOENT)
		return (cpu->sys.sctlr & 1) ? sh_memory_abort(cpu, SH_FETCH, va, va, 0x10) : -ENOEXEC;
	if (slot < 0)
		return slot;
	f = sh_pin(vm, slot, ipa);
	if (IS_ERR(f))
		return PTR_ERR(f);
	if (unlikely(READ_ONCE(e->stale)))
		return SH_TRAP;
	pte = sh_leaf(w->view, va);
	if (!pte)
		return -ENOMEM;
	if (access == SH_FETCH)
		return sh_install_code(vm, cpu, f, pte);
	if (!write && f->clone && (*pte & SH_ADDR) == virt_to_phys(f->clone)) {
		cpu->stats.el1_code_reads++;
		/* Replacing our own instruction mapping would endlessly bounce
		 * between the instruction and data aborts. Read the original
		 * bytes once for this case. Other pages can just switch to NX. */
		if (!((cpu->core.regs.pc ^ va) & PAGE_MASK)) {
			struct sh_binding *b = xa_load(&w->view->bindings, va >> PAGE_SHIFT);

			/* This load has passed the guest walk, RAM and frame checks.
			 * Its permission expires with the binding on TLBI, context
			 * reset, backing change or revocation of the execution page. */
			if (b && b->frame == f)
				b->readable = true;
			cpu->stats.el1_mixed_reads++;
			return sh_data_slow(vm, cpu, run);
		}
	}
	if (write && f->clone) {
		/* The instruction can be on the very page it is changing. Fetch
		 * its original word before the store removes all aliases. */
		return sh_data_slow(vm, cpu, run);
	}
	if (w->view->lower)
		flags |= PTE_USER;
	if (!write) {
		sh_unbind(w->view, va >> PAGE_SHIFT);
		flags |= PTE_RDONLY;
	} else {
		ret = sh_bind(e, w->view, f, va, pte);
		if (ret)
			return ret;
		sh_mark_dirty(vm, slot, ipa - vm->slots[slot].guest_phys_addr);
		f->dirty = true;
	}
	*pte = page_to_phys(f->ram) | flags;
	cpu->stats.el1_ram_maps++;
#ifdef SH_TIMING
	cpu->stats.el1_map_upper += va >= SH_UPPER_BASE;
	cpu->stats.el1_map_el0 += w->view->lower;
#endif
	return SH_TRAP;
}
