// SPDX-License-Identifier: GPL-2.0-only
#include "instances.h"
#include <assert.h>
#include <stdio.h>

int main(void)
{
    struct vt_instances pool = {0};
    struct vt_handle a, b, next;
    struct vt_health health;
    assert(!vt_open_group(&pool, 0, 1, 0, VT_SUPPORTED, &a));
    assert(!vt_open_group(&pool, 2, 1, 0, VT_BIT(VT_TIME), &a));
    assert(vt_open_group(&pool, 2, 1, 42, VT_SUPPORTED, &a));
    assert(vt_open_group(&pool, 3, 2, 73, VT_SUPPORTED, &b));
    struct vt_group *g = vt_resolve_group(&pool, a);
    struct vt_group *peer = vt_resolve_group(&pool, b);
    assert(g && peer && !vt_resolve(&pool, a));
    assert(vt_secondary(g, 0, 1) == VT_OK);
    assert(vt_secondary(peer, 0, 2) == VT_OK);
    assert(vt_group_submit(peer, 2, VT_READ_BOOT_NS, 0).value == 73);
    assert(vt_ipi_send(peer, 2, 3) == VT_OK);
    assert(vt_console_push(&peer->cpu[2], 'X'));
    assert(vt_ipi_send(g, 0, 1) == VT_OK && vt_ipi_send(g, 1, 2) == VT_OK);
    assert(vt_group_lifecycle(g, VT_HOST_STOP));
    assert(vt_group_submit(g, 1, VT_RESET, 0).status == VT_PAUSED);
    assert(vt_group_lifecycle(g, VT_HOST_RESUME));
    assert(g->cpu[0].ipis == VT_BIT(1) && g->cpu[1].ipis == VT_BIT(2));
    assert(vt_group_submit(g, 1, VT_RESET, 0).status == VT_OK);
    assert(vt_resolve_group(&pool, a) == g && g->cpu[0].resets == 1);
    assert(!g->cpu[0].ipis && !g->cpu[1].ipis);
    assert(vt_check_group(&pool, a, &health) && !health.faults && health.online == 1);
    assert(vt_secondary(g, 0, 1) == VT_OK);
    assert(vt_group_revoke(g, VT_CONSOLE));
    assert(!g->cpu[0].running && !g->cpu[1].running);
    assert(!vt_group_lifecycle(g, VT_HOST_RESET));
    assert(vt_close(&pool, a));

    assert(vt_open_group(&pool, 2, 1, 0, VT_SUPPORTED, &next));
    assert(next.slot == a.slot && next.generation != a.generation);
    assert(!vt_resolve_group(&pool, a) && !vt_check_group(&pool, a, &health));
    g = vt_resolve_group(&pool, next);
    assert(vt_secondary(g, 0, 1) == VT_OK);
    g->cpu[1].count = VT_RX_SIZE + 1;
    assert(vt_check_group(&pool, next, &health));
    assert(health.faults == VT_BAD_QUEUE && health.affected == VT_BIT(1));
    assert(!vt_resolve_group(&pool, next) && !vt_close(&pool, next));
    assert(vt_open_group(&pool, 2, 1, 0, VT_SUPPORTED, &a));
    assert(a.slot == next.slot && a.generation != next.generation);
    g = vt_resolve_group(&pool, a);
    assert(vt_secondary(g, 0, 1) == VT_OK);
    assert(vt_group_submit(g, 1, VT_OFF, 0).status == VT_OK);
    assert(!g->cpu[0].running && !g->cpu[1].running && vt_close(&pool, a));

    assert(vt_check_group(&pool, b, &health) && !health.faults && health.online == 5);
    assert(!peer->cpu[0].resets && peer->cpu[2].hz == 2);
    assert(vt_group_submit(peer, 2, VT_MASK_IRQ, 0).status == VT_OK);
    assert(vt_ipi_claim(&peer->cpu[2]) == (VT_BIT(3) << VT_IPI_SHIFT));
    assert(vt_group_submit(peer, 2, VT_CONSOLE_RX, 0).value == 'X' + 1);
    assert(vt_close(&pool, b));
    struct vt_handle full[VT_SLOTS];
    for (unsigned i = 0; i < VT_SLOTS; ++i) {
        assert(vt_open_group(&pool, VT_MAX_CPUS, 1, 0, VT_SUPPORTED, &full[i]));
        g = vt_resolve_group(&pool, full[i]);
        for (unsigned id = 1; id < VT_MAX_CPUS; ++id)
            assert(vt_secondary(g, 0, id) == VT_OK);
    }
    assert(!vt_open(&pool, 1, 0, VT_SUPPORTED, &a));
    for (unsigned i = 0; i < VT_SLOTS; ++i) {
        assert(vt_check_group(&pool, full[i], &health) && !health.faults);
        assert(health.online == VT_BIT(VT_MAX_CPUS) - 1);
        assert(vt_close(&pool, full[i]));
    }
    puts("PASS groups: four full groups, capacity shared with single-endpoint API");
    puts("PASS groups: secondary reset/off, revoke, quarantine, slot reuse, peer IPI and RX");
}
