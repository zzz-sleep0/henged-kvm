#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Create a reproducible newc archive with an ordinary static /init."""
import argparse
from pathlib import Path
import stat


def archive(program):
    data = bytearray()

    def append(blob):
        data.extend(blob)
        data.extend(b'\0' * (-len(data) % 4))

    def entry(ino, name, mode, payload=b'', major=0, minor=0):
        fields = (ino, mode, 0, 0, 1, 0, len(payload), 0, 0, major, minor, len(name)+1, 0)
        append(('070701' + ''.join(f'{x:08x}' for x in fields) + name + '\0').encode('ascii'))
        append(payload)

    entry(1, 'dev', stat.S_IFDIR | 0o755)
    entry(2, 'dev/console', stat.S_IFCHR | 0o600, major=5, minor=1)
    entry(3, 'dev/ttyAMA0', stat.S_IFCHR | 0o600, major=204, minor=64)
    entry(4, 'init', stat.S_IFREG | 0o755, program)
    entry(5, 'TRAILER!!!', 0)
    return data + b'\0' * (-len(data) % 512)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('init', type=Path)
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    args.output.write_bytes(archive(args.init.read_bytes()))
