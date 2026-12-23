// SPDX-License-Identifier: GPL-2.0-only
/* Henge runner. The front end, cache and CPU state transitions live in
 * henge/. Keep the reference execution path available for precise exits. */
#ifdef __KERNEL__
#include <linux/errno.h>
#include <linux/sched/signal.h>
#include <linux/string.h>
#else
#include <errno.h>
#include <stdbool.h>
#include <string.h>
#endif
#include "dbt-internal.h"
#include "henge/dispatch.h"
#include "henge/local.h"
#include "henge/neon.h"

#define DBT_FLAGS (HKVM_DBT_F_STAGE1 | HKVM_DBT_F_BOARD | HKVM_DBT_F_PREPARE | HKVM_DBT_F_EXCEPTIONS | HKVM_DBT_F_FIRMWARE)

#ifndef __KERNEL__
unsigned int hosted_dbt_scratch_size(void)
{
	return sizeof(struct dbt) + sizeof(__u64) * ((HKVM_DBT_MAX_RAM + HKVM_DBT_FLASH) / DBT_PAGE);
}

int hosted_dbt_validate(const struct hkvm_dbt_input *in)
{
	if (!in || (in->stop_pc & 3) || in->reserved || (in->flags & ~DBT_FLAGS) ||
	    ((in->flags & HKVM_DBT_F_EXCEPTIONS) && !(in->flags & HKVM_DBT_F_STAGE1)) ||
	    in->size < 4 || in->size > hosted_dbt_buffer_size(in) ||
	    !in->ram_size ||
	    in->ram_size > HKVM_DBT_MAX_RAM || (in->ram_size & (DBT_PAGE - 1)) ||
	    (in->entry_offset & 3) || in->entry_offset > in->size - 4 ||
	    !in->budget || in->budget > HKVM_DBT_MAX_STEPS)
		return -EINVAL;
	if ((in->flags & HKVM_DBT_F_FIRMWARE) &&
	    (!(in->flags & HKVM_DBT_F_BOARD) || in->size <= HKVM_DBT_FLASH ||
	     in->entry_offset >= HKVM_DBT_BANK))
		return -EINVAL;
	return 0;
}

#endif

void dbt_written(struct dbt *d, const unsigned char *p)
{
	unsigned int page;

	d->exclusive_bytes = 0;
	if (d->bus)
		return;
	page = (p - d->ram) >> DBT_SHIFT;
	if (d->version[page]) {
		d->version[page]++;
		d->r->invalidations++;
	}
}

static __u64 extend_reg(__u64 value, unsigned int option)
{
	unsigned int bits = 8U << (option & 3);

	return option & 4 ? sign_extend_bits(value, bits) : value & ones(bits);
}

/* RBIT, byte reversals in 16/32/64-bit lanes, CLZ and CLS. */
static __u64 unary(__u64 a, unsigned int op, unsigned int width)
{
	__u64 v = 0;
	unsigned int i;

	a &= ones(width);
	switch (op) {
	case 0:
		for (i = 0; i < width; i++)
			v |= ((a >> i) & 1) << (width - 1 - i);
		return v;
	case 1: return ((a & 0xff00ff00ff00ff00ULL) >> 8) |
		       ((a & 0x00ff00ff00ff00ffULL) << 8);
	case 2: return (__u64)__builtin_bswap32(a >> 32) << 32 | __builtin_bswap32(a);
	case 3: return __builtin_bswap64(a);
	case 5:
		if (a >> (width - 1))
			a ^= ones(width);
		break;
	}
	return (a ? (unsigned int)__builtin_clzll(a) - (64 - width) : width) - (op == 5);
}

static __u64 reg_read(const struct hkvm_dbt_result *r, unsigned int reg)
{
	return reg == VIRTUAL_SP ? r->sp : reg == 31 ? 0 : r->x[reg];
}

static void reg_write(struct hkvm_dbt_result *r, unsigned int reg, __u64 v)
{
	if (reg == VIRTUAL_SP)
		r->sp = v;
	else if (reg != 31)
		r->x[reg] = v;
}

static bool condition(unsigned int cond, unsigned int flags)
{
	bool n = flags & 8, z = flags & 4, c = flags & 2, v = flags & 1;
	bool pass;

	switch ((cond >> 1) & 7) {
	case 0: pass = z; break;
	case 1: pass = c; break;
	case 2: pass = n; break;
	case 3: pass = v; break;
	case 4: pass = c && !z; break;
	case 5: pass = n == v; break;
	case 6: pass = n == v && !z; break;
	default: return true;
	}
	return pass != (cond & 1);
}

static unsigned int nz(__u64 v, unsigned int width)
{
	return ((v >> (width - 1)) & 1) * 8 + (!(v & ones(width)) ? 4 : 0);
}

static __u64 arithmetic(struct hkvm_dbt_result *r, __u64 a, __u64 b,
			unsigned int width, bool sub, bool flags)
{
	__u64 mask = ones(width), v, overflow;

	a &= mask;
	b &= mask;
	v = (sub ? a - b : a + b) & mask;
	if (flags) {
		overflow = (sub ? (a ^ b) : ~(a ^ b)) & (a ^ v);
		r->nzcv = nz(v, width) | ((sub ? a >= b : v < a) ? 2 : 0) |
			  ((overflow >> (width - 1)) & 1);
	}
	return v;
}

/* B/BL and BR/BLR/RET commit only a guest target. Sample BLR x30 before
 * updating the link register. The dispatcher checks the next fetch. */
static inline __u64 guest_branch(struct hkvm_dbt_result *r, const struct dbt_op *op,
				 __u64 next)
{
	bool direct = op->kind == OP_JUMP;
	__u64 target = direct ? op->imm : reg_read(r, op->rn);

	if (op->word & (direct ? (1U << 31) : (1U << 21)))
		r->x[30] = next;
	return target;
}

#include "henge/fused.h"

static __u64 bitfield(__u32 w, __u64 src, __u64 dst, unsigned int width)
{
	unsigned int rot = (w >> 16) & 63, last = (w >> 10) & 63;
	unsigned int start = rot > last ? width - rot : 0;
	unsigned int bits = rot > last ? last + 1 : last - rot + 1;
	__u64 value = ((rot > last ? src : src >> rot) & ones(bits));

	switch ((w >> 29) & 3) {
	case 0: return sign_extend_bits(value, bits) << start;
	case 1: return (dst & ~(ones(bits) << start)) | (value << start);
	default: return value << start;
	}
}

