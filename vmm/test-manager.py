#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Drive the native manager against a temporary sysfs stand-in."""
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
        process = subprocess.Popen([sys.argv[1], "--device", directory, action],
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
    staged = snapshot(7, "staged")
    ready = snapshot(8, "ready", op="populate")
    dry = snapshot(9, "ready", op="linux-boot-dry")
    running = snapshot(10, "ready", "running", "linux-boot", -115, "running")
    steps = [("v1 7 populate", ready), ("v1 8 linux boot dry", dry)]
    assert exercise(d, "status", running, []) == running
    assert exercise(d, "prepare", staged, steps) == dry
    exercise(d, "start", staged, steps + [("v1 9 linux boot", None)])
    for action in ("reset", "stop"):
        exercise(d, action, running, [(f"v1 10 {action}", None)])
        exercise(d, action, staged, [], False)
    exercise(d, "release", ready, [("v1 8 release", None)])
    exercise(d, "release", running, [], False)
    exercise(d, "start", snapshot(0, "empty"), [], False)
    exercise(d, "start", ready.replace("hosted_uapi=1", "hosted_uapi=2"), [], False)
    exercise(d, "start", ready.replace("seq=8", "seq=-1"), [], False)
    for reply in (snapshot(9, "ready", op="linux-boot-dry", rc=-5),
                  snapshot(10, "ready", op="linux-boot-dry"),
                  snapshot(9, "ready", op="check")):
        exercise(d, "start", ready, [("v1 8 linux boot dry", reply)], False)
print("PASS manager preparation, guarded control, failed and superseded operations")

with tempfile.NamedTemporaryFile() as disk:
    fcntl.flock(disk, fcntl.LOCK_EX)
    for rw, vio, message in (("1", "0", "requires HOSTED_VIRTIO"),
                             ("0", "1", "Disk image is busy"),
                             ("1", "1", "Disk image is busy")):
        result = subprocess.run([sys.argv[1], "machine", disk.name],
                                env=dict(os.environ, HOSTED_DISK_RW=rw, HOSTED_VIRTIO=vio),
                                capture_output=True, text=True, timeout=3)
        assert result.returncode and message in result.stderr, result
print("PASS writable transport guard and image locking")
