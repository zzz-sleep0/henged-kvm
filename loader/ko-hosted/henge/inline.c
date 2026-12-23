// SPDX-License-Identifier: GPL-2.0-only
/* Port of the inline system register and PSTATE paths of Henge translate.c.
 * No physical EL1 register, guest stack or helper address is an operand. */
#ifdef __KERNEL__
#include <linux/stddef.h>
#else
#include <stddef.h>
#include <stdbool.h>
#endif
#include "../dbt-internal.h"

/* Encoded in the high bit of offset, selected by a constant switch arm. */
#define CPU_FIELD(field) ((__u16)offsetof(struct dbt, field))
#define REG_FIELD(field) (HV_RESULT_BASE | offsetof(struct hkvm_dbt_result, field))
_Static_assert(offsetof(struct dbt, ledger.gic) < HV_RESULT_BASE, "private fields must fit");
_Static_assert(sizeof(struct hkvm_dbt_result) < HV_RESULT_BASE, "register fields must fit");

/* Only fields whose values do not depend on the instant of execution.
 * Writes to a comparator or its enable bits require a fresh IRQ check. */
enum hv_flow hv_translate_timer(__u32 w, struct hv_patch *p)
{
	bool read = w & (1U << 21);
	bool virt = w & (1U << 8);

	*p = (struct hv_patch){ .effect = read ? HV_LOCAL_READ : HV_LOCAL_WRITE,
				.access = virt ? HV_CHECK_VTIMER : HV_CHECK_PTIMER };
	switch (w & ~((1U << 21) | 31U)) {
	case 0xd518e100: /* CNTKCTL_EL1 */
		p->access = HV_PRIVILEGED;
		p->offset = CPU_FIELD(ledger.cntkctl);
		if (!read) {
			p->effect = HV_LOCAL_MASK_WRITE;
			p->value = 0x3ff;
		}
		return HV_INLINE;
	case 0xd51be240: case 0xd51be340: /* CNTP/V_CVAL_EL0 */
		p->offset = virt ? CPU_FIELD(ledger.timer[1].compare) :
				   CPU_FIELD(ledger.timer[0].compare);
		return read ? HV_INLINE : HV_RECHECK;
	case 0xd51be220: case 0xd51be320: /* CNTP/V_CTL_EL0 */
		if (read)
			return HV_SLOW;
		p->offset = virt ? CPU_FIELD(ledger.timer[1].control) :
				   CPU_FIELD(ledger.timer[0].control);
		p->effect = HV_LOCAL_MASK_WRITE;
		p->value = 3;
		return HV_RECHECK;
	default:
		return HV_SLOW;
	}
}

enum hv_flow hv_translate_sysreg(__u32 w, struct hv_patch *p)
{
	bool read = w & (1U << 21);
	__u32 key = w & ~((1U << 21) | 31U);

