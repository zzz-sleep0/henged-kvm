// SPDX-License-Identifier: GPL-2.0-only
/* Device-specific test allocator and verifier for a linear Qualcomm BGRA
 * layout. Keep the complete native handle in Android. Only pixel fds may
 * be inherited by the static VMM. The optional surface test also sends
 * full handles to a separate Android SurfaceControl client. */
#define _GNU_SOURCE
#include <android/hardware_buffer.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES2/gl2.h>
#include <GLES2/gl2ext.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include <poll.h>
#include <sys/un.h>
#include <stddef.h>
#include <sys/socket.h>
#include "../../../abi/hosted-display.h"
#include "frames.h"
#include "pattern.h"

struct native_handle_layout { int version, nfds, nints, data[]; };
static const struct native_handle_layout *(*handle)(const AHardwareBuffer *);

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "AHB fail line %d %s errno=%d\n", \
	__LINE__, #x, errno); exit(1); } } while (0)

static AHardwareBuffer *buffers[SLOTS];
static int pixel_fd[SLOTS];

/* A fourth band untouched by either Guest driver detects accidental clears. */
static void prepare(unsigned i)
{
	AHardwareBuffer_Desc cfg = {
		.width = WIDTH, .height = HEIGHT, .layers = 1, .format = 5, /* BGRA8888 */
		.usage = AHARDWAREBUFFER_USAGE_CPU_WRITE_OFTEN | AHARDWAREBUFFER_USAGE_CPU_READ_OFTEN |
			AHARDWAREBUFFER_USAGE_GPU_COLOR_OUTPUT | AHARDWAREBUFFER_USAGE_GPU_SAMPLED_IMAGE |
			AHARDWAREBUFFER_USAGE_COMPOSER_OVERLAY,
	};
	CHECK(!AHardwareBuffer_allocate(&cfg, &buffers[i]));
	AHardwareBuffer_describe(buffers[i], &cfg);
	const struct native_handle_layout *h = handle(buffers[i]);
	CHECK(h && h->nfds == 2 && cfg.stride * 4 == STRIDE && cfg.format == 5);
	struct stat st;
	CHECK(!fstat(h->data[0], &st) && st.st_size == BYTES);
	pixel_fd[i] = fcntl(h->data[0], F_DUPFD_CLOEXEC, 32);
	CHECK(pixel_fd[i] >= 0);
	printf("AHB slot=%u size=%lld pitch=%u ino=%llu\n", i, (long long)st.st_size,
	       cfg.stride * 4, (unsigned long long)st.st_ino);
	void *base;
	CHECK(!AHardwareBuffer_lock(buffers[i], AHARDWAREBUFFER_USAGE_CPU_WRITE_OFTEN, -1, NULL, &base));
	seed(i, base);
	CHECK(!AHardwareBuffer_unlock(buffers[i], NULL));
}

static void verify_cpu(unsigned i, unsigned bands)
{
	void *base;
	CHECK(!AHardwareBuffer_lock(buffers[i], AHARDWAREBUFFER_USAGE_CPU_READ_OFTEN, -1, NULL, &base));
	unsigned errors = mismatches(i, bands, base, 0);
	CHECK(!AHardwareBuffer_unlock(buffers[i], NULL));
	CHECK(!errors);
}

static void respond(int sock, struct hd_message msg, unsigned type, int fd)
{
	union { struct cmsghdr align; char bytes[CMSG_SPACE(sizeof(fd))]; } u = {0};
	struct iovec iov = { &msg, sizeof(msg) };
	struct msghdr h = { .msg_iov = &iov, .msg_iovlen = 1 };

	msg.type = type;
	if (fd >= 0) {
		msg.flags = HD_FENCE;
		h.msg_control = u.bytes;
		h.msg_controllen = sizeof(u.bytes);
		struct cmsghdr *c = CMSG_FIRSTHDR(&h);
		c->cmsg_level = SOL_SOCKET;
		c->cmsg_type = SCM_RIGHTS;
		c->cmsg_len = CMSG_LEN(sizeof(fd));
		memcpy(CMSG_DATA(c), &fd, sizeof(fd));
	}
	CHECK(sendmsg(sock, &h, MSG_NOSIGNAL) == sizeof(msg));
	if (fd >= 0)
		close(fd);
}

