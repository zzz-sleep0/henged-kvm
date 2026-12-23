// SPDX-License-Identifier: GPL-2.0-only
/* Exercise the translation boundary without any guest cooperation. */
#include <assert.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../loader/ko-hosted/dbt-internal.h"
#include "../loader/ko-hosted/henge/classify.h"

#include "../loader/ko-hosted/henge/neon.h"

#include "../loader/ko-hosted/henge/state.h"

#define BASE HKVM_DBT_BASE
#define WFI 0xd503207fU
#define NOP 0xd503201fU
#define READ 0x00200000U
#define IRQ (1ULL << 27)

static struct dbt *cpu;
static unsigned char ram[DBT_PAGE];
static struct hkvm_dbt_result r;

static void prepare(const __u32 *words, unsigned int bytes)
{
	struct hkvm_dbt_input in = { .ram_size = sizeof(ram), .size = bytes,
		.flags = HKVM_DBT_F_PREPARE, .budget = 100 };

	memset(ram, 0, sizeof(ram));
	memcpy(ram, words, bytes);
	assert(!hosted_dbt_prepare(&in, &r, ram, sizeof(ram), cpu));
	assert(r.pc == BASE && !r.total_steps && !r.local_steps && !r.stores);
	assert(!memcmp(ram, words, bytes));
}

static void run(unsigned int count, unsigned int why)
{
	assert(!hosted_dbt_resume(cpu, count, 0));
	if (r.reason != why)
		fprintf(stderr, "pc=%#llx word=%#x steps=%u expected=%u got=%u\n",
			r.pc, r.insn, r.steps, why, r.reason);
	assert(r.reason == why);
}

static void local_fields(void)
{
	static const __u32 fields[] = {
		0xd518d080, 0xd51bd040, 0xd51bd060, 0xd518d020, 0xd5184100,
		0xd5184000, 0xd5184020, 0xd5185200, 0xd5186000, 0xd518c000,
		0xd5187400, 0xd5185100, 0xd5185120, 0xd51a0000, 0xd5100240,
	};
	struct dbt *first = cpu, *other = malloc(hosted_dbt_scratch_size());
	struct hkvm_dbt_result out;
	unsigned char page[DBT_PAGE] = {0};
	const __u32 code[] = {
		0xd518d092, 0xd538d09e, 0xd51bd05e, 0xd53bd05d, 0xd51bd05f,
		0xd53bd043, 0xd5384244, 0xd51b4200, 0xd53b4205, WFI,
	};
	const struct hkvm_dbt_input in = { .ram_size = sizeof(page), .size = sizeof(code), .budget = 10 };
	unsigned int i;

	assert(other);
	for (i = 0; i < sizeof(fields)/sizeof(fields[0]); i++) {
		__u32 w[] = { fields[i], fields[i] | READ | 1, fields[i] | 31, fields[i] | READ | 2, WFI };

		prepare(w, sizeof(w));
		r.x[0] = 0x12345678;
		r.x[2] = ~0ULL;
		r.x[30] = 0x4433;
		r.sp = 0x8822;
		r.nzcv = 7;
		run(8, HKVM_DBT_WFI);
		assert(r.x[1] == (fields[i] == 0xd518c000 ? 0x12345000 : 0x12345678));
		assert(!r.x[2] && r.sp == 0x8822 && r.x[30] == 0x4433 && r.nzcv == 7);
		assert(r.steps == 4 && r.local_steps == 4 && r.translations == 1);
		assert(!memcmp(w, ram, sizeof(w)));
	}
	prepare(code, sizeof(code));
	assert(!cpu->tpidr_el1 && r.prepared == 1);
	r.x[18] = 0x123456789abcdef0ULL;
	r.x[0] = 0xfedcba9876543210ULL;
	assert(!hosted_dbt_resume(cpu, 10, BASE + 12));
	assert(r.reason == HKVM_DBT_BREAKPOINT && r.local_steps == 3);
	assert(cpu->tpidr_el1 == r.x[18] && cpu->tpidr_el0 == r.x[18]);
	memcpy(page, code, sizeof(code));
	assert(!hosted_dbt_prepare(&in, &out, page, sizeof(page), other));
	out.x[18] = 23;
	assert(!hosted_dbt_resume(other, 10, 0));
	assert(out.reason == HKVM_DBT_WFI && other->tpidr_el1 == 23 && out.x[29] == 23);
	assert(cpu == first && cpu->tpidr_el1 == r.x[18]);
	run(10, HKVM_DBT_WFI);
	assert(r.x[29] == r.x[18] && r.x[30] == r.x[18]);
	assert(r.x[3] == 0 && r.x[4] == 4 && r.x[5] == 0x70000000 && r.nzcv == 7);
	assert(r.local_steps == 9 && r.total_steps == 9);
	free(other);
}

