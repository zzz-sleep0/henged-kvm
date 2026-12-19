// SPDX-License-Identifier: GPL-2.0-only
/* Single-VM manager for the /dev/hkvm. */
#include <errno.h>
#include <stdint.h>
#include <arpa/inet.h>
#include <getopt.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <sys/stat.h>
#include <sys/mman.h>
#include <sys/file.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "../abi/hosted-uapi.h"
#include "../abi/hosted-io.h"
#include "machine.h"
#include "gpu.h"
#include "display.h"
#include "buffer.h"
#include "image.h"
#include "profile.h"
#include "lifecycle.h"
#include "manager.h"

static _Noreturn void fail(const char *message, const struct snapshot *s)
{
	fprintf(stderr, "%s\n%s", message, s ? s->line : "");
	exit(EXIT_FAILURE);
}

const char *status_value(const struct snapshot *s, const char *key)
{
	size_t len = strlen(key);
	const char *p = s->line;

	while (*p) {
		if (!strncmp(p, key, len) && p[len] == '=')
			return p + len + 1;
		p += strcspn(p, " \n");
		p += strspn(p, " \n");
	}
	return NULL;
}

bool status_is(const struct snapshot *s, const char *key, const char *expected)
{
	const char *p = status_value(s, key);
	return p && strcspn(p, " \n") == strlen(expected) && !strncmp(p, expected, strlen(expected));
}

static int device_fd = -1;

static _Noreturn void die(const char *what)
{
	perror(what);
	exit(EXIT_FAILURE);
}

int read_snapshot(int fd, struct snapshot *s)
{
	const char *p;
	char *end;

	memset(s, 0, sizeof(*s));
	if (ioctl(fd, HKVM_STATUS, s->line))
		return -1;
	s->line[sizeof(s->line) - 1] = 0;
	p = status_value(s, "seq");
	if (!p || !strchr(s->line, '\n') || !status_is(s, "hosted_uapi", HOSTED_UAPI_VERSION) ||
	    !status_value(s, "state") || !status_value(s, "vm") || !status_value(s, "vcpu"))
		goto invalid;
	errno = 0;
	s->seq = strtoull(p, &end, 10);
	if (errno || *p < '0' || *p > '9' || (*end != ' ' && *end != '\n'))
		goto invalid;
	return 0;
invalid:
	errno = EPROTO;
	return -1;
}

static void read_status(struct snapshot *s)
{
	if (read_snapshot(device_fd, s))
		die("HKVM_STATUS");
}

static void issue(const struct snapshot *s, const char *cmd)
{
	struct hkvm_command request = {};
	int n = snprintf(request.text, sizeof(request.text), HOSTED_CONTROL_PREFIX "%llu %s",
			 s->seq, cmd);

	if (n < 0 || (size_t)n >= sizeof(request.text))
		fail("Invalid command size", NULL);
	if (ioctl(device_fd, HKVM_COMMAND, &request))
		die(cmd);
}

/* Only bounded preparation work is synchronous. A timeout never sends stop. */
static void prepare_step(struct snapshot *s, const char *cmd, const char *op)
{
	unsigned long long next = s->seq + 1;

	issue(s, cmd);
	for (int i = 0; i < 3000; i++) {
		usleep(20000);
		read_status(s);
		if (s->seq != next || !status_is(s, "op", op))
			fail("Preparation superseded", s);
		if (status_is(s, "state", "done")) {
			if (!status_is(s, "rc", "0"))
				fail("Preparation failed", s);
			return;
		}
	}
	fail("Preparation timed out", s);
}

static unsigned number(const char *str)
{
	char *end;
	unsigned long n;

	errno = 0;
	n = strtoul(str, &end, 10);
	if (errno || *str < '0' || *str > '9' || *end || n > UINT32_MAX)
		fail("Expected an unsigned decimal integer", NULL);
	return n;
}

bool topology(struct hkvm_config *cfg, const char *pins)
{
	unsigned n = 0;

	while (pins) {
		char *end;
		errno = 0;
		unsigned long cpu = strtoul(pins, &end, 10);
		if (n == HKVM_MAX_CPUS || errno || cpu > UINT32_MAX || *pins < '0' ||
		    *pins > '9' || (*end && *end != ','))
			return false;
		for (unsigned j = 0; j < n; j++)
			if (cfg->host_cpu[j] == cpu)
				return false;
		cfg->host_cpu[n++] = cpu;
		pins = *end ? end + 1 : NULL;
	}
	if (!cfg->count)
		cfg->count = n ? n : HKVM_MAX_CPUS;
	if (cfg->count > HKVM_MAX_CPUS || (n && n != cfg->count))
		return false;
	if (!n)
		for (unsigned i = 0; i < cfg->count; i++)
			cfg->host_cpu[i] = i;
	return true;
}

