// SPDX-License-Identifier: GPL-2.0-only
/* Portable tests for the exact external-memory dispatcher used by KVM_RUN. */
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../loader/ko-hosted/dbt-internal.h"

#define HIGH (0x100000000ULL + HKVM_DBT_BASE)
#define UART 0x09000000ULL
#define DIST 0x201000000ULL
#define REDIST (DIST + 0x10000)

static unsigned char ram[DBT_PAGE * 2], rom[DBT_PAGE];
#define TABLES (HIGH + 0x80000)
static unsigned char tables[0x60000];
static struct dbt *cpu;
static struct hkvm_dbt_result r;

static unsigned char *map(struct dbt_bus *bus, __u64 pa, bool write, bool *io)
{
	(void)bus;
	if (pa - HIGH < sizeof(ram))
		return ram + (pa - HIGH);
	if (pa - TABLES < sizeof(tables))
		return tables + (pa - TABLES);
	if (pa < sizeof(rom) && !write)
		return rom + pa;
	/* A RAM backing error cannot be handled as an MMIO exit. */
	*io = pa != HIGH + sizeof(ram);
	return NULL;
}

static struct dbt_bus bus = { .map = map, .dist = DIST, .redist = REDIST, .gic_ready = true };

static void reset(void)
{
	memset(ram, 0, sizeof(ram));
	dbt_bus_reset(cpu, &r, &bus);
	r.pc = HIGH;
}

static void run(unsigned int budget, unsigned int reason)
{
	assert(!hosted_dbt_resume(cpu, budget, 0));
	assert(r.reason == reason);
}

/* Optional test pins have the same lifetime and read/write distinction as
 * kvm-memory.c. The normal map fixture above also exercises a bus with no pins. */
static struct dbt_pin pins[DBT_PINS];
static unsigned int lookups;
static bool removed;

static unsigned char *pin_map(struct dbt_bus *b, __u64 pa, bool write, bool *mmio)
{
	__u64 gpa = pa & ~(__u64)(DBT_PAGE - 1);
	unsigned char *p;

	lookups++;
	if (removed && pa - HIGH < DBT_PAGE) {
		*mmio = true;
		return NULL;
	}
	p = map(b, pa, write, mmio);
	if (p && b->pins) {
		struct dbt_pin *pin = dbt_pin_find(b, gpa);

		if (!pin)
			pin = dbt_pin_replace(b, gpa);
		pin->gpa = gpa;
		pin->base = p - (pa & (DBT_PAGE - 1));
		pin->write = write;
	}
	return p;
}

static __u8 request_exit;

static unsigned char *request_on_walk(struct dbt_bus *b, __u64 pa, bool write, bool *io)
{
	request_exit = 1;
	return map(b, pa, write, io);
}

static void abort_exit(void)
{
	reset();
	memset(tables, 0, sizeof(tables));
	r.pc = HKVM_DBT_BASE;
	r.sctlr = 1;
	r.ttbr0 = TABLES;
	r.tcr = 0x580100010ULL;
	cpu->vbar = HKVM_DBT_BASE;
	cpu->immediate_exit = &request_exit;
	request_exit = 0;
	bus.map = request_on_walk;
	/* Both the original PC and the EL1h vector have invalid descriptors. */
	assert(hosted_dbt_resume(cpu, 2 * DBT_POLL_INTERVAL, 0) == -EINTR);
	assert(request_exit && r.aborts == DBT_POLL_INTERVAL && !r.total_steps);
	assert(r.pc == cpu->vbar + 0x200 && cpu->elr == r.pc);
	bus.map = map;
	assert(hosted_dbt_resume(cpu, 1, 0) == -EINTR);
	assert(r.aborts == DBT_POLL_INTERVAL);
	request_exit = 0;
	run(1, HKVM_DBT_BUDGET);
	assert(r.aborts == DBT_POLL_INTERVAL + 1 && !r.total_steps);
}

static void mid_block_exit(void)
{
	reset();
	write_le(ram, 4, 0x91000400); /* add x0, x0, #1 */
	write_le(ram + 4, 4, 0x91000421); /* add x1, x1, #1 */
	write_le(ram + 8, 4, 0x17fffffe); /* b -8 */
	cpu->started = true; /* request during dispatch, after the entry poll */
	cpu->immediate_exit = &request_exit;
	request_exit = 0;
	bus.map = request_on_walk;
	assert(hosted_dbt_resume(cpu, 2048, 0) == -EINTR);
	bus.map = map;
	assert(r.steps == 1024 && r.pc == HIGH + 4);
	assert(r.x[0] == 342 && r.x[1] == 341);
	request_exit = 0;
	r.x[1] = 77;
	run(2, HKVM_DBT_BUDGET);
	assert(r.pc == HIGH && r.x[0] == 342 && r.x[1] == 78);
}

static bool pending_update(struct dbt_bus *b)
{
	assert(b == &bus);
	return request_exit != 0;
}

