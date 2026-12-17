// SPDX-License-Identifier: GPL-2.0-only
/* Native unit tests of the same control and ownership code used by the KO. */
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#include "../abi/hosted-memory.h"

struct firmware { unsigned int id; size_t size; const unsigned char *data; };
static const struct firmware inputs[] = { { .id = 0 }, { .id = 1 }, { .id = 2 } };
struct file { unsigned int refs; };
static bool low_memory, fail_alloc;
static void *allocation;

static struct file *get_file(struct file *file)
{
	assert(!file->refs++);
	return file;
}

static void fput(struct file *file)
{
	assert(file->refs-- == 1);
}

static void *vzalloc(size_t n)
{
	assert(!allocation);
	if (fail_alloc)
		return NULL;
	return allocation = calloc(1, n);
}

static void vfree(void *p)
{
	assert(p && p == allocation);
	free(p);
	allocation = NULL;
}

static bool guest_has_room(unsigned int pages)
{
	assert(pages == 1);
	return !low_memory;
}

static unsigned int held;
static int queue_rc;

static unsigned long long forward[1];
static unsigned int reverse[2], ram_releases;
static bool ram_held;

static void acquire_ram(struct hosted_map *map, bool complete)
{
	assert(!ram_held && !map->g2h && !map->h2g);
	ram_held = true;
	memset(reverse, 0, sizeof(reverse));
	*map = (struct hosted_map){
		.base = HOSTED_GPA_BASE, .capacity = 1, .slots = 2,
		.g2h = forward, .h2g = reverse,
	};
	if (complete)
		assert(!hosted_map_add(map, HOSTED_PAGE_SIZE));
}

static void guest_ram_release(struct hosted_map *map)
{
	if (map->g2h || map->h2g) {
		assert(ram_held && map->g2h == forward && map->h2g == reverse);
		ram_held = false;
		ram_releases++;
	}
	*map = (struct hosted_map){};
}

static void release_firmware(const struct firmware *fw)
{
	unsigned int bit = 1U << fw->id;

	assert(held & bit);
	held &= ~bit;
}

static bool sysfs_streq(const char *buf, const char *word)
{
	size_t len = strlen(word);

	return !strncmp(buf, word, len) && (!buf[len] || !strcmp(buf + len, "\n"));
}

#include "../loader/ko-hosted/control.h"

static int enqueue(void)
{
	return queue_rc;
}

#define command(text) control_write(&state, text, sizeof(text) - 1, NULL, enqueue)

static void acquire(struct guest_files *pending, unsigned int count)
{
	unsigned int i;

	assert(!held);
	for (i = 0; i < count; i++) {
		pending->refs[i] = &inputs[i];
		held |= 1U << i;
	}
}

static void test_vcpu_isolation(void)
{
	struct hosted_vm vm = {};
	unsigned int i;

	hosted_init_vcpus(&vm);
	assert(HOSTED_MAX_VCPUS == 8);
	for (i = 0; i < HOSTED_MAX_VCPUS; i++) {
		struct hosted_vcpu *cpu = &vm.vcpus[i];

		assert(cpu->vm == &vm && cpu->id == i);
		hosted_vcpu_enter(cpu);
		cpu->arch.events.armed = true;
	}
	assert(hosted_send_ipi(&vm, 8, 0) == HOSTED_EINVAL);
	assert(hosted_send_ipi(&vm, 7, 8) == HOSTED_EINVAL);
	assert(!hosted_send_ipi(&vm, 7, 0));
	assert(!hosted_send_ipi(&vm, 7, 0));
	assert(!hosted_send_ipi(&vm, 7, 7));
	assert(!hosted_claim_ipis(&vm.vcpus[0]));
	assert(hosted_claim_ipis(&vm.vcpus[7]) == (129UL << HOSTED_IPI_SHIFT));
	assert(!hosted_claim_ipis(&vm.vcpus[7]));
	assert(!hosted_send_ipi(&vm, 7, 1));
	hosted_vcpu_kick(&vm.vcpus[7], HOSTED_FORCE_STOP);
	assert(hosted_send_ipi(&vm, 7, 1) == HOSTED_EPERM);
	hosted_vcpu_exit(&vm.vcpus[7], 1, GUEST_EXIT_STOPPED);
	for (i = 0; i < 7; i++) {
		assert(vm.vcpus[i].state == HOSTED_VCPU_RUNNING);
		assert(vm.vcpus[i].arch.events.armed);
		assert(vm.vcpus[i].request == HOSTED_FORCE_NONE);
	}
	assert(!hosted_claim_ipis(&vm.vcpus[7]));
	assert(!vm.vcpus[7].arch.events.armed);
	assert(vm.vcpus[7].request == HOSTED_FORCE_STOP);
}