static void *map_boot_file(const char *path, size_t limit, size_t *size)
{
	struct stat st;
	int fd = open(path, O_RDONLY | O_CLOEXEC | O_NONBLOCK);
	if (fd < 0 || fstat(fd, &st))
		die(path);
	if (!S_ISREG(st.st_mode) || st.st_size <= 0 || (uint64_t)st.st_size > limit)
		fail("Boot file empty, too large or not a regular file", NULL);
	*size = st.st_size;
	void *data = mmap(NULL, *size, PROT_READ, MAP_PRIVATE, fd, 0);
	if (data == MAP_FAILED) die(path);
	close(fd);
	return data;
}

static void configure(struct snapshot *s, struct hkvm_config *cfg, const char *input,
		      const struct launch *opts, int disk, bool writable)
{
	struct stat st;
	struct hkvm_boot boot = {};
	void *archive = NULL;
	size_t length = 0;
	int fd = open(input, O_RDONLY | O_CLOEXEC);

	if (fd < 0 || fstat(fd, &st))
		die(input);
	const char *expected = status_value(s, "expected");
	if (!S_ISREG(st.st_mode) || st.st_size <= 0 || !expected ||
	    (unsigned long long)st.st_size != strtoull(expected, NULL, 10))
		fail("Firmware size does not match module", s);
	void *data = mmap(NULL, st.st_size, PROT_READ, MAP_PRIVATE, fd, 0);
	if (data == MAP_FAILED)
		die(input);
	close(fd);
	if (opts->kernel) {
		const char *field = status_value(s, "kernel_bytes");
		size_t bytes = field ? strtoull(field, NULL, 10) : 0, n;
		if (!bytes || bytes > (size_t)st.st_size)
			fail("Backend does not report a valid Image size", NULL);
		void *kernel = map_boot_file(opts->kernel, bytes, &n);
		if (n != bytes || memcmp(kernel, data, bytes))
			fail("Image does not match paired Hosted firmware", NULL);
		munmap(kernel, n);
	}
	bool automatic = opts->initrd && !strcmp(opts->initrd, "auto");
	if (automatic || (!opts->initrd && writable)) {
		int found = disk < 0 ? -1 : disk_initrd(disk, &archive, &length);
		if (found < 0 || (!found && automatic))
			fail("Cannot read /initrd.img from XBOOTLDR. Use --initrd FILE or none", NULL);
		if (found) {
			fprintf(stderr, "Disk initramfs: XBOOTLDR /initrd.img (%zu bytes)\n", length);
			if (!opts->append)
				strcpy(boot.append, writable ? "root=/dev/vda1 rw" : "root=/dev/vda1 ro");
		}
	} else if (opts->initrd && strcmp(opts->initrd, "none")) {
		archive = map_boot_file(opts->initrd, HKVM_INITRD_MAX, &length);
	}
	if (archive) {
		if (((uint64_t)cfg->ram_mib << 20) < (160ULL << 20) + length)
			fail("Insufficient guest RAM for initrd", NULL);
		boot.initrd = (uintptr_t)archive;
		boot.length = length;
	}
	if (opts->append)
		strcpy(boot.append, opts->append);
	cfg->seq = s->seq;
	if (ioctl(device_fd, HKVM_CONFIG, cfg))
		die("HKVM_CONFIG");
	read_status(s);
	if (s->seq != cfg->seq + 1)
		fail("Configuration superseded", s);
	prepare_step(s, "check", "check");
	prepare_step(s, "run", "run");
	prepare_step(s, "irq run", "irq-run");
	boot.image = (struct hkvm_image){ s->seq, (uintptr_t)data, st.st_size };
	if (opts->buffers && opts->buffers->app_uid && !strstr(boot.append, "vkms.create_default_dev=")) {
		const char *arg = "vkms.create_default_dev=0";
		size_t len = strlen(boot.append);
		if (len + strlen(arg) + 2 > sizeof(boot.append))
			fail("No space for display boot argument", NULL);
		if (len) boot.append[len++] = ' ';
		strcpy(boot.append + len, arg);
	}
	if (archive || opts->append || (opts->buffers && opts->buffers->app_uid)) {
		if (ioctl(device_fd, HKVM_BOOT, &boot))
			die("HKVM_BOOT");
	} else if (ioctl(device_fd, HKVM_IMAGE, &boot.image))
		die("HKVM_IMAGE");
	if (archive) munmap(archive, length);
	munmap(data, st.st_size);
	read_status(s);
	if (s->seq != boot.image.seq + 1 || !status_is(s, "state", "uploading"))
		fail("Upload superseded", s);
	prepare_step(s, "stage", "stage");
	prepare_step(s, "populate", "populate");
	prepare_step(s, "linux run", "linux-run");
}

