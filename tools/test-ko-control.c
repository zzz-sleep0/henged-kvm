// SPDX-License-Identifier: GPL-2.0-only
/* Native unit tests of the same control and ownership code used by the KO. */
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "../abi/hosted-memory.h"

struct firmware { unsigned int id; };
static const struct firmware inputs[] = { { 0 }, { 1 }, { 2 } };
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

#define command(text) submit(&state, text, sizeof(text) - 1, enqueue)

static void acquire(struct guest_files *pending, unsigned int count)
{
	unsigned int i;

	assert(!held);
	for (i = 0; i < count; i++) {
		pending->refs[i] = &inputs[i];
		held |= 1U << i;
	}
}

static void test_shutdown_after_stage(void)
{
	struct preflight_state state = {};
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
		assert(!pending.refs[i] && state.staged.refs[i] == &inputs[i]);

	/* The exit path owns the committed references after closing admission. */
	drop_files(&state.staged);
	assert(!held);
	for (i = 0; i < GUEST_FILE_COUNT; i++)
		assert(!state.staged.refs[i]);
}

static void test_populate(bool unload)
{
	struct preflight_state state = {};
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
	finish(&state, &pending, 0);
	assert(state.rc == -ECANCELED && !ram_held && held == 7);
	assert(ram_releases == releases + 3 && !state.staged.ram.g2h);

	assert(!command("populate\n"));
	state.phase = RUNNING;
	acquire_ram(&pending.ram, true);
	finish(&state, &pending, 0);
	assert(!state.rc && state.phase == DONE && !pending.ram.g2h && !pending.ram.h2g);
	assert(command("populate") == -EALREADY);
	assert(!command("check"));
	finish(&state, &pending, 0);
	assert(!state.rc && ram_held && held == 7 && hosted_map_valid(&state.staged.ram));
	assert(state.staged.ram.count == 1 && state.staged.ram.g2h == forward);
	for (i = 0; i < GUEST_FILE_COUNT; i++)
		assert(!pending.refs[i] && state.staged.refs[i] == &inputs[i]);
	if (unload) {
		state.closing = true;
		assert(command("populate") == -ESHUTDOWN);
		drop_files(&state.staged);
	} else {
		assert(!command("release"));
		assert(command("populate") == -ENODATA);
	}
	assert(!ram_held && !held && ram_releases == releases + 4);
	assert(!state.staged.ram.g2h && !state.staged.ram.h2g && !state.staged.ram.count);
	for (i = 0; i < GUEST_FILE_COUNT; i++)
		assert(!state.staged.refs[i]);
}

int main(void)
{
	struct preflight_state state = {};
	struct guest_files pending = {};
	unsigned int i;

	assert(command("") == -EINVAL);
	assert(command("check\0bad") == -EINVAL);
	assert(command("check\n\n") == -EINVAL);
	assert(command("linux run") == -EOPNOTSUPP);
	assert(command("dry") == -EOPNOTSUPP);
	assert(command("stop") == -EALREADY);
	assert(command("release") == -EALREADY);
	queue_rc = -ENODEV;
	assert(command("check") == -ENODEV && state.phase == IDLE);
	queue_rc = 0;
	assert(!command("verify\n") && state.op == OP_VERIFY);
	assert(state.phase == QUEUED && state.rc == -EINPROGRESS);
	assert(command("stage") == -EBUSY);
	assert(!command("linux stop") && cancelled(&state));
	finish(&state, &pending, 0);
	assert(state.phase == DONE && state.rc == -ECANCELED);

	for (i = 0; i <= GUEST_FILE_COUNT; i++) {
		assert(!command("stage") && state.op == OP_STAGE);
		state.phase = RUNNING;
		acquire(&pending, i);
		assert(!command("stop") && state.phase == STOPPING);
		assert(command("release") == -EBUSY);
		finish(&state, &pending, 0);
		assert(!held && !state.staged.refs[0] && state.rc == -ECANCELED);
	}
	assert(!command("stage"));
	acquire(&pending, 2);
	finish(&state, &pending, -EBADMSG);
	assert(!held && !state.staged.refs[0] && state.rc == -EBADMSG);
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
	assert(state.staged.refs[0] && held == 7);
	assert(!command("release") && state.phase == DONE && !state.rc);
	assert(!held && !state.staged.refs[0]);
	assert(!command("stage"));
	acquire(&pending, GUEST_FILE_COUNT);
	state.closing = true;
	finish(&state, &pending, 0);
	assert(!held && state.rc == -ECANCELED);
	assert(command("check") == -ESHUTDOWN);
	test_shutdown_after_stage();
	test_populate(false);
	test_populate(true);
	puts("PASS KO commands, admission, cancellation, staging, RAM population, release and shutdown");
	return 0;
}
