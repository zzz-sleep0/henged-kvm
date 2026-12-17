// SPDX-License-Identifier: GPL-2.0-only
/* Managed instances run from a root-owned machine directory. */
#include <errno.h>
#include <fcntl.h>
/* The static VMM only needs the SHA-256 primitive, no provider modules. */
#define OPENSSL_API_COMPAT 0x10100000L
#include <openssl/sha.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/utsname.h>
#include <sys/wait.h>
#include <unistd.h>
#include "../abi/hosted-io.h"
#include "lifecycle.h"

static void error_exit(const char *what)
{
	perror(what);
	exit(1);
}

static void reject(const char *what)
{
	fprintf(stderr, "%s\n", what);
	exit(1);
}

static void verify(const char *name, const char *hex)
{
	unsigned char data[65536], hash[32];
	char digest[65];
	SHA256_CTX ctx;
	FILE *f = fopen(name, "rb");
	size_t n;

	if (!f) error_exit(name);
	if (!SHA256_Init(&ctx))
		reject("SHA256 unavailable");
	while ((n = fread(data, 1, sizeof(data), f)))
		if (!SHA256_Update(&ctx, data, n)) reject("SHA256 failed");
	if (ferror(f) || fclose(f) || !SHA256_Final(hash, &ctx))
		reject("Cannot read bundle");
	for (unsigned i = 0; i < sizeof(hash); i++)
		sprintf(digest + 2*i, "%02x", hash[i]);
	if (strncmp(hex, digest, 64)) {
		fprintf(stderr, "Checksum mismatch: %s\n", name);
		exit(1);
	}
}

void check_bundle(void)
{
	const char *required[] = {"hosted", "input", "hosted_guest.ko", "../rootfs.squashfs"};
	unsigned mask = 0;
	char line[512];
	FILE *f = fopen("checksums", "r");

	if (!f) error_exit("checksums");
	while (fgets(line, sizeof(line), f)) {
		line[strcspn(line, "\r\n")] = 0;
		if (strlen(line) < 67 || line[64] != ' ' || line[65] != ' ')
			reject("Invalid checksums file");
		verify(line + 66, line);
		for (unsigned i = 0; i < 4; i++)
			if (!strcmp(required[i], line + 66)) mask |= 1U << i;
	}
	if (ferror(f) || mask != 15) reject("Incomplete checksums file");
	fclose(f);
}

static int *active_fd;

static void unload(void)
{
	if (*active_fd >= 0) close(*active_fd);
	for (int i = 0; i < 150; i++) {
		if (!syscall(SYS_delete_module, "hosted_guest", O_NONBLOCK) || errno == ENOENT)
			return;
		if (errno != EBUSY && errno != EAGAIN) break;
		usleep(100000);
	}
	perror("Unload hosted_guest");
}

static int local_file(const char *name, int flags)
{
	int fd = open(name, flags | O_NOFOLLOW | O_CLOEXEC, 0600);
	if (fd < 0) error_exit(name);
	return fd;
}

