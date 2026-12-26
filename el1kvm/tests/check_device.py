#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0
"""Run the local QEMU/EDK2/qcow2 workload on a loaded el1kvm device."""
import argparse
from contextlib import ExitStack
import json
import os
from pathlib import Path
import shutil
import stat
import statistics
import struct
import subprocess
import sys
import tempfile
import time

sys.dont_write_bytecode = True
from check_qemu import DISK, ENTRY, guest_shutdown, live_migration, read_memory, require
from check_uefi import MACHINE, digest, firmware, flash_args, launch, prepare, vcpu_stats, verify_boot


def module_id(expected):
    """Check the live image, even when the source tree has been rebuilt."""
    note = Path("/sys/module/el1kvm/notes/.note.gnu.build-id").read_bytes()
    name, size, kind = struct.unpack_from("<III", note)
    require((name, kind) == (4, 3) and note[12:16] == b"GNU\0" and 16 + size == len(note),
            "bad live module build ID")
    if expected:
        info = subprocess.check_output(["llvm-readelf", "-n", expected], text=True)
        require(f"Build ID: {note[16:].hex()}" in info, f"loaded module differs from {expected}")
    return note[16:].hex()


def summarize(results, baseline):
    def metrics(row):
        stats = row["stats"]
        values = {k: row[k] for k in ("wall_s", "vcpu_s", "runqueue_s")} | stats
        if "vcpu_cycles" in row:
            values.update(vcpu_cycles=row["vcpu_cycles"], vcpu_instructions=row["vcpu_instructions"])
        # Derive counts per boot, before taking medians. Older builds handled
        # all TLBI in C. Counter polling varies widely even with identical UART.
        if "el1_sys_tlbi" in stats:
            values["tlbi_total"] = stats["el1_sys_tlbi"] + stats.get("el1_fast_tlbi", 0)
        if "el1_sys_counter" in stats:
            values["counter_total"] = stats["el1_sys_counter"] + stats.get("el1_fast_counter", 0)
            values["sys_excluding_counter"] = stats["el1_sys_traps"] - stats["el1_sys_counter"]
        return values

    def median(rows, field):
        return statistics.median(metrics(row)[field] for row in rows)

    if baseline:
        require(len({"el1_window_ns" in r["stats"] for r in results + baseline}) == 1,
                "do not mix timing and default builds")
        require(len({"vcpu_cycles" in r for r in results + baseline}) == 1,
                "do not mix boots with and without --pmu")
        for field in ("cpu", "uart_sha256", "disk_read_bytes"):
            require(len({r[field] for r in results + baseline}) == 1, f"{field} differs from baseline")
    print(f"{'metric':26s} {'median':>14} {'min':>14} {'max':>14} {'vs baseline':>12}")
    for key in metrics(results[0]):
        values = [metrics(row)[key] for row in results]
        mid = statistics.median(values)
        delta = ""
        if baseline and key in metrics(baseline[0]):
            previous = median(baseline, key)
            delta = f"{(mid / previous - 1):+.2%}" if previous else ("=" if not mid else "new")
        if key.endswith("_s") or max(values) or delta not in ("", "="):
            fmt = "14.6f" if key.endswith("_s") else "14g" if mid % 1 else "14.0f"
            print(f"{key:26s} {mid:{fmt}} {min(values):{fmt}} {max(values):{fmt}} {delta:>12}")


def read_baseline(path, digests):
    log = path.read_text().splitlines()
    runs = [json.loads(line) for line in log if line.startswith("{")]
    require(runs and f"PASS {len(runs)} device boots, original pflash and qcow2 unchanged" in log,
            "incomplete baseline")
    for field, sha in zip(("executable", "nvram-template", "qcow2"), digests):
        lines = [line for line in log if line.startswith(field + " ")]
        require(len(lines) == 1 and lines[0].endswith("SHA-256 " + sha), f"different or missing {field}")
    require(len({r["build_id"] for r in runs}) == 1 and
            all(not r["stats"]["emulation_failures"] and r["stats"]["system_events"] == 1 for r in runs),
            "invalid baseline module or guest result")
    return runs


def task_time(tid):
    # schedstat reports scheduled nanoseconds and time waiting for a CPU.
    return list(map(int, Path(f"/proc/{tid}/schedstat").read_text().split()[:2]))


def open_event(tid, event):
    """AArch64 Linux perf_event_open, one thread on any CPU, no inheritance."""
    import ctypes

    require(os.uname().machine == "aarch64", "--pmu requires an AArch64 host")
    # perf_event_attr v0, PERF_TYPE_HARDWARE, read_format includes enabled/running times.
    attr = struct.pack("<IIQQQQ24x", 0, 64, event, 0, 0, 3)
    libc = ctypes.CDLL(None, use_errno=True)
    fd = libc.syscall(241, attr, tid, -1, -1, 1 << 3)  # PERF_FLAG_FD_CLOEXEC
    if fd < 0:
        err = ctypes.get_errno()
        raise OSError(err, f"perf_event_open on vCPU {tid}: {os.strerror(err)}")
    return os.fdopen(fd, "rb", buffering=0)


