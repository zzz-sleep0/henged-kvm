#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0
"""Boot QEMU's unmodified AArch64 EDK2 and a real, newly built qcow2 ESP."""
import argparse
import contextlib
import hashlib
import json
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile
import time

sys.dont_write_bytecode = True
from check import BACKEND, CLANG, run
from check_qemu import QMP, guest_shutdown, require, trace_entries

MARKER = b"Sparse-Henge BOOTAA64.EFI OK"
MACHINE = "virt,highmem=off,gic-version=2"


def digest(path):
    with path.open("rb") as f:
        return hashlib.file_digest(f, "sha256").hexdigest()


def firmware(qemu):
    default = Path(qemu).resolve().parents[1] / "share/qemu/firmware/60-edk2-aarch64.json"
    description = Path(os.environ.get("EDK2_JSON", default)).resolve()
    config = json.loads(description.read_text())
    mapping = config["mapping"]
    require("uefi" in config["interface-types"] and mapping["device"] == "flash" and
            any(t["architecture"] == "aarch64" for t in config["targets"]),
            f"expected AArch64 UEFI pflash in {description}")
    paths = []
    for field in ("executable", "nvram-template"):
        part = mapping[field]
        path = (description.parent / part["filename"]).resolve()
        require(part["format"] == "raw" and path.stat().st_size == 64 << 20,
                f"expected a 64 MiB raw pflash image in {field}")
        print(f"{field} {path} SHA-256 {digest(path)}", flush=True)
        paths.append(path)
    return paths


def build_efi(work):
    obj, file = work / "boot.obj", work / "BOOTAA64.EFI"
    run([CLANG, "--target=aarch64-pc-windows-msvc", "-Wall", "-Wextra", "-Werror", "-ffreestanding",
         "-fno-stack-protector", "-mgeneral-regs-only", "-Oz", "-c", "tests/uefi/boot.c", "-o", obj])
    run(["lld-link", "/entry:efi_main", "/subsystem:efi_application", "/nodefaultlib", "/machine:arm64",
         "/timestamp:0", f"/out:{file}", obj])
    app = file.read_bytes()
    pe = struct.unpack_from("<I", app, 60)[0]
    require(app[:2] == b"MZ" and app[pe:pe + 6] == b"PE\0\0\x64\xaa" and
            struct.unpack_from("<H", app, pe + 24 + 68)[0] == 10, "expected ARM64 EFI application")
    return app


def fat16(app):
    """16 MiB unpartitioned FAT16 volume. Directories use short names only."""
    volume = bytearray(16 << 20)
    root = (1 + 2 * 64) * 512
    data = root + 512 * 32
    count = (len(app) + 1023) // 1024
    require(count > 0 and data + (count + 2) * 1024 <= len(volume), "invalid FAT16 payload size")
    struct.pack_into("<3s8sHBHBHHBHHHII3BI11s8s", volume, 0, b"\xeb\x3c\x90", b"SPARSESH",
                     512, 2, 1, 2, 512, len(volume) // 512, 0xf8, 64, 32, 64, 0, 0,
                     0x80, 0, 0x29, 0x53484546, b"SH TEST    ", b"FAT16   ")
    volume[510:512] = b"\x55\xaa"

    def cluster(n):
        return data + (n - 2) * 1024

    def entry(offset, name, first, size=0):
        require(len(name) == 11, f"invalid short name {name!r}")
        struct.pack_into("<11sB14xHI", volume, offset, name, 32 if size else 16, first, size)

    entry(root, b"EFI        ", 2)
    for n, parent in ((2, 0), (3, 2)):
        entry(cluster(n), b".          ", n)
        entry(cluster(n) + 32, b"..         ", parent)
    entry(cluster(2) + 64, b"BOOT       ", 3)
    entry(cluster(3) + 64, b"BOOTAA64EFI", 4, len(app))
    fat = [0xfff8, 0xffff, 0xffff, 0xffff, *range(5, 4 + count), 0xffff]
    for sector in (1, 65):
        struct.pack_into(f"<{len(fat)}H", volume, sector * 512, *fat)
    volume[cluster(4):cluster(4) + len(app)] = app
    return volume


@contextlib.contextmanager
def launch(case, qemu, args, adapter=None):
    env = os.environ.copy()
    env.pop("LD_PRELOAD", None)
    env.pop("SH_TEST_CONTROL", None)
    if adapter:
        control = case / "control"
        control.touch(mode=0o600, exist_ok=False)
        env.update(LD_PRELOAD=str(adapter), SH_TEST_CONTROL=str(control))
    log = case / "trace.log"
    command = [qemu, "-no-user-config", "-nodefaults", "-display", "none", "-nic", "none",
               "-monitor", "none", "-S", "-qmp", "stdio", *args]
    with log.open("wb") as err, subprocess.Popen(command, cwd=case, stdin=subprocess.PIPE,
                                                 stdout=subprocess.PIPE, stderr=err, env=env) as proc:
        try:
            q = QMP(proc)
            yield q, log
            q.command("quit")
            require(proc.wait(timeout=10) == 0, f"QEMU exit {proc.returncode}")
        except BaseException as exc:
            if proc.poll() is None:
                proc.kill()
                proc.wait()
            if not isinstance(exc, Exception):
                raise
            lines = [s for s in log.read_text(errors="replace").splitlines() if "ONE_REG" not in s]
            uart = case / "uart"
            tail = uart.read_bytes()[-1000:] if uart.exists() else b""
            raise RuntimeError(f"{exc}\n" + "\n".join(lines[-24:]) + f"\nUART {tail!r}") from exc