static void slot_handoff(void)
{
	unsigned int translations;

	reset();
	write_le(ram, 4, 0x91000400); /* add x0, x0, #1 */
	write_le(ram + 4, 4, 0x17ffffff); /* b -4 */
	run(10, HKVM_DBT_BUDGET);
	assert(r.linked_hits && r.x[0] == 5);
	translations = r.translations;
	bus.slot_update_pending = pending_update;
	bus.map = request_on_walk;
	request_exit = 0;
	run(32768, HKVM_DBT_BUDGET);
	assert(r.steps == DBT_POLL_INTERVAL && r.pc == HIGH);
	assert(r.x[0] == 5 + DBT_POLL_INTERVAL / 2);
	/* A pending update shortens the slice without modifying the slot. */
	run(8, HKVM_DBT_BUDGET);
	assert(!r.steps && r.translations == translations);
	cpu->immediate_exit = &request_exit;
	assert(hosted_dbt_resume(cpu, 8, 0) == -EINTR);
	cpu->immediate_exit = NULL;
	bus.map = pin_map;
	removed = true;
	hv_slots_changed(cpu, &bus);
	request_exit = 0;
	run(8, HKVM_DBT_FETCH);
	assert(!r.steps && r.fault == HKVM_DBT_FAULT_RAM && !bus.io.pending);
	removed = false;
	bus.map = map;
	hv_slots_changed(cpu, &bus);
	run(2, HKVM_DBT_BUDGET);
	assert(r.translations == translations + 1 && r.x[0] == 6 + DBT_POLL_INTERVAL / 2);
	bus.slot_update_pending = NULL;
}

static void switch_root(void)
{
	const __u64 va = HKVM_DBT_BASE;
	unsigned int i;

	reset();
	memset(tables, 0, sizeof(tables));
	for (i = 0; i < 2; i++) {
		unsigned char *root = tables + i * 4 * DBT_PAGE;
		__u64 pa = TABLES + i * 4 * DBT_PAGE;

		write_le(root, 8, (pa + DBT_PAGE) | 3);
		write_le(root + DBT_PAGE + 8, 8, (pa + 2 * DBT_PAGE) | 3);
		write_le(root + 2 * DBT_PAGE, 8, (pa + 3 * DBT_PAGE) | 3);
		write_le(root + 3 * DBT_PAGE, 8, (HIGH + i * DBT_PAGE) | 0x403);
	}
	r.sctlr = 1;
	r.ttbr0 = TABLES;
	r.tcr = 0x580100010ULL;
	r.pc = va;
	cpu->mair = 255;
	write_le(ram, 4, 0xd5182000); /* msr ttbr0_el1, x0 */
	write_le(ram + 4, 4, 0x52800541); /* mov w1, #42 */
	write_le(ram + DBT_PAGE + 4, 4, 0x52800681); /* mov w1, #52 */
	r.x[0] = TABLES;
	run(2, HKVM_DBT_BUDGET);
	assert(r.x[1] == 42 && !r.tlb_flushes);
	r.pc = va;
	r.x[0] = TABLES + 4 * DBT_PAGE;
	run(2, HKVM_DBT_BUDGET);
	assert(r.pc == va + 8 && r.x[1] == 52 && r.tlb_flushes == 1);
	/* Deny execution in the target root, retaining the cached edge. */
	r.ttbr0 = TABLES;
	dbt_tlb_flush(cpu);
	r.pc = va;
	r.x[1] = 99;
	write_le(tables + 7 * DBT_PAGE, 8, (HIGH + DBT_PAGE) | 0x403 | (1ULL << 53));
	run(2, HKVM_DBT_FETCH);
	assert(r.steps == 1 && r.pc == va + 4 && r.ttbr0 == r.x[0]);
	assert(r.fault == HKVM_DBT_FAULT_PERMISSION && r.x[1] == 99);
}

static void pin_collisions(void)
{
	const __u64 alias = HIGH + 257 * DBT_PAGE, third = HIGH + 514 * DBT_PAGE;
	struct dbt_pin *a, *b, *victim;
	unsigned int calls;

	reset();
	memset(pins, 0, sizeof(pins));
	bus.pins = pins;
	bus.map = pin_map;
	assert(dbt_pin_set(HIGH) != dbt_pin_set(HIGH + 512 * DBT_PAGE));
	assert(dbt_pin_set(HIGH) == dbt_pin_set(alias) && dbt_pin_set(alias) == dbt_pin_set(third));
	a = dbt_pin_replace(&bus, alias);
	a->base = rom;
	a->gpa = alias;
	calls = lookups;
	assert(dbt_map(cpu, HIGH, 4, DBT_FETCH) == ram);
	b = dbt_pin_find(&bus, HIGH);
	assert(b == a + 1 && !b->write && lookups == calls + 1);
	assert(dbt_map(cpu, HIGH, 4, DBT_READ) == ram && lookups == calls + 1);
	assert(dbt_map(cpu, HIGH, 4, DBT_WRITE) == ram && lookups == calls + 2);
	assert(b->write && dbt_pin_find(&bus, HIGH) == b && dbt_pin_find(&bus, alias) == a);
	/* A failed map on a full set must not evict either live pin. */
	assert(!dbt_map(cpu, third, 4, DBT_FETCH));
	assert(dbt_pin_find(&bus, alias) == a && dbt_pin_find(&bus, HIGH) == b);
	victim = dbt_pin_replace(&bus, third);
	assert(victim == a || victim == b);
	victim->gpa = third;
	assert(dbt_pin_find(&bus, third) == victim);
	assert(dbt_pin_replace(&bus, victim == a ? alias : HIGH) != victim);
	memset(pins, 0, sizeof(pins));
	assert(!dbt_pin_find(&bus, third));
	bus.pins = NULL;
	bus.map = map;
}

