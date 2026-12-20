// SPDX-License-Identifier: GPL-2.0-only
/* Render without X11 or a compositor. Verify both sides of a rasterized
 * triangle, excluding only the exact diagonal where edge rules apply. */
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl3.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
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

int main(int argc, char **argv)
{
	setbuf(stdout, NULL);
	unsigned frames = 1;
	CHECK(argc == 1 || argc == 2);
	if (argc == 2) {
		char *end;
		unsigned long value = strtoul(argv[1], &end, 10);
		CHECK(!*end && value && value <= 256);
		frames = value;
	}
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
	CHECK(renderer && (strstr(renderer, "Adreno") ||
			   (!strncmp(renderer, "FD", 2) && renderer[2] >= '0' && renderer[2] <= '9')));
	if (getenv("GALLIUM_DRIVER") && !strcmp(getenv("GALLIUM_DRIVER"), "zink"))
		CHECK(strstr(renderer, "zink"));
	GLuint vs = shader(GL_VERTEX_SHADER, "#version 300 es\n"
		"void main(){ gl_Position=vec4(gl_VertexID==1?1.0:-1.0,gl_VertexID==2?1.0:-1.0,0,1); }");
	GLuint fs = shader(GL_FRAGMENT_SHADER, "#version 300 es\n"
		"precision highp float; uniform float green; out vec4 c; void main(){c=vec4(1,green,0,1);}");
	GLuint prog = glCreateProgram();
	glAttachShader(prog, vs);
	glAttachShader(prog, fs);
	glLinkProgram(prog);
	GLint linked;
	glGetProgramiv(prog, GL_LINK_STATUS, &linked);
	CHECK(linked);
	glUseProgram(prog);
	glViewport(0, 0, SIDE, SIDE);
	int green = glGetUniformLocation(prog, "green");
	CHECK(green >= 0);
	unsigned verified = 0;
	for (unsigned frame = 0; frame < frames; frame++) {
		/* Alternate the color to detect stale GPU writes or readback. */
		unsigned char g = (frame & 1) ? 255 : 0;
		glUniform1f(green, g ? 1.0f : 0.0f);
		glClearColor(0, 0, 1, 1);
		glClear(GL_COLOR_BUFFER_BIT);
		glDrawArrays(GL_TRIANGLES, 0, 3);
		memset(pixels, 0x5a, sizeof(pixels));
		glReadPixels(0, 0, SIDE, SIDE, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
		CHECK(glGetError() == GL_NO_ERROR);
		for (unsigned y = 0; y < SIDE; y++) {
			for (unsigned x = 0; x < SIDE; x++) {
				const unsigned char *p = pixels[y][x];
				if (x + y == SIDE - 1)
					continue;
				int inside = x + y < SIDE - 1;
				CHECK(p[0] == (inside ? 255 : 0) && p[1] == (inside ? g : 0) &&
				      p[2] == (inside ? 0 : 255) && p[3] == 255);
				verified++;
			}
		}
	}
	if (getenv("HGPU_BENCH")) {
		/* Time a burst without readback per frame. Include final retirement
		 * and verify the color after each burst, outside the timed window.
		 */
		enum { BATCH = 128 };
		for (unsigned sample = 0; sample < 6; sample++) {
			struct timespec a, b;
			CHECK(!clock_gettime(CLOCK_MONOTONIC, &a));
			for (unsigned i = 0; i < BATCH; i++) {
				glUniform1f(green, (sample + i) & 1);
				glClear(GL_COLOR_BUFFER_BIT);
				glDrawArrays(GL_TRIANGLES, 0, 3);
				glFlush();
			}
			glFinish();
			CHECK(!clock_gettime(CLOCK_MONOTONIC, &b));
			glReadPixels(0, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
			CHECK(glGetError() == GL_NO_ERROR && pixels[0][0][0] == 255 &&
			      pixels[0][0][1] == ((sample & 1) ? 0 : 255));
			long long ns = (b.tv_sec - a.tv_sec) * 1000000000LL + b.tv_nsec - a.tv_nsec;
			if (sample)
				printf("GLES-BURST frames=%u ns_per_frame=%lld\n", BATCH, ns / BATCH);
		}
	}
	glDeleteProgram(prog);
	glDeleteShader(vs);
	glDeleteShader(fs);
	eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
	eglDestroyContext(display, context);
	eglDestroySurface(display, surface);
	eglTerminate(display);
	printf("GLES-DRAW-PASS frames=%u pixels=%u\n", frames, verified);
	return 0;
}
