// SPDX-License-Identifier: GPL-2.0-only
/* Local datagrams model a device queue. The producer cannot touch VM state. */
#define _POSIX_C_SOURCE 200809L
#include "instances.h"
#include <assert.h>
#include <errno.h>
#include <poll.h>
#include <pthread.h>
#include <stdio.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

struct packet { uint64_t seq, sent_ns; };

static uint64_t now(void)
{
    struct timespec ts;
    assert(clock_gettime(CLOCK_MONOTONIC, &ts) == 0);
    return (uint64_t)ts.tv_sec * 1000000000 + ts.tv_nsec;
}

static void *produce(void *arg)
{
    int fd = *(int *)arg;
    for (unsigned i = 1; i <= 8; ++i) {
        struct packet p = { i, now() };
        assert(send(fd, &p, sizeof(p), 0) == sizeof(p));
    }
    return NULL;
}

static uint64_t submit(struct vtee *vm, unsigned op, uint64_t value)
{
    struct vtee_reply r = vt_submit(vm, op, value);
    assert(r.status == VT_OK);
    return r.value;
}

static bool readable(int fd, int timeout)
{
    struct pollfd p = { .fd = fd, .events = POLLIN };
    int n;
    do {
        n = poll(&p, 1, timeout);
    } while (n < 0 && errno == EINTR);
    assert(n >= 0 && (!n || p.revents == POLLIN));
    return n != 0;
}

/* Each socket belongs to one incarnation and reset interval. The serialized
 * owner must rotate the queue after reset, never relabel a buffered socket. */
struct input_queue {
    struct vt_handle target;
    uint64_t resets;
    int fd;
};

static struct input_queue bind_queue(struct vt_instances *pool, struct vt_handle h, int fd)
{
    struct vtee *vm = vt_resolve(pool, h);
    assert(vm);
    return (struct input_queue){ h, vt_report(vm).resets, fd };
}

enum delivery { DELIVERED, STALE_HANDLE, STALE_RESET, REJECTED };

static enum delivery deliver(struct vt_instances *pool, struct input_queue queue)
{
    uint8_t byte;
    assert(recv(queue.fd, &byte, sizeof(byte), MSG_DONTWAIT) == sizeof(byte));
    struct vtee *vm = vt_resolve(pool, queue.target);
    if (!vm)
        return STALE_HANDLE;
    if (vt_report(vm).resets != queue.resets)
        return STALE_RESET;
    return vt_console_push(vm, byte) ? DELIVERED : REJECTED;
}

static void delayed_io(void)
{
    int fd[2];
    struct vt_instances pool = {0};
    struct vt_handle old, fresh;
    assert(socketpair(AF_UNIX, SOCK_DGRAM, 0, fd) == 0);
    assert(vt_open(&pool, 1, 0, VT_SUPPORTED, &old));
    struct input_queue previous = bind_queue(&pool, old, fd[0]);
    assert(send(fd[1], "A", 1, 0) == 1 && readable(fd[0], 3000));
    assert(vt_close(&pool, old));
    assert(vt_open(&pool, 1, 0, VT_SUPPORTED, &fresh));
    assert(fresh.slot == old.slot && fresh.generation != old.generation);
    assert(deliver(&pool, previous) == STALE_HANDLE);
    assert(!readable(fd[0], 0));
    struct input_queue current = bind_queue(&pool, fresh, fd[0]);
    assert(!vt_report(vt_resolve(&pool, fresh)).console_bytes);
    assert(send(fd[1], "B", 1, 0) == 1 && readable(fd[0], 3000));
    assert(deliver(&pool, current) == DELIVERED);
    assert(submit(vt_resolve(&pool, fresh), VT_CONSOLE_RX, 0) == 'B' + 1);
    assert(vt_close(&pool, fresh));
    close(fd[0]);
    close(fd[1]);
    puts("PASS stale socket binding dropped A, new instance received only B");
}