static void cached_permissions(void)
{
	const __u64 va = HKVM_DBT_BASE, normal = HIGH | 0x403, next = normal + DBT_PAGE;
	const __u64 pxn = 1ULL << 53, uxn = 1ULL << 54, ro = 1ULL << 7, user = 64;
	unsigned char *leaf = tables + 3 * DBT_PAGE;
	unsigned int walks, calls;
	__u64 hits;

	reset();
	memset(tables, 0, sizeof(tables));
	memset(pins, 0, sizeof(pins));
	bus.pins = pins;
	bus.map = pin_map;
	r.sctlr = 1;
	r.ttbr0 = TABLES;
	r.tcr = 0x580100010ULL;
	r.pc = va;
	cpu->mair = 255;
	write_le(tables, 8, (TABLES + DBT_PAGE) | 3);
	write_le(tables + DBT_PAGE + 8, 8, (TABLES + 2 * DBT_PAGE) | 3);
	write_le(tables + 2 * DBT_PAGE, 8, (TABLES + 3 * DBT_PAGE) | 3);
	write_le(leaf, 8, normal);
	write_le(leaf + 8, 8, next);
	write_le(ram, 4, 0x52800540); /* mov w0, #42 */
	write_le(ram + 4, 4, 0x17ffffff);
	write_le(ram + DBT_PAGE, 4, 0x52800680); /* mov w0, #52 */
	write_le(ram + DBT_PAGE + 4, 4, 0x17ffffff);
	run(12, HKVM_DBT_BUDGET);
	assert(r.x[0] == 42 && r.pc == va && r.walks == 1 && r.tlb_hits == 5 && r.linked_hits);
	calls = lookups;
	run(8, HKVM_DBT_BUDGET);
	assert(lookups == calls && r.tlb_hits == 9);
	/* Changing a leaf through another mapping needs no guest cooperation. */
	write_le(leaf, 8, next);
	run(2, HKVM_DBT_BUDGET);
	assert(r.x[0] == 52 && r.tlb_rechecks == 1 && r.walks == 2);
	write_le(leaf, 8, next | pxn);
	run(2, HKVM_DBT_FETCH);
	assert(!r.steps && r.pc == va && r.fault == HKVM_DBT_FAULT_PERMISSION);
	write_le(leaf, 8, normal);
	run(4, HKVM_DBT_BUDGET);
	write_le(tables, 8, ((TABLES + DBT_PAGE) | 3) | (1ULL << 59));
	run(2, HKVM_DBT_FETCH); /* PXNTable in the root */
	assert(r.fault == HKVM_DBT_FAULT_PERMISSION);
	write_le(tables, 8, (TABLES + DBT_PAGE) | 3);
	run(2, HKVM_DBT_BUDGET);
	r.sctlr |= 1ULL << 19;
	run(2, HKVM_DBT_FETCH); /* WXN */
	r.sctlr = 1;
	run(2, HKVM_DBT_BUDGET);
	cpu->user = true;
	run(2, HKVM_DBT_FETCH);
	write_le(leaf, 8, normal | ro | user);
	run(4, HKVM_DBT_BUDGET);
	write_le(leaf, 8, normal | ro | user | uxn);
	run(2, HKVM_DBT_FETCH);
	cpu->user = false;
	write_le(leaf, 8, normal);
	assert(dbt_map(cpu, va, 8, DBT_READ) == ram);
	cpu->unprivileged = true;
	assert(!dbt_map(cpu, va, 8, DBT_READ) && r.fault == HKVM_DBT_FAULT_PERMISSION);
	cpu->unprivileged = false;
	calls = lookups;
	assert(dbt_map(cpu, va, 8, DBT_WRITE) == ram && lookups == calls + 1);
	assert(dbt_map(cpu, va, 8, DBT_WRITE) == ram && lookups == calls + 1);
	write_le(leaf, 8, normal | ro);
	assert(!dbt_map(cpu, va, 8, DBT_WRITE) && r.fault == HKVM_DBT_FAULT_PERMISSION);
	/* Attribute, root and address size changes must also invalidate hits. */
	write_le(leaf, 8, normal);
	run(4, HKVM_DBT_BUDGET);
	cpu->mair = 0;
	run(1, HKVM_DBT_FETCH);
	assert(r.fault == HKVM_DBT_FAULT_ATTRIBUTE);
	cpu->mair = 255;
	run(4, HKVM_DBT_BUDGET);
	r.ttbr0 += 4 * DBT_PAGE;
	run(1, HKVM_DBT_FETCH);
	assert(r.fault == HKVM_DBT_FAULT_DESCRIPTOR);
	r.ttbr0 = TABLES;
	run(4, HKVM_DBT_BUDGET);
	r.tcr |= 128;
	run(1, HKVM_DBT_FETCH);
	assert(r.fault == HKVM_DBT_FAULT_ADDRESS);
	r.tcr &= ~128ULL;
	run(4, HKVM_DBT_BUDGET);
	/* Invalidate a whole slice of pins, then remove the instruction slot. */
	memset(pins, 0, sizeof(pins));
	removed = true;
	run(1, HKVM_DBT_FETCH);
	assert(r.fault == HKVM_DBT_FAULT_RAM && !bus.io.pending);
	removed = false;
	run(4, HKVM_DBT_BUDGET);
	hits = r.tlb_hits;
	walks = r.walks;
	write_le(ram, 4, 0xd508831f); /* TLBI VMALLE1IS */
	run(2, HKVM_DBT_BUDGET);
	assert(r.tlb_hits == hits + 1 && r.tlb_flushes == 1 && r.walks == walks + 1);
	write_le(leaf, 8, normal | user | ro);
	cpu->user = true;
	run(1, HKVM_DBT_STATE);
	assert(!r.steps && r.pc == va && r.tlb_flushes == 1);
	cpu->user = false;
	cpu->tlb_generation = ~0U;
	dbt_tlb_flush(cpu);
	assert(!cpu->tlb_generation);
	walks = r.walks;
	assert(dbt_map(cpu, va, 4, DBT_FETCH) == ram && r.walks == walks + 1);
	bus.pins = NULL;
	bus.map = map;
	memset(tables, 0, sizeof(tables));
	puts("PASS Henge TLB revalidation, EL, AP, PXN/UXN, WXN, TLBI, pin and slot lifetime");
}

