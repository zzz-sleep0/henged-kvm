#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Fetch an ARM64 Alpine VM disk from Linux Containers and check both published hashes."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
import tempfile


SERVER = 'https://images.linuxcontainers.org/'
PRODUCT = 'alpine:3.22:arm64:default'


def fetch(path, dest):
    subprocess.run(['curl', '--proto', '=https', '--proto-redir', '=https',
                    '--fail', '--location', '--show-error', '--silent', '--retry', '2',
                    '--connect-timeout', '20', '--max-time', '600',
                    '--output', dest, SERVER + path], check=True)


def select_disk(index):
    versions = index['products'][PRODUCT]['versions']
    for stamp in sorted(versions, reverse=True):
        disk = versions[stamp]['items'].get('disk.qcow2')
        if not disk:
            continue
        if not re.fullmatch(r'[0-9]{8}_[0-9]{2}:[0-9]{2}', stamp):
            raise ValueError('unexpected build identifier')
        if (disk['path'] != f'images/alpine/3.22/arm64/default/{stamp}/disk.qcow2'
                or not re.fullmatch('[a-f0-9]{64}', disk['sha256']) or disk['size'] <= 0):
            raise ValueError('unexpected disk metadata')
        return disk
    raise ValueError(f'no disk.qcow2 available for {PRODUCT}')


def verify(disk, sums, image):
    if [disk['sha256'], 'disk.qcow2'] not in [line.split() for line in sums.splitlines()]:
        raise ValueError('index and SHA256SUMS disagree')
    digest = hashlib.sha256()
    with image.open('rb') as src:
        if src.read(4) != b'QFI\xfb':
            raise ValueError('missing qcow2 signature')
        src.seek(0)
        for block in iter(lambda: src.read(1 << 20), b''):
            digest.update(block)
    if image.stat().st_size != disk['size'] or digest.hexdigest() != disk['sha256']:
        raise ValueError('image size or SHA-256 mismatch')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('output', type=Path, help='new file, will not replace existing disks')
    parser.add_argument('--qemu-img', default='qemu-img')
    args = parser.parse_args()
    if args.output.exists() or args.output.is_symlink():
        parser.error(f'{args.output} already exists')
    with tempfile.TemporaryDirectory(dir=args.output.parent, prefix='.lxc-') as folder:
        tmp = Path(folder)
        fetch('streams/v1/images.json', tmp / 'index')
        disk = select_disk(json.loads((tmp / 'index').read_bytes()))
        print(SERVER + disk['path'], disk['size'], 'bytes', flush=True)
        fetch(disk['path'].rsplit('/', 1)[0] + '/SHA256SUMS', tmp / 'sums')
        image = tmp / 'disk.qcow2'
        fetch(disk['path'], image)
        verify(disk, (tmp / 'sums').read_text(), image)
        subprocess.run([args.qemu_img, 'check', '-f', 'qcow2', image], check=True)
        image.chmod(0o400)
        os.link(image, args.output)
    print(disk['sha256'], args.output)


if __name__ == '__main__':
    main()
