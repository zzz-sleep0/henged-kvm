# SPDX-License-Identifier: GPL-2.0
"""QEMU regression cases. Only the explicit device runner opens the real /dev/kvm."""
from contextlib import contextmanager
import errno
import json
import os
import random
import selectors
import shutil
import socket
import struct
import subprocess
import time


RAM = 0x40000000
IMAGE = RAM + 0x80000
ENTRY = 0x40200000  # The first MiB of virt RAM is reserved for the generated DTB.
RESULTS = 0x40300000
UART = 0x09000000
GICC = 0x08010000
VIRTIO = 0x0a000000
DISK = random.Random(0x5348).randbytes(8 * 512)


def require(ok, message):
    if not ok:
        raise RuntimeError(message)


class QMP:
    """Serialize commands and retain asynchronous events, even before a reply."""
    def __init__(self, proc, timeout=15):
        self.proc = proc
        self.end = time.monotonic() + timeout
        self.pending = b""
        self.events = []
        self.version = self.message()["QMP"]["version"]["qemu"]
        self.command("qmp_capabilities")

    def message(self):
        while b"\n" not in self.pending:
            with selectors.DefaultSelector() as poll:
                poll.register(self.proc.stdout, selectors.EVENT_READ)
                require(poll.select(max(0, self.end - time.monotonic())), "QMP timed out")
            data = os.read(self.proc.stdout.fileno(), 8192)
            require(data, "QEMU closed QMP early")
            self.pending += data
        line, self.pending = self.pending.split(b"\n", 1)
        return json.loads(line)

    def command(self, name, **kwargs):
        request = {"execute": name, "id": name, "arguments": kwargs}
        self.proc.stdin.write(json.dumps(request).encode() + b"\n")
        self.proc.stdin.flush()
        while True:
            reply = self.message()
            if "event" in reply:
                self.events.append(reply)
                continue
            require(reply.get("id") == name and "return" in reply, f"QMP {name}: {reply}")
            return reply["return"]

    def event(self, name):
        while True:
            for event in self.events:
                if event["event"] == name:
                    return event.get("data", {})
            msg = self.message()
            require("event" in msg, f"expected QMP event {name}, got {msg}")
            self.events.append(msg)


def trace_entries(log):
    records = []
    # The dirty-rate worker can still be writing a trace record while QMP runs.
    for line in log.splitlines(keepends=True):
        if not line.endswith("\n") or not line.startswith("sh-test kind="):
            continue
        fields = dict(field.split("=", 1) for field in line.split()[1:])
        records.append({k: v if k == "op" else int(v, 0) for k, v in fields.items()})
    return records


def checked_entries(log):
    rows = trace_entries(log)
    require(rows and all(r["kind"] in (0, 1, 2) for r in rows), "absent adapter or unexpected fd")
    allowed = {("KVM_GET_REG_LIST", -errno.E2BIG),
               ("KVM_CREATE_DEVICE", -errno.ENODEV), ("KVM_RUN", -errno.EINTR),
               ("KVM_RUN", -errno.EAGAIN)}
    for row in rows:
        require(row["ret"] >= 0 or (row["op"], row["ret"]) in allowed,
                f"unexpected ioctl failure: {row}")

    return rows


