// SPDX-License-Identifier: GPL-2.0-only
/* Scalar IEEE binary32 and binary64 operations for the software vCPU.
 * Finite values carry a normalized unsigned significand with bit 63 set,
 * an unbiased exponent, and a separate sign. Keep discarded bits sticky
 * until the one rounding step. No guest operation enters host FP context.
 */
#ifdef __KERNEL__
#include <linux/string.h>
#else
#include <stdbool.h>
#include <string.h>
#endif
#include "dbt-internal.h"

#define TOP (1ULL << 63)
#define FP_DN (1U << 25)
#define FP_FZ (1U << 24)
#define FP_IDC (1U << 7)
#define FP_IXC (1U << 4)
#define FP_UFC (1U << 3)
#define FP_OFC (1U << 2)
#define FP_DZC (1U << 1)
#define FP_IOC (1U << 0)

enum fp_class { FINITE, ZERO, INFINITY_VALUE, QUIET, SIGNALING };
enum rounding { NEAREST, PLUS, MINUS, TOWARD_ZERO };

struct number {
	__u64 sig;
	int exp;
	bool neg;
	enum fp_class kind;
};

static __u64 jam(__u64 v, unsigned int shift)
{
	if (!shift)
		return v;
	if (shift >= 64)
		return !!v;
	return (v >> shift) | !!(v & ones(shift));
}

static struct number normal(__u64 sig, int exp, bool neg)
{
	struct number n = { .neg = neg, .kind = ZERO };

	if (sig) {
		unsigned int offset = __builtin_clzll(sig);

		n.kind = FINITE;
		n.sig = sig << offset;
		n.exp = exp - (int)offset;
	}
	return n;
}

static struct number unpack(struct dbt *d, __u64 bits, unsigned int width)
{
	unsigned int frac = width == 64 ? 52 : 23;
	unsigned int bias = width == 64 ? 1023 : 127;
	unsigned int e = (bits >> frac) & (2 * bias + 1);
	struct number n = { .neg = bits >> (width - 1),
		.sig = (bits & ones(frac)) << (63 - frac) };

	if (e == 2 * bias + 1) {
		n.kind = !n.sig ? INFINITY_VALUE : n.sig & (TOP >> 1) ? QUIET : SIGNALING;
	} else if (!e) {
		if (n.sig && (d->fpcr & FP_FZ)) {
			d->fpsr |= FP_IDC;
			n.sig = 0;
		}
		return normal(n.sig, 1 - (int)bias, n.neg);
	} else {
		n.sig |= TOP;
		n.exp = (int)e - (int)bias;
	}
	return n;
}

static struct number invalid_fp(struct dbt *d)
{
	d->fpsr |= FP_IOC;
	return (struct number){ .kind = QUIET };
}

static __u64 pack(struct dbt *d, struct number n, unsigned int width)
{
	unsigned int frac = width == 64 ? 52 : 23;
	unsigned int shift = 63 - frac;
	int bias = width == 64 ? 1023 : 127, e = n.exp + bias;
	unsigned int mode = (d->fpcr >> 22) & 3;
	__u64 inf = (__u64)(2 * bias + 1) << frac;
	__u64 sign = (__u64)n.neg << (width - 1);
	__u64 tail, sig, half = 1ULL << (shift - 1);
	bool away = mode == (n.neg ? MINUS : PLUS);

	if (n.kind >= QUIET) {
		if (n.kind == SIGNALING)
			d->fpsr |= FP_IOC;
		return inf | (1ULL << (frac - 1)) |
			((d->fpcr & FP_DN) ? 0 : sign | (n.sig >> shift));
	}
	if (n.kind == INFINITY_VALUE)
		return sign | inf;
	if (n.kind == ZERO)
		return sign;
	if (e <= 0) {
		if (d->fpcr & FP_FZ) {
			d->fpsr |= FP_UFC;
			return sign;
		}
		n.sig = jam(n.sig, 1 - e);
	}
	tail = n.sig & ones(shift);
	sig = n.sig >> shift;
	if (tail) {
		d->fpsr |= FP_IXC;
		if (e <= 0)
			d->fpsr |= FP_UFC;
		if (away || (mode == NEAREST && (tail > half || (tail == half && (sig & 1)))))
			sig++;
	}
	/* Adding the implicit leading bit also handles a carry into the
	 * exponent and rounding up to the smallest normal. */
	if (e > 0)
		sig += (__u64)(e - 1) << frac;
	if (sig >= inf) {
		d->fpsr |= FP_OFC | FP_IXC;
		sig = (mode == NEAREST || away) ? inf : inf - 1;
	}
	return sign | sig;
}

/* FCVTZS/FCVTZU truncate, then saturate. An out of range conversion
 * reports invalid instead of inexact, including negative unsigned input. */