/* Resolve the installed package for each launch, never persist an app UID. */
unsigned viewer_uid(void)
{
#ifdef HOSTED_GRALLOC
	int pipefd[2], status;
	if (pipe(pipefd))
		die("package pipe");
	pid_t child = fork();
	if (child < 0)
		die("package query");
	if (!child) {
		close(pipefd[0]);
		/* Binder cannot forward a private VM log or terminal to PackageManager. */
		int nullfd = open("/dev/null", O_RDONLY | O_CLOEXEC);
		if (nullfd < 0 || dup2(nullfd, STDIN_FILENO) < 0 ||
		    dup2(pipefd[1], STDOUT_FILENO) < 0 || dup2(pipefd[1], STDERR_FILENO) < 0)
			_exit(126);
		execl("/system/bin/cmd", "cmd", "package", "list", "packages", "-U",
		      "--user", "0", "com.vdrm.consumer", NULL);
		_exit(127);
	}
	close(pipefd[1]);
	FILE *stream = fdopen(pipefd[0], "r");
	if (!stream)
		die("package response");
	char line[256], end;
	unsigned uid = 0, value;
	while (fgets(line, sizeof(line), stream))
		if (sscanf(line, "package:com.vdrm.consumer uid:%u%c", &value, &end) == 2 &&
		    end == '\n' && value >= 10000 && value < 100000)
			uid = value;
	fclose(stream);
	while (waitpid(child, &status, 0) < 0)
		if (errno != EINTR)
			die("package wait");
	if (!status && uid)
		return uid;
	fail("VDRM Consumer unavailable for Android user 0", NULL);
#else
	fail("Build hosted with Android Gralloc for VDRM", NULL);
#endif
	return 0;
}

void hosted_usage(void)
{
	puts("hosted [menu]   Interactive manager / 中文菜单 (from machine/)\n"
	     "hosted start [--cpus N] [--pin LIST] [--memory MiB] [--dns IPv4] (from machine/)\n"
	     "Boot options: [--kernel PAIRED_IMAGE] [--initrd auto|none|FILE] [--append ARGS]\n"
	     "Experimental: --gpu off|kgsl (trusted ARM64 Guest, real Android GPU)\n"
	     "Experimental: --display-app auto|UID (Android Gralloc build, start/run/prepare --gpu kgsl)\n"
	     "              --prepared-seq N (reuse a prepared display VM)\n"
	     "Experimental: --dmabuf-fd N (repeatable, foreground run --gpu kgsl only)\n"
	     "Experimental: --display-fd N (connected Android owner socket and >=2 DMA-BUFs)\n"
	     "Managed disk override: --disk FILE [--writable]\n"
	     "hosted start-loaded [start options]  Use an already loaded backend\n"
	     "hosted disk list | import NAME PATH | use NAME | default | delete NAME confirm\n"
	     "hosted disk rootfs|rootfs-account NAME /rootfs.tar[.gz|.xz|.zst|.bz2] MiB\n"
	     "hosted disk export NAME_OR_ABSOLUTE_PATH /new.tar\n"
	     "hosted vm list | create NAME | show NAME | start NAME | delete NAME confirm\n"
	     "hosted disk-grow | disk-backup  Interactive disk tools\n"
	     "hosted verify | log | send [LINE]\n"
	     "hosted run --firmware INPUT --disk IMAGE [--writable] [--dns IPv4]\n"
	     "           [--memory MiB] [--cpus N] [--pin HOST0,HOST1,...]\n"
	     "hosted prepare --firmware INPUT [--memory MiB] [--cpus N] [--pin LIST]\n"
	     "hosted status | stop | reset | release | console\n"
	     "Default: /dev/hkvm, 512 MiB, 8 CPUs, read-only disk, no network.\n"
	     "Use --device PATH to override the device. INPUT = Image + System.map + guest.dtb.");
}