/* A pair or unaligned access may straddle non-contiguous guest pages.
 * Resolve both before the first byte is written or any register changes. */
static bool transfer(struct dbt *d, __u64 addr, unsigned char *data,
		     unsigned int bytes, bool write, bool scalar)
{
	__u64 io = ~0ULL;
	enum dbt_access access = write ? DBT_WRITE : DBT_READ;
	unsigned int first = DBT_PAGE - (addr & (DBT_PAGE - 1));
	unsigned char *a, *b = NULL;

	if (first > bytes)
		first = bytes;
	if (scalar && bytes == first && (d->flags & HKVM_DBT_F_BOARD)) {
		a = dbt_scalar(d, addr, first, access, &io);
		if (!a && io != ~0ULL) {
			if (dbt_mmio(d, io, data, bytes, write))
				return true;
			if (d->bus && d->bus->io.pending)
				return false;
			d->r->info = addr;
			d->r->fault = (io & (bytes - 1)) ? HKVM_DBT_FAULT_ALIGNMENT : HKVM_DBT_FAULT_RAM;
			return false;
		}
	} else {
		a = dbt_map(d, addr, first, access);
	}
	if (!a)
		return false;
	if (bytes > first) {
		if (addr + first < addr) {
			d->r->info = addr;
			d->r->fault = HKVM_DBT_FAULT_ADDRESS;
			return false;
		}
		b = dbt_map(d, addr + first, bytes - first, access);
		if (!b)
			return false;
	}
	if (write) {
		memcpy(a, data, first);
		dbt_written(d, a);
		if (b) {
			memcpy(b, data + first, bytes - first);
			dbt_written(d, b);
		}
		d->r->stores++;
	} else {
		memcpy(data, a, first);
		if (b)
			memcpy(data + first, b, bytes - first);
	}
	return true;
}

/* Pack or unpack only vCPU-owned vector bytes. Resolve the entire transfer
 * before updating the first lane, the first page or the base register. */
static void structure_bytes(struct dbt *d, const struct dbt_op *op, unsigned int n,
			    unsigned char *data, bool load)
{
	const struct hv_structure *v = &op->structure;
	unsigned int i, off, elem = v->element;

	for (i = 0; i < v->regs; i++) {
		unsigned char *vec = d->vec[(op->rd + i) & 31];

		if (v->lane) {
			if (load)
				memcpy(vec + v->offset, data + i * elem, elem);
			else
				memcpy(data + i * elem, vec + v->offset, elem);
			continue;
		}
		if (v->replicate || v->interleaved) {
			for (off = 0; off < n; off += elem) {
				unsigned int idx = i * elem + (v->replicate ? 0 : off * v->regs);

				if (load)
					memcpy(vec + off, data + idx, elem);
				else
					memcpy(data + idx, vec + off, elem);
			}
		} else if (load) {
			memcpy(vec, data + i * n, n);
		} else {
			memcpy(data + i * n, vec, n);
		}
		if (load && n == 8)
			memset(vec + 8, 0, 8);
	}
}

static unsigned int structure_access(struct dbt *d, const struct dbt_op *op, unsigned int n)
{
	const struct hv_structure *v = &op->structure;
	bool load = op->word & (1U << 22);
	unsigned char data[64];
	__u64 addr = op->rn == 31 ? d->r->sp : d->r->x[op->rn];
	__u64 inc = op->rm == 31 ? v->bytes : d->r->x[op->rm];

	if (((addr & (v->element - 1)) && (d->r->sctlr & 3) != 1) ||
	    (op->rn == 31 && (d->r->sctlr & (d->user ? 16 : 8)) && (addr & 15))) {
		d->r->info = addr;
		d->r->fault = HKVM_DBT_FAULT_ALIGNMENT;
		return HKVM_DBT_DATA;
	}
	if (!load)
		structure_bytes(d, op, n, data, false);
	if (!transfer(d, addr, data, v->bytes, !load, false))
		return HKVM_DBT_DATA;
	if (load)
		structure_bytes(d, op, n, data, true);
	if (v->post)
		reg_write(d->r, op->rn == 31 ? VIRTUAL_SP : op->rn, addr + inc);
	return 0;
}

