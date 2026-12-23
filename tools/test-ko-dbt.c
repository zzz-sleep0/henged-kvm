// SPDX-License-Identifier: GPL-2.0-only
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "../loader/ko-hosted/dbt.h"

#define BASE HKVM_DBT_BASE
#define PAGE 4096U
#define DTB_SIZE (2U << 20)
#define DTB_OFFSET (HKVM_DBT_DEFAULT_RAM - DTB_SIZE)
#define NOP 0xd503201fU
#define WFI 0xd503207fU
#define WFE 0xd503205fU
#define BR_X0 0xd61f0000U
#define B_SELF 0x14000000U

static unsigned int flags;
static uint64_t stop_pc;
static unsigned int tested;
static void *scratch;

static void dump(const struct hkvm_dbt_result *r)
{
	printf("exit=%u pc=%#llx insn=%#010x info=%#llx steps=%u nzcv=%x\n",
	       r->reason, r->pc, r->insn, r->info, r->steps, r->nzcv);
	printf("walks=%u fault=%u el=%u el0=%u svc=%u aborts=%u esr=%#llx far=%#llx\n",
	       r->walks, r->fault, r->current_el, r->el0_entries, r->syscalls, r->aborts, r->esr, r->far);
	printf("sp=%#llx ttbr0=%#llx ttbr1=%#llx tcr=%#llx sctlr=%#llx\n",
	       r->sp, r->ttbr0, r->ttbr1, r->tcr, r->sctlr);
	printf("translations=%u hits=%u patches=%u linked_hits=%u invalidations=%u stores=%u\n",
	       r->translations, r->hits, r->patches, r->linked_hits, r->invalidations, r->stores);
	printf("prepared=%u prepared_hits=%u stack_ops=%u rejected=%u irqs=%u uart=%u total=%llu\n",
	       r->prepared, r->prepared_hits, r->stack_ops, r->rejected, r->irqs, r->uart_bytes, r->total_steps);
}

static struct hkvm_dbt_result run(struct hkvm_dbt_input in, unsigned char *ram)
{
	struct hkvm_dbt_result result;

	assert(!hosted_dbt_run(&in, &result, ram, in.ram_size, scratch));
	tested++;
	return result;
}

static struct hkvm_dbt_result words(const uint32_t *code, size_t bytes,
				      uint64_t x0, unsigned int budget)
{
	unsigned char ram[2 * PAGE] = { 0 };
	struct hkvm_dbt_input in = { .size = bytes, .ram_size = sizeof(ram),
		.x0 = x0, .budget = budget };

	assert(bytes <= sizeof(ram));
	memcpy(ram, code, bytes);
	return run(in, ram);
}

#define RUN(code, x, budget) words(code, sizeof(code), x, budget)

static void invalid_input(void)
{
	struct hkvm_dbt_input in = { .size = 4, .ram_size = PAGE, .budget = 1 };
	struct hkvm_dbt_result r;
	unsigned char ram[PAGE] = { 0 };

	assert(!hosted_dbt_validate(&in));
	assert(hosted_dbt_validate(NULL) == -EINVAL);
	assert(hosted_dbt_run(&in, &r, ram, PAGE - 1, scratch) == -EINVAL);
#define REJECT(field, value) do { \
	struct hkvm_dbt_input bad = in; \
	bad.field = (value); \
	assert(hosted_dbt_validate(&bad) == -EINVAL); \
} while (0)
	REJECT(stop_pc, BASE + 1);
	REJECT(flags, 32);
	REJECT(flags, HKVM_DBT_F_FIRMWARE);
	REJECT(reserved, 1);
	REJECT(size, 3);
	REJECT(size, PAGE + 1);
	REJECT(ram_size, HKVM_DBT_MAX_RAM + PAGE);
	REJECT(ram_size, PAGE - 1);
	REJECT(entry_offset, 1);
	REJECT(entry_offset, 4);
	REJECT(budget, 0);
	REJECT(budget, HKVM_DBT_MAX_STEPS + 1);
#undef REJECT
}

