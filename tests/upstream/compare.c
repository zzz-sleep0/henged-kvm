// SPDX-License-Identifier: GPL-2.0-only
/* Build twice in separate processes. No guest image, external instruction
 * input or kernel entry point. Use the same fixed seed and architectural
 * registers. The original host ABI needs a real userspace stack. */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#ifdef UPSTREAM_HENGE
#include "dispatch.h"
#include "translate.h"
#else
#include "dbt-internal.h"
#endif

#define CASES 2048U
#define COUNT 16U
#define BASE 0x40000000ULL
static uint64_t seed = 0xb7550adb2e03f415ULL;
static uint64_t random_word(void)
{
	seed ^= seed << 13;
	seed ^= seed >> 7;
	seed ^= seed << 17;
	return seed;
}

static uint32_t reg(void) { return random_word() & 31; }

static void corpus(uint32_t *w, unsigned int sample)
{
	static const uint32_t ops[] = {
		0x8b000000, 0x6b000000, 0xca000000, 0x9a000000,
		0x1a800000, 0xaa000000, 0x9b007c00, 0xeb000000,
	};
	static const uint32_t sys[] = {
		0xd51bd040, 0xd51bd060, 0xd518d080, 0xd5184000,
		0xd5184020, 0xd5184100, 0xd51b4200, 0xd518c000,
	};
	static const uint32_t ends[] = { 0x14000005, 0x54000080, 0xb5000060, 0x36000040 };
	unsigned int i;

	for (i = 0; i < COUNT; i++) {
		uint32_t op = ops[random_word() & 7];
		uint32_t rm = reg(), rn = reg(), rd = reg();

		w[i] = op | (rm << 16) | (rn << 5) | rd;
	}
	w[1] = 0x10000000 | ((random_word() & 0x7ffff) << 5) | 18; /* ADR */
	w[2] = 0x90000000 | ((random_word() & 0x7ffff) << 5) | 28; /* ADRP */
	w[3] = 0xd5384240 | reg();
	w[4] = sys[sample & 7] | reg();
	w[5] = sys[sample & 7] | (1U << 21) | reg();
	w[8] = 0xd5384200 | reg();
	w[9] = 0xf2a00000 | ((random_word() & 65535) << 5) | 15; /* MOVK */
	w[10] = 0xd53b4220 | reg();
	w[11] = 0x910043ff; /* ADD SP, SP, #16 */
	w[12] = 0xd10043ff; /* SUB SP, SP, #16 */
	w[15] = ends[(sample >> 3) & 3];
}

#ifdef UPSTREAM_HENGE
static HvMachine machine;
static HvCpu cpu;
static unsigned char stack[65536] __attribute__((aligned(16)));
static HvBlock blocks[CASES];
#else
static struct hkvm_dbt_result result;
static unsigned char ram[4096];
#endif

/* Only lines beginning with '@' are part of the comparison. */
static void field(uint64_t n) { printf(" %016llx", (unsigned long long)n); }

int main(void)
{
	uint32_t words[COUNT];
	uint64_t start_seed = seed;
	unsigned int i, j;
#ifdef UPSTREAM_HENGE
	size_t bytes = 4U << 20;
	void *jit = mmap(NULL, bytes, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);

	assert(jit != MAP_FAILED && !hv_machine_init_jit(&machine, jit, jit, bytes));
	machine.chain = 0;
	hv_cpu_reset(&cpu, &machine);
	for (i = 0; i < CASES; i++) {
		HvBlock *b = &blocks[i];

		corpus(words, i);
		b->va = b->pa = BASE;
		b->flags = HV_BLOCK_EL1 | HV_BLOCK_SPX;
		assert(!hv_translate_block(&machine, b, words, COUNT));
		assert(b->ninsns == COUNT);
	}
	assert(!mprotect(jit, bytes, PROT_READ | PROT_EXEC));
#else
	const struct hkvm_dbt_input in = { .size = sizeof(words), .ram_size = sizeof(ram),
		.budget = COUNT, .flags = HKVM_DBT_F_PREPARE };
	struct dbt *d = malloc(hosted_dbt_scratch_size());

	assert(d);
#endif
	seed = start_seed;
	for (i = 0; i < CASES; i++) {
		uint64_t initial[31];

		corpus(words, i);
		/* Keep the corpus RNG independent of the initial GPR contents. */
		for (j = 0; j < 31; j++)
			initial[j] = (seed + j + 1) * 0x9e3779b97f4a7c15ULL;
#ifdef UPSTREAM_HENGE
		cpu.pc = BASE;
		cpu.nzcv = (uint64_t)(i & 15) << 28;
		cpu.sp = (uintptr_t)&stack[sizeof(stack) - 64];
		cpu.sp_el0 = cpu.tpidr_el0 = cpu.tpidrro_el0 = cpu.tpidr_el1 = 0;
		cpu.elr_el1 = cpu.spsr_el1 = cpu.vbar_el1 = 0;
		memcpy(cpu.x, initial, sizeof(initial));
		hv_enter(&cpu, blocks[i].code);
		assert(cpu.sp == (uintptr_t)&stack[sizeof(stack) - 64]);
		printf("@%u", i);
		for (j = 0; j < 31; j++)
			field(cpu.x[j]);
		field(cpu.pc); field(cpu.nzcv >> 28); field(cpu.daif);
		field(cpu.tpidr_el0); field(cpu.tpidrro_el0); field(cpu.tpidr_el1);
		field(cpu.sp_el0); field(cpu.elr_el1); field(cpu.spsr_el1); field(cpu.vbar_el1);
#else
		memcpy(ram, words, sizeof(words));
		assert(!hosted_dbt_prepare(&in, &result, ram, sizeof(ram), d));
		memcpy(result.x, initial, sizeof(initial));
		result.sp = 0x4000;
		result.nzcv = i & 15;
		assert(!hosted_dbt_resume(d, COUNT, 0));
		assert(result.reason == HKVM_DBT_BUDGET && result.steps == COUNT && result.sp == 0x4000);
#ifdef HENGE_A64_TEST
		assert(result.generated_steps == COUNT && result.generated_runs == 1);
#endif
		printf("@%u", i);
		for (j = 0; j < 31; j++)
			field(result.x[j]);
		field(result.pc); field(result.nzcv); field(d->ledger.daif);
		field(d->tpidr_el0); field(d->tpidrro_el0); field(d->tpidr_el1);
		field(d->sp_el0); field(d->elr); field(d->spsr); field(d->vbar);
#endif
		putchar('\n');
	}
#ifdef UPSTREAM_HENGE
	hv_machine_free(&machine);
	assert(!munmap(jit, bytes));
#else
	free(d);
#endif
	return 0;
}
