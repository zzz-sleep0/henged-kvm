/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef HOSTED_DBT_INTERNAL_H
#define HOSTED_DBT_INTERNAL_H

#ifndef __KERNEL__
#include <stddef.h>
#endif
#include "dbt.h"
#include "henge/ledger.h"
#include "henge/translate.h"
#include "henge/a64.h"

#define DBT_MMIO_EXIT 0x100U /* internal, only for a userspace bus */
#define DBT_SHIFT 12
#define DBT_PAGE (1U << DBT_SHIFT)
#define DBT_SLOTS 1024U
#define DBT_WAYS 4U
#define DBT_SETS (DBT_SLOTS / DBT_WAYS)
#define DBT_QUEUE 512U
#define DBT_OPS 16U
#define DBT_POLL_INTERVAL 1024U
#define DBT_POLL_MASK (DBT_POLL_INTERVAL - 1U)
#define DBT_PINS 512U
#define DBT_PIN_SETS (DBT_PINS / 2)
#define DBT_TLB_SIZE 256U
#define DBT_TIMER_HZ 100000000U
#define DBT_TICK_NS (1000000000U / DBT_TIMER_HZ)

struct dbt_op {
	union {
		__u64 imm;
		struct hv_patch patch;
		struct hv_structure structure;
	};
	__u32 word;
	__u8 kind, rd, rn, rm;
};

struct dbt_block {
	__u64 pc;
	__u64 version;
	__u64 generation; /* region generation, zero if no placement */
	__u16 code_offset, code_words;
	struct hv_span native[DBT_OPS];
	__u64 offset; /* backing offset or IPA, never a host pointer */
	__u32 count;
	bool prepared;
	/* The two exit patches are one-based slot numbers, not addresses. */
	__u16 target[2];
	__u16 fp_ops; /* CPACR_EL1 check before any effect of these operations */
	struct hv_run runs[DBT_OPS];
	__u64 literals[DBT_OPS / 2]; /* folded constants consume at least two operations */
	/* Byte offsets in the original checked page, including branch gaps. */
	__u16 source[DBT_OPS];
	struct dbt_op ops[DBT_OPS];
};

static inline __u64 hv_op_pc(const struct dbt_block *b, unsigned int i)
{
	return b->pc + b->source[i];
}

#ifndef __KERNEL__
/* CFI 0x2a is log2(bytes per x16 device). Two devices share each word. */
#define DBT_FLASH_BUFFER_LOG 6U
#define DBT_FLASH_WORDS (1U << (DBT_FLASH_BUFFER_LOG - 1))

struct dbt_flash {
	__u32 cmd, status, count, stage, block, start, used;
	__u32 pending[DBT_FLASH_WORDS];
};

struct dbt_virtio {
	__u32 host_sel, guest_sel, features, status, irq;
	__u32 queue, num, pfn, page, align;
	__u16 last, used;
};

struct dbt_board {
	__u32 uart[16];
	__u8 rx[HKVM_DBT_RX_SIZE];
	unsigned int rx_head, rx_count;
	struct dbt_flash flash[2];
	struct dbt_virtio blk;
	const unsigned char *disk;
	unsigned int disk_size;
	__u32 fw_key, fw_pos;
};
#endif

#define DBT_ITS_BUDGET 128U /* cap table work per execution slice */
struct dbt_its {
	__u64 base, cbaser, baser[2];
	__u32 writer, reader, budget;
	bool ready, enabled, stalled;
};

/* The VM lock owns pins. A replacement retires the old page for the
 * current split access, and unpin clears base before the lock is dropped. */
struct dbt_pin {
#ifdef __KERNEL__
	struct page *page;
#endif
	unsigned char *base;
	__u64 gpa;
	bool write;
};

/* Stage 1 caches only guest numbers. Every hit checks the complete table
 * path against current RAM. In particular, no host pointer survives here. */
