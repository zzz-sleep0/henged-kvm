// SPDX-License-Identifier: GPL-2.0-only
/* Exercise the real GBM loader with a stand-in DRI provider and mocked DRM
 * operations. The hardware suite uses the distribution's own DRI provider. */
#define _GNU_SOURCE
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <gbm_backend_abi.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <xf86drm.h>
#include <drm_fourcc.h>
#include "../../abi/hosted-drm.h"

#ifdef TEST_DRI
static void destroy(struct gbm_device *d) { free(d); }
static void drop(struct gbm_bo *bo) { free(bo); }
static int supports(struct gbm_device *d, uint32_t f, uint32_t u)
{
	(void)d;
	(void)f;
	return u == GBM_BO_USE_RENDERING;
}

static struct gbm_bo *make(struct gbm_device *d, uint32_t w, uint32_t h, uint32_t f,
			   uint32_t u, const uint64_t *mods, unsigned n)
{
	(void)mods;
	(void)n;
	assert(u == GBM_BO_USE_RENDERING);
	struct gbm_bo *bo = calloc(1, sizeof(*bo));
	assert(bo);
	bo->gbm = d;
	bo->v0.width = w;
	bo->v0.height = h;
	bo->v0.format = f;
	bo->v0.stride = w * 4;
	bo->v0.handle.u32 = 8;
	return bo;
}

static struct gbm_bo *import(struct gbm_device *d, uint32_t type, void *desc, uint32_t usage)
{
	struct gbm_import_fd_modifier_data *p = desc;
	assert(type == GBM_BO_IMPORT_FD_MODIFIER);
	assert(p->num_fds == 1 && !p->offsets[0] && !p->modifier);
	assert((uint32_t)p->strides[0] == 4 * p->width && fcntl(p->fds[0], F_GETFD) >= 0);
	if (p->width == 13) {
		errno = EIO;
		return NULL;
	}
	return make(d, p->width, p->height, p->format, usage, NULL, 0);
}

static struct gbm_device *open_dri(int fd, uint32_t version)
{
	struct gbm_device *d = calloc(1, sizeof(*d));
	assert(d);
	d->v0 = (struct gbm_device_v0){
		.fd = fd, .backend_version = version, .name = "test-dri",
		.destroy = destroy, .is_format_supported = supports,
		.bo_create = make, .bo_import = import, .bo_destroy = drop,
	};
	return d;
}

const struct gbm_backend *GBM_GET_BACKEND_PROC(const struct gbm_core *core)
{
	static const struct gbm_backend b = { .v0 = {
		.backend_name = "dri", .backend_version = 1, .create_device = open_dri,
	} };
	assert(core);
	return &b;
}
#else
static unsigned held, serial = 11;
static int fail_prime;
static drmVersion card = { .name = "hosted", .name_len = 6 };

drmVersionPtr drmGetVersion(int fd) { assert(fd >= 0); return &card; }
void drmFreeVersion(drmVersionPtr v) { assert(v == &card); }

int drmIoctl(int fd, unsigned long request, void *arg)
{
	struct drm_hosted_create *req = arg;
	assert(fd >= 0 && request == DRM_IOCTL_HOSTED_CREATE && !req->flags);
	assert(req->format == GBM_FORMAT_ARGB8888 && req->height == 16);
	req->handle = ++serial;
	req->pitch = req->width * 4;
	held++;
	return 0;
}

int drmPrimeHandleToFD(int fd, uint32_t handle, uint32_t flags, int *out)
{
	assert(handle > 11 && flags == (DRM_CLOEXEC | DRM_RDWR));
	if (fail_prime) {
		errno = EMFILE;
		return -1;
	}
	*out = dup(fd);
	return *out < 0 ? -1 : 0;
}

int drmCloseBufferHandle(int fd, uint32_t h)
{
	assert(fd >= 0 && h > 11 && held);
	held--;
	return 0;
}

int main(void)
{
	int fd = open("/dev/null", O_RDWR | O_CLOEXEC);
	assert(fd >= 0);
	struct gbm_device *d = gbm_create_device(fd);
	assert(d && !strcmp(gbm_device_get_backend_name(d), "test-dri"));
	unsigned usage = GBM_BO_USE_SCANOUT | GBM_BO_USE_RENDERING;
	assert(gbm_device_is_format_supported(d, GBM_FORMAT_ARGB8888, usage));
	assert(!gbm_device_is_format_supported(d, GBM_FORMAT_RGB565, usage));
	assert(!gbm_bo_create(d, 16, 16, GBM_FORMAT_ARGB8888, usage | GBM_BO_USE_WRITE));
	uint64_t mod = DRM_FORMAT_MOD_INVALID;
	assert(!gbm_bo_create_with_modifiers2(d, 16, 16, GBM_FORMAT_ARGB8888, &mod, 1, usage));
	assert(serial == 11);
	fail_prime = 1;
	assert(!gbm_bo_create(d, 16, 16, GBM_FORMAT_ARGB8888, usage) && errno == EMFILE && !held);
	fail_prime = 0;
	assert(!gbm_bo_create(d, 13, 16, GBM_FORMAT_ARGB8888, usage) && errno == EIO && !held);
	struct gbm_bo *render = gbm_bo_create(d, 16, 16, GBM_FORMAT_ARGB8888, GBM_BO_USE_RENDERING);
	assert(render && gbm_bo_get_handle(render).u32 == 8 && !held);
	mod = DRM_FORMAT_MOD_LINEAR;
	struct gbm_bo *a = gbm_bo_create_with_modifiers2(d, 16, 16, GBM_FORMAT_ARGB8888, &mod, 1, usage);
	assert(a && gbm_bo_get_handle(a).u32 == serial && held == 1);
	assert(gbm_bo_get_handle_for_plane(a, 0).u32 == serial && gbm_bo_get_modifier(a) == mod);
	struct gbm_device *other = gbm_create_device(fd);
	assert(other);
	struct gbm_bo *b = gbm_bo_create(other, 16, 16, GBM_FORMAT_ARGB8888, usage);
	assert(b && gbm_bo_get_handle(b).u32 == serial && held == 2);
	gbm_bo_destroy(render);
	gbm_bo_destroy(a);
	gbm_device_destroy(d);
	assert(held == 1 && gbm_bo_get_handle_for_plane(b, 0).u32 == serial);
	gbm_bo_destroy(b);
	gbm_device_destroy(other);
	assert(!held);
	close(fd);
	puts("PASS GBM automatic selection, rendering delegation, GEM handles and rollback");
	return 0;
}
#endif