static void reset_io(bool guest)
{
    struct vt_instances pool = {0};
    struct vt_handle a, b;
    int old[2], fresh[2], peer[2];
    assert(vt_open(&pool, 1, 0, VT_SUPPORTED, &a));
    assert(vt_open(&pool, 1, 0, VT_SUPPORTED, &b));
    assert(socketpair(AF_UNIX, SOCK_DGRAM, 0, old) == 0);
    assert(socketpair(AF_UNIX, SOCK_DGRAM, 0, fresh) == 0);
    assert(socketpair(AF_UNIX, SOCK_DGRAM, 0, peer) == 0);
    struct vtee *vm = vt_resolve(&pool, a);
    struct vtee *other = vt_resolve(&pool, b);
    struct input_queue previous = bind_queue(&pool, a, old[0]);
    struct input_queue independent = bind_queue(&pool, b, peer[0]);
    assert(send(old[1], "A", 1, 0) == 1);
    assert(send(peer[1], "X", 1, 0) == 1);
    if (guest)
        submit(vm, VT_RESET, 0);
    else
        assert(vt_lifecycle(vm, VT_HOST_RESET));
    assert(vt_resolve(&pool, a) == vm && vt_report(vm).resets == 1);
    struct input_queue current = bind_queue(&pool, a, fresh[0]);
    assert(send(fresh[1], "B", 1, 0) == 1);
    assert(deliver(&pool, previous) == STALE_RESET);
    assert(!readable(old[0], 0));
    assert(!vt_report(vm).console_pending && !vt_report(vm).console_bytes);
    assert(vt_lifecycle(vm, VT_HOST_STOP));
    assert(vt_lifecycle(vm, VT_HOST_RESUME));
    assert(deliver(&pool, current) == DELIVERED);
    assert(submit(vm, VT_CONSOLE_RX, 0) == 'B' + 1);
    assert(!submit(vm, VT_CONSOLE_RX, 0));
    assert(!vt_report(other).resets && !vt_report(other).console_bytes);
    assert(deliver(&pool, independent) == DELIVERED);
    assert(submit(other, VT_CONSOLE_RX, 0) == 'X' + 1);
    assert(!submit(other, VT_CONSOLE_RX, 0));
    assert(vt_close(&pool, a) && vt_close(&pool, b));
    for (unsigned i = 0; i < 2; ++i) {
        close(old[i]);
        close(fresh[i]);
        close(peer[i]);
    }
    printf("PASS %s reset: discarded A (stale reset), preserved B across pause and X on peer\n",
           guest ? "guest" : "host");
}