static void timer_ledger(void)
{
	const __u32 code[] = {
		0xd518e101, 0xd538e102, /* CNTKCTL, x1 -> x2 */
		0xd51be243, 0xd51be344, /* physical and virtual CVAL */
		0xd51be225, 0xd51be326, /* physical and virtual CTL */
		0xd53be247, 0xd53be348, /* read both comparators */
	};
	unsigned int translations;

	reset();
	memcpy(ram, code, sizeof(code));
	r.x[1] = ~0ULL;
	r.x[3] = 0x100000033ULL;
	r.x[4] = 0x200000044ULL;
	r.x[5] = 5;
	r.x[6] = 7;
	run(8, HKVM_DBT_BUDGET);
	assert(r.x[2] == 0x3ff && cpu->ledger.cntkctl == 0x3ff);
	assert(r.x[7] == r.x[3] && r.x[8] == r.x[4]);
	assert(cpu->ledger.timer[0].control == 1 && cpu->ledger.timer[1].control == 3);
	assert(r.local_steps == 8);
#ifdef HENGE_A64_TEST
	assert(r.generated_steps == 8 && !r.fallback_steps);
#endif
	translations = r.translations;
	cpu->ledger.timer[1].compare = 17;
	r.pc = HIGH + 24;
	run(2, HKVM_DBT_BUDGET);
	assert(r.x[7] == r.x[3] && r.x[8] == 17 && r.translations == translations);
	cpu->user = true;
	r.current_el = 0;
	cpu->ledger.cntkctl = 1U << 8;
	cpu->vbar = HIGH;
	r.pc = HIGH + 8;
	run(1, HKVM_DBT_BUDGET);
	assert(!r.steps && cpu->elr == HIGH + 8 && r.pc == HIGH + 0x400 && r.esr == 0x6234f864);
	cpu->user = true;
	r.current_el = 0;
	r.pc = HIGH + 12;
	r.x[4] = 99;
	run(1, HKVM_DBT_BUDGET);
	assert(r.steps == 1 && cpu->ledger.timer[1].compare == 99);
	cpu->ledger.cntkctl = 1U << 9;
	r.pc = HIGH + 12;
	r.x[4] = 123;
	run(1, HKVM_DBT_BUDGET);
	assert(!r.steps && cpu->elr == HIGH + 12 && r.esr == 0x6234f886);
	assert(r.pc == HIGH + 0x400 && cpu->ledger.timer[1].compare == 99);
	reset();
	assert(!cpu->ledger.cntkctl && !cpu->ledger.timer[0].control && !cpu->ledger.timer[1].compare);
	puts("PASS timer ledger masking, override, reuse, EL0 denial and reset");
}

static void timer_lines(void)
{
	HvGic *g = &cpu->ledger.gic;
	struct hv_timer *t = cpu->ledger.timer;
	const __u64 phys = 1ULL << 30, virt = 1ULL << 27;
	__u64 id = 0;

	reset();
	g->ctlr = 3;
	g->igrpen[0] = g->igrpen[1] = 1;
	g->enabled[0] = phys | virt;
	g->group[0] = virt;
	g->pmr = 0xf8;
	dbt_set_clock(cpu, 100);
	t[0] = (struct hv_timer){ .control = 1, .compare = 101 };
	t[1] = (struct hv_timer){ .control = 1, .compare = 102 };
	assert(!dbt_irq_pending(cpu));
	r.total_steps++;
	assert(dbt_irq_pending(cpu) == 2 && g->level[0] == phys);
	r.total_steps++;
	assert(dbt_irq_pending(cpu) == 1 && g->level[0] == (virt | phys));
	t[0].control = 0;
	t[1].control = 3;
	assert(!dbt_irq_pending(cpu) && !g->level[0]);

	/* Repeated polling of a high edge must not re-latch after EOI.
	 * Masking lowers the line but does not discard a captured edge. */
	g->edge[0] |= virt;
	t[1].control = 1;
	assert(dbt_irq_pending(cpu) == 1);
	assert(hv_gicv3_icc(g, 0xd518cc00, true, &id) && id == 27);
	assert(hv_gicv3_icc(g, 0xd518cc20, false, &id));
	assert(!dbt_irq_pending(cpu) && g->level[0] == virt);
	t[1].compare = 103;
	assert(!dbt_irq_pending(cpu) && !g->level[0]);
	r.total_steps++;
	g->igrpen[1] = 0;
	assert(!dbt_irq_pending(cpu) && (g->latch[0] & virt));
	t[1].control = 0;
	g->igrpen[1] = 1;
	assert(dbt_irq_pending(cpu) == 1 && !g->level[0]);
	puts("PASS timer PPI levels, IRQ/FIQ, edge preservation and group re-enable");
}