static __u64 integer(struct dbt *d, struct number n, unsigned int width, bool uns)
{
	__u64 mask = ones(width), mag, limit;
	bool lost;

	if (n.kind == ZERO)
		return 0;
	if (n.kind >= QUIET) {
		d->fpsr |= FP_IOC;
		return 0;
	}
	limit = uns ? (n.neg ? 0 : mask) : (mask >> 1) + n.neg;
	if (n.kind == INFINITY_VALUE || n.exp > 63)
		goto overflow;
	mag = n.exp < 0 ? 0 : n.sig >> (63 - n.exp);
	if (mag > limit)
		goto overflow;
	lost = n.exp < 0 || (n.exp < 63 && (n.sig & ones(63 - n.exp)));
	if (lost)
		d->fpsr |= FP_IXC;
	return (n.neg ? -mag : mag) & mask;
overflow:
	d->fpsr |= FP_IOC;
	return (n.neg ? -limit : limit) & mask;
}

static struct number add(struct dbt *d, struct number a, struct number b)
{
	bool down = ((d->fpcr >> 22) & 3) == MINUS;
	__u64 sum;

	if (a.kind == INFINITY_VALUE || b.kind == INFINITY_VALUE) {
		if (a.kind == b.kind && a.neg != b.neg)
			return invalid_fp(d);
		return a.kind == INFINITY_VALUE ? a : b;
	}
	if (a.kind == ZERO && b.kind == ZERO && a.neg != b.neg)
		return normal(0, 0, down);
	if (a.kind == ZERO)
		return b;
	if (b.kind == ZERO)
		return a;
	if (a.exp < b.exp || (a.exp == b.exp && a.sig < b.sig)) {
		struct number t = a;

		a = b;
		b = t;
	}
	b.sig = jam(b.sig, a.exp - b.exp);
	if (a.neg != b.neg)
		return normal(a.sig - b.sig, a.exp, a.sig == b.sig ? down : a.neg);
	sum = a.sig + b.sig;
	if (sum < a.sig) {
		sum = TOP | jam(sum, 1);
		a.exp++;
	}
	a.sig = sum;
	return a;
}

static struct number multiply(struct dbt *d, struct number a, struct number b)
{
	unsigned __int128 product;
	unsigned int shift;

	a.neg ^= b.neg;
	if (a.kind == INFINITY_VALUE || b.kind == INFINITY_VALUE) {
		if (a.kind == ZERO || b.kind == ZERO)
			return invalid_fp(d);
		a.kind = INFINITY_VALUE;
	} else if (a.kind == ZERO || b.kind == ZERO) {
		a.kind = ZERO;
	} else {
		product = (unsigned __int128)a.sig * b.sig;
		shift = (product >> 127) ? 64 : 63;
		a.sig = (__u64)(product >> shift) | !!((__u64)product & ones(shift));
		a.exp += b.exp + (int)shift - 63;
	}
	return a;
}

static struct number divide(struct dbt *d, struct number a, struct number b)
{
	__u64 rem, divisor, quotient = TOP;
	int i;

	a.neg ^= b.neg;
	if (a.kind == b.kind && a.kind != FINITE)
		return invalid_fp(d);
	if (a.kind != FINITE)
		return a;
	if (b.kind == ZERO) {
		d->fpsr |= FP_DZC;
		a.kind = INFINITY_VALUE;
		return a;
	}
	if (b.kind == INFINITY_VALUE)
		return normal(0, 0, a.neg);
	/* Inputs have at most 53 significant bits. Reserve one high bit
	 * for doubling the remainder, avoiding runtime 128-bit division. */
	rem = a.sig >> 1;
	divisor = b.sig >> 1;
	a.exp -= b.exp;
	if (rem < divisor) {
		rem <<= 1;
		a.exp--;
	}
	rem -= divisor;
	for (i = 62; i >= 10 && rem; i--) {
		rem <<= 1;
		if (rem >= divisor) {
			quotient |= 1ULL << i;
			rem -= divisor;
		}
	}
	a.sig = quotient | !!rem;
	return a;
}

static struct number arithmetic(struct dbt *d, struct number a, struct number b, unsigned int op)
{
	/* Arm gives priority to the first signaling NaN before quiet NaNs. */
	if (a.kind == SIGNALING || b.kind == SIGNALING)
		return a.kind == SIGNALING ? a : b;
	if (a.kind == QUIET || b.kind == QUIET)
		return a.kind == QUIET ? a : b;
	switch (op) {
	case 0: return multiply(d, a, b);
	case 1: return divide(d, a, b);
	case 3: b.neg = !b.neg; break;
	}
	return add(d, a, b);
}

