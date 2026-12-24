// SPDX-License-Identifier: GPL-2.0-only
/* One diagnostic service session per QEMU process. No guest CPU execution. */
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include "api.h"
#include "vtee.h"

static int fd;
static uint64_t epoch;

static uint64_t issue(unsigned op, unsigned event, uint64_t value, unsigned status)
{
    struct hvtest_msg m = { op, 0, event, 0, value, epoch };
    if (ioctl(fd, HV_IOCTL, &m)) {
        perror("vTEE ioctl");
        exit(1);
    }
    if (m.status != status || m.epoch != epoch) {
        fprintf(stderr, "unexpected service status or epoch: %u/%llu\n",
                m.status, (unsigned long long)m.epoch);
        exit(1);
    }
    return m.value;
}

int main(void)
{
    char line[32];
    fd = open("/dev/henged-vtee", O_RDWR | O_CLOEXEC);
    if (fd < 0) {
        perror("vTEE open");
        return 1;
    }
    if (issue(HV_INFO, 0, 0, VT_OK) != 1)
        return 1;
    uint64_t caps = issue(HV_REQUEST, VT_CPU_CAPS, 0, VT_OK);
    uint64_t hz = issue(HV_REQUEST, VT_READ_HZ, 0, VT_OK);
    if (!hz || !(caps & VT_CPU_IRQ_WAIT))
        return 1;
    printf("READY %llu %llu\n", (unsigned long long)caps, (unsigned long long)hz);
    fflush(stdout);
    while (fgets(line, sizeof(line), stdin)) {
        if (!strcmp(line, "stop\n")) {
            issue(HV_PAUSE, 0, 0, VT_OK);
            issue(HV_REQUEST, VT_READ_HZ, 0, VT_PAUSED);
        } else if (!strcmp(line, "cont\n")) {
            issue(HV_RESUME, 0, 0, VT_OK);
            if (issue(HV_REQUEST, VT_READ_HZ, 0, VT_OK) != hz)
                return 1;
        } else if (!strcmp(line, "quit\n")) {
            issue(HV_REQUEST, VT_OFF, 0, VT_OK);
            if (issue(HV_INFO, 0, 0, VT_OK))
                return 1;
        } else {
            return 2;
        }
        fputs(line, stdout);
        fflush(stdout);
    }
    return close(fd) != 0;
}