def check_trace(log, image, serial, ioeventfd=True):
    rows = checked_entries(log)

    def calls(op):
        return [r for r in rows if r["op"] == "KVM_" + op]

    require(any(r["ret"] == 12 for r in calls("GET_API_VERSION")), "missing API probe")
    require(any(r.get("cap") == 144 and r["ret"] == 1 for r in calls("CHECK_EXTENSION")),
            "QEMU did not negotiate KVM_CAP_ARM_USER_IRQ v1")
    require(calls("CREATE_VM") and calls("CREATE_VCPU") and calls("GET_VCPU_MMAP_SIZE"),
            "missing VM or vCPU setup")
    require(any(r.get("features") == 4 for r in calls("ARM_VCPU_INIT")), "PSCI v0.2 not requested")
    require(any(r["gpa"] == 0x40000000 and r["size"] == 64 << 20
                for r in calls("SET_USER_MEMORY_REGION")), "virt RAM was not registered")
    regs = calls("GET_REG_LIST")
    require([(r["n"], r["ret"]) for r in regs[:2]] == [(165, -errno.E2BIG), (165, 0)],
            f"incomplete two-phase register enumeration: {regs}")
    require(calls("SET_ONE_REG") and calls("GET_ONE_REG"), "no register synchronization")
    require(calls("SET_VCPU_EVENTS") and calls("GET_VCPU_EVENTS"), "no vCPU event synchronization")
    require(any(r.get("cap") == 177 for r in calls("ENABLE_CAP")), "NISV was not enabled")
    runs = calls("RUN")
    if not image:
        require(not runs, "paused test attempted KVM_RUN")
        return
    require(0 < len(runs) <= 128, "KVM_RUN count out of range")
    for row in runs:
        require((row["ret"], row["reason"]) in {(0, 6), (0, 24), (0, 28), (-errno.EINTR, 10),
                                              (-errno.EAGAIN, 0)}, f"unexpected exit: {row}")
    require([r.get("event") for r in runs if r["reason"] == 24] == [1],
            "expected one guest-requested shutdown")
    nisv = [r for r in runs if r["reason"] == 28]
    aborts = [r for r in calls("SET_VCPU_EVENTS") if r["dabt"]]
    require(len(nisv) == len(aborts) == int(image == "nisv"), f"unexpected NISV/abort: {nisv}, {aborts}")
    if nisv:
        require(nisv[0]["ipa"] == 0x50000000 and nisv[0]["iss"] == 7 and
                nisv[0]["pc"] == ENTRY + 0x20 and rows.index(nisv[0]) < rows.index(aborts[0]),
                f"wrong pair fault: {nisv}")
    mmio = [r for r in runs if r["reason"] == 6]
    output = bytes(r["data"] for r in mmio if r["addr"] == UART and r["write"])
    require(output == serial, "UART file does not match MMIO writes")
    if image == "boot":
        require(runs[0]["entry"] == RAM and not mmio, "expected entry through the RAM stub")
        require(all(IMAGE <= r["pc"] < IMAGE + 0x10000 for r in runs if r["reason"] != 10),
                "boot program left its image")
    elif image == "virt":
        require(len(mmio) == 5 and mmio[0]["addr"] == UART + 0xfe0 and not mmio[0]["write"],
                "missing PL011 peripheral ID read")
    elif image == "irq":
        # Check both directions of the GICv2 protocol, not just the text output.
        levels = []
        for row in runs:
            if row["levels"] != (levels[-1] if levels else 0):
                levels.append(row["levels"])
        require(levels == [1, 0, 2, 0], f"timer level transitions: {levels}")
        assertions = [r for r in calls("IRQ_LINE") if r["level"]]
        require(len(assertions) >= 2 and all(r["irq"] == 0 for r in assertions),
                "QEMU did not assert both CPU IRQs")
        require([r["pc"] for r in mmio if r["addr"] == GICC + 12 and not r["write"]] ==
                [ENTRY + 0xa80] * 2, "missing EL1h vector acknowledgements")
        require([r["data"] for r in mmio if r["addr"] == GICC + 16 and r["write"]] == [27, 30],
                "unexpected GICC_EOIR interrupt numbers")
    elif image == "block":
        notify = VIRTIO + 0x50
        events = [(r["addr"], r["len"], r["flags"], r["match"]) for r in calls("IOEVENTFD")]
        expected = [(notify, 4, 1, 0), (notify, 4, 5, 0)] if ioeventfd else []
        require(events == expected, f"queue 0 eventfd lifecycle: {events}")
        kicks = [(r["len"], r["write"], r["data"]) for r in mmio if r["addr"] == notify]
        require(kicks == ([] if ioeventfd else [(4, 1, 0)]), f"unexpected QueueNotify: {kicks}")
        require(len(mmio) == (40 if ioeventfd else 41), "unexpected virtio MMIO count")
        require([r["data"] for r in mmio if r["addr"] == VIRTIO + 0x70 and r["write"]] ==
                [0, 1, 3, 11, 15], "invalid virtio status transition")
        require([(r["addr"], r["write"], r["data"]) for r in mmio[-4:]] ==
                [(GICC + 12, 0, 0), (VIRTIO + 0x60, 0, 0), (VIRTIO + 0x64, 1, 1),
                 (GICC + 16, 1, 48)], "missing virtio interrupt acknowledgment")
    elif image == "mmu":
        require([(r["addr"], r["pc"], r["len"], r["write"]) for r in mmio] ==
                [(UART + 0x24, 0x60000110, 4, 1), (UART + 0x24, 0x60000114, 4, 0)],
                f"stage 1 must exit only on translated PL011, got {mmio}")
    elif image == "abort":
        require([(r["addr"], r["len"], r["write"]) for r in mmio] ==
                [(UART + 0x24, 4, 1), (UART + 0x24, 4, 0), (0x50000000, 8, 0)],
                "unexpected original el1mmio device sequence")
    else:
        require(not mmio, f"unexpected device access from {image}")