static void privilege(void)
{
	const __u32 code[] = { 0xd51bd040, 0xd53bd061, 0xd51bd062, 0xd538d083, WFI };
	const __u32 denied[] = { 0xd538d081, 0xd5384101, 0xd538c001, 0xd5384241,
		0xd51b4221, 0xd5382001, 0xd5184001, 0xd5184021, 0xd518c001, 0xd51bd061,
		0xd5187401, 0xd5387401, 0xd5185101, 0xd5385101, 0xd5185121, 0xd5385121,
		0xd5181041, 0xd5381041 };
	const __u32 slow[] = { 0xd5182000, 0xd5181000, 0xd5184240, 0xd53be040,
		0xd503207f, 0xd4000002, 0xd4000003, 0xd69f03e0, 0xd508871f };
	unsigned int i;

	prepare(code, sizeof(code));
	cpu->user = true;
	r.current_el = 0;
	cpu->tpidrro_el0 = 0x4096;
	r.x[0] = 76;
	run(10, HKVM_DBT_SYSREG);
	assert(r.pc == BASE + 8 && r.x[1] == 0x4096 && cpu->tpidr_el0 == 76);
	assert(cpu->tpidrro_el0 == 0x4096 && r.local_steps == 2 && r.insn == code[2]);
	for (i = 0; i < sizeof(denied)/sizeof(denied[0]); i++) {
		prepare(&denied[i], 4);
		cpu->user = true;
		r.current_el = 0;
		r.x[1] = 0x6789;
		run(1, HKVM_DBT_SYSREG);
		assert(!r.local_steps && !r.steps && r.pc == BASE && r.x[1] == 0x6789);
		assert(!cpu->vbar && !cpu->spsr && !cpu->elr && !cpu->tpidrro_el0);
	}
	{
		struct hv_patch patch;

		assert(hv_translate_sysreg(0xd503205f, &patch) == HV_INLINE);
		assert(patch.effect == HV_LOCAL_EVENT && !patch.value);
		assert(hv_translate_sysreg(0xd50320bf, &patch) == HV_INLINE);
		assert(patch.effect == HV_LOCAL_EVENT && patch.value == 1);
		for (i = 0; i < sizeof(slow)/sizeof(slow[0]); i++)
			assert(hv_translate_sysreg(slow[i], &patch) == HV_SLOW);
	}
}

static void clear_exclusive(void)
{
	const __u32 branch[] = {
		0x14000002, 0x94000002, /* B, BL to BASE + 12 */
		0xd61f03c0, 0xd63f03c0, 0xd65f03c0 /* BR, BLR, RET via x30 */
	};
	__u32 code[] = { 0xd5033f5f, 0xd63f03c0, 0x91000400, WFI };
	unsigned int i;

	for (i = 0; i < 16; i++) {
		unsigned int form = i % (sizeof(branch) / sizeof(branch[0]));

		code[0] = 0xd503305f | (i << 8);
		code[1] = branch[form];
		prepare(code, sizeof(code));
		cpu->user = i & 1;
		r.current_el = !cpu->user;
		cpu->exclusive_offset = 0x12345678;
		cpu->exclusive_bytes = 8;
		r.x[30] = BASE + 12;
		r.nzcv = 9;
		run(2, HKVM_DBT_BUDGET);
		assert(!cpu->exclusive_bytes && cpu->exclusive_offset == 0x12345678);
		assert(r.pc == BASE + 12 && r.steps == 2 && r.nzcv == 9 && !r.stores);
		assert(r.x[30] == BASE + ((form == 1 || form == 3) ? 8 : 12));
#ifdef HENGE_A64_TEST
		assert(r.generated_runs == 1 && r.generated_steps == 2 && !r.fallback_steps);
#elif !defined(HENGE_REFERENCE)
		assert(r.fused_runs == 1 && r.fused_steps == 2 && !r.fallback_steps);
#else
		assert(r.fallback_steps == 2);
#endif
	}
	code[1] = 0xd63f03c0;
	prepare(code, sizeof(code));
	cpu->exclusive_bytes = 8;
	r.x[30] = BASE + 12;
	assert(!hosted_dbt_resume(cpu, 2, BASE));
	assert(r.reason == HKVM_DBT_BREAKPOINT && cpu->exclusive_bytes == 8);
	assert(!hosted_dbt_resume(cpu, 2, BASE + 4));
	assert(r.reason == HKVM_DBT_BREAKPOINT && !cpu->exclusive_bytes);
	assert(r.pc == BASE + 4 && r.x[30] == BASE + 12);
	r.x[30] = BASE + DBT_PAGE;
	run(2, HKVM_DBT_FETCH);
	assert(r.pc == BASE + DBT_PAGE && r.x[30] == BASE + 8 && r.steps == 1);
}

