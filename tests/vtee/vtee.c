// SPDX-License-Identifier: GPL-2.0-only
#include "vtee.h"

#define NS_PER_SECOND UINT64_C(1000000000)
#define MAX_TIMER_NS UINT64_C(2147483647)
#define MAX_WAIT_NS UINT64_C(20000000)

bool vt_init_profile(struct vtee *vm, uint64_t hz, int64_t boot_ns, uint32_t devices)
{
    const uint32_t timer_deps = VT_BIT(VT_TIME) | VT_BIT(VT_IRQ);
    if (!hz || hz > UINT32_MAX || (devices & ~VT_SUPPORTED) ||
        ((devices & VT_BIT(VT_TIMER)) && (devices & timer_deps) != timer_deps))
        return false;
    *vm = (struct vtee){ .running = true, .masked = true, .hz = (uint32_t)hz,
                         .devices = devices, .boot_ns = boot_ns > 0 ? (uint64_t)boot_ns : 0 };
    return true;
}

bool vt_init_clock(struct vtee *vm, uint64_t hz, int64_t boot_ns)
{
    return vt_init_profile(vm, hz, boot_ns, VT_SUPPORTED);
}

static uint32_t cpu_caps(const struct vtee *vm)
{
    uint32_t caps = VT_CPU_TLS | VT_CPU_LOCAL_EVENT;
    if (vm->devices & VT_BIT(VT_TIME))
        caps |= VT_CPU_CYCLES | VT_CPU_TIMED_WAIT;
    if (vm->devices & VT_BIT(VT_IRQ))
        caps |= VT_CPU_IRQ_WAIT;
    return caps;
}

/* Terminal in this serialized model. No deferred work or hardware operation. */
bool vt_revoke(struct vtee *vm, uint32_t device)
{
    if (!vm->running || device >= VT_DEVICE_COUNT || !(vm->devices & VT_BIT(device)))
        return false;
    *vm = (struct vtee){ .revoked = VT_BIT(device), .resets = vm->resets };
    return true;
}

void vt_init(struct vtee *vm)
{
    (void)vt_init_clock(vm, NS_PER_SECOND, 0);
}

void vt_clear(struct vtee *vm)
{
    *vm = (struct vtee){ 0 };
}

/* Host management events stay separate from requests made by the model.
 * Pause freezes virtual time and requests. Device levels may still change. */
bool vt_lifecycle(struct vtee *vm, enum vt_lifecycle event)
{
    if (!vm->running)
        return false;
    switch (event) {
    case VT_HOST_STOP:
        vm->paused = true;
        return true;
    case VT_HOST_RESUME:
        vm->paused = false;
        return true;
    case VT_HOST_RESET:
        if (vm->resets == UINT64_MAX)
            return false;
        *vm = (struct vtee){ .running = true, .masked = true,
                             .devices = vm->devices, .hz = vm->hz, .boot_ns = vm->boot_ns,
                             .paused = vm->paused, .resets = vm->resets + 1 };
        return true;
    case VT_HOST_SHUTDOWN:
        /* Keep final accounting but no queued events or active claims. */
        *vm = (struct vtee){ .ticks = vm->ticks, .resets = vm->resets };
        return true;
    }
    return false;
}

/* Queue contents and coalesced wake notification have independent lifetimes. */
bool vt_console_push(struct vtee *vm, uint8_t byte)
{
    if (!vm->running || !(vm->devices & VT_BIT(VT_CONSOLE)) || vm->count == VT_RX_SIZE)
        return false;
    vm->rx[(vm->head + vm->count) % VT_RX_SIZE] = byte;
    vm->count++;
    vm->rx_kick = (vm->devices & VT_BIT(VT_IRQ)) != 0;
    return true;
}

bool vt_device_line(struct vtee *vm, bool high)
{
    if (!vm->running || !(vm->devices & VT_BIT(VT_IRQ)))
        return false;
    vm->device_line = high;
    return true;
}

struct vtee_report vt_report(const struct vtee *vm)
{
    bool pending = vm->running && vm->enabled && vm->ticks >= vm->compare;
    bool device = vm->running && (vm->device_line || vm->cpu_lines);
    bool console = vm->running && vm->rx_kick;
    bool future = vm->running && !vm->paused && vm->enabled && !pending;
    return (struct vtee_report){
        .version = VT_VERSION, .devices = vm->devices, .revoked = vm->revoked,
        .cpu_caps = vm->running ? cpu_caps(vm) : 0, .timer_active = vm->timer_active,
        .event_latched = vm->event_latch, .running = vm->running && !vm->paused, .paused = vm->paused, .timer_pending = pending,
        .pending_ipis = vm->running ? vm->ipis : 0,
        .device_pending = device, .console_pending = console,
        .console_bytes = vm->running ? vm->count : 0,
        .irq_asserted = (((pending || console || (vm->running && vm->ipis)) && !vm->timer_active) || device)
                        && !vm->masked && !vm->paused,
        .ticks = vm->ticks, .resets = vm->resets,
        .deadline_valid = future, .deadline = future ? vm->compare : 0,
    };
}

