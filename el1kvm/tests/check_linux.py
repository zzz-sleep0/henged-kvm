#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0
"""Load the selected KVM module only in a fresh, networkless arm64 Linux under TCG."""
import argparse
import contextlib
import json
import os
from pathlib import Path
import select
import shutil
import socket
import struct
import subprocess
import sys
import tempfile
import time
from types import SimpleNamespace

sys.dont_write_bytecode = True
from check import CLANG, KDIR, ROOT, check_symbols, module_sources, run
from check_qemu import (DISK, ENTRY, IMAGE, QMP, RAM, RESULTS, build_boot_image, check_results,
                        guest_shutdown, require)
from check_uefi import MACHINE, boot, digest, flash_args, prepare, vcpu_stats, verify_boot

LINUX = ROOT / "tests/linux"
KSRC = Path(os.environ.get("KSRC", KDIR.parents[1] / "src" / KDIR.name)).resolve()
CASES = ("virt", "irq", "calls", "abort", "nisv", "mmu", "svc", "el0", "alu", "block", "boot")
BOOTARGS = "sh-boot=A5b6C7d8"


def kbuild(work, out, *targets, config=None):
    # The Android DDK ships the generated C files. A fresh allnoconfig can be
    # built without running the host's bison/flex or modifying the DDK tree.
    generated = f"{sys.executable} {LINUX / 'generated.py'} {KDIR}"
    env = os.environ.copy()
    env.update(TMPDIR=str(work))
    if config:
        env.update(KBUILD_BUILD_TIMESTAMP="2026-12-25 00:00:00 UTC", KBUILD_BUILD_USER="kernel",
                   KBUILD_BUILD_HOST="sparse-henge", KBUILD_BUILD_VERSION="1")
    run(["make", "-s", "-C", KSRC, f"O={out}", "ARCH=arm64", "LLVM=1", "-j3",
         f"KBUILD_KCONFIG={KSRC / 'Kconfig' if config else out / 'sh-test.kconfig'}",
         f"HOSTCFLAGS=-I{LINUX} -Dbcmp=memcmp", "HOSTLDLIBS_conf=-landroid-glob",
         f"LEX={generated}", f"YACC={generated}", f"KCONFIG_ALLCONFIG={config or LINUX / 'guest.config'}",
         *targets], env=env)


def linux_module(work, out, backend):
    out.mkdir(parents=True, exist_ok=True)
    kconfig = out / "sh-test.kconfig"
    definition = (KSRC / "Kconfig").read_bytes() + b"\n" + (LINUX / "Kconfig").read_bytes()
    fragment = (LINUX / "guest.config").read_bytes() + definition
    stamp = out / "sh-test.config"
    if (out / ".config").exists():
        require('CONFIG_LOCALVERSION="-sh-tcg"' in (out / ".config").read_text().splitlines(),
                "use a separate build directory for the test kernel")
    if (not (out / ".config").exists() or not kconfig.exists() or
            not stamp.exists() or stamp.read_bytes() != fragment):
        print("Configuring disposable ARM64 Linux", flush=True)
        kconfig.write_bytes(definition)
        kbuild(work, out, "allnoconfig")
        stamp.write_bytes(fragment)
    config = (out / ".config").read_text().splitlines()
    require('CONFIG_LOCALVERSION="-sh-tcg"' in config and "CONFIG_KVM=y" not in config and
            "CONFIG_KVM=m" not in config and "CONFIG_MODULE_UNLOAD=y" in config and
            "CONFIG_MMU_NOTIFIER=y" in config and "CONFIG_ARM64_PAN=y" in config,
            "use a separate build directory for the test kernel")
    print(f"Building isolated Linux and el1kvm.ko under {out}", flush=True)
    kbuild(work, out, "Image", "modules")
    module = work / "module"
    module.mkdir()
    for src in module_sources(backend):
        (module / src).parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(ROOT / src, module / src)
    kbuild(work, out, f"M={module}", "EL1KVM_LEGACY=0", f"EL1KVM_BACKEND={backend}", "modules")
    ko = module / "el1kvm.ko"
    info = run(["llvm-readelf", "-p", ".modinfo", ko], capture=True)
    release = (out / "include/generated/utsrelease.h").read_text().split('"')[1]
    require(release.endswith("-sh-tcg") and f"vermagic={release} " in info,
            f"test module/kernel mismatch {info}")
    check_symbols(ko, backend)
    print(f"PASS isolated {backend} build {release}, {ko.stat().st_size} bytes", flush=True)
    return ko