static void selector_and_debug(void)
{
	const __u32 code[] = {
		0xd51a0000, 0xd5100241, /* MSR CSSELR_EL1, x0 / MDSCR_EL1, x1 */
		0xd53a0002, 0xd5300243, WFI
	};
	unsigned int i;

	prepare(code, sizeof(code));
	r.x[0] = 5;
	r.x[1] = 0x8000;
	run(5, HKVM_DBT_WFI);
	assert(cpu->csselr == 5 && cpu->mdscr == 0x8000);
	assert(r.x[2] == 5 && r.x[3] == 0x8000 && r.steps == 4);
	assert(r.local_steps == 4);
#ifdef HENGE_A64_TEST
	assert(r.generated_runs == 1 && r.generated_steps == 4 && !r.fallback_steps);
#elif !defined(HENGE_REFERENCE)
	assert(r.fused_runs == 2 && r.fused_steps == 4 && !r.fallback_steps);
#endif
	/* Reuse the warmed block with a different EL. Neither register is EL0 TLS. */
	cpu->user = true;
	r.current_el = 0;
	r.x[0] = r.x[1] = 0;
	for (i = 0; i < 4; i++) {
		r.pc = BASE + 4 * i;
		run(5, HKVM_DBT_SYSREG);
		assert(!r.steps && r.pc == BASE + 4 * i && r.insn == code[i]);
		assert(cpu->csselr == 5 && cpu->mdscr == 0x8000);
		assert(r.x[2] == 5 && r.x[3] == 0x8000);
	}
	cpu->user = false;
	r.current_el = 1;
	r.pc = BASE + 8;
	cpu->csselr = 2;
	cpu->mdscr = 0;
	run(3, HKVM_DBT_WFI);
	assert(r.x[2] == 2 && !r.x[3]);
}

static void context_transfers(void)
{
	const __u32 context[] = {
		0xd5184020, 0xd5184001, 0xd5185202, 0xd5186003, /* ELR SPSR ESR FAR */
		0xd5384024, 0xd5384005, 0xd5385206, 0xd5386007, WFI
	};
	const __u32 masked[] = {
		0xd51bd040, 0xd51b4401, 0xd51b443f, /* TPIDR_EL0 FPCR FPSR */
		0xd53bd05f, 0xd53b4402, 0xd53b4422, WFI
	};

	prepare(context, sizeof(context));
	r.x[0] = BASE + 128;
	r.x[1] = 5;
	r.x[2] = 0x96000004;
	r.x[3] = BASE + 256;
	run(10, HKVM_DBT_WFI);
	assert(r.local_steps == 8 && !memcmp(r.x, r.x + 4, 4 * sizeof(r.x[0])));
#ifdef HENGE_A64_TEST
	assert(r.generated_runs == 1 && r.generated_steps == 8 && !r.fallback_steps);
#elif !defined(HENGE_REFERENCE)
	assert(r.fused_runs == 2 && r.fused_steps == 8 && !r.fallback_steps);
#endif
	prepare(context, sizeof(context));
	r.x[0] = 32;
	r.x[1] = 5;
	r.x[2] = 42;
	assert(!hosted_dbt_resume(cpu, 10, BASE + 8));
	assert(r.reason == HKVM_DBT_BREAKPOINT && r.steps == 2);
	assert(cpu->elr == 32 && cpu->spsr == 5 && !r.esr);
	cpu->elr = 64;
	run(10, HKVM_DBT_WFI);
	assert(r.x[4] == 64 && r.x[6] == 42);

	prepare(masked, sizeof(masked));
	r.x[0] = 33;
	r.x[1] = ~0ULL;
	cpu->fpsr = 8;
	cpu->cpacr = 0;
	run(10, HKVM_DBT_STATE);
	assert(r.steps == 1 && r.pc == BASE + 4 && cpu->tpidr_el0 == 33);
	assert(!cpu->fpcr && cpu->fpsr == 8);
	cpu->cpacr = 3U << 20;
	run(10, HKVM_DBT_WFI);
	assert(cpu->fpcr == HV_FPCR_MASK && !cpu->fpsr && !r.x[2]);
}

static void private_sysregs(void)
{
	const __u32 code[] = {
		0xd5187400, 0xd5387403, /* PAR */
		0xd5185101, 0xd5385104, /* AFSR0 */
		0xd5185122, 0xd5385125, /* AFSR1 */
		0xd5181046, /* CPACR_EL1 closes the block */
		0xd5381047, 0xd53b4408, WFI /* CPACR_EL1, FPCR */
	};
	struct hv_patch patch;

	assert(hv_translate_sysreg(code[6], &patch) == HV_RECHECK);
	prepare(code, sizeof(code));
	r.x[0] = 0x12345000;
	r.x[1] = 11;
	r.x[2] = 22;
	r.x[6] = 3U << 20;
	cpu->fpcr = 1U << 22;
	run(10, HKVM_DBT_WFI);
	assert(r.x[3] == r.x[0] && r.x[4] == 11 && r.x[5] == 22);
	assert(cpu->par == r.x[0] && cpu->afsr0 == 11 && cpu->afsr1 == 22);
	assert(r.x[7] == r.x[6] && r.x[8] == cpu->fpcr && r.local_steps == 9);
#ifdef HENGE_A64_TEST
	assert(r.generated_steps == 9 && !r.fallback_steps);
#elif !defined(HENGE_REFERENCE)
	assert(r.fused_steps == 8 && r.fallback_steps == 1);
#endif
	/* Re-enter the cached successor after the owner revokes FP access. */
	r.pc = BASE + 7 * 4;
	cpu->cpacr = 0;
	r.x[8] = 99;
	run(3, HKVM_DBT_STATE);
	assert(r.pc == BASE + 8 * 4 && r.steps == 1 && !r.x[7] && r.x[8] == 99);
}