def read_event(stream):
    value, enabled, running = struct.unpack("<QQQ", stream.read(24))
    require(value > 0 and enabled == running > 0, "missing or multiplexed vCPU PMU counter")
    return value


def check_vcpu(q, build_id, cpu, incoming=False):
    require(q.command("query-kvm")["enabled"], "QEMU KVM accelerator is disabled")
    expected = "inmigrate" if incoming else "prelaunch"
    require(q.command("query-status")["status"] == expected, f"expected {expected}")
    stats = vcpu_stats(q)
    require(stats.get("el1_entries") == 0 and "instructions" not in stats and
            Path("/sys/module/el1kvm/refcnt").read_text().strip() != "0", "wrong backend")
    require(module_id(None) == build_id, "module changed during test")
    tid = q.command("query-cpus-fast")[0]["thread-id"]
    if cpu is not None:
        os.sched_setaffinity(tid, {cpu})
        require(os.sched_getaffinity(tid) == {cpu}, "failed to pin the QEMU vCPU")
    return tid


def run_device(work, qemu, files, size, index, timeout, cpu, build_id, linux, pmu=False, busybox=False):
    code, variables, disk = files
    case = work / f"boot-{index}"
    case.mkdir()
    shutil.copyfile(variables, case / "vars.fd")
    machine = MACHINE + ",acpi=off" if linux else MACHINE
    args = ["-machine", machine, "-accel", "kvm,kernel-irqchip=off", "-cpu", "host",
            "-m", "256M", "-smp", "1", "-no-reboot", "-no-shutdown", "-serial", "file:uart",
            *flash_args(code, "vars.fd", disk)]
    with launch(case, qemu, args) as (q, log), ExitStack() as counters:
        tid = check_vcpu(q, build_id, cpu)
        print(f"Device boot {index}, KVM enabled, vCPU {tid}, CPUs {sorted(os.sched_getaffinity(tid))}",
              flush=True)
        if pmu:
            cycles = counters.enter_context(open_event(tid, 0))
            instructions = counters.enter_context(open_event(tid, 1))
        before = task_time(tid)
        start = time.monotonic_ns()
        q.end = time.monotonic() + timeout
        q.command("cont")
        while not any(e["event"] == "SHUTDOWN" for e in q.events):
            if any(e["event"] == "STOP" for e in q.events):
                raise RuntimeError(f"vCPU stopped early: {q.command('query-status')} {vcpu_stats(q)}")
            q.events.append(q.message())
        elapsed = (time.monotonic_ns() - start) / 1e9
        after = task_time(tid)
        if pmu:
            counts = dict(vcpu_cycles=read_event(cycles), vcpu_instructions=read_event(instructions))
        uart = (case / "uart").read_bytes()
        if linux:
            for line in uart.decode(errors="replace").splitlines():
                if line.startswith(("EFI stub:", "Linux version ", "CPU: All", "virtio_blk ",
                                    " vda:", "VFS:", "Run /sbin/", "Sparse-Henge", "reboot:")):
                    print(line, flush=True)
        read = verify_boot(q, "el1", uart, size, elapsed, linux=linux)
        if busybox or b"Sparse-Henge BusyBox start" in uart:
            steps = (b"Sparse-Henge exec and ext2 read OK", b"Sparse-Henge BusyBox start",
                     b"Sparse-Henge BusyBox shell, pipe and tmpfs OK", b"Sparse-Henge Linux EFI boot OK")
            require(all(uart.count(step) == 1 for step in steps) and
                    all(uart.index(a) < uart.index(b) for a, b in zip(steps, steps[1:])),
                    "incomplete BusyBox workload")
        stats = vcpu_stats(q)
        if "el1_window_ns" in stats:
            schemas = q.command("query-stats-schemas", provider="kvm")
            units = [s for row in schemas if row["target"] == "vcpu" for s in row["stats"]
                     if s["name"].endswith("_ns")]
            expected = {"el1_window_ns", "el1_switch_ns", "el1_handler_ns", "el1_wait_ns", "el1_relock_ns"}
            detail = {"el1_wake_ns", "el1_wait_lock_ns", "el1_resume_ns", "el1_contended_ns", "el1_ic_all_ns"}
            detail |= {"el1_walk_ns", "el1_bind_ns", "el1_compare_ns", "el1_view_clear_ns"}
            require({s["name"] for s in units} == expected | detail and all(s.get("unit") == "seconds" and
                    s["exponent"] == -9 and s["base"] == 10 for s in units), f"timing schema {units}")
            times = {s["name"]: stats[s["name"]] for s in units}
            require(times["el1_relock_ns"] == 0 and all(times[k] > 0 for k in expected - {"el1_relock_ns"})
                    and not times["el1_contended_ns"] and not stats["el1_relocks"]
                    and times["el1_wake_ns"] <= times["el1_wait_ns"]
                    and sum(times[k] for k in expected) <= elapsed * 1e9,
                    f"invalid timing intervals {times}")
            print("Elapsed intervals in seconds", {k: round(v / 1e9, 6) for k, v in times.items()})
        result = dict(build_id=build_id, wall_s=elapsed, vcpu_s=(after[0] - before[0]) / 1e9,
                      runqueue_s=(after[1] - before[1]) / 1e9, cpu=cpu, stats=stats,
                      uart_bytes=len(uart), disk_read_bytes=read, uart_sha256=digest(case / "uart"))
        if pmu:
            result.update(counts)
        print(json.dumps(result, sort_keys=True), flush=True)
        return result


