// SPDX-License-Identifier: GPL-2.0-only
#include "vtee.h"
#include <assert.h>
#include <stdio.h>
#include <pthread.h>
#include <unistd.h>

static uint64_t send_event(struct vtee *vm, uint32_t kind, uint64_t value)
{
    struct vtee_reply r = vt_submit(vm, kind, value);
    assert(r.status == VT_OK);
    return r.value;
}

/* Labels represent two producers in a replay, not an EFI execution test. */
static void replay_handoff(void)
{
    struct vtee vm = {0};
    assert(vt_submit(&vm, VT_READ_TIME, 0).status == VT_STOPPED);
    vt_init(&vm);
    /* Firmware phase */
    send_event(&vm, VT_WRITE_TLS, 123);
    send_event(&vm, VT_SET_COMPARE, 500);
    send_event(&vm, VT_ENABLE_TIMER, 1);
    assert(vt_tick(&vm, 42));
    struct vtee_report r = vt_report(&vm);
    assert(r.version == VT_VERSION && r.deadline_valid && r.deadline == 500);
    /* Kernel phase: no reinitialization or special handoff call. */
    assert(send_event(&vm, VT_READ_TLS, 0) == 123);
    assert(send_event(&vm, VT_READ_TIME, 0) == 42);
    assert(vt_tick(&vm, r.deadline - r.ticks));
    r = vt_report(&vm);
    assert(!r.deadline_valid && r.timer_pending && !r.irq_asserted);
    send_event(&vm, VT_MASK_IRQ, 0);
    assert(vt_report(&vm).irq_asserted);
    send_event(&vm, VT_SET_COMPARE, UINT64_MAX);
    assert(vt_report(&vm).deadline == UINT64_MAX);
    send_event(&vm, VT_ENABLE_TIMER, 0);
    assert(!vt_report(&vm).deadline_valid);
    send_event(&vm, VT_ENABLE_TIMER, 1);
    assert(vt_tick(&vm, UINT64_MAX - 500));
    assert(!vt_report(&vm).deadline_valid && vt_report(&vm).irq_asserted);
    send_event(&vm, VT_RESET, 0);
    assert(!vt_report(&vm).deadline_valid && !vt_report(&vm).timer_pending);
    send_event(&vm, VT_SET_COMPARE, 1);
    send_event(&vm, VT_ENABLE_TIMER, 1);
    assert(vt_report(&vm).deadline_valid);
    send_event(&vm, VT_OFF, 0);
    assert(!vt_report(&vm).deadline_valid);
    vt_clear(&vm);
    assert(!vt_report(&vm).running && !vt_report(&vm).resets);
    vt_init(&vm);
    assert(!send_event(&vm, VT_READ_TLS, 0));
    puts("PASS synthetic phase handoff, deadline cancellation and storage reuse");
}

static void test_pause(void)
{
    struct vtee vm;
    vt_init(&vm);
    send_event(&vm, VT_WRITE_TLS, 17);
    send_event(&vm, VT_SET_COMPARE, 5);
    send_event(&vm, VT_ENABLE_TIMER, 1);
    send_event(&vm, VT_MASK_IRQ, 0);
    assert(vt_tick(&vm, 4));
    assert(vt_lifecycle(&vm, VT_HOST_STOP));
    assert(!vt_tick(&vm, 1) && !vt_report(&vm).deadline_valid);
    assert(vt_submit(&vm, VT_RESET, 0).status == VT_PAUSED);
    assert(vt_device_line(&vm, true) && !vt_report(&vm).irq_asserted);
    assert(vt_lifecycle(&vm, VT_HOST_RESUME));
    assert(send_event(&vm, VT_READ_TLS, 0) == 17 && vt_report(&vm).ticks == 4);
    assert(vt_report(&vm).irq_asserted && vt_report(&vm).deadline == 5);
    assert(vt_device_line(&vm, false) && vt_tick(&vm, 1));
    assert(vt_report(&vm).timer_pending);
    assert(vt_lifecycle(&vm, VT_HOST_STOP) && vt_lifecycle(&vm, VT_HOST_RESET));
    assert(vt_report(&vm).paused && !vt_report(&vm).timer_pending);
    assert(vt_lifecycle(&vm, VT_HOST_RESUME));
    assert(!send_event(&vm, VT_READ_TLS, 0) && !vt_report(&vm).ticks);
    assert(vt_lifecycle(&vm, VT_HOST_SHUTDOWN));
    assert(!vt_lifecycle(&vm, VT_HOST_RESUME));
    puts("PASS pause freezes ticks, retains device level, reset stays paused, shutdown terminal");
}

int main(void)
{
    struct vtee first, second;
    struct vtee *a = &first, *b = &second;
    test_pause();
    replay_handoff();
    vt_init(a);
    vt_init(b);
    pthread_t self = pthread_self();
    void *host_tls = __builtin_thread_pointer();
    pid_t pid = getpid();
    assert(a && b && a != b);
    send_event(b, VT_WRITE_TLS, 42);
    assert(vt_tick(b, 9));
    for (uint64_t i = 0; i < 100000; i++) {
        send_event(a, VT_WRITE_TLS, UINT64_MAX - i);
        assert(send_event(a, VT_READ_TLS, 0) == UINT64_MAX - i);
        assert(send_event(b, VT_READ_TLS, 0) == 42);
    }
    puts("PASS 100000 interleaved virtual TLS round trips");
    send_event(a, VT_SET_COMPARE, 10);
    send_event(a, VT_ENABLE_TIMER, 1);
    assert(vt_tick(a, 9) && !vt_report(a).timer_pending);
    assert(vt_tick(a, 1) && vt_report(a).timer_pending);
    assert(!send_event(a, VT_READ_IRQ, 0));
    send_event(a, VT_MASK_IRQ, 0);
    assert(send_event(a, VT_READ_IRQ, 0) && !vt_report(b).timer_pending);
    send_event(a, VT_SET_COMPARE, 11);
    assert(!send_event(a, VT_READ_IRQ, 0));
    puts("PASS timer boundary, masking, unmasking and rearm");
    assert(vt_submit(a, UINT32_MAX, 0).status == VT_BAD_EVENT);
    assert(vt_submit(a, VT_OFF, 1).status == VT_BAD_VALUE);
    assert(vt_submit(a, VT_RESET, 1).status == VT_BAD_VALUE);
    assert(vt_submit(a, VT_MASK_IRQ, 2).status == VT_BAD_VALUE);
    assert(!vt_tick(a, UINT64_MAX));
    assert(send_event(a, VT_READ_TIME, 0) == 10);
    assert(send_event(a, VT_READ_TLS, 0) == UINT64_MAX - 99999);
    assert(vt_tick(a, 1) && vt_report(a).irq_asserted);
    puts("PASS invalid requests and clock overflow leave state intact");
    send_event(a, VT_RESET, 0);
    assert(vt_report(a).resets == 1 && !vt_report(a).ticks);
    assert(!send_event(a, VT_READ_TLS, 0) && !vt_report(a).timer_pending);
    send_event(a, VT_OFF, 0);
    assert(!vt_report(a).running && !vt_tick(a, 1));
    assert(vt_submit(a, VT_RESET, 0).status == VT_STOPPED);
    assert(vt_report(b).running && vt_report(b).ticks == 9 && !vt_report(b).resets);
    assert(send_event(b, VT_READ_TLS, 0) == 42);
    assert(host_tls == __builtin_thread_pointer());
    assert(pid == getpid() && pthread_equal(self, pthread_self()));
    puts("PASS reset and off confined to A; B and caller still running");
    vt_clear(a);
    vt_clear(b);
    return 0;
}
