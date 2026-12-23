// SPDX-License-Identifier: GPL-2.0-only
/* Deterministic device checks. No firmware download or hardware required. */
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../loader/ko-hosted/dbt-internal.h"

#define VAR HKVM_DBT_BANK
#define ERASE (256U << 10)
#define UART 0x09000000U
#define BLK 0x0a000000U
#define BOTH(x) ((x) * 0x10001U)

static struct dbt *d;
static struct hkvm_dbt_result result;

static void put(unsigned int addr, unsigned int word)
{
	unsigned char bytes[4];

	write_le(bytes, 4, word);
	assert(dbt_mmio(d, addr, bytes, 4, true));
}

static unsigned int get(unsigned int addr)
{
	unsigned char bytes[4];

	assert(dbt_mmio(d, addr, bytes, 4, false));
	return read_le(bytes, 4);
}

static void clear_error(void)
{
	assert(get(VAR) == BOTH(0xb0));
	put(VAR, BOTH(0x50));
	assert(get(VAR) == BOTH(0x80));
}

static void flash(void)
{
	unsigned char *vars = d->ram + VAR;
	unsigned int i;

	assert(!dbt_map(d, VAR, 4, DBT_FETCH));
	assert(!dbt_map(d, VAR, 4, DBT_WRITE));
	assert(!dbt_map(d, 0, 4, DBT_WRITE));
	assert(dbt_map(d, 0, 4, DBT_FETCH) == d->ram);
	put(VAR, BOTH(0x98));
	assert(get(VAR + 4 * 0x10) == BOTH('Q'));
	assert(get(VAR + 4 * 0x2a) == BOTH(6));
	put(VAR, BOTH(0xff));
	assert(dbt_map(d, VAR, 4, DBT_READ) == vars);
	memset(vars, 0xff, ERASE);
	put(VAR, BOTH(0xe8));
	assert(get(VAR) == BOTH(0x80));
	put(VAR, BOTH(31));
	for (i = 0; i < 32; i++)
		put(VAR + i * 4, 0x12345600U + i);
	for (i = 0; i < 128; i++)
		assert(vars[i] == 0xff);
	put(VAR, BOTH(0xd0));
	assert(get(VAR) == BOTH(0x80));
	for (i = 0; i < 32; i++)
		assert(read_le(vars + 4 * i, 4) == 0x12345600U + i);
	put(VAR, BOTH(0x40));
	put(VAR, 0xffff00ff);
	assert(read_le(vars, 4) == 0x12340000);
	put(VAR, BOTH(0x20));
	assert(!vars[0]);
	put(VAR, BOTH(0xd0));
	for (i = 0; i < ERASE; i++)
		assert(vars[i] == 0xff);
	assert(!vars[ERASE]);

	put(VAR, BOTH(0xe8));
	put(VAR, BOTH(32));
	clear_error();
	put(VAR, BOTH(0xe8));
	put(VAR, 0x00010002);
	clear_error();
	put(VAR, BOTH(0xe8));
	put(VAR, BOTH(1));
	put(VAR + 124, 0); /* crosses buffer */
	clear_error();
	put(VAR, BOTH(0xe8));
	put(VAR, BOTH(1));
	put(VAR, 0);
	put(VAR + 8, 0); /* skipped word */
	clear_error();
	put(VAR, BOTH(0xe8));
	put(VAR, 0);
	put(VAR, 0);
	put(VAR + ERASE, BOTH(0xd0));
	clear_error();
	put(VAR, BOTH(0xe8));
	put(VAR, 0);
	put(VAR, 0);
	put(VAR, BOTH(0xff)); /* reset instead of confirm */
	assert(dbt_map(d, VAR, 4, DBT_READ) == vars);
	for (i = 0; i < 128; i++)
		assert(vars[i] == 0xff);
	put(0, BOTH(0x40));
	put(0, 0);
	assert(get(0) == BOTH(0x90));
	put(0, BOTH(0x20));
	put(0, BOTH(0xd0));
	assert(get(0) == BOTH(0xb0));
	assert(read_le(d->ram, 4) == 0xd503207f);
	put(0, BOTH(0xff));
	/* A write at the final byte of flash cannot touch the FDT. */
	put(2 * VAR - 4, BOTH(0xe8));
	put(2 * VAR - 4, BOTH(1));
	put(2 * VAR - 4, 0);
	clear_error();
	assert(d->ram[2 * VAR] == 0xd0);
}