static void test_vm_lifecycle(void)
{
	struct hosted_vm vm = {};
	struct preflight_state state = { .vm = &vm };
	struct guest_files pending = {};

	hosted_init_vcpus(&vm);
	assert(hosted_vm_state(&vm) == HOSTED_VM_EMPTY);
	assert(command("v1 1 stage") == -ESTALE);
	assert(command("v1 18446744073709551616 stage") == -EINVAL);
	assert(command("v1  stage") == -EINVAL);
	assert(command("v1 0 ") == -EINVAL);
	assert(!command("v1 0 stage"));
	assert(state.sequence == 1 && hosted_vm_state(&vm) == HOSTED_VM_EMPTY);
	acquire(&pending, GUEST_FILE_COUNT);
	finish(&state, &pending, 0);
	assert(hosted_vm_state(&vm) == HOSTED_VM_STAGED);
	assert(!command("populate"));
	acquire_ram(&pending.ram, true);
	finish(&state, &pending, 0);
	assert(hosted_vm_state(&vm) == HOSTED_VM_READY);
	assert(command("v1 1 release") == -ESTALE);
	assert(!command("v1 2 linux boot dry"));
	finish(&state, &pending, 0);
	assert(vm.vcpus[0].state == HOSTED_VCPU_IDLE && !vm.vcpus[0].runs);

	assert(!command("v1 3 linux boot"));
	state.phase = RUNNING;
	assert(!running_guest(&state));
	hosted_vcpu_enter(&vm.vcpus[0]);
	assert(running_guest(&state) && vm.vcpus[0].runs == 1);
	vm.vcpus[0].arch.events.armed = true;
	hosted_vcpu_kick(&vm.vcpus[0], HOSTED_FORCE_RESET);
	assert(vm.vcpus[0].request == HOSTED_FORCE_RESET && vm.vcpus[0].arch.events.armed);
	assert(!running_guest(&state) && command("stop") == -EALREADY);
	hosted_vcpu_exit(&vm.vcpus[0], 1, GUEST_EXIT_FORCED_RESET);
	assert(!vm.vcpus[0].arch.events.armed);
	assert(vm.vcpus[0].exit_reason == GUEST_EXIT_FORCED_RESET && state.phase == RUNNING);
	vm.vcpus[0].request = HOSTED_FORCE_NONE;
	hosted_vcpu_enter(&vm.vcpus[0]);
	assert(vm.vcpus[0].exit_reason == GUEST_EXIT_NONE && vm.vcpus[0].runs == 2);
	vm.vcpus[0].arch.events.pending = true;
	assert(!command("v1 4 stop"));
	/* A kick publishes a request, never claims or clears a virtual IRQ. */
	assert(vm.vcpus[0].arch.events.pending && !vm.vcpus[0].arch.events.active);
	assert(vm.vcpus[0].request == HOSTED_FORCE_STOP && !running_guest(&state));
	hosted_vcpu_exit(&vm.vcpus[0], 1, GUEST_EXIT_STOPPED);
	assert(!vm.vcpus[0].arch.events.pending);
	finish(&state, &pending, 0);
	assert(state.rc == -ECANCELED && vm.vcpus[0].state == HOSTED_VCPU_EXITED);
	assert(vm.vcpus[0].request == HOSTED_FORCE_NONE && vm.vcpus[0].exit_reason == GUEST_EXIT_STOPPED);
	assert(!command("release"));
	assert(hosted_vm_state(&vm) == HOSTED_VM_EMPTY && !ram_held && !held);
	assert(vm.vcpus[0].runs == 2 && vm.vcpus[0].exit_reason == GUEST_EXIT_STOPPED);
	hosted_vcpu_enter(&vm.vcpus[0]);
	hosted_vcpu_exit(&vm.vcpus[0], 1, ~0ULL);
	assert(vm.vcpus[0].exit_reason == GUEST_EXIT_INVALID);
	hosted_vcpu_enter(&vm.vcpus[0]);
	hosted_vcpu_exit(&vm.vcpus[0], 0, GUEST_EXIT_FORCED_RESET);
	assert(vm.vcpus[0].exit_reason == GUEST_EXIT_INVALID);
}