static void basics(void)
{
	const uint32_t loop[] = { B_SELF };
	const uint32_t branch[] = { BR_X0 };
	const uint32_t add[] = { 0x91000400, 0xb1000401, WFI }; /* add, adds */
	const uint32_t data[] = { 0xf9000000, 0xf9400001, WFE }; /* str/ldr */
	const uint32_t pair[] = { 0xa9000000, 0xa9400801, WFI }; /* stp/ldp */
	const uint32_t system[] = { 0xd5384240, 0xd53b4221, 0xd53fffff };
	const uint32_t eret[] = { 0xd5184020, 0xd28000a1, 0xd5184001, 0xd69f03e0, WFI };
	const uint32_t sctlr[] = { 0xd5181000, WFI };
	const uint32_t last[] = { NOP, 0xffffffff };
	const uint32_t trap[] = { 0xd4000001, 0xd4000002, 0xd4000003, 0xd4200000 };
	const unsigned int reason[] = { HKVM_DBT_SVC, HKVM_DBT_HVC, HKVM_DBT_SMC, HKVM_DBT_BRK };
	struct hkvm_dbt_result r;

	r = RUN(loop, 0, 1025);
	assert(r.reason == HKVM_DBT_BUDGET && r.pc == BASE && r.steps == 1025);
	assert(r.translations == 1 && r.patches == 1 && r.linked_hits == 1023);
	r = RUN(add, UINT64_MAX - 1, 8);
	assert(r.reason == HKVM_DBT_WFI && r.x[0] == UINT64_MAX && !r.x[1] && r.nzcv == 6);
	r = RUN(branch, BASE + 2, 4);
	assert(r.reason == HKVM_DBT_FETCH && r.info == BASE + 2 && r.steps == 1);
	r = RUN(branch, UINT64_MAX - 3, 4);
	assert(r.reason == HKVM_DBT_FETCH && r.info == UINT64_MAX - 3);
	r = RUN(last, 0, 4);
	assert(r.reason == HKVM_DBT_UNSUPPORTED && r.insn == UINT32_MAX && r.steps == 1);
	r = RUN(data, BASE + 2 * PAGE - 8, 4);
	assert(r.reason == HKVM_DBT_WFE && r.x[1] == r.x[0] && r.stores == 1);
	r = RUN(data, BASE - 8, 4);
	assert(r.reason == HKVM_DBT_DATA && r.info == BASE - 8 && !r.stores);
	r = RUN(data, BASE + 1, 4);
	assert(r.reason == HKVM_DBT_DATA && !r.stores);
	r = RUN(pair, BASE + PAGE - 8, 4);
	assert(r.reason == HKVM_DBT_WFI && r.x[1] == r.x[0] && r.x[2] == r.x[0]);
	r = RUN(pair, BASE + 2 * PAGE - 8, 4);
	assert(r.reason == HKVM_DBT_DATA && !r.stores && !r.steps);
	r = RUN(system, 0, 4);
	assert(r.reason == HKVM_DBT_SYSREG && r.x[0] == 4 && r.x[1] == 0x3c0);
	r = RUN(eret, BASE + 16, 8);
	assert(r.reason == HKVM_DBT_WFI && r.steps == 4);
	r = words(eret + 3, 4, 0, 4);
	assert(r.reason == HKVM_DBT_STATE && !r.steps);
	r = RUN(sctlr, 1, 2);
	assert(r.reason == HKVM_DBT_MMU && r.info == 1 && !r.sctlr && !r.steps);
	for (unsigned int i = 0; i < 4; i++) {
		r = words(trap + i, 4, 0, 1);
		assert(r.reason == reason[i] && r.insn == trap[i] && !r.steps);
	}
}

/* Build a four-level page table in the input, then let ordinary A64 MSR
 * instructions enable it. VA pages 4 and 5 map to nonadjacent RAM pages.
 * Values are stored with memcpy to avoid C alignment/aliasing assumptions. */
#define LEAF(pa) ((pa) | 0x403ULL)
#define ROOT (BASE + PAGE)
#define TABLE (4 * PAGE)
#define DATA (BASE + 5 * PAGE - 8)
#define HIGH 0xffff000000000000ULL
#define SETUP 40U
#define PARAM(n) (256 + 8 * ((n) - 1))
#define PTE(n) (TABLE + (n) * 8)
#define STORE 0xf90000c7U /* str x7, [x6] */
#define LOAD 0xf94000c9U  /* ldr x9, [x6] */
#define LDXR 0xc85f7cc9U  /* ldxr x9, [x6] */
#define STLXR 0xc80afcc7U /* stlxr w10, x7, [x6] */

static unsigned char fixture[10 * PAGE];

static void put64(unsigned int off, uint64_t v)
{
	assert(off <= sizeof(fixture) - 8);
	memcpy(fixture + off, &v, 8);
}

static uint64_t get64(unsigned int off)
{
	uint64_t v;

	assert(off <= sizeof(fixture) - 8);
	memcpy(&v, fixture + off, 8);
	return v;
}

static void prepare(const uint32_t *code, size_t bytes)
{
	const uint32_t enable[] = {
		0xa9400801, 0xa9411003, 0xa9421805, 0xa9432007, 0xa9442809, /* ldp x1..x10 */
		0xd5182001, 0xd5182022, 0xd5182043, 0xd518a204, 0xd5181005,
	};

	_Static_assert(sizeof(enable) == SETUP, "code offset");
	memset(fixture, 0, sizeof(fixture));
	memcpy(fixture, enable, sizeof(enable));
	assert(SETUP + bytes <= PARAM(1));
	memcpy(fixture + SETUP, code, bytes);
	put64(PARAM(1), ROOT);
	put64(PARAM(2), ROOT);
	put64(PARAM(3), 0x580100010ULL); /* TCR, 48-bit VA/PA, 4 KiB */
	put64(PARAM(4), 0xff); /* MAIR, normal WB */
	put64(PARAM(5), 1); /* SCTLR.M */
	put64(PARAM(6), DATA);
	put64(PARAM(7), 0x1122334455667788ULL);
	put64(PARAM(8), 0x8877665544332211ULL);
	put64(PAGE, BASE + 2 * PAGE + 3);
	put64(2 * PAGE + 8, BASE + 3 * PAGE + 3);
	put64(3 * PAGE, BASE + TABLE + 3);
	put64(PTE(0), LEAF(BASE));
	put64(PTE(4), LEAF(BASE + 6 * PAGE));
	put64(PTE(5), LEAF(BASE + 8 * PAGE));
}

