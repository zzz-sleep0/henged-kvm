// SPDX-License-Identifier: GPL-2.0-only
/* Single-VM manager for the /dev/hkvm. */
#include <errno.h>
#include <stdint.h>
#include <arpa/inet.h>
#include <getopt.h>
#include <sys/ioctl.h>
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
#include "lifecycle.h"

struct snapshot {
	char line[4096];
	unsigned long long seq;
};

static void fail(const char *message, const struct snapshot *s)
{
	fprintf(stderr, "%s\n%s", message, s ? s->line : "");
	exit(EXIT_FAILURE);
}

static const char *value(const struct snapshot *s, const char *key)
{
	size_t len = strlen(key);
	const char *p = s->line;

	while (*p) {
		if (!strncmp(p, key, len) && p[len] == '=')
			return p + len + 1;
		p += strcspn(p, " \n");
		p += strspn(p, " \n");
	}
	fail("Missing Hosted status field", s);
	return NULL;
}

static bool field(const struct snapshot *s, const char *key, const char *expected)
{
	const char *p = value(s, key);
	size_t n = strcspn(p, " \n");

	return n == strlen(expected) && !memcmp(p, expected, n);
}

static int device_fd = -1;

static void die(const char *what)
{
	perror(what);
	exit(EXIT_FAILURE);
}

