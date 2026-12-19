// SPDX-License-Identifier: GPL-2.0-only
/* Guest-only test. Exercise GBM, EGL, DMA-BUF and DRM. Only buffers
 * allocated in this kernel permit Guest CPU access and VKMS scanout. */
#define _GNU_SOURCE
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl3.h>
#include <GLES2/gl2ext.h>
#include <errno.h>
#include <fcntl.h>
#include <gbm.h>
#include <xf86drm.h>
#include <xf86drmMode.h>
#include <linux/dma-buf.h>
#include <linux/dma-heap.h>
#include <linux/sync_file.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include "../../../abi/hosted-drm.h"
#include "../../../abi/hosted-dmabuf.h"
#include "../../../abi/kgsl-native.h"
#include "pattern.h"
#include "frames.h"

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "HBUF fail line %d %s errno=%d\n", \
	__LINE__, #x, errno); exit(1); } } while (0)
#define GPU "/dev/kgsl-3d0"

static int slot(int pool, unsigned index)
{
	struct hbuf_request r = { .index = index };
	int fd = ioctl(pool, HBUF_GET_FD, &r);

	CHECK(fd >= 0 && (fcntl(fd, F_GETFD) & FD_CLOEXEC));
	return fd;
}

/* A child that opens the pool independently sends its reference back. */
static int transfer(void)
{
	int sock[2], status;
	char byte = 'D';
	struct iovec io = { &byte, 1 };
	union { struct cmsghdr hdr; char bytes[CMSG_SPACE(sizeof(int))]; } control = {0};
	struct msghdr msg = { .msg_iov = &io, .msg_iovlen = 1,
		.msg_control = control.bytes, .msg_controllen = sizeof(control.bytes) };
	CHECK(!socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, sock));
	pid_t pid = fork();
	CHECK(pid >= 0);
	if (!pid) {
		close(sock[0]);
		int pool = open(HBUF_DEVICE, O_RDONLY | O_CLOEXEC);
		CHECK(pool >= 0);
		int fd = slot(pool, 0);
		struct cmsghdr *c = CMSG_FIRSTHDR(&msg);
		c->cmsg_level = SOL_SOCKET;
		c->cmsg_type = SCM_RIGHTS;
		c->cmsg_len = CMSG_LEN(sizeof(fd));
		memcpy(CMSG_DATA(c), &fd, sizeof(fd));
		CHECK(sendmsg(sock[1], &msg, MSG_NOSIGNAL) == 1);
		_exit(0);
	}
	close(sock[1]);
	CHECK(waitpid(pid, &status, 0) == pid && WIFEXITED(status) && !WEXITSTATUS(status));
	CHECK(recvmsg(sock[0], &msg, MSG_CMSG_CLOEXEC) == 1 && !(msg.msg_flags & MSG_CTRUNC));
	struct cmsghdr *c = CMSG_FIRSTHDR(&msg);
	CHECK(c && c->cmsg_level == SOL_SOCKET && c->cmsg_type == SCM_RIGHTS &&
	      c->cmsg_len == CMSG_LEN(sizeof(int)));
	int fd;
	memcpy(&fd, CMSG_DATA(c), sizeof(fd));
	close(sock[0]);
	return fd;
}

static void completed(int fd)
{
	struct pollfd p = { .fd = fd, .events = POLLIN };
	struct sync_file_info sync = {0};

	CHECK(fd >= 0 && poll(&p, 1, 3000) == 1 && (p.revents & POLLIN));
	CHECK(!ioctl(fd, SYNC_IOC_FILE_INFO, &sync) && sync.status > 0);
	close(fd);
}

static void negative_sync(int gpu, int fd)
{
	/* No commands are copied or submitted for an invalid dependency. */
	struct hk_sync sync = { .priv = (uintptr_t)&fd, .size = sizeof(fd), .type = HK_SYNC_FENCE };
	struct hk_submit cmd = { .flags = HK_SUBMIT_IB, .cmdsize = sizeof(struct hk_command),
		.numcmds = 1, .syncsize = sizeof(sync), .numsyncs = 1, .synclist = (uintptr_t)&sync };
	CHECK(ioctl(gpu, HK_SUBMIT, &cmd) < 0 && errno == EINVAL);
	sync.size++;
	CHECK(ioctl(gpu, HK_SUBMIT, &cmd) < 0 && errno == EOPNOTSUPP);
	struct hk_event event = { .type = HK_EVENT_FENCE, .len = sizeof(fd), .priv = (uintptr_t)&fd };
	CHECK(ioctl(gpu, HK_EVENT, &event) < 0 && errno == EINVAL);
}

