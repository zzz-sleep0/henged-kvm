// SPDX-License-Identifier: GPL-2.0-only
#include "api.h"
#include "vtee.h"
#include <sys/eventfd.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/kvm.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <unistd.h>

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "FAIL line %d: %s errno=%d\n", __LINE__, #x, errno); exit(1); } } while (0)

static void check_notifications(int vm, int peer)
{
    int fd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    int other = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    CHECK(fd >= 0 && other >= 0);
    struct kvm_ioeventfd route = {
        .addr = 0x0a000050, .len = 4, .fd = fd, .datamatch = 7,
        .flags = KVM_IOEVENTFD_FLAG_DATAMATCH
    };
    struct hvtest_write w = { .addr = route.addr, .len = 4, .value = 7 };
    uint64_t count;
    CHECK(!ioctl(vm, KVM_IOEVENTFD, &route));
    CHECK(ioctl(vm, KVM_IOEVENTFD, &route) == -1 && errno == EEXIST);
    route.fd = other;
    CHECK(!ioctl(peer, KVM_IOEVENTFD, &route));
    CHECK(!ioctl(vm, HV_MMIO_WRITE, &w));
    CHECK(read(fd, &count, sizeof(count)) == sizeof(count) && count == 1);
    CHECK(read(other, &count, sizeof(count)) == -1 && errno == EAGAIN);
    w.value = 6;
    CHECK(ioctl(vm, HV_MMIO_WRITE, &w) == -1 && errno == ENOENT);
    w.value = 7;
    route.fd = fd;
    route.flags |= KVM_IOEVENTFD_FLAG_DEASSIGN;
    CHECK(!ioctl(vm, KVM_IOEVENTFD, &route));
    CHECK(ioctl(vm, HV_MMIO_WRITE, &w) == -1 && errno == ENOENT);
    route.len = 0;
    route.flags = 0;
    route.datamatch = 0;
    CHECK(!ioctl(vm, KVM_IOEVENTFD, &route));
    for (w.len = 1; w.len <= 8; w.len *= 2)
        CHECK(!ioctl(vm, HV_MMIO_WRITE, &w));
    CHECK(read(fd, &count, sizeof(count)) == sizeof(count) && count == 4);
    route.flags = KVM_IOEVENTFD_FLAG_DEASSIGN;
    CHECK(!ioctl(vm, KVM_IOEVENTFD, &route));
    w.len = 4;
    CHECK(!ioctl(peer, HV_MMIO_WRITE, &w));
    CHECK(read(other, &count, sizeof(count)) == sizeof(count) && count == 1);
    CHECK(!close(fd) && !close(other));
    /* The peer retains its eventfd reference until VM teardown. */
    puts("PASS MMIO notifications: datamatch, deassign, any length, peer isolation");
}

static void check_mailboxes(int vm, int peer, void *ram, long page)
{
    struct hvtest_msg *a = ram;
    struct hvtest_msg *b = (void *)((char *)ram + 3 * page);
    uint64_t gpa = 0x40000000;
    *a = (struct hvtest_msg){ .op = HV_REQUEST, .event = VT_WRITE_TLS, .value = 42 };
    *b = (struct hvtest_msg){ .op = HV_REQUEST, .event = VT_READ_TLS };
    CHECK(!ioctl(vm, HV_MAILBOX, &gpa) && a->status == VT_OK);
    CHECK(!ioctl(peer, HV_MAILBOX, &gpa) && b->status == VT_OK && b->value == 0);
    *a = (struct hvtest_msg){ .op = HV_REQUEST, .event = VT_READ_TLS };
    CHECK(!ioctl(vm, HV_MAILBOX, &gpa) && a->status == VT_OK && a->value == 42);
    *a = (struct hvtest_msg){ .op = HV_RESET };
    CHECK(!ioctl(vm, HV_MAILBOX, &gpa) && a->epoch == 1);
    *a = (struct hvtest_msg){ .op = HV_REQUEST, .event = VT_READ_TLS };
    CHECK(ioctl(vm, HV_MAILBOX, &gpa) == -1 && errno == ESTALE);
    a->epoch = 1;
    CHECK(!ioctl(vm, HV_MAILBOX, &gpa) && a->status == VT_OK && !a->value);
    puts("PASS vTEE service via registered memory: GPA read/write, per-VM TLS, reset epoch");
}