static struct hkvm_dbt_result mapped(void)
{
	struct hkvm_dbt_input in = { .size = sizeof(fixture), .ram_size = sizeof(fixture),
		.x0 = BASE + PARAM(1), .flags = HKVM_DBT_F_STAGE1, .budget = 128 };

	return run(in, fixture);
}

#define PREPARE(...) do { \
	const uint32_t instructions[] = { __VA_ARGS__ }; \
	prepare(instructions, sizeof(instructions)); \
} while (0)

static void page_tables(void)
{
	struct hkvm_dbt_result r;

	PREPARE(NOP, WFI);
	r = mapped();
	assert(r.reason == HKVM_DBT_WFI && r.steps == 11 && r.walks && !r.fault);
	PREPARE(WFE);
	put64(PARAM(3), 25); /* 39-bit VA, first table is L1 */
	put64(PARAM(1), BASE + 2 * PAGE);
	put64(2 * PAGE + 8, BASE + 0x401); /* 1 GiB block */
	assert(mapped().reason == HKVM_DBT_WFE);
	PREPARE(WFI);
	put64(3 * PAGE, BASE + 0x401); /* 2 MiB block */
	assert(mapped().reason == HKVM_DBT_WFI);
	PREPARE(0xd61f00c0, 0x10000007, WFE); /* br x6; adr x7, . */
	put64(PARAM(6), HIGH + BASE + SETUP + 4);
	r = mapped();
	assert(r.reason == HKVM_DBT_WFE && r.x[7] == HIGH + BASE + SETUP + 4);
	PREPARE(0xd61f00c0);
	put64(PARAM(6), 0x0001000040000000ULL); /* noncanonical */
	assert(mapped().fault == HKVM_DBT_FAULT_ADDRESS);
	PREPARE(WFI);
	put64(PARAM(3), 16 | (1U << 14)); /* 64 KiB */
	assert(mapped().fault == HKVM_DBT_FAULT_CONFIG);
	PREPARE(WFI);
	put64(PARAM(3), 16 | 128); /* EPD0 */
	assert(mapped().fault == HKVM_DBT_FAULT_ADDRESS);
	PREPARE(WFI);
	put64(PARAM(1), 0);
	assert(mapped().fault == HKVM_DBT_FAULT_TABLE);
	PREPARE(WFI);
	put64(PAGE, BASE + 0x401); /* no L0 block */
	assert(mapped().fault == HKVM_DBT_FAULT_DESCRIPTOR);
	PREPARE(WFI);
	put64(3 * PAGE, BASE + PAGE + 0x401); /* misaligned block */
	assert(mapped().fault == HKVM_DBT_FAULT_DESCRIPTOR);
	PREPARE(WFI);
	put64(PTE(0), BASE + 3); /* no AF */
	assert(mapped().fault == HKVM_DBT_FAULT_AF);
	PREPARE(WFI);
	put64(PTE(0), LEAF(0));
	assert(mapped().fault == HKVM_DBT_FAULT_RAM);
	PREPARE(WFI);
	put64(PARAM(4), 0); /* device memory */
	assert(mapped().fault == HKVM_DBT_FAULT_ATTRIBUTE);
	PREPARE(WFI);
	put64(PTE(0), LEAF(BASE) | (1ULL << 53)); /* PXN */
	r = mapped();
	assert(r.reason == HKVM_DBT_FETCH && r.fault == HKVM_DBT_FAULT_PERMISSION);
	PREPARE(WFI);
	put64(PAGE, get64(PAGE) | (1ULL << 59)); /* PXNTable */
	assert(mapped().fault == HKVM_DBT_FAULT_PERMISSION);
	PREPARE(WFI);
	put64(PTE(0), LEAF(BASE) | 64); /* user writable */
	assert(mapped().fault == HKVM_DBT_FAULT_PERMISSION);
	PREPARE(WFI);
	put64(PARAM(5), 1 | (1ULL << 19)); /* WXN */
	assert(mapped().fault == HKVM_DBT_FAULT_PERMISSION);
	put64(PTE(0), LEAF(BASE) | 128);
	assert(mapped().reason == HKVM_DBT_WFI);
}

