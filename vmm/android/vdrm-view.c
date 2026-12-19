// SPDX-License-Identifier: GPL-2.0-only
/* Display-only replacement JNI for VDRM Consumer. Android API 36+. */
#define _GNU_SOURCE
#include "surface.h"
#include <android/native_window_jni.h>
#include <errno.h>
#include <stdbool.h>
#include <pthread.h>
#include <stddef.h>
#include <stdlib.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

/* One process-wide endpoint. Activity and Surface lifetimes are shorter
 * than a VM connection. Only the socket thread owns the imported handles. */
struct view {
	int listener, client;
	pthread_mutex_t lock;
	ASurfaceControl *parent, *layer;
	AHardwareBuffer **pool;
	struct hd_message front;
	void *owner;
	bool paused;
};
static struct view display = { .client = -1, .lock = PTHREAD_MUTEX_INITIALIZER };

static void attach(struct view *v)
{
	if (!v->parent || v->paused || !v->front.token)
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
	bool visible = v->parent && !v->paused;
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

static void stream(struct view *v, int fd)
{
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
	if (send(fd, &hello, sizeof(hello), MSG_NOSIGNAL) != sizeof(hello))
		goto done;
	pthread_mutex_lock(&v->lock);
	v->pool = pool;
	pthread_mutex_unlock(&v->lock);
	for (;;) {
		struct hd_message m;
		ssize_t n = recv(fd, &m, sizeof(m), MSG_TRUNC);
		if (n < 0 && errno == EINTR)
			continue;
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
	v->front = (struct hd_message){0};
	v->pool = NULL;
	pthread_mutex_unlock(&v->lock);
	for (int i = 0; i < 3; i++)
		if (pool[i])
			AHardwareBuffer_release(pool[i]);
}

static void *serve(void *arg)
{
	struct view *v = arg;
	for (;;) {
		int fd = accept4(v->listener, NULL, NULL, SOCK_CLOEXEC);
		if (fd < 0 && errno == EINTR)
			continue;
		if (fd < 0)
			break;
		struct ucred peer;
		socklen_t len = sizeof(peer);
		pthread_mutex_lock(&v->lock);
		v->client = fd;
		pthread_mutex_unlock(&v->lock);
		if (!getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &peer, &len) && !peer.uid)
			stream(v, fd);
		pthread_mutex_lock(&v->lock);
		v->client = -1;
		close(fd);
		pthread_mutex_unlock(&v->lock);
	}
	return NULL;
}

static void listen_once(void)
{
	struct view *v = &display;
	struct sockaddr_un addr = { .sun_family = AF_UNIX, .sun_path = "\0hosted.vdrm.view" };
	pthread_t thread;
	v->listener = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);
	if (v->listener < 0 || bind(v->listener, (void *)&addr,
	    offsetof(struct sockaddr_un, sun_path) + sizeof("hosted.vdrm.view")) ||
	    listen(v->listener, 1) || pthread_create(&thread, NULL, serve, v)) {
		if (v->listener >= 0)
			close(v->listener);
		v->listener = -1;
	} else {
		pthread_detach(thread);
	}
}

#define JNI(name) JNIEXPORT JNICALL Java_com_vdrm_consumer_Native_native##name
jlong JNI(Create)(JNIEnv *env, jclass cls)
{
	static pthread_once_t once = PTHREAD_ONCE_INIT;
	pthread_once(&once, listen_once);
	return (jlong)calloc(1, sizeof(bool));
}

void JNI(Start)(JNIEnv *env, jclass cls, jlong h, jobject surface)
{
	struct view *v = &display;
	if (!h || !surface)
		return;
	ANativeWindow *w = ANativeWindow_fromSurface(env, surface);
	if (!w)
		return;
	int width = ANativeWindow_getWidth(w), height = ANativeWindow_getHeight(w);
	ASurfaceControl *parent = ASurfaceControl_createFromWindow(w, "Hosted view");
	ANativeWindow_release(w);
	if (!parent)
		return;
	pthread_mutex_lock(&v->lock);
	hosted_hide(&v->parent);
	v->parent = parent;
	v->owner = (void *)h;
	v->paused = *(bool *)h;
	float scale = width / 1280.f;
	if (scale > height / 720.f)
		scale = height / 720.f;
	ASurfaceTransaction *t = ASurfaceTransaction_create();
	ASurfaceTransaction_setScale(t, v->parent, scale, scale);
	ASurfaceTransaction_setPosition(t, v->parent, (width - 1280 * scale)/2, (height - 720 * scale)/2);
	ASurfaceTransaction_setVisibility(t, v->parent, ASURFACE_TRANSACTION_VISIBILITY_SHOW);
	ASurfaceTransaction_apply(t);
	ASurfaceTransaction_delete(t);
	attach(v);
	pthread_mutex_unlock(&v->lock);
}

void JNI(Stop)(JNIEnv *env, jclass cls, jlong h)
{
	struct view *v = &display;
	pthread_mutex_lock(&v->lock);
	if (h && v->owner == (void *)h) {
		detach(v);
		hosted_hide(&v->parent);
		v->owner = NULL;
	}
	pthread_mutex_unlock(&v->lock);
}

void JNI(SetPaused)(JNIEnv *env, jclass cls, jlong h, jboolean paused)
{
	if (!h)
		return;
	struct view *v = &display;
	pthread_mutex_lock(&v->lock);
	*(bool *)h = paused;
	if (v->owner == (void *)h && v->paused != !!paused) {
		v->paused = paused;
		if (paused)
			detach(v);
		else
			attach(v);
	}
	pthread_mutex_unlock(&v->lock);
}

void JNI(Destroy)(JNIEnv *env, jclass cls, jlong h)
{
	Java_com_vdrm_consumer_Native_nativeStop(env, cls, h);
	free((void *)h);
}
jint JNI(GetMode)(JNIEnv *env, jclass cls) { return (1280 << 16) | 720; }
#define UNUSED(name) void JNI(name)(JNIEnv *env, jclass cls, ...)
UNUSED(SetReady) {}
UNUSED(StartAudio) {}
UNUSED(StopAudio) {}
UNUSED(SetInflight) {}
UNUSED(SetPll) {}
#define INPUT(name) jint JNI(name)(JNIEnv *env, jclass cls, ...) { return -ENODEV; }
INPUT(SendTouch)
INPUT(SendKey)
INPUT(SendBtn)
INPUT(SendMotion)
INPUT(SendScroll)