static int native_fence(EGLDisplay d)
{
	PFNEGLCREATESYNCKHRPROC create_sync = (void *)eglGetProcAddress("eglCreateSyncKHR");
	PFNEGLDESTROYSYNCKHRPROC destroy_sync = (void *)eglGetProcAddress("eglDestroySyncKHR");
	PFNEGLDUPNATIVEFENCEFDANDROIDPROC dup_fence = (void *)eglGetProcAddress("eglDupNativeFenceFDANDROID");

	CHECK(create_sync && destroy_sync && dup_fence);
	EGLSyncKHR output = create_sync(d, EGL_SYNC_NATIVE_FENCE_ANDROID, NULL);
	CHECK(output);
	glFlush();
	int fd = dup_fence(d, output);
	CHECK(fd >= 0 && destroy_sync(d, output));
	return fd;
}

/* Offscreen test oracle only. A normal display consumer passes the AHB
 * directly to Android without reading pixels back. */
static void verify_frame(GLuint fbo, unsigned n, unsigned char *pixels)
{
	unsigned char expected[4][4];
	for (unsigned i = 0; i < 4; i++)
		color(n, i, expected[i]);
	glBindFramebuffer(GL_FRAMEBUFFER, fbo);
	glReadPixels(0, 0, WIDTH, HEIGHT, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
	CHECK(glGetError() == GL_NO_ERROR);
	for (unsigned i = 0; i < WIDTH*HEIGHT; i++) {
		unsigned band = (i % WIDTH) / (WIDTH / 4);
		if (memcmp(pixels + i*4, expected[band], 4)) {
			fprintf(stderr, "AHB frame mismatch n=%u slot=%u x=%u y=%u rgba=%u,%u,%u,%u\n",
				n, sequence[n], i%WIDTH, i/WIDTH, pixels[i*4], pixels[i*4+1],
				pixels[i*4+2], pixels[i*4+3]);
			CHECK(0);
		}
	}
}

static void consume_window(int sock, EGLDisplay d, GLuint *targets)
{
	struct hd_message old = {0};
	unsigned seen = 0, changes = 0;
	for (unsigned n = 0; n <= SWAPS; n++) {
		struct hd_message msg;
		struct pollfd p = { .fd = sock, .events = POLLIN };
		CHECK(poll(&p, 1, 30000) == 1 && (p.revents & POLLIN));
		CHECK(recv(sock, &msg, sizeof(msg), MSG_TRUNC) == sizeof(msg));
		CHECK(msg.version == HD_VERSION && msg.type == HD_PRESENT && msg.serial == n+1);
		if (n < SWAPS) {
			unsigned i = (uint32_t)msg.token - 1;
			CHECK((msg.token >> 32) == 1 && i < POOL && msg.token != old.token);
			seen |= 1u << i;
			if (n && (uint32_t)old.token % POOL != i)
				changes++;
			glBindFramebuffer(GL_FRAMEBUFFER, targets[i]);
			for (unsigned band = 0; band < 4; band++) {
				unsigned char rgba[4], expected[4];
				window_color(n, band, expected);
				glReadPixels(band * WIDTH/4 + WIDTH/8, HEIGHT/2, 1, 1,
					     GL_RGBA, GL_UNSIGNED_BYTE, rgba);
				CHECK(glGetError() == GL_NO_ERROR && !memcmp(rgba, expected, 4));
			}
		} else {
			CHECK(!msg.token);
		}
		respond(sock, msg, HD_LATCH, -1);
		if (old.token)
			respond(sock, old, HD_RELEASE, native_fence(d));
		old = msg;
	}
	printf("AHB-WINDOW-PASS swaps=%u used=%u nonsequential=%u samples=%u\n",
	       SWAPS, __builtin_popcount(seen), changes, SWAPS * 4);
}

static void consume(int sock, EGLDisplay d, GLuint *targets, unsigned char *pixels)
{
	struct hd_message old = {0};
	for (unsigned n = 0; n <= FRAMES; n++) {
		struct hd_message msg;
		struct pollfd p = { .fd = sock, .events = POLLIN };
		CHECK(poll(&p, 1, 30000) == 1 && (p.revents & POLLIN));
		CHECK(recv(sock, &msg, sizeof(msg), 0) == sizeof(msg));
		CHECK(msg.version == HD_VERSION && msg.type == HD_PRESENT && msg.serial == n+1);
		if (n == FRAMES)
			CHECK(!msg.token);
		else {
			CHECK(msg.token == (1ULL << 32) + sequence[n] + 1);
			verify_frame(targets[sequence[n]], n, pixels);
		}
		if (!(n & 1))
			respond(sock, msg, HD_LATCH, -1);
		if (old.token) {
			/* An old release must not cause the first frame to be
			 * recycled while Android is still reading its pixels. */
			usleep(HOLD_MS*1000);
			verify_frame(targets[sequence[n-1]], n-1, pixels);
			respond(sock, old, HD_RELEASE, native_fence(d));
		}
		if (n & 1)
			respond(sock, msg, HD_LATCH, -1);
		old = msg;
	}
	printf("AHB-DISPLAY-PASS frames=%d held_ms=%d fences=%d checked=%d\n",
	       FRAMES, HOLD_MS, FRAMES, FRAMES * 2 * WIDTH * HEIGHT);
}

/* The Android GPU imports the retained AHB native handles directly. Both
 * readbacks are test oracles. Neither is a transport for Guest pixels. */
static void verify_egl(unsigned bands, int sock, int window)
{
	unsigned slots = sock >= 0 ? POOL : SLOTS;
	GLuint textures[SLOTS], targets[SLOTS];
	EGLImageKHR images[SLOTS];
	EGLDisplay d = eglGetDisplay(EGL_DEFAULT_DISPLAY);
	EGLint attrs[] = { EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE,
		EGL_OPENGL_ES2_BIT, EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_NONE };
	EGLint pb[] = { EGL_WIDTH, 8, EGL_HEIGHT, 8, EGL_NONE };
	EGLint ca[] = { EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE }, count;
	EGLConfig cfg;
	CHECK(d && eglInitialize(d, NULL, NULL) && eglBindAPI(EGL_OPENGL_ES_API));
	CHECK(eglChooseConfig(d, attrs, &cfg, 1, &count) && count);
	EGLSurface surface = eglCreatePbufferSurface(d, cfg, pb);
	EGLContext ctx = eglCreateContext(d, cfg, EGL_NO_CONTEXT, ca);
	CHECK(surface && ctx && eglMakeCurrent(d, surface, surface, ctx));
	const char *renderer = (const char *)glGetString(GL_RENDERER);
	CHECK(renderer && strstr(renderer, "Adreno"));
	printf("AHB Android renderer=%s\n", renderer);
	PFNEGLGETNATIVECLIENTBUFFERANDROIDPROC native = (void *)eglGetProcAddress("eglGetNativeClientBufferANDROID");
	PFNEGLCREATEIMAGEKHRPROC create = (void *)eglGetProcAddress("eglCreateImageKHR");
	PFNEGLDESTROYIMAGEKHRPROC destroy = (void *)eglGetProcAddress("eglDestroyImageKHR");
	PFNGLEGLIMAGETARGETTEXTURE2DOESPROC bind = (void *)eglGetProcAddress("glEGLImageTargetTexture2DOES");
	unsigned char *pixels = malloc(BYTES);
	CHECK(native && create && destroy && bind && pixels);
	for (unsigned i = 0; i < slots; i++) {
		EGLint properties[] = { EGL_IMAGE_PRESERVED_KHR, EGL_TRUE, EGL_NONE };
		EGLImageKHR img = create(d, EGL_NO_CONTEXT, EGL_NATIVE_BUFFER_ANDROID,
					 native(buffers[i]), properties);
		CHECK(img);
		GLuint texture, target;
		glGenTextures(1, &texture);
		glGenFramebuffers(1, &target);
		glBindTexture(GL_TEXTURE_2D, texture);
		bind(GL_TEXTURE_2D, img);
		glBindFramebuffer(GL_FRAMEBUFFER, target);
		glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texture, 0);
		CHECK(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE);
		images[i] = img;
		textures[i] = texture;
		targets[i] = target;
		if (sock < 0) {
			glReadPixels(0, 0, WIDTH, HEIGHT, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
			CHECK(glGetError() == GL_NO_ERROR && !mismatches(i, bands, pixels, 1));
		}
	}
	if (window)
		consume_window(sock, d, targets);
	else if (sock >= 0)
		consume(sock, d, targets, pixels);
	glDeleteFramebuffers(slots, targets);
	glDeleteTextures(slots, textures);
	for (unsigned i = 0; i < slots; i++)
		CHECK(destroy(d, images[i]));
	free(pixels);
	eglMakeCurrent(d, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
	eglDestroySurface(d, surface);
	eglDestroyContext(d, ctx);
	eglTerminate(d);
	if (sock < 0)
		printf("AHB-EGL-PASS slots=%d checked=%d\n", SLOTS, SLOTS * WIDTH * HEIGHT);
}

/* Read only this foreground child's console. No stale marker in a log
 * file can trigger a reset of the next VM. Keep draining the pipe even
 * if the reset fails so the child can release its GPU session. */
static int reset_once(int fd)
{
	FILE *console = fdopen(fd, "r");
	char line[512];
	int windows = 0, reset_ok = 0;

	CHECK(console);
	while (fgets(line, sizeof(line), console)) {
		fputs(line, stdout);
		if (strcmp(line, "HBUF-RESET-WINDOW\r\n") && strcmp(line, "HBUF-RESET-WINDOW\n"))
			continue;
		if (++windows != 1)
			continue;
		pid_t pid = fork();
		if (!pid) {
			execl("./hosted", "hosted", "reset", (char *)NULL);
			_exit(127);
		}
		int status;
		reset_ok = pid > 0 && waitpid(pid, &status, 0) == pid &&
			WIFEXITED(status) && !WEXITSTATUS(status);
	}
	int ok = !ferror(console) && windows == 2 && reset_ok;
	fclose(console);
	return ok;
}

/* The handles travel from the allocator to the Android consumer, before
 * handing the other endpoint to the VMM. The VMM only sees the HELLO. */
static pid_t start_surface(int *sock, int live)
{
	char library[PATH_MAX], dex[PATH_MAX], fd[16];
	CHECK(realpath("./libhosted_surface.so", library) && realpath("./HostedSurface.dex", dex));
	snprintf(fd, sizeof(fd), "%d", sock[0]);
	for (unsigned i = 0; i < POOL; i++)
		CHECK(!AHardwareBuffer_sendHandleToUnixSocket(buffers[i], sock[1]));
	pid_t pid = fork();
	CHECK(pid >= 0);
	if (!pid) {
		if (fcntl(sock[0], F_SETFD, 0) || setenv("CLASSPATH", dex, 1) ||
		    (live ? setenv("HOSTED_LIVE", "1", 1) : unsetenv("HOSTED_LIVE")))
			_exit(126);
		execl("/system/bin/app_process", "app_process", "/system/bin", "HostedSurface",
		      library, fd, (char *)NULL);
		_exit(127);
	}
	close(sock[0]);
	return pid;
}

int main(int argc, char **argv)
{
	setbuf(stdout, NULL);
	int app = argc == 3 && !strcmp(argv[1], "app");
	CHECK(app || argc == 2);
	/* This vendor handle layout is only used for the Adreno fixture. */
	handle = (void *)dlsym(RTLD_DEFAULT, "AHardwareBuffer_getNativeHandle");
	CHECK(handle);
	int probe = !strcmp(argv[1], "probe"), reset = !strcmp(argv[1], "reset");
	int live = !strcmp(argv[1], "live");
	int surface = live || !strcmp(argv[1], "surface");
	int window = !strcmp(argv[1], "window");
	int display = app || window || surface || !strcmp(argv[1], "display");
	pid_t consumer = -1;
	unsigned slots = display ? POOL : SLOTS;
	int sock[2] = {-1, -1};
	int out[2] = {-1, -1};
	CHECK(probe || reset || display || !strcmp(argv[1], "run"));
	if (reset)
		CHECK(!pipe2(out, O_CLOEXEC));
	char *args[32] = {"./hosted", "--gpu", "kgsl"};
	char names[SLOTS][16], connection[16];
	int n = 3;
	for (unsigned i = 0; i < slots; i++) {
		prepare(i);
		snprintf(names[i], sizeof(names[i]), "%d", pixel_fd[i]);
		args[n++] = "--dmabuf-fd";
		args[n++] = names[i];
	}
	if (display) {
		if (app) {
			char *end;
			unsigned long uid = strtoul(argv[2], &end, 10);
			CHECK(!*end && uid >= 10000 && uid < UINT32_MAX);
			struct sockaddr_un addr = { .sun_family = AF_UNIX, .sun_path = "\0hosted.vdrm.view" };
			sock[1] = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);
			CHECK(sock[1] >= 0 && !connect(sock[1], (void *)&addr,
				offsetof(struct sockaddr_un, sun_path) + sizeof("hosted.vdrm.view")));
			struct ucred peer;
			socklen_t len = sizeof(peer);
			CHECK(!getsockopt(sock[1], SOL_SOCKET, SO_PEERCRED, &peer, &len) && peer.uid == uid);
			for (unsigned i = 0; i < slots; i++)
				CHECK(!AHardwareBuffer_sendHandleToUnixSocket(buffers[i], sock[1]));
			struct pollfd p = { .fd = sock[1], .events = POLLIN };
			struct hd_message m;
			CHECK(poll(&p, 1, 3000) == 1 &&
			      recv(sock[1], &m, sizeof(m), MSG_PEEK | MSG_TRUNC) == sizeof(m) &&
			      m.type == HD_HELLO);
		} else {
			CHECK(!socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, sock));
			struct hd_message hello = { .version = HD_VERSION, .type = HD_HELLO,
				.width = WIDTH, .height = HEIGHT, .pitch = STRIDE, .count = slots };
			CHECK(send(sock[0], &hello, sizeof(hello), MSG_NOSIGNAL) == sizeof(hello));
		}
		snprintf(connection, sizeof(connection), "%d", sock[1]);
		args[n++] = "--display-fd";
		args[n++] = connection;
		/* The Hosted primary is sufficient for the display fixtures. */
		args[n++] = "--append";
		args[n++] = window ? "vkms.create_default_dev=0 hbuf.window=1" :
				     "vkms.create_default_dev=0";
		if (surface)
			consumer = start_surface(sock, live);
	}
	if (probe) {
		/* Validate real inherited fds, then require rejection of a
		 * detached launch. The dummy device independently prevents RUN. */
		args[n++] = "--device";
		args[n++] = "/dev/null";
		args[n++] = "start-loaded";
	} else {
		char *run[] = {"run", "--firmware", "input", "--disk", "../rootfs.squashfs",
			"--initrd", "none", "--memory", "1024", "--cpus", "8"};
		for (unsigned j = 0; j < sizeof(run)/sizeof(*run); j++)
			args[n++] = run[j];
	}
	CHECK(n < (int)(sizeof(args)/sizeof(*args)));
	pid_t pid = fork();
	CHECK(pid >= 0);
	if (!pid) {
		if (display && fcntl(sock[1], F_SETFD, 0))
			_exit(126);
		if (reset && dup2(out[1], STDOUT_FILENO) < 0)
			_exit(126);
		for (unsigned i = 0; i < slots; i++)
			if (fcntl(pixel_fd[i], F_SETFD, 0))
				_exit(126);
		execv(args[0], args);
		_exit(127);
	}
	for (unsigned i = 0; i < slots; i++)
		close(pixel_fd[i]);
	int ok = 1;
	if (display) {
		close(sock[1]);
		if (!surface && !app)
			verify_egl(0, sock[0], window);
	}
	if (reset) {
		close(out[1]);
		ok = reset_once(out[0]);
	}
	int status;
	CHECK(waitpid(pid, &status, 0) == pid && WIFEXITED(status) && WEXITSTATUS(status) == (probe ? EXIT_FAILURE : 0));
	CHECK(ok);
	if (surface) {
		CHECK(waitpid(consumer, &status, 0) == consumer && WIFEXITED(status) && !WEXITSTATUS(status));
		puts(live ? "AHB-LIVE-PASS" : "AHB-SURFACE-PASS frames=12 slots=3");
	} else if (app) {
		puts("AHB-APP-PASS");
	} else if (display) {
		close(sock[0]);
	} else
		verify_egl(probe ? 0 : 7, -1, 0);
	for (unsigned i = 0; i < slots; i++) {
		if (!display)
			verify_cpu(i, probe ? 0 : 7);
		AHardwareBuffer_release(buffers[i]);
	}
	if (!display)
		printf("AHB-%s-PASS slots=%d checked=%d\n", probe ? "PROBE" : "CROSS-KERNEL",
	       SLOTS, SLOTS * WIDTH * HEIGHT);
	return 0;
}