static void fp_state(void)
{
	const __u32 f[] = { 0xd51b4400, 0xd53b4401, 0xd51b4420, 0xd53b4422,
		0xd51b441f, 0xd53b4412, 0xd51b443f, 0xd53b443e, WFI };
	const __u32 mixed[] = { 0xd53b4220, 0xd51b4400, 0xd538d081, WFI };
	const __u32 rev[] = { 0xd53b4420, 0xd518d080, WFI };
	const __u32 change[] = { 0xd51b4400, 0xd518105f, 0xd53b4401, WFI };
	const __u32 faults[] = { 0xd53b441f, 0xd51b443f, 0x6e0307df, 0x1e202800,
		0x9e660001, 0x4e011c02, 0x3dc00000, 0xad000400, 0x4cdf001e, 0x9c000000 };
	const __u32 retry[] = { 0xd53b4401, WFI };
	const __u32 handler[] = { 0xd5181042, 0xd5033fdf, 0xd69f03e0 };
	unsigned int user, fpen, i;

	prepare(f, sizeof(f));
	for (user = 0; user < 2; user++) {
		for (fpen = 0; fpen < 4; fpen++) {
			bool ok = fpen == 3 || (!user && fpen == 1);

			r.pc = BASE;
			r.current_el = !user;
			cpu->user = user;
			cpu->cpacr = fpen << 20;
			cpu->fpcr = 1U << 22;
			cpu->fpsr = 2;
			r.x[0] = ~0ULL;
			r.x[1] = r.x[2] = r.x[18] = r.x[30] = 42;
			r.nzcv = 11;
			run(10, ok ? HKVM_DBT_WFI : HKVM_DBT_STATE);
			assert(r.translations == 1 && r.x[0] == ~0ULL && r.nzcv == 11);
			if (ok) {
				assert(!cpu->fpcr && !cpu->fpsr && r.steps == 8);
				assert(r.x[1] == 0x07c00000 && r.x[2] == 0x0800009f);
				assert(!r.x[18] && !r.x[30]);
			} else {
				assert(!r.steps && r.pc == BASE && r.insn == f[0]);
				assert(cpu->fpcr == (1U << 22) && cpu->fpsr == 2 && r.x[1] == 42);
			}
		}
	}
	assert(r.local_steps == 24);
#ifndef HENGE_REFERENCE
	assert(r.generated_steps + r.fused_steps == 24 && !r.fallback_steps);
#endif
	prepare(mixed, sizeof(mixed));
	cpu->user = true;
	r.current_el = 0;
	cpu->fpcr = 1U << 22;
	cpu->cpacr = 3U << 20;
	run(4, HKVM_DBT_SYSREG);
	assert(!r.steps && r.pc == BASE && cpu->fpcr == (1U << 22));
	r.sctlr = 1U << 9;
	cpu->cpacr = 1U << 20;
	run(4, HKVM_DBT_STATE);
	assert(r.steps == 1 && r.pc == BASE + 4 && cpu->fpcr == (1U << 22));
	r.pc = BASE;
	cpu->cpacr = 3U << 20;
	run(4, HKVM_DBT_SYSREG);
	assert(r.steps == 2 && r.pc == BASE + 8 && !cpu->fpcr);
	prepare(rev, sizeof(rev));
	cpu->fpsr = 8;
	run(5, HKVM_DBT_STATE); /* EL1 privilege must not hide FPEN. */
	assert(!r.steps && r.pc == BASE && !cpu->tpidr_el1);
	cpu->cpacr = 3U << 20;
	cpu->user = true;
	r.current_el = 0;
	run(5, HKVM_DBT_SYSREG);
	assert(r.steps == 1 && r.x[0] == 8 && !cpu->tpidr_el1);
	prepare(change, sizeof(change));
	cpu->cpacr = 1U << 20;
	r.x[0] = 1U << 22;
	run(5, HKVM_DBT_STATE);
	assert(r.pc == BASE + 8 && r.steps == 2 && !cpu->cpacr && cpu->fpcr == r.x[0]);
	for (i = 0; i < sizeof(faults) / sizeof(faults[0]); i++) {
		prepare(&faults[i], 4);
		cpu->flags |= HKVM_DBT_F_EXCEPTIONS;
		cpu->user = i & 1;
		r.current_el = !cpu->user;
		cpu->vbar = BASE;
		cpu->fpsr = 8;
		r.far = 42;
		r.sp = 73;
		cpu->sp_el1 = 55;
		run(1, HKVM_DBT_BUDGET);
		assert(r.pc == BASE + ((i & 1) ? 0x400 : 0x200));
		assert(cpu->elr == BASE && r.esr == 0x1fe00000 && r.far == 42 && !r.fault);
		assert(!r.steps && !r.total_steps && !r.stores && !r.neon_steps && !r.local_steps);
		assert((cpu->spsr & 15) == ((i & 1) ? 0 : 5) && cpu->fpsr == 8);
		assert(!cpu->user && r.current_el && r.sp == ((i & 1) ? 55 : 73));
	}
	prepare(retry, sizeof(retry));
	cpu->flags |= HKVM_DBT_F_EXCEPTIONS;
	cpu->vbar = BASE;
	cpu->fpcr = 1U << 24;
	r.x[2] = 1U << 20;
	memcpy(ram + 0x200, handler, sizeof(handler));
	run(8, HKVM_DBT_WFI);
	assert(r.x[1] == (1U << 24) && r.steps == 4 && r.pc == BASE + 4);
	assert(cpu->elr == BASE && r.esr == 0x1fe00000);
	puts("PASS FPCR/FPSR masks, all FPEN levels, mixed permissions, synchronous FP traps and retry");
}