static void mapped_memory(void)
{
	struct hkvm_dbt_result r;

	PREPARE(0xa90020c7, 0xa94028c9, WFE); /* stp x7,x8; ldp x9,x10 */
	r = mapped();
	assert(r.reason == HKVM_DBT_WFE && r.stores == 1);
	assert(r.x[9] == r.x[7] && r.x[10] == r.x[8]);
	assert(get64(7 * PAGE - 8) == r.x[7] && get64(8 * PAGE) == r.x[8]);
	assert(!get64(7 * PAGE));
	PREPARE(0xa88120c7, WFI); /* stp x7,x8,[x6],#16 */
	put64(PTE(5), get64(PTE(5)) | 128);
	r = mapped();
	assert(r.reason == HKVM_DBT_DATA && r.fault == HKVM_DBT_FAULT_PERMISSION);
	assert(!r.stores && !get64(7 * PAGE - 8) && r.x[6] == DATA && r.info == DATA + 8);
	PREPARE(STORE, LOAD, WFI);
	put64(PARAM(6), DATA + 5);
	r = mapped();
	assert(r.reason == HKVM_DBT_WFI && r.x[9] == r.x[7]);
	assert(fixture[7 * PAGE - 3] == 0x88 && fixture[8 * PAGE] == 0x55);
	PREPARE(STORE, WFI);
	put64(PARAM(5), 3); /* SCTLR.A */
	put64(PARAM(6), DATA + 5);
	assert(mapped().fault == HKVM_DBT_FAULT_ALIGNMENT);
	PREPARE(STORE, WFI);
	put64(3 * PAGE, get64(3 * PAGE) | (1ULL << 62)); /* APTable */
	assert(mapped().fault == HKVM_DBT_FAULT_PERMISSION);
	PREPARE(STORE, LOAD, WFI);
	put64(PARAM(3), get64(PARAM(3)) | (1ULL << 37)); /* TBI0 */
	put64(PARAM(6), 0xab00000000000000ULL | DATA);
	r = mapped();
	assert(r.reason == HKVM_DBT_WFI && r.x[9] == r.x[7]);
	PREPARE(STORE, 0xd50b7426, LOAD, WFI); /* dc zva, x6 */
	memset(fixture + 7 * PAGE - 65, 0xcc, 66);
	r = mapped();
	assert(r.reason == HKVM_DBT_WFI && !r.x[9] && r.stores == 2);
	assert(fixture[7 * PAGE - 65] == 0xcc && fixture[7 * PAGE] == 0xcc);
	for (unsigned int i = 1; i <= 64; i++)
		assert(!fixture[7 * PAGE - i]);
	PREPARE(LDXR, STLXR, 0xc8dffcc9, WFI); /* ldar x9,[x6] */
	r = mapped();
	assert(r.reason == HKVM_DBT_WFI && !r.x[10] && r.x[9] == r.x[7] && r.stores == 1);
	PREPARE(LDXR, 0xd5033f5f, STLXR, LOAD, WFI); /* CLREX */
	r = mapped();
	assert(r.reason == HKVM_DBT_WFI && r.x[10] == 1 && !r.x[9] && !r.stores);
	PREPARE(LDXR, STORE, STLXR, WFI);
	r = mapped();
	assert(r.reason == HKVM_DBT_WFI && r.x[10] == 1 && r.stores == 1);
	PREPARE(LDXR, WFI);
	put64(PARAM(6), DATA + 1);
	assert(mapped().fault == HKVM_DBT_FAULT_ALIGNMENT);
}

static void budget_and_hints(void)
{
	const uint32_t hints[] = { 0xf8a06b30, 0xf89ff000, 0xf9800400, 0xd8000080, WFI };
	const uint32_t reserved[] = { 0xf8a00b30, 0xf8800400, 0xf8c00000 };
	const uint32_t step[] = { NOP, 0x91000400, WFE };
	const uint32_t loop[] = { B_SELF };
	struct hkvm_dbt_input in = { .size = sizeof(step), .ram_size = PAGE,
		.stop_pc = BASE + 4, .budget = HKVM_DBT_MAX_STEPS };
	unsigned char ram[PAGE] = { 0 };
	struct hkvm_dbt_result r;

	memcpy(ram, step, sizeof(step));
	r = run(in, ram);
	assert(r.reason == HKVM_DBT_BREAKPOINT && r.steps == 1 && !r.x[0]);
	assert(r.pc == BASE + 4 && r.insn == step[1]);
	in.budget = 1;
	r = run(in, ram);
	assert(r.reason == HKVM_DBT_BUDGET && r.pc == BASE + 4 && !r.insn);
	in.entry_offset = 4;
	r = run(in, ram);
	assert(r.reason == HKVM_DBT_BREAKPOINT && !r.steps && r.insn == step[1]);
	r = RUN(loop, 0, HKVM_DBT_DEFAULT_STEPS + 1);
	assert(r.reason == HKVM_DBT_BUDGET && r.steps == HKVM_DBT_DEFAULT_STEPS + 1);
	r = RUN(hints, UINT64_MAX, 8);
	assert(r.reason == HKVM_DBT_WFI && r.steps == 4 && r.x[0] == UINT64_MAX);
	assert(!r.stores && !r.fault);
	for (unsigned int i = 0; i < sizeof(reserved) / sizeof(*reserved); i++) {
		r = words(&reserved[i], 4, BASE, 1);
		assert(r.reason == HKVM_DBT_UNSUPPORTED && !r.steps);
	}
}

