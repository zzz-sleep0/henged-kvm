#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Exercise the hosted DTB checker on temporary copies of a real template."""
import argparse
from pathlib import Path
import subprocess
import sys
import tempfile


def test(template, dtb):
    checker = Path(__file__).with_name('check-hosted-dtb.py')
    original = template.read_bytes()

    def check(reason=None):
        result = subprocess.run([sys.executable, checker, dtb], capture_output=True, text=True)
        if reason is None:
            if result.returncode:
                sys.exit(result.stderr or 'Valid DTB rejected')
        elif (result.returncode != 1 or reason not in result.stderr
              or 'Traceback' in result.stderr):
            sys.exit(f'Expected rejection for {reason!r}, got {result.stderr!r}')

    def edit(options, *args):
        subprocess.run(['fdtput', *options.split(), dtb, *args], check=True)

    dtb.write_bytes(original)
    check()
    edit('-t s', '/memory@0', 'status', 'okay')
    edit('-t s', '/cpus/cpu@0', 'status', 'ok')
    edit('-p -t s', '/cpus/cpu-map', 'status', 'okay')
    check()

    cases = [
        ("/chosen requires linux,initrd-start", "-d", "/chosen", "linux,initrd-start"),
        ("/chosen requires linux,initrd-end", "-t x", "/chosen", "linux,initrd-end", "0", "1"),
        ("Missing bootargs padding", "-t s", "/chosen", "bootargs", "maxcpus=8"),
        ('Missing /cpus/cpu@7', '-r', '/cpus/cpu@7'),
        ('/cpus/cpu@7 requires reg', '-t x', '/cpus/cpu@7', 'reg', '0'),
        ('/cpus/cpu@7 requires enable-method', '-t s', '/cpus/cpu@7', 'enable-method', 'psci'),
        ('/chosen requires rng-seed', '-d', '/chosen', 'rng-seed'),
        ('/chosen requires rng-seed', '-t x', '/chosen', 'rng-seed', '0'),
        ('/chosen requires rng-seed', '-t x', '/chosen', 'rng-seed', *(['0'] * 7), '1'),
        ('/ requires compatible', '-t s', '/', 'compatible', 'invalid'),
        ('/ requires #address-cells', '-t x', '/', '#address-cells', '1'),
        ('/ requires #size-cells', '-t x', '/', '#size-cells', '1'),
        ('Missing /memory@0', '-r', '/memory@0'),
        ('/memory@0 requires device_type', '-d', '/memory@0', 'device_type'),
        ('/memory@0 requires reg', '-t x', '/memory@0', 'reg', '0', '0'),
        ('/memory@0 requires reg', '-t x', '/memory@0', 'reg', '0', '0', '1', '0'),
        ('/memory@0 must be enabled', '-t s', '/memory@0', 'status', 'disabled'),
        ('Unexpected memory node', '-c', '/memory@1'),
        ('Unexpected memory node', '-p -t s', '/bus/ram', 'device_type', 'memory'),
        ('/cpus requires #address-cells', '-t x', '/cpus', '#address-cells', '2'),
        ('Missing /cpus/cpu@0', '-r', '/cpus/cpu@0'),
        ('/cpus/cpu@0 requires compatible', '-t s', '/cpus/cpu@0', 'compatible', 'invalid'),
        ('/cpus/cpu@0 requires reg', '-t x', '/cpus/cpu@0', 'reg', '1'),
        ('/cpus/cpu@0 requires reg', '-t bx', '/cpus/cpu@0', 'reg', '0'),
        ('/cpus/cpu@0 must be enabled', '-t s', '/cpus/cpu@0', 'status', 'disabled'),
        ('Unexpected CPU node', '-c', '/cpus/cpu@8'),
        ('Unexpected CPU node', '-p -t s', '/bus/core', 'device_type', 'cpu'),
    ]
    for reason, options, *args in cases:
        dtb.write_bytes(original)
        edit(options, *args)
        check(reason)
    for data in (original[:39], original.ljust((1 << 20) + 1, b'\0')):
        dtb.write_bytes(data)
        check('1 MiB loader slot')
    print(f'Verified two valid DTBs and {len(cases) + 2} rejected variants')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('dtb', type=Path)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as directory:
        test(args.dtb, Path(directory) / 'guest.dtb')