static void timer_deadlines(void)
{
	__u64 v;

	reset();
	dbt_set_clock(cpu, ~0ULL - 8);
	assert(dbt_timer_delta(cpu) == ~0ULL);
	cpu->ledger.timer[0] = (struct hv_timer){ .control = 1, .compare = 11 };
	cpu->ledger.timer[1] = (struct hv_timer){ .control = 3, .compare = 1 };
	assert(dbt_timer_delta(cpu) == 20); /* masked virtual timer */
	cpu->ledger.timer[1].control = 1;
	assert(dbt_timer_delta(cpu) == 10);
	r.total_steps += 10;
	assert(dbt_clock(cpu) == 1 && !dbt_timer_delta(cpu));
	assert(dbt_timer_register(cpu, 0xd51be320, true, &v) && v == 5);
	cpu->ledger.timer[1].control = 0;
	assert(dbt_timer_delta(cpu) == 10);
	v = 0xffffffff;
	assert(dbt_timer_register(cpu, 0xd51be200, false, &v)); /* signed TVAL */
	assert(!dbt_timer_delta(cpu));
	assert(dbt_timer_register(cpu, 0xd51be240, true, &v) && v == 0);
}

static void mmio(void)
{
	const unsigned char reply[8] = { 0x80 };

	reset();
	write_le(ram, 4, 0x38801420); /* ldrsb x0, [x1], #1 */
	write_le(ram + 4, 4, 0xb9000040); /* str w0, [x2] */
	r.x[1] = UART;
	r.x[2] = 0;
	run(8, DBT_MMIO_EXIT);
	assert(bus.io.pending && !bus.io.write && bus.io.len == 1 && bus.io.pa == UART);
	assert(!r.total_steps && r.pc == HIGH && r.x[1] == UART && r.prepared);
	assert(hosted_dbt_resume(cpu, 1, 0) == -EBUSY);
	/* A completed transfer cannot be changed by rewriting the opcode. */
	write_le(ram, 4, 0xd503201f);
	dbt_bus_complete(cpu, reply);
	dbt_bus_complete(cpu, reply);
	assert(r.pc == HIGH + 4 && r.x[1] == UART + 1 && r.x[0] == ~127ULL);
	assert(r.total_steps == 1 && !bus.io.pending);
	run(8, DBT_MMIO_EXIT);
	assert(bus.io.write && bus.io.len == 4 && !bus.io.pa && bus.io.value == 0xffffff80);
	dbt_bus_complete(cpu, NULL);
	assert(r.pc == HIGH + 8 && r.total_steps == 2 && r.stores == 1 && !read_le(rom, 4));
	reset();
	write_le(ram, 4, 0xb9400020); /* ldr w0, [x1] */
	r.x[1] = HIGH + sizeof(ram);
	run(1, HKVM_DBT_DATA);
	assert(!bus.io.pending && r.fault == HKVM_DBT_FAULT_RAM);
	r.pc = UART;
	run(1, HKVM_DBT_FETCH);
	assert(!bus.io.pending);
}

static void dma(void)
{
	reset();
	write_le(ram, 4, 0x52800540); /* mov w0, #42 */
	write_le(ram + 4, 4, 0x17ffffff); /* b -4 */
	run(10, HKVM_DBT_BUDGET);
	assert(r.pc == HIGH && r.x[0] == 42 && r.linked_hits);
	{
		unsigned int before = r.translations;
		unsigned int slot = cpu->jc[((HIGH >> 2) ^ (HIGH >> 18)) & (DBT_SETS - 1)];
		struct dbt_block *b;

		assert(slot && slot <= DBT_SLOTS);
		b = &cpu->blocks[slot - 1];

		assert(b->count == 2);
#ifndef HENGE_REFERENCE
		assert(hv_code_at(cpu, b, 0));
#endif
		cpu->exclusive_bytes = 4;
		hv_slots_changed(cpu, &bus);
		assert(!hv_code_at(cpu, b, 0) && !cpu->exclusive_bytes);
		run(2, HKVM_DBT_BUDGET);
		assert(r.x[0] == 42 && r.translations == before + 1);
		bus.ram_epoch = ~0ULL;
		hv_slots_changed(cpu, &bus);
		assert(!b->count && !b->generation && bus.ram_epoch == 1);
		run(2, HKVM_DBT_BUDGET);
		assert(r.x[0] == 42 && r.translations == before + 2);
	}
	write_le(ram, 4, 0x52800680); /* mov w0, #52 via external DMA */
	run(2, HKVM_DBT_BUDGET);
	assert(r.x[0] == 52 && r.invalidations);
	/* Cross-page ordinary memory and a fault on the second leaf. */
	write_le(ram, 4, 0xf90000a4); /* str x4, [x5] */
	write_le(ram + 4, 4, 0xf94000a6); /* ldr x6, [x5] */
	r.x[4] = 0x123456789abcdef0ULL;
	r.x[5] = HIGH + DBT_PAGE;
	run(2, HKVM_DBT_BUDGET);
	assert(r.x[6] == r.x[4] && read_le(ram + DBT_PAGE, 8) == r.x[4]);
	r.pc = HIGH;
	r.x[5] = HIGH + sizeof(ram);
	run(1, HKVM_DBT_DATA);
	assert(!bus.io.pending);
}

