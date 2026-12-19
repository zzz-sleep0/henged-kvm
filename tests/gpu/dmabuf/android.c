// SPDX-License-Identifier: GPL-2.0-only
/* Device-specific test allocator and verifier for a linear Qualcomm BGRA
 * layout. Keep the complete native handle in Android. Only pixel fds may
 * be inherited by the static VMM. No Surface or compositor is involved. */
#define _GNU_SOURCE
#include <android/hardware_buffer.h>
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include "pattern.h"

struct native_handle_layout { int version, nfds, nints, data[]; };
extern const struct native_handle_layout *AHardwareBuffer_getNativeHandle(const AHardwareBuffer *);

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "AHB fail line %d %s errno=%d\n", \
	__LINE__, #x, errno); exit(1); } } while (0)

static AHardwareBuffer *buffers[SLOTS];
static int pixel_fd[SLOTS];

/* A fourth band untouched by either Guest driver detects accidental clears. */
static void prepare(unsigned i)
{
	AHardwareBuffer_Desc cfg = {
		.width = SIDE, .height = SIDE, .layers = 1, .format = 5, /* BGRA8888 */
		.usage = AHARDWAREBUFFER_USAGE_CPU_WRITE_OFTEN | AHARDWAREBUFFER_USAGE_CPU_READ_OFTEN |
			AHARDWAREBUFFER_USAGE_GPU_COLOR_OUTPUT | AHARDWAREBUFFER_USAGE_GPU_SAMPLED_IMAGE |
			AHARDWAREBUFFER_USAGE_COMPOSER_OVERLAY,
	};
	CHECK(!AHardwareBuffer_allocate(&cfg, &buffers[i]));
	AHardwareBuffer_describe(buffers[i], &cfg);
	const struct native_handle_layout *h = AHardwareBuffer_getNativeHandle(buffers[i]);
	CHECK(h && h->nfds == 2 && cfg.stride * 4 == STRIDE && cfg.format == 5);
	struct stat st;
	CHECK(!fstat(h->data[0], &st) && st.st_size == BYTES);
	pixel_fd[i] = fcntl(h->data[0], F_DUPFD_CLOEXEC, 32);
	CHECK(pixel_fd[i] >= 0);
	printf("AHB slot=%u size=%lld pitch=%u ino=%llu\n", i, (long long)st.st_size,
	       cfg.stride * 4, (unsigned long long)st.st_ino);
	void *base;
	CHECK(!AHardwareBuffer_lock(buffers[i], AHARDWAREBUFFER_USAGE_CPU_WRITE_OFTEN, -1, NULL, &base));
	unsigned char *p = base;
	for (unsigned n = 0; n < SIDE * SIDE; n++, p += 4) {
		p[0] = 207;
		p[1] = 140 + i;
		p[2] = 7;
		p[3] = 255;
	}
	CHECK(!AHardwareBuffer_unlock(buffers[i], NULL));
}

static void verify(unsigned i, unsigned passes)
{
	void *base;
	CHECK(!AHardwareBuffer_lock(buffers[i], AHARDWAREBUFFER_USAGE_CPU_READ_OFTEN, -1, NULL, &base));
	const unsigned char *p = base;
	unsigned errors = 0;
	for (unsigned n = 0; n < SIDE * SIDE; n++, p += 4) {
		unsigned band = (n % SIDE) / (SIDE / 4);
		unsigned r = 7, g = 140 + i, b = 207;
		if (band < passes) {
			unsigned j = 0;
			while (j < SLOTS && order[band][j] != i)
				j++;
			CHECK(j < SLOTS);
			r = 32 + j;
			g = 80 + i;
			b = 112 + band;
		}
		if (p[0] != b || p[1] != g || p[2] != r || p[3] != 255) {
			if (!errors)
				fprintf(stderr, "AHB mismatch slot=%u x=%u y=%u BGRA=%u,%u,%u,%u expected=%u,%u,%u,255\n",
					i, n % SIDE, n / SIDE, p[0], p[1], p[2], p[3], b, g, r);
			errors++;
		}
	}
	CHECK(!AHardwareBuffer_unlock(buffers[i], NULL));
	CHECK(!errors);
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

int main(int argc, char **argv)
{
	setbuf(stdout, NULL);
	CHECK(argc == 2);
	int probe = !strcmp(argv[1], "probe"), reset = !strcmp(argv[1], "reset");
	int out[2] = {-1, -1};
	CHECK(probe || reset || !strcmp(argv[1], "run"));
	if (reset)
		CHECK(!pipe2(out, O_CLOEXEC));
	char *args[32] = {"./hosted", "--gpu", "kgsl"};
	char names[SLOTS][16];
	int n = 3;
	for (unsigned i = 0; i < SLOTS; i++) {
		prepare(i);
		snprintf(names[i], sizeof(names[i]), "%d", pixel_fd[i]);
		args[n++] = "--dmabuf-fd";
		args[n++] = names[i];
	}
	if (probe) {
		args[n++] = "--help";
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
		if (reset && dup2(out[1], STDOUT_FILENO) < 0)
			_exit(126);
		for (unsigned i = 0; i < SLOTS; i++)
			if (fcntl(pixel_fd[i], F_SETFD, 0))
				_exit(126);
		execv(args[0], args);
		_exit(127);
	}
	for (unsigned i = 0; i < SLOTS; i++)
		close(pixel_fd[i]);
	int ok = 1;
	if (reset) {
		close(out[1]);
		ok = reset_once(out[0]);
	}
	int status;
	CHECK(waitpid(pid, &status, 0) == pid && WIFEXITED(status) && WEXITSTATUS(status) == 0);
	CHECK(ok);
	for (unsigned i = 0; i < SLOTS; i++) {
		verify(i, probe ? 0 : 3);
		AHardwareBuffer_release(buffers[i]);
	}
	printf("AHB-%s-PASS slots=%d checked=%d\n", probe ? "PROBE" : "CROSS-KERNEL",
	       SLOTS, SLOTS * SIDE * SIDE);
	return 0;
}