static void exclusive_pairs(void)
{
	struct hkvm_dbt_result r;

	/* ldaxp x9,x10,[x6]; stlxp w11,x7,x8,[x6]; ldxp x9,x10,[x6] */
	PREPARE(0xc87fa8c9, 0xc82ba0c7, 0xc87f28c9, WFI);
	put64(PARAM(6), DATA - 8);
	r = mapped();
	assert(r.reason == HKVM_DBT_WFI && !r.x[11] && r.stores == 1);
	assert(r.x[9] == r.x[7] && r.x[10] == r.x[8]);
	assert(get64(7 * PAGE - 16) == r.x[7] && get64(7 * PAGE - 8) == r.x[8]);
	PREPARE(0x887f28c9, 0x882b20c7, 0x887f28c9, WFI);
	r = mapped();
	assert(r.reason == HKVM_DBT_WFI && !r.x[11] && r.stores == 1);
	assert(r.x[9] == (uint32_t)r.x[7] && r.x[10] == (uint32_t)r.x[8]);
	PREPARE(0xc87fa8c9, WFI);
	r = mapped();
	assert(r.reason == HKVM_DBT_DATA && r.fault == HKVM_DBT_FAULT_ALIGNMENT);
	PREPARE(LDXR, 0xc82ba0c7, WFI); /* reservation size mismatch */
	put64(PARAM(6), DATA - 8);
	r = mapped();
	assert(r.reason == HKVM_DBT_WFI && r.x[11] == 1 && !r.stores);
	PREPARE(0xc87fa4c9, WFI); /* same destination twice */
	assert(mapped().reason == HKVM_DBT_UNSUPPORTED);
	PREPARE(0xc828a0c7, WFI); /* status overlaps second store register */
	assert(mapped().reason == HKVM_DBT_UNSUPPORTED);
}

static uint32_t branch(unsigned int from, unsigned int to)
{
	return B_SELF | (((to - from) >> 2) & 0x3ffffffU);
}

/* A -> B -> C -> A, where C either overwrites B or changes its mapping.
 * The previously patched A -> B exit must see the new instruction, mapping
 * or access fault, even without an explicit guest cache flush. */
static void patching(void)
{
	uint32_t collision[1026] = { 0 };
	const uint32_t indirect[] = { BR_X0, 0x91002000, 0x17fffffe, WFE };
	struct hkvm_dbt_result r;

	r = RUN(indirect, BASE + 4, 20);
	assert(r.reason == HKVM_DBT_WFE && r.pc == BASE + 12 && r.steps == 4);
	collision[0] = branch(0, 4100);
	collision[1025] = branch(4100, 0);
	r = RUN(collision, 0, 25);
	assert(r.reason == HKVM_DBT_BUDGET && r.pc == BASE + 4100);
	/* These two pages previously evicted each other on every branch. */
	assert(r.translations == 2 && r.patches == 2 && r.linked_hits == 22);
	for (unsigned int mode = 0; mode < 3; mode++) {
		uint32_t store = mode ? 0xf9000107 : 0xb9000107; /* str x7/w7,[x8] */

		PREPARE(0xd61f00c0, store, branch(SETUP + 8, SETUP));
		put64(PARAM(6), BASE + 4 * PAGE);
		put64(6 * PAGE, branch(4 * PAGE, SETUP + 4));
		put64(8 * PAGE, WFE);
		if (!mode) {
			put64(PARAM(7), WFI);
			put64(PARAM(8), BASE + 4 * PAGE);
		} else {
			put64(PTE(3), LEAF(BASE + TABLE));
			put64(PARAM(7), LEAF(BASE + 8 * PAGE) | (mode == 2 ? 1ULL << 53 : 0));
			put64(PARAM(8), BASE + 3 * PAGE + 4 * 8);
		}
		r = mapped();
		assert(r.pc == BASE + 4 * PAGE && r.steps == 15 && r.patches && r.stores == 1);
		if (!mode)
			assert(r.reason == HKVM_DBT_WFI && r.invalidations == 1);
		else if (mode == 1)
			assert(r.reason == HKVM_DBT_WFE && !r.invalidations);
		else
			assert(r.reason == HKVM_DBT_FETCH && r.fault == HKVM_DBT_FAULT_PERMISSION);
	}
}

