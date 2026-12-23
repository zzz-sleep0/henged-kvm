// SPDX-License-Identifier: GPL-2.0-only
/* Firmware-visible devices on a single QEMU virt-style board. CFI command
 * writes change only the per-VM flash copy. No backing file or host DMA. */
#ifdef __KERNEL__
#include <linux/string.h>
#else
#include <stdbool.h>
#include <string.h>
#endif
#include "dbt-internal.h"

#define ERASE_SIZE (256U << 10)
#define FW_CFG 0x09020000ULL
#define RTC 0x09010000ULL

/* Both banks are 32-bit wide, with two parallel 16-bit devices. */
static __u32 query(unsigned int index)
{
	static const unsigned char table[] = {
	    [0x10] = 'Q',
	    'R',
	    'Y',
	    1,
	    0,
	    0x31,
	    0,
	    [0x1b] = 0x27,
	    0x36,
	    [0x1f] = 7,
	    7,
	    10,
	    0,
	    [0x23] = 4,
	    4,
	    4,
	    0,
	    [0x27] = 25,
	    2,
	    0,
	    [0x2a] = DBT_FLASH_BUFFER_LOG,
	    0,
	    1,
	    0xff,
	    0,
	    0,
	    2,
	    [0x31] = 'P',
	    'R',
	    'I',
	    '1',
	    '0',
	};
	return index < sizeof(table) ? table[index] : 0;
}

enum flash_stage { IDLE, COUNT, DATA, CONFIRM };

static void flash_finish(struct dbt_flash *f, unsigned int error)
{
	f->status |= error;
	f->cmd = 0x70;
	f->stage = IDLE;
	f->count = f->used = 0;
}

static void program(struct dbt *d, struct dbt_flash *f, unsigned int bank)
{
	unsigned int i;

	if (!bank) {
		flash_finish(f, 0x10);
		return;
	}
	for (i = 0; i < f->used; i++) {
		unsigned char *p = d->ram + f->start + 4 * i;

		write_le(p, 4, read_le(p, 4) & f->pending[i]);
	}
	flash_finish(f, 0);
}

static void flash_sequence(struct dbt *d, struct dbt_flash *f, unsigned int bank,
			   unsigned int off, __u32 word)
{
	unsigned int cmd = word & 0xffff;

	/* Data words may contain any bit pattern, including command values. */
	if (f->stage != DATA && (cmd == 0xff || cmd == 0xf0) && cmd == (word >> 16)) {
		flash_finish(f, 0);
		f->cmd = 0;
		return;
	}
	if (f->block != (off & ~(ERASE_SIZE - 1)) ||
	    (f->stage != DATA && cmd != (word >> 16)))
		goto invalid;
	switch (f->stage) {
	case COUNT:
		if (cmd >= DBT_FLASH_WORDS)
			goto invalid;
		f->count = cmd + 1;
		f->stage = DATA;
		return;
	case DATA:
		if (!f->used) {
			/* Constrain the entire transaction to one aligned buffer. */
			if ((off / 4 % DBT_FLASH_WORDS) + f->count > DBT_FLASH_WORDS)
				goto invalid;
			f->start = off;
		}
		if (off != f->start + 4 * f->used || f->used >= DBT_FLASH_WORDS)
			goto invalid;
		f->pending[f->used++] = word;
		if (f->used == f->count) {
			if (f->cmd == 0xe8)
				f->stage = CONFIRM;
			else
				program(d, f, bank);
		}
		return;
	case CONFIRM:
		if (cmd == 0xd0 && f->cmd == 0xe8) {
			program(d, f, bank);
			return;
		}
		if (cmd == 0xd0 && f->cmd == 0x20) {
			if (bank)
				memset(d->ram + f->block, 0xff, ERASE_SIZE);
			flash_finish(f, bank ? 0 : 0x20);
			return;
		}
		if (f->cmd == 0x60 && (cmd == 1 || cmd == 0xd0)) {
			flash_finish(f, 0);
			return;
		}
	}
invalid:
	flash_finish(f, 0x30);
}

static bool flash_io(struct dbt *d, unsigned int off, unsigned int bytes, bool write, __u64 *v)
{
	struct dbt_flash *f;
	unsigned int bank = off / HKVM_DBT_BANK, index = (off & (ERASE_SIZE - 1)) >> 2;
	unsigned int cmd = *v & 255;
	__u32 word;
	if (bank >= 2 || bytes != 4 || (off & 3))
		return false;
	f = &d->board.flash[bank];
	if (!write) {
		switch (f->cmd) {
		case 0x90:
			word = index == 0 ? 0x89 : index == 1 ? 0x18 : 0;
			break;
		case 0x98:
			word = query(index);
			break;
		default:
			word = 0x80 | f->status;
			break;
		}
		*v = word | (word << 16);
		return true;
	}
	if (f->stage != IDLE) {
		flash_sequence(d, f, bank, off, *v);
		return true;
	}
	switch (cmd) {
	case 0xff:
	case 0xf0:
	case 0:
		f->cmd = 0;
		return true;
	case 0x50:
		f->status = 0;
		f->cmd = 0x70;
		return true;
	case 0x70:
	case 0x90:
	case 0x98:
		break;
	case 0xe8:
		f->stage = COUNT;
		break;
	case 0x10:
	case 0x40:
		f->stage = DATA;
		f->count = 1;
		break;
	case 0x20:
	case 0x60:
		f->stage = CONFIRM;
		break;
	default:
		return false;
	}
	f->cmd = cmd;
	f->block = off & ~(ERASE_SIZE - 1);
	return true;
}

/* Big-endian selector, byte stream in file order. No DMA capability and
 * an empty file directory. Firmware can still enumerate the FDT devices. */
static unsigned char fw_byte(struct dbt *d)
{
	unsigned int pos = d->board.fw_pos++;
	switch (d->board.fw_key) {
	case 0:
		return pos < 4 ? "QEMU"[pos] : 0;
	case 1:
		return pos == 0; /* traditional interface */
	case 3:
		return pos < 4 ? d->size >> (pos * 8) : 0;
	case 5:
	case 15:
		return pos == 0; /* one CPU */
	default:
		return 0;
	}
}

bool dbt_firmware_mmio(struct dbt *d, __u64 pa, unsigned int bytes, bool write, __u64 *value)
{
	static const __u8 rtc_id[8] = {0x31, 0x10, 4, 0, 0x0d, 0xf0, 5, 0xb1};
	unsigned int i;
	if (pa < HKVM_DBT_FLASH)
		return flash_io(d, pa, bytes, write, value);
	if (pa == FW_CFG + 8 && write && bytes == 2) {
		d->board.fw_key = __builtin_bswap16(*value);
		d->board.fw_pos = 0;
		return true;
	}
	if (pa == FW_CFG && !write) {
		*value = 0;
		for (i = 0; i < bytes; i++)
			*value |= (__u64)fw_byte(d) << (i * 8);
		return true;
	}
	if (pa - RTC < 4096 && bytes <= 4 && !(pa & 3)) {
		unsigned int off = pa - RTC;
		if (!write) {
			if (off >= 0xfe0)
				*value = rtc_id[(off - 0xfe0) / 4];
			else if (off == 0)
				*value = 1704067200U + dbt_clock(d) / 100000000;
			else
				*value = off == 12;
		}
		return true;
	}
	return false;
}