void background_start(int *device)
{
	struct utsname host;
	struct stat st;
	char target[256];
	FILE *f;
	int lock, ko, keys, out, err;
	pid_t child;

	umask(077);
	if (geteuid() || stat(".", &st) || st.st_uid || (st.st_mode & 022))
		reject("Start as root in a private root-owned machine directory");
	lock = local_file("pid", O_RDWR | O_CREAT);
	if (flock(lock, LOCK_EX | LOCK_NB)) error_exit("Instance busy");
	if (!access("/sys/module/hosted_guest", F_OK)) reject("Backend already loaded");
	f = fopen("kernel", "r");
	if (!f || !fgets(target, sizeof(target), f) || uname(&host)) reject("Cannot check kernel");
	fclose(f);
	target[strcspn(target, "\r\n")] = 0;
	if (strcmp(target, host.release) &&
	    (strcmp(target, "android14-6.1") || strncmp(host.release, "6.1.", 4) ||
	     !strstr(host.release, "-android14-"))) reject("Host kernel mismatch");
	check_bundle();
	if (mkfifo("keys", 0600) && errno != EEXIST) error_exit("keys");
	keys = local_file("keys", O_RDWR | O_NONBLOCK);
	if (fstat(keys, &st) || !S_ISFIFO(st.st_mode) || st.st_uid || fchmod(keys, 0600))
		reject("Expected private keys FIFO");
	ko = local_file("hosted_guest.ko", O_RDONLY);
	if (syscall(SYS_finit_module, ko, "", 0)) error_exit("Load hosted_guest");
	close(ko);
	active_fd = device;
	if (atexit(unload)) { unload(); reject("Cannot register cleanup"); }
	for (int i = 0; i < 50 && access(HIO_DEVICE, F_OK); i++) usleep(100000);
	if (stat(HIO_DEVICE, &st) || !S_ISCHR(st.st_mode)) reject("Missing " HIO_DEVICE);
	out = local_file("console", O_WRONLY | O_CREAT | O_TRUNC);
	err = local_file("vmm.log", O_WRONLY | O_CREAT | O_TRUNC);
	child = fork();
	if (child < 0) error_exit("fork");
	if (child) {
		/* Only the child owns module teardown. Do not retain the VM lock. */
		close(lock);
		for (int i = 0; i < 900; i++) {
			if (waitpid(child, NULL, WNOHANG) == child) {
				dprintf(2, "VMM exited during start. Check vmm.log\n");
				_exit(1);
			}
			if (!fstat(out, &st) && st.st_size) {
				dprintf(1, "Guest booting (pid %d). Use ./hosted console\n", child);
				_exit(0);
			}
			usleep(100000);
		}
		dprintf(2, "No console output yet. Check ./hosted status and vmm.log\n");
		_exit(1);
	}
	if (setsid() < 0 || dup2(keys, 0) < 0 || dup2(out, 1) < 0 || dup2(err, 2) < 0)
		error_exit("Detach");
	close(keys);
	close(out);
	close(err);
	signal(SIGHUP, SIG_IGN);
	if (ftruncate(lock, 0) || dprintf(lock, "%d\n", getpid()) < 0) error_exit("pid");
}

void wait_shutdown(void)
{
	int fd = open("pid", O_RDONLY | O_NOFOLLOW);
	if (fd < 0) return;
	for (int i = 0; i < 180; i++) {
		if (!flock(fd, LOCK_SH | LOCK_NB)) {
			close(fd);
			return;
		}
		usleep(100000);
	}
	reject("VMM still busy. Check vmm.log");
}

void console_send(const char *line)
{
	char buf[514];
	struct stat st;
	int fd = local_file("keys", O_WRONLY | O_NONBLOCK);
	if (fstat(fd, &st) || !S_ISFIFO(st.st_mode)) reject("Expected keys FIFO");
	if (!line) {
		if (!fgets(buf, sizeof(buf), stdin)) reject("Expected input");
		buf[strcspn(buf, "\r\n")] = 0;
		line = buf;
	}
	size_t n = strlen(line);
	if (n > 512) reject("Line too long");
	if (line != buf) memcpy(buf, line, n);
	buf[n++] = '\r';
	if (write(fd, buf, n) != (ssize_t)n) error_exit("send");
	close(fd);
}

void console_log(void)
{
	char buf[65537], *p;
	int fd = local_file("console", O_RDONLY);
	off_t end = lseek(fd, 0, SEEK_END);
	if (end < 0) error_exit("console");
	ssize_t n = pread(fd, buf, sizeof(buf)-1, end > 65536 ? end-65536 : 0);
	if (n < 0) error_exit("console");
	p = buf + n;
	for (int lines = 0; p > buf; p--)
		if (p[-1] == '\n' && p != buf+n && ++lines == 45) break;
	fwrite(p, 1, buf+n-p, stdout);
	close(fd);
}