static void serial(void)
{
	struct hkvm_dbt_rx input = {0};
	unsigned int i;

	assert(hosted_dbt_receive(d, &input) == -EINVAL);
	input.size = HKVM_DBT_RX_SIZE + 1;
	assert(hosted_dbt_receive(d, &input) == -EINVAL);
	input.size--;
	for (i = 0; i < input.size; i++)
		input.data[i] = i;
	assert(get(UART + 0x18) == 0x90);
	assert(!hosted_dbt_receive(d, &input));
	assert(get(UART + 0x18) == 0xc0 && get(UART + 0x3c) == 16 && !get(UART + 0x40));
	put(UART + 0x38, 16);
	assert(get(UART + 0x40) == 16 && (d->ledger.gic.level[0] & (1ULL << 33)));
	assert(hosted_dbt_receive(d, &input) == -EAGAIN);
	assert(get(UART) == 0);
	input.size = 1;
	assert(!hosted_dbt_receive(d, &input));
	for (i = 1; i < HKVM_DBT_RX_SIZE; i++)
		assert(get(UART) == i);
	assert(!get(UART) && get(UART + 0x18) == 0x90);
	assert(!get(UART + 0x40) && !(d->ledger.gic.level[0] & (1ULL << 33)));
}

static void desc(unsigned char *ring, unsigned int index, __u64 addr, unsigned int len,
		 unsigned int flags, unsigned int next)
{
	unsigned char *p = ring + index * 16;

	write_le(p, 8, addr);
	write_le(p + 8, 4, len);
	write_le(p + 12, 2, flags);
	write_le(p + 14, 2, next);
}

static void queue_setup(unsigned char *ram)
{
	put(BLK + 0x70, 0);
	put(BLK + 0x70, 3);
	put(BLK + 0x28, DBT_PAGE);
	put(BLK + 0x38, 4);
	put(BLK + 0x3c, DBT_PAGE);
	put(BLK + 0x40, HKVM_DBT_BASE >> DBT_SHIFT);
	put(BLK + 0x70, 7);
	memset(ram, 0, 3 * DBT_PAGE);
	desc(ram, 0, HKVM_DBT_BASE + 2 * DBT_PAGE, 16, 1, 1);
	desc(ram, 1, HKVM_DBT_BASE + 4 * DBT_PAGE - 256, 512, 3, 2);
	desc(ram, 2, HKVM_DBT_BASE + 2 * DBT_PAGE + 16, 1, 2, 0);
	ram[2 * DBT_PAGE + 16] = 0xff;
	write_le(ram + 66, 2, 1);
}

