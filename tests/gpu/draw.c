// SPDX-License-Identifier: GPL-2.0-only
/* Render without X11 or a compositor. Verify both sides of a rasterized
 * triangle, excluding only the exact diagonal where edge rules apply. */
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl3.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define CHECK(cond) do { if (!(cond)) { fprintf(stderr, "%s failed at %d (EGL %x GL %x)\n", \
	#cond, __LINE__, eglGetError(), glGetError()); exit(1); } } while (0)
enum { SIDE = 256 };
static unsigned char pixels[SIDE][SIDE][4];

static GLuint shader(GLenum type, const char *code)
{
	GLuint id = glCreateShader(type);
	GLint compiled;
	glShaderSource(id, 1, &code, NULL);
	glCompileShader(id);
	glGetShaderiv(id, GL_COMPILE_STATUS, &compiled);
	if (!compiled) {
		char log[512];
		glGetShaderInfoLog(id, sizeof(log), NULL, log);
		fprintf(stderr, "%s\n", log);
		exit(1);
	}
	return id;
}

int main(void)
{
	setbuf(stdout, NULL);
	EGLDisplay display = eglGetPlatformDisplay(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, NULL);
	EGLConfig cfg;
	EGLint n, attrs[] = {
		EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT,
		EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8, EGL_NONE
	};
	EGLint pbuf[] = { EGL_WIDTH, SIDE, EGL_HEIGHT, SIDE, EGL_NONE };
	EGLint ctx[] = { EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE };
	CHECK(display != EGL_NO_DISPLAY && eglInitialize(display, NULL, NULL));
	CHECK(eglBindAPI(EGL_OPENGL_ES_API));
	CHECK(eglChooseConfig(display, attrs, &cfg, 1, &n) && n);
	EGLSurface surface = eglCreatePbufferSurface(display, cfg, pbuf);
	EGLContext context = eglCreateContext(display, cfg, EGL_NO_CONTEXT, ctx);
	CHECK(surface != EGL_NO_SURFACE && context != EGL_NO_CONTEXT);
	CHECK(eglMakeCurrent(display, surface, surface, context));
	const char *renderer = (const char *)glGetString(GL_RENDERER);
	printf("GLES: %s / %s\n", renderer, glGetString(GL_VERSION));
	CHECK(renderer && (strstr(renderer, "Adreno") || strstr(renderer, "FD750")));
	GLuint vs = shader(GL_VERTEX_SHADER, "#version 300 es\n"
		"void main(){ gl_Position=vec4(gl_VertexID==1?1.0:-1.0,gl_VertexID==2?1.0:-1.0,0,1); }");
	GLuint fs = shader(GL_FRAGMENT_SHADER, "#version 300 es\n"
		"precision highp float; out vec4 c; void main(){c=vec4(1,0,0,1);}");
	GLuint prog = glCreateProgram();
	glAttachShader(prog, vs);
	glAttachShader(prog, fs);
	glLinkProgram(prog);
	GLint linked;
	glGetProgramiv(prog, GL_LINK_STATUS, &linked);
	CHECK(linked);
	glUseProgram(prog);
	glViewport(0, 0, SIDE, SIDE);
	glClearColor(0, 0, 1, 1);
	glClear(GL_COLOR_BUFFER_BIT);
	glDrawArrays(GL_TRIANGLES, 0, 3);
	glReadPixels(0, 0, SIDE, SIDE, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
	CHECK(glGetError() == GL_NO_ERROR);
	unsigned verified = 0;
	for (unsigned y = 0; y < SIDE; y++) {
		for (unsigned x = 0; x < SIDE; x++) {
			const unsigned char *p = pixels[y][x];
			if (x + y == SIDE - 1)
				continue;
			int red = x + y < SIDE - 1;
			CHECK(p[0] == (red ? 255 : 0) && !p[1] && p[2] == (red ? 0 : 255) && p[3] == 255);
			verified++;
		}
	}
	glDeleteProgram(prog);
	glDeleteShader(vs);
	glDeleteShader(fs);
	eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
	eglDestroyContext(display, context);
	eglDestroySurface(display, surface);
	eglTerminate(display);
	printf("GLES-DRAW-PASS pixels=%u\n", verified);
	return 0;
}
