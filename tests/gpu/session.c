// SPDX-License-Identifier: GPL-2.0-only
/* ARM64 Hosted live KGSL guest only. Never submits a raw command stream. */
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>

#include "../../abi/hosted-gpu.h"
#include "../../abi/kgsl-native.h"

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "failed: %s at %d (errno %d)\n", \
					    #x, __LINE__, errno); exit(1); } } while (0)
#define DEVICE "/dev/kgsl-3d0"

static void owner(int ready)
{
	int gpu = open(DEVICE, O_RDWR | O_CLOEXEC);
	CHECK(gpu >= 0);
	int fd = dup(gpu);
	CHECK(fd >= 0 && !close(gpu));
	struct hk_create ctx = { .flags = HK_NORMAL_CONTEXT };
	CHECK(!ioctl(fd, HK_CREATE, &ctx) && ctx.context);
	struct hk_alloc bad = { .size = HGPU_MAX_BO + 1 };
	CHECK(ioctl(fd, HK_ALLOC, &bad) < 0 && errno == EINVAL);
	struct hk_import unsupported = {};
	CHECK(ioctl(fd, HK_IMPORT, &unsupported) < 0 && errno == EOPNOTSUPP);

	/* More than two page-list nodes. Use one mapping for the lifetime of
	 * the file and check that a second one aliases it in the Guest. */
	struct hk_alloc a = { .size = 5U << 20 };
	CHECK(!ioctl(fd, HK_ALLOC, &a) && a.id && a.gpuaddr && a.mmapsize == a.size);
	CHECK((a.flags & (HK_COHERENT | HK_WRITEBACK)) == (HK_COHERENT | HK_WRITEBACK));
	const off_t offset = (off_t)a.id * HGPU_PAGE_SIZE;
	CHECK(mmap(NULL, a.size + HGPU_PAGE_SIZE, PROT_READ, MAP_SHARED, fd, offset) == MAP_FAILED);
	CHECK(mmap(NULL, a.size, PROT_READ | PROT_EXEC, MAP_SHARED, fd, offset) == MAP_FAILED);
	unsigned char *p = mmap(NULL, a.size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, offset);
	CHECK(p != MAP_FAILED);
	const unsigned char *alias = mmap(NULL, a.size, PROT_READ, MAP_SHARED, fd, offset);
	CHECK(alias != MAP_FAILED);
	for (size_t i = 0; i < a.size; i += HGPU_PAGE_SIZE)
		p[i] = (unsigned char)(1 + i / HGPU_PAGE_SIZE % 251);
	for (size_t i = 0; i < a.size; i += HGPU_PAGE_SIZE)
		CHECK(alias[i] == 1 + i / HGPU_PAGE_SIZE % 251);
	CHECK(!munmap((void *)alias, a.size));
	CHECK(!close(fd)); /* surviving VMA keeps the open file description */
	CHECK(write(ready, "Y", 1) == 1);
	alarm(12);
	for (;;)
		pause();
}

int main(void)
{
	int pipefd[2], status;
	char ok;
	setbuf(stdout, NULL);
	CHECK(!pipe(pipefd));
	pid_t child = fork();
	CHECK(child >= 0);
	if (!child) {
		close(pipefd[0]);
		owner(pipefd[1]);
	}
	close(pipefd[1]);
	CHECK(read(pipefd[0], &ok, 1) == 1 && ok == 'Y');
	close(pipefd[0]);
	CHECK(open(DEVICE, O_RDWR | O_CLOEXEC) < 0 && errno == EBUSY);
	puts("KGSL-OWNER-READY bytes=5242880");
	sleep(2);
	CHECK(!kill(child, SIGKILL));
	CHECK(waitpid(child, &status, 0) == child && WIFSIGNALED(status) && WTERMSIG(status) == SIGKILL);
	int fd = -1;
	for (int i = 0; i < 100; i++) {
		fd = open(DEVICE, O_RDWR | O_CLOEXEC);
		if (fd >= 0)
			break;
		CHECK(errno == EBUSY);
		usleep(10000);
	}
	CHECK(fd >= 0);
	struct hk_alloc a = { .size = 1 };
	CHECK(!ioctl(fd, HK_ALLOC, &a) && a.size == HGPU_PAGE_SIZE && a.id);
	struct hk_free release = { .id = a.id };
	CHECK(!ioctl(fd, HK_FREE, &release));
	CHECK(ioctl(fd, HK_FREE, &release) < 0 && errno == ENOENT);
	CHECK(!close(fd));
	puts("KGSL-SESSION-PASS");
	return 0;
}