def runtime(qemu, module):
    """Package the installed unmodified Termux QEMU and its runtime libraries."""
    manifest = ["dir /proc 0755 0 0", "dir /sys 0755 0 0", "dir /tmp 01777 0 0",
                "dir /lib 0755 0 0", "dir /system 0755 0 0", "dir /system/bin 0755 0 0",
                "file /system/bin/linker64 /system/bin/linker64 0755 0 0",
                f"file /qemu {qemu} 0755 0 0", f"file /el1kvm.ko {module} 0600 0 0"]
    for line in run(["ldd", qemu], capture=True).splitlines():
        name, sep, value = line.strip().partition("=> ")
        require(sep and value and "not found" not in value, f"unexpected ldd entry {line}")
        path = Path(value.split()[0])
        if not path.is_absolute():  # vdso
            continue
        name = name.strip() or path.name
        require(Path(name).name == name and path.is_file(), f"invalid ldd path {line}")
        manifest.append(f"file /lib/{name} {path} 0755 0 0")
    return manifest


def build_initramfs(work, out, manifest, image, files, backend):
    args = ["/qemu", "-no-user-config", "-nodefaults", "-display", "none", "-nic", "none",
            "-monitor", "none", "-machine", MACHINE, "-accel", "kvm,kernel-irqchip=off", "-cpu", "host",
            "-m", "256M" if image == "uefi" else "64M", "-smp", "1", "-serial", "pipe:/dev/vport0p2",
            "-qmp", "pipe:/dev/vport0p1", "-S", "-no-reboot", "-no-shutdown"]
    entries = [*manifest, f"file /init {work / 'init'} 0755 0 0"]
    if image == "uefi":
        names = ("/code.fd", "/vars.fd", "/esp.qcow2")
        entries.extend(f"file {name} {path} 0600 0 0" for name, path in zip(names, files))
        args.extend(flash_args(*names))
    else:
        entries.append(f"file /test.bin {work / (image + '.bin')} 0444 0 0")
        if image == "boot":
            args += ["-kernel", "/test.bin", "-append", BOOTARGS]
        else:
            args += ["-device", f"loader,file=/test.bin,addr={ENTRY:#x},cpu-num=0,force-raw=on"]
        if image == "block":
            (work / "sectors.raw").write_bytes(DISK)
            entries.append(f"file /sectors.raw {work / 'sectors.raw'} 0444 0 0")
            args += ["-object", "iothread,id=io0", "-global", "virtio-mmio.force-legacy=false",
                     "-drive", "if=none,id=vd,format=raw,readonly=on,file=/sectors.raw",
                     "-device", "virtio-blk-device,drive=vd,bus=virtio-mmio-bus.0,iothread=io0"]
    (work / "qemu_args.h").write_text("".join(f"{json.dumps(arg)},\n" for arg in args))
    init = work / "init"
    run([CLANG, "--target=aarch64-linux-gnu", "-isystem", KDIR / "usr/include", "-I", out / "include",
         "-I", work, "-nostdlib", "-static", "-ffreestanding", "-fno-stack-protector", "-fno-builtin",
         "-mgeneral-regs-only", "-Oz", "-Wall", "-Wextra", "-Werror", "-fuse-ld=lld", "-Wl,-e,_start",
         f"-DSH_NATIVE={int(backend == 'el1')}", LINUX / "init.c", LINUX / "payload.S", "-o", init])
    init.chmod(0o600)  # Only the copy in the private initramfs is executable.
    listing = work / "init.manifest"
    listing.write_text("\n".join(entries) + "\n")
    with (work / "init.cpio").open("wb") as archive:
        subprocess.run([out / "usr/gen_init_cpio", listing], cwd=work, stdout=archive, check=True)


def prepare_images(work, cases):
    raw = [name for name in cases if name not in ("boot", "uefi")]
    if raw:
        obj = work / "virt.o"
        run([CLANG, "-c", "tests/virt.S", "-o", obj])
        for name in raw:
            run(["llvm-objcopy", "--dump-section", f".rodata.sh_{name}={work / (name + '.bin')}", obj])
    if "boot" in cases:
        build_boot_image(work, CLANG, run)


def read_ram(q, channel, start, length):
    q.command("pmemsave", val=start, size=length, filename="/dev/vport0p3")
    buf = bytearray()
    while len(buf) < length:
        chunk = channel.recv(length - len(buf))
        require(chunk, "short RAM read through virtio-serial")
        buf += chunk
    return bytes(buf)