static unsigned int vector_op(struct dbt *d, const struct dbt_op *op)
{
	__u32 w = op->word;
	unsigned int n = w & (1U << 30) ? 16 : 8, i;
	unsigned char *dst = d->vec[op->rd];

	if (op->kind == OP_INS_ELEMENT || op->kind == OP_DUP_ELEMENT) {
		unsigned int elem = op->imm, index = (((w >> 16) & 31) - elem) >> 1;
		const unsigned char *src = d->vec[op->rn];
		__u64 value;

		/* Capture the element before touching an overlapping destination.
		 * INS uses imm5 for the destination and imm4 for the source. */
		if (op->kind == OP_INS_ELEMENT) {
			unsigned int offset = ((w >> 11) & 15) & ~(elem - 1);

			write_le(dst + index, elem, read_le(src + offset, elem));
			return 0;
		}
		value = read_le(src + index, elem);
		for (i = 0; i < n; i += elem)
			write_le(dst + i, elem, value);
		if (n == 8)
			memset(dst + 8, 0, 8);
		return 0;
	}
	if (op->kind == OP_VSHIFT || op->kind == OP_REV32) {
		unsigned char result[16] = { 0 };
		unsigned int elem = op->imm, imm = (w >> 16) & 127;

		if (w & (1U << 28)) /* scalar D */
			n = 8;
		for (i = 0; i < n; i += elem) {
			__u64 lane = read_le(d->vec[op->rn] + i, elem);

			if (op->kind == OP_REV32) {
				write_le(result + (i ^ (4 - elem)), elem, lane);
				continue;
			}
			if (w & (1U << 29)) {
				unsigned int shift = 16 * elem - imm;

				lane = shift == 64 ? 0 : lane >> shift;
			} else {
				lane <<= imm - 8 * elem;
			}
			write_le(result + i, elem, lane);
		}
		memcpy(dst, result, 16);
		return 0;
	}
	if (op->kind == OP_WIDEN) {
		unsigned char result[16];
		const unsigned char *src = d->vec[op->rn] + n - 8;
		unsigned int size = op->imm, shift = ((w >> 16) & 63) - 8 * size;

		for (i = 0; i < 8; i += size) {
			__u64 lane = read_le(src + i, size);

			if (!(w & (1U << 29)))
				lane = sign_extend_bits(lane, size * 8);
			write_le(result + 2 * i, 2 * size, lane << shift);
		}
		memcpy(dst, result, 16);
		return 0;
	}
	if (op->kind == OP_FP_IMM || op->kind == OP_FP_COPY) {
		unsigned int bytes = (w & (1U << 22)) ? 8 : 4;
		__u64 value = op->kind == OP_FP_IMM ? op->imm : read_le(d->vec[op->rn], bytes);

		write_le(dst, 8, value);
		memset(dst + 8, 0, 8);
		return 0;
	}
	if (op->kind == OP_MODIFIED_IMM) {
		unsigned int mode = (w >> 12) & 15;

		for (i = 0; i < n; i += 8) {
			__u64 v = op->imm;

			if ((mode & 1) && mode < 12) { /* BIC or ORR */
				__u64 old = read_le(dst + i, 8);

				v = w & (1U << 29) ? old & v : old | v;
			}
			write_le(dst + i, 8, v);
		}
		if (n == 8)
			memset(dst + 8, 0, 8);
		return 0;
	}
	if (op->kind == OP_CNT) {
		for (i = 0; i < n; i++) {
			unsigned int a = d->vec[op->rn][i];

			a -= (a >> 1) & 0x55;
			a = (a & 0x33) + ((a >> 2) & 0x33);
			dst[i] = (a + (a >> 4)) & 15;
		}
		if (n == 8)
			memset(dst + 8, 0, 8);
		return 0;
	}
	if (op->kind == OP_ADDV) {
		__u64 sum = 0;

		for (i = 0; i < n; i += op->imm)
			sum += read_le(d->vec[op->rn] + i, op->imm);
		memset(dst, 0, 16);
		write_le(dst, op->imm, sum);
		return 0;
	}
	if (op->kind == OP_VECTOR_TRANSFER)
		return structure_access(d, op, n);
	if (op->kind == OP_CMEQ || op->kind == OP_ADDP ||
	    op->kind == OP_VADD || op->kind == OP_VSUB) {
		/* ADDP may overwrite either source, including both at once. */
		unsigned char result[16] = { 0 };
		unsigned int elem = op->imm;

		for (i = 0; i < n; i += elem) {
			const unsigned char *a = d->vec[op->rn] + i, *b = d->vec[op->rm] + i;
			__u64 value;

			if (op->kind == OP_ADDP) {
				a = d->vec[i < n / 2 ? op->rn : op->rm] + (2 * i % n);
				value = read_le(a, elem) + read_le(a + elem, elem);
			} else if (op->kind == OP_VADD) {
				value = read_le(a, elem) + read_le(b, elem);
			} else if (op->kind == OP_VSUB) {
				value = read_le(a, elem) - read_le(b, elem);
			} else {
				value = read_le(a, elem) == read_le(b, elem) ? ~0ULL : 0;
			}
			write_le(result + i, elem, value);
		}
		memcpy(dst, result, 16);
		return 0;
	}
	if (op->imm) {
		__u64 src = reg_read(d->r, op->rn);

		for (i = 0; i < n; i += op->imm)
			write_le(dst + i, op->imm, src);
	} else {
		for (i = 0; i < n; i++) {
			unsigned char a = d->vec[op->rn][i], b = d->vec[op->rm][i];

			dst[i] = (w & (1U << 29)) ? a ^ b : (w & (1U << 23)) ? a | b : a & b;
		}
	}
	if (n == 8)
		memset(dst + 8, 0, 8);
	return 0;
}

static unsigned int memory(struct dbt *d, const struct dbt_op *op)
{
	struct hkvm_dbt_result *r = d->r;
	__u32 w = op->word;
	bool pair = op->kind == OP_STORE_PAIR || op->kind == OP_LOAD_PAIR;
	bool write = op->kind == OP_STORE || op->kind == OP_STORE_PAIR;
	unsigned int count = 1U << (w >> 30), rt2 = (w >> 10) & 31;
	unsigned int mode = 0, action = 0;
	__u64 base = op->rn == 31 ? r->sp : reg_read(r, op->rn);
	__u64 addr = base + op->imm;
	unsigned char data[32];
	bool simd = w & (1U << 26), ok;

	if (simd) {
		if (w & (1U << 23))
			count = 16;
	}

	if (pair) {
		count = simd ? 4U << (w >> 30) : w >> 31 ? 8 : 4;
		if (!simd && (w >> 30) == 1) /* LDPSW */
			action = 2;
		mode = (w >> 23) & 3;
	} else if (op->kind == OP_LITERAL) {
		count = simd ? 4U << (w >> 30) : (w & (1U << 30)) ? 8 : 4;
		addr = op->imm;
		action = w >> 30;
	} else {
		action = (w >> 22) & 3;
		if (!(w & (1U << 24))) {
			if (w & (1U << 21)) {
				unsigned int shift = w & (1U << 12) ? (unsigned int)__builtin_ctz(count) : 0;

				addr += extend_reg(reg_read(r, op->rm), w >> 13) << shift;
			} else {
				mode = (w >> 10) & 3;
			}
		}
	}
	if (mode == 1) /* post-index */
		addr = base;
	if (((addr & (count - 1)) && (r->sctlr & 3) != 1) ||
	    (op->kind != OP_LITERAL && op->rn == 31 && (r->sctlr & (d->user ? 16 : 8)) && (base & 15))) {
		r->info = addr;
		r->fault = HKVM_DBT_FAULT_ALIGNMENT;
		return HKVM_DBT_DATA;
	}
	if (write && simd) {
		memcpy(data, d->vec[op->rd], count);
		if (pair)
			memcpy(data + count, d->vec[rt2], count);
	} else if (write) {
		write_le(data, count, reg_read(r, op->rd));
		if (pair)
			write_le(data + count, count, reg_read(r, rt2));
	}
	/* LDTR/STTR use EL0 permissions when UAO is absent. */
	d->unprivileged = !pair && mode == 2;
	ok = transfer(d, addr, data, pair ? 2 * count : count, write,
		      !simd && !pair && op->kind != OP_LITERAL);
	d->unprivileged = false;
	if (!ok && d->bus && d->bus->io.pending) {
		d->bus->io.rd = op->rd;
		d->bus->io.rn = op->rn;
		d->bus->io.update = mode & 1;
		d->bus->io.writeback = base + op->imm;
		d->bus->io.extend = action;
		return DBT_MMIO_EXIT;
	}
	if (!ok)
		return HKVM_DBT_DATA;
	if (!write && simd) {
		memset(d->vec[op->rd], 0, 16);
		memcpy(d->vec[op->rd], data, count);
		if (pair) {
			memset(d->vec[rt2], 0, 16);
			memcpy(d->vec[rt2], data + count, count);
		}
	} else if (!write) {
		__u64 value = read_le(data, count);

		if (action >= 2)
			value = sign_extend_bits(value, count * 8) & ones(action == 2 ? 64 : 32);
		reg_write(r, op->rd, value);
		if (pair) {
			value = read_le(data + count, count);
			reg_write(r, rt2, action == 2 ? sign_extend_bits(value, 32) : value);
		}
	}
	if (mode & 1) {
		if (op->rn == 31)
			r->sp = base + op->imm;
		else
			reg_write(r, op->rn, base + op->imm);
	}
	return 0;
}