static void test_shutdown_after_stage(void)
{
	struct hosted_vm vm = {};
	struct preflight_state state = { .vm = &vm };
	struct guest_files pending = {};
	unsigned int i;

	assert(!command("stage"));
	state.phase = RUNNING;
	acquire(&pending, GUEST_FILE_COUNT);
	state.verified = GUEST_FILE_COUNT;
	finish(&state, &pending, 0);
	assert(state.phase == DONE && !state.rc);

	state.closing = true;
	assert(command("check") == -ESHUTDOWN);
	assert(command("verify") == -ESHUTDOWN);
	assert(command("stage") == -ESHUTDOWN);
	assert(command("populate") == -ESHUTDOWN);
	assert(command("release") == -ESHUTDOWN);
	assert(command("stop") == -ESHUTDOWN);
	assert(state.phase == DONE && state.op == OP_STAGE && !state.rc);
	for (i = 0; i < GUEST_FILE_COUNT; i++)
		assert(!pending.refs[i] && vm.files.refs[i] == &inputs[i]);

	/* The exit path owns the committed references after closing admission. */
	drop_files(&vm.files);
	assert(!held);
	for (i = 0; i < GUEST_FILE_COUNT; i++)
		assert(!vm.files.refs[i]);
}

static void test_populate(bool unload)
{
	struct hosted_vm vm = {};
	struct preflight_state state = { .vm = &vm };
	struct guest_files pending = {};
	unsigned int i, releases = ram_releases;

	assert(command("populate") == -ENODATA);
	assert(!command("stage"));
	acquire(&pending, GUEST_FILE_COUNT);
	finish(&state, &pending, 0);
	assert(!state.rc && held == 7);
	queue_rc = -ENODEV;
	assert(command("populate") == -ENODEV && state.phase == DONE);
	queue_rc = 0;

	/* Allocation failures and late cancellation only dispose of pending RAM. */
	assert(!command("populate") && state.op == OP_POPULATE && state.phase == QUEUED);
	assert(command("populate") == -EBUSY && command("release") == -EBUSY);
	state.phase = RUNNING;
	acquire_ram(&pending.ram, true);
	finish(&state, &pending, -ENOMEM);
	assert(state.rc == -ENOMEM && !ram_held && held == 7);
	/* An empty map also has count == capacity, but cannot be published. */
	assert(!command("populate"));
	finish(&state, &pending, 0);
	assert(state.rc == -ENODATA && !ram_held && held == 7);
	assert(!command("populate"));
	acquire_ram(&pending.ram, false);
	finish(&state, &pending, 0);
	assert(state.rc == -ENODATA && !ram_held && held == 7);
	assert(!command("populate"));
	state.phase = RUNNING;
	acquire_ram(&pending.ram, true);
	assert(!command("stop") && state.phase == STOPPING);
	assert(vm.vcpus[0].request == HOSTED_FORCE_NONE);
	finish(&state, &pending, 0);
	assert(state.rc == -ECANCELED && !ram_held && held == 7);
	assert(vm.vcpus[0].request == HOSTED_FORCE_NONE);
	assert(ram_releases == releases + 3 && !vm.files.ram.g2h);

	assert(!command("populate\n"));
	state.phase = RUNNING;
	acquire_ram(&pending.ram, true);
	finish(&state, &pending, 0);
	assert(!state.rc && state.phase == DONE && !pending.ram.g2h && !pending.ram.h2g);
	assert(command("populate") == -EALREADY);
	assert(!command("check"));
	finish(&state, &pending, 0);
	assert(!state.rc && ram_held && held == 7 && hosted_map_valid(&vm.files.ram));
	assert(vm.files.ram.count == 1 && vm.files.ram.g2h == forward);
	for (i = 0; i < GUEST_FILE_COUNT; i++)
		assert(!pending.refs[i] && vm.files.refs[i] == &inputs[i]);
	if (unload) {
		state.closing = true;
		assert(command("populate") == -ESHUTDOWN);
		drop_files(&vm.files);
	} else {
		assert(!command("release"));
		assert(command("populate") == -ENODATA);
	}
	assert(!ram_held && !held && ram_releases == releases + 4);
	assert(!vm.files.ram.g2h && !vm.files.ram.h2g && !vm.files.ram.count);
	for (i = 0; i < GUEST_FILE_COUNT; i++)
		assert(!vm.files.refs[i]);
}

