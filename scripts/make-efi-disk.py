#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Build a reproducible 64 MiB FAT16 boot fixture with no mount privileges."""
import argparse
from pathlib import Path
import struct

SECTOR = 512
SECTORS = 131072
FAT_SECTORS = 128
CLUSTER = SECTOR * 4
ROOT = SECTOR * (1 + 2 * FAT_SECTORS)
DATA = ROOT + 512 * 32


def create(files, loader=None):
    disk = bytearray(SECTOR * SECTORS)
    disk[:11] = b'\xeb\x3c\x90MSDOS5.0'
    struct.pack_into('<HBHBHHBHHHII', disk, 11, SECTOR, 4, 1, 2, 512, 0, 0xf8,
                     FAT_SECTORS, 63, 255, 0, SECTORS)
    struct.pack_into('<BBBI11s8s', disk, 36, 0x80, 0, 0x29, 0x484e4745,
                     b'HENGE      ', b'FAT16   ')
    disk[510:512] = b'\x55\xaa'
    fat = bytearray(FAT_SECTORS * SECTOR)
    fat[:4] = b'\xf8\xff\xff\xff'
    start = 2
    def entry(offset, name, attr, first, size):
        if len(name) != 11:
            raise ValueError('expected 8.3 filename')
        struct.pack_into('<11sB14xHI', disk, offset, name, attr, first, size)

    if loader:
        # Clusters 2 and 3 contain EFI/ and EFI/BOOT/. The removable-media
        # loader is the first regular file, stored from cluster 4 onwards.
        entry(ROOT, b'EFI        ', 0x10, 2, 0)
        for n in (2, 3):
            off = DATA + (n - 2) * CLUSTER
            struct.pack_into('<H', fat, 2 * n, 0xffff)
            entry(off, b'.          ', 0x10, n, 0)
            entry(off + 32, b'..         ', 0x10, 0 if n == 2 else 2, 0)
        entry(DATA + 64, b'BOOT       ', 0x10, 3, 0)
        files = [(b'BOOTAA64EFI', loader)] + files
        start = 4
    for i, (name, data) in enumerate(files):
        count = (len(data) + CLUSTER - 1) // CLUSTER
        pos = DATA + (start - 2) * CLUSTER
        if not count or pos + count * CLUSTER > len(disk):
            raise ValueError(f'{name!r} is empty or too large for the test disk')
        dest = DATA + CLUSTER + 64 if loader and not i else ROOT + 32 * i
        entry(dest, name, 0x20, start, len(data))
        disk[pos:pos + len(data)] = data
        for cluster in range(start, start + count):
            end = cluster == start + count - 1
            struct.pack_into('<H', fat, 2 * cluster, 0xffff if end else cluster + 1)
        start += count
    disk[SECTOR:ROOT] = fat * 2
    return disk


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('output', type=Path)
    parser.add_argument('--image', type=Path, help='uncompressed arm64 Linux Image with EFI stub')
    parser.add_argument('--initrd', type=Path)
    parser.add_argument('--loader', type=Path, help='BOOTAA64.EFI providing Linux initrd via LoadFile2')
    args = parser.parse_args()
    if args.loader and not args.image:
        parser.error('--loader requires --image and --initrd')
    if bool(args.image) != bool(args.initrd):
        parser.error('--image and --initrd are a pair')
    script = b'@echo -off\r\necho HENGE_DISK_OK\r\n'
    files = []
    if args.image:
        image = args.image.read_bytes()
        if image[:2] != b'MZ' or image[56:60] != b'ARM\x64':
            parser.error('expected AArch64 Image with EFI stub')
        files = [(b'IMAGE   EFI', image), (b'INIT    CPI', args.initrd.read_bytes())]
        script += (b'fs0:\\image.efi nokaslr cma=0 earlycon=pl011,mmio32,0x09000000 '
                   b'console=ttyAMA0 ignore_loglevel initrd=\\init.cpi\r\n')
    else:
        script += b'reset -s\r\n'
    if args.loader:
        loader = args.loader.read_bytes()
        if loader[:2] != b'MZ':
            parser.error('invalid EFI application')
        disk = create(files, loader)
    else:
        disk = create([(b'STARTUP NSH', script)] + files)
    with args.output.open('xb') as f:
        f.write(disk)


if __name__ == '__main__':
    main()
