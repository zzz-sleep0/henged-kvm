#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Send a paired bundle to an already loaded hosted_guest module."""
import argparse
import os
from pathlib import Path
import sys
import time


DEVICE = Path('/sys/devices/hosted_guest')
NAMES = ('Image', 'System.map', 'guest.dtb')


def status(device):
    return dict(item.split('=', 1) for item in (device / 'status').read_text().split())


def command(device, op):
    with (device / 'control').open('wb', buffering=0) as control:
        if control.write(op.encode('ascii')) != len(op):
            raise OSError(f'short control write for {op}')


def wait(device, op, timeout=60):
    deadline = time.monotonic() + timeout
    while True:
        result = status(device)
        if result['op'] != op:
            raise RuntimeError(f'expected {op}, found {result}')
        if result['state'] == 'done':
            if result['rc'] != '0':
                raise RuntimeError(f'{op} failed with {result}')
            return result
        if time.monotonic() >= deadline:
            raise TimeoutError(f'timed out waiting for {op}, last status {result}')
        time.sleep(0.02)


def send(fd, data):
    remaining = memoryview(data)
    while remaining:
        n = os.write(fd, remaining)
        if n <= 0:
            raise OSError('no progress writing upload')
        remaining = remaining[n:]


def upload(device, bundle, op):
    files = [bundle / 'hosted-linux-guest' / name for name in NAMES]
    total = sum(path.stat().st_size for path in files)
    initial = status(device)
    if initial['state'] not in ('idle', 'done') or initial['staged'] != '0':
        raise RuntimeError(f'device in use, current status {initial}')
    if int(initial['expected']) != total:
        raise ValueError(f'expected {initial["expected"]} bytes, got {total}')
    # Do not discard another writer's stream if the first write was rejected.
    started = False
    try:
        with (device / 'upload').open('wb', buffering=0) as output:
            for path in files:
                with path.open('rb') as src:
                    while data := src.read(256 * 1024):
                        if not started:
                            n = os.write(output.fileno(), data)
                            if n <= 0:
                                raise OSError('no progress starting upload')
                            started = True
                            data = data[n:]
                        send(output.fileno(), data)
            result = status(device)
            if result['state'] != 'uploading' or int(result['received']) != total:
                raise RuntimeError(f'incomplete upload, current status {result}')
            command(device, op)
    except BaseException:
        if started and status(device)['state'] == 'uploading':
            command(device, 'release')
        raise
    result = wait(device, op)
    if result['verified'] != '3' or result['staged'] != str(int(op == 'stage')):
        raise RuntimeError(f'incomplete verification, current status {result}')
    return result


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('bundle', type=Path)
    parser.add_argument('operation', choices=['verify', 'stage'], default='stage', nargs='?')
    args = parser.parse_args()
    try:
        print(' '.join(f'{k}={v}' for k, v in upload(DEVICE, args.bundle, args.operation).items()))
    except (OSError, ValueError, RuntimeError, KeyError) as error:
        sys.exit(str(error))