def check_stats(qmp, image, log, ioeventfd=True):
    schemas = {s["target"]: s["stats"] for s in qmp.command("query-stats-schemas", provider="kvm")
               if s["provider"] == "kvm"}
    require(set(schemas) == {"vm", "vcpu"}, "missing KVM statistics schemas")

    def values(target):
        result = qmp.command("query-stats", target=target, providers=[{"provider": "kvm"}])
        require(len(result) == 1 and result[0]["provider"] == "kvm", f"bad KVM statistics: {result}")
        stats = {s["name"]: s["value"] for s in result[0]["stats"]}
        require(set(stats) == {s["name"] for s in schemas[target]}, f"{target} stats schema mismatch")
        return stats

    vm, cpu = values("vm"), values("vcpu")
    rows = trace_entries(log.read_text())
    runs = [r for r in rows if r["op"] == "KVM_RUN"]
    require(vm["memslot_updates"] >= 1 and cpu["run_calls"] == len(runs),
            f"unexpected VM/vCPU counters: {vm}, {cpu}")
    if image == "boot":
        # The compiler and the DTB layout determine the precise instruction count.
        budgets = sum(r["ret"] == -errno.EAGAIN for r in runs)
        require(budgets > 0 and 0 < cpu["instructions"] - 1024 * budgets <= 1024,
                f"invalid boot retirement count across {budgets} full runs: {cpu}")
    else:
        count = {None: 0, "virt": 17, "irq": 48, "calls": 66, "abort": 26, "nisv": 30,
                 "mmu": 55, "svc": 72, "el0": 81, "alu": 58, "block": 92}[image]
        require(cpu["instructions"] == count, f"wrong {image} instruction count: {cpu}")
    expected = {"stage1_faults": {"mmu": 1, "el0": 3}.get(image, 0),
                "svc_exceptions": {"svc": 2, "el0": 1}.get(image, 0),
                "mmio_exit_kernel": int(image == "block" and ioeventfd),
                "mmio_exit_user": sum(r["reason"] == 6 for r in runs),
                "system_events": int(bool(image)), "emulation_failures": 0,
                "hvc_exit_stat": 2 if image == "virt" else int(bool(image)),
                "timer_notifications": 4 if image == "irq" else 0,
                "wfi_exit_stat": {"irq": 2, "block": 1}.get(image, 0),
                "irq_injections": 2 if image == "irq" else 0, "fiq_injections": 0}
    require(all(cpu[k] == v for k, v in expected.items()), f"stats mismatch: {cpu} vs {expected}")
    require(vm["irq_line_changes"] == {"irq": 4, "block": 2}.get(image, 0), f"unexpected IRQ changes: {vm}")
    require(vm["ioeventfd_updates"] == 2 * expected["mmio_exit_kernel"], f"eventfd updates: {vm}")
    return cpu


def start_dirty_rate(qmp, log):
    """Begin QEMU's own bitmap measurement and wait for the initial clear."""
    rows = trace_entries(log.read_text())
    require(any(r["op"] == "KVM_ENABLE_CAP" and r["cap"] == 168 and r["opts"] == 3
                for r in rows), "expected manual dirty log with initial bits set")
    ram = next(r for r in rows if r["op"] == "KVM_SET_USER_MEMORY_REGION"
               and r["gpa"] == 0x40000000 and r["size"] == 64 << 20)
    pages = ram["size"] // os.sysconf("SC_PAGE_SIZE")
    qmp.command("calc-dirty-rate", mode="dirty-bitmap", **{"calc-time": 1})
    while time.monotonic() < qmp.end:
        slot = [r for r in trace_entries(log.read_text()) if r.get("slot") == ram["slot"]]
        if any(r["op"] == "KVM_CLEAR_DIRTY_LOG" and r["first"] == 0 and r["count"] == pages
               and r["ret"] == 0 for r in slot):
            require(any(r.get("dirty") == pages and r["last"] == pages - 1 for r in slot),
                    f"missing initial bitmap for RAM slot: {slot}")
            return ram
        time.sleep(0.005)
    raise RuntimeError("QEMU did not clear the initial RAM bitmap")


def check_dirty_rate(qmp, log, ram):
    while time.monotonic() < qmp.end:
        rate = qmp.command("query-dirty-rate")
        if rate["status"] == "measured":
            break
        time.sleep(0.02)
    else:
        raise RuntimeError("QEMU did not finish the bitmap measurement")
    require(rate["mode"] == "dirty-bitmap", f"wrong measurement mode: {rate}")
    pages = [r for r in trace_entries(log.read_text()) if r["op"] == "KVM_GET_DIRTY_LOG"
             and r["slot"] == ram["slot"]]
    expected = (RESULTS - ram["gpa"]) // os.sysconf("SC_PAGE_SIZE")
    require(len(pages) >= 2 and pages[-1]["dirty"] == 1 and pages[-1]["last"] == expected,
            f"expected just physical result page {expected}, got {pages}")
    print(f"PASS QEMU dirty-bitmap initial clear, only RAM page {expected} dirty", flush=True)


