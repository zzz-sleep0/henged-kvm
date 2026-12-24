// SPDX-License-Identifier: GPL-2.0-only
#include "instances.h"
#include <assert.h>
#include <stdio.h>
#ifdef HOSTED_REFERENCE
#include "abi/hosted-abi.h"
_Static_assert(VT_MEMORY == HOSTED_VHW_MEMORY && VT_TIME == HOSTED_VHW_TIME &&
               VT_TIMER == HOSTED_VHW_TIMER && VT_CONSOLE == HOSTED_VHW_CONSOLE &&
               VT_IRQ == HOSTED_VHW_IRQ && VT_BLOCK == HOSTED_VHW_BLOCK &&
               VT_NET == HOSTED_VHW_NET && VT_DEVICE_COUNT == HOSTED_VHW_COUNT,
               "Hosted device numbering changed");
#endif

static void profiles(void)
{
    unsigned valid = 0;
    for (unsigned mask = 0; mask < 128; mask++) {
        struct vtee vm;
        vt_init(&vm);
        assert(vt_submit(&vm, VT_WRITE_TLS, 123).status == VT_OK);
        bool accepted = vt_init_profile(&vm, 1000, 10, mask);
        bool time = mask & 2, timer = mask & 4, console = mask & 8, irq = mask & 16;
        assert(accepted == (!(mask & 97) && (!timer || (irq && time))));
        if (!accepted) {
            assert(vt_submit(&vm, VT_READ_TLS, 0).value == 123);
            continue;
        }
        valid++;
        for (unsigned id = 0; id < VT_DEVICE_COUNT; id++)
            assert(vt_submit(&vm, VT_QUERY_DEVICE, id).status ==
                   ((mask & VT_BIT(id)) ? VT_OK : VT_DENIED));
        assert(vt_submit(&vm, VT_QUERY_DEVICE, UINT64_MAX).status == VT_BAD_VALUE);
        assert(vt_submit(&vm, VT_CPU_CAPS, 1).status == VT_BAD_VALUE);
        struct vtee_reply caps = vt_submit(&vm, VT_CPU_CAPS, 0);
        assert(caps.status == VT_OK && caps.value == vt_report(&vm).cpu_caps);
        assert(!!(caps.value & VT_CPU_CYCLES) == time);
        assert(!!(caps.value & VT_CPU_IRQ_WAIT) == irq);
        assert(!!(caps.value & VT_CPU_TIMED_WAIT) == time);
        assert(vt_submit(&vm, VT_READ_HZ, 0).status == (time ? VT_OK : VT_DENIED));
        assert(vt_submit(&vm, VT_ARM_NS, 1).status == (timer ? VT_OK : VT_DENIED));
        assert(vt_submit(&vm, VT_READ_IRQ, 0).status == (irq ? VT_OK : VT_DENIED));
        assert(vt_submit(&vm, VT_WAIT_IRQ_UNTIL, 0).status ==
               (irq && time ? VT_OK : VT_DENIED));
        assert(vt_console_push(&vm, 0x55) == console);
        assert(vt_report(&vm).console_pending == (console && irq));
        assert(vt_submit(&vm, VT_CONSOLE_RX, 0).status == (console ? VT_OK : VT_DENIED));
        assert(vt_device_line(&vm, true) == irq);
        assert(vt_lifecycle(&vm, VT_HOST_RESET));
        assert(vt_report(&vm).devices == mask);
        assert(!vt_revoke(&vm, VT_NET) && !vt_revoke(&vm, UINT32_MAX));
        assert(vt_report(&vm).running);
    }
    assert(valid == 10);
    puts("PASS 128 device masks, 10 valid profiles, capability gates and reset");
}

int main(void)
{
    profiles();
    struct vt_instances pool = {0};
    struct vt_handle a, b, h;
    assert(vt_open(&pool, 1, 0, VT_SUPPORTED, &a));
    assert(vt_open(&pool, 2, 0, VT_BIT(VT_TIME), &b));
    struct vtee *v = vt_resolve(&pool, a);
    assert(v && vt_console_push(v, 42) && vt_device_line(v, true));
    assert(vt_submit(v, VT_ARM_NS, 1).status == VT_OK && vt_tick(v, 1));
    assert(vt_report(v).timer_pending && vt_lifecycle(v, VT_HOST_STOP));
    assert(vt_revoke(v, VT_CONSOLE));
    struct vtee_report r = vt_report(v);
    assert(!r.running && !r.paused && r.revoked == VT_BIT(VT_CONSOLE));
    assert(!r.cpu_caps && !r.devices && !r.timer_pending && !r.console_bytes && !r.device_pending);
    assert(!vt_lifecycle(v, VT_HOST_RESET) && !vt_lifecycle(v, VT_HOST_RESUME));
    assert(!vt_console_push(v, 77) && !vt_device_line(v, true));
    assert(vt_submit(v, VT_READ_TLS, 0).status == VT_STOPPED);
    assert(vt_close(&pool, a) && !vt_close(&pool, a));
    assert(vt_open(&pool, 3, 0, VT_SUPPORTED, &h) && h.slot == a.slot);
    assert(!vt_resolve(&pool, a) && !vt_close(&pool, a));
    assert(!vt_resolve(&pool, (struct vt_handle){VT_SLOTS, 1}));
    assert(vt_submit(vt_resolve(&pool, h), VT_CONSOLE_RX, 0).value == 0);
    assert(vt_submit(vt_resolve(&pool, b), VT_READ_HZ, 0).value == 2);
    assert(vt_submit(vt_resolve(&pool, b), VT_CONSOLE_RX, 0).status == VT_DENIED);
    for (unsigned i = 2; i < VT_SLOTS; ++i)
        assert(vt_open(&pool, 1, 0, 0, &h));
    assert(!vt_open(&pool, 1, 0, 0, &h));
    assert(vt_close(&pool, h));
    pool.slots[h.slot].generation = UINT64_MAX;
    assert(!vt_open(&pool, 1, 0, 0, &h));
    puts("PASS terminal revocation, independent instances, stale handles, capacity and wrap");
}