/* Hosted 0030/0031. The ns and Hz bounds keep the rounded product in u64. */
static uint64_t ticks_for_ns(uint64_t ns, uint32_t hz)
{
    return (ns * hz + NS_PER_SECOND - 1) / NS_PER_SECOND;
}

uint64_t vt_wait_ns(const struct vtee *vm, uint64_t limit, bool timed, uint64_t deadline)
{
    struct vtee_report r = vt_report(vm);
    if (!r.running || !vm->hz || r.pending_ipis || r.timer_pending || r.device_pending || r.console_pending)
        return 0;
    if (!limit || limit > MAX_WAIT_NS)
        limit = MAX_WAIT_NS;
    if (!timed && !r.deadline_valid)
        return limit;
    if (r.deadline_valid && (!timed || r.deadline < deadline))
        deadline = r.deadline;
    if (deadline <= r.ticks)
        return 0;
    uint64_t ticks = deadline - r.ticks;
    /* Bound the difference before multiplying a possibly distant deadline. */
    if (ticks >= ticks_for_ns(limit, vm->hz))
        return limit;
    return (ticks * NS_PER_SECOND + vm->hz - 1) / vm->hz;
}

bool vt_tick(struct vtee *vm, uint64_t delta)
{
    if (!vm->running || vm->paused || delta > UINT64_MAX - vm->ticks)
        return false;
    vm->ticks += delta;
    return true;
}

/* Device checks precede dispatch. Unknown operations are rejected separately. */
static uint32_t required(uint32_t event)
{
    switch (event) {
    case VT_READ_TIME: case VT_READ_HZ: case VT_READ_CYCLES: case VT_READ_BOOT_NS:
    case VT_WAIT_EVENT_UNTIL:
        return VT_BIT(VT_TIME);
    case VT_WAIT_IRQ_UNTIL:
        return VT_BIT(VT_TIME) | VT_BIT(VT_IRQ);
    case VT_SET_COMPARE: case VT_ENABLE_TIMER: case VT_ARM_NS:
    case VT_CLAIM_TIMER: case VT_COMPLETE_TIMER:
        return VT_BIT(VT_TIMER);
    case VT_READ_IRQ: case VT_MASK_IRQ: case VT_WAIT_IRQ:
        return VT_BIT(VT_IRQ);
    case VT_CONSOLE_RX:
        return VT_BIT(VT_CONSOLE);
    case VT_CLAIM_CONSOLE:
        return VT_BIT(VT_CONSOLE) | VT_BIT(VT_IRQ);
    default:
        return 0;
    }
}

struct vtee_reply vt_submit(struct vtee *vm, uint32_t event, uint64_t value)
{
    struct vtee_reply out = { .status = VT_OK };
    if (!vm->running)
        return (struct vtee_reply){ .status = VT_STOPPED };

    if (vm->paused)
        return (struct vtee_reply){ .status = VT_PAUSED };

    if (event == VT_QUERY_DEVICE) {
        if (value >= VT_DEVICE_COUNT)
            return (struct vtee_reply){ .status = VT_BAD_VALUE };
        if (!(vm->devices & VT_BIT(value)))
            return (struct vtee_reply){ .status = VT_DENIED };
        return out;
    }
    if (event == VT_CPU_CAPS) {
        if (value)
            return (struct vtee_reply){ .status = VT_BAD_VALUE };
        out.value = cpu_caps(vm);
        return out;
    }
    if (required(event) & ~vm->devices)
        return (struct vtee_reply){ .status = VT_DENIED };