static void el0_id_trap(void)
{
	__u64 counts[OP_EXIT + 1] = {0};

	reset();
	assert(!cpu->fallback_counts);
	cpu->fallback_counts = counts;
	write_le(ram, 4, 0xd5380000); /* mrs x0, midr_el1 */
	write_le(ram + 4, 4, 0xd53800a1); /* MPIDR_EL1 */
	write_le(ram + 8, 4, 0xd5380702); /* ID_AA64MMFR0_EL1 */
	write_le(ram + 12, 4, 0xd538061f); /* ID_AA64ISAR0_EL1 to XZR */
	write_le(ram + 16, 4, 0xd5380403); /* PFR0 remains profile-dependent */
	run(5, HKVM_DBT_BUDGET);
	assert(r.x[0] == 0xf0000 && r.x[1] == 0xc0000000 && r.x[2] == 5);
	assert(r.x[3] == 0x1000011 && r.local_steps == 4);
	assert(counts[OP_SYSREG] == 1 && counts[OP_LOCAL] + 1 == r.fallback_steps);
#ifndef HENGE_REFERENCE
	assert(r.fused_steps + r.generated_steps == 4 && r.fallback_steps == 1);
#endif
	r.pc = HIGH;
	write_le(ram + 0x400, 4, 0x910004a5); /* handler: add x5, x5, #1 */
	r.x[0] = 42;
	r.sp = 0x1230;
	cpu->sp_el1 = 0x7890;
	cpu->vbar = HIGH;
	cpu->user = true;
	r.current_el = 0;
	run(2, HKVM_DBT_BUDGET);
	assert(r.steps == 1 && r.x[5] == 1);
	assert(counts[OP_LOCAL] + counts[OP_SYSREG] + counts[OP_ARITH_IMM] == r.fallback_steps);
	assert(counts[OP_LOCAL] + 1 == r.fallback_steps - counts[OP_ARITH_IMM]);
	cpu->fallback_counts = NULL;
	assert(r.pc == HIGH + 0x404 && cpu->elr == HIGH && r.esr == 0x02000000);
	assert(r.x[0] == 42 && r.sp == 0x7890 && cpu->sp_el0 == 0x1230 && r.current_el == 1);
}

static void non_temporal_pairs(void)
{
	const unsigned int rejected[] = { 0x68401404, 0x68000c02, 0xa8400802, 0xe8401404 };
	unsigned int i;

	reset();
	write_le(ram, 4, 0xa8300c02); /* stnp x2, x3, [x0, #-256] */
	write_le(ram + 4, 4, 0xa8701404); /* ldnp x4, x5, [x0, #-256] */
	r.x[0] = HIGH + DBT_PAGE - 8 + 256;
	r.x[2] = 0xabcdef0123456789ULL;
	r.x[3] = ~r.x[2];
	run(2, HKVM_DBT_BUDGET);
	assert(r.x[0] == HIGH + DBT_PAGE - 8 + 256 && r.x[4] == r.x[2] && r.x[5] == r.x[3]);
	assert(read_le(ram + DBT_PAGE - 8, 8) == r.x[2] && read_le(ram + DBT_PAGE, 8) == r.x[3]);
	r.pc = HIGH;
	r.x[0] += DBT_PAGE;
	run(1, HKVM_DBT_DATA);
	assert(!read_le(ram + sizeof(ram) - 8, 8) && !bus.io.pending);
	write_le(ram, 4, 0x28018c02); /* stnp w2, w3, [x0, #12] */
	write_le(ram + 4, 4, 0x28419404); /* ldnp w4, w5, [x0, #12] */
	r.x[0] = HIGH + 64;
	run(2, HKVM_DBT_BUDGET);
	assert(r.x[4] == (__u32)r.x[2] && r.x[5] == (__u32)r.x[3]);
	assert(read_le(ram + 76, 4) == r.x[4]);
	r.pc = HIGH;
	write_le(ram, 4, 0xac000c02); /* stnp q2, q3, [x0] */
	write_le(ram + 4, 4, 0xac401404); /* ldnp q4, q5, [x0] */
	cpu->cpacr = 3U << 20;
	memset(cpu->vec[2], 0xaa, 16);
	memset(cpu->vec[3], 0xbb, 16);
	run(2, HKVM_DBT_BUDGET);
	assert(!memcmp(cpu->vec[2], cpu->vec[4], 16) && !memcmp(cpu->vec[3], cpu->vec[5], 16));
	for (i = 0; i < sizeof(rejected) / sizeof(rejected[0]); i++) {
		r.pc = HIGH;
		write_le(ram, 4, rejected[i]);
		run(1, HKVM_DBT_UNSUPPORTED);
	}
}