/* The trapped instruction is still current until the next RUN. Use only
 * kernel-owned transfer metadata. Do not refetch a possibly changed opcode. */
void dbt_bus_complete(struct dbt *d, const unsigned char *reply)
{
	struct dbt_bus *bus = d->bus;
	struct hkvm_dbt_result *r = d->r;

	if (!bus->io.pending)
		return;
	if (bus->io.write) {
		d->exclusive_bytes = 0;
		r->stores++;
	} else {
		__u64 value = read_le(reply, bus->io.len);

		if (bus->io.extend >= 2)
			value = sign_extend_bits(value, bus->io.len * 8) &
				ones(bus->io.extend == 2 ? 64 : 32);
		reg_write(r, bus->io.rd, value);
	}
	if (bus->io.update) {
		if (bus->io.rn == 31)
			r->sp = bus->io.writeback;
		else
			reg_write(r, bus->io.rn, bus->io.writeback);
	}
	r->pc += 4;
	r->total_steps++;
	r->exit_steps++;
	bus->io.pending = false;
}

/* A single vCPU reserves a physical offset. Any intervening vCPU store
 * clears the reservation. Shared DMA buffers need driver synchronization. */
static unsigned int atomic_access(struct dbt *d, const struct dbt_op *op)
{
	struct hkvm_dbt_result *r = d->r;
	bool load = op->word & (1U << 22), ordered = op->word & (1U << 23);
	bool pair = op->word & (1U << 21);
	unsigned int rt2 = (op->word >> 10) & 31, n = 1U << (op->word >> 30);
	unsigned int bytes = pair ? 2 * n : n;
	__u64 offset;
	__u64 addr = op->rn == 31 ? r->sp : reg_read(r, op->rn);
	unsigned char *p;

	if ((addr & (bytes - 1)) || (op->rn == 31 && (r->sctlr & 8) && (addr & 15))) {
		r->info = addr;
		r->fault = HKVM_DBT_FAULT_ALIGNMENT;
		return HKVM_DBT_DATA;
	}
	p = dbt_map(d, addr, bytes, load ? DBT_READ : DBT_WRITE);
	if (!p)
		return HKVM_DBT_DATA;
	offset = backing_offset(d, p);
	if (load) {
		reg_write(r, op->rd, read_le(p, n));
		if (pair)
			reg_write(r, rt2, read_le(p + n, n));
		if (!ordered) {
			d->exclusive_offset = offset;
			d->exclusive_bytes = bytes;
		}
	} else if (!ordered && (d->exclusive_bytes != bytes || d->exclusive_offset != offset)) {
		d->exclusive_bytes = 0;
		reg_write(r, op->rm, 1);
	} else {
		write_le(p, n, reg_read(r, op->rd));
		if (pair)
			write_le(p + n, n, reg_read(r, rt2));
		dbt_written(d, p);
		r->stores++;
		if (!ordered)
			reg_write(r, op->rm, 0);
	}
	return 0;
}

/* Shared with KVM_GET_ONE_REG. Never read the physical CPU as a fallback. */
bool dbt_cpu_id(const struct dbt *d, __u32 key, __u64 *value)
{
	__u64 v;

	switch (key) {
	case 0xd51b00e0: v = 4; break;          /* DCZID_EL0, 64 bytes */
	case 0xd51b0020: v = 0x8444c004; break; /* CTR_EL0, 64 B lines */
	case 0xd5180000: v = 0x000f0000; break; /* synthetic MIDR_EL1 */
	case 0xd51800a0: v = 0xc0000000; break; /* MPIDR_EL1, one CPU */
	case 0xd5180400: v = (d->flags & HKVM_DBT_F_BOARD) ? 0x1000011 : 0x11; break;       /* ID_AA64PFR0_EL1 */
	case 0xd5180700: v = 5; break;          /* ID_AA64MMFR0_EL1 */
	case 0xd51be000: v = DBT_TIMER_HZ; break; /* CNTFRQ_EL0 */
	case 0xd5190020: /* CLIDR_EL1 */
	case 0xd51800c0: /* REVIDR_EL1 */
	case 0xd5180420: /* ID_AA64PFR1_EL1 */
	case 0xd5180440: /* ID_AA64PFR2_EL1 */
	case 0xd5180480: /* ID_AA64ZFR0_EL1 */
	case 0xd51804a0: /* ID_AA64SMFR0_EL1 */
	case 0xd51804e0: /* ID_AA64FPFR0_EL1 */
	case 0xd5180520: /* ID_AA64DFR1_EL1 */
	case 0xd5180660: /* ID_AA64ISAR3_EL1 */
	case 0xd5180780: /* ID_AA64MMFR4_EL1 */
	case 0xd5180600: /* ID_AA64ISAR0_EL1 */
	case 0xd5180620: /* ID_AA64ISAR1_EL1 */
	case 0xd5180640: /* ID_AA64ISAR2_EL1 */
	case 0xd5180500: /* ID_AA64DFR0_EL1 */
	case 0xd5180720: /* ID_AA64MMFR1_EL1 */
	case 0xd5180740: /* ID_AA64MMFR2_EL1 */
	case 0xd5180760: /* ID_AA64MMFR3_EL1 */
		v = 0;
		break;
	default:
		/* AArch32 execution is absent. Expose its ID registers as zero. */
		if (key < 0xd5180100 || key >= 0xd5180400 || (key & 31))
			return false;
		v = 0;
	}
	*value = v;
	return true;
}

