// SPDX-License-Identifier: GPL-2.0-only
/* Henge translate_copy adapted from Levii and contributors (see UPSTREAM).
 * The closed decoder supplies the permitted integer encodings.
 * A run is a leaf function with (x0 = vCPU, x1 = architectural state).
 * x2/x3 are scratch, x4..x15 cache virtual GPRs, x16 saves the caller's
 * NZCV, x17 is a temporary. Never borrow SP, x18, callee-saved GPRs or LR.
 * A guest branch computes a value for virtual PC, never a host branch. */
#ifdef __KERNEL__
#include <linux/stddef.h>
#include <linux/string.h>
#else
#include <stddef.h>
#include <string.h>
#endif
#include "../dbt-internal.h"
#include "a64.h"
#include "operands.h"

#define REG_OFF(field) offsetof(struct hkvm_dbt_result, field)
#define XZR 31U
#define FIRST 4U
#define LAST 15U
#define FREE 255U

struct emit {
	__u32 *code;
	unsigned int n, cap, cursor, dirty, locked;
	__u8 host[VIRTUAL_SP + 1], owner[LAST + 1];
	bool failed;
};

static void put(struct emit *e, __u32 w)
{
	if (e->n >= e->cap) {
		e->failed = true;
		return;
	}
	e->code[e->n++] = w;
}

static void constant(struct emit *e, unsigned int rd, __u64 value)
{
	unsigned int i;
	bool first = true;

	if (rd == XZR)
		return;
	for (i = 0; i < 4; i++) {
		__u32 half = (value >> (16 * i)) & 65535;

		if (!half && value)
			continue;
		put(e, (first ? 0xd2800000U : 0xf2800000U) | (i << 21) | (half << 5) | rd);
		if (!value)
			break;
		first = false;
	}
}

/* Both addressing bases are fixed by the host ABI. All offsets come
 * from offsetof or a bounded architectural register number. */
static void field(struct emit *e, bool load, unsigned int rt, unsigned int base, unsigned int offset)
{
	if (offset >= 32768 || (offset & 7) || base > 1) {
		e->failed = true;
		return;
	}
	put(e, (load ? 0xf9400000U : 0xf9000000U) | ((offset / 8) << 10) | (base << 5) | rt);
}

static unsigned int slot(unsigned int guest)
{
	return guest == VIRTUAL_SP ? REG_OFF(sp) : REG_OFF(x) + 8 * guest;
}

static void spill(struct emit *e, unsigned int host)
{
	if (e->dirty & (1U << host)) {
		field(e, false, host, 1, slot(e->owner[host]));
		e->dirty &= ~(1U << host);
	}
}

/* Lock every operand until the entire word has been renamed. MOVK and BFM
 * read their old destination. A guest register can occupy only one slot. */
static unsigned int bind_gpr(struct emit *e, unsigned int guest, bool read, bool write)
{
	unsigned int h;

	if (guest == XZR)
		return XZR;
	if (guest > VIRTUAL_SP) {
		e->failed = true;
		return XZR;
	}
	h = e->host[guest];
	if (h == FREE) {
		/* Keep non-stolen guest registers in their architectural slot.
		 * Allocate scratch only for reserved registers and virtual SP. */
		if (guest >= FIRST && guest <= LAST && !(e->locked & (1U << guest))) {
			h = guest;
		} else {
			do {
				h = e->cursor;
				e->cursor = h == LAST ? FIRST : h + 1;
			} while (e->locked & (1U << h));
		}
		if (e->owner[h] != FREE) {
			spill(e, h);
			e->host[e->owner[h]] = FREE;
		}
		e->host[guest] = h;
		e->owner[h] = guest;
		if (read)
			field(e, true, h, 1, slot(guest));
	}
	e->locked |= 1U << h;
	if (write)
		e->dirty |= 1U << h;
	return h;
}

/* Upstream translate_copy, with lazy loads and dirty writeback at the
 * leaf boundary. Bind ordinary operands first so a stolen operand cannot
 * consume a register named by this word. Read sources before replacing Rd.
 * Unlike the userspace entry stub, the host stack is never a guest stack. */
static void translate_copy(struct emit *e, const struct dbt_op *op)
{
	__u32 insn = op->word, fields = hv_gpr_fields(insn), out = insn;
	unsigned int guest[4] = { op->rd, op->rn, op->rm, hv_field_reg(insn, 3) };
	bool rd_read = (insn & 0x7f800000) == 0x72800000 || /* MOVK */
		       (insn & 0x7f800000) == 0x33000000;   /* BFM */
	unsigned int pass, i;

	if (!(fields & 15)) {
		e->failed = true;
		return;
	}
	for (pass = 0; pass < 2; pass++) {
		for (i = 1; i <= 4; i++) {
			unsigned int f = i & 3, g = guest[f], h;
			bool stolen = g < FIRST || g > LAST;

			if (!(fields & (1U << f)) || stolen != pass)
				continue;
			h = bind_gpr(e, g, f || rd_read, !f);
			if (h != hv_field_reg(insn, f))
				out = hv_field_set(out, f, h);
		}
	}
	put(e, out);
}

