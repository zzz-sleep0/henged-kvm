// SPDX-License-Identifier: GPL-2.0-only
/* AArch64 Image loader. The offline mode uses precisely the KO's engine.
 * Guest UART on stdout, diagnostics on stderr. No kernel symbols required.
 */
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <termios.h>
#include <unistd.h>
#include "../../loader/ko-hosted/dbt.h"
#include "board.h"

#define MIB (1U << 20)
#define ALIGNMENT (2 * MIB)
#define DEFAULT_BUDGET 600000000ULL
#define FIRMWARE_BUDGET 1500000000ULL

static volatile sig_atomic_t interrupted;

static void interrupt_run(int sig)
{
	interrupted = sig;
}

static void usage(FILE *f)
{
	fprintf(f,
		"Usage: offline --image Image [--initrd root.cpio] [--append args]\n"
		"       offline --firmware edk2-aarch64-code.fd --vars edk2-arm-vars.fd [--disk esp.img]\n"
		"       [--prepare-only] [--serial]\n"
		"       [--ram MiB] [--budget N] [--slice N] [--until VA]\n"
		"Uncompressed little-endian AArch64 Image, one vCPU, 4 KiB pages.\n"
		"Linux defaults to 64 MiB and 600000000 steps, firmware to 256 MiB and 1500000000.\n"
		"Slice defaults to 1048576 steps. --serial forwards stdin bytes to the guest.\n"
		"Output is the guest console. Status and counters go to stderr.\n");
}

static _Noreturn void fail(const char *why)
{
	fprintf(stderr, "offline: %s\n", why);
	exit(EXIT_FAILURE);
}

static _Noreturn void error_path(const char *path)
{
	perror(path);
	exit(EXIT_FAILURE);
}

static uint64_t number(const char *s, uint64_t max)
{
	char *end;
	uint64_t value;

	errno = 0;
	value = strtoull(s, &end, 0);
	if (*s < '0' || *s > '9' || *end || errno || !value || value > max)
		fail("invalid numeric option");
	return value;
}

static uint64_t little64(const unsigned char *p)
{
	uint64_t v = 0;
	for (unsigned int i = 0; i < 8; i++)
		v |= (uint64_t)p[i] << (8 * i);
	return v;
}

static void big64(unsigned char *p, uint64_t value)
{
	for (unsigned int i = 0; i < 8; i++)
		p[7-i] = value >> (8*i);
}

static FILE *regular(const char *path, unsigned int limit, unsigned int *size)
{
	struct stat st;
	FILE *f = fopen(path, "rb");

	if (!f || fstat(fileno(f), &st))
		error_path(path);
	if (!S_ISREG(st.st_mode) || st.st_size <= 0 || (uint64_t)st.st_size > limit)
		fail("expected a nonempty regular file fitting guest memory");
	*size = st.st_size;
	return f;
}

static void read_blob(FILE *f, unsigned char *p, unsigned int size)
{
	if (fread(p, 1, size, f) != size || fgetc(f) != EOF || ferror(f) || fclose(f))
		fail("short read, changed file length or I/O error");
}

static void linux_image(struct hkvm_dbt_input *in, unsigned char *ram, const char *path,
			const char *initrd, const char *append)
{
	unsigned char header[64];
	unsigned int bytes, dt = in->ram_size - ALIGNMENT, top = dt;
	unsigned char *tree = ram + dt;
	uint64_t offset, size, flags;
	FILE *image = regular(path, dt, &bytes);
	int n;

	if (bytes < sizeof(header) || fread(header, 1, sizeof(header), image) != sizeof(header) ||
	    memcmp(header + 56, "ARM\x64", 4))
		fail("expected an uncompressed AArch64 Linux Image");
	offset = little64(header + 8);
	size = little64(header + 16);
	flags = little64(header + 24);
	if ((flags & 1) || (flags & 6) > 2)
		fail("unsupported Image endianness or page size");
	if (!size)
		offset = 0x80000; /* old Image format */
	if (initrd) {
		unsigned int length;
		FILE *f = regular(initrd, dt, &length);
		top = (dt - length) & ~(ALIGNMENT - 1);
		read_blob(f, ram + top, length);
		memcpy(tree, initrd_dtb, sizeof(initrd_dtb));
		big64(tree + INITRD_START, HKVM_DBT_BASE + top);
		big64(tree + INITRD_END, HKVM_DBT_BASE + top + length);
	} else {
		memcpy(tree, direct_dtb, sizeof(direct_dtb));
	}
	if ((offset & 3) || offset > top || bytes > top - offset || size > top - offset)
		fail("Image and its reserved area must fit below initrd and DTB");
	memcpy(ram + offset, header, sizeof(header));
	read_blob(image, ram + offset + sizeof(header), bytes - sizeof(header));
	big64(tree + (initrd ? INITRD_RAM : DIRECT_RAM), in->ram_size);
	n = snprintf((char *)tree + (initrd ? INITRD_ARGS : DIRECT_ARGS), ARGS_SIZE,
		     "%s%s%s", BOOT_ARGS, *append ? " " : "", append);
	if (n < 0 || (unsigned int)n >= ARGS_SIZE)
		fail("kernel command line too long");
	in->entry_offset = offset;
	in->x0 = HKVM_DBT_BASE + dt;
	in->size = dt + (initrd ? sizeof(initrd_dtb) : sizeof(direct_dtb));
}