def wait_for_jobs(q):
    while time.monotonic() < q.end:
        jobs = q.command("query-jobs")
        if not jobs:
            return
        for job in jobs:
            require("error" not in job, f"QEMU block job failed {job}")
            if job["status"] == "concluded":
                q.command("job-dismiss", id=job["id"])
        time.sleep(.01)
    raise RuntimeError("QEMU block job timeout")


def convert_disk(work, qemu, volume):
    """Use QEMU block jobs. This works even on systems without qemu-img."""
    raw, disk = work / "esp.raw", work / "esp.qcow2"
    raw.write_bytes(volume)
    disk.touch(mode=0o600, exist_ok=False)
    with launch(work, qemu, ["-machine", "none", "-accel", "tcg"]) as (q, _):
        q.command("blockdev-add", driver="file", filename=disk.name, **{"node-name": "file"})
        q.command("blockdev-create", options={"driver": "qcow2", "file": "file", "size": raw.stat().st_size},
                  **{"job-id": "create"})
        wait_for_jobs(q)
        q.command("blockdev-add", driver="qcow2", file="file", **{"node-name": "dest"})
        q.command("blockdev-add", driver="raw", file={"driver": "file", "filename": raw.name},
                  **{"node-name": "src", "read-only": True})
        # Allocate clusters in logical order so independent runs can compare
        # the complete qcow2 file, including its physical allocation tables.
        q.command("blockdev-backup", device="src", target="dest", sync="full",
                  **{"job-id": "copy", "x-perf": {"max-workers": 1}})
        wait_for_jobs(q)
        event = q.event("BLOCK_JOB_COMPLETED")
        require("error" not in event and event["offset"] == raw.stat().st_size,
                f"qcow2 conversion failed {event}")
    raw.unlink()
    with disk.open("rb") as f:
        require(f.read(4) == b"QFI\xfb", "missing qcow2 header")
    return disk


def make_disk(work, qemu, app):
    disk = convert_disk(work, qemu, fat16(app))
    print(f"Built {len(app)} byte BOOTAA64.EFI on read-only FAT16 qcow2", flush=True)
    return disk


def build_adapter(work):
    adapter = work / "firmware.so"
    run([CLANG, "-std=gnu11", "-Wall", "-Wextra", "-Werror", "-Wno-unused-parameter", "-O2", "-fPIC",
         "-shared", "-Wl,-z,defs", f"-DPAGE_SIZE={os.sysconf('SC_PAGE_SIZE')}UL", "-DSH_TEST_FIRMWARE",
         "-DSH_TEST_INTERPRETER", "tests/qemu.c", *BACKEND, "-o", adapter])
    return adapter


def flash_args(code, variables, disk, *, snapshot=False, scsi=False):
    access = "snapshot=on" if snapshot else "readonly=on"
    device = "scsi-hd,drive=vd,bus=scsi0.0" if scsi else "virtio-blk-device,drive=vd,bus=virtio-mmio-bus.0"
    return ["-drive", f"if=pflash,unit=0,format=raw,readonly=on,file={code}",
            "-drive", f"if=pflash,unit=1,format=raw,file={variables}",
            "-drive", f"if=none,id=vd,format=qcow2,{access},file={disk}",
            "-device", f"{device},bootindex=1"]


def vcpu_stats(q):
    result = q.command("query-stats", target="vcpu", providers=[{"provider": "kvm"}])
    require(len(result) == 1 and result[0]["provider"] == "kvm", f"unexpected stats {result}")
    return {s["name"]: s["value"] for s in result[0]["stats"]}