def read_uart(channel, timeout=.1):
    data = bytearray()
    while select.select([channel], [], [], timeout)[0]:
        chunk = channel.recv(8192)
        if not chunk:
            break
        data.extend(chunk)
        require(len(data) <= 1 << 20, "excessive UART output")
        timeout = .02
    return bytes(data)


def validate_image(q, uart, read, image):
    """Check the same results via a serial channel or a local pmemsave file."""
    stats = vcpu_stats(q)
    words = struct.unpack("<8Q", read(RESULTS, 64))
    require(not stats["emulation_failures"] and stats["system_events"] == 1 and (stats.get("el1_entries") or stats.get("instructions")),
            f"bad module counters {stats}")
    if image == "boot":
        stub = read(RAM, 40)
        dtb, entry = struct.unpack_from("<QQ", stub, 24)
        magic, size = struct.unpack(">II", read(dtb, 8))
        require(magic == 0xd00dfeed and entry == IMAGE and not uart and
                words[:6] == (dtb, 0, 4, 0x3c0, magic, size) and
                struct.pack("<QQ", *words[6:]) == BOOTARGS.encode(), f"bad boot state {words}")
        result = f"Image {entry:#x}, DTB {dtb:#x}, {BOOTARGS}"
    else:
        result = check_results(image, words, uart, True)
    if image == "block":
        sector = read(ENTRY + 0x1800, 512)
        used = struct.unpack("<HHII", read(ENTRY + 0x1400, 12))
        require(sector == DISK[3 * 512:4 * 512] and used == (0, 1, 0, 513) and
                stats["mmio_exit_kernel"] == 1, f"disk or IOEVENTFD mismatch {stats}, {used}")
    if image == "irq":
        require(stats["irq_injections"] == 2 and stats["timer_notifications"] == 4,
                f"timer IRQ mismatch {stats}")
    require(stats["stage1_faults"] == {"mmu": 1, "el0": 3}.get(image, 0), f"bad MMU counters {stats}")
    if "el1_entries" in stats:
        require(stats["el1_code_pages"] and stats["el1_fetch_faults"] and "instructions" not in stats,
                f"EL1 page execution missing {stats}")
        print(f"PASS EL1 module {image} {result}, {stats}", flush=True)
    else:
        print(f"PASS module {image} {result}, {stats['instructions']} instructions", flush=True)


def run_inner(ports, image, app_size, baseline, backend):
    with ports[1].makefile("rwb", buffering=0) as stream:
        q = QMP(SimpleNamespace(stdin=stream, stdout=stream), timeout=60)
        require(q.command("query-kvm")["enabled"], "inner QEMU is not using /dev/kvm")
        require(q.command("query-status")["status"] == "prelaunch", "expected paused inner QEMU")
        start = time.monotonic()
        q.end = start + (7200 if image == "uefi" else 90)
        q.command("cont")
        serial = bytearray()
        report = start + 5
        while q.command("query-status")["running"]:
            serial.extend(read_uart(ports[2], .5 if image == "uefi" else .02))
            require(len(serial) < 1 << 20, "excessive guest UART output")
            now = time.monotonic()
            if now >= report:
                stats = vcpu_stats(q)
                print(f"{backend} {image} {now - start:.1f}s, {len(serial)} UART bytes, {stats}", flush=True)
                report = now + 30
        serial.extend(read_uart(ports[2]))
        status = q.command("query-status")["status"]
        if status != "shutdown":
            regs = q.command("human-monitor-command", **{"command-line": "info registers"})
            raise RuntimeError(f"inner QEMU {status}, {serial[-1200:]!r}\n{regs}\n{vcpu_stats(q)}")
        if image == "uefi":
            read = verify_boot(q, backend, serial, app_size, time.monotonic() - start)
            require((serial, read) == baseline, "module UART or disk reads differ from TCG")
            print(f"PASS module {len(serial)} UART bytes and disk reads match TCG", flush=True)
        else:
            guest_shutdown(q)
            validate_image(q, bytes(serial), lambda addr, n: read_ram(q, ports[3], addr, n), image)
        q.command("quit")


