#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Exercise bundle-ko.py against private copies of a matched KO and guest."""
import argparse
import hashlib
from pathlib import Path
import runpy
import shutil
import struct
import subprocess
import sys
import tempfile


def flip(path, offset):
    with path.open('r+b') as data:
        data.seek(offset)
        byte = data.read(1)[0]
        data.seek(offset)
        data.write(bytes([byte ^ 1]))


def test(args, work):
    ko = work / 'hosted_guest.ko'
    image = work / 'arch/arm64/boot/Image'
    symbols = work / 'System.map'
    dtb = work / 'guest.dtb'
    output = work / 'publish/bundle'
    image.parent.mkdir(parents=True)
    output.parent.mkdir()
    shutil.copyfile(args.ko, ko)
    shutil.copyfile(args.guest / image.relative_to(work), image)
    shutil.copyfile(args.guest / symbols.name, symbols)
    shutil.copyfile(args.dtb, dtb)

    script = Path(__file__).with_name('bundle-ko.py')
    command = [sys.executable, script, ko, work, dtb, '--output', output]

    def reject(reason):
        result = subprocess.run(command, capture_output=True, text=True)
        if result.returncode != 1 or reason not in result.stderr or 'Traceback' in result.stderr:
            sys.exit(f'Expected rejection for {reason!r}, got {result.stderr!r}')

    # Change only one byte at a time, keeping all input sizes intact.
    reader = runpy.run_path(str(script.parent.parent / 'tools/check-ko.py'))
    module = reader['Module'](ko.read_bytes())
    section = module.sections[module.index('.hosted_files')]
    digest = section.offset + struct.calcsize('<32sQ')
    for path, offset in ((image, 0), (symbols, 0), (dtb, 0), (ko, digest)):
        flip(path, offset)
        reject('Firmware mismatch')
        if any(output.parent.iterdir()):
            sys.exit(f'Partial bundle left after rejecting {path.name}')
        flip(path, offset)

    subprocess.run(command, check=True)
    manifest = output / 'SHA256SUMS'
    expected = []
    for path in (ko, image, symbols, dtb):
        name = path.name if path == ko else f'hosted-linux-guest/{path.name}'
        with path.open('rb') as data:
            expected.append(f'{hashlib.file_digest(data, "sha256").hexdigest()}  {name}')
    contents = manifest.read_text()
    if sorted(contents.splitlines()) != sorted(expected):
        sys.exit('Manifest does not match the four input files')

    marker = output / 'keep'
    marker.write_bytes(b'original')
    reject('Refusing to replace existing bundle')
    if marker.read_bytes() != b'original' or manifest.read_text() != contents:
        sys.exit('Existing bundle was modified')
    subprocess.run(['sha256sum', '-c', manifest.name], cwd=output, check=True)
    print('Verified complete bundle, four digest mismatches and existing output protection')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('ko', type=Path)
    parser.add_argument('guest', type=Path)
    parser.add_argument('dtb', type=Path)
    with tempfile.TemporaryDirectory() as directory:
        test(parser.parse_args(), Path(directory))
