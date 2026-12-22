// SPDX-License-Identifier: GPL-2.0-only
/* One VMM-owned process receives KO-backed buffers. Only the parent
 * layer changes on viewer attach/detach. Android callbacks outlive it. */
#define _GNU_SOURCE
#include "surface.h"
#include "../../abi/hosted-gpu.h"
#include <android/surface_control_jni.h>
#include <errno.h>
#include <stdbool.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/eventfd.h>
#include <sys/socket.h>
#include <unistd.h>

struct view {
	int client;
	pthread_mutex_t lock;
	ASurfaceControl *parent, *layer;
	AHardwareBuffer **pool;
	struct hd_message front;
};
static struct view display = { .client = -1, .lock = PTHREAD_MUTEX_INITIALIZER };

static void attach(struct view *v)
{
	if (!v->parent || !v->front.token)
		return;
	if (!v->layer) {
		/* The VMM already knows the headless latch. Only the real release
		 * callback is needed when this frame is replaced. */
		if (hosted_replay(v->client, v->parent, &v->layer, v->pool, 3, &v->front))
			shutdown(v->client, SHUT_RDWR);
		return;
	}
	ASurfaceTransaction *t = ASurfaceTransaction_create();
	ASurfaceTransaction_reparent(t, v->layer, v->parent);
	ASurfaceTransaction_setVisibility(t, v->layer, ASURFACE_TRANSACTION_VISIBILITY_SHOW);
	ASurfaceTransaction_apply(t);
	ASurfaceTransaction_delete(t);
}

static void detach(struct view *v)
{
	if (!v->layer)
		return;
	ASurfaceTransaction *t = ASurfaceTransaction_create();
	ASurfaceTransaction_setVisibility(t, v->layer, ASURFACE_TRANSACTION_VISIBILITY_HIDE);
	ASurfaceTransaction_reparent(t, v->layer, NULL);
	ASurfaceTransaction_apply(t);
	ASurfaceTransaction_delete(t);
}

static int ack(int fd, struct hd_message msg, unsigned type)
{
	msg.type = type;
	ssize_t n;
	do {
		n = send(fd, &msg, sizeof(msg), MSG_NOSIGNAL | MSG_DONTWAIT);
	} while (n < 0 && errno == EINTR);
	return n == sizeof(msg) ? 0 : -1;
}

static int flip(struct view *v, struct hd_message m)
{
	bool replay = m.type == HD_REPLAY;
	if (replay) {
		if (!m.token || v->front.serial)
			return -1;
		m.type = HD_PRESENT;
	}
	if (m.type != HD_PRESENT || m.version != HD_VERSION || m.flags || m.reserved ||
	    m.width || m.height || m.pitch || m.count ||
	    (m.token && (!(m.token >> 32) || (uint32_t)m.token - 1 >= 3)))
		return -1;
	bool visible = v->parent;
	/* A real layer always owns its own release callback, even after
	 * detachment. Only a frame never submitted to Android can retire here. */
	if (v->front.token && !v->layer && ack(v->client, v->front, HD_RELEASE))
		return -1;
	v->front = m;
	if (replay)
		return visible ? hosted_replay(v->client, v->parent, &v->layer, v->pool, 3, &m) : 0;
	if (visible && (m.token || v->layer))
		return hosted_present(v->client, v->parent, &v->layer, v->pool, 3, &m);
	hosted_hide(&v->layer);
	return ack(v->client, m, HD_LATCH);
}