/* The selected SP lives in the GPR cache. Save the old bank and load the
 * new one using only fixed addresses. A guest bit chooses the value, never
 * an address. Preserve the live guest flags around the two comparisons. */
static void select_sp(struct emit *e, const struct dbt_op *op)
{
	unsigned int sp = bind_gpr(e, VIRTUAL_SP, true, true);
	unsigned int sel = offsetof(struct dbt, spsel);
	unsigned int lo = offsetof(struct dbt, sp_el0);
	unsigned int hi = offsetof(struct dbt, sp_el1);

	if (op->patch.effect == HV_LOCAL_SP_IMM)
		constant(e, 2, op->patch.value);
	else
		put(e, 0x92400002 | (bind_gpr(e, op->rd, true, false) << 5)); /* AND #1 */
	put(e, 0xd53b4211); /* MRS x17, NZCV */
	field(e, true, 3, 0, sel);
	put(e, 0xf100007f); /* CMP x3, #0 */
	field(e, true, 3, 0, lo);
	put(e, 0x9a830003 | (sp << 5)); /* CSEL x3, live, old_lo, EQ */
	field(e, false, 3, 0, lo);
	field(e, true, 3, 0, hi);
	put(e, 0x9a831003 | (sp << 5)); /* CSEL x3, live, old_hi, NE */
	field(e, false, 3, 0, hi);
	put(e, 0xf100005f); /* CMP x2, #0 */
	field(e, true, sp, 0, lo);
	put(e, 0x9a830000 | (sp << 5) | sp); /* CSEL live, lo, hi, EQ */
	field(e, false, 2, 0, sel);
	put(e, 0xd51b4211); /* MSR NZCV, x17 */
}

static void local(struct emit *e, const struct dbt_op *op)
{
	const struct hv_patch *p = &op->patch;
	unsigned int base = !!(p->offset & HV_RESULT_BASE), off = p->offset & ~HV_RESULT_BASE;
	unsigned int reg;

	switch (p->effect) {
	case HV_LOCAL_EVENT:
		constant(e, 2, p->value);
		field(e, false, 2, base, off);
		break;
	case HV_LOCAL_SP_IMM: case HV_LOCAL_SP_WRITE:
		select_sp(e, op);
		break;
	case HV_LOCAL_READ:
		if (op->rd != XZR)
			field(e, true, bind_gpr(e, op->rd, false, true), base, off);
		break;
	case HV_LOCAL_CONST:
		constant(e, bind_gpr(e, op->rd, false, true), p->value);
		break;
	case HV_LOCAL_WRITE:
		field(e, false, bind_gpr(e, op->rd, true, false), base, off);
		break;
	case HV_LOCAL_VBAR_WRITE: case HV_LOCAL_MASK_WRITE:
		reg = bind_gpr(e, op->rd, true, false);
		constant(e, 3, p->effect == HV_LOCAL_VBAR_WRITE ? 2047 : p->value);
		/* BIC / AND x2, xreg, x3 */
		put(e, (p->effect == HV_LOCAL_VBAR_WRITE ? 0x8a230002U : 0x8a030002U) | (reg << 5));
		field(e, false, 2, base, off);
		break;
	case HV_LOCAL_DAIF_SET: case HV_LOCAL_DAIF_CLEAR:
		field(e, true, 2, base, off);
		constant(e, 3, p->value);
		put(e, p->effect == HV_LOCAL_DAIF_SET ? 0xaa030042 : 0x8a230042); /* ORR / BIC */
		field(e, false, 2, base, off);
		break;
	case HV_LOCAL_NZCV_READ:
		put(e, 0xd53b4200 | bind_gpr(e, op->rd, false, true));
		break;
	case HV_LOCAL_NZCV_WRITE:
		put(e, 0xd51b4200 | bind_gpr(e, op->rd, true, false));
		break;
	default:
		e->failed = true;
	}
}

/* Architectural NZCV has already been committed before CB/TB use temporary
 * flags. BR/BLR read their operand before a possible write to virtual LR. */
