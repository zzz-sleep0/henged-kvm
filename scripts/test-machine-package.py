#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Cross-check the two release layouts before publishing either artifact."""
import argparse
import hashlib
from pathlib import Path
import runpy
import struct
import sys


def check(directory, expected):
    actual = {p.relative_to(directory).as_posix() for p in directory.rglob('*') if p.is_file()}
    if actual != set(expected) | {'SHA256SUMS'}:
        sys.exit(f'Unexpected package contents in {directory}: {actual}')
    digests = [f'{hashlib.sha256(data).hexdigest()}  {name}'
               for name, data in expected.items()]
    if sorted((directory / 'SHA256SUMS').read_text().splitlines()) != sorted(digests):
        sys.exit(f'Manifest mismatch in {directory}')
    for name, data in expected.items():
        if (directory / name).read_bytes() != data:
            sys.exit(f'Content mismatch for {directory / name}')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('bundle', type=Path)
    parser.add_argument('machine', type=Path)
    parser.add_argument('vmm', type=Path)
    parser.add_argument('target')
    args = parser.parse_args()
    shared = {'hosted_guest.ko': (args.bundle / 'hosted_guest.ko').read_bytes(),
              'kernel': (args.target + '\n').encode('ascii')}
    data = (args.bundle / 'hosted-linux-guest/input').read_bytes()
    check(args.bundle, {**shared, 'hosted-linux-guest/input': data})
    check(args.machine, {**shared, 'input': data, 'hosted': args.vmm.read_bytes()})
    if (args.machine.stat().st_mode & 0o777 != 0o700 or
            (args.machine / 'hosted').stat().st_mode & 0o777 != 0o700):
        sys.exit('Expected private machine directory and executable VMM')
    print(f'PASS {args.target} module, KMI, ordered firmware, VMM, permissions and manifests')


if __name__ == '__main__':
    main()