/* ESR_ELx_EC_SYS64, IL=1. Only the allocated EL0 timer register
 * encodings below can be denied by the virtual CNTKCTL. */
static __u32 timer_trap_esr(__u32 w)
{
	switch (w & ~((1U << 21) | 31U)) {
	case 0xd51be000: case 0xd51be020: case 0xd51be040:
	case 0xd51be200: case 0xd51be220: case 0xd51be240:
	case 0xd51be300: case 0xd51be320: case 0xd51be340:
		if (!(w & (1U << 21)) && !(w & 0xf00))
			return 0; /* writes to read-only counters */
		return 0x62000000U | (((w >> 19) & 3) << 20) |
		       (((w >> 5) & 7) << 17) | (((w >> 16) & 7) << 14) |
		       (((w >> 12) & 15) << 10) | ((w & 31) << 5) |
		       (((w >> 8) & 15) << 1) | ((w >> 21) & 1);
	default:
		return 0;
	}
}

static unsigned int sysreg(struct dbt *d, const struct dbt_op *op)
{
	struct hkvm_dbt_result *r = d->r;
	bool read = op->word & (1U << 21);
	__u32 key = op->word & ~((1U << 21) | 31U);
	__u64 v = reg_read(r, op->rd);
	__u64 *reg = NULL;

	if (d->user) {
		switch (key) {
		case 0xd51be200: case 0xd51be220: case 0xd51be240:
			if (!(d->ledger.cntkctl & (1U << 9)))
				return HKVM_DBT_SYSREG;
			break;
		case 0xd51be300: case 0xd51be320: case 0xd51be340:
			if (!(d->ledger.cntkctl & (1U << 8)))
				return HKVM_DBT_SYSREG;
			break;
		case 0xd51be000: if (!read || !(d->ledger.cntkctl & 3)) return HKVM_DBT_SYSREG; break;
		case 0xd51be020: if (!read || !(d->ledger.cntkctl & 1)) return HKVM_DBT_SYSREG; break;
		case 0xd51be040: if (!read || !(d->ledger.cntkctl & 2)) return HKVM_DBT_SYSREG; break;
		case 0xd51b0020: if (!read || !(r->sctlr & (1ULL << 15))) return HKVM_DBT_SYSREG; break;
		case 0xd51b00e0: if (!read) return HKVM_DBT_SYSREG; break;
		default: return HKVM_DBT_SYSREG;
		}
	}
	switch (key) {
	case 0xd5181000: /* SCTLR_EL1 */
		if (!read && (v & 1) && !(d->flags & HKVM_DBT_F_STAGE1)) {
			r->info = v;
			return HKVM_DBT_MMU;
		}
		if (!read && (v & (1ULL << 25))) /* EE */
			return HKVM_DBT_STATE;
		reg = &r->sctlr;
		break;
	case 0xd5182000: reg = &r->ttbr0; break;
	case 0xd5182020: reg = &r->ttbr1; break;
	case 0xd5182040: reg = &r->tcr; break;
	case 0xd51000a0: case 0xd51000e0: /* DBGBCR0, DBGWCR0 */
		if (!read && (v & 1)) /* no breakpoint delivery */
			return HKVM_DBT_STATE;
		reg = &d->debug[(key >> 5) & 3];
		break;
	case 0xd5100080: case 0xd51000c0: /* DBGBVR0, DBGWVR0 */
		reg = &d->debug[(key >> 5) & 3];
		break;
	case 0xd5101380: reg = &d->osdlr; v &= 1; break; /* OSDLR_EL1 */
	case 0xd5101080: /* OSLAR_EL1, no physical debug state */
		if (read)
			return HKVM_DBT_SYSREG;
		d->oslock = v & 1;
		return 0;
	case 0xd5101180: v = 8 | (d->oslock << 1); break; /* OSLSR_EL1 */
	case 0xd518a200: reg = &d->mair; break;
	case 0xd51be020: /* CNTPCT_EL0 */
	case 0xd51be040: v = dbt_clock(d); break; /* CNTVCT_EL0 */
	default:
		if (read && dbt_cpu_id(d, key, &v))
			break;
		if (!(d->flags & HKVM_DBT_F_BOARD) ||
		    (!dbt_timer_register(d, key, read, &v) && !hv_gicv3_icc(&d->ledger.gic, key, read, &v)))
			return HKVM_DBT_SYSREG;
		if (!read)
			return 0;
		break;
	}
	if (read)
		reg_write(r, op->rd, reg ? *reg : v);
	else if (reg) {
		if (*reg != v && (reg == &r->sctlr || reg == &r->ttbr0 || reg == &r->ttbr1 ||
				  reg == &r->tcr || reg == &d->mair))
			dbt_tlb_flush(d);
		*reg = v;
	} else
		return HKVM_DBT_SYSREG;
	return 0;
}

/* Only architected stage-1 faults are injected. An address outside the
 * board, a malformed table PA or an unsupported format stays a host exit. */
static bool inject_abort(struct dbt *d, bool fetch)
{
	struct hkvm_dbt_result *r = d->r;
	unsigned int ec = (fetch ? 0x20 : 0x24) + !d->user;
	unsigned int fsc;

	if (!(d->flags & HKVM_DBT_F_EXCEPTIONS) || !(r->sctlr & 1) || !d->vbar)
		return false;
	switch (r->fault) {
	case HKVM_DBT_FAULT_DESCRIPTOR: fsc = 4 + d->fault_level; break;
	case HKVM_DBT_FAULT_AF: fsc = 8 + d->fault_level; break;
	case HKVM_DBT_FAULT_PERMISSION: fsc = 12 + d->fault_level; break;
	default: return false;
	}
	r->far = r->info;
	r->esr = (ec << 26) | (1U << 25) | (d->fault_write ? 64 : 0) | fsc;
	r->info = r->fault = r->reason = 0;
	r->aborts++;
	hv_take_exception(d, 0, r->pc);
	return true;
}

