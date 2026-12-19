#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Drive the native manager against a test-only ioctl adapter."""
import fcntl
import os
from pathlib import Path
import select
import subprocess
import sys
import tempfile


def snapshot(seq, vm, state="done", op="stage", rc=0, vcpu="idle"):
    return (f"state={state} op={op} rc={rc} hosted_uapi=1 seq={seq} "
            f"vm={vm} vcpu={vcpu} runs=0 exit_reason=none\n")


def exercise(directory, action, initial, exchanges, success=True):
    status = directory / "status"
    status.write_text(initial)
    pipe = directory / "control"
    pipe.unlink(missing_ok=True)
    os.mkfifo(pipe)
    with open(pipe, "r+b", buffering=0) as channel:
        process = subprocess.Popen([Path(sys.argv[1]).resolve(), "--device", directory / "device", action], cwd=directory,
                                   stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
        try:
            for expected, reply in exchanges:
                assert select.select([channel], [], [], 3)[0], expected
                assert channel.read(256) == (expected + "\n").encode(), expected
                if reply:
                    new = directory / "next"
                    new.write_text(reply)
                    new.replace(status)
            out, err = process.communicate(timeout=3)
            assert (process.returncode == 0) == success, (action, out, err)
            assert not select.select([channel], [], [], 0)[0], "unexpected command"
            return out
        finally:
            if process.poll() is None:
                process.kill()
                process.wait()


with tempfile.TemporaryDirectory() as temp:
    d = Path(temp)
    (d / "device").touch()
    staged = snapshot(7, "staged")
    ready = snapshot(8, "ready", op="populate")
    running = snapshot(10, "ready", "running", "linux-boot", -115, "running")

    assert exercise(d, "status", running, []) == running
    for action in ("reset", "stop"):
        exercise(d, action, running, [(f"v1 10 {action}", None)])
        exercise(d, action, staged, [], False)
    exercise(d, "release", ready, [("v1 8 release", None)])
    exercise(d, "status", ready.replace("hosted_uapi=1", "hosted_uapi=2"), [], False)
    exercise(d, "status", ready.replace("seq=8", "seq=-1"), [], False)
print("PASS manager status, guarded control and invalid snapshots")

with tempfile.NamedTemporaryFile() as disk:
    fcntl.flock(disk, fcntl.LOCK_EX)
    run = [sys.argv[1], "run", "--firmware", "input", "--disk", disk.name]
    for args in ([], ["--writable"], ["--cpus", "3", "--pin", "6,2,4"]):
        result = subprocess.run(run + args, capture_output=True, text=True, timeout=3)
        assert result.returncode and "Disk image is busy" in result.stderr, result
    for args in (["--append", "x" * 1024], ["--append", "x\ny"], ["--cpus", "0"], ["--cpus", "9"], ["--pin", "1,1"],
                 ["--pin", "1,"], ["--cpus", "2", "--pin", "1"], ["--dns", "bad"],
                 ["--display-fd", "2"], ["--display-fd", "3"], ["--display-fd", "4", "--display-fd", "4"],
                 ["--gpu", "other"], ["--gpu", "kgsl", "--gpu", "off"]):
        result = subprocess.run(run + args, capture_output=True, text=True, timeout=3)
        assert result.returncode and "Disk image is busy" not in result.stderr, result
    for fd in ("2", str(disk.fileno()), "2147483648"):
        result = subprocess.run(run + ["--gpu", "kgsl", "--dmabuf-fd", fd],
                                pass_fds=(disk.fileno(),), capture_output=True, text=True, timeout=3)
        assert result.returncode and "--dmabuf-fd" in result.stderr, result
print("PASS read-only and writable image locking")
print("PASS DMA-BUF CLI rejects stdio, regular files and out-of-range fds")

with tempfile.TemporaryDirectory() as tmp:
    import hashlib
    d = Path(tmp) / "machine"
    d.mkdir()
    binary = Path(sys.argv[1]).resolve()

    def call(*args, ok=True):
        r = subprocess.run([binary, *args], cwd=d, capture_output=True, timeout=5)
        assert (r.returncode == 0) == ok, r
        return r.stdout

    names = ["hosted", "input", "hosted_guest.ko", "../rootfs.squashfs"]
    manifest = d / "checksums"
    rows = []
    for name in names:
        (d / name).write_bytes(name.encode())
        rows.append(hashlib.sha256(name.encode()).hexdigest() + "  " + name + "\n")
    def set_kernel(name):
        marker = (name + "\n").encode()
        (d / "kernel").write_bytes(marker)
        manifest.write_text("".join(rows) + hashlib.sha256(marker).hexdigest() + "  kernel\n")

    for release, target, other in (
        ("6.1.157-android14-11-o-device", "android14-6.1", "android15-6.6"),
        ("6.6.127-android15-8-vendor", "android15-6.6", "android14-6.1"),
    ):
        os.environ["TEST_RELEASE"] = release
        for name in (target, release):
            set_kernel(name)
            call("verify")
        for name in (other, target + "-suffix", target + "\nextra", target + "\0bad"):
            set_kernel(name)
            call("verify", ok=False)
        set_kernel(target)
        (d / "kernel").write_text(release)
        call("verify", ok=False)
        manifest.write_text("".join(rows))
        call("verify", ok=False)
    set_kernel("android15-6.6")
    for release in ("6.6.1-android14-1", "6.1.1-android15-1", "6.60.1-android15-1",
                    "6.6.x-android15-1", "6.6.1-android150-1", "6.6.1-android14-android15-1",
                    "6.6.1-android15-android14-1"):
        os.environ["TEST_RELEASE"] = release
        call("verify", ok=False)
    os.environ["TEST_RELEASE"] = "6.6.127-android15"
    call("verify")
    os.environ["TEST_RELEASE"] = "6.6.127-android15-8-vendor"
    call("verify")
    manifest.write_text(manifest.read_text() + rows[0])
    call("verify", ok=False)
    set_kernel("android15-6.6")
    (d / "input").write_bytes(b"changed")
    call("verify", ok=False)
    manifest.write_text(rows[0])
    call("verify", ok=False)
    (d / "console").write_bytes(b"hidden\n" + b"line\n" * 45)
    assert call("log") == b"line\n" * 45
    os.mkfifo(d / "keys")
    call("send", "offline", ok=False)
    with open(d / "keys", "r+b", buffering=0) as pipe:
        call("send", "hello")
        assert pipe.read(6) == b"hello\r"
        call("send", "x" * 513, ok=False)
    call("start", "--writable", ok=False)
    call("start", "--pin", "2,2", ok=False)
    call("run", "--firmware", "input", ok=False)
    call("run", "--disk", "disk", ok=False)
    call("prepare", ok=False)
print("PASS 6.1/6.6 host selection, bundle checksums, log tail, FIFO send and start arguments")