def verify_boot(q, label, uart, app_size, elapsed, *, linux=False):
    """Shared checks for TCG, process-local KVM and the isolated Linux module."""
    guest_shutdown(q)
    marker = b"Sparse-Henge Linux EFI boot OK" if linux else MARKER
    require(b"UEFI firmware" in uart and uart.count(marker) == 1 and
            uart.index(b"UEFI firmware") < uart.index(marker), f"unexpected UEFI serial data {uart[-1500:]!r}")
    if linux:
        markers = (b"EFI stub: Booting Linux Kernel", b"EFI stub: Exiting boot services",
                   b"Linux version ", b"efi: EFI v", b"CPU: All CPU(s) started at EL1",
                   b"vda: vda1 vda2", b"VFS: Mounted root (ext2 filesystem) readonly",
                   b"Run /sbin/init as init process", b"Sparse-Henge PID 1 running Linux ",
                   b"Sparse-Henge exec and ext2 read OK", marker, b"reboot: Power down")
        offset = 0
        for step in markers:
            found = uart.find(step, offset)
            require(found >= 0, f"missing Linux boot milestone {step!r}")
            offset = found + len(step)
        require(not any(fault in uart for fault in (b"Kernel panic", b"Oops:", b"BUG:",
                                                    b"Sparse-Henge disk root check failed")),
                "Linux reported a guest failure")
    disk = next(b["inserted"] for b in q.command("query-block") if b["device"] == "vd")
    require(disk["drv"] == "qcow2" and disk["ro"], f"wrong disk type or access {disk}")
    io = next(b["stats"] for b in q.command("query-blockstats") if b["device"] == "vd")
    require(io["rd_bytes"] >= app_size and io["rd_operations"] and not io["wr_bytes"],
            f"expected real virtio-blk reads only {io}")
    if label != "tcg":
        stats = vcpu_stats(q)
        if label == "el1":
            require("instructions" not in stats and stats["el1_entries"] and stats["el1_code_pages"] and
                    stats["el1_ram_maps"] and stats["el1_mmu_enables"] and stats["el1_mmu_fetches"],
                    f"missing EL1 execution evidence {stats}")
            if linux:
                require(stats["el1_mmu_enables"] >= 2 and stats["svc_exceptions"] > 0 and
                        stats["el1_sys_eret"] > 0, f"missing Linux privilege transitions {stats}")
            exits = sum(v for k, v in stats.items() if k.startswith("el1_sys_") and k != "el1_sys_traps")
            require(exits == stats["el1_sys_traps"], f"system exit accounting mismatch {stats}")
        else:
            require(stats["instructions"] > 0, f"no reference execution {stats}")
        require(stats["run_calls"] > 0 and stats["mmio_exit_user"] > 0 and
                stats["irq_injections"] and not stats["emulation_failures"] and stats["system_events"] == 1,
                f"invalid {label} counters {stats}")
        print(f"{label} {stats}", flush=True)
    print(f"PASS {label} EDK2, {io['rd_bytes']} bytes read from qcow2, {marker.decode()}, "
          f"guest-shutdown in {elapsed:.2f}s", flush=True)
    return io["rd_bytes"]


def boot(work, qemu, files, app_size, adapter=None):
    label = "reference" if adapter else "tcg"
    case = work / label
    case.mkdir()
    code, variables, disk = files
    shutil.copyfile(variables, case / "vars.fd")
    accel = f"kvm,device={case / 'control'},kernel-irqchip=off" if adapter else "tcg"
    args = ["-machine", MACHINE, "-accel", accel, "-cpu", "host" if adapter else "cortex-a53",
            "-m", "256M", "-smp", "1", "-no-reboot", "-no-shutdown", "-serial", "file:uart",
            *flash_args(code, "vars.fd", disk)]
    with launch(case, qemu, args, adapter) as (q, log):
        require(q.command("query-kvm")["enabled"] == bool(adapter), "wrong accelerator")
        require(q.command("query-status")["status"] == "prelaunch", "QEMU did not start paused")
        start = time.monotonic()
        q.end = start + (300 if adapter else 90)
        q.command("cont")
        while q.command("query-status")["running"]:
            time.sleep(.1)
        elapsed = time.monotonic() - start
        status = q.command("query-status")["status"]
        require(status == "shutdown", f"{label} stopped with {status}")
        uart = (case / "uart").read_bytes()
        read = verify_boot(q, label, uart, app_size, elapsed)
        if adapter:
            rows = trace_entries(log.read_text())
            regions = {(r["gpa"], r["size"]) for r in rows if r["op"] == "KVM_SET_USER_MEMORY_REGION"
                       and not r["ret"] and r["flags"] & 2}
            require({(0, 64 << 20), (64 << 20, 64 << 20)} <= regions,
                    f"missing pflash read-only slots {regions}")
            require(any(r["op"] == "KVM_RUN" and r.get("event") == 1 for r in rows),
                    "no KVM system shutdown event")
    return uart, read


def prepare(work, qemu):
    require(not any(c in str(work) for c in ",: \n"), "unsupported temporary path")
    code, variables = firmware(qemu)
    app = build_efi(work)
    disk = make_disk(work, qemu, app)
    return (code, variables, disk), len(app)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--tcg-only", action="store_true", help="run independent firmware baseline only")
    args = parser.parse_args()
    qemu = shutil.which("qemu-system-aarch64")
    require(qemu, "qemu-system-aarch64 required")
    with tempfile.TemporaryDirectory(prefix="el1kvm-uefi-") as tmp:
        work = Path(tmp).resolve()
        files, app_size = prepare(work, qemu)
        before = [digest(p) for p in files]
        baseline = boot(work, qemu, files, app_size)
        if not args.tcg_only:
            result = boot(work, qemu, files, app_size, build_adapter(work))
            require(result == baseline, "UEFI console output or disk read count differed from TCG")
            print(f"PASS all {len(result[0])} UART bytes and disk read counts match TCG")
        require(before == [digest(p) for p in files], "firmware or boot disk changed")
        print("PASS original pflash, NVRAM template and qcow2 unchanged")


if __name__ == "__main__":
    main()