static void unmask(void)
{
	const __u32 code[] = { 0xd50342df, 0xd53b4221, 0xd50342ff, 0xd2800022, WFI };
	const __u32 reg[] = { 0xd51b4220, 0xd2800022, WFI };
	unsigned int i;

	for (i = 0; i < 2; i++) {
		HvGic *g = &cpu->ledger.gic;
		unsigned int n = i ? 1 : 3;

		prepare(i ? reg : code, i ? sizeof(reg) : sizeof(code));
		cpu->flags |= HKVM_DBT_F_BOARD;
		cpu->vbar = BASE;
		hv_gicv3_init(g);
		g->waker = 0;
		g->ctlr = 2;
		g->group[0] = g->enabled[0] = g->latch[0] = IRQ;
		g->igrpen[1] = 1;
		g->pmr = 255;
		write_le(ram + 0x280, 4, NOP);
		run(n + 1, HKVM_DBT_BUDGET);
		assert(r.pc == BASE + 0x284 && cpu->elr == BASE + n * 4 && !r.x[2]);
		assert(r.irqs == 1 && !(cpu->spsr & 0x80) && cpu->ledger.daif == 0x3c0);
		assert(r.local_steps == n && (i || r.x[1] == 0x3c0));
	}
	prepare(code, sizeof(code));
	cpu->user = true;
	r.current_el = 0;
	run(5, HKVM_DBT_STATE);
	assert(r.pc == BASE && !r.steps);
	r.sctlr = 1U << 9;
	run(5, HKVM_DBT_WFI);
	assert(cpu->ledger.daif == 0x340 && r.x[2] == 1);
}

#if HV_NATIVE_NEON
static void neon_permissions(void)
{
	const __u32 code[] = { 0x6e0307df, 0x4e010282, 0x4e010282, 0x6e0307df, WFI };
	const __u32 forbidden[] = { 0xd503207f, 0xd5181000, 0xd5384240, 0xf9000020,
		0x2e004000, 0x6e000400, 0x0ee08400, 0x0e080400, 0x4e208400 ^ 0x8000 };
	unsigned char saved[32][16];
	unsigned int i;

	for (i = 0; i < sizeof(forbidden) / sizeof(forbidden[0]); i++)
		assert(!hv_translate_neon(forbidden[i]));
	prepare(code, sizeof(code));
	cpu->vec[30][0] = 237;
	cpu->vec[31][0] = 55;
	for (i = 0; i < 16; i++) {
		cpu->vec[1][i] = (i * 2);
		cpu->vec[20][i] = 41 + i;
	}
	memcpy(saved, cpu->vec, sizeof(saved));
	for (i = 0; i < 3; i++) {
		cpu->cpacr = i << 20;
		cpu->user = i == 1;
		r.current_el = !cpu->user;
		run(5, HKVM_DBT_STATE);
		assert(r.pc == BASE && r.insn == code[0] && !r.neon_steps && !r.neon_runs);
		assert(!memcmp(saved, cpu->vec, sizeof(saved)));
	}
	cpu->cpacr = 1 << 20;
	assert(!hosted_dbt_resume(cpu, 5, BASE + 8));
	assert(r.reason == HKVM_DBT_BREAKPOINT && r.steps == 2 && r.pc == BASE + 8);
	assert(r.insn == code[2] && r.neon_steps == 2 && r.neon_runs == 1);
	assert(cpu->vec[31][1] == 237 && cpu->vec[31][0] == 55);
	for (i = 0; i < 16; i++)
		assert(cpu->vec[2][i] == (i < 8 ? 41 + i * 2 : 0));
	cpu->user = true;
	r.current_el = 0;
	run(1, HKVM_DBT_STATE);
	assert(r.pc == BASE + 8 && !r.steps && r.neon_runs == 1);
	cpu->cpacr = 3 << 20;
	run(1, HKVM_DBT_BUDGET);
	assert(r.steps == 1 && r.neon_steps == 3 && r.neon_runs == 2);
	run(5, HKVM_DBT_WFI);
	assert(r.steps == 1 && r.total_steps == 4 && r.neon_steps == 4 && r.neon_runs == 3);
	assert(!memcmp(code, ram, sizeof(code)));
}
#endif