JNIEXPORT jint JNICALL Java_org_hosted_linux_Broker_stream(JNIEnv *env, jclass cls, jint fd,
							  jint refresh)
{
	struct view *v = &display;
	int result = 1;
	AHardwareBuffer *pool[3] = {0};

	uint64_t serial = 0;
	for (int i = 0; i < 3; i++) {
		if (AHardwareBuffer_recvHandleFromUnixSocket(fd, &pool[i]))
			goto done;
		AHardwareBuffer_Desc a;
		AHardwareBuffer_describe(pool[i], &a);
		if (a.width != 1280 || a.height != 720 || a.stride != 1280 ||
		    a.layers != 1 || a.format != 5)
			goto done;
	}
	struct hd_message hello = { .version = HD_VERSION, .type = HD_HELLO,
		.width = 1280, .height = 720, .pitch = 5120, .count = 3 };
	if (refresh >= (int)HGPU_MIN_REFRESH_HZ && refresh <= (int)HGPU_MAX_REFRESH_HZ)
		hello.refresh_hz = refresh;
	if (send(fd, &hello, sizeof(hello), MSG_NOSIGNAL) != sizeof(hello))
		goto done;
	pthread_mutex_lock(&v->lock);
	v->client = fd;
	v->pool = pool;
	pthread_mutex_unlock(&v->lock);
	for (;;) {
		struct hd_message m;
		ssize_t n = recv(fd, &m, sizeof(m), MSG_TRUNC);
		if (n < 0 && errno == EINTR)
			continue;
		if (!n) {
			result = 0;
			break;
		}
		if (n != sizeof(m) || !m.serial || (serial && m.serial != serial + 1))
			break;
		pthread_mutex_lock(&v->lock);
		serial = m.serial;
		int rc = flip(v, m);
		pthread_mutex_unlock(&v->lock);
		if (rc)
			break;
	}
done:
	pthread_mutex_lock(&v->lock);
	hosted_hide(&v->layer);
	hosted_hide(&v->parent);
	v->client = -1;
	v->front = (struct hd_message){0};
	v->pool = NULL;
	pthread_mutex_unlock(&v->lock);
	for (int i = 0; i < 3; i++)
		if (pool[i])
			AHardwareBuffer_release(pool[i]);
	close(fd);
	return result;
}

JNIEXPORT void JNICALL Java_org_hosted_linux_Broker_window(JNIEnv *env, jclass cls, jobject root,
							  jint width, jint height, jint viewer_fd)
{
	struct view *v = &display;
	ASurfaceControl *next = NULL;
	if (root && width > 0 && height > 0) {
		ASurfaceControl *parent = ASurfaceControl_fromJava(env, root);
		if (parent) {
			next = ASurfaceControl_create(parent, "Hosted view");
			ASurfaceControl_release(parent);
		}
	}
	pthread_mutex_lock(&v->lock);
	/* Serialize edges with the parent swap. A resize, replay or second
	 * detach does not change visibility. The counter starts at zero. */
	if (viewer_fd >= 0 && !!v->parent != !!next) {
		int rc;
		do {
			rc = eventfd_write(viewer_fd, 1);
		} while (rc && errno == EINTR);
		if (rc)
			perror("viewer visibility");
	}
	detach(v);
	hosted_hide(&v->parent);
	v->parent = next;
	fprintf(stderr, "viewer: %s serial=%llu size=%dx%d\n", next ? "attach" : "detach",
		(unsigned long long)v->front.serial, width, height);
	if (next) {
		float scale = width / 1280.f;
		if (scale > height / 720.f)
			scale = height / 720.f;
		ASurfaceTransaction *t = ASurfaceTransaction_create();
		ASurfaceTransaction_setScale(t, next, scale, scale);
		ASurfaceTransaction_setPosition(t, next, (width - 1280 * scale)/2,
						 (height - 720 * scale)/2);
		ASurfaceTransaction_setVisibility(t, next, ASURFACE_TRANSACTION_VISIBILITY_SHOW);
		ASurfaceTransaction_apply(t);
		ASurfaceTransaction_delete(t);
		attach(v);
	}
	pthread_mutex_unlock(&v->lock);
}

JNIEXPORT void JNICALL Java_org_hosted_linux_Broker_input(JNIEnv *env, jclass cls,
							 jint type, jint a, jint b)
{
	struct view *v = &display;
	struct hd_message m = { .version = HD_VERSION, .type = HD_INPUT,
		.width = type, .height = a, .pitch = b };
	pthread_mutex_lock(&v->lock);
	if (v->client >= 0)
		send(v->client, &m, sizeof(m), MSG_DONTWAIT | MSG_NOSIGNAL);
	pthread_mutex_unlock(&v->lock);
}