static void firmware_image(struct hkvm_dbt_input *in, unsigned char *ram,
			   const char *code, const char *vars, bool disk)
{
	for (unsigned int i = 0; i < 2; i++) {
		unsigned int bytes;
		FILE *f = regular(i ? vars : code, HKVM_DBT_BANK, &bytes);
		if (bytes != HKVM_DBT_BANK)
			fail("expected a full 64 MiB pflash bank");
		read_blob(f, ram + i * HKVM_DBT_BANK, bytes);
	}
	unsigned int length = disk ? sizeof(disk_dtb) : sizeof(firmware_dtb);
	memcpy(ram + HKVM_DBT_FLASH, disk ? disk_dtb : firmware_dtb, length);
	big64(ram + HKVM_DBT_FLASH + (disk ? DISK_RAM : FIRMWARE_RAM), in->ram_size);
	in->size = HKVM_DBT_FLASH + length;
}

static const char *reason(unsigned int code)
{
	static const char *const names[] = {
		"prepared", "budget", "unsupported", "fetch", "data", "sysreg", "state",
		"wfi", "wfe", "hvc", "smc", "svc", "brk", "mmu", "breakpoint", "stopped",
		"poweroff", "reboot",
	};
	return code < sizeof(names)/sizeof(names[0]) ? names[code] : "unknown";
}

static void status(const struct hkvm_dbt_result *r)
{
	fprintf(stderr, "exit=%s pc=%#llx insn=%#010x info=%#llx fault=%u el=%u steps=%llu\n",
		reason(r->reason), r->pc, r->insn, r->info, r->fault, r->current_el, r->total_steps);
	fprintf(stderr, "prepared=%u prepared_hits=%u translations=%u hits=%u patches=%u "
		"linked_hits=%u invalidations=%u stack_ops=%u rejected=%u\n",
		r->prepared, r->prepared_hits, r->translations, r->hits, r->patches,
		r->linked_hits, r->invalidations, r->stack_ops, r->rejected);
	fprintf(stderr, "native_runs=%llu native_steps=%llu fallback_steps=%llu emit_errors=%llu\n",
		r->generated_runs, r->generated_steps, r->fallback_steps, r->emit_errors);
	fprintf(stderr, "irq=%u aborts=%u el0=%u syscalls=%u uart=%u esr=%#llx far=%#llx\n",
		r->irqs, r->aborts, r->el0_entries, r->syscalls, r->uart_bytes, r->esr, r->far);
}

static void console(const struct hkvm_dbt_result *r, unsigned int *cursor)
{
	unsigned int delta = r->uart_bytes - *cursor;

	if (!delta)
		return;
	if (delta > HKVM_DBT_UART_SIZE) {
		fprintf(stderr, "UART lost %u bytes, reduce --slice\n", delta - HKVM_DBT_UART_SIZE);
		*cursor = r->uart_bytes - HKVM_DBT_UART_SIZE;
	}
	while (*cursor != r->uart_bytes) {
		if (putchar(r->uart[(*cursor)++ % HKVM_DBT_UART_SIZE]) == EOF)
			error_path("stdout");
	}
	if (fflush(stdout))
		error_path("stdout");
}

static struct termios saved_terminal;

static void restore_terminal(void)
{
	tcsetattr(STDIN_FILENO, TCSANOW, &saved_terminal);
}

static void serial_setup(void)
{
	struct termios t;

	if (!isatty(STDIN_FILENO))
		return;
	if (tcgetattr(STDIN_FILENO, &saved_terminal) || atexit(restore_terminal))
		fail("cannot save terminal settings");
	t = saved_terminal;
	t.c_iflag &= ~(ICRNL | INLCR | IGNCR | IXON);
	t.c_lflag &= ~(ECHO | ICANON);
	t.c_cc[VMIN] = 1;
	t.c_cc[VTIME] = 0;
	if (tcsetattr(STDIN_FILENO, TCSANOW, &t))
		error_path("tcsetattr");
}

/* Poll only between bounded RUN slices. Retain a chunk on backpressure. */
static bool serial_input(void *scratch, struct hkvm_dbt_rx *input)
{
	if (!input->size) {
		struct pollfd p = { .fd = STDIN_FILENO, .events = POLLIN };
		int ready = poll(&p, 1, 0);
		ssize_t n;

		if (ready < 0 && errno != EINTR)
			error_path("poll stdin");
		if (ready <= 0)
			return true;
		n = read(STDIN_FILENO, input->data, sizeof(input->data));
		if (n < 0 && (errno == EAGAIN || errno == EINTR))
			return true;
		if (n < 0)
			error_path("read stdin");
		if (!n)
			return false;
		input->size = n;
	}
	int rc = hosted_dbt_receive(scratch, input);
	if (rc == -EAGAIN)
		return true;
	if (rc) {
		errno = -rc;
		error_path("RX");
	}
	input->size = 0;
	return true;
}

