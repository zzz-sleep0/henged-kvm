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

static void due(struct vtee *v)
{
    ok(v, VT_SET_COMPARE, vt_report(v).ticks + 1);
    ok(v, VT_ENABLE_TIMER, 1);
    assert(vt_tick(v, 1));
}

static void matrix(void)
{
    unsigned cases = 0;
    for (unsigned bits = 0; bits < 8; bits++)
    for (unsigned op = 0; op < 2; op++)
    for (unsigned arg = 0; arg < 3; arg++) {
        bool pending = bits & 1, active = bits & 2, masked = bits & 4;
        struct vtee v;
        vt_init(&v);
        ok(&v, VT_MASK_IRQ, 0);
        if (active) {
            due(&v);
            assert(ok(&v, VT_CLAIM_TIMER, 1) == 1);
        }
        if (pending)
            due(&v);
        ok(&v, VT_MASK_IRQ, masked);
        struct vtee_reply r = vt_submit(&v, op ? VT_COMPLETE_TIMER : VT_CLAIM_TIMER, arg);
        struct vtee_report view = vt_report(&v);
        bool invalid = op ? arg != 1 || !active : arg > 1;
        bool claimed = !op && arg == 1 && pending && !active && !masked;
        assert(r.status == (invalid ? VT_BAD_VALUE : VT_OK) && r.value == claimed);
        assert(view.timer_pending == (pending && !claimed));
        assert(view.timer_active == (claimed || (active && !(op && !invalid))));
        assert(view.irq_asserted == (view.timer_pending && !view.timer_active && !masked));
#ifdef HOSTED_REFERENCE
        struct hosted_events old = { .pending = pending, .active = active, .irq_masked = masked };
        long result = op ? hosted_events_eoi(&old, arg) : hosted_events_claim(&old, arg);
        assert(result == (r.status == VT_OK ? (long)r.value : HOSTED_EINVAL));
        assert(old.pending == view.timer_pending && old.active == view.timer_active);
#endif
        cases++;
    }
    printf("PASS %u timer claim/completion cases", cases);
#ifdef HOSTED_REFERENCE
    printf(" against Hosted reference");
#endif
    puts("");
}

int main(void)
{
    struct vtee a, b;
    matrix();
    vt_init(&a);
    vt_init(&b);
    ok(&a, VT_MASK_IRQ, 0);
    due(&a);
    assert(ok(&a, VT_CLAIM_TIMER, 1));
    due(&a);
    assert(!ok(&a, VT_CLAIM_TIMER, 1) && vt_report(&a).timer_pending);
    assert(vt_device_line(&a, true) && vt_report(&a).irq_asserted);
    assert(vt_device_line(&a, false) && !vt_report(&a).irq_asserted);
    assert(vt_lifecycle(&a, VT_HOST_STOP));
    assert(vt_submit(&a, VT_COMPLETE_TIMER, 1).status == VT_PAUSED);
    assert(vt_lifecycle(&a, VT_HOST_RESUME));
    ok(&a, VT_COMPLETE_TIMER, 1);
    assert(vt_report(&a).irq_asserted && ok(&a, VT_CLAIM_TIMER, 1));
    assert(vt_submit(&b, VT_COMPLETE_TIMER, 1).status == VT_BAD_VALUE);
    ok(&a, VT_RESET, 0);
    assert(!vt_report(&a).timer_active && !vt_report(&a).timer_pending);
    assert(!vt_report(&b).resets && !vt_report(&b).ticks);
    puts("PASS overlapping timer, independent device line, pause, reset and second instance");
}