def run_direct(work, cpu, entry):
    """Build before pinning. The child inherits the verified CPU mask at exec."""
    from check import CLANG, KDIR, run
    from check_linux import LINUX

    direct = work / "direct"
    run([CLANG, "--target=aarch64-linux-gnu", "-isystem", KDIR / "usr/include", "-nostdlib", "-static",
         "-ffreestanding", "-fno-stack-protector", "-fno-builtin", "-mgeneral-regs-only", "-Oz", "-Wall",
         "-Wextra", "-Werror", "-fuse-ld=lld", f"-Wl,-e,{entry}", "-DSH_NATIVE=1", "-DSH_DEVICE=1",
         LINUX / "init.c", LINUX / "payload.S", "-o", direct])
    original = os.sched_getaffinity(0)
    try:
        if cpu is not None:
            os.sched_setaffinity(0, {cpu})
            require(os.sched_getaffinity(0) == {cpu}, "failed to pin direct test")
        print(f"{entry} CPUs {sorted(os.sched_getaffinity(0))} SHA-256 {digest(direct)}", flush=True)
        result = subprocess.run([direct], timeout=20, stdout=subprocess.PIPE, text=True)
    finally:
        if cpu is not None:
            os.sched_setaffinity(0, original)
    print(result.stdout, end="", flush=True)
    result.check_returncode()
    return result.stdout


def branches(work, build_id, cpu):
    output = run_direct(work, cpu, "branch_benchmark")
    require(module_id(None) == build_id, "module changed during benchmark")
    samples = {}
    for line in output.splitlines():
        kind, index, name, _, loops, _, ns, _, cycles = line.split()
        if kind == "sample":
            row = samples.setdefault(name, {})
            require(index not in row and int(ns) > 0, f"invalid sample {line}")
            row[index] = int(ns) / int(loops), int(cycles) / int(loops)
    require(set(samples) == {"direct", "ret", "br3", "br29", "blr3", "blr29"}, "missing case")
    for name, row in samples.items():
        require(len(row) == 6, f"incomplete results for {name}")
        ns, cycles = zip(*row.values())
        pmu = f"{statistics.median(cycles):8.3f}" if all(cycles) else "     n/a"
        print(f"{name:8s} median {statistics.median(ns):8.3f} thread ns/iteration {pmu} cycles/iteration")
    print("PASS fixed branch counts and guest results on the phone /dev/kvm")


