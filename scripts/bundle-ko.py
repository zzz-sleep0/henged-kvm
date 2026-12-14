#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Check firmware against the linked KO and optionally publish one complete set."""
import argparse
import hashlib
from pathlib import Path
import runpy
import shutil
import struct
import sys
import tempfile


ROOT = Path(__file__).resolve().parents[1]
Module = runpy.run_path(str(ROOT / 'tools/check-ko.py'))['Module']
RECORD = struct.Struct('<32sQ32s')
NAMES = ('Image', 'System.map', 'guest.dtb')


def verify(ko, sources):
    data = ko.read_bytes()
    module = Module(data)
    records = module.section('.hosted_files')
    if len(records) != len(NAMES) * RECORD.size:
        sys.exit('Unexpected .hosted_files size')
    declarations = sorted(field[9:] for field in module.section('.modinfo').split(b'\0')
                          if field.startswith(b'firmware='))
    if declarations != sorted(f'hosted-linux-guest/{name}'.encode() for name in NAMES):
        sys.exit('Unexpected MODULE_FIRMWARE declarations')
    rows = [f'{hashlib.sha256(data).hexdigest()}  hosted_guest.ko']
    for name, path, record in zip(NAMES, sources, RECORD.iter_unpack(records), strict=True):
        rel = f'hosted-linux-guest/{name}'
        with path.open('rb') as stream:
            digest = hashlib.file_digest(stream, 'sha256').digest()
        expected = (rel.encode().ljust(32, b'\0'), path.stat().st_size, digest)
        if record != expected:
            sys.exit(f'Firmware mismatch between {ko} and {path}')
        rows.append(f'{digest.hex()}  {rel}')
    print('Verified all three firmware names, sizes and SHA-256 digests in the linked KO')
    return '\n'.join(rows) + '\n'


def bundle(ko, sources, output):
    if output.exists():
        sys.exit(f'Refusing to replace existing bundle directory {output}')
    output.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=output.parent) as tmp:
        stage = Path(tmp) / 'bundle'
        fw = stage / 'hosted-linux-guest'
        fw.mkdir(parents=True)
        copy = stage / 'hosted_guest.ko'
        shutil.copyfile(ko, copy)
        paths = [fw / name for name in NAMES]
        for src, dest in zip(sources, paths, strict=True):
            shutil.copyfile(src, dest)
        checksums = verify(copy, paths)
        (stage / 'SHA256SUMS').write_text(checksums, encoding='ascii')
        stage.rename(output)
    print(f'Bundle written to {output}')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('ko', type=Path)
    parser.add_argument('guest', type=Path)
    parser.add_argument('dtb', type=Path)
    parser.add_argument('--output', type=Path, help='new bundle directory, omit to check only')
    args = parser.parse_args()
    inputs = [args.guest / 'arch/arm64/boot/Image', args.guest / 'System.map', args.dtb]
    try:
        if args.output:
            bundle(args.ko, inputs, args.output)
        else:
            verify(args.ko, inputs)
    except (OSError, ValueError, struct.error) as error:
        sys.exit(str(error))
