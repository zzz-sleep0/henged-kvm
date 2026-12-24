// SPDX-License-Identifier: GPL-2.0-only
#include "vtee.h"
#include <assert.h>
#include <stdio.h>
#ifdef HOSTED_REFERENCE
#include "loader/ko-hosted/events.h"
#endif

static uint64_t ok(struct vtee *v, unsigned event, uint64_t value)
{
    struct vtee_reply r = vt_submit(v, event, value);
    assert(r.status == VT_OK);
    return r.value;
}

static void overlap(void)
{
    struct vtee a, b;
    assert(vt_init_clock(&a, 24000000, 123456789));
    assert(vt_init_clock(&b, 1, -1));
    assert(!vt_init_clock(&a, 0, 0));
    assert(!vt_init_clock(&a, UINT64_C(1) << 32, 0));
    assert(ok(&a, VT_READ_HZ, 0) == 24000000);
    assert(ok(&b, VT_READ_BOOT_NS, 0) == 0);
    ok(&a, VT_MASK_IRQ, 0);
    ok(&a, VT_ARM_NS, 42);
    assert(vt_wait_ns(&a, 0, false, 0) == 84);
    assert(vt_wait_ns(&a, 0, true, 1) == 42);
    assert(vt_tick(&a, 2) && ok(&a, VT_CLAIM_TIMER, 1));
    ok(&a, VT_ARM_NS, 1);
    assert(vt_tick(&a, 1) && vt_report(&a).timer_pending);
    ok(&a, VT_ARM_NS, 0);
    assert(!vt_report(&a).timer_pending && vt_report(&a).timer_active);
    ok(&a, VT_ARM_NS, 1);
    assert(vt_tick(&a, 1) && !vt_report(&a).irq_asserted);
    ok(&a, VT_COMPLETE_TIMER, 1);
    assert(vt_report(&a).irq_asserted);
    ok(&a, VT_ARM_NS, 0);
    assert(vt_device_line(&a, true) && !vt_wait_ns(&a, 0, false, 0));
    assert(vt_device_line(&a, false));
    assert(ok(&a, VT_READ_CYCLES, 0) == 4 && ok(&b, VT_READ_TIME, 0) == 0);
    assert(vt_lifecycle(&a, VT_HOST_STOP) && !vt_wait_ns(&a, 0, false, 0));
    assert(vt_lifecycle(&a, VT_HOST_RESET) && vt_lifecycle(&a, VT_HOST_RESUME));
    assert(ok(&a, VT_READ_HZ, 0) == 24000000 && ok(&a, VT_READ_BOOT_NS, 0) == 123456789);
    assert(vt_tick(&a, UINT64_MAX - 1));
    ok(&a, VT_ARM_NS, 1);
    assert(vt_submit(&a, VT_ARM_NS, 42).status == VT_BAD_VALUE);
    assert(vt_report(&a).deadline == UINT64_MAX && vt_report(&a).deadline_valid);
    assert(vt_tick(&a, 1) && vt_report(&a).timer_pending);
    assert(ok(&a, VT_READ_CYCLES, 0) == 0);
    assert(vt_lifecycle(&a, VT_HOST_SHUTDOWN) && !vt_wait_ns(&a, 0, false, 0));
    puts("PASS timer replacement, active claim, clock isolation, reset, overflow and shutdown");
}

#ifdef HOSTED_REFERENCE
static void compare(void)
{
    const uint64_t rates[] = {1, 32768, 24000000, 100000000, 1000000000, UINT32_MAX};
    const uint64_t durations[] = {0, 1, 41, 42, 1000, 19999999, 20000000,
                                  20000001, 2147483647, 2147483648ULL, UINT64_MAX};
    const uint64_t limits[] = {0, 1, 1001, 20000000, UINT64_MAX};
    const uint64_t deadlines[] = {0, 8, 9, 10, 10000, 1000000000000ULL};
    unsigned arms = 0, updates = 0, waits = 0;
    for (unsigned h = 0; h < sizeof rates / sizeof *rates; h++)
    for (unsigned d = 0; d < sizeof durations / sizeof *durations; d++) {
        struct vtee v;
        assert(vt_init_clock(&v, rates[h], 0) && vt_tick(&v, 9));
        struct hosted_events old = { .hz = rates[h] };
        ok(&v, VT_ARM_NS, 1000);
        assert(!hosted_timer_arm(&old, 9, 1000));
        long code = hosted_timer_arm(&old, 9, durations[d]);
        struct vtee_reply r = vt_submit(&v, VT_ARM_NS, durations[d]);
        assert(r.status == (code == HOSTED_OK ? VT_OK : VT_BAD_VALUE));
        assert(vt_report(&v).deadline == old.deadline);
        arms++;
        uint64_t times[] = {9, old.armed ? old.deadline - 1 : 10,
                            old.armed ? old.deadline : 11, old.armed ? old.deadline + 1 : 12};
        for (unsigned t = 0; t < 4; ++t) {
            uint64_t now = times[t];
            assert(vt_tick(&v, now - vt_report(&v).ticks));
            hosted_events_update(&old, now);
            struct vtee_report view = vt_report(&v);
            assert(old.armed == view.deadline_valid && old.pending == view.timer_pending);
            updates++;
            for (unsigned l = 0; l < sizeof limits / sizeof *limits; ++l)
            for (unsigned k = 0; k < sizeof deadlines / sizeof *deadlines; ++k)
            for (unsigned timed = 0; timed < 2; ++timed) {
                assert(vt_wait_ns(&v, limits[l], timed, deadlines[k]) ==
                       hosted_wait_ns(&old, now, limits[l], timed, deadlines[k]));
                waits++;
            }
        }
    }
    printf("PASS Hosted reference: %u arms, %u updates, %u wait budgets\n", arms, updates, waits);
}
#endif

int main(void)
{
    overlap();
#ifdef HOSTED_REFERENCE
    compare();
#endif
}
