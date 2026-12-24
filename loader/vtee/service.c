// SPDX-License-Identifier: GPL-2.0-only
#ifdef __KERNEL__
#include <linux/errno.h>
#else
#include <errno.h>
#endif
#include "service.h"
#include "instances.h"

size_t vt_service_pool_size(void)
{
    return sizeof(struct vt_instances);
}

size_t vt_service_session_size(void)
{
    return sizeof(struct vt_handle);
}

unsigned int vt_service_endpoint_count(struct vt_instances *pool, const struct vt_handle *session)
{
    struct vt_group *g = vt_resolve_group(pool, *session);
    return g ? g->count : 0;
}

void vt_service_close(struct vt_instances *pool, const struct vt_handle *session)
{
    /* Quarantine may already have retired this binding. */
    vt_close(pool, *session);
}

/* The diagnostic machine profile belongs to the service, independent of transport. */
int vt_service_open(struct vt_instances *pool, struct vt_handle *out)
{
    return vt_open_group(pool, VT_MAX_CPUS, 1000000000, 0, VT_SUPPORTED, out)
           ? 0 : -ENOSPC;
}

int vt_service_dispatch(struct vt_instances *pool, const struct vt_handle *session,
                        struct hvtest_msg *m)
{
    struct vt_handle h = *session;
    struct vt_health health;
    struct vt_group *g;
    struct vtee *cpu;
    struct vtee_reply r = { .status = VT_OK };

    if (!vt_check_group(pool, h, &health))
        return -ENODEV;
    if (health.faults)
        return -EIO;
    g = vt_resolve_group(pool, h);
    if (m->cpu >= g->count || m->status || (m->op != HV_REQUEST && m->event))
        return -EINVAL;
    cpu = &g->cpu[m->cpu];
    /* All operations except discovery belong to a specific boot interval. */
    if (m->op != HV_INFO && m->epoch != g->cpu[0].resets)
        return -ESTALE;
    switch (m->op) {
    case HV_INFO:
        if (m->value)
            return -EINVAL;
        r.value = health.online;
        break;
    case HV_START:
        if (m->value)
            return -EINVAL;
        r.status = vt_secondary(g, 0, m->cpu);
        break;
    case HV_REQUEST:
        r = vt_group_submit(g, m->cpu, m->event, m->value);
        break;
    case HV_INPUT:
        if (m->value > 255)
            return -EINVAL;
        if (!vt_console_push(cpu, m->value))
            r.status = VT_DENIED;
        break;
    case HV_IPI:
        if (m->value >= VT_IPI_COUNT)
            return -EINVAL;
        r.status = vt_ipi_send(g, m->cpu, m->value);
        break;
    case HV_CLAIM_IPI:
        if (m->value)
            return -EINVAL;
        r.value = vt_ipi_claim(cpu);
        break;
    case HV_TICK:
        if (!vt_tick(cpu, m->value))
            r.status = VT_DENIED;
        break;
    case HV_PAUSE:
    case HV_RESUME:
    case HV_RESET:
        if (m->cpu || m->value)
            return -EINVAL;
        if (!vt_group_lifecycle(g, m->op == HV_PAUSE ? VT_HOST_STOP :
                                m->op == HV_RESUME ? VT_HOST_RESUME : VT_HOST_RESET))
            r.status = VT_DENIED;
        break;
    case HV_REVOKE:
        if (m->cpu || m->value >= VT_DEVICE_COUNT)
            return -EINVAL;
        if (!vt_group_revoke(g, m->value))
            r.status = VT_DENIED;
        break;
    default:
        return -EINVAL;
    }
    m->epoch = g->cpu[0].resets;
    m->status = r.status;
    m->value = r.value;
    return 0;
}

int vt_service_cpu_line(struct vt_instances *pool, const struct vt_handle *session,
                        unsigned int id, unsigned int line, bool high)
{
    struct vt_group *g = vt_resolve_group(pool, *session);
    struct vtee *cpu;

    if (!g || id >= g->count || id >= VT_MAX_CPUS || line > 1)
        return -EINVAL;
    cpu = &g->cpu[id];
    if (!cpu->running || !(cpu->devices & VT_BIT(VT_IRQ)))
        return -ENODEV;
    if (high)
        cpu->cpu_lines |= VT_BIT(line);
    else
        cpu->cpu_lines &= ~VT_BIT(line);
    return 0;
}

int vt_service_probe_word(struct vt_instances *pool, const struct vt_handle *session,
                          unsigned int id, uint64_t epoch, uint32_t word, bool *timer)
{
    struct hvtest_msg m = { .op = HV_REQUEST, .event = VT_READ_HZ,
                            .cpu = id, .epoch = epoch };
    int rc;

    /* Diagnostic accepts only an A64 WFI hint on a quiescent endpoint.
     * No interpreter loop, code publication, native branch or hardware wait. */
    if (word == 0xd503207fU)
        m.event = VT_WAIT_IRQ;
    rc = vt_service_dispatch(pool, session, &m);
    if (rc)
        return rc;
    if (m.status == VT_PAUSED || m.status == VT_STOPPED)
        return -EBUSY;
    *timer = vt_report(&vt_resolve_group(pool, *session)->cpu[id]).timer_pending;
    if (m.event != VT_WAIT_IRQ)
        return -EOPNOTSUPP;
    return m.status == VT_WOULD_WAIT ? 0 : -EAGAIN;
}

int vt_service_clock(struct vt_instances *pool, const struct vt_handle *session,
                     uint64_t epoch, unsigned int attr, uint64_t *value)
{
    struct hvtest_msg m = { .op = HV_REQUEST, .epoch = epoch };
    int rc;

    switch (attr) {
    case HV_CLOCK_HZ:
        m.event = VT_READ_HZ;
        break;
    case HV_CLOCK_TICKS:
        m.event = VT_READ_TIME;
        break;
    case HV_CLOCK_ADVANCE:
        m.op = HV_TICK;
        m.value = *value;
        break;
    default:
        return -EINVAL;
    }
    rc = vt_service_dispatch(pool, session, &m);
    if (rc)
        return rc;
    if (m.status != VT_OK)
        return -EBUSY;
    *value = m.value;
    return 0;
}
