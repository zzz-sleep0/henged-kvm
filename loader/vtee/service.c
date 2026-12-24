// SPDX-License-Identifier: GPL-2.0-only
#ifdef __KERNEL__
#include <linux/errno.h>
#else
#include <errno.h>
#endif
#include "service.h"

/* The diagnostic machine profile belongs to the service, independent of transport. */
int vt_service_open(struct vt_instances *pool, struct vt_handle *out)
{
    return vt_open_group(pool, VT_MAX_CPUS, 1000000000, 0, VT_SUPPORTED, out)
           ? 0 : -ENOSPC;
}

int vt_service_dispatch(struct vt_instances *pool, struct vt_handle h, struct hvtest_msg *m)
{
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
