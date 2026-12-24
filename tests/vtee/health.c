// SPDX-License-Identifier: GPL-2.0-only
#include "smp.h"
#include <assert.h>
#include <stdio.h>

static void retire(struct vt_group *g, unsigned expected, unsigned affected)
{
    struct vt_health before = vt_group_audit(g);
    assert((before.faults & expected) == expected && before.affected == affected);
    struct vt_health h = vt_group_quarantine(g);
    assert(h.faults == before.faults && h.affected == affected && h.online == before.online);
    assert(!g->count && !vt_group_lifecycle(g, VT_HOST_RESUME));
    assert(vt_group_submit(g, 0, VT_RESET, 0).status != VT_OK);
    for (unsigned i = 0; i < VT_MAX_CPUS; i++)
        assert(!vt_report(&g->cpu[i]).running && !vt_console_push(&g->cpu[i], 1));
}

int main(void)
{
    struct vt_group g, peer;
    assert(vt_group_init(&peer, 1, VT_SUPPORTED, 1000));
    assert(vt_group_submit(&peer, 0, VT_WRITE_TLS, 42).status == VT_OK);
    for (unsigned i = 1; i <= VT_MAX_CPUS; i++) {
        assert(vt_group_init(&g, i, VT_SUPPORTED, 1000));
        for (unsigned j = 1; j < i; j++)
            assert(vt_secondary(&g, 0, j) == VT_OK);
        assert(vt_group_lifecycle(&g, VT_HOST_STOP));
        struct vt_health h = vt_group_quarantine(&g);
        assert(!h.faults && h.online == VT_BIT(i) - 1);
        assert(vt_group_lifecycle(&g, VT_HOST_RESUME));
        g.cpu[i-1].head = VT_RX_SIZE;
        retire(&g, VT_BAD_QUEUE, VT_BIT(i-1));
    }
    assert(vt_group_init(&g, 2, VT_SUPPORTED, 1000));
    assert(vt_secondary(&g, 0, 1) == VT_OK);
    g.cpu[1].hz++;
    g.cpu[1].paused = true;
    retire(&g, VT_BAD_PROFILE | VT_BAD_LIFECYCLE, 2);
    assert(vt_group_init(&g, 1, 0, 1000));
    g.cpu[0].ipis = 1;
    g.cpu[0].timer_active = true;
    retire(&g, VT_BAD_TIMER | VT_BAD_IRQ, 1);
    assert(vt_group_init(&g, 1, VT_SUPPORTED, 1000));
    g.count = ~0U;
    assert(vt_ipi_send(&g, VT_MAX_CPUS, 0) == VT_BAD_VALUE);
    assert(!vt_group_lifecycle(&g, VT_HOST_RESET));
    retire(&g, VT_BAD_COUNT, 0);
    assert(vt_group_submit(&peer, 0, VT_READ_TLS, 0).value == 42);
    assert(vt_group_init(&g, 1, VT_SUPPORTED, 1000));
    assert(!vt_group_audit(&g).faults && !vt_report(&g.cpu[0]).ticks);
    assert(vt_group_submit(&g, 0, VT_SIGNAL_LOCAL, 0).status == VT_OK);
    assert(vt_group_submit(&g, 0, VT_MASK_IRQ, 0).status == VT_OK);
    assert(vt_group_submit(&g, 0, VT_ENABLE_TIMER, 1).status == VT_OK);
    assert(vt_group_submit(&g, 0, VT_CLAIM_TIMER, 1).value == 1);
    assert(vt_group_lifecycle(&g, VT_HOST_SHUTDOWN));
    struct vtee_report r = vt_report(&g.cpu[0]);
    assert(!r.timer_active && !r.event_latched && !r.devices && !vt_group_audit(&g).faults);
    puts("PASS health: 6 fault categories, quarantine, peer preservation, cold init and clean shutdown");
    r = vt_report(&peer.cpu[0]);
    printf("MODEL version=%u devices=%u cpu_caps=%u max_cpus=%u group_bytes=%zu\n",
           r.version, r.devices, r.cpu_caps, VT_MAX_CPUS, sizeof(g));
}