static void commit_pc(struct emit *e, const struct dbt_op *last, __u64 next)
{
	__u32 w = last->word;
	unsigned int reg, cond;

	e->locked = 0;
	switch (last->kind) {
	case OP_JUMP:
		if (w >> 31)
			constant(e, bind_gpr(e, 30, false, true), next);
		constant(e, 2, last->imm);
		break;
	case OP_INDIRECT:
		reg = bind_gpr(e, last->rn, true, false);
		put(e, 0xaa0003e2 | (reg << 16)); /* MOV x2, xreg */
		if (w & (1U << 21))
			constant(e, bind_gpr(e, 30, false, true), next);
		break;
	case OP_COND: case OP_CB: case OP_TB:
		cond = w & 15;
		if (last->kind != OP_COND) {
			reg = bind_gpr(e, last->rd, true, false);
			cond = (w >> 24) & 1;
			if (last->kind == OP_CB) {
				put(e, (w >> 31 ? 0xea00001fU : 0x6a00001fU) | (reg << 16) | (reg << 5));
			} else {
				constant(e, 17, 1ULL << (((w >> 26) & 32) | ((w >> 19) & 31)));
				put(e, 0xea11001f | (reg << 5)); /* TST xreg, x17 */
			}
		}
		constant(e, 2, next);
		constant(e, 3, last->imm);
		put(e, 0x9a820062 | (cond << 12)); /* CSEL x2, x3, x2, cond */
		break;
	default:
		constant(e, 2, next);
	}
	field(e, false, 2, 1, REG_OFF(pc));
}

unsigned int hv_emit_a64(const struct dbt_block *b, unsigned int first,
			 __u32 *out, unsigned int capacity)
{
	struct emit e = { .code = out, .cap = capacity, .cursor = FIRST };
	unsigned int i, end;

	if (!b || !out || first >= b->count || b->count > DBT_OPS ||
	    !b->native[first].run.count || b->native[first].run.count > b->count - first)
		return 0;
	end = first + b->native[first].run.count;
	memset(e.host, FREE, sizeof(e.host));
	memset(e.owner, FREE, sizeof(e.owner));
	put(&e, 0xd503245f); /* BTI c */
	put(&e, 0xd53b4210); /* MRS x16, NZCV */
	put(&e, 0xb9400031 | ((REG_OFF(nzcv) / 4) << 10));
	put(&e, 0x53040e31); /* LSL w17, w17, #28 */
	put(&e, 0xd51b4211); /* MSR NZCV, x17 */
	for (i = first; i < end; i++) {
		const struct dbt_op *op = &b->ops[i];

		e.locked = 0;
		switch (op->kind) {
		case OP_LOCAL: case OP_RECHECK:
			if (op->kind == OP_RECHECK && i + 1 != end)
				return 0;
			local(&e, op);
			break;
		case OP_ADDRESS:
			constant(&e, bind_gpr(&e, op->rd, false, true), op->imm);
			break;
		case OP_WIDE: case OP_ARITH_IMM: case OP_ARITH_REG: case OP_ARITH_EXT:
		case OP_LOGIC_IMM: case OP_LOGIC_REG: case OP_BITFIELD: case OP_SHIFT:
		case OP_MADD: case OP_DIVIDE: case OP_MUL_HIGH: case OP_UNARY:
		case OP_EXTRACT: case OP_CARRY: case OP_SELECT: case OP_COMPARE:
			translate_copy(&e, op);
			break;
		case OP_JUMP:
			/* A joined B is fall-through in the output. The live GPRs
			 * and NZCV pass straight into the destination. */
			if (i + 1 < end && ((op->word >> 31) ||
			    op->imm != hv_op_pc(b, i + 1)))
				return 0;
			break;
		case OP_INDIRECT: case OP_COND: case OP_CB: case OP_TB:
			if (i + 1 != end)
				return 0;
			break;
		case OP_CLREX: {
			/* STR WZR, [x0, #exclusive_bytes]. Never clear the host monitor. */
			enum { off = offsetof(struct dbt, exclusive_bytes) };

			_Static_assert(sizeof(((struct dbt *)0)->exclusive_bytes) == 4 &&
				       !(off & 3) && off < 16384, "CLREX field must fit STR W");
			put(&e, 0xb900001fU | ((off / 4) << 10));
			break;
		}
		case OP_NOP:
			if (op->word != 0xd503201f)
				return 0;
			break;
		default:
			return 0;
		}
	}
	put(&e, 0xd53b4211); /* MRS x17, NZCV */
	put(&e, 0x531c7e31); /* LSR w17, w17, #28 */
	put(&e, 0xb9000031 | ((REG_OFF(nzcv) / 4) << 10));
	commit_pc(&e, &b->ops[end - 1], hv_op_pc(b, end - 1) + 4);
	for (i = FIRST; i <= LAST; i++)
		spill(&e, i);
	put(&e, 0xd51b4210); /* MSR NZCV, x16 */
	put(&e, 0xd65f03c0); /* RET to the caller, never to a guest register */
	return e.failed ? 0 : e.n;
}