static const struct guest_file files[] = { { .size = 4 }, { .size = 3 }, { .size = 2 } };
#define chunk(f, pos, str) upload_chunk(&state, &f, files, 9, str, pos, sizeof(str) - 1)

static void test_upload(void)
{
	struct hosted_vm vm = {};
	struct preflight_state state = { .vm = &vm };
	struct guest_files pending = {};
	struct file first = {}, other = {};
	unsigned int i;

	assert(chunk(first, -1, "a") == -EINVAL);
	assert(chunk(first, 1, "a") == -EINVAL);
	assert(chunk(first, 0, "0123456789") == -EFBIG);
	assert(chunk(first, 0, "") == -EINVAL);
	low_memory = true;
	assert(chunk(first, 0, "x") == -ENOMEM);
	low_memory = false;
	fail_alloc = true;
	assert(chunk(first, 0, "x") == -ENOMEM);
	fail_alloc = false;
	assert(!allocation && !first.refs && state.phase == IDLE);
	assert(!chunk(first, 0, "abc"));
	assert(state.phase == UPLOADING && state.op == OP_UPLOAD && first.refs == 1);
	assert(command("stage") == -ENODATA && command("verify") == -ENODATA);
	assert(command("check") == -EBUSY && command("populate") == -EBUSY);
	assert(chunk(other, 0, "x") == -EBUSY && chunk(other, 3, "x") == -EBUSY);
	assert(chunk(first, 0, "x") == -EINVAL && chunk(first, 4, "x") == -EINVAL);
	assert(chunk(first, 3, "defghij") == -EFBIG && state.incoming->received == 3);
	assert(!chunk(first, 3, "defghi") && state.incoming->received == 9);
	assert(chunk(first, 9, "x") == -EFBIG);
	queue_rc = -ENODEV;
	assert(command("stage") == -ENODEV && state.phase == UPLOADING);
	queue_rc = 0;
	assert(!command("stage"));
	assert(chunk(first, 9, "x") == -EBUSY);
	take_upload(&state, &pending);
	assert(!first.refs && !other.refs && !state.incoming && pending.upload);
	state.phase = RUNNING;
	for (i = 0; i < GUEST_FILE_COUNT; i++) {
		pending.refs[i] = &pending.upload->views[i];
		assert(pending.refs[i]->size == files[i].size);
	}
	finish(&state, &pending, 0);
	assert(!state.rc && !pending.upload && vm.files.upload == allocation);
	assert(!memcmp(vm.files.refs[0]->data, "abcd", 4));
	assert(!memcmp(vm.files.refs[1]->data, "efg", 3));
	assert(!memcmp(vm.files.refs[2]->data, "hi", 2));
	assert(chunk(first, 0, "x") == -EALREADY);
	assert(!command("release") && !allocation);

	for (i = 0; i < 3; i++) {
		assert(!chunk(first, 0, "abcdefghi"));
		assert(!control_write(&state, i ? "stage" : "verify", i ? 5 : 6, NULL, enqueue));
		if (i == 1)
			assert(!command("stop"));
		take_upload(&state, &pending);
		if (i == 2)
			pending.refs[0] = &pending.upload->views[0];
		finish(&state, &pending, i == 2 ? -EBADMSG : 0);
		assert(state.rc == (i == 2 ? -EBADMSG : i ? -ECANCELED : 0));
		assert(!allocation && !first.refs && !vm.files.refs[0]);
	}
	assert(!chunk(first, 0, "x") && !command("release"));
	assert(!first.refs && !allocation && !state.incoming);
	assert(!chunk(first, 0, "x") && !command("stop"));
	assert(state.rc == -ECANCELED && !first.refs && !allocation && !state.incoming);
	assert(!chunk(other, 0, "x"));
	state.closing = true;
	assert(chunk(other, 1, "y") == -ESHUTDOWN);
	discard_upload(state.incoming);
	assert(!other.refs && !allocation && !held);
}