static void lifetime(int pool)
{
	struct hbuf_request bad = { .index = SLOTS };
	CHECK(ioctl(pool, HBUF_GET_FD, &bad) < 0 && errno == EINVAL);
	bad = (struct hbuf_request){ .flags = 1 };
	CHECK(ioctl(pool, HBUF_GET_FD, &bad) < 0 && errno == EINVAL);
	int fd = transfer(), direct = slot(pool, 0), other = slot(pool, 1);
	struct stat a, b, c;
	CHECK(!fstat(fd, &a) && !fstat(direct, &b) && !fstat(other, &c));
	CHECK(a.st_dev == b.st_dev && a.st_ino == b.st_ino && a.st_ino != c.st_ino);
	CHECK(a.st_size == BYTES && lseek(fd, 0, SEEK_END) == BYTES);
	CHECK(mmap(NULL, 4096, PROT_READ, MAP_SHARED, fd, 0) == MAP_FAILED);
	struct dma_buf_sync sync = { .flags = DMA_BUF_SYNC_START | DMA_BUF_SYNC_READ };
	CHECK(ioctl(fd, DMA_BUF_IOCTL_SYNC, &sync) < 0 && errno == EOPNOTSUPP);
	int gpu = open(GPU, O_RDWR | O_CLOEXEC);
	CHECK(gpu >= 0);
	negative_sync(gpu, fd);
	struct dma_buf_export_sync_file ready = { .flags = DMA_BUF_SYNC_RW, .fd = -1 };
	CHECK(!ioctl(fd, DMA_BUF_IOCTL_EXPORT_SYNC_FILE, &ready));
	completed(ready.fd);
	struct hk_import_dmabuf local = { .fd = pool };
	struct hk_import imp = { .type = HK_DMABUF, .priv = (uintptr_t)&local,
		.priv_len = sizeof(local) };
	CHECK(ioctl(gpu, HK_IMPORT, &imp) < 0 && errno == EINVAL);
	local.fd = fd;
	imp.type = HK_USER_ADDR;
	CHECK(ioctl(gpu, HK_IMPORT, &imp) < 0 && errno == EOPNOTSUPP);
	imp.type = HK_DMABUF;
	imp.flags = HK_COHERENT;
	CHECK(ioctl(gpu, HK_IMPORT, &imp) < 0 && errno == EOPNOTSUPP);
	imp.flags = 0;
	int alias = dup(fd);
	CHECK(alias >= 0);
	close(fd);
	close(direct);
	close(other);
	local.fd = alias;
	/* copy_to_user fails after a successful import. The proxy must undo it. */
	struct hk_import *ro = mmap(NULL, 4096, PROT_READ | PROT_WRITE,
				     MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	CHECK(ro != MAP_FAILED);
	*ro = imp;
	CHECK(!mprotect(ro, 4096, PROT_READ));
	CHECK(ioctl(gpu, HK_IMPORT, ro) < 0 && errno == EFAULT);
	CHECK(!munmap(ro, 4096));
	CHECK(!ioctl(gpu, HK_IMPORT, &imp) && imp.id);
	close(alias);
	struct hk_info info = { .id = imp.id };
	CHECK(!ioctl(gpu, HK_INFO, &info) && info.size == BYTES && info.gpuaddr);
	CHECK(mmap(NULL, 4096, PROT_READ, MAP_SHARED, gpu, (off_t)imp.id * 4096) == MAP_FAILED);
	struct hk_free release = { .id = imp.id };
	CHECK(!ioctl(gpu, HK_FREE, &release));
	CHECK(ioctl(gpu, HK_INFO, &info) < 0 && errno == ENOENT);
	CHECK(ioctl(gpu, HK_FREE, &release) < 0 && errno == ENOENT);
	local.fd = slot(pool, 1);
	CHECK(!ioctl(gpu, HK_IMPORT, &imp));
	close(local.fd);
	/* The Android owner resets the first boot here, with the KGSL file
	 * holding the last client reference. On the next boot, exercise close. */
	puts("HBUF-RESET-WINDOW");
	sleep(2);
	close(gpu); /* deliberately leave a live import on the client */
	puts("HBUF-LIFETIME-PASS dup SCM_RIGHTS import rollback mmap rejection reclaim");
}

static GLuint shader(GLenum type, const char *source)
{
	GLuint id = glCreateShader(type);
	GLint compiled;
	glShaderSource(id, 1, &source, NULL);
	glCompileShader(id);
	glGetShaderiv(id, GL_COMPILE_STATUS, &compiled);
	CHECK(compiled);
	return id;
}

/* Re-export through GBM, as a compositor would. Device/inode identity
 * must survive this extra driver layer and the original fd's close. */
static int plane(struct gbm_device *device, struct gbm_bo **bo, int fd)
{
	struct gbm_import_fd_modifier_data import = {
		.width = WIDTH, .height = HEIGHT, .format = GBM_FORMAT_ARGB8888,
		.num_fds = 1, .fds = {fd}, .strides = {STRIDE}, .modifier = 0,
	};
	struct stat a, b;

	*bo = gbm_bo_import(device, GBM_BO_IMPORT_FD_MODIFIER, &import, GBM_BO_USE_RENDERING);
	CHECK(*bo && gbm_bo_get_stride(*bo) == STRIDE);
	int re = gbm_bo_get_fd_for_plane(*bo, 0);
	CHECK(re >= 0 && re != fd && !fstat(fd, &a) && !fstat(re, &b));
	CHECK(a.st_dev == b.st_dev && a.st_ino == b.st_ino);
	close(fd);
	return re;
}

/* Exercise the allocator a compositor uses as well as direct heap ioctls.
 * Only the exported DMA-BUF survives the original GBM object's lifetime. */
static int create_plane(struct gbm_device *device)
{
	const uint64_t linear = 0;
	struct gbm_bo *bo = gbm_bo_create_with_modifiers2(device, WIDTH, HEIGHT,
			GBM_FORMAT_ARGB8888, &linear, 1, GBM_BO_USE_RENDERING | GBM_BO_USE_SCANOUT);
	struct stat st;

	CHECK(bo && gbm_bo_get_stride(bo) == STRIDE && gbm_bo_get_plane_count(bo) == 1);
	CHECK(gbm_bo_get_modifier(bo) == linear && !gbm_bo_get_offset(bo, 0));
	int fd = gbm_bo_get_fd_for_plane(bo, 0);
	CHECK(fd >= 0 && !fstat(fd, &st) && st.st_size >= BYTES);
	gbm_bo_destroy(bo);
	return fd;
}

static int allocate(void)
{
	int heap = open("/dev/dma_heap/system", O_RDONLY | O_CLOEXEC);
	struct dma_heap_allocation_data req = { .len = BYTES, .fd_flags = O_RDWR | O_CLOEXEC };

	CHECK(heap >= 0 && !ioctl(heap, DMA_HEAP_IOCTL_ALLOC, &req));
	close(heap);
	CHECK(fcntl(req.fd, F_GETFD) == FD_CLOEXEC);
	return req.fd;
}

/* Only the Guest allocator permits CPU access. No CPU fallback exists
 * for a Hosted proxy. */
static void access_local(int fd, unsigned i, int write, unsigned bands)
{
	struct dma_buf_sync sync = { .flags = write ? DMA_BUF_SYNC_WRITE : DMA_BUF_SYNC_READ };
	void *p = mmap(NULL, BYTES, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);

	CHECK(p != MAP_FAILED && !ioctl(fd, DMA_BUF_IOCTL_SYNC, &sync));
	if (write)
		seed(i, p);
	else
		CHECK(!mismatches(i, bands, p, 0));
	sync.flags |= DMA_BUF_SYNC_END;
	CHECK(!ioctl(fd, DMA_BUF_IOCTL_SYNC, &sync));
	CHECK(!munmap(p, BYTES));
}

/* Consume the active primary framebuffer on a separate DRM file. Do not
 * request a host address, a dumb map, or any pixels via Hosted messages. */
static void active_frame(int reader, uint32_t crtc, uint32_t id, int fd,
			 unsigned i, unsigned bands)
{
	drmModeCrtc *active = drmModeGetCrtc(reader, crtc);
	struct stat a, b;
	int out;

	CHECK(active && active->buffer_id == id);
	drmModeFB2 *fb = drmModeGetFB2(reader, active->buffer_id);
	CHECK(fb && fb->handles[0] && fb->pixel_format == GBM_FORMAT_ARGB8888);
	CHECK(fb->width == WIDTH && fb->height == HEIGHT && fb->pitches[0] == STRIDE);
	CHECK(!fb->offsets[0] && !fb->handles[1]);
	CHECK(!drmPrimeHandleToFD(reader, fb->handles[0], DRM_RDWR | DRM_CLOEXEC, &out));
	CHECK(!drmCloseBufferHandle(reader, fb->handles[0]));
	drmModeFreeFB2(fb);
	drmModeFreeCrtc(active);
	CHECK(!fstat(fd, &a) && !fstat(out, &b) && a.st_dev == b.st_dev && a.st_ino == b.st_ino);
	if (i < SLOTS)
		access_local(out, i, 0, bands);
	close(out);
}

static uint32_t active_plane(int fd, uint32_t crtc, uint32_t fb)
{
	drmModePlaneRes *planes = drmModeGetPlaneResources(fd);
	uint32_t id = 0;
	CHECK(planes);
	for (unsigned i = 0; i < planes->count_planes && !id; i++) {
		drmModePlane *p = drmModeGetPlane(fd, planes->planes[i]);
		CHECK(p);
		if (p->crtc_id == crtc && p->fb_id == fb)
			id = p->plane_id;
		drmModeFreePlane(p);
	}
	drmModeFreePlaneResources(planes);
	CHECK(id);
	return id;
}

static uint32_t property(int fd, uint32_t id, uint32_t type, const char *name)
{
	drmModeObjectProperties *props = drmModeObjectGetProperties(fd, id, type);
	uint32_t prop_id = 0;
	CHECK(props);
	for (unsigned i = 0; i < props->count_props && !prop_id; i++) {
		drmModePropertyRes *p = drmModeGetProperty(fd, props->props[i]);
		CHECK(p);
		if (!strcmp(p->name, name))
			prop_id = p->prop_id;
		drmModeFreeProperty(p);
	}
	drmModeFreeObjectProperties(props);
	CHECK(prop_id);
	return prop_id;
}

static void scanout(int master, const int *fds, int zink, int ready)
{
	drmVersion *version = drmGetVersion(master);
	CHECK(version && !strcmp(version->name, "vkms"));
	drmFreeVersion(version);
	CHECK(!drmSetClientCap(master, DRM_CLIENT_CAP_ATOMIC, 1));
	int reader = open("/dev/dri/card0", O_RDWR | O_CLOEXEC);
	CHECK(reader >= 0);
	drmModeRes *res = drmModeGetResources(master);
	CHECK(res && res->count_crtcs && res->count_connectors);
	uint32_t crtc = res->crtcs[0], fbs[SLOTS];
	drmModeConnector *conn = drmModeGetConnector(master, res->connectors[0]);
	CHECK(conn && conn->connection == DRM_MODE_CONNECTED);
	drmModeModeInfo *mode = NULL;
	for (int i = 0; i < conn->count_modes; i++)
		if (conn->modes[i].hdisplay == WIDTH && conn->modes[i].vdisplay == HEIGHT) {
			mode = &conn->modes[i];
			break;
		}
	CHECK(mode);
	uint32_t plane_id = 0, fb_id = 0, in_fence = 0;
	uint32_t out_fence = property(master, crtc, DRM_MODE_OBJECT_CRTC, "OUT_FENCE_PTR");
	for (unsigned n = 0; n < SLOTS; n++) {
		unsigned i = order[1][n];
		uint32_t handles[4] = {0}, pitches[4] = {STRIDE}, offsets[4] = {0};
		CHECK(!drmPrimeFDToHandle(master, fds[i], &handles[0]));
		CHECK(!drmModeAddFB2(master, WIDTH, HEIGHT, GBM_FORMAT_ARGB8888,
				    handles, pitches, offsets, &fbs[i], 0));
		CHECK(!drmCloseBufferHandle(master, handles[0]));
		if (!n) {
			CHECK(!drmModeSetCrtc(master, crtc, fbs[i], 0, 0, &conn->connector_id, 1, mode));
			plane_id = active_plane(master, crtc, fbs[i]);
			fb_id = property(master, plane_id, DRM_MODE_OBJECT_PLANE, "FB_ID");
			in_fence = property(master, plane_id, DRM_MODE_OBJECT_PLANE, "IN_FENCE_FD");
		} else {
			/* One EGL fence covers the entire batch. Each atomic flip
			 * must return a separate DRM completion and matching event. */
			struct pollfd p = { .fd = master, .events = POLLIN };
			struct drm_event_vblank event;
			int fence = -1;
			drmModeAtomicReq *req = drmModeAtomicAlloc();
			CHECK(req && drmModeAtomicAddProperty(req, plane_id, fb_id, fbs[i]) >= 0);
			CHECK(drmModeAtomicAddProperty(req, plane_id, in_fence, ready) >= 0);
			CHECK(drmModeAtomicAddProperty(req, crtc, out_fence, (uintptr_t)&fence) >= 0);
			CHECK(!drmModeAtomicCommit(master, req, DRM_MODE_ATOMIC_NONBLOCK |
						  DRM_MODE_PAGE_FLIP_EVENT, (void *)(uintptr_t)(i + 1)));
			drmModeAtomicFree(req);
			completed(fence);
			CHECK(poll(&p, 1, 3000) == 1 && (p.revents & POLLIN));
			CHECK(read(master, &event, sizeof(event)) == sizeof(event));
			CHECK(event.base.type == DRM_EVENT_FLIP_COMPLETE && event.user_data == i + 1);
		}
		active_frame(reader, crtc, fbs[i], fds[i], i, zink ? 4 : 3);
	}
	CHECK(!drmModeSetCrtc(master, crtc, 0, 0, 0, NULL, 0, NULL));
	for (unsigned i = 0; i < SLOTS; i++)
		CHECK(!drmModeRmFB(master, fbs[i]));
	drmModeFreeConnector(conn);
	drmModeFreeResources(res);
	close(reader);
	printf("HBUF-PRIME-PASS engine=%s slots=%d gbm-create=1 atomic=%d fences=ok identity=preserved\n",
	       zink ? "zink" : "fd", SLOTS, SLOTS - 1);
}

static int drm_card(const char *name)
{
	for (unsigned i = 0; i < 16; i++) {
		char path[32];
		snprintf(path, sizeof(path), "/dev/dri/card%u", i);
		int fd = open(path, O_RDWR | O_CLOEXEC);
		if (fd < 0)
			continue;
		drmVersion *v = drmGetVersion(fd);
		int found = v && !strcmp(v->name, name);
		drmFreeVersion(v);
		if (found)
			return fd;
		close(fd);
	}
	return -1;
}

/* A closed allocator handle alone must not make a BO available while a
 * dup, a PRIME import or a framebuffer can still access its storage. */
static void leases(int master)
{
	struct drm_hosted_create req = { .width = WIDTH, .height = HEIGHT,
		.format = GBM_FORMAT_XRGB8888 };
	uint32_t ids[POOL];
	int alias;

	CHECK(access(HBUF_DEVICE, F_OK) && errno == ENOENT);
	req.flags = 1;
	CHECK(drmIoctl(master, DRM_IOCTL_HOSTED_CREATE, &req) < 0 && errno == EINVAL);
	req.flags = 0;
	for (unsigned i = 0; i < POOL; i++) {
		CHECK(!drmIoctl(master, DRM_IOCTL_HOSTED_CREATE, &req) && req.handle);
		CHECK(req.pitch == STRIDE);
		ids[i] = req.handle;
	}
	CHECK(!drmPrimeHandleToFD(master, ids[0], DRM_CLOEXEC | DRM_RDWR, &alias));
	CHECK(!drmCloseBufferHandle(master, ids[0]));
	CHECK(drmIoctl(master, DRM_IOCTL_HOSTED_CREATE, &req) < 0 && errno == ENOSPC);
	int other = drm_card("hosted");
	uint32_t handles[4] = {0}, pitches[4] = {STRIDE}, offsets[4] = {0}, fb;
	CHECK(other >= 0 && !drmPrimeFDToHandle(other, alias, &handles[0]));
	close(alias);
	CHECK(!drmModeAddFB2(other, WIDTH, HEIGHT, GBM_FORMAT_XRGB8888,
			    handles, pitches, offsets, &fb, 0));
	CHECK(!drmCloseBufferHandle(other, handles[0]));
	CHECK(drmIoctl(master, DRM_IOCTL_HOSTED_CREATE, &req) < 0 && errno == ENOSPC);
	CHECK(!drmModeRmFB(other, fb));
	close(other);
	CHECK(!drmIoctl(master, DRM_IOCTL_HOSTED_CREATE, &req));
	ids[0] = req.handle;
	for (unsigned i = 0; i < POOL; i++)
		CHECK(!drmCloseBufferHandle(master, ids[i]));
	puts("HBUF-LEASE-PASS fd=held fb=held reuse=ok");
}

static int scanout_bo(struct gbm_device *gbm, struct gbm_bo **bo, unsigned i)
{
	const uint64_t linear = 0;
	unsigned usage = GBM_BO_USE_RENDERING | GBM_BO_USE_SCANOUT;

	CHECK(gbm_device_is_format_supported(gbm, GBM_FORMAT_ARGB8888, usage));
	CHECK(!gbm_device_is_format_supported(gbm, GBM_FORMAT_ARGB8888, usage | GBM_BO_USE_WRITE));
	if (i)
		*bo = gbm_bo_create_with_modifiers2(gbm, WIDTH, HEIGHT, GBM_FORMAT_ARGB8888,
						   &linear, 1, usage);
	else
		*bo = gbm_bo_create(gbm, WIDTH, HEIGHT, GBM_FORMAT_ARGB8888, usage);
	CHECK(*bo && gbm_bo_get_plane_count(*bo) == 1 && gbm_bo_get_stride(*bo) == STRIDE);
	CHECK(!gbm_bo_get_offset(*bo, 0) && gbm_bo_get_modifier(*bo) == linear);
	CHECK(gbm_bo_get_handle(*bo).u32 &&
	      gbm_bo_get_handle_for_plane(*bo, 0).u32 == gbm_bo_get_handle(*bo).u32);
	if (i == POOL - 1)
		CHECK(!gbm_bo_create(gbm, WIDTH, HEIGHT, GBM_FORMAT_ARGB8888, usage) && errno == ENOSPC);
	int fd = gbm_bo_get_fd_for_plane(*bo, 0);
	CHECK(fd >= 0);
	return fd;
}

static int render_fence(EGLDisplay d)
{
	PFNEGLCREATESYNCKHRPROC create_sync = (void *)eglGetProcAddress("eglCreateSyncKHR");
	PFNEGLDESTROYSYNCKHRPROC destroy_sync = (void *)eglGetProcAddress("eglDestroySyncKHR");
	PFNEGLDUPNATIVEFENCEFDANDROIDPROC dup_fence = (void *)eglGetProcAddress("eglDupNativeFenceFDANDROID");
	CHECK(create_sync && destroy_sync && dup_fence);
	EGLSyncKHR output = create_sync(d, EGL_SYNC_NATIVE_FENCE_ANDROID, NULL);
	CHECK(output);
	glFlush();
	int ready = dup_fence(d, output);
	CHECK(ready >= 0 && destroy_sync(d, output));
	return ready;
}

static int draw_frame(EGLDisplay d, unsigned n, GLuint *fb, GLint paint)
{
	glBindFramebuffer(GL_FRAMEBUFFER, fb[sequence[n]]);
	for (unsigned j = 0; j < 4; j++) {
		unsigned char rgba[4];
		color(n, j, rgba);
		glScissor(j * WIDTH/4, 0, WIDTH/4, HEIGHT);
		glUniform4f(paint, rgba[0]/255.f, rgba[1]/255.f, rgba[2]/255.f, 1.f);
		glDrawArrays(GL_TRIANGLES, 0, 3);
	}
	CHECK(glGetError() == GL_NO_ERROR);
	return render_fence(d);
}

static uint64_t clock_us(void)
{
	struct timespec now;
	CHECK(!clock_gettime(CLOCK_MONOTONIC, &now));
	return now.tv_sec * 1000000ULL + now.tv_nsec / 1000;
}

/* Include a page flip event on the initial modeset. A legacy SETCRTC
 * followed by WAIT_VBLANK would hide a zero or pre-modeset timestamp. */
static uint32_t first_frame(int fd, uint32_t crtc, drmModeConnector *conn, uint32_t fb)
{
	uint32_t plane = active_plane(fd, 0, 0);
	uint32_t blob;
	drmModeAtomicReq *req = drmModeAtomicAlloc();
	CHECK(req && !drmModeCreatePropertyBlob(fd, conn->modes, sizeof(*conn->modes), &blob));
#define SET(obj, type, name, value) \
	CHECK(drmModeAtomicAddProperty(req, obj, property(fd, obj, DRM_MODE_OBJECT_##type, name), value) >= 0)
	SET(conn->connector_id, CONNECTOR, "CRTC_ID", crtc);
	SET(crtc, CRTC, "ACTIVE", 1);
	SET(crtc, CRTC, "MODE_ID", blob);
	SET(plane, PLANE, "CRTC_ID", crtc);
	SET(plane, PLANE, "FB_ID", fb);
	SET(plane, PLANE, "SRC_W", WIDTH << 16);
	SET(plane, PLANE, "SRC_H", HEIGHT << 16);
	SET(plane, PLANE, "CRTC_W", WIDTH);
	SET(plane, PLANE, "CRTC_H", HEIGHT);
#undef SET
	uint64_t begin = clock_us();
	CHECK(!drmModeAtomicCommit(fd, req, DRM_MODE_ATOMIC_ALLOW_MODESET |
		DRM_MODE_PAGE_FLIP_EVENT | DRM_MODE_ATOMIC_NONBLOCK, NULL));
	drmModeAtomicFree(req);
	CHECK(!drmModeDestroyPropertyBlob(fd, blob));
	struct pollfd p = { .fd = fd, .events = POLLIN };
	struct drm_event_vblank e;
	CHECK(poll(&p, 1, 4000) == 1 && (p.revents & POLLIN));
	CHECK(read(fd, &e, sizeof(e)) == sizeof(e));
	CHECK(e.base.type == DRM_EVENT_FLIP_COMPLETE && !e.user_data);
	uint64_t stamp = e.tv_sec * 1000000ULL + e.tv_usec;
	printf("HBUF first event sequence=%u stamp_us=%llu begin_us=%llu\n",
	       e.sequence, (unsigned long long)stamp, (unsigned long long)begin);
	CHECK(e.sequence && stamp >= begin && stamp <= clock_us());
	return e.sequence;
}

/* Regular KMS user. No presentation, frame number or release side channel. */
static void flips(int master, struct gbm_bo **bo, const int *fds, EGLDisplay d, GLuint *fb, GLint paint)
{
	int reader = drm_card("hosted");
	CHECK(reader >= 0 && !drmSetClientCap(master, DRM_CLIENT_CAP_ATOMIC, 1));
	drmModeRes *res = drmModeGetResources(master);
	CHECK(res && res->count_crtcs == 1 && res->count_connectors == 1);
	uint32_t crtc = res->crtcs[0], fbs[POOL];
	drmModeConnector *conn = drmModeGetConnector(master, res->connectors[0]);
	CHECK(conn && conn->connection == DRM_MODE_CONNECTED && conn->count_modes == 1);
	drmModeModeInfo *mode = &conn->modes[0];
	CHECK(mode->hdisplay == WIDTH && mode->vdisplay == HEIGHT);
	int foreign = allocate();
	uint32_t rejected;
	CHECK(drmPrimeFDToHandle(master, foreign, &rejected) < 0 && errno == EXDEV);
	close(foreign);
	for (unsigned i = 0; i < POOL; i++) {
		uint32_t handles[4] = {0}, pitches[4] = {STRIDE}, offsets[4] = {0};
		handles[0] = gbm_bo_get_handle_for_plane(bo[i], 0).u32;
		CHECK(!drmModeAddFB2(master, WIDTH, HEIGHT, GBM_FORMAT_ARGB8888,
				    handles, pitches, offsets, &fbs[i], 0));
		pitches[0] += 4;
		CHECK(drmModeAddFB2(master, WIDTH, HEIGHT, GBM_FORMAT_ARGB8888,
				   handles, pitches, offsets, &rejected, 0) < 0);
	}
	completed(draw_frame(d, 0, fb, paint));
	uint32_t last = first_frame(master, crtc, conn, fbs[sequence[0]]);
	active_frame(reader, crtc, fbs[sequence[0]], fds[sequence[0]], SLOTS, 0);
	uint32_t plane_id = active_plane(master, crtc, fbs[sequence[0]]);
	uint32_t fb_id = property(master, plane_id, DRM_MODE_OBJECT_PLANE, "FB_ID");
	uint32_t in = property(master, plane_id, DRM_MODE_OBJECT_PLANE, "IN_FENCE_FD");
	uint32_t out = property(master, crtc, DRM_MODE_OBJECT_CRTC, "OUT_FENCE_PTR");
	int ready = -1;
	unsigned overlaps = 0;
	for (unsigned n = 1; n < FRAMES; n++) {
		unsigned i = sequence[n];
		if (ready < 0)
			ready = draw_frame(d, n, fb, paint);
		int fence = -1;
		drmModeAtomicReq *req = drmModeAtomicAlloc();
		CHECK(req && drmModeAtomicAddProperty(req, plane_id, fb_id, fbs[i]) >= 0);
		CHECK(!drmModeAtomicCommit(master, req, DRM_MODE_ATOMIC_TEST_ONLY, NULL));
		CHECK(drmModeAtomicAddProperty(req, plane_id, in, ready) >= 0);
		CHECK(drmModeAtomicAddProperty(req, crtc, out, (uintptr_t)&fence) >= 0);
		CHECK(!drmModeAtomicCommit(master, req, DRM_MODE_ATOMIC_NONBLOCK |
				DRM_MODE_PAGE_FLIP_EVENT, (void *)(uintptr_t)n));
		drmModeAtomicFree(req);
		close(ready);
		ready = -1;
		/* The owner holds the old buffer for multiple refresh periods.
		 * The event and OUT_FENCE must stay pending, but another draw on
		 * the free third target must be able to retire concurrently. */
		struct pollfd wait[] = {{master, POLLIN, 0}, {fence, POLLIN, 0}};
		CHECK(fence >= 0 && !poll(wait, 2, 10));
		if (n+1 < FRAMES && sequence[n+1] != sequence[n-1]) {
			ready = draw_frame(d, n+1, fb, paint);
			completed(dup(ready));
			if (!poll(wait, 2, 0))
				overlaps++;
		}
		completed(fence);
		CHECK(poll(wait, 1, 3000) == 1 && (wait[0].revents & POLLIN));
		struct drm_event_vblank event;
		CHECK(read(master, &event, sizeof(event)) == sizeof(event));
		CHECK(event.base.type == DRM_EVENT_FLIP_COMPLETE && event.user_data == n);
		CHECK(event.sequence > last);
		last = event.sequence;
		active_frame(reader, crtc, fbs[i], fds[i], SLOTS, 0);
	}
	CHECK(overlaps);
	CHECK(!drmModeSetCrtc(master, crtc, 0, 0, 0, NULL, 0, NULL));
	for (unsigned i = 0; i < POOL; i++)
		CHECK(!drmModeRmFB(master, fbs[i]));
	drmModeFreeConnector(conn);
	drmModeFreeResources(res);
	close(reader);
	printf("HBUF-DISPLAY-PASS frames=%d slots=%d atomic=%d overlaps=%u identity=preserved\n",
	       FRAMES, POOL, FRAMES - 1, overlaps);
}

/* A second producer never sees the pool device, its count or its slot
 * indices. Mesa chooses the next BO through EGL's normal GBM swapchain. */
static void window(void)
{
	int fd = drm_card("hosted");
	CHECK(fd >= 0);
	drmModeRes *res = drmModeGetResources(fd);
	CHECK(res && res->count_crtcs == 1 && res->count_connectors == 1);
	drmModeConnector *conn = drmModeGetConnector(fd, res->connectors[0]);
	CHECK(conn && conn->count_modes == 1 && conn->connection == DRM_MODE_CONNECTED);
	unsigned w = conn->modes[0].hdisplay, h = conn->modes[0].vdisplay;
	uint32_t crtc = res->crtcs[0], front_fb = 0;
	struct gbm_device *gbm = gbm_create_device(fd);
	CHECK(gbm);
	EGLDisplay d = eglGetPlatformDisplay(EGL_PLATFORM_GBM_KHR, gbm, NULL);
	CHECK(d && eglInitialize(d, NULL, NULL) && eglBindAPI(EGL_OPENGL_ES_API));
	EGLint attrs[] = { EGL_SURFACE_TYPE, EGL_WINDOW_BIT, EGL_RENDERABLE_TYPE,
		EGL_OPENGL_ES2_BIT, EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8,
		EGL_ALPHA_SIZE, 8, EGL_NONE };
	EGLConfig configs[64], config = NULL;
	EGLint count, visual;
	CHECK(eglChooseConfig(d, attrs, configs, 64, &count));
	for (int i = 0; i < count; i++) {
		CHECK(eglGetConfigAttrib(d, configs[i], EGL_NATIVE_VISUAL_ID, &visual));
		if (visual == GBM_FORMAT_ARGB8888) {
			config = configs[i];
			break;
		}
	}
	CHECK(config);
	struct gbm_surface *s = gbm_surface_create(gbm, w, h, GBM_FORMAT_ARGB8888,
		GBM_BO_USE_SCANOUT | GBM_BO_USE_RENDERING);
	CHECK(s);
	EGLint ctx_args[] = { EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE };
	EGLContext ctx = eglCreateContext(d, config, EGL_NO_CONTEXT, ctx_args);
	EGLSurface surface = eglCreatePlatformWindowSurface(d, config, s, NULL);
	CHECK(ctx && surface && eglMakeCurrent(d, surface, surface, ctx));
	const char *renderer = (const char *)glGetString(GL_RENDERER);
	CHECK(renderer && (!strncmp(renderer, "FD", 2) || strstr(renderer, "Adreno")));
	printf("HBUF window renderer=%s\n", renderer);
	glDisable(GL_DITHER);
	glEnable(GL_SCISSOR_TEST);
	struct gbm_bo *front = NULL;
	uint32_t last = 0;
	uint64_t prev_time = 0;
	for (unsigned n = 0; n < SWAPS; n++) {
		for (unsigned band = 0; band < 4; band++) {
			unsigned char rgba[4];
			window_color(n, band, rgba);
			glScissor(band * w/4, 0, w/4, h);
			glClearColor(rgba[0]/255.f, rgba[1]/255.f, rgba[2]/255.f, 1.f);
			glClear(GL_COLOR_BUFFER_BIT);
		}
		CHECK(glGetError() == GL_NO_ERROR && eglSwapBuffers(d, surface));
		struct gbm_bo *bo = gbm_surface_lock_front_buffer(s);
		CHECK(bo && bo != front);
		uint32_t handles[4] = {gbm_bo_get_handle(bo).u32}, pitches[4] = {gbm_bo_get_stride(bo)};
		uint32_t offsets[4] = {0}, fb;
		CHECK(!drmModeAddFB2(fd, w, h, gbm_bo_get_format(bo), handles, pitches, offsets, &fb, 0));
		if (!front) {
			CHECK(!drmModeSetCrtc(fd, crtc, fb, 0, 0, &conn->connector_id, 1, conn->modes));
			drmVBlank wait = { .request = { .type = DRM_VBLANK_RELATIVE, .sequence = 1 } };
			CHECK(!drmWaitVBlank(fd, &wait));
			last = wait.reply.sequence;
			CHECK(last);
		} else {
			CHECK(!drmModePageFlip(fd, crtc, fb, DRM_MODE_PAGE_FLIP_EVENT, (void *)(uintptr_t)n));
			struct pollfd p = { .fd = fd, .events = POLLIN };
			struct drm_event_vblank e;
			CHECK(poll(&p, 1, 3000) == 1 && (p.revents & POLLIN));
			CHECK(read(fd, &e, sizeof(e)) == sizeof(e));
			CHECK(e.base.type == DRM_EVENT_FLIP_COMPLETE && e.user_data == n);
			uint64_t stamp = e.tv_sec * 1000000ULL + e.tv_usec;
			CHECK(e.sequence > last && stamp > prev_time);
			last = e.sequence;
			prev_time = stamp;
			CHECK(!drmModeRmFB(fd, front_fb));
			gbm_surface_release_buffer(s, front);
		}
		front_fb = fb;
		front = bo;
	}
	CHECK(!drmModeSetCrtc(fd, crtc, 0, 0, 0, NULL, 0, NULL));
	CHECK(!drmModeRmFB(fd, front_fb));
	gbm_surface_release_buffer(s, front);
	eglMakeCurrent(d, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
	eglDestroySurface(d, surface);
	eglDestroyContext(d, ctx);
	eglTerminate(d);
	gbm_surface_destroy(s);
	gbm_device_destroy(gbm);
	drmModeFreeConnector(conn);
	drmModeFreeResources(res);
	close(fd);
	printf("HBUF-WINDOW-PASS swaps=%u events=%u vblank=%u\n", SWAPS, SWAPS - 1, last);
}

static void render(int pool, int zink, int display)
{
	unsigned count = display ? POOL : SLOTS;
	int local[SLOTS];
	/* Reserve a separate DRM master before GBM opens its own handle table. */
	int master = display ? drm_card("hosted") : pool < 0 ? drm_card("vkms") : -1;
	CHECK((!display && pool >= 0) || master >= 0);
	if (display)
		leases(master);
	int card = display ? dup(master) : drm_card("vkms");
	CHECK(card >= 0);
	struct gbm_device *device = gbm_create_device(card);
	struct gbm_bo *bo[SLOTS];
	CHECK(device);
	printf("HBUF GBM backend=%s\n", gbm_device_get_backend_name(device));
	EGLDisplay d = eglGetPlatformDisplay(EGL_PLATFORM_GBM_KHR, device, NULL);
	EGLint ca[] = { EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE };
	CHECK(d != EGL_NO_DISPLAY && eglInitialize(d, NULL, NULL));
	CHECK(eglBindAPI(EGL_OPENGL_ES_API));
	EGLContext ctx = eglCreateContext(d, EGL_NO_CONFIG_KHR, EGL_NO_CONTEXT, ca);
	CHECK(ctx && eglMakeCurrent(d, EGL_NO_SURFACE, EGL_NO_SURFACE, ctx));
	const char *renderer = (const char *)glGetString(GL_RENDERER);
	CHECK(renderer);
	printf("HBUF renderer=%s\n", renderer);
	CHECK(zink ? (strstr(renderer, "zink") && strstr(renderer, "Adreno")) :
	      (!strncmp(renderer, "FD", 2) || strstr(renderer, "Adreno")));
	PFNEGLCREATEIMAGEKHRPROC create = (void *)eglGetProcAddress("eglCreateImageKHR");
	PFNEGLDESTROYIMAGEKHRPROC destroy = (void *)eglGetProcAddress("eglDestroyImageKHR");
	PFNGLEGLIMAGETARGETTEXTURE2DOESPROC bind = (void *)eglGetProcAddress("glEGLImageTargetTexture2DOES");
	CHECK(create && destroy && bind);
	EGLImageKHR image[SLOTS];
	GLuint tex[TARGETS], fb[TARGETS];
	glGenTextures(TARGETS, tex);
	glGenFramebuffers(TARGETS, fb);
	for (unsigned i = 0; i < count; i++) {
		int fd;

		if (display) {
			fd = scanout_bo(device, &bo[i], i);
		} else if (pool >= 0) {
			uint32_t handle;
			fd = slot(pool, i);
			/* Android slots have no page list in this kernel. */
			CHECK(drmPrimeFDToHandle(card, fd, &handle) < 0 && errno == EOPNOTSUPP);
		} else {
			local[i] = i ? allocate() : create_plane(device);
			access_local(local[i], i, 1, 0);
			fd = dup(local[i]);
			CHECK(fd >= 0);
		}
		if (!display)
			fd = plane(device, &bo[i], fd);
		EGLint props[] = { EGL_WIDTH, WIDTH, EGL_HEIGHT, HEIGHT,
			EGL_IMAGE_PRESERVED_KHR, EGL_TRUE,
			EGL_LINUX_DRM_FOURCC_EXT, GBM_FORMAT_ARGB8888,
			EGL_DMA_BUF_PLANE0_FD_EXT, fd, EGL_DMA_BUF_PLANE0_OFFSET_EXT, 0,
			EGL_DMA_BUF_PLANE0_PITCH_EXT, STRIDE,
			EGL_DMA_BUF_PLANE0_MODIFIER_LO_EXT, 0,
			EGL_DMA_BUF_PLANE0_MODIFIER_HI_EXT, 0, EGL_NONE };
		image[i] = create(d, EGL_NO_CONTEXT, EGL_LINUX_DMA_BUF_EXT, NULL, props);
		if (!image[i])
			fprintf(stderr, "HBUF image=%u EGL error=%#x\n", i, eglGetError());
		CHECK(image[i]);
		if (display)
			local[i] = fd;
		else
			close(fd);
	}
	if (pool >= 0 && !display)
		printf("HBUF-PRIME-PASS engine=%s slots=%d proxy-attach=rejected\n",
		       zink ? "zink" : "fd", count);
	printf("HBUF-GBM-PASS engine=%s slots=%d identity=preserved\n", zink ? "zink" : "fd", count);
	GLuint vs = shader(GL_VERTEX_SHADER, "#version 300 es\nvoid main(){gl_Position="
		"vec4(gl_VertexID==1?3.:-1.,gl_VertexID==2?3.:-1.,0.,1.);}");
	GLuint fs = shader(GL_FRAGMENT_SHADER, "#version 300 es\nprecision highp float; "
		"uniform vec4 paint;out vec4 color;void main(){color=paint;}");
	GLuint prog = glCreateProgram();
	glAttachShader(prog, vs);
	glAttachShader(prog, fs);
	glLinkProgram(prog);
	GLint linked;
	glGetProgramiv(prog, GL_LINK_STATUS, &linked);
	CHECK(linked);
	glUseProgram(prog);
	GLint paint = glGetUniformLocation(prog, "paint");
	CHECK(paint >= 0);
	glDisable(GL_DITHER);
	glEnable(GL_SCISSOR_TEST);
	glViewport(0, 0, WIDTH, HEIGHT);
	if (display) {
		for (unsigned i = 0; i < POOL; i++) {
			glBindTexture(GL_TEXTURE_2D, tex[i]);
			bind(GL_TEXTURE_2D, image[i]);
			glBindFramebuffer(GL_FRAMEBUFFER, fb[i]);
			glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex[i], 0);
			CHECK(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE);
		}
		flips(master, bo, local, d, fb, paint);
		close(master);
		for (unsigned i = 0; i < POOL; i++)
			close(local[i]);
	} else {
		for (unsigned pass = zink ? 2 : 0; pass < (zink ? 3u : 2u); pass++) {
			for (unsigned n = 0; n < SLOTS; n++) {
				unsigned i = order[pass][n];
				/* Keep three fixed texture/FBO pairs while changing the actual
				 * target on every draw. The other bands must stay with the
				 * underlying slot across rebinds and across GPU clients. */
				unsigned k = n % TARGETS;
				glBindTexture(GL_TEXTURE_2D, tex[k]);
				bind(GL_TEXTURE_2D, image[i]);
				glBindFramebuffer(GL_FRAMEBUFFER, fb[k]);
				if (n < TARGETS && pass == (zink ? 2u : 0u))
					glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
							       GL_TEXTURE_2D, tex[k], 0);
				CHECK(glGetError() == GL_NO_ERROR &&
				      glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE);
				glScissor(pass * WIDTH/4, 0, WIDTH/4, HEIGHT);
				glUniform4f(paint, (32 + n)/255.f, (80 + i)/255.f, (112 + pass)/255.f, 1.f);
				glDrawArrays(GL_TRIANGLES, 0, 3);
				CHECK(glGetError() == GL_NO_ERROR);
			}
		}
		int ready = render_fence(d);
		completed(dup(ready));
		if (pool < 0) {
			scanout(master, local, zink, ready);
			close(master);
			for (unsigned i = 0; i < count; i++)
				close(local[i]);
			printf("HBUF-LOCAL-PASS engine=%s slots=%d checked=%d\n", zink ? "zink" : "fd",
			       SLOTS, SLOTS * WIDTH * HEIGHT);
		}
		close(ready);
	}
	glFinish();
	CHECK(glGetError() == GL_NO_ERROR);
	glDeleteFramebuffers(TARGETS, fb);
	glDeleteTextures(TARGETS, tex);
	for (unsigned i = 0; i < count; i++)
		CHECK(destroy(d, image[i]));
	glDeleteProgram(prog);
	glDeleteShader(vs);
	glDeleteShader(fs);
	eglMakeCurrent(d, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
	eglDestroyContext(d, ctx);
	eglTerminate(d);
	for (unsigned i = 0; i < count; i++)
		gbm_bo_destroy(bo[i]);
	gbm_device_destroy(device);
	close(card);
	printf("HBUF-DRAW-COMPLETE engine=%s slots=%d targets=%d draws=%u fence=signaled\n", zink ? "zink" : "fd",
	       count, TARGETS, display ? FRAMES * 4 : zink ? SLOTS : 2 * SLOTS);
}

int main(int argc, char **argv)
{
	setbuf(stdout, NULL);
	CHECK(argc == 2);
	if (!strcmp(argv[1], "heap")) {
		int fd = allocate();
		access_local(fd, 0, 1, 0);
		access_local(fd, 0, 0, 0);
		close(fd);
		puts("HBUF-HEAP-PASS system mmap sync");
		return 0;
	}
	if (!strcmp(argv[1], "local-fd") || !strcmp(argv[1], "local-zink")) {
		render(-1, !strcmp(argv[1], "local-zink"), 0);
		return 0;
	}
	if (!strcmp(argv[1], "has-display")) {
		int fd = drm_card("hosted");
		if (fd < 0)
			return 1;
		close(fd);
		return 0;
	}
	if (!strcmp(argv[1], "window")) {
		window();
		return 0;
	}
	if (!strcmp(argv[1], "display")) {
		render(-1, 0, 1);
		return 0;
	}
	int pool = open(HBUF_DEVICE, O_RDONLY | O_CLOEXEC);
	CHECK(pool >= 0 && ioctl(pool, HBUF_COUNT) == SLOTS);
	if (!strcmp(argv[1], "lifetime"))
		lifetime(pool);
	else {
		CHECK(!strcmp(argv[1], "fd") || !strcmp(argv[1], "zink"));
		render(pool, !strcmp(argv[1], "zink"), 0);
	}
	close(pool);
	return 0;
}
