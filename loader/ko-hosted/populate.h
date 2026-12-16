/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef HOSTED_POPULATE_H
#define HOSTED_POPULATE_H

/* Offsets in the guest address space. Host allocations may be disjoint. */
#define GUEST_DTB_OFF (1ULL << 20)
#define GUEST_IMAGE_OFF (2ULL << 20)
#define GUEST_SYMBOLS_OFF (96ULL << 20)
#define GUEST_TABLES_OFF (120ULL << 20)
#define GUEST_RAM_OFF (128ULL << 20)
#define GUEST_MIN_MIB 160U
#define GUEST_MAX_MIB (HOSTED_MAX_PAGES >> (20 - HOSTED_PAGE_SHIFT))

static int guest_copy(const struct hosted_map *map, unsigned long long offset,
		      const unsigned char *src, size_t len)
{
	unsigned long long hpa, size = map->count * HOSTED_PAGE_SIZE;
	unsigned int i = 0;
	int rc;

	if (offset > size || len > size - offset)
		return -ERANGE;
	while (len) {
		size_t pos = offset & (HOSTED_PAGE_SIZE - 1);
		size_t n = HOSTED_PAGE_SIZE - pos;
		unsigned char *dest;

		if (!(i++ % GUEST_BATCH)) {
			cond_resched();
			if (stopping())
				return -ECANCELED;
		}
		rc = hosted_gpa_to_hpa(map, map->base + offset, &hpa);
		if (rc)
			return rc;
		dest = page_address(phys_to_page(hpa & ~(HOSTED_PAGE_SIZE - 1)));
		if (n > len)
			n = len;
		memcpy(dest + pos, src, n);
		src += n;
		offset += n;
		len -= n;
	}
	return 0;
}

static int guest_copy_dtb(const struct hosted_map *map, const struct firmware *dtb,
			  unsigned int reg_offset)
{
	unsigned long long reg[2];
	int rc;

	reg[0] = cpu_to_be64(map->base + GUEST_RAM_OFF);
	reg[1] = cpu_to_be64(map->count * HOSTED_PAGE_SIZE - GUEST_RAM_OFF);
	rc = guest_copy(map, GUEST_DTB_OFF, dtb->data, dtb->size);
	if (!rc)
		rc = guest_copy(map, GUEST_DTB_OFF + reg_offset, (unsigned char *)reg, sizeof(reg));
	return rc;
}

/* Linux consumes and NOPs /chosen/rng-seed. Restore the verified template
 * for each real entry, including reset. Never seed a probe or staged file.
 */
static int guest_seed_boot(const struct guest_files *files, unsigned int reg_offset,
			   unsigned int seed_offset)
{
	const struct firmware *dtb = files->refs[GUEST_DTB];
	unsigned char seed[32];
	int rc;

	if (seed_offset < 40 || seed_offset % 4 || seed_offset > dtb->size ||
	    dtb->size - seed_offset < sizeof(seed) ||
	    (seed_offset < reg_offset + 16 && reg_offset < seed_offset + sizeof(seed)) ||
	    memcmp(dtb->data + seed_offset, (unsigned char[32]){}, sizeof(seed)))
		return -EBADMSG;
	if (!rng_is_initialized())
		return -EAGAIN;
	rc = guest_copy_dtb(&files->ram, dtb, reg_offset);
	if (rc)
		return rc;
	get_random_bytes(seed, sizeof(seed));
	rc = guest_copy(&files->ram, GUEST_DTB_OFF + seed_offset, seed, sizeof(seed));
	memzero_explicit(seed, sizeof(seed));
	return rc;
}

/* Only write the copy in private pages. The staged firmware remains immutable. */
static int guest_populate(struct hosted_map *map, const struct guest_files *staged,
			  unsigned int mib, unsigned int reg_offset)
{
	const struct firmware *image = staged->refs[GUEST_IMAGE];
	const struct firmware *symbols = staged->refs[GUEST_SYMBOLS];
	const struct firmware *dtb = staged->refs[GUEST_DTB];
	unsigned long long size = (unsigned long long)mib << 20;
	int rc;

	if (mib < GUEST_MIN_MIB || mib > GUEST_MAX_MIB) {
		set_diagnostic("populate", NULL, "ram-size-out-of-range");
		return -EINVAL;
	}
	if (!dtb || !image || !symbols || !dtb->data || !image->data || !symbols->data ||
	    !image->size || image->size > GUEST_SYMBOLS_OFF - GUEST_IMAGE_OFF ||
	    !symbols->size || symbols->size > GUEST_TABLES_OFF - GUEST_SYMBOLS_OFF ||
	    dtb->size > GUEST_IMAGE_OFF - GUEST_DTB_OFF || reg_offset < 40 || reg_offset % 4 ||
	    reg_offset > dtb->size || dtb->size - reg_offset < 16 ||
	    memcmp(dtb->data + reg_offset, (unsigned char[16]){}, 16)) {
		set_diagnostic("populate", NULL, "guest-file-layout-invalid");
		return -EBADMSG;
	}
	set_diagnostic("populate", NULL, "memory-allocation");
	rc = guest_ram_alloc(map, size >> HOSTED_PAGE_SHIFT);
	if (rc) {
		set_diagnostic("populate", NULL, "allocation-failed");
		return rc;
	}
	set_diagnostic("populate-copy", "guest.dtb", "in-progress");
	rc = guest_copy_dtb(map, dtb, reg_offset);
	if (rc)
		set_diagnostic("populate-copy", "guest.dtb", "copy-failed");
	if (!rc) {
		set_diagnostic("populate-copy", "Image", "in-progress");
		rc = guest_copy(map, GUEST_IMAGE_OFF, image->data, image->size);
		if (rc)
			set_diagnostic("populate-copy", "Image", "copy-failed");
	}
	if (!rc) {
		set_diagnostic("populate-copy", "System.map", "in-progress");
		rc = guest_copy(map, GUEST_SYMBOLS_OFF, symbols->data, symbols->size);
		if (rc)
			set_diagnostic("populate-copy", "System.map", "copy-failed");
	}
	if (rc)
		guest_ram_release(map);
	return rc;
}

#endif /* HOSTED_POPULATE_H */