static void check_regions(int sys, int vm)
{
    long page = sysconf(_SC_PAGESIZE);
    CHECK(page > 0);
    void *ram = mmap(NULL, 4 * page, PROT_READ | PROT_WRITE,
                     MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    CHECK(ram != MAP_FAILED);
    int peer = ioctl(sys, KVM_CREATE_VM, 0);
    CHECK(peer >= 0);
    CHECK(ioctl(sys, KVM_CHECK_EXTENSION, KVM_CAP_NR_MEMSLOTS) == 64);
    CHECK(ioctl(vm, KVM_CHECK_EXTENSION, KVM_CAP_NR_MEMSLOTS) == 64);
    struct kvm_userspace_memory_region a = {
        .slot = 0, .memory_size = page, .guest_phys_addr = 0x40000000,
        .userspace_addr = (uintptr_t)ram
    };
    struct kvm_userspace_memory_region b = a;
    CHECK(!ioctl(vm, KVM_SET_USER_MEMORY_REGION, &a));
    struct kvm_userspace_memory_region peer_region = a;
    peer_region.userspace_addr += 3 * page;
    CHECK(!ioctl(peer, KVM_SET_USER_MEMORY_REGION, &peer_region));
    check_mailboxes(vm, peer, ram, page);
    check_notifications(vm, peer);
    b.slot = 1;
    b.userspace_addr += page;
    b.guest_phys_addr += page;
    CHECK(!ioctl(vm, KVM_SET_USER_MEMORY_REGION, &b));
    a.guest_phys_addr = b.guest_phys_addr;
    CHECK(ioctl(vm, KVM_SET_USER_MEMORY_REGION, &a) == -1 && errno == EEXIST);
    a.guest_phys_addr += page;
    CHECK(!ioctl(vm, KVM_SET_USER_MEMORY_REGION, &a));
    uint64_t original = 0x40000000;
    CHECK(ioctl(vm, HV_MAILBOX, &original) == -1 && errno == ENOENT);
    struct hvtest_msg *msg = ram;
    *msg = (struct hvtest_msg){ .op = HV_INFO };
    CHECK(!ioctl(vm, HV_MAILBOX, &a.guest_phys_addr) && msg->epoch == 1 && msg->value == 1);
    a.memory_size = 2 * page;
    CHECK(ioctl(vm, KVM_SET_USER_MEMORY_REGION, &a) == -1 && errno == EINVAL);
    a.memory_size = 0;
    pid_t child = fork();
    CHECK(child >= 0);
    if (!child)
        _exit(ioctl(vm, KVM_SET_USER_MEMORY_REGION, &a) == -1 && errno == EIO ? 0 : 1);
    int status;
    CHECK(waitpid(child, &status, 0) == child && WIFEXITED(status) && !WEXITSTATUS(status));
    CHECK(!ioctl(vm, KVM_SET_USER_MEMORY_REGION, &a));
    CHECK(ioctl(vm, HV_MAILBOX, &a.guest_phys_addr) == -1 && errno == ENOENT);
    CHECK(!ioctl(peer, KVM_SET_USER_MEMORY_REGION, &a));
    b.memory_size = 0;
    CHECK(!ioctl(vm, KVM_SET_USER_MEMORY_REGION, &b));
    a.memory_size = 2 * page;
    a.guest_phys_addr = 0x40000000;
    CHECK(!ioctl(vm, KVM_SET_USER_MEMORY_REGION, &a));
    a.memory_size = 0;
    CHECK(!ioctl(vm, KVM_SET_USER_MEMORY_REGION, &a));
    CHECK(!close(peer));
    CHECK(!munmap(ram, 4 * page));
    puts("PASS KVM memory slots: register, move, delete, rejoin, separate VMs and mm ownership");
}

static void check_clock(int vm)
{
    struct kvm_create_device d = { .type = KVM_DEV_TYPE_ARM_VGIC_V3,
                                   .flags = KVM_CREATE_DEVICE_TEST };
    CHECK(ioctl(vm, KVM_CREATE_DEVICE, &d) == -1 && errno == ENODEV);
    d.type = HV_DEV_CLOCK;
    CHECK(!ioctl(vm, KVM_CREATE_DEVICE, &d));
    d.flags = 0;
    CHECK(!ioctl(vm, KVM_CREATE_DEVICE, &d));
    int fd = d.fd;
    CHECK(fcntl(fd, F_GETFD) == FD_CLOEXEC);
    uint64_t value = 0;
    struct kvm_device_attr attr = { .addr = (uintptr_t)&value, .attr = HV_CLOCK_HZ };
    CHECK(!ioctl(fd, KVM_HAS_DEVICE_ATTR, &attr));
    CHECK(!ioctl(fd, KVM_GET_DEVICE_ATTR, &attr) && value == 1000000000);
    attr.attr = HV_CLOCK_TICKS;
    CHECK(!ioctl(fd, KVM_GET_DEVICE_ATTR, &attr));
    uint64_t before = value;
    attr.attr = HV_CLOCK_ADVANCE;
    value = 128;
    CHECK(!ioctl(fd, KVM_SET_DEVICE_ATTR, &attr));
    attr.attr = HV_CLOCK_TICKS;
    CHECK(!ioctl(fd, KVM_GET_DEVICE_ATTR, &attr) && value == before + 128);
    attr.group = 1;
    CHECK(ioctl(fd, KVM_HAS_DEVICE_ATTR, &attr) == -1 && errno == ENXIO);
    CHECK(!close(fd));
    puts("PASS KVM device TEST, clock fd HAS/GET/SET, no VGIC claim");
}

static void check_registers(int cpu)
{
    struct kvm_reg_list query = { .n = 0 };
    CHECK(ioctl(cpu, KVM_GET_REG_LIST, &query) == -1 && errno == E2BIG);
    CHECK(query.n == 77);
    struct kvm_reg_list *list = calloc(1, sizeof(*list) + query.n * sizeof(uint64_t));
    CHECK(list);
    list->n = query.n;
    CHECK(!ioctl(cpu, KVM_GET_REG_LIST, list) && list->n == query.n);
    for (unsigned i = 0; i < query.n; ++i) {
        uint64_t data[2] = {0};
        struct kvm_one_reg r = { .id = list->reg[i], .addr = (uintptr_t)data };
        for (unsigned j = 0; j < i; ++j)
            CHECK(list->reg[j] != r.id);
        CHECK(!ioctl(cpu, KVM_GET_ONE_REG, &r));
        if (r.id == ARM64_SYS_REG(3, 0, 0, 0, 5))
            CHECK(data[0] == (1ULL << 31));
        else {
            data[0] = (i + 1) * 4;
            if ((r.id & KVM_REG_SIZE_MASK) == KVM_REG_SIZE_U128)
                data[1] = 0xaabbccdd;
        }
        uint64_t expected[2];
        memcpy(expected, data, sizeof(data));
        CHECK(!ioctl(cpu, KVM_SET_ONE_REG, &r));
        memset(data, 0, sizeof(data));
        CHECK(!ioctl(cpu, KVM_GET_ONE_REG, &r));
        CHECK(!memcmp(expected, data, sizeof(data)));
    }
    free(list);
    puts("PASS enumeration and round-trip of 77 ARM register IDs");
}

static void check_exits(int vm, int cpu, struct kvm_run *run)
{
    long page = sysconf(_SC_PAGESIZE);
    uint32_t *ram = mmap(NULL, page, PROT_READ | PROT_WRITE,
                         MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    CHECK(ram != MAP_FAILED);
    struct kvm_userspace_memory_region region = {
        .slot = 2, .memory_size = page, .guest_phys_addr = 0x40000000,
        .userspace_addr = (uintptr_t)ram
    };
    struct kvm_vcpu_init init = {0};
    CHECK(!ioctl(vm, KVM_ARM_PREFERRED_TARGET, &init));
    CHECK(init.target == KVM_ARM_TARGET_GENERIC_V8);
    CHECK(!ioctl(cpu, KVM_ARM_VCPU_INIT, &init));
    check_registers(cpu);
    CHECK(!ioctl(cpu, KVM_ARM_VCPU_INIT, &init));
    CHECK(!ioctl(vm, KVM_SET_USER_MEMORY_REGION, &region));
    uint64_t pc = region.guest_phys_addr;
    struct kvm_one_reg reg = {
        .id = KVM_REG_ARM64 | KVM_REG_ARM_CORE | KVM_REG_SIZE_U64 | KVM_REG_ARM_CORE_REG(regs.pc),
        .addr = (uintptr_t)&pc
    };
    CHECK(!ioctl(cpu, KVM_SET_ONE_REG, &reg));
    ram[0] = 0xd503207fU; /* A64 WFI */
    CHECK(ioctl(vm, KVM_CHECK_EXTENSION, KVM_CAP_ARM_USER_IRQ) == 1);
    struct kvm_irq_level irq = { .irq = KVM_ARM_IRQ_CPU_IRQ, .level = 1 };
    CHECK(!ioctl(vm, KVM_IRQ_LINE, &irq));
    irq.irq = KVM_ARM_IRQ_CPU_FIQ;
    CHECK(!ioctl(vm, KVM_IRQ_LINE, &irq));
    CHECK(ioctl(cpu, KVM_RUN, 0) == -1 && errno == EAGAIN);
    irq.level = 0;
    CHECK(!ioctl(vm, KVM_IRQ_LINE, &irq));
    CHECK(ioctl(cpu, KVM_RUN, 0) == -1 && errno == EAGAIN);
    irq.irq = KVM_ARM_IRQ_CPU_IRQ;
    CHECK(!ioctl(vm, KVM_IRQ_LINE, &irq));
    CHECK(!ioctl(cpu, KVM_RUN, 0) && run->exit_reason == KVM_EXIT_HLT);
    CHECK(!ioctl(cpu, KVM_GET_ONE_REG, &reg) && pc == region.guest_phys_addr + 4);
    const uint32_t words[] = { 0xd503201fU, 0x52800020U };
    for (unsigned i = 0; i < 2; i++) {
        ram[1] = words[i];
        CHECK(!ioctl(cpu, KVM_RUN, 0));
        CHECK(run->exit_reason == KVM_EXIT_INTERNAL_ERROR);
        CHECK(run->internal.suberror == KVM_INTERNAL_ERROR_EMULATION);
        CHECK(run->internal.ndata == 3 && run->emulation_failure.insn_size == 4);
        CHECK(run->emulation_failure.flags == KVM_INTERNAL_ERROR_EMULATION_FLAG_INSTRUCTION_BYTES);
        CHECK(!memcmp(run->emulation_failure.insn_bytes, &words[i], 4));
        CHECK(!ioctl(cpu, KVM_GET_ONE_REG, &reg) && pc == region.guest_phys_addr + 4);
    }
    uint64_t mailbox = region.guest_phys_addr + 64;
    struct hvtest_msg *m = (struct hvtest_msg *)(ram + 16);
    for (int enable = 1; enable >= 0; --enable) {
        *m = (struct hvtest_msg){ .op = HV_REQUEST, .event = VT_ENABLE_TIMER,
                                  .value = enable, .epoch = 1 };
        CHECK(!ioctl(vm, HV_MAILBOX, &mailbox) && m->status == VT_OK);
        CHECK(!ioctl(cpu, KVM_RUN, 0) && run->exit_reason == KVM_EXIT_INTERNAL_ERROR);
        CHECK(run->s.regs.device_irq_level == (enable ? KVM_ARM_DEV_EL1_VTIMER : 0));
    }
    puts("PASS ARM user IRQ/FIQ levels and virtual timer feedback");
    region.memory_size = 0;
    CHECK(!ioctl(vm, KVM_SET_USER_MEMORY_REGION, &region));
    CHECK(ioctl(cpu, KVM_RUN, 0) == -1 && errno == EFAULT);
    CHECK(!munmap(ram, page));
    puts("PASS ARM target/init, WFI halt, two distinct error payloads, unchanged PC, removed RAM");
}

static struct kvm_run *check_run_page(int sys, int vm, int cpu)
{
    int size = ioctl(sys, KVM_GET_VCPU_MMAP_SIZE, 0);
    CHECK(size == sysconf(_SC_PAGESIZE) && (size_t)size >= sizeof(struct kvm_run));
    int peer = ioctl(vm, KVM_CREATE_VCPU, 1);
    CHECK(peer >= 0);
    struct kvm_run *run = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, cpu, 0);
    struct kvm_run *alias = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, cpu, 0);
    struct kvm_run *second = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, peer, 0);
    CHECK(run != MAP_FAILED && alias != MAP_FAILED && second != MAP_FAILED);
    CHECK(!run->immediate_exit && !second->immediate_exit);
    run->immediate_exit = 1;
    CHECK(ioctl(cpu, KVM_RUN, 0) == -1 && errno == EINTR);
    CHECK(alias->immediate_exit == 1 && !second->immediate_exit);
    CHECK(ioctl(peer, KVM_RUN, 0) == -1 && errno == ENOEXEC);
    alias->immediate_exit = 0;
    CHECK(!munmap(alias, size));
    CHECK(!munmap(second, size));
    CHECK(!close(peer));
    puts("PASS shared run page, independent vCPU pages and immediate cancellation");
    return run;
}

