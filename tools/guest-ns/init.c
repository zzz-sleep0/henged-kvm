// SPDX-License-Identifier: GPL-2.0-only
/* Test init for the disposable Hosted Linux namespace disk. */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <net/if.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mount.h>
#include <sys/msg.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define CHECK(expr) do { if (!(expr)) { \
	printf("NS FAIL line=%d check=%s errno=%d\n", __LINE__, #expr, errno); \
	if (outer_init) for (;;) pause(); \
	_exit(1); \
} } while (0)

static int outer_init;
static const char *const names[] = {"user", "pid", "mnt", "uts", "ipc", "net", "time", "cgroup"};
#define COUNT (sizeof(names) / sizeof(names[0]))
static ino_t original[COUNT];
static char original_host[256];
static const key_t key = 0x4810;

static ino_t ns_id(const char *name)
{
	char path[64];
	struct stat st;

	snprintf(path, sizeof(path), "/proc/self/ns/%s", name);
	CHECK(stat(path, &st) == 0);
	return st.st_ino;
}

static void write_file(const char *path, const char *s)
{
	int fd = open(path, O_WRONLY);
	if (fd < 0)
		perror(path);
	CHECK(fd >= 0);
	CHECK(write(fd, s, strlen(s)) == (ssize_t)strlen(s));
	CHECK(!close(fd));
}

static void check_cgroup(const char *expected)
{
	char buf[128];
	FILE *fp = fopen("/proc/self/cgroup", "r");

	CHECK(fp && fgets(buf, sizeof(buf), fp));
	CHECK(!strcmp(buf, expected));
	fclose(fp);
}

static long now(void)
{
	struct timespec t;
	CHECK(syscall(SYS_clock_gettime, CLOCK_MONOTONIC, &t) == 0);
	return t.tv_sec;
}

static int loopback(int up)
{
	struct ifreq req = {.ifr_name = "lo"};
	int fd = socket(AF_INET, SOCK_DGRAM, 0);

	CHECK(fd >= 0);
	CHECK(!ioctl(fd, SIOCGIFFLAGS, &req));
	if (up) {
		req.ifr_flags |= IFF_UP;
		CHECK(!ioctl(fd, SIOCSIFFLAGS, &req));
		CHECK(!ioctl(fd, SIOCGIFFLAGS, &req));
	}
	close(fd);
	return !!(req.ifr_flags & IFF_UP);
}

static void nested(long start, int notify, int ack)
{
	char host[256], byte;
	pid_t child;
	int status;

	CHECK(getpid() == 1 && getppid() == 0);
	CHECK(!mount("proc", "/proc", "proc", 0, NULL));
	for (size_t i = 0; i < COUNT; i++) {
		ino_t id = ns_id(names[i]);
		printf("NS %s outer=%lu inner=%lu\n", names[i], original[i], id);
		CHECK(id != original[i]);
	}
	CHECK(getuid() == 0 && getgid() == 0);
	check_cgroup("0::/\n");
	CHECK(!sethostname("inner", 5));
	CHECK(!gethostname(host, sizeof(host)) && !strcmp(host, "inner"));
	CHECK(!mount("tmpfs", "/mnt", "tmpfs", MS_NOSUID | MS_NODEV, "size=1m"));
	int fd = open("/mnt/inside", O_WRONLY | O_CREAT, 0600);
	CHECK(fd >= 0);
	close(fd);
	CHECK(msgget(key, IPC_CREAT | IPC_EXCL | 0600) >= 0);
	CHECK(!loopback(0) && loopback(1));
	CHECK(now() >= start + 120);
	child = fork();
	CHECK(child >= 0);
	if (!child)
		_exit(42);
	CHECK(waitpid(child, &status, 0) == child && WIFEXITED(status) && WEXITSTATUS(status) == 42);
	printf("NS inner pid=1 child=%d reaped=42 uid=%d gid=%d lo=up time_delta=%ld\n",
	       child, getuid(), getgid(), now() - start);
	CHECK(write(notify, "Y", 1) == 1 && read(ack, &byte, 1) == 1);
	_exit(0);
}

