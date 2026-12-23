/* SPDX-License-Identifier: GPL-2.0-only */
/* Closed set of Armv8.0 AdvSIMD integer encodings. Expand once for the
 * front end and once for the module's immutable text. Vd/Vn/Vm are zero.
 * No FP status, saturating, memory, GPR, optional or control operations. */
#define PAIR(F, v) F(v) F((v) | 0x40000000)
#define SIZES(F, v) PAIR(F, v) PAIR(F, (v) | 0x00400000) PAIR(F, (v) | 0x00800000)
#define WIDE(F, v) SIZES(F, v) F((v) | 0x40c00000)
#define BOTH(F, v) PAIR(F, v) PAIR(F, (v) | 0x20000000)
#define TWO(F, v, s) F(v) F((v) + (s))
#define FOUR(F, v, s) TWO(F, v, s) TWO(F, (v) + 2*(s), s)
#define EIGHT(F, v, s) FOUR(F, v, s) FOUR(F, (v) + 4*(s), s)
#define SIXTEEN(F, v, s) EIGHT(F, v, s) EIGHT(F, (v) + 8*(s), s)
#define THIRTYTWO(F, v, s) SIXTEEN(F, v, s) SIXTEEN(F, (v) + 16*(s), s)
#define SIXTYFOUR(F, v, s) THIRTYTWO(F, v, s) THIRTYTWO(F, (v) + 32*(s), s)

/* Table lengths 1..4, wrapping at V31. */
EIGHT(HV_TABLE, 0x0e000000, 0x1000)
EIGHT(HV_TABLE, 0x4e000000, 0x1000)
/* EXT, all legal byte offsets. */
EIGHT(HV_THREE, 0x2e000000, 0x800)
SIXTEEN(HV_THREE, 0x6e000000, 0x800)
/* AND, BIC, ORR, ORN, EOR, BSL, BIT, BIF */
BOTH(HV_THREE, 0x0e201c00)
BOTH(HV_THREE, 0x0e601c00)
BOTH(HV_THREE, 0x0ea01c00)
BOTH(HV_THREE, 0x0ee01c00)
WIDE(HV_THREE, 0x0e208400) /* ADD */
WIDE(HV_THREE, 0x2e208400) /* SUB */
WIDE(HV_THREE, 0x0e208c00) /* CMTST */
WIDE(HV_THREE, 0x2e208c00) /* CMEQ */
WIDE(HV_THREE, 0x0e20bc00) /* ADDP */
WIDE(HV_THREE, 0x0e001800) /* UZP1 */
WIDE(HV_THREE, 0x0e005800) /* UZP2 */
WIDE(HV_THREE, 0x0e002800) /* TRN1 */
WIDE(HV_THREE, 0x0e006800) /* TRN2 */
WIDE(HV_THREE, 0x0e003800) /* ZIP1 */
WIDE(HV_THREE, 0x0e007800) /* ZIP2 */
SIZES(HV_THREE, 0x0e209c00) /* MUL */
SIZES(HV_THREE, 0x0e209400) /* MLA */
SIZES(HV_THREE, 0x2e209400) /* MLS */
SIZES(HV_THREE, 0x0e208000) /* SMLAL{2} */
SIZES(HV_THREE, 0x2e208000) /* UMLAL{2} */
SIZES(HV_THREE, 0x0e20c000) /* SMULL{2} */
SIZES(HV_THREE, 0x2e20c000) /* UMULL{2} */
/* Widening, indexed integer forms. S has five Vm bits and two
 * lane bits. H uses bit 20 for the lane and only four Vm bits. */
#define INDEX_S(v) BOTH(HV_THREE, v) BOTH(HV_THREE, (v) | 0x800) \
	BOTH(HV_THREE, (v) | 0x200000) BOTH(HV_THREE, (v) | 0x200800)