@contextmanager
def launch(case, qemu, adapter, data=None, *, uart=None, incoming=False, ioeventfd=True, bootargs=None,
           device=None):
    """Start a paused QEMU with the requested accelerator and private UART."""
    require(not (adapter and device), "ambiguous KVM backend")
    case.mkdir()
    control = case / "control"
    env = os.environ.copy()
    env.pop("LD_PRELOAD", None)
    env.pop("SH_TEST_CONTROL", None)
    if adapter:
        control.touch(mode=0o600, exist_ok=False)
        env.update(SH_TEST_CONTROL=str(control), LD_PRELOAD=str(adapter))
        accel = f"kvm,device={control},kernel-irqchip=off"
    elif device:
        accel = "kvm,kernel-irqchip=off"
    else:
        accel = "tcg"
    args = [qemu, "-no-user-config", "-nodefaults", "-display", "none", "-S", "-nic", "none",
            "-machine", "virt,highmem=off,gic-version=2", "-accel", accel,
            "-cpu", "host" if adapter or device else "cortex-a53", "-m", "64M", "-smp", "1", "-qmp", "stdio"]
    passed = ()
    if data and data.name == "block.bin":
        disk = case / "sectors.raw"
        disk.write_bytes(DISK)
        device = "virtio-blk-device,drive=vd,bus=virtio-mmio-bus.0"
        if ioeventfd:
            args += ["-object", "iothread,id=io0"]
            device += ",iothread=io0"
        else:
            args += ["-global", "virtio-mmio.ioeventfd=false"]
        args += ["-global", "virtio-mmio.force-legacy=false",
                 "-drive", f"if=none,id=vd,format=raw,readonly=on,file={disk}", "-device", device]
    if data or incoming:
        args += ["-no-reboot", "-no-shutdown"]
        if uart is None:
            args += ["-serial", "file:uart"]
        else:
            passed = (uart.fileno(),)
            args += ["-chardev", f"socket,id=uart,fd={uart.fileno()}", "-serial", "chardev:uart"]
        if incoming:
            require(data is None, "the destination must not have a loader")
            args += ["-incoming", "defer"]
        elif bootargs is not None:
            args += ["-kernel", data, "-append", bootargs]
        else:
            args += ["-device", f"loader,file={data},addr={ENTRY:#x},cpu-num=0,force-raw=on"]
    log = case / "trace.log"
    with log.open("wb") as err, subprocess.Popen(args, cwd=case, env=env, stdin=subprocess.PIPE,
                                                 stdout=subprocess.PIPE, stderr=err, pass_fds=passed) as proc:
        try:
            qmp = QMP(proc)
            status = qmp.command("query-status")
            expected = "inmigrate" if incoming else "prelaunch"
            require(not status["running"] and status["status"] == expected, f"bad status: {status}")
            kvm = qmp.command("query-kvm")
            require(kvm["enabled"] == bool(adapter or device), f"unexpected accelerator: {kvm}")
            if device:
                device(qmp, incoming)
            cpus = qmp.command("query-cpus-fast")
            require(len(cpus) == 1 and cpus[0]["target"] == "aarch64", f"unexpected CPUs: {cpus}")
            if uart is not None:
                uart.close()  # Only the child retains this side of the socketpair.
            yield qmp, log
            qmp.command("quit")
            require(proc.wait(timeout=5) == 0, f"QEMU returned {proc.returncode}")
            if adapter:
                require(control.is_file() and not control.stat().st_size, "control file modified")
        except BaseException as exc:
            if proc.poll() is None:
                proc.kill()
                proc.wait()
            if not isinstance(exc, Exception):
                raise
            lines = [s for s in log.read_text(errors="replace").splitlines()
                     if "ONE_REG" not in s or "ret=-" in s]
            raise SystemExit(f"QEMU {case.name}: {exc}\n" + "\n".join(lines[-30:])) from exc


def guest_shutdown(qmp):
    event = qmp.event("SHUTDOWN")
    require(event.get("guest") and event.get("reason") == "guest-shutdown",
            f"unexpected shutdown: {event}")
    qmp.event("STOP")
    require(not qmp.command("query-status")["running"], "vCPU still running")


def read_memory(qmp, case, name, addr, size):
    qmp.command("pmemsave", val=addr, size=size, filename=name)
    data = (case / name).read_bytes()
    require(len(data) == size, f"short QMP read from {addr:#x}")
    return data


def read_results(qmp, case, name):
    return struct.unpack("<8Q", read_memory(qmp, case, name, RESULTS, 64))


def build_boot_image(work, clang, run):
    elf, data = work / "boot.elf", work / "boot.bin"
    run([clang, "--target=aarch64-none-elf", "-mgeneral-regs-only", "-ffreestanding", "-nostdlib",
         "-Wall", "-Wextra", "-Werror", "-fno-stack-protector", "-fno-builtin", "-Oz", "-fuse-ld=lld",
         "-Wl,-T,tests/boot.ld", "tests/boot.S", "tests/boot.c", "-o", elf])
    run(["llvm-objcopy", "-O", "binary", elf, data])
    payload = data.read_bytes()
    header = struct.unpack_from("<II6QII", payload)
    require(header[2:] == (IMAGE - RAM, len(payload), 2, 0, 0, 0, 0x644d5241, 0),
            f"wrong AArch64 Image header: {header}")
    return data


