// SPDX-License-Identifier: GPL-2.0-only
#include "smp.h"

static bool valid_count(const struct vt_group *g)
{
    return g->count && g->count <= VT_MAX_CPUS;
}

/* Caller holds the same group lock as event delivery. Inspect fixed storage
 * only, never index through the queue head or a reported endpoint count. */
struct vt_health vt_group_audit(const struct vt_group *g)
{
    struct vt_health h = {0};
    const struct vtee *boot = &g->cpu[0];
    if (!valid_count(g))
        h.faults |= VT_BAD_COUNT;
    for (unsigned i = 0; i < VT_MAX_CPUS; ++i) {
        const struct vtee *c = &g->cpu[i];
        unsigned f = 0;
        if (c->running) {
            h.online |= VT_BIT(i);
            if (i >= g->count || !boot->running || c->paused != boot->paused || c->revoked)
                f |= VT_BAD_LIFECYCLE;
            if (!c->hz || c->hz != boot->hz || c->devices != boot->devices ||
                (c->devices & ~VT_SUPPORTED) ||
                (g->count > 1 && !(c->devices & VT_BIT(VT_IRQ))) ||
                ((c->devices & VT_BIT(VT_TIMER)) &&
                 (!(c->devices & VT_BIT(VT_TIME)) || !(c->devices & VT_BIT(VT_IRQ)))))
                f |= VT_BAD_PROFILE;
        } else if (c->paused || c->enabled || c->timer_active || c->ipis ||
                   c->device_line || c->cpu_lines || c->count || c->rx_kick || c->event_latch) {
            f |= VT_BAD_LIFECYCLE;
        }
        if (c->count > VT_RX_SIZE || c->head >= VT_RX_SIZE ||
            ((c->count || c->rx_kick) && !(c->devices & VT_BIT(VT_CONSOLE))))
            f |= VT_BAD_QUEUE;
        if ((c->timer_active || c->enabled) && !(c->devices & VT_BIT(VT_TIMER)))
            f |= VT_BAD_TIMER;
        if (c->cpu_lines > 3 || ((c->ipis || c->device_line || c->cpu_lines || c->rx_kick) &&
                                !(c->devices & VT_BIT(VT_IRQ))))
            f |= VT_BAD_IRQ;
        if (f)
            h.affected |= VT_BIT(i);
        h.faults |= f;
    }
    return h;
}

struct vt_health vt_group_quarantine(struct vt_group *g)
{
    struct vt_health h = vt_group_audit(g);
    if (h.faults) {
        for (unsigned i = 0; i < VT_MAX_CPUS; ++i)
            vt_clear(&g->cpu[i]);
        g->count = 0;
    }
    return h;
}

bool vt_group_init(struct vt_group *g, unsigned count, uint32_t profile, uint64_t hz)
{
    return vt_group_init_clock(g, count, profile, hz, 0);
}

bool vt_group_init_clock(struct vt_group *g, unsigned count, uint32_t profile,
                         uint64_t hz, int64_t boot_ns)
{
    if (!count || count > VT_MAX_CPUS || (count > 1 && !(profile & VT_BIT(VT_IRQ))))
        return false;
    if (!vt_init_profile(&g->cpu[0], hz, boot_ns, profile))
        return false;
    for (unsigned i = 1; i < VT_MAX_CPUS; i++)
        vt_clear(&g->cpu[i]);
    g->count = count;
    return true;
}

enum vtee_status vt_secondary(struct vt_group *g, unsigned caller, unsigned target)
{
    struct vtee *boot = &g->cpu[0];
    if (!valid_count(g) || caller || !target || target >= g->count)
        return VT_BAD_VALUE;
    if (!boot->running || boot->paused || g->cpu[target].running)
        return VT_DENIED;
    if (!vt_init_profile(&g->cpu[target], boot->hz, boot->boot_ns, boot->devices))
        return VT_DENIED;
    g->cpu[target].ticks = boot->ticks;
    return VT_OK;
}

enum vtee_status vt_ipi_send(struct vt_group *g, unsigned target, unsigned number)
{
    if (!valid_count(g) || target >= g->count || number >= VT_IPI_COUNT)
        return VT_BAD_VALUE;
    if (!g->cpu[0].running || g->cpu[0].paused)
        return VT_DENIED;
    struct vtee *cpu = &g->cpu[target];
    if (!cpu->running || cpu->paused || !(cpu->devices & VT_BIT(VT_IRQ)))
        return VT_DENIED;
    cpu->ipis |= VT_BIT(number);
    return VT_OK;
}

uint32_t vt_ipi_claim(struct vtee *cpu)
{
    if (!cpu->running || cpu->paused || cpu->masked || cpu->timer_active)
        return 0;
    uint32_t result = (uint32_t)cpu->ipis << VT_IPI_SHIFT;
    cpu->ipis = 0;
    return result;
}

/* Hosted 0040: an accepted IPI takes priority over consuming a local event. */
struct vtee_reply vt_wait_local(struct vtee *cpu, bool accept_ipi, bool timed, uint64_t deadline)
{
    if (timed && cpu->running && !cpu->paused && !(cpu->devices & VT_BIT(VT_TIME)))
        return (struct vtee_reply){ .status = VT_DENIED };
    if (accept_ipi) {
        uint32_t bits = vt_ipi_claim(cpu);
        if (bits)
            return (struct vtee_reply){ .status = VT_OK, .value = bits };
    }
    return vt_submit(cpu, timed ? VT_WAIT_EVENT_UNTIL : VT_WAIT_EVENT, timed ? deadline : 0);
}

struct vtee_reply vt_group_submit(struct vt_group *g, unsigned id, uint32_t event, uint64_t value)
{
    if (!valid_count(g) || id >= g->count)
        return (struct vtee_reply){ .status = VT_BAD_VALUE };
    struct vtee *cpu = &g->cpu[id];
    if (!cpu->running || cpu->paused || (event != VT_RESET && event != VT_OFF))
        return vt_submit(cpu, event, value);
    if (value || !vt_group_lifecycle(g, event == VT_RESET ? VT_HOST_RESET : VT_HOST_SHUTDOWN))
        return (struct vtee_reply){ .status = VT_BAD_VALUE };
    return (struct vtee_reply){ .status = VT_OK };
}

bool vt_group_lifecycle(struct vt_group *g, enum vt_lifecycle event)
{
    if (!valid_count(g) || !vt_lifecycle(&g->cpu[0], event))
        return false;
    for (unsigned i = 1; i < g->count; i++) {
        if (event == VT_HOST_RESET || event == VT_HOST_SHUTDOWN)
            vt_clear(&g->cpu[i]);
        else if (g->cpu[i].running)
            vt_lifecycle(&g->cpu[i], event);
    }
    return true;
}

bool vt_group_revoke(struct vt_group *g, unsigned device)
{
    if (!valid_count(g) || !vt_revoke(&g->cpu[0], device))
        return false;
    for (unsigned i = 1; i < g->count; i++)
        vt_clear(&g->cpu[i]);
    return true;
}
