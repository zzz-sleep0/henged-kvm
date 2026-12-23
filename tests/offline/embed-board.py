#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Compile the board and identify the cells that can vary per boot."""
from pathlib import Path
import re
import struct
import subprocess
import sys

config = Path(__file__).resolve().parents[2] / 'config'
source = (config / 'dbt-board.dts').read_text()
cmdline = re.search(r'bootargs = "([^"]+)"', source)[1]
print('/* Generated from config/dbt-board.dts. */')
print(f'#define BOOT_ARGS "{cmdline}"')
print('#define ARGS_SIZE 1024U')
for kind in ('direct', 'initrd', 'firmware', 'disk'):
    markers = dict(ram=0x1234412356786543)
    if kind == 'initrd':
        markers.update(start=0x32108765abcd4321, end=0x32108765abcd4322)
    def cells(value):
        return f'0x{value >> 32:x} 0x{value & 0xffffffff:x}'
    args = 'hosted-bootargs-placeholder'.ljust(1023, 'x')
    fragment = '/ { memory@40000000 { reg = <0 0x40000000 ' + cells(markers['ram']) + '>; };'
    fragment += 'chosen { bootargs = "' + args + '";'
    for key in ('start', 'end'):
        if key in markers:
            fragment += f'linux,initrd-{key} = <{cells(markers[key])}>;'
    fragment += '}; };'
    if kind in ('firmware', 'disk'):
        fragment = fragment.split('chosen {')[0] + '};'
        dts = f'/include/ "dbt-{kind}.dts"\n' + fragment
    else:
        dts = '/include/ "dbt-board.dts"\n' + fragment
        markers['args'] = args
    blob = subprocess.run([sys.argv[1], '-i', config, '-I', 'dts', '-O', 'dtb', '-o', '-', '-'],
                          input=dts.encode(), stdout=subprocess.PIPE, check=True).stdout
    for key, value in markers.items():
        data = struct.pack('>Q', value) if isinstance(value, int) else value.encode() + b'\0'
        if blob.count(data) != 1:
            raise SystemExit(f'{kind} {key} is missing or ambiguous')
        print(f'#define {kind.upper()}_{key.upper()} {blob.index(data)}U')
        blob = blob.replace(data, bytes(len(data)))
    print(f'static const unsigned char {kind}_dtb[] = {{')
    for off in range(0, len(blob), 16):
        print('    ' + ', '.join(f'0x{x:02x}' for x in blob[off:off+16]) + ',')
    print('};')
