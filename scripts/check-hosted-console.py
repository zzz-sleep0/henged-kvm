#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Verify the hosted boot console and its one-page transport in a linked guest."""
import argparse
from pathlib import Path


SLOT_SIZE = 256
PROBE = b'hosted boot console\n'


def check(image, symbols):
    wanted = {'_text', '_sdata', '_edata', 'hosted_console_buf',
              'hosted_console_init', 'hosted_console_write'}
    found = {}
    with symbols.open(encoding='utf-8') as lines:
        for line in lines:
            fields = line.split()
            if len(fields) != 3 or fields[2] not in wanted:
                continue
            value, kind, name = fields
            if name in found:
                raise ValueError(f'ambiguous symbol {name}')
            if name == 'hosted_console_buf' and kind.lower() != 'd':
                raise ValueError('console buffer must be initialized writable data')
            found[name] = int(value, 16)
    if missing := wanted - found.keys():
        raise ValueError(f'missing console symbols {sorted(missing)}')

    address = found['hosted_console_buf']
    offset = address - found['_text']
    if (address % SLOT_SIZE or offset < 0 or address < found['_sdata'] or
            address + SLOT_SIZE > found['_edata']):
        raise ValueError('console buffer outside aligned Image data')
    with image.open('rb') as stream:
        stream.seek(offset)
        if stream.read(SLOT_SIZE) != PROBE.ljust(SLOT_SIZE, b'\0'):
            raise ValueError('invalid initial console probe or truncated buffer')
    print(f'Hosted console buffer at Image +{offset:#x}, {SLOT_SIZE} bytes')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('image', type=Path)
    parser.add_argument('symbols', type=Path)
    args = parser.parse_args()
    try:
        check(args.image, args.symbols)
    except (OSError, ValueError) as error:
        raise SystemExit(str(error))
