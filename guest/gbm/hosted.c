// SPDX-License-Identifier: GPL-2.0-only
/* GBM backend ABI v1. Keep the vendor's DRI device, EGL integration and
 * rendering paths. Only the Hosted card's scanout allocations are special. */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <gbm_backend_abi.h>
#include <limits.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <xf86drm.h>
#include <drm_fourcc.h>
#include "../../abi/hosted-drm.h"

struct allocation {
	struct allocation *next;
	struct gbm_bo *bo;
	uint32_t handle;
};

struct device {
	struct device *next;
	struct gbm_device *gbm;
	struct gbm_device_v0 dri;
	struct allocation *allocations;
};

/* GBM user data belongs to the application. Keep the KMS handle lifetime
 * separate. GBM requires a device to outlive its BOs. Never call vendor
 * code with the list lock held. */
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static struct device *devices;
static void *library;
static const struct gbm_backend *dri;
static const struct gbm_core *core;

static struct device *lookup(struct gbm_device *gbm)
{
	struct device *d;
	pthread_mutex_lock(&lock);
	for (d = devices; d && d->gbm != gbm; d = d->next) {}
	pthread_mutex_unlock(&lock);
	return d;
}

static uint32_t handle_for(struct device *d, struct gbm_bo *bo, bool remove)
{
	uint32_t handle = 0;
	pthread_mutex_lock(&lock);
	for (struct allocation **p = &d->allocations; *p; p = &(*p)->next) {
		struct allocation *a = *p;
		if (a->bo != bo)
			continue;
		handle = a->handle;
		if (remove) {
			*p = a->next;
			free(a);
		}
		break;
	}
	pthread_mutex_unlock(&lock);
	return handle;
}

static int supported(struct gbm_device *gbm, uint32_t format, uint32_t usage)
{
	struct device *d = lookup(gbm);
	if (!(usage & GBM_BO_USE_SCANOUT))
		return d->dri.is_format_supported(gbm, format, usage);
	format = core->v0.format_canonicalize(format);
	if ((format != GBM_FORMAT_XRGB8888 && format != GBM_FORMAT_ARGB8888) ||
	    usage & ~(GBM_BO_USE_SCANOUT | GBM_BO_USE_RENDERING | GBM_BO_USE_LINEAR))
		return 0;
	return d->dri.is_format_supported(gbm, format, GBM_BO_USE_RENDERING);
}

static bool has_linear(const uint64_t *mods, unsigned count)
{
	for (unsigned i = 0; i < count; i++)
		if (mods[i] == DRM_FORMAT_MOD_LINEAR)
			return true;
	return count == 0;
}

static struct gbm_bo *create(struct gbm_device *gbm, uint32_t width, uint32_t height,
			     uint32_t format, uint32_t usage, const uint64_t *mods, unsigned count)
{
	struct device *d = lookup(gbm);
	if (!(usage & GBM_BO_USE_SCANOUT))
		return d->dri.bo_create(gbm, width, height, format, usage, mods, count);
	if (!supported(gbm, format, usage) || !has_linear(mods, count)) {
		errno = EINVAL;
		return NULL;
	}
	struct drm_hosted_create req = { .width = width, .height = height,
		.format = core->v0.format_canonicalize(format) };
	if (drmIoctl(d->dri.fd, DRM_IOCTL_HOSTED_CREATE, &req))
		return NULL;
	struct allocation *a = calloc(1, sizeof(*a));
	int fd = -1;
	if (!a || drmPrimeHandleToFD(d->dri.fd, req.handle, DRM_CLOEXEC | DRM_RDWR, &fd))
		goto fail;
	struct gbm_import_fd_modifier_data data = { .format = req.format,
		.width = width, .height = height, .num_fds = 1, .fds = {fd},
		.strides = {req.pitch}, .modifier = DRM_FORMAT_MOD_LINEAR };
	/* KGSL renders into the imported image. The Hosted DRM device owns
	 * scanout, so never substitute a KGSL object id for a GEM handle. */
	a->bo = d->dri.bo_import(gbm, GBM_BO_IMPORT_FD_MODIFIER, &data, GBM_BO_USE_RENDERING);
	if (!a->bo)
		goto fail;
	if (a->bo->v0.width != width || a->bo->v0.height != height ||
	    a->bo->v0.stride != req.pitch || a->bo->v0.format != req.format) {
		d->dri.bo_destroy(a->bo);
		errno = EINVAL;
		goto fail;
	}
	close(fd);
	a->handle = req.handle;
	a->bo->v0.handle.u32 = req.handle;
	pthread_mutex_lock(&lock);
	a->next = d->allocations;
	d->allocations = a;
	pthread_mutex_unlock(&lock);
	return a->bo;
fail: {
	int err = errno;
	if (fd >= 0)
		close(fd);
	drmCloseBufferHandle(d->dri.fd, req.handle);
	free(a);
	errno = err;
	return NULL;
}
}