static void read_status(struct snapshot *s)
{
	const char *p;
	char *end;

	if (ioctl(device_fd, HKVM_STATUS, s->line))
		die("HKVM_STATUS");
	s->line[sizeof(s->line) - 1] = 0;
	if (!strchr(s->line, '\n') || !field(s, "hosted_uapi", HOSTED_UAPI_VERSION))
		fail("Expected a complete Hosted UAPI v1 status", s);
	p = value(s, "seq");
	errno = 0;
	s->seq = strtoull(p, &end, 10);
	if (errno || *p < '0' || *p > '9' || (*end != ' ' && *end != '\n'))
		fail("Invalid control sequence", s);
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
		if (s->seq != next || !field(s, "op", op))
			fail("Preparation superseded", s);
		if (field(s, "state", "done")) {
			if (!field(s, "rc", "0"))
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

static void topology(struct hkvm_config *cfg, char *pins)
{
	unsigned n = 0;

	while (pins) {
		unsigned cpu = number(strsep(&pins, ","));

		if (n == HKVM_MAX_CPUS)
			fail("Too many host CPUs", NULL);
		for (unsigned j = 0; j < n; j++)
			if (cfg->host_cpu[j] == cpu)
				fail("Duplicate host CPU", NULL);
		cfg->host_cpu[n++] = cpu;
	}
	if (!cfg->count)
		cfg->count = n ? n : HKVM_MAX_CPUS;
	if (cfg->count > HKVM_MAX_CPUS || (n && n != cfg->count))
		fail("Expected 1-8 vCPUs and one host CPU per vCPU", NULL);
	if (!n)
		for (unsigned i = 0; i < cfg->count; i++)
			cfg->host_cpu[i] = i;
}

static void configure(struct snapshot *s, struct hkvm_config *cfg, const char *input)
{
	struct stat st;
	struct hkvm_image image;
	int fd = open(input, O_RDONLY | O_CLOEXEC);

	if (fd < 0 || fstat(fd, &st))
		die(input);
	if (!S_ISREG(st.st_mode) || st.st_size <= 0 ||
	    (unsigned long long)st.st_size != strtoull(value(s, "expected"), NULL, 10))
		fail("Firmware size does not match module", s);
	void *data = mmap(NULL, st.st_size, PROT_READ, MAP_PRIVATE, fd, 0);
	if (data == MAP_FAILED)
		die(input);
	close(fd);
	cfg->seq = s->seq;
	if (ioctl(device_fd, HKVM_CONFIG, cfg))
		die("HKVM_CONFIG");
	read_status(s);
	if (s->seq != cfg->seq + 1)
		fail("Configuration superseded", s);
	prepare_step(s, "check", "check");
	prepare_step(s, "run", "run");
	prepare_step(s, "irq run", "irq-run");
	image = (struct hkvm_image){ s->seq, (uintptr_t)data, st.st_size };
	if (ioctl(device_fd, HKVM_IMAGE, &image))
		die("HKVM_IMAGE");
	munmap(data, st.st_size);
	read_status(s);
	if (s->seq != image.seq + 1 || !field(s, "state", "uploading"))
		fail("Upload superseded", s);
	prepare_step(s, "stage", "stage");
	prepare_step(s, "populate", "populate");
	prepare_step(s, "linux run", "linux-run");
}

static void usage(void)
{
	puts("hosted start [--cpus N] [--pin LIST] [--memory MiB] [--dns IPv4] (from machine/)\n"
	     "hosted verify | log | send [LINE]\n"
	     "hosted run --firmware INPUT --disk IMAGE [--writable] [--dns IPv4]\n"
	     "           [--memory MiB] [--cpus N] [--pin HOST0,HOST1,...]\n"
	     "hosted prepare --firmware INPUT [--memory MiB] [--cpus N] [--pin LIST]\n"
	     "hosted status | stop | reset | release | console\n"
	     "Default: /dev/hkvm, 512 MiB, 8 CPUs, read-only disk, no network.\n"
	     "Use --device PATH to override the device. INPUT = Image + System.map + guest.dtb.");
}

int main(int argc, char **argv)
{
	static const struct option opts[] = {
		{"device", 1, NULL, 'D'}, {"firmware", 1, NULL, 'f'},
		{"disk", 1, NULL, 'd'}, {"writable", 0, NULL, 'w'},
		{"cpus", 1, NULL, 'c'}, {"pin", 1, NULL, 'p'},
		{"memory", 1, NULL, 'm'}, {"dns", 1, NULL, 'n'},
		{"help", 0, NULL, 'h'}, {0}
	};
	struct hkvm_config cfg = { .ram_mib = 512 };
	const char *device = HIO_DEVICE, *input = NULL, *path = NULL, *dns = NULL;
	char *pins = NULL;
	bool writable = false, configured = false;
	struct snapshot s;
	int disk = -1, c;
	char server[64];

	if (argc >= 2 && !strcmp(argv[1], "send")) {
		if (argc > 3) fail("Expected one line", NULL);
		console_send(argv[2]);
		return 0;
	}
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
		case 'h': usage(); return 0;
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
		case 'm': cfg.ram_mib = number(optarg); configured = true; break;
		case 'n': dns = optarg; break;
		default: return 2;
		}
	}
	if (optind + 1 != argc)
		fail("Expected one action. See hosted --help", NULL);
	const char *action = argv[optind];
	bool run = !strcmp(action, "run"), prepare = !strcmp(action, "prepare");
	bool status = !strcmp(action, "status");
	bool start = !strcmp(action, "start");
	bool stop = !strcmp(action, "stop");
	if (start) {
		if (input || path || writable || strcmp(device, HIO_DEVICE))
			fail("Use run for custom firmware, disk or device", NULL);
		run = true;
		input = "input";
		writable = !access("persistent", F_OK);
		path = writable ? "../rootfs.ext4" : "../rootfs.squashfs";
		if (!dns && !access("net.dns", F_OK)) {
			FILE *f = fopen("net.dns", "r");
			if (!f || !fgets(server, sizeof(server), f)) fail("Cannot read net.dns", NULL);
			fclose(f);
			server[strcspn(server, "\r\n")] = 0;
			dns = server;
		}
	}
	if ((!run && (path || writable || dns)) || (!run && !prepare && (input || configured)) ||
	    ((run || prepare) && !input) || (run && !path))
		fail("Invalid options for action. See hosted --help", NULL);
	if (!strcmp(action, "console")) {
		if (console_attach()) die("console");
		return 0;
	}
	if (!run && !prepare && !status && strcmp(action, "stop") &&
	    strcmp(action, "reset") && strcmp(action, "release"))
		fail("Unknown action. See hosted --help", NULL);
	topology(&cfg, pins);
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
	}
	if (start) background_start(&device_fd);
	device_fd = open(device, ((run || prepare) ? O_RDWR : status ? O_RDONLY : O_WRONLY)
			 | O_CLOEXEC | O_NONBLOCK);
	if (device_fd < 0 && errno == ENOENT && (status || stop) && !strcmp(device, HIO_DEVICE)) {
		puts("Guest off");
		return 0;
	}
	if (device_fd < 0) die(device);
	read_status(&s);
	if (status) {
		fputs(s.line, stdout);
		return 0;
	}
	if (run || prepare) {
		if (!field(&s, "vm", "empty") || (!field(&s, "state", "idle") &&
		    !field(&s, "state", "done")))
			fail("Backend busy or staged. Release before reconfiguring", &s);
		configure(&s, &cfg, input);
		prepare_step(&s, "linux boot dry", "linux-boot-dry");
		if (prepare) {
			fputs(s.line, stdout);
			return 0;
		}
		if (machine_run(device_fd, disk, s.seq))
			die("VMM device loop");
		read_status(&s);
		fprintf(stderr, "%s", s.line);
		return field(&s, "exit_reason", "stopped") || field(&s, "rc", "0") ? 0 : 1;
	}
	if (!strcmp(action, "reset") && (!field(&s, "op", "linux-boot") ||
	    !field(&s, "state", "running") || !field(&s, "vcpu", "running")))
		fail("No running Linux vCPU", &s);
	if (!strcmp(action, "stop") && !field(&s, "state", "queued") &&
	    !field(&s, "state", "running") && !field(&s, "state", "uploading"))
		fail("No active request", &s);
	issue(&s, action);
	close(device_fd);
	if (stop && !strcmp(device, HIO_DEVICE)) wait_shutdown();
	printf("%s accepted seq=%llu\n", action, s.seq + 1);
	return 0;
}
