#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0
"""Check native parallel entries, PSCI, GICv2 and inter-CPU coherence on /dev/kvm."""
import argparse
import os
import re
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile
import time

sys.dont_write_bytecode = True
from check import CLANG, ROOT, run
from check_device import module_id
from check_qemu import ENTRY, RESULTS, guest_shutdown, read_memory, require
from check_uefi import MACHINE, digest, firmware, flash_args, launch


ROUNDS = 262144


def statistics(q, threads):
    rows = q.command("query-stats", target="vcpu", providers=[{"provider": "kvm"}])
    by_path = {row["qom-path"]: {item["name"]: item["value"] for item in row["stats"]}
               for row in rows}
    return [by_path[cpu["qom-path"]] for cpu in threads]


def check_records(data, count):
    def words(offset, n):
        return struct.unpack_from(f"<{n}Q", data, offset)

    for i in range(count):
        mpidr = 0x80000000 | i
        expected = (mpidr, 0xcafe0000 + i if i else 0, mpidr, 1,
                    3 if i == 1 else 0, 0xabcd if i == 1 else 0, 1, 0)
        require(words(64 * i, 8) == expected, f"CPU{i} record {words(64 * i, 8)} != {expected}")
    require(words(0x400, 6) == (ROUNDS * count, 1, 1, 1, 1, 0), f"barriers {words(0x400, 6)}")
    require(words(0x200, 4) == (0x1111, 42, 0x2222, 43), f"stale VA or code {words(0x200, 4)}")
    print(f"PASS {ROUNDS * count} atomic increments, MPIDR, TLS, CPU_OFF/ON, SGI 3, TLBI and code rewrite")