def boot_image(work, qemu, reference, clang, run):
    """Exercise QEMU's ARM Image loader and a freestanding C device tree reader."""
    data = build_boot_image(work, clang, run)
    payload = data.read_bytes()
    for number, args in enumerate(("sh-boot=12345678", "sh-boot=A5b6C7d8")):
        results = []
        for adapter in (reference, None):
            case = work / (("reference" if adapter else "tcg") + f"-boot-{number}")
            with launch(case, qemu, adapter, data, bootargs=args) as (qmp, log):
                if adapter:
                    check_trace(log.read_text(), None, b"")
                    check_stats(qmp, None, log)
                stub = read_memory(qmp, case, "stub", RAM, 40)
                dtb, entry = struct.unpack_from("<QQ", stub, 24)
                require(entry == IMAGE and RAM <= dtb <= RAM + (64 << 20) - 40 and not dtb % 8,
                        f"unexpected ARM boot addresses: {dtb:#x}, {entry:#x}")
                require(read_memory(qmp, case, "loaded", entry, len(payload)) == payload,
                        "loaded Image bytes differ from the linked binary")
                magic, size = struct.unpack(">II", read_memory(qmp, case, "dtb-header", dtb, 8))
                require(magic == 0xd00dfeed and 40 <= size <= min(2 << 20, RAM + (64 << 20) - dtb),
                        f"bad DTB header: {magic:#x}, {size:#x}")
                tree = read_memory(qmp, case, "dtb", dtb, size)
                require(args.encode() + b"\0" in tree, "QEMU omitted the requested bootargs")
                qmp.command("cont")
                guest_shutdown(qmp)
                words = read_results(qmp, case, "results")
                require(words[:6] == (dtb, 0, 4, 0x3c0, magic, size) and
                        struct.pack("<QQ", *words[6:]) == args.encode(),
                        f"bad boot state or /chosen/bootargs: {tuple(map(hex, words))}")
                results.append(words)
                if adapter:
                    stats = check_stats(qmp, "boot", log)
            require(not (case / "uart").read_bytes(), "unexpected boot UART output")
            if adapter:
                check_trace(log.read_text(), "boot", b"")
        require(results[0] == results[1], "C boot results differ from TCG")
        print(f"PASS QEMU -kernel C Image {entry:#x}, DTB {dtb:#x}, EL1, DAIF masked, MMU off, "
              f"{args}, {stats['instructions']} instructions, 64 bytes match TCG", flush=True)


def check_block(qmp, case):
    qmp.command("pmemsave", val=ENTRY + 0x1400, size=12, filename="used")
    qmp.command("pmemsave", val=ENTRY + 0x1800, size=512, filename="sector")
    used = struct.unpack("<HHII", (case / "used").read_bytes())
    require(used == (0, 1, 0, 513), f"unexpected virtio used ring: {used}")
    require((case / "sector").read_bytes() == DISK[3 * 512:4 * 512], "wrong sector data")
    stats = next(s["stats"] for s in qmp.command("query-blockstats") if s["device"] == "vd")
    require(stats["rd_bytes"] == 512 and stats["rd_operations"] == 1 and not stats["wr_bytes"],
            f"expected a single read-only request: {stats}")
    require((case / "sectors.raw").read_bytes() == DISK, "test disk changed")


def drive(work, qemu, adapter, image=None, *, ioeventfd=True):
    """Start paused. Only resume after confirming the backend and QMP status."""
    mode = "reference" if adapter else "tcg"
    if image == "block" and adapter:
        mode += "+ioeventfd" if ioeventfd else "+mmio"
    case = work / f"{mode}-{image or 'init'}"
    data = work / (image + ".bin") if image else None
    with launch(case, qemu, adapter, data, ioeventfd=ioeventfd) as (qmp, log):
        version = ".".join(str(qmp.version[k]) for k in ("major", "minor", "micro"))
        if adapter:
            # This also checks the paused-only test and its no-RUN guarantee.
            check_trace(log.read_text(), None, b"")
            check_stats(qmp, None, log)
        if image:
            ram = start_dirty_rate(qmp, log) if adapter and image == "mmu" else None
            qmp.command("cont")
            guest_shutdown(qmp)
            words = read_results(qmp, case, "results")
            if image == "block":
                check_block(qmp, case)
            if ram:
                check_dirty_rate(qmp, log, ram)
            if adapter:
                check_stats(qmp, image, log, ioeventfd)
    serial = (case / "uart").read_bytes() if image else b""
    if adapter:
        check_trace(log.read_text(), image, serial, ioeventfd)
    if not image:
        print(f"PASS QEMU {version} paused, prelaunch, 1 ARM64 vCPU, 165 regs, no RUN", flush=True)
        return
    result = check_results(image, words, serial, bool(adapter))
    print(f"PASS QEMU {mode}, {result}, guest-shutdown", flush=True)
    return words, serial