int main(void)
{
    delayed_io();
    reset_io(false);
    reset_io(true);
    int fd[2];
    pthread_t thread;
    struct vtee a, b;
    vt_init(&a);
    vt_init(&b);
    submit(&b, VT_MASK_IRQ, 0);
    assert(!submit(&a, VT_READ_IRQ, 0));
    assert(socketpair(AF_UNIX, SOCK_DGRAM, 0, fd) == 0);
    assert(!readable(fd[0], 0));
    assert(!pthread_create(&thread, NULL, produce, &fd[1]));
    assert(readable(fd[0], 3000));
    uint64_t observed = now();
    /* Readiness alone cannot mutate the model without the adapter. */
    assert(!vt_report(&a).device_pending);
    assert(vt_device_line(&a, true));
    assert(!pthread_join(thread, NULL));
    assert(submit(&a, VT_WAIT_IRQ, 0) == VT_READY_IRQ);
    assert(vt_submit(&b, VT_WAIT_IRQ, 0).status == VT_WOULD_WAIT);
    assert(vt_report(&a).device_pending && !submit(&a, VT_READ_IRQ, 0));
    assert(!vt_report(&b).device_pending && !submit(&b, VT_READ_IRQ, 0));
    /* Keep the model masked across a real scheduling interval. */
    struct timespec pause = { .tv_nsec = 2000000 };
    while (nanosleep(&pause, &pause))
        assert(errno == EINTR);
    assert(!submit(&a, VT_READ_IRQ, 0));
    submit(&a, VT_MASK_IRQ, 0);
    assert(submit(&a, VT_READ_IRQ, 0));
    uint64_t visible = now();
    for (unsigned i = 1; i <= 8; ++i) {
        struct packet p;
        assert(submit(&a, VT_READ_IRQ, 0));
        assert(recv(fd[0], &p, sizeof(p), MSG_DONTWAIT) == sizeof(p));
        assert(p.seq == i);
        if (i == 1) {
            assert(p.sent_ns <= observed && observed <= visible);
            printf("first packet: before-send to poll-return %llu us, poll-return to unmasked read %llu us\n",
                   (unsigned long long)((observed - p.sent_ns) / 1000),
                   (unsigned long long)((visible - observed) / 1000));
        }
        assert(vt_device_line(&a, readable(fd[0], 0)));
    }
    assert(!submit(&a, VT_READ_IRQ, 0) && !vt_report(&a).device_pending);
    assert(vt_submit(&a, VT_WAIT_IRQ, 0).status == VT_WOULD_WAIT);
    /* Deliver a real local datagram through the separate console model. */
    const uint8_t bytes[] = {0, 0x41, 0xff};
    uint8_t input[sizeof(bytes)];
    assert(send(fd[1], bytes, sizeof(bytes), 0) == sizeof(bytes));
    assert(readable(fd[0], 3000));
    assert(recv(fd[0], input, sizeof(input), MSG_DONTWAIT) == sizeof(input));
    submit(&a, VT_MASK_IRQ, 1);
    for (unsigned i = 0; i < sizeof(input); i++)
        assert(vt_console_push(&a, input[i]));
    assert(!submit(&a, VT_CLAIM_CONSOLE, 0) && !submit(&a, VT_READ_IRQ, 0));
    assert(vt_report(&a).console_pending && !vt_wait_ns(&a, 0, false, 0));
    assert(!submit(&b, VT_CONSOLE_RX, 0) && !vt_report(&b).console_pending);
    submit(&a, VT_MASK_IRQ, 0);
    assert(submit(&a, VT_CLAIM_CONSOLE, 0) == 8);
    assert(!submit(&a, VT_CLAIM_CONSOLE, 0) && !submit(&a, VT_READ_IRQ, 0));
    for (unsigned i = 0; i < sizeof(input); i++)
        assert(submit(&a, VT_CONSOLE_RX, 0) == (uint64_t)bytes[i] + 1);
    assert(!submit(&a, VT_CONSOLE_RX, 0));
    puts("PASS socket to console, NUL/0xff, masked wake, claim without EOI");
    close(fd[0]);
    close(fd[1]);
    puts("PASS masked burst, 8 ordered datagrams, drain, instance B unchanged");

    submit(&a, VT_SET_COMPARE, 1);
    submit(&a, VT_ENABLE_TIMER, 1);
    assert(vt_tick(&a, 1) && vt_device_line(&a, true));
    assert(vt_device_line(&a, false) && submit(&a, VT_READ_IRQ, 0));
    assert(vt_device_line(&a, true));
    submit(&a, VT_ENABLE_TIMER, 0);
    assert(submit(&a, VT_READ_IRQ, 0));
    assert(vt_device_line(&a, false));
    submit(&a, VT_ENABLE_TIMER, 1);
    assert(submit(&a, VT_CLAIM_TIMER, 1));
    for (unsigned i = 0; i < VT_RX_SIZE; i++)
        assert(vt_console_push(&a, i));
    assert(!vt_console_push(&a, 0xff));
    assert(!submit(&a, VT_CLAIM_CONSOLE, 0));
    assert(vt_submit(&a, VT_CONSOLE_RX, 1).status == VT_BAD_VALUE);
    assert(vt_report(&a).console_bytes == VT_RX_SIZE);
    submit(&a, VT_COMPLETE_TIMER, 1);
    assert(submit(&a, VT_CLAIM_CONSOLE, 0) == 8);
    for (unsigned i = 0; i < VT_RX_SIZE; i++)
        assert(submit(&a, VT_CONSOLE_RX, 0) == i + 1);
    assert(vt_console_push(&a, 0xff));
    submit(&a, VT_RESET, 0);
    assert(!vt_report(&a).console_pending && !vt_report(&a).console_bytes);
    assert(!vt_report(&a).device_pending);
    submit(&a, VT_OFF, 0);
    assert(!vt_device_line(&a, true) && !vt_console_push(&a, 1));
    puts("PASS shared IRQ source independence, reset, stopped input rejection");
}