static unsigned int execute(struct dbt *d, const struct dbt_op *op)
{
	struct hkvm_dbt_result *r = d->r;
	__u32 w = op->word;
	unsigned int width = w >> 31 ? 64 : 32;
	unsigned int opc = (w >> 29) & 3;
	unsigned int shift = (w >> 22) & 3;
	__u64 a = reg_read(r, op->rn), b = reg_read(r, op->rm), v = 0;
	__u64 dest = reg_read(r, op->rd), next = r->pc + 4;
	bool write = false;
	unsigned int reason;

	if ((d->bus || d->user) && op->kind == OP_EXIT && op->imm == HKVM_DBT_SVC) {
		r->esr = 0x56000000 | ((w >> 5) & 0xffff);
		r->syscalls++;
		hv_take_exception(d, 0, next);
		return 0;
	}
	if (d->user) {
		if (op->kind == OP_ERET ||
		    (op->kind == OP_ZERO && !(r->sctlr & (1ULL << 14))) ||
		    (op->kind == OP_NOP && (w & 0xfff80000) == 0xd5080000))
			return HKVM_DBT_STATE;
		if (op->kind == OP_EXIT)
			return op->imm;
	}
	switch (op->kind) {
	case OP_NOP:
		break;
	case OP_SCALAR_FP:
		if (dbt_fp_execute(d, op, a, condition(w >> 12, r->nzcv), &v))
			reg_write(r, op->rd, v);
		break;
	case OP_FMOV:
		if (w & (1U << 16)) {
			if (!op->imm)
				memset(d->vec[op->rd], 0, 16);
			write_le(d->vec[op->rd] + op->imm, width / 8, a);
		} else {
			reg_write(r, op->rd, read_le(d->vec[op->rn] + op->imm, width / 8));
		}
		break;
	case OP_LANE: {
		unsigned int index = (((w >> 16) & 31) - op->imm) >> 1;
		unsigned int type = (w >> 12) & 3;

		if (type == 1) {
			write_le(d->vec[op->rd] + index, op->imm, a);
		} else {
			v = read_le(d->vec[op->rn] + index, op->imm);
			if (type == 2)
				v = sign_extend_bits(v, 8 * op->imm);
			reg_write(r, op->rd, w & (1U << 30) ? v : (__u32)v);
		}
		break;
	}
	case OP_WIDEN: case OP_MODIFIED_IMM: case OP_FP_IMM: case OP_FP_COPY: case OP_CNT: case OP_ADDV:
	case OP_INS_ELEMENT: case OP_DUP_ELEMENT: case OP_VSHIFT: case OP_REV32:
	case OP_VADD: case OP_VSUB:
	case OP_VECTOR: case OP_VECTOR_TRANSFER: case OP_ADDP: case OP_CMEQ:
		reason = vector_op(d, op);
		if (reason)
			return reason;
		break;
	case OP_ADDRESS:
		reg_write(r, op->rd, op->imm);
		break;
	case OP_WIDE:
		v = op->imm;
		if (opc == 0)
			v = ~v;
		if (opc == 3)
			v |= dest & ~(65535ULL << (16 * ((w >> 21) & 3)));
		write = true;
		break;
	case OP_ARITH_IMM:
	case OP_ARITH_REG:
	case OP_ARITH_EXT:
		if (op->kind != OP_ARITH_REG) {
			b = op->kind == OP_ARITH_IMM ? op->imm :
				extend_reg(b, w >> 13) << ((w >> 10) & 7);
		} else {
			b = shift_bits(b, shift, w >> 10, width);
		}
		v = arithmetic(r, a, b, width, opc & 2, opc & 1);
		write = true;
		break;
	case OP_LOGIC_IMM:
	case OP_LOGIC_REG:
		if (op->kind == OP_LOGIC_IMM) {
			b = op->imm;
		} else {
			b = shift_bits(b, shift, w >> 10, width);
			if (w & (1U << 21))
				b = ~b;
		}
		v = opc == 1 ? a | b : opc == 2 ? a ^ b : a & b;
		if (opc == 3)
			r->nzcv = nz(v, width);
		write = true;
		break;
	case OP_BITFIELD:
		v = bitfield(w, a, dest, width);
		write = true;
		break;
	case OP_UNARY:
		v = unary(a, (w >> 10) & 63, width);
		write = true;
		break;
	case OP_EXTRACT:
		shift = (w >> 10) & 63;
		v = (b & ones(width)) >> shift;
		if (shift)
			v |= a << (width - shift);
		write = true;
		break;
	case OP_SHIFT:
		v = shift_bits(a, (w >> 10) & 3, b, width);
		write = true;
		break;
	case OP_MUL_HIGH:
		v = ((unsigned __int128)a * b) >> 64;
		if (!(w & (1U << 23))) {
			if (a >> 63)
				v -= b;
			if (b >> 63)
				v -= a;
		}
		write = true;
		break;
	case OP_DIVIDE: {
		/* Unsigned magnitudes cover SDIV(INT_MIN, -1) without C UB. */
		bool negative = false;

		a &= ones(width);
		b &= ones(width);
		if (w & (1U << 10)) {
			negative = (a ^ b) >> (width - 1);
			if (a >> (width - 1))
				a = -a & ones(width);
			if (b >> (width - 1))
				b = -b & ones(width);
		}
		v = b ? a / b : 0;
		if (negative)
			v = -v;
		write = true;
		break;
	}
	case OP_MADD:
		if (w & (1U << 21)) { /* signed or unsigned widening multiply */
			unsigned int option = w & (1U << 23) ? 2 : 6;

			a = extend_reg(a, option);
			b = extend_reg(b, option);
		}
		v = reg_read(r, (w >> 10) & 31);
		v = (w & (1U << 15)) ? v - a * b : v + a * b;
		write = true;
		break;
	case OP_CARRY: {
		/* ADC/SBC both use AddWithCarry, with NOT(Rm) for SBC. */
		__u64 mask = ones(width), carry = (r->nzcv >> 1) & 1;

		a &= mask;
		b = (opc & 2 ? ~b : b) & mask;
		v = (a + b + carry) & mask;
		if (opc & 1) {
			__u64 overflow = ~(a ^ b) & (a ^ v);

			r->nzcv = nz(v, width) | ((v < a || (carry && v == a)) ? 2 : 0) |
				  ((overflow >> (width - 1)) & 1);
		}
		write = true;
		break;
	}
	case OP_SELECT:
		v = a;
		if (!condition(w >> 12, r->nzcv)) {
			v = opc & 2 ? ~b : b;
			v += (w >> 10) & 1;
		}
		write = true;
		break;
	case OP_COMPARE:
		if (condition(w >> 12, r->nzcv)) {
			if (w & (1U << 11))
				b = op->rm;
			arithmetic(r, a, b, width, opc & 2, true);
		} else {
			r->nzcv = w & 15;
		}
		break;
	case OP_LOAD: case OP_LOAD_PAIR: case OP_LITERAL:
	case OP_STORE: case OP_STORE_PAIR:
		reason = memory(d, op);
		if (reason)
			return reason;
		break;
	case OP_ATOMIC:
		reason = atomic_access(d, op);
		if (reason)
			return reason;
		break;
	case OP_CLREX:
		d->exclusive_bytes = 0;
		break;
	case OP_ZERO: {
		unsigned char *line;

		if (!(r->sctlr & 1)) /* no Device memory zeroing */
			return HKVM_DBT_STATE;
		line = dbt_map(d, dest & ~63ULL, 64, DBT_WRITE);
		if (!line)
			return HKVM_DBT_DATA;
		memset(line, 0, 64);
		dbt_written(d, line);
		r->stores++;
		break;
	}
	case OP_JUMP: case OP_INDIRECT:
		next = guest_branch(r, op, next);
		break;
	case OP_COND:
		if (condition(w, r->nzcv))
			next = op->imm;
		break;
	case OP_CB:
		if (!!(dest & ones(width)) == ((w >> 24) & 1))
			next = op->imm;
		break;
	case OP_TB:
		if (((dest >> (((w >> 26) & 32) | ((w >> 19) & 31))) & 1) ==
		    ((w >> 24) & 1))
			next = op->imm;
		break;
	case OP_TLBI:
		if (d->user)
			return HKVM_DBT_STATE;
		/* This vCPU has no shared translations. A conservative flush
		 * covers VA, ASID, last-level and shareable variants. */
		dbt_tlb_flush(d);
		break;
	case OP_SYSREG:
		reason = sysreg(d, op);
		if (reason)
			return reason;
		break;
	case OP_ERET:
		return hv_eret(d);
	case OP_EXIT:
		/* A virtual PSCI 0.2 conduit. No host HVC, SMC or power operation. */
		if (d->bus && (op->imm == HKVM_DBT_SMC ||
			       (op->imm == HKVM_DBT_HVC && w != 0xd4000002))) {
			/* Only HVC #0 is a conduit. Never call physical firmware. */
			r->x[0] = ~0ULL;
			break;
		}
		if ((d->flags & HKVM_DBT_F_BOARD) && w == 0xd4000002) {
			switch ((__u32)r->x[0]) {
			case 0x84000000: r->x[0] = 2; break; /* PSCI_VERSION */
			case 0x84000006: r->x[0] = 2; break; /* no resident trusted OS */
			case 0x84000008: return HKVM_DBT_POWEROFF;
			case 0x84000009: return HKVM_DBT_REBOOT;
			default: r->x[0] = ~0ULL; break; /* NOT_SUPPORTED */
			}
			break;
		}
		if ((d->flags & HKVM_DBT_F_BOARD) &&
		    (op->imm == HKVM_DBT_WFI || op->imm == HKVM_DBT_WFE) &&
		    hv_wait_ready(d, op->imm == HKVM_DBT_WFE))
			break;
		return op->imm;
	default:
		return HKVM_DBT_UNSUPPORTED;
	}
	if (write) {
		v &= ones(width);
		reg_write(r, op->rd, v);
	}
	r->pc = next;
	return 0;
}