    /* Reject malformed requests before changing any state. */
    switch (event) {
    case VT_WAIT_EVENT_UNTIL:
    case VT_WAIT_IRQ_UNTIL:
    case VT_WRITE_TLS:
    case VT_SET_COMPARE:
        break;
    case VT_ARM_NS:
        if (value > MAX_TIMER_NS || ticks_for_ns(value, vm->hz) > UINT64_MAX - vm->ticks)
            return (struct vtee_reply){ .status = VT_BAD_VALUE };
        break;
    case VT_CLAIM_TIMER:
    case VT_ENABLE_TIMER:
    case VT_MASK_IRQ:
        if (value > 1)
            return (struct vtee_reply){ .status = VT_BAD_VALUE };
        break;
    case VT_COMPLETE_TIMER:
        if (value != 1)
            return (struct vtee_reply){ .status = VT_BAD_VALUE };
        break;
    case VT_SIGNAL_LOCAL:
    case VT_WAIT_EVENT:
    case VT_WAIT_IRQ:
    case VT_READ_TLS:
    case VT_READ_TIME:
    case VT_CONSOLE_RX:
    case VT_CLAIM_CONSOLE:
    case VT_READ_HZ:
    case VT_READ_CYCLES:
    case VT_READ_BOOT_NS:
    case VT_READ_IRQ:
    case VT_RESET:
    case VT_OFF:
        if (value)
            return (struct vtee_reply){ .status = VT_BAD_VALUE };
        break;
    default:
        return (struct vtee_reply){ .status = VT_BAD_EVENT };
    }

    switch (event) {
    case VT_CONSOLE_RX:
        if (vm->count) {
            out.value = (uint64_t)vm->rx[vm->head] + 1;
            vm->head = (vm->head + 1) % VT_RX_SIZE;
            vm->count--;
        }
        break;
    case VT_CLAIM_CONSOLE:
        if (!vm->masked && !vm->timer_active && vm->rx_kick) {
            vm->rx_kick = false;
            out.value = 8; /* HOSTED_EVENT_CONSOLE_RX */
        }
        break;
    case VT_READ_HZ: out.value = vm->hz; break;
    case VT_READ_CYCLES: out.value = vm->ticks > INT64_MAX ? 0 : vm->ticks; break;
    case VT_READ_BOOT_NS: out.value = vm->boot_ns; break;
    case VT_ARM_NS:
        /* Replaces any unclaimed deadline; completion of an active claim is separate. */
        vm->compare = value ? vm->ticks + ticks_for_ns(value, vm->hz) : 0;
        vm->enabled = value != 0;
        break;
    case VT_CLAIM_TIMER:
        /* A claim retires this one-shot deadline. A subsequent arm belongs
         * to a new event, even while the previous one is still active. */
        if (value && !vm->masked && !vm->timer_active && vt_report(vm).timer_pending) {
            vm->enabled = false;
            vm->timer_active = true;
            out.value = 1;
        }
        break;
    case VT_COMPLETE_TIMER:
        if (!vm->timer_active)
            return (struct vtee_reply){ .status = VT_BAD_VALUE };
        vm->timer_active = false;
        break;
    case VT_SIGNAL_LOCAL:
        vm->event_latch = true;
        break;
    case VT_WAIT_EVENT:
    case VT_WAIT_EVENT_UNTIL:
    case VT_WAIT_IRQ:
    case VT_WAIT_IRQ_UNTIL: {
        const bool consume = event == VT_WAIT_EVENT || event == VT_WAIT_EVENT_UNTIL;
        const bool timed = event == VT_WAIT_EVENT_UNTIL || event == VT_WAIT_IRQ_UNTIL;
        struct vtee_report r = vt_report(vm);

        /* Readiness is independent of interrupt delivery and never acknowledges a line. */
        if (consume && r.event_latched) {
            out.value |= VT_READY_LOCAL;
            vm->event_latch = false;
        }
        if ((!consume && r.pending_ipis) || r.timer_pending || r.device_pending || r.console_pending)
            out.value |= VT_READY_IRQ;
        if (timed && vm->ticks >= value)
            out.value |= VT_READY_TIMEOUT;
        if (!out.value)
            out.status = VT_WOULD_WAIT;
        break;
    }
    case VT_READ_TLS: out.value = vm->tls; break;
    case VT_WRITE_TLS: vm->tls = value; break;
    case VT_READ_TIME: out.value = vm->ticks; break;
    case VT_SET_COMPARE: vm->compare = value; break;
    case VT_ENABLE_TIMER: vm->enabled = value != 0; break;
    case VT_MASK_IRQ: vm->masked = value != 0; break;
    case VT_READ_IRQ: out.value = vt_report(vm).irq_asserted; break;
    case VT_RESET:
        if (!vt_lifecycle(vm, VT_HOST_RESET))
            return (struct vtee_reply){ .status = VT_BAD_VALUE };
        break;
    case VT_OFF: vt_lifecycle(vm, VT_HOST_SHUTDOWN); break;
    default: return (struct vtee_reply){ .status = VT_BAD_EVENT };
    }
    return out;
}
