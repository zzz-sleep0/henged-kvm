// SPDX-License-Identifier: GPL-2.0-only
/* Managed instances run from a root-owned machine directory. */
#include <errno.h>
#include <fcntl.h>
/* The static VMM only needs the SHA-256 primitive, no provider modules. */
#define OPENSSL_API_COMPAT 0x10100000L
#include <openssl/sha.h>
#include <signal.h>
#include <stdbool.h>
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

static void file_hash(const char *name, char digest[65])
{
	unsigned char data[65536], hash[32];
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
}

static void check_kernel(void)
{
	static const struct { const char *target, *branch, *android; } supported[] = {
		{"android14-6.1", "6.1.", "-android14"},
		{"android15-6.6", "6.6.", "-android15"},
	};
	struct utsname host;
	char target[256];
	FILE *f = fopen("kernel", "rb");
	if (!f || uname(&host)) error_exit("Cannot check kernel");
	size_t n = fread(target, 1, sizeof(target), f);
	if (ferror(f) || !n || n == sizeof(target) || memchr(target, 0, n))
		reject("Invalid kernel marker");
	fclose(f);
	if (n && target[n - 1] == '\n') n--;
	if (n && target[n - 1] == '\r') n--;
	target[n] = 0;
	if (strcmp(host.machine, "aarch64") || sysconf(_SC_PAGESIZE) != 4096)
		reject("Hosted requires an ARM64 host with 4 KiB pages");
	if (!strcmp(target, host.release))
		return;
	const char *tag = strstr(host.release, "-android");
	for (unsigned i = 0; i < sizeof(supported) / sizeof(supported[0]); i++) {
		size_t branch = strlen(supported[i].branch), len = strlen(supported[i].android);
		if (!strcmp(target, supported[i].target) &&
		    !strncmp(host.release, supported[i].branch, branch) &&
		    strspn(host.release + branch, "0123456789") &&
		    tag && !strncmp(tag, supported[i].android, len) &&
		    (!tag[len] || tag[len] == '-') && !strstr(tag + len, "-android"))
			return;
	}
	fprintf(stderr, "Host kernel mismatch: bundle=%s host=%s\n", target, host.release);
	exit(1);
}

static void manifest(bool initialize, bool package_only)
{
	const char *required[] = {"hosted", "input", "hosted_guest.ko", "kernel", "../rootfs.squashfs"};
	enum { count = sizeof(required) / sizeof(required[0]) };
	unsigned mask = 0, listed = (initialize || package_only) ? count - 1 : count;
	char line[512], digest[count][65];
	const char *source = (initialize || package_only) ? "SHA256SUMS" : "checksums";
	FILE *f = fopen(source, "r");

	if (!f) error_exit(source);
	while (fgets(line, sizeof(line), f)) {
		line[strcspn(line, "\r\n")] = 0;
		if (strlen(line) < 67 || line[64] != ' ' || line[65] != ' ')
			reject("Invalid checksums file");
		unsigned i = 0;
		while (i < listed && strcmp(required[i], line + 66)) i++;
		if (i == listed || (mask & (1U << i))) reject("Unexpected or duplicate checksum");
		mask |= 1U << i;
		file_hash(required[i], digest[i]);
		if (strncmp(line, digest[i], 64)) {
			fprintf(stderr, "Checksum mismatch: %s\n", required[i]);
			exit(1);
		}
	}
	if (ferror(f) || mask != (1U << listed) - 1) reject("Incomplete checksums file");
	fclose(f);
	check_kernel();
	if (!initialize)
		return;

	/* Only the operator-supplied base disk is new. Never replace a manifest,
	 * or bless changed firmware by recomputing the package digests. */
	file_hash(required[count - 1], digest[count - 1]);
	char temp[] = ".checksums-XXXXXX";
	int fd = mkstemp(temp);
	if (fd < 0) error_exit("mkstemp");
	bool ok = true;
	for (unsigned i = 0; i < count; i++)
		if (dprintf(fd, "%s  %s\n", digest[i], required[i]) < 0)
			ok = false;
	if (close(fd) || !ok || link(temp, "checksums")) {
		int saved = errno;
		unlink(temp);
		errno = saved;
		error_exit("checksums");
	}
	unlink(temp);
}