static union gbm_bo_handle handle(struct gbm_bo *bo, int plane)
{
	struct device *d = lookup(bo->gbm);
	uint32_t h = handle_for(d, bo, false);
	if (!h)
		return d->dri.bo_get_handle(bo, plane);
	if (plane)
		errno = EINVAL;
	return (union gbm_bo_handle){ .u32 = plane ? 0 : h };
}

static uint64_t modifier(struct gbm_bo *bo)
{
	struct device *d = lookup(bo->gbm);
	return handle_for(d, bo, false) ? DRM_FORMAT_MOD_LINEAR : d->dri.bo_get_modifier(bo);
}

static void destroy_bo(struct gbm_bo *bo)
{
	struct device *d = lookup(bo->gbm);
	uint32_t h = handle_for(d, bo, true);
	d->dri.bo_destroy(bo);
	if (h)
		drmCloseBufferHandle(d->dri.fd, h);
}

static void destroy_device(struct gbm_device *gbm)
{
	pthread_mutex_lock(&lock);
	struct device **p = &devices;
	while (*p && (*p)->gbm != gbm)
		p = &(*p)->next;
	struct device *d = *p;
	*p = d->next;
	pthread_mutex_unlock(&lock);
	d->dri.destroy(gbm);
	free(d);
}

static struct gbm_device *create_device(int fd, uint32_t version)
{
	drmVersion *v = drmGetVersion(fd);
	bool match = v && v->name && !strcmp(v->name, "hosted");
	drmFreeVersion(v);
	if (!match || version != 1 || !dri)
		return NULL;
	struct device *d = calloc(1, sizeof(*d));
	if (!d)
		return NULL;
	struct gbm_device *gbm = dri->v0.create_device(fd, version);
	if (!gbm) {
		free(d);
		return NULL;
	}
	d->gbm = gbm;
	d->dri = gbm->v0;
	gbm->v0.is_format_supported = supported;
	gbm->v0.bo_create = create;
	gbm->v0.bo_get_handle = handle;
	gbm->v0.bo_get_modifier = modifier;
	gbm->v0.bo_destroy = destroy_bo;
	gbm->v0.destroy = destroy_device;
	pthread_mutex_lock(&lock);
	d->next = devices;
	devices = d;
	pthread_mutex_unlock(&lock);
	return gbm;
}

static const struct gbm_backend hosted = { .v0 = {
	.backend_version = 1, .backend_name = "hosted", .create_device = create_device,
} };

/* Load the sibling DRI backend using the public backend entry point. */
const struct gbm_backend *GBM_GET_BACKEND_PROC(const struct gbm_core *loader)
{
	pthread_mutex_lock(&lock);
	if (!library && loader->v0.core_version >= 1) {
		Dl_info info;
		char path[PATH_MAX];
		if (dladdr((void *)create_device, &info) && info.dli_fname) {
			const char *slash = strrchr(info.dli_fname, '/');
			size_t dir = slash ? (size_t)(slash - info.dli_fname) + 1 : 0;
			if (dir && dir + sizeof("dri_gbm.so") <= sizeof(path)) {
				memcpy(path, info.dli_fname, dir);
				memcpy(path + dir, "dri_gbm.so", sizeof("dri_gbm.so"));
				library = dlopen(path, RTLD_NOW | RTLD_LOCAL);
			}
		}
		if (library) {
			GBM_GET_BACKEND_PROC_PTR get = dlsym(library, GBM_GET_BACKEND_PROC_NAME);
			const struct gbm_backend *impl = get ? get(loader) : NULL;
			if (impl && impl->v0.backend_version >= 1) {
				core = loader;
				dri = impl;
			}
		}
	}
	pthread_mutex_unlock(&lock);
	/* libgbm expects a descriptor even on an unsupported installation.
	 * create_device() rejects a missing or incompatible DRI backend. */
	return &hosted;
}

__attribute__((destructor)) static void unload(void)
{
	if (library)
		dlclose(library);
}