static void loader_and_slices(void)
{
	/* mov sp,x0; mov x5,sp; bl fn; str w5,[x0]; wfi; fn: ret */
	const uint32_t code[] = { 0x9100001f, 0x910003e5, 0x94000003, 0xb9000005, WFI, 0xd65f03c0 };
	struct hkvm_dbt_input in = { .size = sizeof(code), .ram_size = 2*PAGE,
		.x0 = BASE + PAGE, .budget = 32, .flags = HKVM_DBT_F_PREPARE };
	struct hkvm_dbt_result r;
	unsigned char ram[2 * PAGE] = { 0 };

	memcpy(ram, code, sizeof(code));
	assert(!hosted_dbt_prepare(&in, &r, ram, sizeof(ram), scratch));
	assert(r.pc == BASE && !r.steps && !r.total_steps && !r.stores && !r.reason);
	assert(!r.sp && !r.x[5] && !ram[PAGE] && r.stack_ops == 2 && r.prepared == 4);
	assert(hosted_dbt_resume(scratch, 0, 0) == -EINVAL);
	assert(hosted_dbt_resume(scratch, 10, 3) == -EINVAL);
	assert(!hosted_dbt_resume(scratch, 2, 0));
	assert(r.reason == HKVM_DBT_BUDGET && r.steps == 2 && r.sp == in.x0 && r.x[5] == r.sp);
	assert(!hosted_dbt_resume(scratch, 20, BASE + 12));
	assert(r.reason == HKVM_DBT_BREAKPOINT && r.total_steps == 4 && !r.stores);
	assert(!hosted_dbt_resume(scratch, 20, 0));
	assert(r.reason == HKVM_DBT_WFI && r.total_steps == 5 && r.steps == 1 && r.stores == 1);
	assert(r.prepared_hits >= 3 && ram[PAGE+1] == 0x10);
	memset(ram + PAGE, 0, PAGE);
	r = run(in, ram);
	assert(r.reason == HKVM_DBT_WFI && r.prepared_hits == 4 && r.total_steps == 5);
}

static struct hkvm_dbt_result board_run(uint64_t arg)
{
	struct hkvm_dbt_input in = { .size = sizeof(fixture), .ram_size = sizeof(fixture),
		.x0 = arg, .budget = 128,
		.flags = HKVM_DBT_F_STAGE1 | HKVM_DBT_F_BOARD | HKVM_DBT_F_PREPARE };

	return run(in, fixture);
}

static void virtual_board(void)
{
	/* Wake CPU0, make PPI 27 group 1, enable, set PMR and IGRPEN1,
	 * program CNTV_TVAL and unmask IRQ. WFI advances to the deadline. */
	const uint32_t start[] = {
		0xd2a10001, 0xd2a10162, 0xd2a10143, 0xb900147f,
		0x52800044, 0xb9000024, 0x52a10004, 0xb9008044, 0xb9010044,
		0xd2801fe4, 0xd5184604, 0xd2800024, 0xd518cce4, 0xd518c000,
		0xd2807d05, 0xd51be305, 0xd51be324, 0xd50342ff, WFI, 0xd4200540,
	};
	/* IAR1, mask timer, EOIR1, ELR, ERET */
	const uint32_t handler[] = { 0xd538cc06, 0xd51be33f, 0xd518cc26, 0xd5384027, 0xd69f03e0 };
	const uint32_t tx[] = { 0x52800821, 0x39000001, WFI }; /* A */
	struct hkvm_dbt_result r;

	memset(fixture, 0, sizeof(fixture));
	memcpy(fixture, start, sizeof(start));
	memcpy(fixture + 0x280, handler, sizeof(handler));
	r = board_run(BASE);
	assert(r.reason == HKVM_DBT_BRK && r.irqs == 1 && r.x[6] == 27);
	assert(r.x[7] == BASE + sizeof(start) - 4 && r.pc == r.x[7]);
	memcpy(fixture, tx, sizeof(tx));
	r = board_run(0x09000000);
	assert(r.reason == HKVM_DBT_WFI && r.uart_bytes == 1 && r.uart[0] == 'A');
	r = RUN(tx, 0x09000000, 3);
	assert(r.reason == HKVM_DBT_DATA && !r.uart_bytes);
	r = board_run(0x09001000);
	assert(r.reason == HKVM_DBT_DATA && !r.uart_bytes);
	put64(0, BR_X0);
	r = board_run(0x08000000);
	assert(r.reason == HKVM_DBT_FETCH && !r.uart_bytes);
	PREPARE(0xb90000c7, 0xb94000c9, WFI);
	put64(PARAM(6), BASE + 4*PAGE);
	put64(PTE(4), LEAF(0x09000000) | 4);
	r = board_run(BASE + PARAM(1));
	assert(r.reason == HKVM_DBT_WFI && r.uart_bytes == 1 && r.uart[0] == 0x88);
	put64(PTE(4), LEAF(0x09000000) | 4 | 128);
	r = board_run(BASE + PARAM(1));
	assert(r.fault == HKVM_DBT_FAULT_PERMISSION && !r.uart_bytes);
	put64(PTE(4), LEAF(0x09000000)); /* normal memory cannot alias devices */
	r = board_run(BASE + PARAM(1));
	assert(r.reason == HKVM_DBT_DATA && !r.uart_bytes);
	put64(PTE(4), LEAF(0x09000000) | 4);
	put64(SETUP, LDXR);
	r = board_run(BASE + PARAM(1));
	assert(r.reason == HKVM_DBT_DATA && r.fault == HKVM_DBT_FAULT_ATTRIBUTE);
	put64(SETUP, 0xa90020c7); /* pair */
	r = board_run(BASE + PARAM(1));
	assert(r.reason == HKVM_DBT_DATA && !r.uart_bytes);
	put64(SETUP, 0xd61f00c0); /* br x6 */
	r = board_run(BASE + PARAM(1));
	assert(r.reason == HKVM_DBT_FETCH && r.fault == HKVM_DBT_FAULT_ATTRIBUTE);
	put64(PAGE, 0x08000003);
	r = board_run(BASE + PARAM(1));
	assert(r.fault == HKVM_DBT_FAULT_TABLE);
}