static void run_boundaries(void)
{
	const __u32 fields[] = {
		0xd2955542, 0xf2b77762, 0xd51bd042, /* mov x2,#0xbbbbaaaa; msr tpidr_el0,x2 */
		0xd53bd052, 0xd518d092, /* mrs x18,tpidr_el0; msr tpidr_el1,x18 */
		0xd518d09f, 0xd538d09e, /* msr tpidr_el1,xzr; mrs x30,tpidr_el1 */
		0xd53bd05d, 0x91001ff2, /* mrs x29,tpidr_el0; add x18,sp,#7 */
		0x91001e5f, 0xd51bd052, /* add sp,x18,#7; msr tpidr_el0,x18 */
		WFI,
	};
	const __u32 loop[] = { 0x11000c00, 0xf1000421, 0x54ffffc1, WFI };
	const __u32 aliases[] = { 0x91000400, 0x35000040, 0xd2800081, WFI };
	const __u32 deny[] = { 0xd53bd040, 0xd518d080, WFI };
	const __u32 link[] = { 0xd63f03c0, 0xd2800041, WFI }; /* blr x30 */
	const __u32 mask[] = { 0xd518c000, 0xd538c001, 0xd51b4220, 0xd53b4222, WFI };
	const __u32 middle[] = { 0x91000400, 0x31000421, 0x54ffffc1, WFI };

	prepare(fields, sizeof(fields));
	r.sp = 0xfff0;
	r.x[30] = 0xff;
	run(16, HKVM_DBT_WFI);
	assert(r.x[2] == 0xbbbbaaaa && r.x[29] == r.x[2] && !r.x[30]);
	assert(r.sp == 0xfffe && r.x[18] == 0xfff7 && cpu->tpidr_el0 == 0xfff7 && !cpu->tpidr_el1);
	assert(r.steps == 11 && r.local_steps == 7);
#ifdef HENGE_A64_TEST
	assert(r.generated_steps == 11 && r.generated_runs == 1 && !r.fallback_steps);
#elif !defined(HENGE_REFERENCE)
	assert(r.fused_steps == 11 && r.fused_runs == 5 && !r.fallback_steps);
#endif
	prepare(fields, sizeof(fields));
	r.x[2] = ~0ULL;
	assert(!hosted_dbt_resume(cpu, 16, BASE + 4));
	assert(r.reason == HKVM_DBT_BREAKPOINT && r.steps == 1 && r.x[2] == 0xaaaa);
	assert(!r.generated_steps && !r.fused_steps && !cpu->tpidr_el0);
	r.x[2] = 0x55; /* a debugger can alter the old destination before MOVK */
	run(2, HKVM_DBT_BUDGET);
	assert(r.x[2] == 0xbbbb0055 && cpu->tpidr_el0 == r.x[2]);
	prepare(deny, sizeof(deny));
	cpu->user = true;
	r.current_el = 0;
	cpu->tpidr_el0 = 42;
	run(4, HKVM_DBT_SYSREG);
	assert(r.x[0] == 42 && r.pc == BASE + 4 && r.insn == deny[1]);
	assert(!cpu->tpidr_el1 && r.steps == 1 && r.local_steps == 1);
	prepare(loop, sizeof(loop));
	r.x[1] = 345;
	run(1033, HKVM_DBT_BUDGET);
	assert(r.x[0] == 1035 && r.x[1] == 1 && r.pc == BASE + 4 && r.nzcv == 2);
	run(4, HKVM_DBT_WFI);
	assert(r.x[0] == 1035 && !r.x[1] && r.nzcv == 6 && r.total_steps == 1035);
	assert(r.fused_steps + r.generated_steps + r.fallback_steps == r.total_steps);
	prepare(aliases, sizeof(aliases));
	r.x[0] = 0xffffffff;
	run(8, HKVM_DBT_WFI);
	assert(r.x[0] == 0x100000000 && r.x[1] == 4);
	prepare(link, sizeof(link));
	r.x[30] = BASE + 8;
	run(4, HKVM_DBT_WFI);
	assert(r.x[30] == BASE + 4 && !r.x[1] && r.pc == BASE + 8);
	prepare(mask, sizeof(mask));
	r.x[0] = 0x12345ba5;
	run(8, HKVM_DBT_WFI);
	assert(r.x[1] == 0x12345800 && r.x[2] == (r.x[0] & 0x3c0));
	prepare(middle, sizeof(middle));
	r.x[1] = 0xfffffffe;
	run(8, HKVM_DBT_WFI);
	assert(r.x[0] == 2 && !r.x[1] && r.nzcv == 6 && r.steps == 6);
	puts("PASS folded constants, private field runs, permission and budget boundaries, BLR and NZCV");
}

static void structure_faults(void)
{
	const __u32 transfers[] = { 0x4cdf001e, 0x4c9f001e };
	unsigned char before[32][16], bytes[32];
	unsigned int i;

	for (i = 0; i < 2; i++) {
		prepare(&transfers[i], 4);
		r.x[0] = BASE + sizeof(ram) - 32;
		memset(cpu->vec, 0xa7, sizeof(before));
		memcpy(before, cpu->vec, sizeof(before));
		memset(bytes, 0x35, sizeof(bytes));
		memcpy(ram + sizeof(ram) - 32, bytes, sizeof(bytes));
		run(1, HKVM_DBT_STATE);
		assert(!r.fault && !r.steps);
		cpu->cpacr = 3U << 20;
		run(1, HKVM_DBT_DATA);
		assert(r.fault == HKVM_DBT_FAULT_RAM && r.info == BASE + sizeof(ram));
		assert(!r.steps && !r.stores && r.pc == BASE && r.x[0] == BASE + sizeof(ram) - 32);
		assert(!memcmp(cpu->vec, before, sizeof(before)));
		assert(!memcmp(ram + sizeof(ram) - 32, bytes, sizeof(bytes)));
	}
}