def outer(work, out, qemu, image, app_size, baseline, backend):
    # Three independent channels carry QMP, PL011 output and QMP pmemsave.
    # No host block devices, /dev/kvm, network adapters or shared folders.
    command = [qemu, "-no-user-config", "-nodefaults", "-machine", MACHINE, "-cpu", "cortex-a55" if backend == "el1" else "cortex-a53",
               "-accel", "tcg", "-m", "1024M" if image == "uefi" else "512M", "-smp", "2",
               "-nic", "none", "-display", "none", "-monitor", "none", "-serial", "stdio", "-no-reboot",
               "-kernel", out / "arch/arm64/boot/Image", "-initrd", "init.cpio", "-append",
               "console=ttyAMA0 panic=-1 rdinit=/init", "-device", "virtio-serial-device,id=vs"]
    env = os.environ.copy()
    env.pop("LD_PRELOAD", None)
    env.pop("SH_TEST_CONTROL", None)
    log = work / (image + ".log")
    with contextlib.ExitStack() as stack:
        ports, children = {}, []
        for n in (1, 2, 3):
            parent, child = socket.socketpair()
            ports[n] = stack.enter_context(parent)
            children.append(stack.enter_context(child))
            parent.settimeout(30)
            command += ["-chardev", f"socket,fd={child.fileno()},id=p{n}", "-device",
                        f"virtserialport,bus=vs.0,chardev=p{n},nr={n},name=p{n}"]
        console = stack.enter_context(log.open("wb"))
        proc = stack.enter_context(subprocess.Popen(command, cwd=work, stdin=subprocess.DEVNULL,
                                                   stdout=console, stderr=subprocess.STDOUT, env=env,
                                                   pass_fds=[c.fileno() for c in children]))
        for child in children:
            child.close()
        try:
            run_inner(ports, image, app_size, baseline, backend)
            require(proc.wait(timeout=30) == 0, f"outer QEMU exit {proc.returncode}")
            messages = log.read_text(errors="replace")
            if backend == "el1":
                print("\n".join(line for line in messages.splitlines() if "el1kvm:" in line), flush=True)
                require("PASS el1kvm live code remap" in messages, "missing VMM remap check")
                require("PASS el1kvm IC IVAU / IALLU" in messages, "missing IC alias check")
                require("PASS el1kvm TTBR1 kernel VA" in messages, "missing TTBR1 check")
                require("PASS el1kvm DAIF X0-X30" in messages, "missing mask and pending IRQ check")
                print("PASS EL1 host remap, IC updates, three GPA aliases, TTBR1 and DAIF", flush=True)
            for marker in ("PASS /dev/kvm direct character device 10:232 mode 0600",
                           "PASS el1kvm real ioctl", "PASS el1kvm unloaded in test guest"):
                require(marker in messages, f"missing kernel test marker {marker}")
            require("FAIL el1kvm" not in messages and "Kernel panic" not in messages, "guest kernel failure")
        except BaseException:
            if proc.poll() is None:
                proc.kill()
                proc.wait()
            print(log.read_text(errors="replace")[-2000:], file=sys.stderr)
            raise


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--backend", choices=("el1", "reference"), default="el1")
    parser.add_argument("--kernel-out", type=Path, default=os.environ.get("SH_LINUX_OUT"),
                        help="dedicated incremental test kernel build directory (default temporary)")
    parser.add_argument("--case", action="append", choices=(*CASES, "uefi"),
                        help="repeat for a subset, default runs all small images")
    args = parser.parse_args()
    cases = args.case or CASES
    qemu = shutil.which("qemu-system-aarch64")
    require(qemu and Path("/system/bin/linker64").is_file(), "requires Termux AArch64 QEMU and linker64")
    with tempfile.TemporaryDirectory(prefix="el1kvm-linux-") as tmp:
        work = Path(tmp).resolve()
        out = args.kernel_out.resolve() if args.kernel_out else work / "out"
        require(all(not any(c in str(p) for c in " ,:\n") for p in (out, work, KDIR, KSRC, LINUX)),
                "unsupported build path")
        module = linux_module(work, out, args.backend)
        manifest = runtime(qemu, module)
        prepare_images(work, cases)
        files, app_size, baseline = (), 0, None
        if "uefi" in cases:
            files, app_size = prepare(work, qemu)
            before = [digest(p) for p in files]
            baseline = boot(work, qemu, files, app_size)
        for image in cases:
            build_initramfs(work, out, manifest, image, files, args.backend)
            outer(work, out, qemu, image, app_size, baseline, args.backend)
        if files:
            require(before == [digest(p) for p in files], "original pflash or disk changed")
        print(f"PASS {len(cases)} Linux boots with real /dev/kvm 10:232, ioctl, mmap, "
              "ownership, IOEVENTFD, MMIO, dirty RAM, WFI, PSCI, stats and module unload", flush=True)


if __name__ == "__main__":
    main()