static void block_device(void)
{
	static unsigned char image[1024];
	unsigned char *ram = d->ram + HKVM_DBT_FLASH;
	unsigned char *buf = ram + 4 * DBT_PAGE - 256;
	unsigned char *request = ram + 2 * DBT_PAGE;
	unsigned char *used = ram + DBT_PAGE;
	unsigned int i, page = HKVM_DBT_FLASH / DBT_PAGE + 3;

	assert(hosted_dbt_attach_disk(d, image, 513) == -EINVAL);
	assert(hosted_dbt_attach_disk(d, image, HKVM_DBT_MAX_DISK + 512) == -EINVAL);
	assert(!hosted_dbt_attach_disk(d, image, sizeof(image)));
	assert(hosted_dbt_attach_disk(d, image, 512) == -EBUSY);
	assert(get(BLK) == 0x74726976 && get(BLK + 4) == 1 && get(BLK + 8) == 2);
	assert(get(BLK + 0x100) == 2 && get(BLK + 0x114) == 512);
	for (i = 0; i < 512; i++)
		image[i + 512] = i ^ 0x58;
	queue_setup(ram);
	write_le(request + 8, 8, 1);
	d->version[page] = d->version[page + 1] = 1;
	put(BLK + 0x50, 0);
	assert(!memcmp(buf, image + 512, 512) && request[16] == 0);
	assert(d->version[page] == 2 && d->version[page + 1] == 2);
	assert(read_le(used + 2, 2) == 1 && read_le(used + 8, 4) == 513);
	assert(get(BLK + 0x60) == 1 && (d->ledger.gic.level[0] & (1ULL << 48)));
	put(BLK + 0x64, 1);
	assert(!(d->ledger.gic.level[0] & (1ULL << 48)));
	put(BLK + 0x50, 0);
	assert(read_le(used + 2, 2) == 1 && d->version[page] == 2);
	queue_setup(ram);
	write_le(request + 8, 8, ~0ULL);
	put(BLK + 0x50, 0);
	assert(request[16] == 1 && read_le(used + 8, 4) == 1 && buf[0] == 0x58);
	queue_setup(ram);
	request[0] = 1; /* no writing to the backing disk */
	ram[16 + 12] = 1;
	put(BLK + 0x50, 0);
	assert(request[16] == 1 && !image[0]);
	for (i = 0; i < 7; i++) {
		queue_setup(ram);
		switch (i) {
		case 0: ram[14] = 0; break; /* cyclic chain */
		case 1: ram[14] = 4; break; /* invalid descriptor index */
		case 2: write_le(ram + 16, 8, VAR); break; /* outside RAM */
		case 3: write_le(ram + 16, 8, HKVM_DBT_BASE); break; /* ring alias */
		case 4: write_le(ram + 32, 8, ~0ULL); break; /* invalid status */
		case 5: ram[66] = 5; break; /* invalid available count */
		case 6: ram[12] = 5; break; /* unnegotiated indirect */
		}
		put(BLK + 0x50, 0);
		assert(get(BLK + 0x70) & 64);
		assert(get(BLK + 0x60) == 2 && !read_le(used + 2, 2));
		assert(request[16] == 0xff && buf[0] == 0x58 && d->version[page] == 2);
	}
	put(BLK + 0x70, 0);
	assert(!get(BLK + 0x60) && !get(BLK + 0x40));
}

int main(void)
{
	struct hkvm_dbt_input in = { .flags = HKVM_DBT_F_FIRMWARE | HKVM_DBT_F_BOARD |
		HKVM_DBT_F_PREPARE, .size = HKVM_DBT_FLASH + 4, .ram_size = 5 * DBT_PAGE, .budget = 1 };
	unsigned int bytes = hosted_dbt_buffer_size(&in);
	unsigned char *ram = calloc(1, bytes);

	d = malloc(hosted_dbt_scratch_size());
	assert(d && ram);
	write_le(ram, 4, 0xd503207f);
	ram[HKVM_DBT_FLASH] = 0xd0;
	assert(hosted_dbt_prepare(&in, &result, ram, bytes - 1, d) == -EINVAL);
	assert(!hosted_dbt_prepare(&in, &result, ram, bytes, d));
	assert(!result.pc && result.prepared && !result.total_steps && !d->ledger.gic.waker);
	flash();
	serial();
	block_device();
	assert(!hosted_dbt_resume(d, 1, 0) && result.reason == HKVM_DBT_WFI);
	free(ram);
	free(d);
	puts("PASS CFI buffered writes, erase, protection, flash bounds, PL011 RX and virtio-blk");
	return 0;
}
