// SPDX-License-Identifier: GPL-2.0-only
/* Disposable Guest PID 1. A separate DRM client reads the active primary FB. */
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/mount.h>
#include <sys/reboot.h>
#include <sys/stat.h>
#include <unistd.h>
#include <xf86drm.h>
#include <xf86drmMode.h>
#include <drm_fourcc.h>

#define CHECK(x) do { if (!(x)) { dprintf(2, "FAIL %s errno=%d\n", #x, errno); return 1; } } while (0)

static uint32_t pixel(unsigned x, unsigned y, unsigned index)
{
	return ((x & 255) << 16) | ((y & 255) << 8) | (index ? 255 : 0);
}

/* Only export on a dedicated, explicitly marked test volume. */
static int export_frame(unsigned char *p, drmModeFB2 *fb)
{
	int out = open("/frames/scanout.xrgb", O_WRONLY | O_CREAT | O_EXCL, 0600);
	CHECK(out >= 0);
	for (unsigned y = 0; y < fb->height; y++) {
		size_t bytes = (size_t)fb->width * 4;
		CHECK(write(out, p + (size_t)y * fb->pitches[0], bytes) == (ssize_t)bytes);
	}
	CHECK(!fsync(out));
	CHECK(!close(out));
	return 0;
}

static int capture(int reader, uint32_t crtc, uint32_t expected, unsigned index)
{
	drmModeCrtc *active = drmModeGetCrtc(reader, crtc);
	CHECK(active && active->buffer_id == expected);
	drmModeFB2 *fb = drmModeGetFB2(reader, active->buffer_id);
	CHECK(fb && fb->handles[0] && fb->pixel_format == DRM_FORMAT_XRGB8888);
	CHECK(fb->width == active->width && fb->height == active->height);
	CHECK(!fb->offsets[0] && fb->pitches[0] >= 4ULL * fb->width);
	uint64_t offset;
	CHECK(!drmModeMapDumbBuffer(reader, fb->handles[0], &offset));
	size_t len = (size_t)fb->pitches[0] * fb->height;
	unsigned char *p = mmap(NULL, len, PROT_READ, MAP_SHARED, reader, offset);
	CHECK(p != MAP_FAILED);
	for (unsigned y = 0; y < fb->height; y++) {
		uint32_t *line = (void *)(p + (size_t)y * fb->pitches[0]);
		for (unsigned x = 0; x < fb->width; x++)
			CHECK(line[x] == pixel(x, y, index));
	}
	dprintf(1, "SCANOUT frame=%u fb=%u %ux%u pitch=%u verified\n",
		index, expected, fb->width, fb->height, fb->pitches[0]);
	if (index && !access("/frames/.hkdisplay-test", F_OK))
		CHECK(!export_frame(p, fb));
	munmap(p, len);
	drmCloseBufferHandle(reader, fb->handles[0]);
	drmModeFreeFB2(fb);
	drmModeFreeCrtc(active);
	return 0;
}

static int probe(void)
{
	int fd = open("/dev/dri/card0", O_RDWR);
	CHECK(fd >= 0);
	drmVersion *version = drmGetVersion(fd);
	CHECK(version && !strcmp(version->name, "vkms"));
	drmFreeVersion(version);
	int reader = open("/dev/dri/card0", O_RDWR);
	CHECK(reader >= 0);
	drmModeRes *res = drmModeGetResources(fd);
	CHECK(res && res->count_crtcs && res->count_connectors);
	drmModeConnector *conn = drmModeGetConnector(fd, res->connectors[0]);
	CHECK(conn && conn->connection == DRM_MODE_CONNECTED && conn->count_modes);
	drmModeModeInfo *mode = &conn->modes[0];
	for (int i = 0; i < conn->count_modes; i++)
		if (conn->modes[i].hdisplay == 1280 && conn->modes[i].vdisplay == 720) {
			mode = &conn->modes[i];
			break;
		}
	unsigned w = mode->hdisplay, h = mode->vdisplay;
	uint32_t crtc = res->crtcs[0];
	for (unsigned i = 0; i < 2; i++) {
		uint32_t bo, pitch, fb;
		uint64_t size, offset;
		CHECK(!drmModeCreateDumbBuffer(fd, w, h, 32, 0, &bo, &pitch, &size));
		CHECK(!drmModeMapDumbBuffer(fd, bo, &offset));
		unsigned char *p = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, offset);
		CHECK(p != MAP_FAILED);
		for (unsigned y = 0; y < h; y++) {
			uint32_t *line = (void *)(p + (size_t)y * pitch);
			for (unsigned x = 0; x < w; x++)
				line[x] = pixel(x, y, i);
		}
		munmap(p, size);
		CHECK(!drmModeAddFB(fd, w, h, 24, 32, pitch, bo, &fb));
		if (!i) {
			CHECK(!drmModeSetCrtc(fd, crtc, fb, 0, 0, &conn->connector_id, 1, mode));
		} else {
			CHECK(!drmModePageFlip(fd, crtc, fb, DRM_MODE_PAGE_FLIP_EVENT, NULL));
			struct pollfd pollfd = { .fd = fd, .events = POLLIN };
			struct drm_event_vblank event;
			CHECK(poll(&pollfd, 1, 3000) == 1);
			CHECK(read(fd, &event, sizeof(event)) == sizeof(event));
			CHECK(event.base.type == DRM_EVENT_FLIP_COMPLETE);
		}
		CHECK(!capture(reader, crtc, fb, i));
	}
	drmModeFreeConnector(conn);
	drmModeFreeResources(res);
	close(reader);
	close(fd);
	return 0;
}

int main(void)
{
	if (getpid() != 1)
		return 2;
	mount("devtmpfs", "/dev", "devtmpfs", 0, NULL);
	mkdir("/frames", 0700);
	int mounted = !mount("/dev/vda", "/frames", "ext4", MS_NODEV | MS_NOSUID | MS_NOEXEC, NULL);
	int failed = probe();
	if (mounted && umount("/frames"))
		failed = 1;
	dprintf(1, "HKDISPLAY %s\n", failed ? "FAIL" : "PASS");
	reboot(RB_POWER_OFF);
	for (;;)
		pause();
}
