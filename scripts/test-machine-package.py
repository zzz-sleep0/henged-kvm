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
    parts = [f'hosted-linux-guest/{name}' for name in ('Image', 'System.map', 'guest.dtb')]
    firmware = {name: (args.bundle / name).read_bytes() for name in parts}
    check(args.bundle, {**shared, **firmware})
    vmm = args.vmm.read_bytes()
    check(args.machine, {**shared, 'input': b''.join(firmware.values()), 'hosted': vmm})
    bundle = runpy.run_path(str(Path(__file__).with_name('bundle-ko.py')))
    verify = bundle['verify_vmm']
    verify(vmm)
    phoff = bundle['checker']['ELF_HEADER'].unpack_from(vmm)[5]
    for name, fmt, offset, value in (('architecture', '<H', 18, 62),
                                     ('interpreter', '<I', phoff, 3),
                                     ('dynamic linking', '<I', phoff, 2),
                                     ('entry point', '<Q', 24, 0)):
        broken = bytearray(vmm)
        struct.pack_into(fmt, broken, offset, value)
        try:
            verify(broken)
        except ValueError:
            continue
        sys.exit(f'Missed bad VMM {name}')
    if (args.machine.stat().st_mode & 0o777 != 0o700 or
            (args.machine / 'hosted').stat().st_mode & 0o777 != 0o700):
        sys.exit('Expected private machine directory and executable VMM')
    print(f'PASS {args.target} module, KMI, ordered firmware, VMM, permissions and manifests')


if __name__ == '__main__':
    main()
