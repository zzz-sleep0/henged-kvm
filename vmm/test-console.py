#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Exercise the real console client with a PTY and a simulated hvc port."""
import os
from pathlib import Path
import pty
import select
import signal
import subprocess
import sys
import tempfile
import termios
import time


def expect(fd, expected):
    deadline = time.monotonic() + 2
    data = b""
    while len(data) < len(expected):
        assert select.select([fd], [], [], max(deadline - time.monotonic(), 0))[0], data
        part = os.read(fd, 1024)
        assert part
        data += part
    assert data == expected, data


def quiet(fd):
    assert not select.select([fd], [], [], 0.08)[0], os.read(fd, 1024)


def exercise(directory, end):
    log = directory / "console"
    log.write_bytes(b"old terminal queries\033[6n\r\nlogin: ")
    keys = os.open(directory / "keys", os.O_RDWR | os.O_NONBLOCK)
    master, slave = pty.openpty()
    initial = termios.tcgetattr(slave)
    p = subprocess.Popen([binary, "console"], stdin=slave, stdout=slave, cwd=directory)
    try:
        expect(master, b"login: ")
        assert not termios.tcgetattr(slave)[3] & (termios.ICANON | termios.ECHO)
        with log.open("ab", buffering=0) as guest:
            # No newline, no speculative local echo. Echo only the guest reply.
            os.write(master, b"x")
            expect(keys, b"x")
            quiet(master)
            guest.write(b"x")
            expect(master, b"x")
            quiet(master)
            for data in (b"\x7f", b"\x1b[A", "你好".encode(), b"\x03", b"\r"):
                os.write(master, data)
                expect(keys, data)
            os.write(master, b".ex")
            quiet(keys)
            os.write(master, b"ample\r")
            expect(keys, b".example\r")
            guest.write(b"Password: ")
            expect(master, b"Password: ")
            os.write(master, b"test\r")
            expect(keys, b"test\r")
            quiet(master)
        if end == "detach":
            for key in (b".", b"ex", b"it", b"\r"):
                os.write(master, key)
                quiet(keys)
        elif end == "shortcut":
            os.write(master, b"abc\x1d")
            expect(keys, b"abc")
        elif end == "disconnect":
            os.close(keys)
            keys = None
        else:
            p.send_signal(signal.SIGTERM)
        assert p.wait(timeout=2) == 0
        assert termios.tcgetattr(slave) == initial
    finally:
        if p.poll() is None:
            p.kill()
            p.wait()
        for fd in (master, slave, keys):
            if fd is not None:
                os.close(fd)


binary = Path(sys.argv[1]).resolve()
with tempfile.TemporaryDirectory() as temp:
    root = Path(temp)
    os.mkfifo(root / "keys")
    for action in ("detach", "shortcut", "disconnect", "signal"):
        exercise(root, action)
print("PASS immediate input, guest-only echo, escapes, disconnect and termios restore")