struct dbt_tlb_entry {
	__u64 va, ipa;
	__u64 ttbr, tcr, sctlr, mair;
	struct { __u64 slot, value; } path[4];
	__u32 generation;
	__u8 count, level, access;
	bool user, device;
};

/* A memory slot lookup never hands a userspace VA to the interpreter.
 * map() returns a page-local host mapping valid through the instruction.
 * A hole sets *mmio. A failed RAM access must never become device I/O. */
struct dbt_bus {
	bool (*slot_update_pending)(struct dbt_bus *bus);
	unsigned char *(*map)(struct dbt_bus *bus, __u64 pa, bool write, bool *mmio);
	struct dbt_pin *pins; /* optional array of DBT_PINS currently held pages */
	__u8 pin_victim[DBT_PIN_SETS];
	__u64 mapped, dist, redist;
	__u64 ram_epoch; /* QEMU slot identity, including pflash ROMD toggles */
	bool gic_ready;
	struct dbt_its its;
	/* Only the read reply bytes are supplied by userspace on re-entry. */
	struct {
		__u64 pa, value, writeback;
		unsigned int len, rd, rn, extend;
		bool pending, write, update;
	} io;
};

/* Two adjacent ways per set. Mix the next eight page bits so aligned
 * code, data and table pages do not systematically select the same set. */
static inline unsigned int dbt_pin_set(__u64 pa)
{
	__u64 page = pa >> DBT_SHIFT;

	return (page ^ (page / DBT_PIN_SETS)) & (DBT_PIN_SETS - 1);
}

static inline struct dbt_pin *dbt_pin_find(struct dbt_bus *bus, __u64 gpa)
{
	struct dbt_pin *pair = bus->pins + 2 * dbt_pin_set(gpa);

	if (pair[0].base && pair[0].gpa == gpa)
		return pair;
	if (pair[1].base && pair[1].gpa == gpa)
		return pair + 1;
	return NULL;
}

/* Call only after a successful pin on a miss. Permission upgrades replace
 * the matching way instead of leaving a second copy of the same GPA. */
static inline struct dbt_pin *dbt_pin_replace(struct dbt_bus *bus, __u64 gpa)
{
	unsigned int set = dbt_pin_set(gpa);
	struct dbt_pin *pair = bus->pins + 2 * set;

	if (!pair[0].base)
		return pair;
	if (!pair[1].base)
		return pair + 1;
	return pair + (bus->pin_victim[set]++ & 1);
}

struct dbt {
	/* Preserve the same ABI for generated private-field offsets in tests. */
	const __u8 *immediate_exit;
	bool skip_emit;
	struct hkvm_dbt_result *r;
	struct dbt_bus *bus;
	unsigned char *ram;
	unsigned int size, flags, ram_offset;
	__u64 exclusive_offset;
	unsigned int exclusive_bytes;
	__u64 elr, spsr, cpacr, mdscr, mair, vbar, oslock, osdlr;
	__u64 debug[4];
	unsigned char vec[32][16] __attribute__((aligned(16)));
	__u64 sp_el0, sp_el1, spsel, ssbs;
	__u64 tpidr_el1, tpidr_el0, tpidrro_el0, contextidr;
	__u64 par, afsr0, afsr1, csselr, fpcr, fpsr;
	struct hv_ledger ledger;
#ifndef __KERNEL__
	struct dbt_board board;
#endif
	__u64 queue[DBT_QUEUE];
	unsigned int queued;
	bool preparing, user, unprivileged, fault_write, started;
	unsigned int fault_level;
	/* Zero means never translated. */
	__u64 *version; /* offline RAM only, allocated after struct dbt */
	__u32 tlb_generation;
	struct dbt_tlb_entry tlb[DBT_TLB_SIZE];
	/* Henge's per-vCPU jump cache, indexed by VA, points into the
	 * bounded block table. Every hit still goes through matches(). */
	__u16 jc[DBT_SETS];
	__u8 victim[DBT_SETS];
	struct hv_region region;
	struct dbt_block blocks[DBT_SLOTS];
	/* Optional per-vCPU retired fallback histogram. No guest addresses. */
	__u64 *fallback_counts;
};