void dbt_bus_reset(struct dbt *d, struct hkvm_dbt_result *out, struct dbt_bus *bus)
{
	memset(d, 0, sizeof(*d));
	memset(out, 0, sizeof(*out));
	memset(&bus->io, 0, sizeof(bus->io));
	d->r = out;
	d->bus = bus;
	d->flags = HKVM_DBT_F_BOARD | HKVM_DBT_F_STAGE1 | HKVM_DBT_F_EXCEPTIONS;
	d->ledger.daif = 0x3c0;
	d->spsel = 1;
	out->current_el = 1;
	hv_gicv3_init(&d->ledger.gic);
	d->ledger.gic.waker = 0;
	d->ledger.gic.lpi.present = bus->its.ready;
}

#ifndef __KERNEL__
int hosted_dbt_prepare(const struct hkvm_dbt_input *in, struct hkvm_dbt_result *out,
		       unsigned char *ram, unsigned int ram_size, void *scratch)
{
	struct dbt *d = scratch;

	if (!out || !ram || !d || hosted_dbt_validate(in) || ram_size != hosted_dbt_buffer_size(in))
		return -EINVAL;
	memset(d, 0, sizeof(*d));
	memset(out, 0, sizeof(*out));
	d->r = out;
	d->version = (__u64 *)(d + 1);
	memset(d->version, 0, sizeof(__u64) * (ram_size / DBT_PAGE));
	d->ram = ram;
	d->size = in->ram_size;
	d->ram_offset = ram_size - d->size;
	d->flags = in->flags;
	d->ledger.daif = 0x3c0;
	out->pc = (d->ram_offset ? 0 : HKVM_DBT_BASE) + in->entry_offset;
	out->x[0] = in->x0;
	d->spsel = 1;
	out->current_el = 1;
	if (in->flags & HKVM_DBT_F_BOARD)
		hv_gicv3_init(&d->ledger.gic);
	/* Firmware receives a running boot CPU. There is no earlier EL3
	 * stage to clear ProcessorSleep on its redistributor. */
	if (in->flags & HKVM_DBT_F_FIRMWARE)
		d->ledger.gic.waker = 0;
	if (in->flags & HKVM_DBT_F_PREPARE)
		hv_prepare(d, d->ram_offset ? HKVM_DBT_BANK : in->size);
	return 0;
}

#endif

/* Count attempts, including instruction aborts that never enter a block. */
static inline int dbt_poll(const struct dbt *d)
{
#ifdef __KERNEL__
	cond_resched();
	if ((d->immediate_exit && READ_ONCE(*d->immediate_exit)) || signal_pending(current))
		return -EINTR;
#else
	if (d->immediate_exit && *d->immediate_exit)
		return -EINTR;
#endif
	/* A slot writer needs the VM lock, not a userspace KVM_RUN exit. */
	if (!d->bus || !d->bus->slot_update_pending || !d->bus->slot_update_pending(d->bus))
		return 0;
	return HKVM_DBT_BUDGET;
}