int main(void)
{
    int diag[3];
    const unsigned long supported[] = {
        KVM_CAP_USER_MEMORY, KVM_CAP_DESTROY_MEMORY_REGION_WORKS,
        KVM_CAP_JOIN_MEMORY_REGIONS_WORKS,
        KVM_CAP_IOEVENTFD, KVM_CAP_IOEVENTFD_ANY_LENGTH,
        KVM_CAP_INTERNAL_ERROR_DATA, KVM_CAP_DEVICE_CTRL
    };
    const unsigned long missing[] = {
        KVM_CAP_IRQCHIP, KVM_CAP_IRQFD, KVM_CAP_ARM_PSCI_0_2, KVM_CAP_ARM_SVE
    };
    CHECK(!access("/sys/module/henged_vtee/parameters/kvm_probe", R_OK));
    int sys = open("/dev/kvm", O_RDWR | O_CLOEXEC);
    CHECK(sys >= 0);
    CHECK(ioctl(sys, KVM_GET_API_VERSION, 0) == KVM_API_VERSION);
    CHECK(ioctl(sys, KVM_CHECK_EXTENSION, KVM_CAP_CHECK_EXTENSION_VM) == 1);
    int vm = ioctl(sys, KVM_CREATE_VM, 0);
    CHECK(vm >= 0);
    CHECK(ioctl(vm, KVM_CHECK_EXTENSION, KVM_CAP_CHECK_EXTENSION_VM) == 1);
    for (unsigned i = 0; i < sizeof(supported) / sizeof(supported[0]); ++i) {
        CHECK(ioctl(sys, KVM_CHECK_EXTENSION, supported[i]) == 1);
        CHECK(ioctl(vm, KVM_CHECK_EXTENSION, supported[i]) == 1);
    }
    for (unsigned i = 0; i < sizeof(missing) / sizeof(missing[0]); ++i) {
        CHECK(ioctl(sys, KVM_CHECK_EXTENSION, missing[i]) == 0);
        CHECK(ioctl(vm, KVM_CHECK_EXTENSION, missing[i]) == 0);
    }
    puts("PASS QEMU required extensions: 7/7 on system and VM fds");
    CHECK(ioctl(vm, KVM_CHECK_EXTENSION, KVM_CAP_ONE_REG) == 1);
    CHECK(ioctl(vm, KVM_CHECK_EXTENSION, KVM_CAP_IMMEDIATE_EXIT) == 1);
    check_regions(sys, vm);
    check_clock(vm);
    int cpu = ioctl(vm, KVM_CREATE_VCPU, 0);
    CHECK(cpu >= 0);
    CHECK(ioctl(vm, KVM_CREATE_VCPU, 0) == -1 && errno == EEXIST);
    CHECK(ioctl(vm, KVM_CREATE_VCPU, 8) == -1 && errno == EINVAL);
    struct kvm_run *run = check_run_page(sys, vm, cpu);
    check_exits(vm, cpu, run);
    CHECK(!close(vm));
    CHECK(ioctl(cpu, KVM_RUN, 0) == -1 && errno == EFAULT);
    for (unsigned i = 0; i < 3; ++i) {
        diag[i] = open("/dev/henged-vtee", O_RDWR | O_CLOEXEC);
        CHECK(diag[i] >= 0);
    }
    CHECK(ioctl(sys, KVM_CREATE_VM, 0) == -1 && errno == ENOSPC);
    CHECK(!close(cpu));
    CHECK(ioctl(sys, KVM_CREATE_VM, 0) == -1 && errno == ENOSPC);
    CHECK(!munmap(run, sysconf(_SC_PAGESIZE)));
    vm = ioctl(sys, KVM_CREATE_VM, 0);
    CHECK(vm >= 0);
    CHECK(!close(vm));
    for (unsigned i = 0; i < 3; ++i)
        CHECK(!close(diag[i]));
    CHECK(!close(sys));
    printf("PASS KVM API %d, VM queries, shared pool, vCPU lifetime, bounded run probe\n", KVM_API_VERSION);
    return 0;
}
