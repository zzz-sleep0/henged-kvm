// SPDX-License-Identifier: GPL-2.0-only
/* Run in a disposable Guest with gpu_model=1. Optional --hold leaves
 * sessions live for a host-initiated VM stop test. */
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/types.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include "../abi/hosted-abi.h"

int main(int argc, char **argv)
{
	const char *path = "/dev/hosted-gpu-model";
	int fd[HOSTED_MODEL_SESSIONS];
	char expected[HOSTED_MODEL_MAX], buf[HOSTED_MODEL_MAX];
	int shared;
	ssize_t n;

	for (unsigned i = 0; i < HOSTED_MODEL_SESSIONS; i++) {
		fd[i] = open(path, O_RDONLY);
		assert(fd[i] >= 0);
	}
	assert(open(path, O_RDONLY) == -1 && errno == EMFILE);
	n = read(fd[0], expected, sizeof(expected));
	assert(n > 1 && read(fd[0], buf, 1) == 0);
	shared = dup(fd[1]);
	assert(shared >= 0 && read(fd[1], buf, 1) == 1);
	assert(close(fd[1]) == 0);
	assert(open(path, O_RDONLY) == -1 && errno == EMFILE);
	assert(read(shared, buf + 1, sizeof(buf) - 1) == n - 1);
	assert(!memcmp(buf, expected, n));
	assert(close(shared) == 0);
	fd[1] = open(path, O_RDONLY);
	assert(fd[1] >= 0);
	for (unsigned i = 1; i < HOSTED_MODEL_SESSIONS; i++) {
		assert(read(fd[i], buf, sizeof(buf)) == n);
		assert(!memcmp(buf, expected, n));
	}
	printf("MODEL-SESSIONS-OK limit=%d dup=ok reuse=ok\n", HOSTED_MODEL_SESSIONS);
	fflush(stdout);
	if (argc == 2 && !strcmp(argv[1], "--hold"))
		sleep(90);
	for (unsigned i = 0; i < HOSTED_MODEL_SESSIONS; i++)
		assert(close(fd[i]) == 0);
	return 0;
}
