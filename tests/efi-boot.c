// SPDX-License-Identifier: GPL-2.0-only
/* Independent AArch64 UEFI test application. Load a stock Linux EFI stub
 * from this volume and offer INIT.CPI via the Linux initrd device path.
 * No firmware patches or VM-specific protocols. */
#include <stddef.h>
#include <stdint.h>

typedef uint64_t status;
typedef void *handle;
typedef uint16_t c16;
#define EFI_ERROR(n) ((1ULL << 63) | (n))
#define INVALID_PARAMETER EFI_ERROR(2)
#define UNSUPPORTED EFI_ERROR(3)
#define BUFFER_TOO_SMALL EFI_ERROR(5)
#define LOAD_ERROR EFI_ERROR(1)

struct guid {
	uint32_t a;
	uint16_t b, c;
	uint8_t tail[8];
};

struct path {
	uint8_t type, subtype;
	uint16_t length;
};

struct loaded_image {
	uint32_t revision;
	handle parent;
	void *system;
	handle device;
	struct path *file;
	void *reserved;
	uint32_t options_size;
	void *options;
};

struct file {
	uint64_t revision;
	status (*open)(struct file *, struct file **, const c16 *, uint64_t, uint64_t);
	status (*close)(struct file *);
	void *delete;
	status (*read)(struct file *, size_t *, void *);
	void *write;
	status (*position)(struct file *, uint64_t *);
	status (*seek)(struct file *, uint64_t);
};
struct fs {
	uint64_t revision;
	status (*open_volume)(struct fs *, struct file **);
};
struct file2 {
	status (*load)(struct file2 *, struct path *, uint8_t, size_t *, void *);
};

/* Only the prefixes of standard EFI tables used by this fixture. */
struct services {
	uint64_t header[3];
	void *before_install[13];
	status (*install)(handle *, const struct guid *, uint32_t, void *);
	void *reinstall;
	status (*uninstall)(handle, const struct guid *, void *);
	status (*protocol)(handle, const struct guid *, void **);
	void *before_load[5];
	status (*load)(uint8_t, handle, struct path *, void *, size_t, handle *);
	status (*start)(handle, size_t *, c16 **);
	void *exit;
	status (*unload)(handle);
};
struct system_table {
	uint64_t header[3];
	void *vendor;
	uint32_t revision;
	void *consoles[6];
	void *runtime;
	struct services *boot;
};
_Static_assert(offsetof(struct system_table, boot) == 96, "EFI system table");
_Static_assert(offsetof(struct services, load) == 200, "EFI boot services");
_Static_assert(offsetof(struct loaded_image, options) == 56, "EFI loaded image");

static const struct guid loaded_id = {0x5b1b31a1, 0x9562, 0x11d2, {0x8e,0x3f,0,0xa0,0xc9,0x69,0x72,0x3b}};
static const struct guid path_id = {0x09576e91, 0x6d3f, 0x11d2, {0x8e,0x39,0,0xa0,0xc9,0x69,0x72,0x3b}};
static const struct guid fs_id = {0x964e5b22, 0x6459, 0x11d2, {0x8e,0x39,0,0xa0,0xc9,0x69,0x72,0x3b}};
static const struct guid file2_id = {0x4006c0c1, 0xfcb3, 0x403e, {0x99,0x6d,0x4a,0x6c,0x87,0x24,0xe0,0x6d}};
static struct {
	struct path vendor;
	struct guid linux_initrd;
	struct path end;
} initrd_path = {
	{4, 3, 20}, {0x5568e427, 0x68fc, 0x4f3d, {0xac,0x74,0xca,0x55,0x52,0x31,0xcc,0x68}},
	{0x7f, 0xff, 4}
};
static struct file *initrd;
static uint64_t length;
static c16 args[] = u"nokaslr cma=0 earlycon=pl011,mmio32,0x09000000 console=ttyAMA0 ignore_loglevel";

static status load_initrd(struct file2 *self, struct path *path, uint8_t boot,
			  size_t *size, void *buffer)
{
	status rc;

	if (!self || !path || !size || path->type != 0x7f || path->subtype != 0xff || path->length != 4)
		return INVALID_PARAMETER;
	if (boot)
		return UNSUPPORTED;
	if (!buffer || *size < length) {
		*size = length;
		return BUFFER_TOO_SMALL;
	}
	rc = initrd->seek(initrd, 0);
	if (rc)
		return rc;
	*size = length;
	rc = initrd->read(initrd, size, buffer);
	return rc ? rc : *size == length ? 0 : LOAD_ERROR;
}
static struct file2 provider = { load_initrd };

/* Append a MEDIA_FILEPATH device path node to the volume device path. */
static status launch(struct services *bs, handle parent, handle device)
{
	static const struct {
		struct path node;
		c16 filename[11];
		struct path end;
	} suffix = {{4, 4, 26}, u"\\image.efi", {0x7f, 0xff, 4}};
	uint8_t path[1024];
	void *p;
	handle image;
	size_t n = 0;
	status rc = bs->protocol(device, &path_id, &p);

	if (rc)
		return rc;
	while (((uint8_t *)p)[n] != 0x7f) {
		uint8_t *node = (uint8_t *)p + n;
		size_t len = node[2] + 256U * node[3];

		if (len < 4 || len > sizeof(path) - sizeof(suffix) - n)
			return LOAD_ERROR;
		for (size_t i = 0; i < len; i++)
			path[n++] = node[i];
	}
	for (size_t i = 0; i < sizeof(suffix); i++)
		path[n++] = ((const uint8_t *)&suffix)[i];
	rc = bs->load(0, parent, (struct path *)path, NULL, 0, &image);
	if (rc)
		return rc;
	rc = bs->protocol(image, &loaded_id, &p);
	if (rc) {
		bs->unload(image);
		return rc;
	}
	struct loaded_image *linux_image = p;
	linux_image->options = args;
	linux_image->options_size = sizeof(args);
	return bs->start(image, NULL, NULL);
}

status efi_main(handle parent, struct system_table *st)
{
	struct services *bs = st->boot;
	void *p;
	struct file *root;
	handle provider_handle = NULL;
	status rc = bs->protocol(parent, &loaded_id, &p);

	if (rc)
		return rc;
	handle device = ((struct loaded_image *)p)->device;
	rc = bs->protocol(device, &fs_id, &p);
	if (rc)
		return rc;
	rc = ((struct fs *)p)->open_volume(p, &root);
	if (rc)
		return rc;
	rc = root->open(root, &initrd, u"\\init.cpi", 1, 0);
	root->close(root);
	if (rc)
		return rc;
	rc = initrd->seek(initrd, UINT64_MAX);
	if (!rc)
		rc = initrd->position(initrd, &length);
	if (!rc && !length)
		rc = LOAD_ERROR;
	if (!rc)
		rc = bs->install(&provider_handle, &path_id, 0, &initrd_path);
	if (!rc) {
		rc = bs->install(&provider_handle, &file2_id, 0, &provider);
		if (!rc) {
			rc = launch(bs, parent, device);
			bs->uninstall(provider_handle, &file2_id, &provider);
		}
		bs->uninstall(provider_handle, &path_id, &initrd_path);
	}
	initrd->close(initrd);
	return rc;
}
