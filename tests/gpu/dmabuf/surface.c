// SPDX-License-Identifier: GPL-2.0-only
/* Temporary, non-interactive 320x180 SurfaceControl. No window manager,
 * input, CPU mapping, GL, screen capture or installation on the device. */
#include <android/surface_control_jni.h>
#include <errno.h>
#include <stdlib.h>
#include <poll.h>
#include <stdio.h>
#include <sys/socket.h>
#include <unistd.h>
#include "../../../vmm/android/surface.h"
#include "frames.h"

JNIEXPORT jint JNICALL Java_HostedSurface_consume(JNIEnv *env, jclass cls, jobject obj, jint fd)
{
	(void)cls;
	ASurfaceControl *parent = ASurfaceControl_fromJava(env, obj);
	ASurfaceControl *layer = NULL;
	AHardwareBuffer *pool[POOL] = {0};
	unsigned long long n = 0;
	int live = getenv("HOSTED_LIVE") != NULL;
	if (!parent) {
		close(fd);
		return 1;
	}
	int result = 1;

	for (unsigned i = 0; i < POOL; i++) {
		if (AHardwareBuffer_recvHandleFromUnixSocket(fd, &pool[i]))
			goto out;
		AHardwareBuffer_Desc cfg;
		AHardwareBuffer_describe(pool[i], &cfg);
		if (cfg.width != 1280 || cfg.height != 720 || cfg.stride != 1280 || cfg.format != 5)
			goto out;
	}
	for (;;) {
		struct hd_message msg;
		struct pollfd p = { .fd = fd, .events = POLLIN };
		int rc = poll(&p, 1, live && n ? -1 : 30000);
		if (rc < 0 && errno == EINTR)
			continue;
		if (rc != 1)
			goto out;
		ssize_t size = recv(fd, &msg, sizeof(msg), MSG_TRUNC);
		if (size < 0 && errno == EINTR)
			continue;
		if (!size && (live ? n > 0 : n == FRAMES + 1) && !layer)
			break;
		if (size != sizeof(msg) || msg.serial != n + 1)
			goto out;
		if (!live && (n > FRAMES ||
		    msg.token != (n == FRAMES ? 0 : (1ULL << 32) + sequence[n] + 1)))
			goto out;
		if (!n) {
			ASurfaceTransaction *t = ASurfaceTransaction_create();
			ASurfaceTransaction_setPosition(t, parent, 16, 128);
			ASurfaceTransaction_setScale(t, parent, 0.25f, 0.25f);
			ASurfaceTransaction_setZOrder(t, parent, 1000000);
			ASurfaceTransaction_setVisibility(t, parent, ASURFACE_TRANSACTION_VISIBILITY_SHOW);
			ASurfaceTransaction_apply(t);
			ASurfaceTransaction_delete(t);
		} else if (!live) {
			/* Pace only the test so each of the 12 patterns is visible. */
			usleep(HOLD_MS * 1000);
		}
		if (hosted_present(fd, parent, &layer, pool, POOL, &msg))
			goto out;
		n++;
	}
	result = 0;
out:
	hosted_hide(&layer);
	ASurfaceTransaction *t = ASurfaceTransaction_create();
	ASurfaceTransaction_setVisibility(t, parent, ASURFACE_TRANSACTION_VISIBILITY_HIDE);
	ASurfaceTransaction_apply(t);
	ASurfaceTransaction_delete(t);
	ASurfaceControl_release(parent);
	for (unsigned i = 0; i < POOL; i++)
		if (pool[i])
			AHardwareBuffer_release(pool[i]);
	close(fd);
	fprintf(stderr, "SurfaceFlinger %s transactions=%llu\n", result ? "FAIL" : "PASS", n);
	return result;
}