/* Return 0 for an absent file, 1 for a configured NIC and -1 for bad input. */
int default_network(char server[HOSTED_DNS_SIZE])
{
	struct in_addr addr;
	FILE *f = fopen("net.dns", "r");
	if (!f)
		return errno == ENOENT ? 0 : -1;
	bool ok = fgets(server, HOSTED_DNS_SIZE, f) != NULL;
	fclose(f);
	if (!ok)
		return -1;
	server[strcspn(server, "\r\n")] = 0;
	return inet_pton(AF_INET, server, &addr) == 1 ? 1 : -1;
}

int main(int argc, char **argv)
{
	static const struct option opts[] = {
		{"kernel", 1, NULL, 'K'}, {"initrd", 1, NULL, 'I'}, {"append", 1, NULL, 'A'},
		{"device", 1, NULL, 'D'}, {"firmware", 1, NULL, 'f'},
		{"disk", 1, NULL, 'd'}, {"writable", 0, NULL, 'w'},
		{"cpus", 1, NULL, 'c'}, {"pin", 1, NULL, 'p'},
		{"memory", 1, NULL, 'm'}, {"dns", 1, NULL, 'n'},
		{"prepared-seq", 1, NULL, 257}, {"display-app", 1, NULL, 256}, {"display-fd", 1, NULL, 'P'}, {"dmabuf-fd", 1, NULL, 'B'}, {"gpu", 1, NULL, 'G'}, {"help", 0, NULL, 'h'}, {0}
	};
	struct hkvm_config cfg = { .ram_mib = HOSTED_DEFAULT_MIB };
	const char *device = HIO_DEVICE, *input = NULL, *path = NULL, *dns = NULL;
	const char *kernel = NULL, *initrd = NULL, *append = NULL;
	char *pins = NULL;
	bool writable = false, configured = false, kgsl = false, gpu_set = false;
	int c;
	char server[HOSTED_DNS_SIZE];
	struct buffer_table buffers = {0};
	int display_fd = -1;
	struct snapshot prepared = {0};
	bool ram_set = false;

	/* A KernelSU app shortcut can launch us with cwd=/ . */
	char executable[256];
	ssize_t len = readlink("/proc/self/exe", executable, sizeof(executable)-1);
	if (len > 0) {
		executable[len] = 0;
		if (!strcmp(executable, "/data/adb/modules/hosted_linux/machine/hosted") &&
		    chdir("/data/adb/hosted/machine")) {
			/* The controller creates the private directory and package links
			 * before processing any command, including on older installs. */
			if (errno != ENOENT)
				die("Open Hosted data directory");
			pid_t child = fork();
			if (child < 0)
				die("fork");
			if (!child) {
				if (!freopen("/dev/null", "w", stdout))
					_exit(1);
				execl("/system/bin/sh", "sh", "/data/adb/modules/hosted_linux/ctl.sh",
				      "status", NULL);
				_exit(1);
			}
			int status;
			while (waitpid(child, &status, 0) < 0)
				if (errno != EINTR)
					die("waitpid");
			if (!WIFEXITED(status) || WEXITSTATUS(status))
				fail("Cannot initialize Hosted data directory", NULL);
			if (chdir("/data/adb/hosted/machine"))
				die("Open Hosted data directory");
		}
	}

	if (argc >= 2 && !strcmp(argv[1], "vm")) {
		if (argc == 3 && !strcmp(argv[2],"list")) return profile_list();
		if (argc == 4 && (!strcmp(argv[2],"create") || !strcmp(argv[2],"show") ||
				  !strcmp(argv[2],"start"))) return vm_command(argv[2],argv[3]);
		if (argc == 5 && !strcmp(argv[2],"delete") && !strcmp(argv[4],"confirm"))
			return profile_remove(argv[3]);
		hosted_usage();
		return 1;
	}
	if (argc >= 2 && !strcmp(argv[1], "disk")) {
		if (argc == 2) { hosted_usage(); return 0; }
		if (argc == 5 && !strcmp(argv[2], "import") && argv[4][0] != '/')
			fail("Use an absolute source path", NULL);
		return disk_command(argc-2, argv+2);
	}
	if (argc == 1) {
		if (isatty(STDIN_FILENO))
			return hosted_menu(device);
		hosted_usage();
		return 0;
	}

	if (argc >= 2 && !strcmp(argv[1], "send")) {
		if (argc > 3) fail("Expected one line", NULL);
		console_send(argv[2]);
		return 0;
	}
	if (argc == 2 && (!strcmp(argv[1], "disk-grow") || !strcmp(argv[1], "disk-backup")))
		return manage_disk(device, !strcmp(argv[1], "disk-grow"));
	if (argc == 2 && !strcmp(argv[1], "log")) {
		console_log();
		return 0;
	}
	if (argc == 2 && !strcmp(argv[1], "verify")) {
		check_bundle();
		puts("Checksums OK");
		return 0;
	}

	while ((c = getopt_long(argc, argv, "D:f:d:wc:p:m:n:h", opts, NULL)) != -1) {
		switch (c) {
		case 'h': hosted_usage(); return 0;
		case 'P': {
			unsigned fd = number(optarg);
			if (display_fd >= 0 || fd < 3 || fd > INT32_MAX)
				fail("Invalid --display-fd", NULL);
			display_fd = fd;
			configured = true;
			break;
		}
		case 'B': {
			unsigned fd = number(optarg);
			if (fd > INT32_MAX)
				fail("Invalid --dmabuf-fd", NULL);
			int err = buffer_take(&buffers, fd);
			if (err) {
				errno = -err;
				die("--dmabuf-fd");
			}
			configured = true;
			break;
		}
		case 257: {
			char *end;
			errno = 0;
			unsigned long long seq = strtoull(optarg, &end, 10);
			if (prepared.seq || errno || !seq || *end || *optarg < '0' || *optarg > '9')
				fail("Invalid --prepared-seq", NULL);
			prepared.seq = seq;
			break;
		}
		case 256:
#ifdef HOSTED_GRALLOC
			if (buffers.app_uid || (buffers.app_uid = !strcmp(optarg, "auto") ? viewer_uid() : number(optarg)) < 10000)
				fail("Expected one Android app UID", NULL);
			configured = true;
			break;
#else
			fail("Build hosted with the Android Gralloc component", NULL);
#endif
		case 'G':
			if (gpu_set || (strcmp(optarg, "off") && strcmp(optarg, "kgsl")))
				fail("Expected one --gpu off|kgsl", NULL);
			gpu_set = configured = true;
			kgsl = !strcmp(optarg, "kgsl");
			if (!kgsl)
				unsetenv("HOSTED_KGSL_INFO");
			break;
		case 'K': kernel = optarg; configured = true; break;
		case 'I': initrd = optarg; configured = true; break;
		case 'A':
			append = optarg;
			if (strlen(append) >= HKVM_APPEND_MAX || strpbrk(append, "\r\n"))
				fail("Invalid kernel arguments (limit 1023 bytes, one line)", NULL);
			configured = true;
			break;
		case 'D': device = optarg; break;
		case 'f': input = optarg; break;
		case 'd': path = optarg; break;
		case 'w': writable = true; break;
		case 'p': pins = optarg; configured = true; break;
		case 'c':
			cfg.count = number(optarg);
			if (!cfg.count) fail("Expected at least one vCPU", NULL);
			configured = true;
			break;
		case 'm': ram_set = true; cfg.ram_mib = number(optarg); configured = true; break;
		case 'n': dns = optarg; break;
		default: return 2;
		}
	}
	if (optind + 1 != argc)
		fail("Expected one action. See hosted --help", NULL);
	const char *action = argv[optind];
	bool run = !strcmp(action, "run"), prepare = !strcmp(action, "prepare");
	bool preloaded = !strcmp(action, "start-loaded");
	bool start = preloaded || !strcmp(action, "start");
	/* The owner uses VMM exit as its hand-back point. A daemonized
	 * start would return while the child still owns the buffers. */
	if (prepared.seq && (!run || !buffers.app_uid || input || pins || cfg.count ||
			     ram_set || initrd || kernel || append))
		fail("--prepared-seq requires run --display-app without boot configuration", NULL);
	if (buffers.app_uid && ((!run && !prepare && !start) || !kgsl || buffers.count || display_fd >= 0))
		fail("--display-app requires start, run or prepare with --gpu kgsl without inherited buffers", NULL);
	if (buffers.count && (!run || !kgsl))
		fail("--dmabuf-fd requires foreground run with --gpu kgsl", NULL);
	if (display_fd >= 0) {
		if (!run || !kgsl || buffers.count < 2)
			fail("--display-fd requires run --gpu kgsl and at least two --dmabuf-fd", NULL);
		int err = display_take(&buffers, display_fd);
		if (err) {
			errno = -err;
			die("--display-fd");
		}
	}
	if (!strcmp(action, "menu")) {
		if (input || path || dns || writable || configured)
			fail("Set launch options in the menu or use start", NULL);
		return hosted_menu(device);
	}
	if (start) {
		if (input || (!path && writable) || strcmp(device, HIO_DEVICE))
			fail("Use run for custom firmware or device. --writable requires --disk", NULL);
		run = true;
		if (!path) writable = !access("persistent", F_OK);
		if (!dns) {
			int net = default_network(server);
			if (net < 0) fail("Expected IPv4 DNS address in net.dns", NULL);
			if (net) dns = server;
		}
	}
	if ((!run && (path || writable || dns || (gpu_set && !buffers.app_uid))) || (!run && !prepare && (input || configured)))
		fail("Invalid options for action. See hosted --help", NULL);
	if (!strcmp(action, "console")) {
		if (console_attach()) die("console");
		return 0;
	}
	if (!run && !prepare && strcmp(action, "status") && strcmp(action, "stop") &&
	    strcmp(action, "reset") && strcmp(action, "release"))
		fail("Unknown action. See hosted --help", NULL);
	if (!topology(&cfg, pins))
		fail("Expected 1-8 vCPUs and a distinct host CPU per vCPU", NULL);
	struct launch opts_run = { cfg, device, input, path, dns, writable, kernel, initrd, append, kgsl, &buffers, NULL };
	int rc = hosted_action(&opts_run, action, prepared.seq ? &prepared : NULL);
	display_close(buffers.display);
	buffer_close(&buffers);
	return rc;
}

