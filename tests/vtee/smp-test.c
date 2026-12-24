// SPDX-License-Identifier: GPL-2.0-only
#define _POSIX_C_SOURCE 200809L
#include "smp.h"
#include <assert.h>
#include <pthread.h>
#include <stdio.h>
#include <time.h>
#ifdef HOSTED_REFERENCE
#include "loader/ko-hosted/vm.h"
_Static_assert(HOSTED_IPI_COUNT == VT_IPI_COUNT && HOSTED_IPI_SHIFT == VT_IPI_SHIFT &&
               HOSTED_MAX_VCPUS == VT_MAX_CPUS, "Hosted IPI layout");
static void reference(void)
{
    struct hosted_vm old = {0};
    struct vt_group g;
    assert(vt_group_init(&g, 8, VT_SUPPORTED, 1000));
    unsigned sends = 0, claims = 0;
    for (unsigned id = 0; id < 8; id++) {
        struct hosted_vcpu *o = &old.vcpus[id];
        struct vtee *cpu = &g.cpu[id];
        if (id) {
            assert(hosted_send_ipi(&old, id, 0) == HOSTED_EPERM);
            assert(vt_ipi_send(&g, id, 0) == VT_DENIED);
            assert(vt_secondary(&g, 0, id) == VT_OK);
        }
        o->state = HOSTED_VCPU_RUNNING;
        assert(vt_submit(cpu, VT_MASK_IRQ, 0).status == VT_OK);
        for (unsigned mask = 0; mask < 256; mask++) {
            for (unsigned nr = 0; nr < 8; nr++) {
                if (!(mask & VT_BIT(nr)))
                    continue;
                for (unsigned repeat = 0; repeat < 2; repeat++) {
                    assert(hosted_send_ipi(&old, id, nr) == HOSTED_OK);
                    assert(vt_ipi_send(&g, id, nr) == VT_OK);
                    assert(o->pending_ipis == vt_report(cpu).pending_ipis);
                    sends++;
                }
            }
            assert(hosted_claim_ipis(o) == vt_ipi_claim(cpu));
            assert(!hosted_claim_ipis(o) && !vt_ipi_claim(cpu));
            claims++;
        }
    }
    assert(hosted_send_ipi(&old, 8, 0) == HOSTED_EINVAL && vt_ipi_send(&g, 8, 0) == VT_BAD_VALUE);
    assert(hosted_send_ipi(&old, 0, 8) == HOSTED_EINVAL && vt_ipi_send(&g, 0, 8) == VT_BAD_VALUE);
    printf("PASS Hosted reference: %u IPI sends, %u mask sets on 8 endpoints\n", sends, claims);
}
#endif

static void transitions(void)
{
    struct vt_group g, other;
    assert(!vt_group_init(&g, 0, VT_SUPPORTED, 1));
    assert(!vt_group_init(&g, 9, VT_SUPPORTED, 1));
    assert(!vt_group_init(&g, 2, VT_BIT(VT_TIME), 1));
    assert(vt_group_init(&g, 2, VT_SUPPORTED, 1000));
    assert(vt_group_init(&other, 2, VT_SUPPORTED, 1000));
    assert(vt_secondary(&other, 0, 1) == VT_OK);
    assert(vt_ipi_send(&g, 1, 1) == VT_DENIED);
    assert(vt_secondary(&g, 1, 1) == VT_BAD_VALUE);
    assert(vt_secondary(&g, 0, 2) == VT_BAD_VALUE);
    assert(vt_tick(&g.cpu[0], 17));
    assert(vt_secondary(&g, 0, 1) == VT_OK);
    assert(vt_secondary(&g, 0, 1) == VT_DENIED);
    struct vtee *c = &g.cpu[1];
    assert(vt_report(c).ticks == 17);
    assert(vt_ipi_send(&g, 1, 5) == VT_OK);
    assert(!vt_report(&other.cpu[1]).pending_ipis && !vt_report(&g.cpu[0]).pending_ipis);
    assert(!vt_report(c).irq_asserted && !vt_ipi_claim(c));
    assert(vt_submit(c, VT_WAIT_IRQ, 0).value == VT_READY_IRQ);
    assert(!vt_wait_ns(c, 0, false, 0));
    assert(vt_submit(c, VT_MASK_IRQ, 0).status == VT_OK && vt_report(c).irq_asserted);
    assert(vt_wait_local(c, false, false, 0).status == VT_WOULD_WAIT);
    assert(vt_submit(c, VT_SIGNAL_LOCAL, 0).status == VT_OK);
    assert(vt_device_line(c, true) && vt_console_push(c, 11));
    assert(vt_submit(c, VT_ENABLE_TIMER, 1).status == VT_OK);
    assert(vt_wait_local(c, true, true, 17).value == (1U << 13));
    struct vtee_report r = vt_report(c);
    assert(r.timer_pending && r.console_pending && r.device_pending && r.event_latched);
    assert(vt_submit(c, VT_CLAIM_TIMER, 1).value == 1);
    assert(vt_ipi_send(&g, 1, 7) == VT_OK && !vt_ipi_claim(c));
    assert(vt_submit(c, VT_COMPLETE_TIMER, 1).status == VT_OK);
    assert(vt_group_lifecycle(&g, VT_HOST_STOP));
    assert(vt_ipi_send(&g, 1, 0) == VT_DENIED && !vt_ipi_claim(c));
    assert(vt_group_lifecycle(&g, VT_HOST_RESUME));
    assert(vt_ipi_claim(c) == (1U << 15));
    assert(vt_ipi_send(&g, 1, 3) == VT_OK);
    assert(vt_group_submit(&g, 1, VT_RESET, 1).status == VT_BAD_VALUE);
    assert(vt_report(c).pending_ipis == 8);
    assert(vt_group_submit(&g, 1, VT_RESET, 0).status == VT_OK);
    assert(vt_report(&g.cpu[0]).resets == 1);
    assert(!vt_report(c).running && !vt_report(c).pending_ipis);
    assert(vt_secondary(&g, 0, 1) == VT_OK && !vt_report(c).ticks);
    assert(vt_group_revoke(&g, VT_IRQ) && vt_ipi_send(&g, 1, 0) == VT_DENIED);
    assert(vt_report(&other.cpu[1]).running);
    assert(vt_group_submit(&other, 1, VT_OFF, 0).status == VT_OK);
    assert(!vt_report(&other.cpu[0]).running);
    assert(!vt_report(&other.cpu[1]).running);
    puts("PASS endpoint startup, masked wait, IPI priority, timer gate and group lifecycle");
}