void check_bundle(void)
{
	manifest(false, false);
}

void init_bundle(void)
{
	manifest(true, false);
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

void background_start(int *device, int preloaded, int custom_disk, const char *name, const struct profile *profile)
{
	struct stat st;
	int lock, ko, keys, out, err;
	pid_t child;

	umask(077);
	if (geteuid() || stat(".", &st) || st.st_uid || (st.st_mode & 022))
		reject("Start as root in a private root-owned machine directory");
	lock = local_file("pid", O_RDWR | O_CREAT);
	if (flock(lock, LOCK_EX | LOCK_NB)) error_exit("Instance busy");
	if (ftruncate(lock, 0)) error_exit("clear stale launch record");
	if (!preloaded && !access("/sys/module/hosted_guest", F_OK)) {
		/*
		 * A crashed owner can leave the module loaded after the device
		 * state has already returned to empty. Reclaim that orphan before
		 * refusing a new owner. Active references still make unload fail,
		 * which preserves the normal busy protection.
		 */
		for (int i = 0; i < 150; i++) {
			if (!syscall(SYS_delete_module, "hosted_guest", O_NONBLOCK) ||
			    errno == ENOENT)
				break;
			if (errno != EBUSY && errno != EAGAIN)
				break;
			usleep(100000);
		}
		if (!access("/sys/module/hosted_guest", F_OK))
			reject("Backend already loaded");
	}
	(void)custom_disk;
	if (mkfifo("keys", 0600) && errno != EEXIST) error_exit("keys");
	keys = local_file("keys", O_RDWR | O_NONBLOCK);
	if (fstat(keys, &st) || !S_ISFIFO(st.st_mode) || st.st_uid || fchmod(keys, 0600))
		reject("Expected private keys FIFO");
	if (!preloaded) {
		ko = local_file("hosted_guest.ko", O_RDONLY);
		if (syscall(SYS_finit_module, ko, "", 0)) error_exit("Load hosted_guest");
		close(ko);
		active_fd = device;
		if (atexit(unload)) { unload(); reject("Cannot register cleanup"); }
	}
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
	if (dprintf(lock, "%d\n", getpid()) < 0) error_exit("pid");
	if (runtime_write(lock, name, profile)) error_exit("launch record");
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

/* Avoid replaying terminal queries from an earlier guest session in the menu. */
static void plain_log(const char *p, const char *end)
{
	while (p < end) {
		unsigned char c = *p++;
		if (c != 27) {
			if (c == '\n' || c == '\t' || (c >= 32 && c != 127))
				putchar(c);
			continue;
		}
		if (p == end) break;
		c = *p++;
		if (c == '[') {
			while (p < end) {
				unsigned char next = *p++;
				if (next >= 0x40 && next <= 0x7e) break;
			}
		} else if (c == ']' || c == 'P' || c == '_' || c == '^') {
			while (p < end && *p != '\a' && *p != 27) p++;
			if (p < end && *p++ == 27 && p < end && *p == '\\') p++;
		}
	}
}

static void tail_log(const char *name, bool plain)
{
	char buf[65537], *p;
	int fd = local_file(name, O_RDONLY | O_NONBLOCK);
	off_t end = lseek(fd, 0, SEEK_END);
	if (end < 0) error_exit(name);
	ssize_t n = pread(fd, buf, sizeof(buf)-1, end > 65536 ? end-65536 : 0);
	if (n < 0) error_exit(name);
	p = buf + n;
	for (int lines = 0; p > buf; p--)
		if (p[-1] == '\n' && p != buf+n && ++lines == 45) break;
	if (plain)
		plain_log(p, buf + n);
	else
		fwrite(p, 1, buf+n-p, stdout);
	close(fd);
}

void console_log(void)
{
	tail_log("console", false);
}

void menu_log(const char *name)
{
	tail_log(name, true);
}
