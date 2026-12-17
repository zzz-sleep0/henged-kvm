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
    for args in (["--cpus", "0"], ["--cpus", "9"], ["--pin", "1,1"],
                 ["--pin", "1,"], ["--cpus", "2", "--pin", "1"], ["--dns", "bad"]):
        result = subprocess.run(run + args, capture_output=True, text=True, timeout=3)
        assert result.returncode and "Disk image is busy" not in result.stderr, result
print("PASS read-only and writable image locking")
