#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Run an unmodified QEMU virt flash pair and drive the UEFI serial shell."""
import argparse
import hashlib
import tempfile
from pathlib import Path
import re
import subprocess
import sys
import time
import selectors


def boot_args(args):
    cmd = [args.hosted, '--firmware', str(args.bios / 'edk2-aarch64-code.fd'),
           '--vars', str(args.bios / 'edk2-arm-vars.fd')]
    return cmd


def fingerprint(path):
    h = hashlib.sha256()
    with path.open('rb') as f:
        for block in iter(lambda: f.read(1 << 20), b''):
            h.update(block)
    return h.hexdigest()


def boot_disk(args):
    here = Path(__file__).resolve().parent
    with tempfile.TemporaryDirectory() as temp:
        disk = Path(temp) / 'test.img'
        build = [sys.executable, here.parents[1] / 'scripts/make-efi-disk.py', disk]
        if args.image:
            build.extend(['--image', args.image, '--loader', here / '.build/BOOTAA64.EFI',
                          '--initrd', here / '.build/init.cpio'])
        subprocess.run(build, check=True)
        before = fingerprint(disk)
        p = subprocess.run(boot_args(args) + ['--disk', disk], capture_output=True,
                           timeout=args.timeout)
        sys.stdout.buffer.write(p.stdout)
        sys.stderr.buffer.write(p.stderr)
        if before != fingerprint(disk):
            raise RuntimeError('boot media changed')
        expected = [b'UEFI firmware', b'BdsDxe: starting']
        if args.image:
            expected += [b'EFI stub: Booting Linux', b'LINUX_EFI_INITRD_MEDIA_GUID',
                         b'Exiting boot services', b'Linux version', b'HENGE: PID 1 Linux syscalls OK',
                         b'reboot: Power down']
            if b'Kernel panic' in p.stdout or b'syscalls=5 ' not in p.stderr:
                raise RuntimeError('Linux initramfs test failed')
        else:
            expected += [b'UEFI Interactive Shell', b'FS0:', b'HENGE_DISK_OK']
        position = 0
        for marker in expected:
            hit = p.stdout.find(marker, position)
            if hit < 0:
                raise RuntimeError(f'missing serial milestone {marker!r}')
            position = hit + len(marker)
        if p.returncode or b'exit=poweroff ' not in p.stderr or b'UART lost' in p.stderr:
            raise RuntimeError('expected complete console and virtual poweroff')
        print('PASS EDK2 disk boot', args.image or 'startup.nsh', file=sys.stderr)


def shell(args):
    cmd = boot_args(args) + ['--serial', '--budget', '2500000000']
    steps = [(b'UEFI Interactive Shell', b'ver'), (b'UEFI v', b'echo HENGE_OK'),
             (b'\nHENGE_OK', b'reset -s')]
    deadline = time.monotonic() + args.timeout
    with subprocess.Popen(cmd, stdin=subprocess.PIPE, stdout=subprocess.PIPE, bufsize=0) as p:
        try:
            part = bytearray()
            with selectors.DefaultSelector() as poll:
                poll.register(p.stdout, selectors.EVENT_READ)
                while True:
                    if not poll.select(max(0, deadline - time.monotonic())):
                        raise TimeoutError('no serial boot or shutdown before deadline')
                    data = p.stdout.read(4096)
                    if not data:
                        break
                    sys.stdout.buffer.write(data)
                    sys.stdout.buffer.flush()
                    part.extend(data)
                    if len(part) > 1 << 20:
                        raise RuntimeError('unexpectedly long serial output')
                    if steps and b'Shell>' in part:
                        required, command = steps.pop(0)
                        clean = re.sub(rb'\x1b\[[0-9;=?]*[A-Za-z]', b'', bytes(part))
                        if required not in clean:
                            raise RuntimeError(f'missing {required!r} before prompt')
                        p.stdin.write(command + b'\r')
                        part.clear()
            rc = p.wait(timeout=max(1, deadline - time.monotonic()))
            if rc or steps:
                raise RuntimeError(f'firmware exit {rc}, {len(steps)} commands unsent')
        finally:
            if p.poll() is None:
                p.kill()
                p.wait()
    print('PASS EDK2 Shell, ver, echo, reset -s', file=sys.stderr)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('bios', type=Path)
    parser.add_argument('--hosted', default='./offline')
    parser.add_argument('--timeout', type=int, default=300)
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument('--disk-test', action='store_true', help='run startup.nsh from a read-only disk')
    mode.add_argument('--image', type=Path, help='boot this Linux Image with the test EFI loader')
    args = parser.parse_args()
    files = [args.bios / name for name in ('edk2-aarch64-code.fd', 'edk2-arm-vars.fd')]
    original = [fingerprint(f) for f in files]
    try:
        if args.image or args.disk_test:
            boot_disk(args)
        else:
            shell(args)
    finally:
        if original != [fingerprint(f) for f in files]:
            raise RuntimeError('firmware file changed')