def functional(work, qemu, build_id, cpu):
    """Run the ioctl and QEMU cases on the live device without an outer VM."""
    from check_linux import BOOTARGS, CASES, prepare_images, validate_image

    run_direct(work, cpu, "_start")
    prepare_images(work, (*CASES, "checkpoint"))
    for name in CASES:
        case = work / name
        case.mkdir()
        data = work / (name + ".bin")
        args = ["-machine", MACHINE, "-accel", "kvm,kernel-irqchip=off", "-cpu", "host", "-m", "64M",
                "-smp", "1", "-no-reboot", "-no-shutdown", "-serial", "file:uart"]
        if name == "boot":
            args += ["-kernel", data, "-append", BOOTARGS]
        else:
            args += ["-device", f"loader,file={data},addr={ENTRY:#x},cpu-num=0,force-raw=on"]
        if name == "block":
            (case / "sectors.raw").write_bytes(DISK)
            args += ["-object", "iothread,id=io0", "-global", "virtio-mmio.force-legacy=false",
                     "-drive", "if=none,id=vd,format=raw,readonly=on,file=sectors.raw",
                     "-device", "virtio-blk-device,drive=vd,bus=virtio-mmio-bus.0,iothread=io0"]
        with launch(case, qemu, args) as (q, _):
            check_vcpu(q, build_id, cpu)
            q.command("cont")
            guest_shutdown(q)
            validate_image(q, (case / "uart").read_bytes(),
                           lambda addr, n: read_memory(q, case, "ram", addr, n), name)
    live_migration(work, qemu, None, work / "checkpoint.bin",
                   device=lambda q, incoming: check_vcpu(q, build_id, cpu, incoming))
    print(f"PASS direct ioctl checks, {len(CASES)} QEMU cases and live migration on the phone /dev/kvm")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--pmu", action="store_true", help="count cycles and instructions on the boot vCPU")
    parser.add_argument("--runs", type=int, default=1)
    parser.add_argument("--cpu", type=int, help="pin direct tests and the QEMU vCPU on this host CPU")
    parser.add_argument("--timeout", type=float, default=90)
    parser.add_argument("--module", type=Path, help="match the loaded build ID to this .ko")
    parser.add_argument("--baseline", type=Path, help="compare medians with a completed device log")
    image = parser.add_mutually_exclusive_group()
    image.add_argument("--branches", action="store_true", help="time fixed branch loops via KVM_RUN")
    image.add_argument("--functional", action="store_true", help="run ioctl and QEMU regression cases")
    image.add_argument("--linux-out", type=Path, help="build Linux in a dedicated guest build directory")
    image.add_argument("--linux-disk", type=Path, help="reuse a Linux qcow2 made by --save-disk")
    parser.add_argument("--busybox", type=Path, help="add a trusted static ARM64 BusyBox to --linux-out")
    parser.add_argument("--save-uart", type=Path, help="save the first verified serial log (new file)")
    parser.add_argument("--save-disk", type=Path, help="keep a copy of the verified qcow2 (new file)")
    args = parser.parse_args()
    require(1 <= args.runs <= 100 and args.timeout > 0, "invalid run count or timeout")
    require(not args.busybox or args.linux_out, "--busybox requires --linux-out")
    node = Path("/dev/kvm").lstat()
    require(stat.S_ISCHR(node.st_mode) and node.st_rdev == os.makedev(10, 232) and
            Path("/sys/module/el1kvm").is_dir(), "load the EL1 module before running")
    build_id = module_id(args.module)
    print(f"Live el1kvm build ID {build_id}", flush=True)
    with tempfile.TemporaryDirectory(prefix="el1kvm-native-") as tmp:
        work = Path(tmp).resolve()
        if args.functional or args.branches:
            require(not (args.baseline or args.save_disk or args.save_uart or args.pmu) and args.runs == 1,
                    "--functional and --branches do not use boot options")
        if args.branches:
            branches(work, build_id, args.cpu)
            return
        qemu = shutil.which("qemu-system-aarch64")
        require(qemu, "missing qemu-system-aarch64")
        if args.functional:
            functional(work, qemu, build_id, args.cpu)
            return
        if args.linux_disk:
            disk = args.linux_disk.resolve(strict=True)
            require(disk.is_file() and not any(c in str(disk) for c in ",\n"), "invalid image path")
            with disk.open("rb") as image:
                magic, version, backing, length, cluster, capacity = struct.unpack(">4sIQIIQ", image.read(32))
            require(magic == b"QFI\xfb" and version in (2, 3) and not backing and not length and
                    capacity == 25 << 20, "expected a standalone 25 MiB Linux qcow2")
            files, size = (*firmware(qemu), disk), 1
        elif args.linux_out:
            from linux_image import prepare_linux
            files, size = prepare_linux(work, qemu, args.linux_out, args.busybox)
        else:
            files, size = prepare(work, qemu)
        original = [digest(p) for p in files]
        print(f"qcow2 SHA-256 {original[2]}", flush=True)
        baseline = read_baseline(args.baseline, original) if args.baseline else []
        results = [run_device(work, qemu, files, size, i + 1, args.timeout, args.cpu, build_id,
                              linux=bool(args.linux_out or args.linux_disk), pmu=args.pmu,
                              busybox=bool(args.busybox)) for i in range(args.runs)]
        require(original == [digest(p) for p in files], "original pflash or disk changed")
        require(len({(r["uart_sha256"], r["disk_read_bytes"]) for r in results}) == 1,
                "inconsistent UART or disk reads")
        if args.save_uart:
            with (work / "boot-1/uart").open("rb") as src, args.save_uart.open("xb") as dst:
                shutil.copyfileobj(src, dst)
            require(digest(args.save_uart) == results[0]["uart_sha256"], "UART copy differs")
        if args.save_disk:
            with files[2].open("rb") as src, args.save_disk.open("xb") as dst:
                shutil.copyfileobj(src, dst)
            require(digest(args.save_disk) == original[2], "qcow2 copy differs")
            print(f"Saved verified boot disk {args.save_disk}")
        summarize(results, baseline)
        print(f"PASS {len(results)} device boots, original pflash and qcow2 unchanged", flush=True)


if __name__ == "__main__":
    main()