	*p = (struct hv_patch){ .effect = read ? HV_LOCAL_READ : HV_LOCAL_WRITE,
				.access = HV_PRIVILEGED };
	if (w == 0xd503205f || w == 0xd503209f || w == 0xd50320bf) {
		/* Single vCPU. WFE consumes the event or completes as a hint.
		 * SEV and SEVL set the same one-bit latch. */
		p->value = w != 0xd503205f;
		p->access = HV_EL0_OK;
		p->offset = CPU_FIELD(ledger.event_latch);
		p->effect = HV_LOCAL_EVENT;
		return HV_INLINE;
	}
	if ((w & ~0x100U) == 0xd50040bf) { /* MSR SPSel, #0 or #1 */
		p->offset = CPU_FIELD(spsel);
		p->effect = HV_LOCAL_SP_IMM;
		p->value = (w >> 8) & 1;
		return HV_RECHECK;
	}
	if ((w & 0xfffff0df) == 0xd50340df) {
		p->access = HV_CHECK_UMA;
		p->offset = CPU_FIELD(ledger.daif);
		p->value = ((w >> 8) & 15) << 6;
		p->effect = (w & 32) ? HV_LOCAL_DAIF_CLEAR : HV_LOCAL_DAIF_SET;
		return (w & 32) && (p->value & 0xc0) ? HV_RECHECK : HV_INLINE;
	}
	switch (key) {
	case 0xd51bd040: /* TPIDR_EL0 */
		p->access = HV_EL0_OK;
		p->offset = CPU_FIELD(tpidr_el0);
		break;
	case 0xd51bd060: /* TPIDRRO_EL0 */
		p->access = read ? HV_EL0_OK : HV_PRIVILEGED;
		p->offset = CPU_FIELD(tpidrro_el0);
		break;
	case 0xd518d080: p->offset = CPU_FIELD(tpidr_el1); break;
	case 0xd518d020: p->offset = CPU_FIELD(contextidr); break;
	case 0xd5184100:
		p->offset = CPU_FIELD(sp_el0);
		p->access |= HV_CHECK_SPX;
		break;
	case 0xd5184200: /* SPSel */
		p->offset = CPU_FIELD(spsel);
		if (!read)
			p->effect = HV_LOCAL_SP_WRITE;
		return read ? HV_INLINE : HV_RECHECK;
	case 0xd5184000: p->offset = CPU_FIELD(spsr); break;
	case 0xd5184020: p->offset = CPU_FIELD(elr); break;
	/* Shadow state only. No host cache selection or debug enable. */
	case 0xd51a0000: p->offset = CPU_FIELD(csselr); break;
	case 0xd5100240: p->offset = CPU_FIELD(mdscr); break;
	case 0xd5187400: p->offset = CPU_FIELD(par); break;
	case 0xd5185100: p->offset = CPU_FIELD(afsr0); break;
	case 0xd5185120: p->offset = CPU_FIELD(afsr1); break;
	case 0xd5185200: p->offset = REG_FIELD(esr); break;
	case 0xd5186000: p->offset = REG_FIELD(far); break;
	case 0xd518c000:
		p->offset = CPU_FIELD(vbar);
		if (!read)
			p->effect = HV_LOCAL_VBAR_WRITE;
		break;
	case 0xd51b4220:
		p->offset = CPU_FIELD(ledger.daif);
		p->access = HV_CHECK_UMA;
		if (!read) {
			p->effect = HV_LOCAL_MASK_WRITE;
			p->value = 0x3c0;
			return HV_RECHECK;
		}
		break;
	case 0xd51b4400: /* FPCR */
	case 0xd51b4420: /* FPSR */
		p->access = HV_CHECK_FPEN;
		p->offset = key & 32 ? CPU_FIELD(fpsr) : CPU_FIELD(fpcr);
		if (!read) {
			p->effect = HV_LOCAL_MASK_WRITE;
			p->value = key & 32 ? HV_FPSR_MASK : HV_FPCR_MASK;
		}
		break;
	case 0xd51b4200:
		p->offset = REG_FIELD(nzcv);
		p->access = HV_EL0_OK;
		p->effect = read ? HV_LOCAL_NZCV_READ : HV_LOCAL_NZCV_WRITE;
		break;
	case 0xd5184240: /* CurrentEL */
		if (!read)
			return HV_SLOW;
		p->effect = HV_LOCAL_CONST;
		p->value = 4;
		break;
	/* These writes require a new execution or address-space decision. */
	case 0xd5181000: p->offset = REG_FIELD(sctlr); return read ? HV_INLINE : HV_SLOW;
	case 0xd5182000: p->offset = REG_FIELD(ttbr0); return read ? HV_INLINE : HV_SLOW;
	case 0xd5182020: p->offset = REG_FIELD(ttbr1); return read ? HV_INLINE : HV_SLOW;
	case 0xd5182040: p->offset = REG_FIELD(tcr); return read ? HV_INLINE : HV_SLOW;
	case 0xd518a200: p->offset = CPU_FIELD(mair); return read ? HV_INLINE : HV_SLOW;
	case 0xd5181040: /* CPACR_EL1: commit before checking the next FP access. */
		p->offset = CPU_FIELD(cpacr);
		return read ? HV_INLINE : HV_RECHECK;
	default: return HV_SLOW;
	}
	return HV_INLINE;
}

/* LD1..4, ST1..4, single lanes and LD1R..4R. Addresses are always virtual
 * GPRs, even when the data registers are native SIMD candidates. No original
 * memory opcode is ever copied into a host template. */
bool hv_translate_structure(__u32 w, struct hv_structure *v)
{
	unsigned int size = (w >> 10) & 3, q = (w >> 30) & 1, s = (w >> 12) & 1;
	unsigned int lane = (q << 3) | (s << 2) | size;
	unsigned int op = (w >> 13) & 7;

	if ((w & 0xbe000000) != 0x0c000000 || (!(w & (1U << 23)) && (w & 0x1f0000)))
		return false;
	*v = (struct hv_structure){ .element = 1U << size, .post = (w >> 23) & 1 };
	if (w & (1U << 24)) {
		v->regs = 1 + (2 * (op & 1)) + ((w >> 21) & 1);
		if (op >= 6) {
			if (s || !(w & (1U << 22)))
				return false;
			v->replicate = 1;
		} else {
			if ((op >> 1) == 1 && (size & 1))
				return false;
			if ((op >> 1) == 2 && (size > 1 || (size && s)))
				return false;
			v->element = (op >> 1) == 2 ? 4U << size : 1U << (op >> 1);
			v->lane = 1;
			v->offset = lane & ~(v->element - 1);
		}
		v->bytes = v->regs * v->element;
	} else {
		if (w & (1U << 21))
			return false;
		switch ((w >> 12) & 15) {
		case 7: v->regs = 1; break;
		case 10: v->regs = 2; break;
		case 6: v->regs = 3; break;
		case 2: v->regs = 4; break;
		case 8: v->regs = 2; v->interleaved = 1; break;
		case 4: v->regs = 3; v->interleaved = 1; break;
		case 0: v->regs = 4; v->interleaved = 1; break;
		default: return false;
		}
		if (v->interleaved && !q && size == 3)
			return false;
		v->bytes = v->regs * (8U << q);
	}
	return true;
}