def run_case(work, qemu, cpus, disk, timeout, highmem=False):
    count = len(cpus)
    size = "4G" if highmem else ("256M" if disk else "64M")
    machine = "virt,highmem=on,gic-version=2" if highmem else MACHINE
    args = ["-machine", machine + ",acpi=off", "-accel", "kvm,kernel-irqchip=off", "-cpu", "host",
            "-m", size, "-smp", str(count), "-no-reboot", "-no-shutdown", "-serial", "file:uart"]
    if disk:
        code, nvram = firmware(qemu)
        shutil.copyfile(nvram, work / "vars.fd")
        args += flash_args(code, "vars.fd", disk)
    else:
        obj, data = work / "smp.o", work / "smp.bin"
        run([CLANG, "-c", f"-DNCPU={count}", f"-DROUNDS={ROUNDS}", f"-DSH_HIGHMEM={int(highmem)}",
             "tests/smp.S", "-o", obj])
        run(["llvm-objcopy", "-O", "binary", "-j", ".text", obj, data])
        args += ["-device", f"loader,file={data},addr={ENTRY:#x},cpu-num=0,force-raw=on"]
    with launch(work, qemu, args) as (q, _):
        require(q.command("query-kvm")["enabled"], "KVM is disabled")
        if highmem:
            require(q.command("query-memory-size-summary")["base-memory"] == 4 << 30, "wrong RAM size")
            print("4 GiB RAM, highmem=on, GICv2, ACPI off")
        threads = sorted(q.command("query-cpus-fast"), key=lambda row: row["cpu-index"])
        require([c["cpu-index"] for c in threads] == list(range(count)), "unexpected vCPU IDs")
        for thread, host in zip(threads, cpus):
            tid = thread["thread-id"]
            os.sched_setaffinity(tid, {host})
            require(os.sched_getaffinity(tid) == {host}, f"failed to pin thread {tid}")
        require(all(s["el1_entries"] == 0 for s in statistics(q, threads)), "expected fresh EL1 stats")
        print(f"QEMU KVM vCPUs 0..{count - 1} on physical CPUs {cpus}", flush=True)
        q.end = time.monotonic() + timeout
        q.command("cont")
        while not any(e["event"] == "SHUTDOWN" for e in q.events):
            if any(e["event"] == "STOP" for e in q.events):
                raise RuntimeError(f"early stop {q.command('query-status')}")
            q.events.append(q.message())
        guest_shutdown(q)
        stats = statistics(q, threads)
        vm_row, = q.command("query-stats", target="vm", providers=[{"provider": "kvm"}])
        vm = {s["name"]: s["value"] for s in vm_row["stats"]}
        print("VM", vm)
        require(vm["el1_pinned_pages"] > 0 and vm["el1_pt_pages"] > 0 and
                0 < vm["el1_ghost_pages"] <= 2 * vm["el1_pinned_pages"] and
                not vm["el1_ghost_pages"] % 2, "unexpected shadow memory usage")
        keys = ("el1_entries", "el1_parallel", "irq_injections", "el1_irq_kicks", "el1_drain_kicks",
                "el1_deadlines", "el1_local_regs", "el1_local_loads", "el1_ic_all", "el1_ic_checks",
                "hvc_exit_stat", "el1_code_writes", "emulation_failures")
        if "el1_relock_ns" in stats[0]:
            keys += ("el1_relock_ns", "el1_handler_ns", "el1_window_ns", "el1_switch_ns", "el1_wait_ns")
            keys += ("el1_relocks", "el1_contended", "el1_contended_ns", "el1_wait_wakes",
                     "el1_wake_ns", "el1_wait_lock_ns", "el1_resume_ns", "el1_ic_all_ns")
            require(all(0 <= r["el1_contended"] <= r["el1_relocks"] and r["el1_relocks"] and
                        r["el1_relock_ns"] >= r["el1_contended_ns"] and r["el1_relock_ns"] and
                        r["el1_wait_ns"] >= r["el1_wake_ns"] for r in stats), "invalid lock/wake timings")
        for i, row in enumerate(stats):
            print(f"CPU{i}", {k: row[k] for k in keys})
        require(all(s["el1_entries"] and not s["emulation_failures"] for s in stats), "bad EL1 stats")
        require(sum(s["system_events"] for s in stats) == 1, "expected one SYSTEM_OFF")
        overlaps = sum(s["el1_parallel"] for s in stats)
        if len(set(cpus)) == 1:
            require(overlaps == 0, "reported simultaneous execution on one physical CPU")
            print("PASS same-CPU control recorded zero overlapping windows")
        else:
            require(overlaps > 0, "no native overlap longer than 10 us")
        if disk:
            uart = (work / "uart").read_bytes()
            steps = [b"UEFI firmware", b"EFI stub: Booting Linux Kernel", b"CPU1: Booted secondary",
                     f"SMP: Total of {count} processors activated".encode(), b"CPU: All CPU(s) started at EL1",
                     b"Run /sbin/init", b"Sparse-Henge Linux EFI boot OK", b"reboot: Power down"]
            offset = 0
            for step in steps:
                pos = uart.find(step, offset)
                require(pos >= 0, f"missing serial milestone {step!r}")
                offset = pos + len(step)
            require(not any(s in uart for s in (b"Kernel panic", b"Oops:", b"BUG:")), "Linux fault")
            require(all(s["irq_injections"] and s["el1_mmu_enables"] for s in stats), "inactive core")
            if highmem:
                smbios = re.search(rb"SMBIOS 3.0=(0x[0-9a-fA-F]+)", uart)
                require(smbios and b"/4194304K available" in uart, "missing EFI or 4 GiB memory report")
                addr = int(smbios[1], 16)
                require(1 << 32 <= addr < 5 << 30, f"expected high EFI table, got {addr:#x}")
                require(read_memory(q, work, "smbios", addr, 5) == b"_SM3_", "bad SMBIOS signature")
                print(f"PASS Linux reported 4 GiB, QMP confirmed SMBIOS 3.0 at {addr:#x}")
            print(f"PASS EDK2, {count} Linux CPUs at EL1, init and poweroff")
        else:
            check_records(read_memory(q, work, "results", RESULTS, 0x430), count)
            require([s["irq_injections"] for s in stats] == [0, 1] + [0] * (count - 2), "wrong SGI target")
            require(stats[0]["el1_code_writes"] and stats[0]["el1_sys_tlbi"], "no cross-CPU revocation")
            if highmem:
                for addr, expected in ((0x100400000, 0x1111), (0x100600000, 0x2222),
                                       (0x13ffff000, ROUNDS * count)):
                    data = read_memory(q, work, f"high-{addr:x}", addr, 8)
                    value, = struct.unpack("<Q", data)
                    require(value == expected, f"high IPA {addr:#x} contains {value:#x}")
                    print(f"PASS QMP physical read {addr:#x} = {value:#x}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cpus", type=int, nargs="+", default=sorted(os.sched_getaffinity(0))[-2:])
    parser.add_argument("--highmem", action="store_true",
                        help="use 4 GiB RAM and verify high physical addresses in the payload and optional EFI boot")
    parser.add_argument("--latency", action="store_true",
                        help="measure IRQ and timer latency using the first two physical CPUs")
    parser.add_argument("--profile-wfi", action="store_true",
                        help="include per-sample WFI timings with EL1KVM_TIMING=1")
    parser.add_argument("--control", action="store_true", help="also run two vCPUs on one physical CPU")
    parser.add_argument("--linux-disk", type=Path, help="also boot the local Sparse-Henge EFI Linux qcow2")
    parser.add_argument("--timeout", type=int, default=120)
    parser.add_argument("--save-uart", type=Path, help="save the Linux boot log to a new file")
    args = parser.parse_args()
    require(2 <= len(args.cpus) <= 8 and len(set(args.cpus)) == len(args.cpus) and
            set(args.cpus) <= os.sched_getaffinity(0), "choose 2..8 distinct available host CPUs")
    require(args.timeout > 0 and (args.linux_disk or not args.save_uart), "invalid options")
    qemu = shutil.which("qemu-system-aarch64")
    require(qemu, "missing qemu-system-aarch64")
    build = module_id(ROOT / "el1kvm.ko")
    print(f"Live el1kvm build ID {build}")
    with tempfile.TemporaryDirectory(prefix="el1kvm-smp-") as tmp:
        root = Path(tmp).resolve()
        if args.latency or args.profile_wfi:
            latency = root / "irq-latency"
            run([CLANG, "-Wall", "-Wextra", "-Werror", "-pthread", "-O2", "tests/irq_latency.c", "-o", latency])
            profile = ["--profile"] if args.profile_wfi else []
            subprocess.run([latency, *map(str, args.cpus[:2]), *profile], check=True, timeout=min(args.timeout, 25))
        memory = root / "smp-memory"
        run([CLANG, "-O2", "-pthread", "-Wall", "-Wextra", "-Werror", "tests/smp_memory.c", "-o", memory])
        for extra in ([], ["--mixed"]):
            subprocess.run([memory, *map(str, args.cpus[:2]), *extra], check=True, timeout=min(args.timeout, 15))
        for name, parameters in (("smp_local", args.cpus), ("shadow_live", [args.cpus[0], 4096]),
                                 ("shadow_asid", [])):
            binary = root / name
            run([CLANG, "-O2", "-pthread", "-Wall", "-Wextra", "-Werror", f"tests/{name}.c",
                 f"tests/{name}.S", "-o", binary])
            subprocess.run([binary, *map(str, parameters)], check=True, timeout=min(args.timeout, 65))
        run_case(root, qemu, args.cpus, None, min(args.timeout, 15), highmem=args.highmem)
        if args.control:
            control = root / "control"
            control.mkdir()
            run_case(control, qemu, [args.cpus[0]] * 2, None, min(args.timeout, 15), highmem=args.highmem)
        if args.linux_disk:
            disk = args.linux_disk.resolve(strict=True)
            require(disk.is_file() and not any(c in str(disk) for c in ",\n"), "invalid disk path")
            before = digest(disk)
            case = root / "linux"
            case.mkdir()
            run_case(case, qemu, args.cpus, disk, args.timeout, highmem=args.highmem)
            require(before == digest(disk), "read-only disk changed")
            if args.save_uart:
                with args.save_uart.open("xb") as dest:
                    dest.write((case / "uart").read_bytes())
        require(module_id(None) == build, "module changed while running")


if __name__ == "__main__":
    main()