static void interrupt(void)
{
	HvGic *g = &cpu->ledger.gic;
	__u64 v;
	unsigned char data[8];

	reset();
	g->num_irqs = HV_GIC_MAX_IRQS;
	assert(dbt_mmio(cpu, DIST + 4, data, 4, false));
	assert((read_le(data, 4) & 31) == 8);
	write_le(data, 4, 2);
	assert(dbt_mmio(cpu, DIST, data, 4, true));
	write_le(data, 4, 1U << 31);
	assert(dbt_mmio(cpu, DIST + 0xa0, data, 4, true)); /* IGROUPR8 */
	assert(dbt_mmio(cpu, DIST + 0x120, data, 4, true)); /* ISENABLER8 */
	write_le(data, 1, 0x47);
	assert(dbt_mmio(cpu, DIST + 0x51f, data, 1, true));
	assert(g->priority[287] == 0x40);
	v = 1;
	assert(hv_gicv3_icc(g, 0xd518cce0, false, &v));
	v = 0xff;
	assert(hv_gicv3_icc(g, 0xd5184600, false, &v));
	hv_gicv3_set_line(g, 288, true);
	assert(!hv_gicv3_pending(g));
	hv_gicv3_set_line(g, 287, true);
	assert(hv_gicv3_pending(g) == 1);
	assert(hv_gicv3_icc(g, 0xd518cc00, true, &v) && v == 287);
	hv_gicv3_set_line(g, 287, false);
	assert(hv_gicv3_icc(g, 0xd518cc20, false, &v));
	assert(!g->depth && !hv_gicv3_pending(g));
	assert(dbt_mmio(cpu, REDIST + 8, data, 8, false) && read_le(data, 8) == 16);
}

#define ITS (REDIST + 0x20000)
#define DOORBELL (ITS + 0x10040)
#define VALID (1ULL << 63)

static __u64 its_access(__u64 pa, unsigned int size, bool write, __u64 value)
{
	unsigned char bytes[8];

	write_le(bytes, size, value);
	assert(dbt_mmio(cpu, pa, bytes, size, write));
	return read_le(bytes, size);
}

static void enqueue(__u64 first, __u64 second, __u64 third)
{
	unsigned int off = bus.its.writer;

	assert(off < DBT_PAGE);
	write_le(tables + off, 8, first);
	write_le(tables + off + 8, 8, second);
	write_le(tables + off + 16, 8, third);
	its_access(ITS + 0x88, 8, true, (off + 32) & (DBT_PAGE - 1));
}

static void its(void)
{
	HvGic *g = &cpu->ledger.gic;
	unsigned int i;
	__u64 v, dev = 8ULL << 32;

	bus.its.ready = true;
	bus.its.base = ITS;
	reset();
	dbt_its_reset(&bus);
	assert(its_access(ITS + 0xffe8, 4, false, 0) == 0x3b);
	assert((its_access(ITS + 8, 8, false, 0) & 1) == 1);
	assert((its_access(DIST + 4, 4, false, 0) & (1U << 17)));
	assert(its_access(REDIST + 8, 8, false, 0) == 17);
	its_access(ITS + 0x100, 8, true, VALID | (TABLES + 0x10000));
	its_access(ITS + 0x108, 8, true, VALID | (TABLES + 0x20000));
	its_access(ITS + 0x80, 4, true, (__u32)TABLES);
	its_access(ITS + 0x84, 4, true, (VALID | TABLES) >> 32);
	its_access(ITS, 4, true, 1);
	assert(its_access(ITS, 4, false, 0) == 0x80000001U);
	its_access(DIST, 4, true, 2);
	its_access(REDIST + 0x70, 8, true, (TABLES + 0x40000) | 13);
	its_access(REDIST + 0x78, 8, true, TABLES + 0x50000);
	its_access(REDIST, 4, true, 1);
	g->igrpen[1] = 1;
	g->pmr = 0xf8;
	tables[0x40000] = 0x83;
	tables[0x41fff] = 0x43;
	enqueue(9, 0, VALID); /* MAPC */
	enqueue(dev | 8, 2, VALID | (TABLES + 0x30000)); /* MAPD, 8 entries */
	enqueue(dev | 10, 8192ULL << 32, 0); /* MAPTI */
	enqueue(dev | 10, (16383ULL << 32) | 1, 0);
	enqueue(5, 0, 0); /* SYNC */
	assert(its_access(ITS + 0x90, 8, false, 0) == 5 * 32);
	assert(!dbt_its_msi(cpu, DOORBELL + 4, 8, 1));
	assert(!dbt_its_msi(cpu, DOORBELL, 65536, 1));
	assert(!dbt_its_msi(cpu, DOORBELL, 8, 8));
	assert(!dbt_its_msi(cpu, DOORBELL, 8, ~0U));
	assert(dbt_its_msi(cpu, DOORBELL, 8, 0));
	enqueue(dev | 3, 1, 0); /* INT */
	assert(hv_gicv3_pending(g) == 1);
	assert(hv_gicv3_icc(g, 0xd518cc00, true, &v) && v == 16383);
	assert(!hv_gicv3_pending(g));
	assert(hv_gicv3_icc(g, 0xd518cc20, false, &v));
	assert(hv_gicv3_pending(g));
	tables[0x40000] = 0x82;
	enqueue(dev | 12, 0, 0); /* INV */
	assert(!hv_gicv3_pending(g));
	tables[0x40000] = 0x83;
	enqueue(13, 0, 0); /* INVALL */
	assert(hv_gicv3_pending(g));
	enqueue(dev | 4, 0, 0); /* CLEAR */
	assert(!hv_gicv3_pending(g));
	enqueue(dev | 15, 0, 0); /* DISCARD */
	assert(!dbt_its_msi(cpu, DOORBELL, 8, 0));
	/* Modified guest entries are checked at the point of use. */
	write_le(tables + 0x30008, 8, VALID | (0xffffffffULL << 16));
	assert(!dbt_its_msi(cpu, DOORBELL, 8, 1));
	write_le(tables + 0x10040, 8, ~0ULL);
	assert(!dbt_its_msi(cpu, DOORBELL, 8, 1));
	for (i = 0; i < DBT_ITS_BUDGET; i++)
		enqueue(5, 0, 0);
	assert(!bus.its.budget && bus.its.reader != bus.its.writer);
	bus.its.budget = DBT_ITS_BUDGET;
	dbt_its_progress(cpu);
	assert(bus.its.reader == bus.its.writer);
	its_access(ITS, 4, true, 0);
	its_access(ITS + 0x80, 8, true, VALID | UART);
	its_access(ITS, 4, true, 1);
	its_access(ITS + 0x88, 8, true, 32);
	assert(its_access(ITS + 0x90, 8, false, 0) == 1 && !bus.io.pending);
	dbt_its_reset(&bus);
	assert(!bus.its.enabled && !bus.its.stalled && bus.its.base == ITS);
}

