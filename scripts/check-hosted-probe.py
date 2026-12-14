#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Validate the linked one-page ARM64 hosted probe before enabling entry."""
import argparse
from pathlib import Path
import struct


# This code runs before any Linux initialization. Keep the two calls, stack
# accesses, acknowledgement and terminal paths fixed and independently checked.
PROBE = (
    0xd28969e9, 0xeb0900bf, 0x54000281,   # x5 == 0x4b4f, else normal boot
    0xaa0203f3, 0xa9bf13e0,               # save gate and push DTB/Image GPAs
    0xd2800020, 0xd28008a1, 0xaa1f03e2, 0xaa1f03e3, 0xd63f0260,  # HELLO
    0xd28c01a9, 0xeb09001f, 0x540000c1,   # check 0x600d
    0xd2800220, 0xaa1f03e1, 0xa8c10fe2, 0xd63f0260, 0xd42020e0,  # EXIT
    0xd2800320, 0xd2800081, 0xd63f0260, 0xd4202100,              # FAIL
)
CODE = struct.pack(f'<{len(PROBE)}I', *PROBE)


def check(image, symbols, optional=False):
    wanted = {'_text', '__hosted_entry', '__hosted_probe', '__hosted_probe_end'}
    found = {}
    with symbols.open(encoding='utf-8') as lines:
        for line in lines:
            fields = line.split()
            if len(fields) != 3 or fields[2] not in wanted:
                continue
            value, kind, name = fields
            if name in found or kind.lower() != 't':
                raise ValueError(f'bad or duplicate text symbol {name}')
            found[name] = int(value, 16)
    if optional and found.keys() == {'_text', '__hosted_entry'}:
        return None
    if missing := wanted - found.keys():
        raise ValueError(f'missing probe symbols {sorted(missing)}')
    entry = found['__hosted_entry']
    offset = entry - found['_text']
    if (entry % 4096 or offset < 0 or offset + 4096 > image.stat().st_size or
            found['__hosted_probe'] != entry + 12 or
            found['__hosted_probe_end'] != entry + len(CODE)):
        raise ValueError('unexpected probe location or extent')
    with image.open('rb') as stream:
        stream.seek(offset)
        actual = stream.read(len(CODE))
    if actual != CODE:
        for i in range(0, len(CODE), 4):
            if actual[i:i+4] != CODE[i:i+4]:
                raise ValueError(f'probe instruction at +{i:#x} differs, got {actual[i:i+4].hex()}')
    return offset


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('image', type=Path)
    parser.add_argument('symbols', type=Path)
    args = parser.parse_args()
    try:
        entry = check(args.image, args.symbols)
    except (OSError, ValueError) as error:
        raise SystemExit(str(error))
    print(f'Verified HELLO/EXIT probe at Image +{entry:#x}')