static void stack_banks(void)
{
	const __u32 code[] = {
		0xd5384200, 0xd50040bf, 0xd5384201, 0x910043ff, /* SP0 += 16 */
		0xd5184205, 0xd5384102, 0x910003e3, WFI,
	};
	const __u32 banked[] = { 0xd5384102, 0xd5184100, WFI };
	const __u32 imm[] = { 0xd50041bf, WFI };
	const __u32 event[] = { 0xd503209f, 0xd503205f, 0xd503205f, WFI };
	unsigned int i;

	prepare(code, sizeof(code));
	r.sp = 0x8000;
	cpu->sp_el0 = 0x9000;
	r.x[5] = 3;
	r.nzcv = 9;
	run(12, HKVM_DBT_WFI);
	assert(r.x[0] == 1 && !r.x[1] && r.x[2] == 0x9010 && r.x[3] == 0x8000);
	assert(hv_pstate(cpu) == 0x900003c5 && hv_spx(cpu) && r.sp == 0x8000);
	/* Exercise all old/new SP pairs and an XZR selector. Both banks
	 * may be live in cached guest GPRs at the time of the switch. */
	for (i = 0; i < 64; i++) {
		__u32 switcher[] = { 0x910043ff, 0xd5184200 | (i & 31), 0xd5384203, WFI };
		bool from = i >> 5, to = (i & 31) != 31 && (i & 1);

		prepare(switcher, sizeof(switcher));
		r.sp = 0x5000;
		cpu->sp_el0 = 0x9000;
		assert(hv_pstate_set(cpu, 4 | from));
		r.nzcv = i & 15;
		if ((i & 31) != 31)
			r.x[i & 31] = 0xffff0000U | i;
		run(4, HKVM_DBT_WFI);
		assert(r.nzcv == (i & 15) && r.x[3] == to && hv_spx(cpu) == to);
		assert(r.sp == (to ? 0x5000ULL : 0x9000ULL) + 16 * (from == to));
		assert(cpu->sp_el0 == (from ? 0x9000 : 0x9010));
		assert(cpu->sp_el1 == (from ? 0x5010 : 0x5000));
#ifdef HENGE_A64_TEST
		assert(r.generated_steps == 3 && !r.fallback_steps);
#endif
	}
	prepare(banked, sizeof(banked));
	r.sp = 0xa000;
	cpu->sp_el0 = 0xb000;
	r.x[0] = 0xc000;
	run(3, HKVM_DBT_WFI);
	assert(r.x[2] == 0xb000 && cpu->sp_el0 == 0xc000);
	/* Reusing the full-speed EL1h block in EL1t must not expose banked SP. */
	assert(hv_pstate_set(cpu, 0x200003c4));
	r.x[2] = 42;
	r.pc = BASE;
	run(3, HKVM_DBT_SYSREG);
	assert(r.x[2] == 42 && !r.steps && r.sp == 0xc000 && r.translations == 1);
	assert(!hv_pstate_set(cpu, 9) && hv_pstate(cpu) == 0x200003c4);
	cpu->vbar = BASE;
	cpu->exclusive_bytes = 8;
	hv_take_exception(cpu, 0x80, BASE + 8);
	assert(r.pc == BASE + 0x80 && cpu->elr == BASE + 8 && cpu->spsr == 0x200003c4);
	assert(hv_spx(cpu) && r.sp == 0xa000 && !cpu->exclusive_bytes);
	r.sp = 0xd000;
	assert(!hv_eret(cpu) && r.pc == BASE + 8 && r.sp == 0xc000 && !hv_spx(cpu));
	assert(cpu->sp_el1 == 0xd000 && hv_pstate(cpu) == 0x200003c4);
	for (i = 0; i < 2; i++) {
		prepare(imm, sizeof(imm));
		assert(hv_pstate_set(cpu, i ? 4 : 0));
		run(2, i ? HKVM_DBT_WFI : HKVM_DBT_SYSREG);
		assert(hv_spx(cpu) == !!i);
	}
	prepare(event, sizeof(event));
	cpu->flags |= HKVM_DBT_F_BOARD;
	run(4, HKVM_DBT_WFE);
	assert(!cpu->ledger.event_latch && r.pc == BASE + 8 && r.steps == 2);
	cpu->ledger.event_latch = true;
	assert(!hv_wait_ready(cpu, false) && cpu->ledger.event_latch);
	assert(hv_wait_ready(cpu, true) && !cpu->ledger.event_latch);
	assert(!hv_wait_ns(0) && hv_wait_ns(3) == 30 && hv_wait_ns(~0ULL) == 20000000);
	puts("PASS EL1t/EL1h banked SP, vector and ERET, one-shot WFE latch and bounded WFI");
}