def check_results(image, words, serial, kvm):
    if image == "virt":
        version = words[0]
        require(version == 2 if kvm else version >= 2, f"unexpected PSCI {version:#x}")
        require(serial == b"SH" + bytes([48 + (version & 255)]) + b"\n", f"UART {serial!r}")
        result = f"PL011 ID, PSCI {version >> 16}.{version & 0xffff}, UART {serial!r}"
    elif image == "irq":
        require(serial == b"KN\n", f"unexpected timer UART: {serial!r}")
        result = "GICv2 IRQ 27/30, WFI and ERET"
    elif image == "abort":
        # QEMU 11.1's generic KVM MMIO path ignores failed transactions.
        # Record this difference explicitly. Never synthesize a reply in the adapter.
        fault = (0, 0, 0, 0) if kvm else (0x33, 0x96000010, ENTRY + 0x120, 0x50000000)
        expected = (0x55, UART + 0x24, 0x5678, *fault, 0x50000000)
        require(words == expected, f"unexpected el1mmio results: {words} vs {expected}")
        result = f"original el1mmio, PL011 divisor 0x5678, hole={words[3]:#x}, ESR={words[4]:#x}"
    elif image == "mmu":
        expected = (0x55, 0x6001e024, 0x5678, 0x33, 0x96000007, 0x60000120,
                    0x6001f000, 0x6001f000)
        require(words == expected, f"stage 1 results: {tuple(map(hex, words))}")
        result = "TTBR0 2 MiB + 4 KiB, PL011 alias, L3 fault ESR 0x96000007, ERET 0x55"
    elif image == "block":
        expected = (0x74726976, 2, 2, 8, 48, 1, 1, 0)
        require(words == expected, f"virtio-blk results: {tuple(map(hex, words))}")
        result = "virtio-blk sector 3, 512 bytes, completion 513, GIC INTID 48"
    elif image == "alu":
        expected = (0x7fffffffffffffff, 0x30000000, 0x90000000, 0x7fffffff,
                    0x70000000, 0xffffffff, 0x60000000, 13)
        require(words == expected, f"ALU results: {tuple(map(hex, words))}")
        result = "32/64-bit overflow, NZCV, CBZ/CBNZ, backward B.cond, loop sum 13"
    elif image == "svc":
        expected = (0x55, 42, 0x56000000, 42, 42, 0x60000110, 0, 0x55)
        require(words == expected, f"SVC results: {tuple(map(hex, words))}")
        result = "original el1guest twice, SVC #0, result 42, return 0x55"
    elif image == "el0":
        expected = (0x9200000f, 0x60001000, 0x9200004f, 0x60001010,
                    0x8200000f, 0x60005000, 0x56001234, 0x60004210)
        require(words == expected, f"EL0 results: {tuple(map(hex, words))}")
        result = "EL0 AP read/write and UXN faults, EL1 vector, SVC #0x1234"
    elif image == "nisv":
        expected = (0x50000000, 0x55, 0x33, 0x33, 0x96000010, ENTRY + 0x20, 0x50000000, 0)
        require(words == expected, f"unexpected pair abort results: {words}")
        result = "pair load abort, original handler 0x33, ESR 0x96000010, SP unchanged"
    else:
        require(words == (84, 5, 1047, 47, 1089, 89, 1132, 132), f"unexpected RAM: {words}")
        result = f"QMP RAM X0={words[::2]}, TPIDR_EL0={words[1::2]}"
    return result


def wait_for_wfi(qmp, log):
    while time.monotonic() < qmp.end and qmp.proc.poll() is None:
        rows = trace_entries(log.read_text())
        if any(r["op"] == "KVM_RUN" and r["ret"] == -errno.EAGAIN and r["pc"] == 0x60000a4c
               for r in rows):
            return
        time.sleep(0.005)
    raise RuntimeError("guest did not block in the synchronous exception vector")


def wait_migration(qmp, state="completed", progress=0):
    while time.monotonic() < qmp.end:
        result = qmp.command("query-migrate")
        require(result.get("status") not in {"failed", "cancelled"}, f"migration failed: {result}")
        ram = result.get("ram", {})
        if result.get("status") == state and ram.get("total", 0) - ram.get("remaining", 0) >= progress:
            return result
        require(result.get("status") not in {"pre-switchover", "completed"},
                f"missed migration state {state}: {result}")
        time.sleep(0.005)
    raise RuntimeError(f"migration did not reach {state}")


CHECKPOINT = (0x4242,) + (0,) * 7
RESUMED = (0x4242, 0x33, 0x8484, 0x33, 0x96000007, 0x600000a0, 0x6001f000, ord("M"))


