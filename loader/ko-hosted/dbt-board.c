// SPDX-License-Identifier: GPL-2.0-only
/* Synthetic ARM virt board. No platform register address is dereferenced. */
#ifdef __KERNEL__
#include <linux/errno.h>
#else
#include <errno.h>
#include <stdbool.h>
#endif
#include "dbt-internal.h"

#ifndef __KERNEL__
#define GICD 0x08000000ULL
#define GICR 0x080a0000ULL
#define PL011 0x09000000ULL
#define VIRTIO_BLK 0x0a000000ULL

#define UART_RXINT (1U << 4)
#define UART_IMSC (0x38 / 4)

/* The software queue holds bytes waiting on the serial line. Model a
 * single receive holding register with a level interrupt on SPI 1. */
static void uart_update(struct dbt *d)
{
	struct dbt_board *b = &d->board;

	hv_gicv3_set_line(&d->ledger.gic, 33, b->rx_count && (b->uart[UART_IMSC] & UART_RXINT));
}

int hosted_dbt_receive(void *scratch, const struct hkvm_dbt_rx *input)
{
	struct dbt *d = scratch;
	struct dbt_board *b;
	unsigned int i;

	if (!d || !d->r || !(d->flags & HKVM_DBT_F_BOARD) || !input || input->reserved ||
	    !input->size || input->size > HKVM_DBT_RX_SIZE)
		return -EINVAL;
	b = &d->board;
	if (input->size > HKVM_DBT_RX_SIZE - b->rx_count)
		return -EAGAIN;
	for (i = 0; i < input->size; i++) {
		b->rx[(b->rx_head + b->rx_count) % HKVM_DBT_RX_SIZE] = input->data[i];
		b->rx_count++;
	}
	uart_update(d);
	return 0;
}

static bool uart(struct dbt *d, unsigned int off, unsigned int bytes, bool write, __u64 *value)
{
	static const unsigned char id[8] = {0x11, 0x10, 0x14, 0, 0x0d, 0xf0, 0x05, 0xb1};
	struct hkvm_dbt_result *r = d->r;
	struct dbt_board *b = &d->board;

	if ((off & 3) || bytes > 4)
		return false;
	if (write) {
		if (!off)
			r->uart[r->uart_bytes++ % HKVM_DBT_UART_SIZE] = *value;
		else if (off >= 0x20 && off <= 0x38) {
			b->uart[off / 4] = *value;
			if (off == 0x38)
				uart_update(d);
		}
	} else if (!off && b->rx_count) {
		*value = b->rx[b->rx_head];
		b->rx_head = (b->rx_head + 1) % HKVM_DBT_RX_SIZE;
		b->rx_count--;
		uart_update(d);
	} else if (off == 0x18) {
		*value = 0x80 | (b->rx_count ? 0x40 : 0x10); /* TXFE, RXFF or RXFE */
	} else if (off == 0x3c || off == 0x40) {
		*value = b->rx_count ? UART_RXINT : 0;
		if (off == 0x40)
			*value &= b->uart[UART_IMSC];
	} else if (off >= 0xfe0)
		*value = id[(off - 0xfe0) / 4];
	else if (off >= 0x20 && off < 0x40)
		*value = d->board.uart[off / 4];
	else
		*value = 0;
	return true;
}

#endif

bool dbt_mmio(struct dbt *d, __u64 pa, unsigned char *data, unsigned int bytes, bool write)
{
	__u64 value;
	bool ok;
	if (!(d->flags & HKVM_DBT_F_BOARD) || !bytes || bytes > 8 || (bytes & (bytes - 1)) ||
	    (pa & (bytes - 1)))
		return false;
	value = write ? read_le(data, bytes) : 0;
	if (d->bus) {
		struct dbt_bus *bus = d->bus;

		if (bus->gic_ready && pa - bus->dist < 0x10000)
			ok = hv_gicv3_mmio(&d->ledger.gic, false, pa - bus->dist, bytes, write, &value);
		else if (bus->gic_ready && pa - bus->redist < 0x20000)
			ok = hv_gicv3_mmio(&d->ledger.gic, true, pa - bus->redist, bytes, write, &value);
		else if (bus->its.ready && pa - bus->its.base < 0x20000)
			ok = dbt_its_mmio(d, pa - bus->its.base, bytes, write, &value);
		else {
			bus->io.pa = pa;
			bus->io.write = write;
			bus->io.len = bytes;
			bus->io.value = value;
			bus->io.pending = true;
			return false;
		}
	}
#ifndef __KERNEL__
	else if (pa - GICD < 0x10000)
		ok = hv_gicv3_mmio(&d->ledger.gic, false, pa - GICD, bytes, write, &value);
	else if (pa - GICR < 0x20000)
		ok = hv_gicv3_mmio(&d->ledger.gic, true, pa - GICR, bytes, write, &value);
	else if (pa - PL011 < 0x1000)
		ok = uart(d, pa - PL011, bytes, write, &value);
	else if (d->board.disk && pa - VIRTIO_BLK < 0x200)
		ok = dbt_blk_mmio(d, pa - VIRTIO_BLK, bytes, write, &value);
	else if (d->ram_offset)
		ok = dbt_firmware_mmio(d, pa, bytes, write, &value);
#endif
	else
		return false;
	if (!ok)
		return false;
	if (!write)
		write_le(data, bytes, value);
	else {
		d->exclusive_bytes = 0;
		d->r->stores++;
	}
	return true;
}