#ifndef HENGE_REFERENCE
static void direct_copy(void)
{
	const __u32 code[] = {
		0xd2800060, /* mov x0,#3. The first scratch occupies x4. */
		0x8b000004, /* add x4,x0,x0. Reclaim x4, spilling guest x0. */
		0x91000485, 0x8b0400a6, 0xca0500c7, 0xf2a00027, WFI,
	};
	const struct dbt_block *b;
	const __u32 *text;
	unsigned int i;

	prepare(code, sizeof(code));
	b = &cpu->blocks[cpu->jc[0] - 1];
	text = hv_code_at(cpu, b, 0);
	assert(text && b->native[0].run.count == 6);
	for (i = 0; i + 4 <= b->native[0].words; i++)
		if (!memcmp(text + i, code + 2, 4 * sizeof(*code)))
			break;
	assert(i + 4 <= b->native[0].words);
	run(8, HKVM_DBT_WFI);
	assert(r.x[0] == 3 && r.x[4] == 6 && r.x[5] == 7 && r.x[6] == 13 && r.x[7] == 0x1000a);
#ifdef HENGE_A64_TEST
	assert(r.generated_runs == 1 && r.generated_steps == 6 && !r.fallback_steps);
#endif
	puts("PASS Henge COPY preserves four consecutive words across scratch eviction");
}

static void emitted_code(void)
{
	const __u32 code[] = { 0xd51bd052, 0xd53bd05d, 0x910007bf, 0xd5384240, 0xd50342ff, WFI };
	__u32 text[HV_A64_WORDS], guard[3] = { 0, 0xaa, 0xbb };
	struct dbt_block *b;
	unsigned int count, i;

	prepare(code, sizeof(code));
	assert(cpu->jc[0] && cpu->jc[0] <= DBT_SLOTS);
	b = &cpu->blocks[cpu->jc[0] - 1];
	assert(b->count == 5 && b->native[0].run.count == 5);
	assert(!hv_emit_a64(b, 0, guard, 1) && guard[1] == 0xaa && guard[2] == 0xbb);
	assert(!hv_emit_a64(b, 1, text, HV_A64_WORDS));
	count = hv_emit_a64(b, 0, text, HV_A64_WORDS);
	assert(count > 10 && text[0] == 0xd503245f && text[count - 1] == 0xd65f03c0);
	for (i = 1; i + 1 < count; i++) {
		__u32 w = text[i];

		assert((w & 0xfe000000) != 0xd6000000); /* no BR, BLR, ERET or RET */
		assert((w & 0x7c000000) != 0x14000000); /* no BL or B */
		if ((w >> 24) == 0xd5)
			assert((w & ~0x20001fU) == 0xd51b4200); /* only NZCV */
	}
	assert(r.emitted_runs == 1 && r.emitted_words == count && !r.emit_errors);
	assert(!r.generated_steps && !r.published_runs);
	assert(hv_code_at(cpu, b, 0) && !memcmp(hv_code_at(cpu, b, 0), text, 4 * count));
	assert(!hv_code_at(cpu, b, 1) && !hv_code_at(cpu, b, b->count));
	{
		struct dbt_block *other = &cpu->blocks[55];

		*other = *b;
		cpu->region.used = HV_REGION_WORDS;
		hv_translate_place(cpu, other, hv_translate_emit(cpu, other));
		assert(!hv_code_at(cpu, b, 0) && hv_code_at(cpu, other, 0) && r.code_flushes == 1);
		cpu->region.used = HV_REGION_WORDS;
		cpu->region.generation = ~0ULL;
		hv_translate_place(cpu, b, hv_translate_emit(cpu, b));
		assert(!hv_code_at(cpu, other, 0) && hv_code_at(cpu, b, 0) && r.code_flushes == 2);
		b->native[0].offset = b->code_words;
		assert(!hv_code_at(cpu, b, 0));
	}
	b->ops[2].kind = OP_STORE;
	assert(!hv_emit_a64(b, 0, text, HV_A64_WORDS));
	hv_translate_place(cpu, b, hv_translate_emit(cpu, b));
	assert(!hv_code_at(cpu, b, 0) && r.emit_errors == 1);
	puts("PASS A64 generation, bounded offsets, rollover, invalidation and emission failure");
}
#endif

int main(void)
{
	cpu = malloc(hosted_dbt_scratch_size());
	assert(cpu);
	local_fields();
	privilege();
	clear_exclusive();
	selector_and_debug();
	context_transfers();
	private_sysregs();
	fp_state();
	unmask();
	run_boundaries();
	structure_faults();
	stack_banks();
#ifndef HENGE_REFERENCE
	direct_copy();
	emitted_code();
#endif
#if HV_NATIVE_NEON
	neon_permissions();
	puts("PASS Henge AdvSIMD permissions, aliasing, INS, TBL, stop PC and slice boundaries");
#endif
	free(cpu);
	puts("PASS Henge field lowering, CPU ownership, EL0 permissions, DAIF and pending IRQ");
	return 0;
}
