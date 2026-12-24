// SPDX-License-Identifier: GPL-2.0-only
/* Offline toy workload. One arithmetic iteration consumes one synthetic tick.
 * Event locations are explicit inputs, not inferred from a guest binary. */
#include "vtee.h"
#include <assert.h>
#include <stdio.h>

enum mode { SINGLE, BATCH, IGNORE_DEADLINE };
struct sample {
    unsigned pos, kind;
    uint64_t time, acc, reply;
    enum vtee_status status;
    bool irq;
};
struct trace {
    struct sample s[24];
    unsigned n, chunks;
};
struct task {
    struct vtee vm;
    struct trace log;
    uint64_t acc;
    unsigned pos;
    bool last_irq, feedback;
    unsigned weight;
};
enum { IRQ_EDGE = 100 };

static void record(struct task *t, unsigned kind, struct vtee_reply reply)
{
    struct vtee_report r = vt_report(&t->vm);
    assert(t->log.n < sizeof(t->log.s) / sizeof(t->log.s[0]));
    t->log.s[t->log.n++] = (struct sample){
        t->pos, kind, r.ticks, t->acc, reply.value, reply.status, r.irq_asserted
    };
    t->last_irq = r.irq_asserted;
}

static uint64_t request(struct task *t, unsigned kind, uint64_t arg)
{
    struct vtee_reply r = vt_submit(&t->vm, kind, arg);
    assert(r.status == VT_OK);
    record(t, kind, r);
    return r.value;
}

static void compute(struct task *t, unsigned end, enum mode mode, unsigned slice)
{
    while (t->pos < end) {
        struct vtee_report r = vt_report(&t->vm);
        unsigned n = end - t->pos;
        assert(r.running && slice);
        if (n > slice)
            n = slice;
        if (mode == SINGLE)
            n = 1;
        if (mode == BATCH && r.deadline_valid && r.deadline - r.ticks < n)
            n = (unsigned)(r.deadline - r.ticks);
        assert(n);
        /* Only arithmetic inside the loop. No vTEE calls. */
        for (unsigned i = 0; i < n; i++) {
            t->pos++;
            t->acc += (uint64_t)t->weight * t->pos;
        }
        t->log.chunks++;
        assert(vt_tick(&t->vm, n));
        if (vt_report(&t->vm).irq_asserted && !t->last_irq) {
            record(t, IRQ_EDGE, (struct vtee_reply){0});
            /* The toy consumer changes its computation after the first edge. */
            if (t->feedback && t->weight == 1)
                t->weight = 2;
        }
    }
}

static struct trace run(enum mode mode, unsigned slice, bool feedback)
{
    struct task t = { .feedback = feedback, .weight = 1 };
    vt_init(&t.vm);
    request(&t, VT_SET_COMPARE, 37);
    request(&t, VT_ENABLE_TIMER, 1);
    request(&t, VT_MASK_IRQ, 0);
    compute(&t, 100, mode, slice);
    request(&t, VT_WRITE_TLS, t.acc);
    t.acc = 0;
    t.acc = request(&t, VT_READ_TLS, 0);
    assert(t.acc == t.log.s[4].acc);
    request(&t, VT_MASK_IRQ, 1);
    request(&t, VT_SET_COMPARE, 127);
    compute(&t, 200, mode, slice);
    assert(vt_report(&t.vm).timer_pending && !vt_report(&t.vm).irq_asserted);
    request(&t, VT_MASK_IRQ, 0);
    assert(request(&t, VT_READ_IRQ, 0) == 1);
    request(&t, VT_SET_COMPARE, 201);
    compute(&t, 10000, mode, slice);
    assert(t.pos == 10000);
    request(&t, VT_OFF, 0);
    assert(!vt_report(&t.vm).running);
    return t.log;
}

static bool same(const struct trace *a, const struct trace *b)
{
    if (a->n != b->n)
        return false;
    for (unsigned i = 0; i < a->n; i++) {
        const struct sample *x = &a->s[i], *y = &b->s[i];
        if (x->pos != y->pos || x->kind != y->kind || x->time != y->time ||
            x->acc != y->acc || x->reply != y->reply ||
            x->status != y->status || x->irq != y->irq)
            return false;
    }
    return true;
}

int main(void)
{
    const unsigned slices[] = {1, 3, 37, 64, 100, 10000};
    struct trace ref = run(SINGLE, 1, false);
    assert(ref.n == 13 && ref.chunks == 10000);
    assert(ref.s[3].kind == IRQ_EDGE && ref.s[3].pos == 37);
    assert(ref.s[8].kind == VT_MASK_IRQ && ref.s[8].pos == 200 && ref.s[8].irq);
    assert(ref.s[11].kind == IRQ_EDGE && ref.s[11].pos == 201);
    for (unsigned i = 0; i < sizeof(slices)/sizeof(slices[0]); i++) {
        struct trace actual = run(BATCH, slices[i], false);
        assert(same(&ref, &actual));
        printf("PASS slice=%u segments=%u observations=%u\n",
               slices[i], actual.chunks, actual.n);
    }
    struct trace bad = run(IGNORE_DEADLINE, 10000, false);
    assert(!same(&ref, &bad) && bad.s[3].pos == 100 && bad.s[11].pos == 10000);
    assert(ref.s[12].acc == 50005000 && bad.s[12].acc == ref.s[12].acc);
    puts("PASS negative control: same sum, late IRQ observations 37->100, 201->10000");
    ref = run(SINGLE, 1, true);
    /* 2 * sum(1..10000) - sum(1..37), resuming at 38. */
    assert(ref.s[12].acc == 100009297);
    for (unsigned i = 0; i < sizeof(slices)/sizeof(slices[0]); i++) {
        struct trace actual = run(BATCH, slices[i], true);
        assert(same(&ref, &actual));
    }
    bad = run(IGNORE_DEADLINE, 10000, true);
    assert(bad.s[12].acc == 100004950);
    puts("PASS event feedback: resume at 38 yields 100009297; late resume yields 100004950");
    return 0;
}
