// SPDX-License-Identifier: GPL-2.0
/* Probe the AArch64 Image entry convention and find /chosen/bootargs in
 * QEMU's generated DTB. No runtime, library or host system calls.
 */
typedef unsigned char u8;
typedef unsigned int u32;
typedef unsigned long u64;

static u32 be32(const u8 *ptr)
{
	return __builtin_bswap32(*(const u32 *)ptr);
}

static int equal(const u8 *p, const char *word, const u8 *end)
{
	while (p < end && *p == (u8)*word) {
		if (!*word)
			return 1;
		word++;
		p++;
	}
	return 0;
}

static const u8 *find_args(const u8 *dtb, u32 size)
{
	u32 pos = be32(dtb + 8), strings = be32(dtb + 12);
	u32 names = be32(dtb + 32), len = be32(dtb + 36);
	u32 depth = 0, chosen = 0, end;

	if ((pos & 3) || pos > size || len > size - pos || strings > size || names > size - strings)
		return 0;
	end = pos + len;
	while (pos + 4 <= end) {
		u32 tag = be32(dtb + pos);

		pos += 4;
		if (tag == 1) { /* FDT_BEGIN_NODE */
			depth++;
			if (depth == 2)
				chosen = equal(dtb + pos, "chosen", dtb + end);
			while (pos < end && dtb[pos])
				pos++;
			pos = (pos + 4) & ~3U;
		} else if (tag == 2 && depth) {
			depth--;
		} else if (tag == 3 && pos + 8 <= end) { /* FDT_PROP */
			u32 bytes = be32(dtb + pos), name = be32(dtb + pos + 4);

			pos += 8;
			if (bytes > end - pos || name >= names)
				return 0;
			if (depth == 2 && chosen && bytes == 17 && !dtb[pos + 16] &&
			    equal(dtb + strings + name, "bootargs", dtb + strings + names))
				return dtb + pos;
			pos = (pos + bytes + 3) & ~3U;
		} else if (tag != 4) {
			break;
		}
	}
	return 0;
}

void sh_boot(const u8 *dtb, u64 x1, u64 x2, u64 x3, u64 el, u64 daif, u64 sctlr)
{
	volatile u64 *out = (volatile u64 *)0x40300000UL;
	const u8 *args;
	u32 size;

	out[0] = (u64)dtb;
	out[1] = x1 | x2 | x3;
	out[2] = el;
	out[3] = daif | (sctlr & 1);
	if ((u64)dtb < 0x40000000 || (u64)dtb > 0x44000000 - 40 || ((u64)dtb & 7))
		return;
	out[4] = be32(dtb);
	size = be32(dtb + 4);
	out[5] = size;
	if (out[4] != 0xd00dfeed || size < 40 || size > 0x44000000 - (u64)dtb ||
	    size > 0x200000)
		return;
	args = find_args(dtb, size);
	if (args)
		for (u32 i = 0; i < 16; i++)
			((volatile u8 *)out)[48 + i] = args[i];
}