static inline __u64 backing_offset(struct dbt *d, const unsigned char *p)
{
	return d->bus ? d->bus->mapped : (__u64)(p - d->ram);
}

static inline __u64 read_le(const unsigned char *p, unsigned int n)
{
	__u64 value = 0;
	unsigned int i;

	for (i = 0; i < n; i++)
		value |= (__u64)p[i] << (i * 8);
	return value;
}

static inline void write_le(unsigned char *p, unsigned int n, __u64 value)
{
	unsigned int i;

	for (i = 0; i < n; i++)
		p[i] = value >> (i * 8);
}

static inline __u64 ones(unsigned int bits)
{
	return ~0ULL >> (64 - bits); /* 1..64 */
}

static inline __u64 sign_extend_bits(__u64 v, unsigned int bits)
{
	__u64 sign = 1ULL << (bits - 1);

	return ((v & ones(bits)) ^ sign) - sign;
}

static inline __u64 shift_bits(__u64 v, unsigned int type, unsigned int n,
			unsigned int width)
{
	v &= ones(width);
	n &= width - 1;
	if (!n)
		return v;
	switch (type) {
	case 0: return (v << n) & ones(width);
	case 1: return v >> n;
	case 2: return sign_extend_bits(v >> n, width - n) & ones(width);
	default: return ((v >> n) | (v << (width - n))) & ones(width);
	}
}

unsigned int dbt_fp_decode(__u32 w);
bool dbt_fp_execute(struct dbt *d, const struct dbt_op *op, __u64 gpr, bool cond, __u64 *out);
bool dbt_cpu_id(const struct dbt *d, __u32 key, __u64 *value);
void dbt_bus_reset(struct dbt *d, struct hkvm_dbt_result *out, struct dbt_bus *bus);
void dbt_bus_complete(struct dbt *d, const unsigned char *reply);

void dbt_tlb_flush(struct dbt *d);
void hv_slots_changed(struct dbt *d, struct dbt_bus *bus);

enum dbt_access { DBT_FETCH, DBT_READ, DBT_WRITE };

/* A device access must be a single, naturally aligned integer transfer. */
void dbt_its_reset(struct dbt_bus *bus);
bool dbt_its_msi(struct dbt *d, __u64 addr, __u32 devid, __u32 event);
bool dbt_its_mmio(struct dbt *d, unsigned int off, unsigned int bytes, bool write, __u64 *v);
void dbt_its_progress(struct dbt *d);
bool dbt_blk_mmio(struct dbt *d, unsigned int off, unsigned int bytes, bool write, __u64 *v);
unsigned char *dbt_physical(struct dbt *d, __u64 pa, unsigned int bytes);
void dbt_written(struct dbt *d, const unsigned char *p);
bool dbt_firmware_mmio(struct dbt *d, __u64 pa, unsigned int bytes, bool write, __u64 *value);
bool dbt_mmio(struct dbt *d, __u64 pa, unsigned char *data, unsigned int bytes, bool write);
bool dbt_timer_register(struct dbt *d, unsigned int key, bool read, __u64 *value);
unsigned int dbt_irq_pending(struct dbt *d);
bool hv_wait_ready(struct dbt *d, bool wfe);
__u64 hv_wait_ns(__u64 ticks);

__u64 dbt_clock(const struct dbt *d);
void dbt_set_clock(struct dbt *d, __u64 value);
__u64 dbt_timer_delta(const struct dbt *d);

unsigned char *dbt_scalar(struct dbt *d, __u64 va, unsigned int bytes,
			  enum dbt_access access, __u64 *io);

/* The caller splits data operations at 4K boundaries before translation. */
unsigned char *dbt_map(struct dbt *d, __u64 va, unsigned int bytes, enum dbt_access access);

#endif