/* Multiple producer threads share one serialized group. A round acknowledges
 * each bit once, so a delayed producer cannot silently skip a round. */
enum { SENDERS = 7, ROUNDS = 1000 };
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t changed = PTHREAD_COND_INITIALIZER;
static struct vt_group group;
static unsigned round_id;
static unsigned published[SENDERS];

static void wait_change(void)
{
    struct timespec limit;
    assert(!clock_gettime(CLOCK_REALTIME, &limit));
    limit.tv_sec += 5;
    assert(!pthread_cond_timedwait(&changed, &lock, &limit));
}

static void *producer(void *arg)
{
    unsigned id = *(unsigned *)arg;
    for (unsigned i = 1; i <= ROUNDS; i++) {
        assert(!pthread_mutex_lock(&lock));
        while (round_id != i)
            wait_change();
        assert(vt_report(&group.cpu[id + 1]).running);
        published[id] = i;
        assert(vt_ipi_send(&group, 0, id) == VT_OK);
        assert(vt_ipi_send(&group, 0, id) == VT_OK);
        assert(!pthread_cond_broadcast(&changed));
        assert(!pthread_mutex_unlock(&lock));
    }
    return NULL;
}

static void concurrent(void)
{
    pthread_t threads[SENDERS];
    unsigned ids[SENDERS];
    assert(vt_group_init(&group, 8, VT_SUPPORTED, 1000));
    assert(vt_submit(&group.cpu[0], VT_MASK_IRQ, 0).status == VT_OK);
    for (unsigned i = 0; i < SENDERS; i++) {
        ids[i] = i;
        assert(vt_secondary(&group, 0, i + 1) == VT_OK);
    }
    for (unsigned i = 0; i < SENDERS; i++)
        assert(!pthread_create(&threads[i], NULL, producer, &ids[i]));
    for (unsigned i = 1; i <= ROUNDS; i++) {
        assert(!pthread_mutex_lock(&lock));
        round_id = i;
        assert(!pthread_cond_broadcast(&changed));
        unsigned seen = 0;
        while (seen != (1U << SENDERS) - 1) {
            while (!vt_report(&group.cpu[0]).irq_asserted)
                wait_change();
            unsigned bits = vt_ipi_claim(&group.cpu[0]) >> VT_IPI_SHIFT;
            assert(bits && !(bits & seen));
            for (unsigned j = 0; j < SENDERS; j++)
                if (bits & VT_BIT(j))
                    assert(published[j] == i);
            seen |= bits;
        }
        assert(!vt_ipi_claim(&group.cpu[0]));
        assert(!pthread_mutex_unlock(&lock));
    }
    for (unsigned i = 0; i < SENDERS; i++)
        assert(!pthread_join(threads[i], NULL));
    printf("PASS %u rounds, %u sends, %u distinct notifications under group lock\n",
           ROUNDS, 2 * ROUNDS * SENDERS, ROUNDS * SENDERS);
}

int main(void)
{
    transitions();
#ifdef HOSTED_REFERENCE
    reference();
#endif
    concurrent();
}