def live_migration(work, qemu, adapter, data, *, device=None):
    """Redirty the result page in active pre-copy, then check it at the peer."""
    require(bool(adapter) != bool(device), "select exactly one KVM backend for migration")
    if device:
        from check_uefi import vcpu_stats

    def waiting(q, log):
        if adapter:
            return wait_for_wfi(q, log)
        while time.monotonic() < q.end:
            stats = vcpu_stats(q)
            require(not stats["emulation_failures"], f"migration guest failed {stats}")
            if stats["wfi_exit_stat"] and stats["el1_entries"]:
                return
            time.sleep(.005)
        raise RuntimeError("missing WFI during migration")

    src, dst = work / "live-source", work / "live-destination"
    # Both processes use private subdirectories under the same temporary root.
    # A relative Unix socket path also fits Android's sockaddr_un.sun_path.
    uri = "unix:../precopy.sock"
    left, a = socket.socketpair()
    right, b = socket.socketpair()
    with (left, a, right, b,
          launch(dst, qemu, adapter, uart=b, incoming=True, device=device) as (target, target_log),
          launch(src, qemu, adapter, data, uart=a, device=device) as (source, source_log)):
        left.settimeout(5)
        right.settimeout(5)
        target.command("migrate-incoming", uri=uri)
        if adapter:
            check_trace(source_log.read_text(), None, b"")
        source.command("cont")
        require(left.recv(1) == b"W", "missing live migration ready byte")
        waiting(source, source_log)
        # Throttle the first pass so the write happens while the source is
        # running, well after QEMU starts clearing the RAM slot's bitmap.
        source.command("migrate-set-capabilities",
                       capabilities=[{"capability": "pause-before-switchover", "state": True}])
        source.command("migrate-set-parameters", **{"max-bandwidth": 1200000, "downtime-limit": 1})
        source.command("migrate", uri=uri)
        wait_migration(source, "active", progress=64 << 20)
        if adapter:
            before = trace_entries(source_log.read_text())
            slot = next(r["slot"] for r in before if r.get("gpa") == 0x40000000)
            require(any(r["op"] == "KVM_CLEAR_DIRTY_LOG" and r["slot"] == slot for r in before),
                    "guest RAM dirty tracking did not start")
        require(read_results(source, src, "before") == CHECKPOINT, "wrong initial result page")
        require(source.command("query-status")["running"], "source stopped before the guest store")
        left.sendall(b"R")
        require(left.recv(1) == b"R", "guest did not acknowledge RAM update")
        modified = (ord("R"),) + CHECKPOINT[1:]
        require(read_results(source, src, "modified") == modified, "guest did not update RAM")
        require(source.command("query-migrate")["status"] == "active", "late update outside pre-copy")
        source.command("migrate-set-parameters", **{"max-bandwidth": 128 << 20})
        wait_migration(source, "pre-switchover")
        require(not source.command("query-status")["running"], "source must stop at switchover")
        source.command("migrate-continue", state="pre-switchover")
        status = wait_migration(source)
        wait_migration(target)
        require(status["ram"]["dirty-sync-count"] >= 2, "no migration bitmap resync")
        if adapter:
            later = checked_entries(source_log.read_text())[len(before):]
            sync = [r for r in later if r.get("slot") == slot and r["op"] == "KVM_GET_DIRTY_LOG"]
            page = (RESULTS - 0x40000000) // os.sysconf("SC_PAGE_SIZE")
            require(any(r["dirty"] == 1 and r["last"] == page for r in sync) and not sync[-1]["dirty"],
                    f"did not resynchronize just the modified guest page: {sync}")
        require(target.command("query-status")["status"] == "paused", "unexpected target runstate")
        if device:
            require(not vcpu_stats(target)["run_calls"], "destination ran before cont")
        require(read_results(target, dst, "restored") == modified, "pre-copy missed guest store")
        target.command("cont")
        waiting(target, target_log)
        right.sendall(b"M")
        require(right.recv(1) == b"M", "UART did not resume after live migration")
        guest_shutdown(target)
        words = read_results(target, dst, "after")
        require(words == (ord("R"),) + RESUMED[1:], f"bad live migration result: {words}")
        if adapter:
            runs = [r for r in checked_entries(target_log.read_text()) if r["op"] == "KVM_RUN"]
            require(runs[0]["entry"] == 0x60000a4c and [r.get("event") for r in runs if "event" in r] == [1],
                    "wrong destination PC or shutdown")
        else:
            stats = vcpu_stats(target)
            require(stats["system_events"] == 1 and stats["el1_sys_eret"] and not stats["emulation_failures"],
                    f"bad destination events {stats}")
    if adapter:
        print(f"PASS QEMU live pre-copy via Unix socket, RAM page {page} changed in flight, "
              "resynchronized, resumed and verified", flush=True)
    else:
        print(f"PASS phone /dev/kvm live pre-copy, {status['ram']['dirty-sync-count']} dirty syncs, "
              f"new UART input, ERET, RAM {words}", flush=True)


def checkpoint(work, qemu, adapter, data):
    """Pause and exit the source, restore without a loader, then supply UART input.

    Keep the transport entirely local. A separate socket pair for the destination
    proves it consumes a new input after restore. TCG runs straight through.
    """
    stream = work / "checkpoint.vm"
    results = []
    for phase in ("source", "destination", "tcg"):
        case = work / ("checkpoint-" + phase)
        incoming = phase == "destination"
        backend = None if phase == "tcg" else adapter
        host, guest = socket.socketpair()
        with host, guest, launch(case, qemu, backend, None if incoming else data,
                                 uart=guest, incoming=incoming) as (qmp, log):
            host.settimeout(5)
            if incoming:
                qmp.command("migrate-incoming", uri=f"file:{stream}")
                wait_migration(qmp)
                require(qmp.command("query-status")["status"] == "paused", "destination not paused")
                require(read_results(qmp, case, "restored") == saved, "RAM changed during restore")
                require(not any(r["op"] == "KVM_RUN" for r in trace_entries(log.read_text())),
                        "destination ran before cont")
            elif backend:
                check_trace(log.read_text(), None, b"")
            qmp.command("cont")
            if not incoming:
                require(host.recv(1) == b"W", "missing source UART ready byte")
            if backend:
                wait_for_wfi(qmp, log)
            if phase == "source":
                qmp.command("stop")
                qmp.event("STOP")
                saved = read_results(qmp, case, "before")
                require(saved == CHECKPOINT, f"not at checkpoint: {saved}")
                qmp.command("migrate", uri=f"file:{stream}")
                status = wait_migration(qmp)
                require(status["ram"]["dirty-sync-count"] >= 1 and stream.stat().st_size,
                        f"missing RAM or dirty-log synchronization: {status}")
            else:
                host.sendall(b"M")
                require(host.recv(1) == b"M", "missing UART echo after IRQ")
                guest_shutdown(qmp)
                words = read_results(qmp, case, "after")
                require(words == RESUMED, f"{phase} checkpoint results: {tuple(map(hex, words))}")
                results.append(words)
        if not backend:
            continue
        rows = checked_entries(log.read_text())
        runs = [r for r in rows if r["op"] == "KVM_RUN"]
        require(0 < len(runs) <= 128 and all(r["reason"] in (0, 6, 10, 24) for r in runs),
                f"unexpected {phase} run exits: {runs}")
        require(runs[0]["entry"] == (0x60000a4c if incoming else ENTRY),
                f"wrong {phase} start PC: {runs[0]}")
        events = [r.get("event") for r in runs if r["reason"] == 24]
        require(events == ([1] if incoming else []), f"bad {phase} shutdown: {events}")
        if incoming:
            levels = [r["level"] for r in rows if r["op"] == "KVM_IRQ_LINE" and r["irq"] == 0]
            require(1 in levels and levels[-1] == 0, f"PL011 RX IRQ missing: {levels}")
            addresses = [(r["addr"], r["write"]) for r in runs if r["reason"] == 6]
            require(addresses[:1] == [(UART + 0x40, 0)] and addresses[-2:] == [(UART, 0), (UART, 1)],
                    f"unexpected restored device accesses: {addresses}")
        else:
            ops = {r["op"] for r in rows}
            require({"KVM_GET_DIRTY_LOG", "KVM_CLEAR_DIRTY_LOG", "KVM_GET_MP_STATE"} <= ops,
                    "missing migration ioctls")
    require(results[0] == results[1], "restored state differs from uninterrupted TCG")
    print("PASS QEMU local migration at PC 0x60000a4c, no destination loader, PL011 RX IRQ, "
          "ERET and 64 bytes match uninterrupted TCG", flush=True)


