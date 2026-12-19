// SPDX-License-Identifier: GPL-2.0-only
#include <jni.h>
#include <stdbool.h>
#include <errno.h>
#include <stdlib.h>

__asm__(".pushsection .rodata\n"
        ".balign 8\n"
        "viewer_start:\n"
        ".incbin \"" VIEWER_DEX "\"\n"
        "viewer_end:\n"
        ".popsection\n");
extern const unsigned char viewer_start[], viewer_end[];

static jclass viewer;
static jmethodID window, pause_view, send_event;

static bool load_viewer(JNIEnv *env, jclass cls)
{
	jclass jclass_class = (*env)->FindClass(env, "java/lang/Class");
	jclass dex = (*env)->FindClass(env, "dalvik/system/InMemoryDexClassLoader");
	if (!jclass_class || !dex)
		return false;
	jmethodID get_loader = (*env)->GetMethodID(env, jclass_class, "getClassLoader", "()Ljava/lang/ClassLoader;");
	jmethodID init = (*env)->GetMethodID(env, dex, "<init>", "(Ljava/nio/ByteBuffer;Ljava/lang/ClassLoader;)V");
	jmethodID load = (*env)->GetMethodID(env, dex, "loadClass", "(Ljava/lang/String;)Ljava/lang/Class;");
	if (!get_loader || !init || !load)
		return false;
	jobject parent = (*env)->CallObjectMethod(env, cls, get_loader);
	if (!parent)
		return false;
	jobject bytes = (*env)->NewDirectByteBuffer(env, (void *)viewer_start, viewer_end - viewer_start);
	if (!bytes)
		return false;
	jobject loader = (*env)->NewObject(env, dex, init, bytes, parent);
	if (!loader)
		return false;
	jstring name = (*env)->NewStringUTF(env, "org.hosted.linux.Viewer");
	if (!name)
		return false;
	jclass c = (*env)->CallObjectMethod(env, loader, load, name);
	if (!c)
		return false;
	window = (*env)->GetStaticMethodID(env, c, "window", "(JLandroid/view/Surface;Z)V");
	if (!window)
		return false;
	pause_view = (*env)->GetStaticMethodID(env, c, "pause", "(JZ)V");
	if (!pause_view)
		return false;
	send_event = (*env)->GetStaticMethodID(env, c, "send", "(IIII)I");
	if (!send_event)
		return false;
	viewer = (*env)->NewGlobalRef(env, c);
	return viewer != NULL;
}

#define JNI(name) JNIEXPORT JNICALL Java_com_vdrm_consumer_Native_native##name
jlong JNI(Create)(JNIEnv *env, jclass cls)
{
	if (!viewer && !load_viewer(env, cls))
		return 0;
	return (jlong)calloc(1, sizeof(bool));
}

void JNI(Start)(JNIEnv *env, jclass cls, jlong h, jobject surface)
{
	if (h && surface)
		(*env)->CallStaticVoidMethod(env, viewer, window, h, surface, *(bool *)h);
}

void JNI(Stop)(JNIEnv *env, jclass cls, jlong h)
{
	if (h)
		(*env)->CallStaticVoidMethod(env, viewer, window, h, NULL, JNI_FALSE);
}

void JNI(SetPaused)(JNIEnv *env, jclass cls, jlong h, jboolean paused)
{
	if (h) {
		*(bool *)h = paused;
		(*env)->CallStaticVoidMethod(env, viewer, pause_view, h, paused);
	}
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
static jint emit(JNIEnv *env, int type, int a, int b, int c)
{
	if (!viewer)
		return -ENODEV;
	return (*env)->CallStaticIntMethod(env, viewer, send_event, type, a, b, c);
}

jint JNI(SendKey)(JNIEnv *env, jclass cls, jint code, jboolean down)
{
	return emit(env, 1, code, down, 0);
}

jint JNI(SendMotion)(JNIEnv *env, jclass cls, jint x, jint y)
{
	return emit(env, 2, x, y, 0);
}

jint JNI(SendBtn)(JNIEnv *env, jclass cls, jint code, jboolean down)
{
	return emit(env, 3, code, down, 0);
}

jint JNI(SendScroll)(JNIEnv *env, jclass cls, jint axis, jint value)
{
	return emit(env, 4, axis, value, 0);
}

jint JNI(SendTouch)(JNIEnv *env, jclass cls, jint count, jintArray ids,
		    jfloatArray xs, jfloatArray ys, jfloatArray pressure)
{
	jint id[10];
	jfloat x[10], y[10];
	if (count < 0 || count > 10)
		return -EINVAL;
	if (count) {
		if (!ids || !xs || !ys || (*env)->GetArrayLength(env, ids) < count ||
		    (*env)->GetArrayLength(env, xs) < count || (*env)->GetArrayLength(env, ys) < count)
			return -EINVAL;
		(*env)->GetIntArrayRegion(env, ids, 0, count, id);
		(*env)->GetFloatArrayRegion(env, xs, 0, count, x);
		(*env)->GetFloatArrayRegion(env, ys, 0, count, y);
		for (int i = 0; i < count; i++) {
			union { jfloat f; jint bits; } a = {x[i]}, b = {y[i]};
			int rc = emit(env, 5, id[i], a.bits, b.bits);
			if (rc)
				return rc;
		}
	}
	return emit(env, 6, 0, 0, 0);
}