static unsigned int compare(struct dbt *d, struct number a, struct number b, bool signal)
{
	bool less;

	if (a.kind >= QUIET || b.kind >= QUIET) {
		if (signal || a.kind == SIGNALING || b.kind == SIGNALING)
			d->fpsr |= FP_IOC;
		return 3; /* unordered */
	}
	if (a.kind == ZERO && b.kind == ZERO)
		return 6;
	if (a.neg != b.neg)
		return a.neg ? 8 : 2;
	if (a.kind != b.kind)
		less = a.kind == ZERO || b.kind == INFINITY_VALUE;
	else if (a.exp != b.exp)
		less = a.exp < b.exp;
	else if (a.sig != b.sig)
		less = a.sig < b.sig;
	else
		return 6;
	return less != a.neg ? 8 : 2;
}

enum scalar_op {
	FP_FROM_GPR = 1, FP_FROM_LANE, FP_TO_GPR, FP_TO_LANE, FP_RESIZE,
	FP_BINARY, FP_COMPARE, FP_SELECT, FP_ABS, FP_NEG,
};

unsigned int dbt_fp_decode(__u32 w)
{
	/* Fixed-point GPR forms encode (64 - fbits). Wn permits 1..32. */
	if ((w >> 31) || (w & (1U << 15))) {
		if ((w & 0x7fbe0000) == 0x1e020000)
			return FP_FROM_GPR;
		if ((w & 0x7fbe0000) == 0x1e180000)
			return FP_TO_GPR;
	}
	if ((w & 0x7fbefc00) == 0x1e220000) /* SCVTF, UCVTF */
		return FP_FROM_GPR;
	if ((w & 0xdfbffc00) == 0x5e21d800)
		return FP_FROM_LANE;
	if ((w & 0x7fbefc00) == 0x1e380000) /* FCVTZS, FCVTZU */
		return FP_TO_GPR;
	if ((w & 0xdfbffc00) == 0x5ea1b800)
		return FP_TO_LANE;
	if ((w & 0xfffffc00) == 0x1e22c000 || (w & 0xfffffc00) == 0x1e624000)
		return FP_RESIZE;
	if ((w & 0xffa0cc00) == 0x1e200800) /* FMUL, FDIV, FADD, FSUB */
		return FP_BINARY;
	if ((w & 0xffa0fc0f) == 0x1e202000 || (w & 0xffbffc0f) == 0x1e202008)
		return FP_COMPARE;
	if ((w & 0xffa00c00) == 0x1e200c00)
		return FP_SELECT;
	if ((w & 0xffbffc00) == 0x1e20c000)
		return FP_ABS;
	if ((w & 0xffbffc00) == 0x1e214000)
		return FP_NEG;
	return 0;
}

/* Return true only when the destination is a GPR. The caller handles ZR. */
bool dbt_fp_execute(struct dbt *d, const struct dbt_op *op, __u64 gpr, bool cond, __u64 *out)
{
	__u32 w = op->word;
	unsigned int width = (w & (1U << 22)) ? 64 : 32;
	unsigned int int_width = (w >> 31) ? 64 : 32;
	int fbits = (w & (1U << 21)) ? 0 : 64 - (int)((w >> 10) & 63);
	bool uns = w & (1U << 16), neg;
	__u64 a = read_le(d->vec[op->rn], width / 8), b, v;
	struct number x, y;

	switch (op->imm) {
	case FP_ABS: v = a & ones(width - 1); break;
	case FP_NEG: v = a ^ (1ULL << (width - 1)); break;
	case FP_SELECT:
		v = cond ? a : read_le(d->vec[op->rm], width / 8);
		break;
	case FP_FROM_GPR:
	case FP_FROM_LANE:
		if (op->imm == FP_FROM_LANE) {
			int_width = width;
			uns = w & (1U << 29);
		} else {
			a = gpr & ones(int_width);
		}
		neg = !uns && (a >> (int_width - 1));
		if (neg)
			a = -a & ones(int_width);
		v = pack(d, normal(a, 63 - fbits, neg), width);
		break;
	case FP_TO_GPR:
		x = unpack(d, a, width);
		x.exp += fbits;
		*out = integer(d, x, int_width, uns);
		return true;
	case FP_TO_LANE:
		v = integer(d, unpack(d, a, width), width, w & (1U << 29));
		break;
	case FP_RESIZE:
		v = pack(d, unpack(d, a, width), 96 - width);
		break;
	case FP_COMPARE:
	case FP_BINARY:
		b = (w & 8) && op->imm == FP_COMPARE ? 0 : read_le(d->vec[op->rm], width / 8);
		x = unpack(d, a, width);
		y = unpack(d, b, width);
		if (op->imm == FP_COMPARE) {
			d->r->nzcv = compare(d, x, y, w & 16);
			return false;
		}
		v = pack(d, arithmetic(d, x, y, (w >> 12) & 3), width);
		break;
	default:
		return false;
	}
	write_le(d->vec[op->rd], 8, v);
	memset(d->vec[op->rd] + 8, 0, 8);
	return false;
}