INDEX_S(0x0f802000) /* SMLAL / UMLAL */
INDEX_S(0x0f806000) /* SMLSL / UMLSL */
INDEX_S(0x0f80a000) /* SMULL / UMULL */
#undef INDEX_S
#ifdef HV_HALF
#define INDEX_H(v) BOTH(HV_HALF, v) BOTH(HV_HALF, (v) | 0x800)
#define INDEX_H4(v) INDEX_H(v) INDEX_H((v) | 0x100000) INDEX_H((v) | 0x200000) INDEX_H((v) | 0x300000)
INDEX_H4(0x0f402000)
INDEX_H4(0x0f406000)
INDEX_H4(0x0f40a000)
#undef INDEX_H4
#undef INDEX_H
#endif
SIZES(HV_TWO, 0x0e212800) /* XTN, XTN2 */
HV_TWO(0x5ee09800) /* CMEQ Dd, Dn, #0 */
HV_TWO(0x7ee08800) /* CMGE Dd, Dn, #0 */
PAIR(HV_TWO, 0x0e205800) /* CNT */
PAIR(HV_TWO, 0x2e605800) /* RBIT */
PAIR(HV_TWO, 0x2e205800) /* NOT */
PAIR(HV_TWO, 0x0e201800) /* REV16 */
PAIR(HV_TWO, 0x2e200800) /* REV32 B */
PAIR(HV_TWO, 0x2e600800) /* REV32 H */
SIZES(HV_TWO, 0x0e200800) /* REV64 */
WIDE(HV_TWO, 0x0e209800) /* CMEQ #0 */
PAIR(HV_TWO, 0x0e31b800) /* ADDV */
PAIR(HV_TWO, 0x0e71b800)
HV_TWO(0x4eb1b800)
/* DUP (element). The source always has 128 bits, even for a 64-bit result. */
#define DUP(v) PAIR(HV_TWO, v)
SIXTEEN(DUP, 0x0e010400, 0x20000)
EIGHT(DUP, 0x0e020400, 0x40000)
FOUR(DUP, 0x0e040400, 0x80000)
TWO(HV_TWO, 0x4e080400, 0x100000)
#undef DUP
/* Scalar DUP aliases MOV Bd/Hd/Sd/Dd, Vn.T[index]. All unused bits clear. */
SIXTEEN(HV_TWO, 0x5e010400, 0x20000)
EIGHT(HV_TWO, 0x5e020400, 0x40000)
FOUR(HV_TWO, 0x5e040400, 0x80000)
TWO(HV_TWO, 0x5e080400, 0x100000)
/* INS (element). Disallow misaligned source lanes. */
#define INS_B(v) SIXTEEN(HV_TWO, v, 0x800)
#define INS_H(v) EIGHT(HV_TWO, v, 0x1000)
#define INS_S(v) FOUR(HV_TWO, v, 0x2000)
#define INS_D(v) TWO(HV_TWO, v, 0x4000)
#define INS_ROW(F, v, s) F(v) F((v)+(s)) F((v)+2*(s)) F((v)+3*(s))
INS_ROW(INS_B, 0x6e010400, 0x20000)
INS_ROW(INS_B, 0x6e090400, 0x20000)
INS_ROW(INS_B, 0x6e110400, 0x20000)
INS_ROW(INS_B, 0x6e190400, 0x20000)
INS_ROW(INS_H, 0x6e020400, 0x40000)
INS_ROW(INS_H, 0x6e120400, 0x40000)
INS_ROW(INS_S, 0x6e040400, 0x80000)
INS_D(0x6e080400)
INS_D(0x6e180400)
#undef INS_ROW
#undef INS_D
#undef INS_S
#undef INS_H
#undef INS_B
#define SHIFT(v) THIRTYTWO(HV_TWO, (v)+0x80000, 0x10000) \
	SIXTEEN(HV_TWO, (v)+0x280000, 0x10000) EIGHT(HV_TWO, (v)+0x380000, 0x10000)
#define SHIFT_WIDE(v) SHIFT(v) SIXTYFOUR(HV_TWO, (v)+0x400000, 0x10000)
SHIFT(0x0f000400) /* SSHR */
SHIFT_WIDE(0x4f000400)
SHIFT(0x0f008400) /* SHRN, SHRN2 */
SHIFT(0x4f008400)
SIXTYFOUR(HV_TWO, 0x5f400400, 0x10000) /* SSHR D */
SIXTYFOUR(HV_TWO, 0x5f405400, 0x10000) /* SHL D */
SHIFT(0x2f000400) /* USHR */
SHIFT_WIDE(0x6f000400)
SHIFT(0x0f005400) /* SHL */
SHIFT_WIDE(0x4f005400)
SHIFT(0x2f005400) /* SLI */
SHIFT_WIDE(0x6f005400)
SHIFT(0x2f004400) /* SRI */
SHIFT_WIDE(0x6f004400)
SHIFT(0x0f00a400) /* SSHLL{2}, USHLL{2} */
SHIFT(0x4f00a400)
SHIFT(0x2f00a400)
SHIFT(0x6f00a400)
SIXTYFOUR(HV_TWO, 0x7f400400, 0x10000) /* USHR D */
#undef SHIFT_WIDE
#undef SHIFT
#undef SIXTYFOUR
#undef THIRTYTWO
#undef SIXTEEN
#undef EIGHT
#undef FOUR
#undef TWO
#undef BOTH
#undef WIDE
#undef SIZES
#undef PAIR