static void firmware_instructions(void)
{
	/* SCVTF, UCVTF, FMOV using D31 and S31, followed by a byte search
	 * reduction with overlapping ADDP operands from the firmware path. */
	const uint32_t code[] = {
		0xd2a00601, 0xd5181041, 0x1e62001f, 0x1e630001, 0x9e6603e2, 0x9e660023,
		0x1e27001f, 0x1e2603e4, 0x9e6603e5, 0x4e040c00, 0x6e208c01, 0x4e211c02,
		0x4e22bc42, 0x4ee2bc42, 0x4e083c46, WFI,
	};
	struct hkvm_dbt_result r = RUN(code, 0x80000000, 20);

	assert(r.reason == HKVM_DBT_WFI && r.x[2] == 0xc1e0000000000000ULL);
	assert(r.x[3] == 0x41e0000000000000ULL && r.x[4] == 0x80000000 && r.x[5] == r.x[4]);
	assert(r.x[6] == 0x0001000100010000ULL);
	r = RUN(code, 0xffffffff, 20);
	assert(r.x[2] == 0xbff0000000000000ULL && r.x[3] == 0x41efffffffe00000ULL);
	assert(r.x[6] == 0xfdfdfdfdfdfdfdfcULL);
	r = RUN(code, 0, 20);
	assert(!r.x[2] && !r.x[3] && !r.x[6]);
	r = words(code + 2, 4, 0, 1);
	assert(r.reason == HKVM_DBT_STATE && !r.steps);
}

static void alpine_login(void)
{
	/* musl on Alpine 3.22 uses INS with both source and destination in
	 * the high register bank. Verify preservation, aliasing and shifts. */
	const uint32_t code[] = {
		0xd2a00601, 0xd5181041, 0x9e67001e, 0x9e67003f,
		0x6e0307df, 0x9e6603e2, 0x6e0a07ff, 0x9e6603e3,
		0x2e200bff, 0x9e6603e4, 0x2f2807ff, 0x9e6603e5, WFI,
	};
	const uint32_t invalid[] = { 0x6e000400, 0x6e100400, 0x0e080400, 0x2f400400 };
	struct hkvm_dbt_result r = RUN(code, 0xab, 16);
	unsigned int i;

	assert(r.reason == HKVM_DBT_WFI && r.x[2] == 0x30ab00);
	assert(r.x[3] == 0xab000030ab00ULL && r.x[4] == 0xab000000ab3000ULL);
	assert(!r.x[5]);
	r = words(code + 4, 4, 0, 1);
	assert(r.reason == HKVM_DBT_STATE && !r.steps);
	for (i = 0; i < sizeof(invalid) / sizeof(*invalid); i++)
		assert(words(invalid + i, 4, 0, 1).reason == HKVM_DBT_UNSUPPORTED);
}

static void alpine_scalar_fp(void)
{
	/* dhcpcd converts milliseconds from a scalar lane and halves a lease
	 * with UCVTF #1. BusyBox dd also converts two 64-bit counters. */
	const uint32_t code[] = {
		0xd2a00601, 0xd5181041, 0x1e27000f, 0x7e21d9e0, 0x52a88f42,
		0x1e27005f, 0x1e3f1800, 0x1e22c000, 0x9e790003, 0x1e43fc1a,
		0x1e790344, 0x9e63000f, 0x9e67001f, 0x7e61dbff, 0x1e6f1bff,
		0x9e7903e5, 0xd53b4426, WFI,
	};
	const uint32_t high[] = {
		0xd2a00601, 0xd5181041, 0x9e670000, 0x9eaf0020, 0x9eae0002, 0x9e660003, WFI,
	};
	const uint32_t reserved[] = { 0xd2a00601, 0xd5181041, 0x1e430000, WFI };
	struct hkvm_dbt_result r = RUN(code, 2000, 20);

	assert(r.reason == HKVM_DBT_WFI && r.x[3] == 2 && r.x[4] == 1000);
	assert(r.x[5] == 1 && !r.x[6]);
	r = RUN(code, 3501, 20);
	assert(r.reason == HKVM_DBT_WFI && r.x[3] == 3 && r.x[4] == 1750);
	assert(r.x[5] == 1 && r.x[6] == 16); /* IXC */
	r = RUN(code, 0, 20);
	assert(r.reason == HKVM_DBT_WFI && !r.x[5] && r.x[6] == 1); /* 0/0, IOC */
	r = RUN(high, 0x123456789abcdef0ULL, 8);
	assert(r.reason == HKVM_DBT_WFI && r.x[2] == 0x300000 && r.x[3] == 0x123456789abcdef0ULL);
	r = RUN(reserved, 0, 8);
	assert(r.reason == HKVM_DBT_UNSUPPORTED && r.steps == 2);
	r = words(code + 3, 4, 0, 1);
	assert(r.reason == HKVM_DBT_STATE && !r.steps);
}