def qemu_suite(work, clang, run, execute):
    qemu = shutil.which("qemu-system-aarch64")
    require(qemu, "--qemu requires qemu-system-aarch64 with ARM KVM support")
    require(not any(s in str(work) for s in (",", ":", " ")), "unsupported temporary path")
    page = os.sysconf("SC_PAGE_SIZE")
    flags = [clang, "-std=gnu11", "-Wall", "-Wextra", "-Werror", "-Wno-unused-parameter",
             "-O2", "-fPIC", "-shared", "-Wl,-z,defs", f"-DPAGE_SIZE={page}UL",
             "tests/qemu.c", "uapi.c", "dirty.c", "timer.c", "events.c", "stats.c", "exceptions.c"]
    paused, reference = work / "paused.so", work / "reference.so"
    run([*flags, "-o", paused])
    drive(work, qemu, paused)
    if not execute:
        return
    run([*flags, "-DSH_TEST_INTERPRETER", "run.c", "traps.c", "reference.c", "integer.c", "simd.c", "transfer.c", "memory.c", "-o", reference])
    obj = work / "virt.o"
    run([clang, "-c", "tests/virt.S", "-o", obj])
    require("R_AARCH64_" not in run(["llvm-objdump", "-r", obj], capture=True),
            "raw guest images must be free of unresolved relocations")
    for image in ("virt", "irq", "calls", "abort", "nisv", "mmu", "svc", "el0", "alu", "block", "checkpoint"):
        data = work / (image + ".bin")
        run(["llvm-objcopy", "--dump-section", f".rodata.sh_{image}={data}", obj])
        if image == "calls":
            expected = work / "proto.bin"
            if expected.exists():
                require(data.read_bytes()[0x200:0x230] == expected.read_bytes(),
                        "QEMU prototype differs from the original 12 words")
        if image in ("abort", "nisv", "mmu") and (work / "handler.bin").exists():
            require(data.read_bytes()[0xa00:0xa40] == (work / "handler.bin").read_bytes(),
                    "QEMU exception handler differs from the original 16 words")
        if image in ("abort", "mmu") and (work / "mmio.bin").exists():
            require(data.read_bytes()[0x100:0x130] == (work / "mmio.bin").read_bytes(),
                    "QEMU el1mmio main differs from the original 12 words")
        if image == "svc" and (work / "guest_main.bin").exists():
            require(data.read_bytes()[0x100:0x128] == (work / "guest_main.bin").read_bytes() and
                    data.read_bytes()[0xa00:0xa3c] == (work / "guest_handler.bin").read_bytes(),
                    "QEMU el1guest main or handler differs from original")
        if image == "checkpoint":
            if (work / "handler.bin").exists():
                require(data.read_bytes()[0xa80:0xac0] == (work / "handler.bin").read_bytes(),
                        "restored handler differs from the original 16 words")
            checkpoint(work, qemu, reference, data)
            live_migration(work, qemu, reference, data)
            continue
        observed = drive(work, qemu, reference, image)
        baseline = drive(work, qemu, None, image)
        if image == "block":
            fallback = drive(work, qemu, reference, image, ioeventfd=False)
            require(observed == fallback, "IOEVENTFD and MMIO queue notifications differ")
        if image not in ("virt", "abort"):  # Known differences are asserted above.
            require(observed == baseline, f"TCG and reference differ on {image}")
    boot_image(work, qemu, reference, clang, run)
