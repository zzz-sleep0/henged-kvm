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
static jmethodID window, pause_view;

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
#define INPUT(name) jint JNI(name)(JNIEnv *env, jclass cls, ...) { return -ENODEV; }
INPUT(SendTouch)
INPUT(SendKey)
INPUT(SendBtn)
INPUT(SendMotion)
INPUT(SendScroll)
