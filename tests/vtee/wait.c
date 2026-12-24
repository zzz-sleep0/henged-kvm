// SPDX-License-Identifier: GPL-2.0-only
#include "vtee.h"
#include <assert.h>
#include <stdio.h>
#ifdef HOSTED_REFERENCE
#include "loader/ko-hosted/events.h"
#endif

static void expect(struct vtee *vm, unsigned op, uint64_t value,
                   enum vtee_status status, uint64_t result)
{
    struct vtee_reply r = vt_submit(vm, op, value);
    assert(r.status == status && r.value == result);
}

static void matrix(void)
{
    unsigned n = 0;
    for (unsigned bits = 0; bits < 64; ++bits) {
        bool latch = bits & 1, pending = bits & 2, mask = bits & 4;
        bool timed = bits & 8, device = bits & 16, irq_only = bits & 32;
        for (unsigned deadline = 9; deadline <= 11; ++deadline) {
            struct vtee vm;
            vt_init(&vm);
            assert(vt_tick(&vm, 10));
            expect(&vm, VT_MASK_IRQ, mask, VT_OK, 0);
            if (latch)
                expect(&vm, VT_SIGNAL_LOCAL, 0, VT_OK, 0);
            if (device)
                assert(vt_device_line(&vm, pending));
            else
                expect(&vm, VT_ENABLE_TIMER, pending, VT_OK, 0);
            unsigned op = irq_only ? (timed ? VT_WAIT_IRQ_UNTIL : VT_WAIT_IRQ)
                                   : (timed ? VT_WAIT_EVENT_UNTIL : VT_WAIT_EVENT);
            unsigned reason = (latch && !irq_only ? VT_READY_LOCAL : 0) |
                              (pending ? VT_READY_IRQ : 0) |
                              (timed && deadline <= 10 ? VT_READY_TIMEOUT : 0);
            struct vtee_reply r = vt_submit(&vm, op, timed ? deadline : 0);
            assert(r.status == (reason ? VT_OK : VT_WOULD_WAIT) && r.value == reason);
            struct vtee_report view = vt_report(&vm);
            assert(view.event_latched == (irq_only && latch));
            assert(view.irq_asserted == (pending && !mask) && view.ticks == 10);
#ifdef HOSTED_REFERENCE
            if (!irq_only && !device) {
                struct hosted_events old = { .event_latch = latch, .pending = pending,
                                             .irq_masked = mask };
                bool ready = hosted_wfe_ready(&old, 10, timed, deadline);
                assert(ready == (r.status == VT_OK) && old.event_latch == view.event_latched);
            }
#endif
            ++n;
        }
    }
    printf("PASS %u wait combinations\n", n);
#ifdef HOSTED_REFERENCE
    puts("PASS 48 comparisons with Hosted hosted_wfe_ready");
#endif
}

int main(void)
{
    struct vtee a, b;
    vt_init(&a);
    vt_init(&b);
    expect(&a, VT_SIGNAL_LOCAL, 0, VT_OK, 0);
    expect(&a, VT_SIGNAL_LOCAL, 0, VT_OK, 0);
    expect(&b, VT_WAIT_EVENT, 0, VT_WOULD_WAIT, 0);
    expect(&a, VT_WAIT_EVENT, 1, VT_BAD_VALUE, 0);
    assert(vt_lifecycle(&a, VT_HOST_STOP));
    expect(&a, VT_WAIT_EVENT, 0, VT_PAUSED, 0);
    assert(vt_lifecycle(&a, VT_HOST_RESUME));
    expect(&a, VT_WAIT_IRQ, 0, VT_WOULD_WAIT, 0);
    expect(&a, VT_WAIT_EVENT, 0, VT_OK, VT_READY_LOCAL);
    expect(&a, VT_WAIT_EVENT, 0, VT_WOULD_WAIT, 0);
    expect(&a, VT_SIGNAL_LOCAL, 0, VT_OK, 0);
    expect(&a, VT_RESET, 0, VT_OK, 0);
    expect(&a, VT_WAIT_EVENT, 0, VT_WOULD_WAIT, 0);
    expect(&a, VT_WAIT_IRQ_UNTIL, UINT64_MAX, VT_WOULD_WAIT, 0);
    assert(vt_tick(&a, UINT64_MAX));
    expect(&a, VT_WAIT_IRQ_UNTIL, UINT64_MAX, VT_OK, VT_READY_TIMEOUT);
    expect(&a, VT_OFF, 0, VT_OK, 0);
    expect(&a, VT_SIGNAL_LOCAL, 0, VT_STOPPED, 0);
    puts("PASS coalescing, instance isolation, validation, pause, reset, max tick and off");
    matrix();
}