/* One path for the CLI and menu. A menu operation runs in a short-lived
 * child so a failed ioctl or a detached console never exits the menu. */
int hosted_action(const struct launch *options, const char *action, const struct snapshot *guard)
{
	struct hkvm_config cfg = options->cfg;
	const char *device = options->device, *dns = options->dns;
	bool library = !strcmp(action, "start-library");
	bool preloaded = library || !strcmp(action, "start-loaded");
	bool start = preloaded || !strcmp(action, "start"), run = start || !strcmp(action, "run");
	bool prepare = !strcmp(action, "prepare"), status = !strcmp(action, "status");
	bool stop = !strcmp(action, "stop"), writable = options->writable;
	const char *input = start ? "input" : options->input;
	const char *path = start && !options->disk ? (writable ? "../rootfs.ext4" : "../rootfs.squashfs") : options->disk;
	char selected[128];
	if (!options->disk && (library || (start && !preloaded))) {
		int which = selected_disk(selected);
		if (which < 0 || (library && !which)) fail("Invalid selected disk", NULL);
		if (which) { path = selected; writable = !squash_disk(path); }
	}
	struct snapshot s;
	int disk = -1;

	if (start && strcmp(device, HIO_DEVICE))
		fail("Managed start requires " HIO_DEVICE, NULL);
	bool reuse = guard && !strcmp(action, "run") && options->buffers &&
		     options->buffers->app_uid && !input;
	if ((run || prepare) && !input && !reuse)
		fail("Expected --firmware INPUT", NULL);
	if (run && !path)
		fail("Expected --disk IMAGE", NULL);
	if (run) {
		struct in_addr addr;

		if (dns && inet_pton(AF_INET, dns, &addr) != 1)
			fail("Expected IPv4 DNS address", NULL);
		if (dns ? setenv("HOSTED_DNS", dns, 1) : unsetenv("HOSTED_DNS"))
			die("DNS");
		disk = open(path, (writable ? O_RDWR : O_RDONLY) | O_CLOEXEC | (start && writable ? O_NOFOLLOW : 0));
		if (disk < 0) die(path);
		if (start && writable) {
			struct stat st;
			if (fstat(disk, &st) || !S_ISREG(st.st_mode) || !st.st_size)
				fail("Expected a nonempty persistent image", NULL);
		}
		if (flock(disk, (writable ? LOCK_EX : LOCK_SH) | LOCK_NB))
			die("Disk image is busy");
		struct stat info;
		if (fstat(disk, &info)) die(path);
		uint64_t size = info.st_size, base;
		if (S_ISREG(info.st_mode) && image_offset(disk, &size, &base)) die(path);
	}
	if (run && options->kgsl && gpu_probe_device())
		die("KGSL unavailable on this host");
	if (start) {
		struct profile live = {.ram = cfg.ram_mib, .rw = writable, .kgsl = options->kgsl,
				       .vdrm = options->buffers && options->buffers->app_uid};
		for (unsigned i = 0; i < cfg.count; i++)
			sprintf(live.pins + strlen(live.pins), "%s%u", i ? "," : "", cfg.host_cpu[i]);
		const char *fields[] = {path, dns, options->kernel, options->initrd, options->append};
		char *out[] = {live.disk, live.dns, live.kernel, live.initrd, live.append};
		size_t sizes[] = {sizeof(live.disk), sizeof(live.dns), sizeof(live.kernel),
				  sizeof(live.initrd), sizeof(live.append)};
		for (unsigned i = 0; i < 5; i++) {
			if (!fields[i]) continue;
			if (strlen(fields[i]) >= sizes[i] || strpbrk(fields[i], "\r\n"))
				fail("Invalid launch field", NULL);
			strcpy(out[i], fields[i]);
		}
		background_start(&device_fd, preloaded, writable || options->disk || path == selected,
				 options->vm_name, &live);
	}
	device_fd = open(device, ((run || prepare) ? O_RDWR : status ? O_RDONLY : O_WRONLY)
			 | O_CLOEXEC | O_NONBLOCK);
	if (device_fd < 0 && errno == ENOENT && (status || stop) && !strcmp(device, HIO_DEVICE)) {
		puts("Guest off");
		return 0;
	}
	if (device_fd < 0) die(device);
	read_status(&s);
	if (guard && s.seq != guard->seq)
		fail("VM state changed. Refresh and retry", NULL);
	if (status) {
		fputs(s.line, stdout);
		return 0;
	}
	if (run || prepare) {
		if (reuse) {
			if (!status_is(&s, "state", "done") || !status_is(&s, "vm", "ready") ||
			    !status_is(&s, "op", "linux-boot-dry") || !status_is(&s, "rc", "0"))
				fail("Expected a prepared VM", &s);
		} else {
			if (!status_is(&s, "vm", "empty") || (!status_is(&s, "state", "idle") &&
			    !status_is(&s, "state", "done")))
				fail("Backend busy or staged. Release before reconfiguring", &s);
			configure(&s, &cfg, input, options, disk, writable);
			prepare_step(&s, "linux boot dry", "linux-boot-dry");
		}
#ifdef HOSTED_GRALLOC
		if (options->buffers && options->buffers->app_uid &&
		    pool_prepare(device_fd, s.seq, options->buffers, !prepare))
			die("VM display pool");
#endif
		if (prepare) {
			fputs(s.line, stdout);
			return 0;
		}
		if (machine_run(device_fd, disk, s.seq, options->kgsl, options->buffers))
			die("VMM device loop");
		read_status(&s);
		fprintf(stderr, "%s", s.line);
		if (preloaded && status_is(&s, "state", "done") && !status_is(&s, "vm", "empty"))
			issue(&s, "release");
		return status_is(&s, "exit_reason", "stopped") || status_is(&s, "rc", "0") ? 0 : 1;
	}
	if (!strcmp(action, "reset") && (!status_is(&s, "op", "linux-boot") ||
	    !status_is(&s, "state", "running") || !status_is(&s, "vcpu", "running")))
		fail("No running Linux vCPU", &s);
	if (!strcmp(action, "stop") && !status_is(&s, "state", "queued") &&
	    !status_is(&s, "state", "running") && !status_is(&s, "state", "uploading"))
		fail("No active request", &s);
	issue(&s, action);
	close(device_fd);
	if (stop && !strcmp(device, HIO_DEVICE)) wait_shutdown();
	printf("%s accepted seq=%llu\n", action, s.seq + 1);
	return 0;
}