static void serial_slices(void)
{
	const uint32_t code[] = { 0xb9401804, 0xb9400005, 0xb9000005, 0xb9401806, WFI };
	struct hkvm_dbt_input in = { .flags = HKVM_DBT_F_BOARD | HKVM_DBT_F_PREPARE,
		.x0 = 0x09000000, .ram_size = PAGE, .size = sizeof(code), .budget = 20 };
	struct hkvm_dbt_rx input = { .size = 1, .data = { 'H' } };
	unsigned char ram[PAGE] = {0};
	struct hkvm_dbt_result r;

	memcpy(ram, code, sizeof(code));
	assert(!hosted_dbt_prepare(&in, &r, ram, PAGE, scratch));
	assert(!hosted_dbt_receive(scratch, &input));
	assert(!hosted_dbt_resume(scratch, 20, 0));
	assert(r.reason == HKVM_DBT_WFI && r.x[4] == 0xc0 && r.x[5] == 'H');
	assert(r.x[6] == 0x90 && r.uart_bytes == 1 && r.uart[0] == 'H');
	tested++;
}

static unsigned int read_blob(const char *name, unsigned char *p, unsigned int capacity)
{
	FILE *f = fopen(name, "rb");
	unsigned int size;

	if (!f) {
		perror(name);
		exit(1);
	}
	size = fread(p, 1, capacity, f);
	if (!size || fgetc(f) != EOF || ferror(f)) {
		fprintf(stderr, "%s is empty, unreadable or larger than %u bytes\n", name, capacity);
		exit(1);
	}
	fclose(f);
	return size;
}

static void image(const char *name, const char *dtb, unsigned int budget)
{
	struct hkvm_dbt_input in = { .ram_size = HKVM_DBT_DEFAULT_RAM, .budget = budget,
		.x0 = BASE + DTB_OFFSET, .flags = flags, .stop_pc = stop_pc };
	struct hkvm_dbt_result result;
	unsigned char *ram = calloc(1, in.ram_size);

	assert(ram);
	in.size = read_blob(name, ram, DTB_OFFSET);
	if (dtb)
		in.size = DTB_OFFSET + read_blob(dtb, ram + DTB_OFFSET, DTB_SIZE);
	if (hosted_dbt_validate(&in)) {
		fprintf(stderr, "Invalid image size or budget\n");
		exit(1);
	}
	result = run(in, ram);
	dump(&result);
	free(ram);
	if (stop_pc && (result.reason != HKVM_DBT_BREAKPOINT || result.pc != stop_pc)) {
		fprintf(stderr, "Requested guest breakpoint %#llx was not reached\n", (__u64)stop_pc);
		exit(1);
	}
}

int main(int argc, char **argv)
{
	const char *blob = NULL, *dtb = NULL;
	unsigned int budget = HKVM_DBT_DEFAULT_STEPS;

	for (int i = 1; i < argc; i++) {
		const char *arg = argv[i];

		if (!strcmp(arg, "--stage1")) {
			flags |= HKVM_DBT_F_STAGE1;
			continue;
		}
		if (!strcmp(arg, "--board")) {
			flags |= HKVM_DBT_F_BOARD | HKVM_DBT_F_STAGE1 | HKVM_DBT_F_EXCEPTIONS;
			continue;
		}
		if (!strcmp(arg, "--prepare")) {
			flags |= HKVM_DBT_F_PREPARE;
			continue;
		}
		if (++i == argc)
			goto usage;
		if (!strcmp(arg, "--image"))
			blob = argv[i];
		else if (!strcmp(arg, "--dtb"))
			dtb = argv[i];
		else if (!strcmp(arg, "--until")) {
			char *end;

			errno = 0;
			stop_pc = strtoull(argv[i], &end, 0);
			if (errno || *end || !stop_pc || (stop_pc & 3) || argv[i][0] == '-')
				goto usage;
		} else if (!strcmp(arg, "--budget")) {
			char *end;
			unsigned long value = strtoul(argv[i], &end, 0);

			if (*end || !value || value > HKVM_DBT_MAX_STEPS)
				goto usage;
			budget = value;
		} else {
			goto usage;
		}
	}
	if ((dtb || flags || stop_pc || budget != HKVM_DBT_DEFAULT_STEPS) && !blob)
		goto usage;
	scratch = malloc(hosted_dbt_scratch_size());
	assert(scratch);
	invalid_input();
	basics();
	page_tables();
	mapped_memory();
	budget_and_hints();
	exclusive_pairs();
	patching();
	loader_and_slices();
	virtual_board();
	firmware_instructions();
	alpine_scalar_fp();
	alpine_login();
	serial_slices();
	if (blob)
		image(blob, dtb, budget);
	printf("PASS DBT %u runs (userspace)\n", tested);
	free(scratch);
	return 0;
usage:
	fprintf(stderr, "usage: %s [--image Image [--stage1] [--board] [--prepare] [--until VA] [--dtb DTB] [--budget N]]\n", argv[0]);
	return 2;
}
