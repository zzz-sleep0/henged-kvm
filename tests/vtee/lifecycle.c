// SPDX-License-Identifier: GPL-2.0-only
#include "vtee.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

int main(void)
{
    struct vtee vm;
    char event[32];
    vt_init(&vm);
    assert(vt_lifecycle(&vm, VT_HOST_STOP)); /* QEMU -S */
    while (scanf("%31s", event) == 1) {
        enum vt_lifecycle op;
        if (!strcmp(event, "STOP")) op = VT_HOST_STOP;
        else if (!strcmp(event, "RESUME")) op = VT_HOST_RESUME;
        else if (!strcmp(event, "RESET")) op = VT_HOST_RESET;
        else if (!strcmp(event, "SHUTDOWN")) op = VT_HOST_SHUTDOWN;
        else return 2;
        if (!vt_lifecycle(&vm, op))
            return 3;
        struct vtee_report r = vt_report(&vm);
        if (r.paused) {
            assert(!vt_tick(&vm, 1));
            assert(vt_submit(&vm, VT_READ_TIME, 0).status == VT_PAUSED);
        }
        printf("%s %u %u %llu\n", event, (unsigned)r.running, (unsigned)r.paused,
               (unsigned long long)r.resets);
        fflush(stdout);
    }
    return vm.running ? 4 : 0;
}