int hosted_dbt_resume(void *scratch, unsigned int budget, __u64 stop_pc)
{
	struct dbt *d = scratch;
	struct hkvm_dbt_result *out;
	struct dbt_block *previous = NULL;
	unsigned int charged = 0;
	int poll;

	if (!d || !d->r || !budget || budget > HKVM_DBT_MAX_STEPS || (stop_pc & 3))
		return -EINVAL;
	if (d->bus && d->bus->io.pending)
		return -EBUSY;
	if (d->bus && d->bus->its.ready) {
		d->bus->its.budget = DBT_ITS_BUDGET;
		dbt_its_progress(d);
	}
	if (!d->started && d->bus && !(d->r->sctlr & 1))
		hv_prepare(d, 0);
	if (!d->started) {
		__u64 count = dbt_clock(d);

		d->started = true;
		dbt_set_clock(d, count);
	}
	out = d->r;
	out->info = out->fault = out->insn = out->steps = out->reason = 0;
	while (charged < budget) {
		struct dbt_block *b;
		unsigned int i;

		if (!(charged & DBT_POLL_MASK) && (poll = dbt_poll(d)))
			goto stop;
		if ((d->flags & HKVM_DBT_F_BOARD) && hv_inject_interrupt(d))
			previous = NULL;
		b = hv_dispatch(d, previous);
		if (!b) {
			if (inject_abort(d, true)) {
				charged++;
				previous = NULL;
				continue;
			}
			out->info = out->pc;
			out->reason = HKVM_DBT_FETCH;
			return 0;
		}
		d->r->dispatches++;
		if (b->prepared) {
			out->prepared_hits++;
			b->prepared = false;
		}
		for (i = 0; i < b->count && charged < budget; i++) {
			const struct dbt_op *op = &b->ops[i];

			/* The dispatcher already checked the first op. */
			if (i && !(charged & DBT_POLL_MASK) && (poll = dbt_poll(d)))
				goto stop;
			if (stop_pc && stop_pc == out->pc) {
				out->reason = HKVM_DBT_BREAKPOINT;
				out->insn = op->word;
				return 0;
			}
			if (b->runs[i].count) {
				unsigned int n = hv_try_run(d, b, i, budget - charged, charged, stop_pc);

				if (n) {
					out->steps += n;
					out->total_steps += n;
					charged += n;
					i += n - 1;
					continue;
				}
			}
			/* A denied run falls back to precise, ordered checks. CPACR
			 * writes and exception returns always terminate a block. */
			if ((b->fp_ops & (1U << i)) && !hv_fp_enabled(d)) {
				if (!(d->flags & HKVM_DBT_F_EXCEPTIONS)) {
					out->reason = HKVM_DBT_STATE;
					out->insn = op->word;
					return 0;
				}
				/* Do not retire the op or advance ELR. ERET retries it. */
				out->esr = 0x1fe00000; /* EC=7, IL, CV, AL */
				hv_take_exception(d, 0, out->pc);
				charged++;
				b = NULL;
				break;
			}
#if HV_NATIVE_NEON
			if (op->kind == OP_NEON) {
				unsigned int n = 1, done;

				while (i + n < b->count && n < budget - charged &&
				       ((charged + n) & DBT_POLL_MASK) && b->ops[i + n].kind == OP_NEON &&
				       (!stop_pc || out->pc + 4 * n != stop_pc))
					n++;
				done = hv_neon_run(d, op, n);
				if (!done) {
					out->reason = HKVM_DBT_STATE;
					out->insn = op->word;
					return 0;
				}
				out->neon_steps += done;
				out->neon_runs++;
				out->pc += done * 4;
				out->steps += done;
				out->total_steps += done;
				charged += done;
				i += done - 1;
				continue;
			}
#endif
			charged++;
			if (op->kind == OP_LOCAL || op->kind == OP_RECHECK) {
				out->reason = hv_apply_local(d, op);
				if (!out->reason) {
					out->pc += 4;
					out->local_steps++;
				}
			} else {
				out->reason = execute(d, op);
			}
			if (out->reason) {
				/* BRK and illegal EL0 firmware calls are guest faults.
				 * Preserve the fault PC and discard any translated tail. */
				if (d->bus && (out->reason == HKVM_DBT_BRK ||
				    (d->user && (out->reason == HKVM_DBT_HVC ||
						 out->reason == HKVM_DBT_SMC)))) {
					out->esr = out->reason == HKVM_DBT_BRK ?
						0xf2000000U | ((op->word >> 5) & 0xffff) : 1U << 25;
					out->reason = 0;
					hv_take_exception(d, 0, out->pc);
					b = NULL;
					break;
				}
				if (out->reason == HKVM_DBT_SYSREG && d->user &&
				    (d->flags & HKVM_DBT_F_EXCEPTIONS) && (d->flags & HKVM_DBT_F_BOARD)) {
					__u32 esr = timer_trap_esr(op->word);

					if (esr) {
						out->esr = esr;
						out->reason = 0;
						hv_take_exception(d, 0, out->pc);
						b = NULL;
						break;
					}
				}
				/* No FEAT_IDST. Both folded and slow EL0 ID reads trap
				 * at the original PC. Discard the rest of this block. */
				if (out->reason == HKVM_DBT_SYSREG && d->user &&
				    (op->word & 0xfffff000U) == 0xd5380000U &&
				    d->vbar && (d->flags & HKVM_DBT_F_EXCEPTIONS)) {
					out->esr = 1U << 25;
					out->reason = 0;
					hv_take_exception(d, 0, out->pc);
					b = NULL;
					break;
				}
				if (out->reason == HKVM_DBT_DATA && inject_abort(d, false)) {
					b = NULL;
					break;
				}
				out->insn = op->word;
				return 0;
			}
			if (d->fallback_counts)
				d->fallback_counts[op->kind]++;
			out->fallback_steps++;
			out->steps++;
			out->total_steps++;
		}
		previous = b;
	}
	poll = HKVM_DBT_BUDGET;
stop:
	if (poll < 0)
		return poll;
	out->reason = poll;
	return 0;
}

#ifndef __KERNEL__
int hosted_dbt_run(const struct hkvm_dbt_input *in, struct hkvm_dbt_result *out,
		   unsigned char *ram, unsigned int ram_size, void *scratch)
{
	int rc = hosted_dbt_prepare(in, out, ram, ram_size, scratch);

	return rc ? rc : hosted_dbt_resume(scratch, in->budget, in->stop_pc);
}
#endif