static void sandbox(int notify, int ack)
{
	int status;
	pid_t child;
	long start;

	for (size_t i = 0; i < COUNT; i++)
		original[i] = ns_id(names[i]);
	CHECK(getuid() == 1000 && getgid() == 1000);
	check_cgroup("0::/test\n");
	CHECK(!unshare(CLONE_NEWUSER));
	write_file("/proc/self/setgroups", "deny");
	write_file("/proc/self/uid_map", "0 1000 1\n");
	write_file("/proc/self/gid_map", "0 1000 1\n");
	CHECK(getuid() == 0 && getgid() == 0);
	puts("NS userns uid/gid 1000 -> 0");
	CHECK(!unshare(CLONE_NEWNS | CLONE_NEWUTS | CLONE_NEWIPC | CLONE_NEWNET |
		       CLONE_NEWPID | CLONE_NEWCGROUP | CLONE_NEWTIME));
	CHECK(!mount(NULL, "/", NULL, MS_REC | MS_PRIVATE, NULL));
	start = now();
	write_file("/proc/self/timens_offsets", "monotonic 120 0\n");
	child = fork();
	CHECK(child >= 0);
	if (!child)
		nested(start, notify, ack);
	close(notify);
	close(ack);
	CHECK(waitpid(child, &status, 0) == child && WIFEXITED(status) && !WEXITSTATUS(status));
	_exit(0);
}

static void run_once(void)
{
	long start = now();
	int notify[2], ack[2], status, ready;
	char host[256], byte;
	pid_t worker;

	CHECK(!pipe(notify) && !pipe(ack));
	worker = fork();
	CHECK(worker >= 0);
	if (!worker) {
		outer_init = 0;
		close(notify[0]);
		close(ack[1]);
		char out[16], in[16];

		snprintf(out, sizeof(out), "%d", notify[1]);
		snprintf(in, sizeof(in), "%d", ack[0]);
		write_file("/cg/test/cgroup.procs", "0");
		CHECK(!setgroups(0, NULL) && !setgid(1000) && !setuid(1000));
		execl("/sbin/init", "init", "worker", out, in, NULL);
		CHECK(0);
	}
	close(notify[1]);
	close(ack[0]);
	ready = read(notify[0], &byte, 1);
	if (ready == 1) {
		CHECK(!gethostname(host, sizeof(host)) && !strcmp(host, original_host));
		CHECK(access("/mnt/inside", F_OK) < 0 && errno == ENOENT);
		CHECK(msgget(key, 0) < 0 && errno == ENOENT);
		CHECK(!loopback(0) && now() < start + 120);
		for (size_t i = 0; i < COUNT; i++)
			CHECK(ns_id(names[i]) == original[i]);
		CHECK(write(ack[1], "Y", 1) == 1);
	}
	CHECK(waitpid(worker, &status, 0) == worker && WIFEXITED(status) && !WEXITSTATUS(status));
	CHECK(ready == 1);
	close(notify[0]);
	close(ack[1]);
}

int main(int argc, char **argv)
{
	if (argc == 4 && !strcmp(argv[1], "worker") && getuid() == 1000) {
		setvbuf(stdout, NULL, _IONBF, 0);
		sandbox(atoi(argv[2]), atoi(argv[3]));
	}
	if (getpid() != 1 || getuid() != 0)
		return 2;
	outer_init = 1;
	setvbuf(stdout, NULL, _IONBF, 0);
	puts("NS BEGIN");
	CHECK(!mount("proc", "/proc", "proc", 0, NULL));
	for (size_t i = 0; i < COUNT; i++)
		original[i] = ns_id(names[i]);
	CHECK(!gethostname(original_host, sizeof(original_host)));
	CHECK(!loopback(0));
	CHECK(!mount("none", "/cg", "cgroup2", 0, NULL));
	CHECK(!mkdir("/cg/test", 0755));
	check_cgroup("0::/\n");
	for (int round = 1; round <= 16; round++) {
		printf("NS round=%d\n", round);
		run_once();
	}
	CHECK(!rmdir("/cg/test"));
	puts("NS PASS user pid mnt uts ipc net time cgroup");
	for (;;)
		pause();
}
