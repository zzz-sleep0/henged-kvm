// SPDX-License-Identifier: GPL-2.0
/* Freestanding BOOTAA64.EFI. Success requires real console and runtime services. */
typedef unsigned long long u64;
typedef unsigned int u32;
typedef unsigned short u16;

struct header {
	u64 signature;
	u32 revision, size, crc, reserved;
};
struct text_output {
	void *reset;
	u64 (*output_string)(struct text_output *, const u16 *);
};
struct runtime_services {
	struct header hdr;
	void *before_reset[10];
	void (*reset_system)(u32 type, u64 status, u64 size, void *data);
};
struct system_table {
	struct header hdr;
	const u16 *vendor;
	u32 revision;
	void *input_handle, *input, *output_handle;
	struct text_output *output;
	void *error_handle, *error;
	struct runtime_services *runtime;
};

u64 efi_main(void *image, struct system_table *system)
{
	if (!image || !system || system->hdr.signature != 0x5453595320494249ULL ||
	    !system->output || !system->runtime ||
	    system->runtime->hdr.signature != 0x56524553544e5552ULL)
		return (1ULL << 63) | 2;
	if (system->output->output_string(system->output, L"Sparse-Henge BOOTAA64.EFI OK\r\n"))
		return (1ULL << 63) | 7;
	system->runtime->reset_system(2 /* EfiResetShutdown */, 0, 0, (void *)0);
	return (1ULL << 63) | 21;
}
