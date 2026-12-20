#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
import ctypes as ct
from pathlib import Path
import sys, struct

def dtb_offsets(path):
    # Repacking with fdtput could move properties or discard trailing padding.
    # Ask libfdt for the property pointer in the original, validated layout.
    fdt = ct.CDLL('libfdt.so.1')
    fdt.fdt_check_full.argtypes = [ct.c_void_p, ct.c_size_t]
    fdt.fdt_path_offset.argtypes = [ct.c_void_p, ct.c_char_p]
    fdt.fdt_getprop.argtypes = [ct.c_void_p, ct.c_int, ct.c_char_p, ct.POINTER(ct.c_int)]
    fdt.fdt_getprop.restype = ct.c_void_p
    data = path.read_bytes()
    blob = ct.create_string_buffer(data)
    if fdt.fdt_check_full(blob, len(data)):
        sys.exit(f'Invalid DTB structure in {path}')
    def offset(node_path, name, length):
        node = fdt.fdt_path_offset(blob, node_path)
        if node < 0:
            sys.exit(f'Missing {node_path!r}')
        size = ct.c_int()
        prop = fdt.fdt_getprop(blob, node, name, ct.byref(size))
        if not prop or size.value != length:
            sys.exit(f'Expected a {length}-byte {name!r} property')
        pos = prop - ct.addressof(blob)
        if (pos % 4 or not 40 <= pos <= len(data) - length
                or data[pos:pos + length] != bytes(length)):
            sys.exit(f'Invalid {name!r} placeholder')
        return pos

    size = ct.c_int()
    args = fdt.fdt_getprop(blob, fdt.fdt_path_offset(blob, b'/chosen'), b'bootargs', ct.byref(size))
    if not args or size.value < 1025 or ct.string_at(args, size.value)[-1025:] != bytes(1025):
        sys.exit("Missing bootargs padding")
    return (offset(b'/memory@0', b'reg', 16), offset(b'/chosen', b'rng-seed', 32),
            offset(b'/chosen', b'linux,initrd-start', 8), offset(b'/chosen', b'linux,initrd-end', 8),
            args - ct.addressof(blob) + size.value - 1025)



def pack(root, tree, output):
    image = (root / 'arch/arm64/boot/Image').read_bytes()
    symbols = (root / 'System.map').read_bytes()
    dtb = tree.read_bytes()
    cpus = dtb.index(b'maxcpus=8 ') + len(b'maxcpus=')
    layout = struct.pack('<9I', len(image), len(symbols), len(dtb), *dtb_offsets(tree), cpus)
    output.write_bytes(image + symbols + dtb + layout)


if __name__ == '__main__':
    pack(*map(Path, sys.argv[1:]))