static void joined_branches(void)
{
	const __u32 code[] = {
		0x910004a5, 0x14000003, 0, 0, /* add x5,x5,#1; b +12 */
		0x10000006, 0x14000002, 0,    /* adr x6,.; b +8 */
		0x910004a7, 0xd4000002,       /* add x7,x5,#1; hvc */
	};
	unsigned int translations;

	reset();
	memcpy(ram, code, sizeof(code));
	r.x[0] = 0x84000008;
	run(5, HKVM_DBT_BUDGET);
	assert(r.dispatches == 1 && r.pc == HIGH + 32 && r.x[5] == 1);
	assert(r.x[6] == HIGH + 16 && r.x[7] == 2);
#ifdef HENGE_A64_TEST
	assert(r.generated_steps == 5 && r.generated_runs == 1 && !r.fallback_steps);
#endif
	translations = r.translations;
	write_le(ram + 8, 4, 0xd503207f); /* skipped data is not an instruction */
	r.pc = HIGH;
	assert(!hosted_dbt_resume(cpu, 5, HIGH + 16));
	assert(r.reason == HKVM_DBT_BREAKPOINT && r.steps == 2 && r.pc == HIGH + 16);
	assert(r.translations == translations && r.x[5] == 2 && r.x[7] == 2);
	write_le(ram + 28, 4, 0x910010a7); /* edited target: add x7,x5,#4 */
	r.pc = HIGH;
	run(5, HKVM_DBT_BUDGET);
	assert(r.translations == translations + 1 && r.x[7] == 7 && r.pc == HIGH + 32);
	reset();
	r.pc = HIGH + DBT_PAGE - 4;
	write_le(ram + DBT_PAGE - 4, 4, 0x14000001);
	write_le(ram + DBT_PAGE, 4, 0x910004a5);
	run(2, HKVM_DBT_BUDGET);
	assert(r.dispatches == 2 && r.x[5] == 1);
	puts("PASS joined B, original ADR, target stop, target rewrite and page boundary");
}

static void local_calls(void)
{
	const __u32 code[] = {
		0xd503209f, 0xd503205f, 0xd503205f, /* SEV, WFE, WFE */
		0xd4000002, 0xaa0003e1, /* PSCI_VERSION, mov x1,x0 */
		0xd4000003, 0xaa0003e2, /* unsupported SMC, mov x2,x0 */
		0xaa0303e0, 0xd4000002, 0x91000484, /* shutdown before add */
	};
	const __u32 faults[] = { 0xd4000241, 0xd4200240, 0xd4000002, 0xd4000003 };
	const __u32 esr[] = { 0x56000012, 0xf2000012, 0x02000000, 0x02000000 };
	unsigned int i;

	reset();
	memcpy(ram, code, sizeof(code));
	r.x[0] = 0x84000000;
	r.x[3] = 0x84000008;
	run(16, HKVM_DBT_POWEROFF);
	assert(!cpu->ledger.event_latch && r.steps == 8 && !r.exit_steps && r.dispatches == 1);
	assert(r.x[1] == 2 && r.x[2] == ~0ULL && !r.x[4] && r.pc == HIGH + 32);

	for (i = 0; i < 4; i++) {
		reset();
		cpu->vbar = HIGH;
		cpu->user = i >= 2;
		r.x[0] = 0x84000008;
		write_le(ram, 4, faults[i]);
		write_le(ram + 4, 4, 0x91000484);
		run(1, HKVM_DBT_BUDGET);
		assert(r.esr == esr[i] && cpu->elr == HIGH + (i ? 0 : 4));
		assert(r.pc == HIGH + (i >= 2 ? 0x400 : 0x200) && !r.x[4]);
		assert(r.steps == (i == 0) && r.x[0] == 0x84000008);
	}
	puts("PASS local WFE, returning SMCCC, terminal PSCI and guest exception PCs");
}

int main(void)
{
	cpu = malloc(sizeof(*cpu));
	assert(cpu);
	joined_branches();
	local_calls();
	abort_exit();
	mid_block_exit();
	slot_handoff();
	switch_root();
	timer_ledger();
	timer_lines();
	timer_deadlines();
	mmio();
	dma();
	pin_collisions();
	cached_permissions();
	el0_id_trap();
	non_temporal_pairs();
	interrupt();
	its();
	free(cpu);
	puts("PASS external bus, high IPA, MMIO completion, shared code, 256 SPIs, ITS and LPIs");
	return 0;
}
