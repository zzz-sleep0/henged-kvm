// SPDX-License-Identifier: GPL-2.0-only
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include "service.h"
#include "instances.h"

_Static_assert(sizeof(struct hvtest_msg) == 32, "unexpected ioctl layout");
static struct vt_instances pool;
static struct vt_handle handle[2];
static int device[2] = {-1, -1};

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #x); exit(1); } } while (0)

static int transfer(int id, struct hvtest_msg *m)
{
    if (device[id] < 0)
        return vt_service_dispatch(&pool, &handle[id], m);
    return ioctl(device[id], HV_IOCTL, m) < 0 ? -errno : 0;
}

static uint64_t expect(int id, unsigned op, unsigned cpu, unsigned event,
                       uint64_t value, uint64_t epoch, int status)
{
    struct hvtest_msg m = { op, cpu, event, 0, value, epoch };
    int rc = transfer(id, &m);
    int actual = rc ? rc : (int)m.status;
    if (actual != status) {
        fprintf(stderr, "fd index %d op %u cpu %u event %u got %d expected %d\n",
                id, op, cpu, event, actual, status);
        exit(1);
    }
    if (!rc)
        CHECK(m.epoch == epoch + (status == VT_OK && (op == HV_RESET ||
              (op == HV_REQUEST && event == VT_RESET))));
    return m.value;
}

static void check_session_lifetime(void)
{
    int original = device[0];
    int alias = dup(original);
    CHECK(alias >= 0);
    expect(0, HV_REQUEST, 0, VT_WRITE_TLS, 42, 0, VT_OK);
    CHECK(!close(original));
    device[0] = alias;
    CHECK(expect(0, HV_REQUEST, 0, VT_READ_TLS, 0, 0, VT_OK) == 42);
    CHECK(!expect(1, HV_REQUEST, 0, VT_READ_TLS, 0, 0, VT_OK));
    CHECK(!close(alias));
    device[0] = open("/dev/henged-vtee", O_RDWR | O_CLOEXEC);
    CHECK(device[0] >= 0);
    CHECK(!expect(0, HV_REQUEST, 0, VT_READ_TLS, 0, 0, VT_OK));
    expect(0, HV_START, 1, 0, 0, 0, VT_OK);
    puts("PASS dup shares state, independent open and reopen start clean");
}

int main(int argc, char **argv)
{
    if (argc > 2 || (argc == 2 && strcmp(argv[1], "--device"))) {
        fprintf(stderr, "usage: %s [--device]\n", argv[0]);
        return 2;
    }
    for (int i = 0; i < 2; i++) {
        if (argc == 2) {
            device[i] = open("/dev/henged-vtee", O_RDWR | O_CLOEXEC);
            if (device[i] < 0) {
                perror("/dev/henged-vtee");
                return 1;
            }
            errno = 0;
            CHECK(ioctl(device[i], HV_IOCTL, NULL) == -1 && errno == EFAULT);
            CHECK(ioctl(device[i], _IO('V', 0x52), 0) == -1 && errno == ENOTTY);
        } else {
            CHECK(vt_service_open(&pool, &handle[i]) == 0);
        }
        CHECK(expect(i, HV_INFO, 0, 0, 0, 0, VT_OK) == 1);
        CHECK(expect(i, HV_REQUEST, 0, VT_READ_HZ, 0, 0, VT_OK) == 1000000000);
        expect(i, HV_START, 1, 0, 0, 0, VT_OK);
        CHECK(expect(i, HV_REQUEST, 1, VT_READ_HZ, 0, 0, VT_OK) == 1000000000);
    }
    CHECK(vt_service_pool_size() == sizeof(pool));
    CHECK(vt_service_session_size() == sizeof(handle[0]));
    if (argc == 2)
        check_session_lifetime();
    expect(0, HV_START, VT_MAX_CPUS, 0, 0, 0, -EINVAL);
    expect(0, HV_INPUT, 1, 0, 256, 0, -EINVAL);
    expect(0, HV_IPI, 1, 0, UINT64_MAX, 0, -EINVAL);
    expect(0, HV_REQUEST, 1, VT_SET_COMPARE, 10, 0, VT_OK);
    expect(0, HV_REQUEST, 1, VT_ENABLE_TIMER, 1, 0, VT_OK);
    expect(0, HV_TICK, 1, 0, 10, 0, VT_OK);
    CHECK(!expect(0, HV_REQUEST, 1, VT_READ_IRQ, 0, 0, VT_OK));
    expect(0, HV_REQUEST, 1, VT_MASK_IRQ, 0, 0, VT_OK);
    CHECK(expect(0, HV_REQUEST, 1, VT_READ_IRQ, 0, 0, VT_OK));
    expect(1, HV_IPI, 1, 0, 2, 0, VT_OK);
    expect(1, HV_INPUT, 1, 0, 'X', 0, VT_OK);
    expect(0, HV_REQUEST, 1, VT_RESET, 0, 0, VT_OK);
    expect(0, HV_START, 1, 0, 0, 1, VT_OK);
    expect(0, HV_INPUT, 1, 0, 'A', 0, -ESTALE);
    expect(0, HV_PAUSE, 0, 0, 0, 1, VT_OK);
    expect(0, HV_INPUT, 1, 0, 'B', 1, VT_OK);
    expect(0, HV_REQUEST, 1, VT_CONSOLE_RX, 0, 1, VT_PAUSED);
    expect(0, HV_RESUME, 0, 0, 0, 1, VT_OK);
    CHECK(expect(0, HV_REQUEST, 1, VT_CONSOLE_RX, 0, 1, VT_OK) == 'B' + 1);
    CHECK(!expect(0, HV_REQUEST, 1, VT_CONSOLE_RX, 0, 1, VT_OK));
    expect(0, HV_RESET, 0, 0, 0, 1, VT_OK);
    expect(0, HV_REVOKE, 0, 0, VT_CONSOLE, 2, VT_OK);
    CHECK(!expect(0, HV_INFO, 0, 0, 0, 2, VT_OK));
    expect(1, HV_REQUEST, 1, VT_MASK_IRQ, 0, 0, VT_OK);
    CHECK(expect(1, HV_CLAIM_IPI, 1, 0, 0, 0, VT_OK) == (VT_BIT(2) << VT_IPI_SHIFT));
    CHECK(expect(1, HV_REQUEST, 1, VT_CONSOLE_RX, 0, 0, VT_OK) == 'X' + 1);
    for (int i = 0; i < 2; i++) {
        if (argc == 2)
            CHECK(!close(device[i]));
        else
            vt_service_close(&pool, &handle[i]);
    }
    if (argc == 1) {
        struct vt_handle next;
        struct hvtest_msg m = { .op = HV_INFO };
        CHECK(vt_open_group(&pool, 2, 1, 0, VT_SUPPORTED, &handle[0]));
        vt_resolve_group(&pool, handle[0])->cpu[0].count = VT_RX_SIZE + 1;
        CHECK(transfer(0, &m) == -EIO);
        CHECK(vt_open_group(&pool, 2, 1, 0, VT_SUPPORTED, &next));
        CHECK(next.slot == handle[0].slot && transfer(0, &m) == -ENODEV);
        CHECK(!vt_close(&pool, handle[0]) && vt_close(&pool, next));
    }
    puts(argc == 2 ? "PASS kernel device ioctl" : "PASS offline service dispatch");
    return 0;
}