static void test_probe_commands(void)
{
	struct hosted_vm vm = {};
	struct preflight_state state = { .vm = &vm };
	struct guest_files pending = {};

	queue_rc = 0;
	assert(command("linux run") == -ENODATA && command("linux") == -ENODATA);
	assert(!command("dry") && state.op == OP_DRY && state.phase == QUEUED);
	assert(command("run") == -EBUSY);
	finish(&state, &pending, 0);
	assert(state.phase == DONE && !state.rc && state.op == OP_DRY);
	assert(!command("run") && state.op == OP_RUN && state.phase == QUEUED);
	finish(&state, &pending, 0);
	assert(state.phase == DONE && !state.rc && state.op == OP_RUN);
	assert(!command("irq run") && state.op == OP_IRQ_RUN &&
	       state.phase == QUEUED);
	finish(&state, &pending, 0);
	assert(state.phase == DONE && !state.rc && state.op == OP_IRQ_RUN);
}

int main(void)
{
	struct hosted_vm vm = {};
	struct preflight_state state = { .vm = &vm };
	struct guest_files pending = {};
	unsigned int i;

	assert(command("") == -EINVAL);
	assert(command("check\0bad") == -EINVAL);
	assert(command("check\n\n") == -EINVAL);
	assert(command("linux run") == -ENODATA);
	assert(command("linux dry") == -ENODATA);
	assert(command("linux") == -ENODATA);
	assert(command("linux boot") == -ENODATA);
	assert(command("linux boot dry") == -ENODATA);
	assert(command("stop") == -EALREADY);
	assert(command("release") == -EALREADY);
	queue_rc = -ENODEV;
	assert(command("check") == -ENODEV && state.phase == IDLE);
	queue_rc = 0;
	assert(!command("verify\n") && state.op == OP_VERIFY);
	assert(state.phase == QUEUED && state.rc == -EINPROGRESS);
	assert(command("stage") == -EBUSY);
	assert(!command("linux stop") && cancelled(&state));
	assert(vm.vcpus[0].request == HOSTED_FORCE_NONE);
	finish(&state, &pending, 0);
	assert(state.phase == DONE && state.rc == -ECANCELED);
	assert(vm.vcpus[0].request == HOSTED_FORCE_NONE);

	for (i = 0; i <= GUEST_FILE_COUNT; i++) {
		assert(!command("stage") && state.op == OP_STAGE);
		state.phase = RUNNING;
		acquire(&pending, i);
		assert(!command("stop") && state.phase == STOPPING);
		assert(command("release") == -EBUSY);
		finish(&state, &pending, 0);
		assert(!held && !vm.files.refs[0] && state.rc == -ECANCELED);
	}
	assert(!command("stage"));
	acquire(&pending, 2);
	finish(&state, &pending, -EBADMSG);
	assert(!held && !vm.files.refs[0] && state.rc == -EBADMSG);
	queue_rc = -EBUSY;
	assert(command("verify") == -EBUSY && state.rc == -EBADMSG);
	queue_rc = 0;
	assert(!command("stage"));
	acquire(&pending, 1);
	finish(&state, &pending, 0);
	assert(!held && state.rc == -ENODATA);

	assert(!command("stage"));
	acquire(&pending, GUEST_FILE_COUNT);
	state.verified = GUEST_FILE_COUNT;
	finish(&state, &pending, 0);
	assert(!state.rc && held == 7 && !pending.refs[0]);
	assert(command("stage") == -EALREADY);
	assert(command("verify") == -EALREADY);
	assert(!command("check") && state.verified == 0);
	assert(command("release") == -EBUSY);
	finish(&state, &pending, -EOPNOTSUPP);
	assert(vm.files.refs[0] && held == 7);
	assert(!command("release") && state.phase == DONE && !state.rc);
	assert(!held && !vm.files.refs[0]);
	assert(!command("stage"));
	acquire(&pending, GUEST_FILE_COUNT);
	state.closing = true;
	finish(&state, &pending, 0);
	assert(!held && state.rc == -ECANCELED);
	assert(command("check") == -ESHUTDOWN);
	test_shutdown_after_stage();
	test_probe_commands();
	test_upload();
	test_populate(false);
	test_populate(true);
	test_vcpu_isolation();
	test_vm_lifecycle();
	puts("PASS KO commands, admission, upload, cancellation, staging, RAM population, release and shutdown");
	return 0;
}
