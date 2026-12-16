#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Exercise prepare-ko.py offline on private copies of a built guest and DTB."""
import argparse
import hashlib
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile


def snapshot(header):
    stat = header.stat()
    return stat.st_ino, stat.st_mtime_ns, header.read_bytes()


def check_offset(header, dtb):
    matches = re.findall(r'^#define HOSTED_DTB_REG_OFFSET (\d+)U$', header.read_text(), re.M)
    if len(matches) != 1:
        sys.exit('Expected exactly one HOSTED_DTB_REG_OFFSET')
    offset = int(matches[0])
    data = bytearray(dtb.read_bytes())
    if offset % 4 or data[offset:offset + 16] != bytes(16):
        sys.exit('Offset does not identify a zeroed 16-byte placeholder')
    # Simulate the loader's in-place update, then look up the property by name.
    cells = ['11223344', '55667788', '12345678', '76543210']
    data[offset:offset + 16] = bytes.fromhex(''.join(cells))
    seed = int(re.search(r'^#define HOSTED_DTB_SEED_OFFSET (\d+)U$', header.read_text(), re.M)[1])
    data[seed:seed + 32] = bytes(range(32))
    patched = dtb.with_name('patched.dtb')
    patched.write_bytes(data)
    command = ['fdtget', '-t', 'x', patched, '/memory@0', 'reg']
    if subprocess.check_output(command, text=True).split() != cells:
        sys.exit('Offset does not identify /memory@0/reg')
    command = ['fdtget', '-t', 'bu', patched, '/chosen', 'rng-seed']
    if list(map(int, subprocess.check_output(command, text=True).split())) != list(range(32)):
        sys.exit('Offset does not identify /chosen/rng-seed')
    return offset


def test(guest, template, work):
    abi = work / 'include/linux/hosted-abi.h'
    memory = work / 'include/linux/hosted-memory.h'
    image = work / 'arch/arm64/boot/Image'
    symbols = work / 'System.map'
    config = work / '.config'
    dtb = work / 'guest.dtb'
    header = work / 'guest-files.h'
    sources = {p: guest / p.relative_to(work) for p in (abi, memory, image, symbols, config)}
    sources[dtb] = template
    for dest, source in sources.items():
        dest.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(source, dest)

    command = [sys.executable, Path(__file__).with_name('prepare-ko.py'), work, dtb, header]

    def prepare(expected_error=None):
        result = subprocess.run(command, capture_output=True, text=True)
        if expected_error is None:
            if result.returncode:
                sys.exit(result.stderr or 'Valid guest rejected')
        elif (result.returncode != 1 or expected_error not in result.stderr
              or 'Traceback' in result.stderr):
            sys.exit(f'Expected rejection for {expected_error!r}, got {result.stderr!r}')

    prepare()
    first_offset = check_offset(header, dtb)
    # Parse the emitted C initializers separately from the generator's hash log.
    rows = re.findall(r'\{\s*"([^"]+)",\s*(\d+),\s*\{([^}]*)\}\s*\},', header.read_text())
    if len(rows) != 3:
        sys.exit('Expected exactly three firmware records')
    for path, (name, size, values) in zip((image, symbols, dtb), rows):
        digest = bytes(int(byte, 16) for byte in values.strip().rstrip(',').split(','))
        source = sources[path]
        if (name != f'hosted-linux-guest/{path.name}' or int(size) != source.stat().st_size
                or digest != hashlib.sha256(source.read_bytes()).digest()):
            sys.exit(f'Incorrect firmware record for {path.name}')

    # A fixed old timestamp detects rewrites even on coarse-resolution filesystems.
    os.utime(header, (1000000000, 1000000000))
    original = snapshot(header)
    prepare()
    if snapshot(header) != original:
        sys.exit('Identical inputs rewrote the header')

    def reject(path, reason):
        prepare(reason)
        if snapshot(header) != original:
            sys.exit(f'Invalid {path.name} changed the header')
        shutil.copyfile(sources[path], path)

    abi.write_bytes(abi.read_bytes() + b'\n#define ABI_MISMATCH 1\n')
    reject(abi, 'Guest hosted-abi.h differs')
    memory.write_bytes(memory.read_bytes() + b'\n/* MEMORY_MISMATCH */\n')
    reject(memory, 'Guest hosted-memory.h differs')
    with image.open('r+b') as data:
        data.seek(56)
        data.write(b'BAD!')
    reject(image, 'bad arm64 Image magic')
    symbols.write_bytes(symbols.read_bytes().replace(b'__hosted_entry', b'__missing_entry'))
    reject(symbols, 'missing symbols')

    # Regress the linked early pagetable reservation without changing Image.
    text = symbols.read_text()
    fields = {match[2]: match for match in re.finditer(
        r'^([0-9a-fA-F]+) \S (__pi_init_pg_dir|__pi_init_pg_end|_text|_end)$', text, re.M)}
    base = int(fields['_text'][1], 16)
    limit = int(fields['_end'][1], 16)
    start = int(fields['__pi_init_pg_dir'][1], 16)

    def reject_address(name, value, reason):
        begin, end = fields[name].span(1)
        symbols.write_text(text[:begin] + f'{value:016x}' + text[end:])
        reject(symbols, reason)

    reject_address('__pi_init_pg_dir', start + 1, 'early page tables must be 4 KiB aligned')
    reject_address('__pi_init_pg_end', limit + 4096, 'bad early page table range')
    reject_address('__pi_init_pg_dir', base - 4096, 'bad early page table range')
    reject_address('__pi_init_pg_end', start + 17 * 4096, 'early page table budget too small')
    # Include the final partial PMD-sized interval when computing the minimum.
    leaf_pages = ((limit - 1) >> 21) - (base >> 21) + 1
    reject_address('__pi_init_pg_end', start + (16 + leaf_pages) * 4096,
                   'early page table budget too small')

    subprocess.run(['fdtput', '-t', 'x', dtb, '/memory@0', 'reg', '0', '0', '0', '1'], check=True)
    reject(dtb, '/memory@0 requires reg')
    config.write_bytes(config.read_bytes().replace(b'CONFIG_HOSTED=y', b'CONFIG_HOSTED=n'))
    reject(config, 'Unsupported hosted configuration')

    # A decoy zero tuple in the root moves the real property. Keep extra padding.
    subprocess.run(['fdtput', '-t', 'x', dtb, '/', 'test-decoy', '0', '0', '0', '0'], check=True)
    subprocess.run(['dtc', '-I', 'dtb', '-O', 'dtb', '-p', '128', '-o', dtb, '-'],
                   input=dtb.read_bytes(), check=True)
    padded = snapshot(dtb)
    prepare()
    if check_offset(header, dtb) == first_offset or snapshot(dtb) != padded:
        sys.exit('DTB layout change was missed or the template was modified')
    print('Verified three firmware records, two DTB layouts, repeat generation and eleven rejections')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('guest', type=Path, metavar='GUEST_DIR')
    parser.add_argument('dtb', type=Path)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as directory:
        test(args.guest, args.dtb, Path(directory))