int main(int argc, char **argv)
{
	const char *path = NULL, *initrd = NULL, *append = "";
	const char *firmware = NULL, *vars = NULL, *disk = NULL;
	unsigned char *media = NULL;
	bool prepare = false, serial = false;
	struct hkvm_dbt_rx input = {0};
	struct hkvm_dbt_input in = {
		.flags = HKVM_DBT_F_STAGE1 | HKVM_DBT_F_BOARD | HKVM_DBT_F_PREPARE | HKVM_DBT_F_EXCEPTIONS,
		.budget = HKVM_DBT_DEFAULT_STEPS, .ram_size = 0,
	};
	struct hkvm_dbt_slice slice = {0};
	struct hkvm_dbt_result *r = &slice.out;
	unsigned int cursor = 0;
	uint64_t left = 0;
	unsigned char *ram;
	void *scratch = NULL;

	for (int i = 1; i < argc; i++) {
		const char *arg = argv[i];
		if (!strcmp(arg, "--help") || !strcmp(arg, "-h")) {
			usage(stdout);
			return 0;
		}
		if (!strcmp(arg, "--serial")) { serial = true; continue; }
		if (!strcmp(arg, "--prepare-only")) { prepare = true; continue; }
		if (++i == argc)
			fail("option needs a value");
		if (!strcmp(arg, "--image")) path = argv[i];
		else if (!strcmp(arg, "--firmware")) firmware = argv[i];
		else if (!strcmp(arg, "--disk")) disk = argv[i];
		else if (!strcmp(arg, "--vars")) vars = argv[i];
		else if (!strcmp(arg, "--initrd")) initrd = argv[i];
		else if (!strcmp(arg, "--append")) append = argv[i];
		else if (!strcmp(arg, "--ram")) in.ram_size = number(argv[i], HKVM_DBT_MAX_RAM / MIB) * MIB;
		else if (!strcmp(arg, "--slice")) in.budget = number(argv[i], HKVM_DBT_MAX_STEPS);
		else if (!strcmp(arg, "--budget")) left = number(argv[i], UINT64_MAX);
		else if (!strcmp(arg, "--until")) slice.stop_pc = number(argv[i], UINT64_MAX);
		else fail("unknown option, see --help");
	}
	if (!in.ram_size)
		in.ram_size = firmware ? HKVM_DBT_MAX_RAM : HKVM_DBT_DEFAULT_RAM;
	if (!left)
		left = firmware ? FIRMWARE_BUDGET : DEFAULT_BUDGET;
	if (!!path == !!firmware || !!firmware != !!vars || (firmware && (initrd || *append)) ||
	    (disk && !firmware) || (slice.stop_pc & 3) ||
	    in.ram_size < 2 * ALIGNMENT || (in.ram_size & (ALIGNMENT - 1))) {
		usage(stderr);
		return 1;
	}
	if (firmware) in.flags |= HKVM_DBT_F_FIRMWARE;
	ram = calloc(1, hosted_dbt_buffer_size(&in));
	if (!ram)
		error_path("RAM");
	if (firmware) firmware_image(&in, ram, firmware, vars, !!disk);
	else linux_image(&in, ram, path, initrd, append);
	if (hosted_dbt_validate(&in))
		fail("invalid VM parameters");
	signal(SIGINT, interrupt_run);
	signal(SIGTERM, interrupt_run);
	scratch = malloc(hosted_dbt_scratch_size());
	if (!scratch || hosted_dbt_prepare(&in, r, ram, hosted_dbt_buffer_size(&in), scratch))
		fail("cannot prepare VM");
	if (disk) {
		unsigned int size;
		FILE *f = regular(disk, HKVM_DBT_MAX_DISK, &size);

		if (size & 511)
			fail("expected a whole number of 512-byte sectors");
		media = malloc(size);
		if (!media)
			error_path("disk");
		read_blob(f, media, size);
		if (hosted_dbt_attach_disk(scratch, media, size))
			fail("cannot attach disk");
	}
	if (r->total_steps || r->reason || !r->prepared)
		fail("invalid LOAD result");
	if (serial && !prepare) {
		signal(SIGHUP, interrupt_run);
		signal(SIGPIPE, SIG_IGN);
		serial_setup();
	}
	while (left && !interrupted && !prepare) {
		if (serial)
			serial = serial_input(scratch, &input);
		slice.budget = left < in.budget ? (unsigned int)left : in.budget;
		if (hosted_dbt_resume(scratch, slice.budget, slice.stop_pc))
			fail("invalid slice");
		console(r, &cursor);
		if (r->reason != HKVM_DBT_BUDGET)
			break;
		left -= slice.budget;
	}
	status(r);
	free(media);
	free(scratch);
	free(ram);
	if (interrupted) return 128 + interrupted;
	if (prepare) return 0;
	if (slice.stop_pc) return r->reason == HKVM_DBT_BREAKPOINT && r->pc == slice.stop_pc ? 0 : 1;
	return r->reason == HKVM_DBT_POWEROFF ? 0 : r->reason == HKVM_DBT_BUDGET ? 2 : 1;
}
