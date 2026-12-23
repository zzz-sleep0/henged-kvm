#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Validate per-KMI release archives and the two-module Termux package."""
import argparse
import hashlib
from pathlib import Path
import subprocess
import tempfile


from ko_artifact import ROOT, read_ko


def files(directory):
    if any(f.is_symlink() for f in directory.rglob('*')):
        raise ValueError(f'unexpected symlink in {directory}')
    return {str(p.relative_to(directory)): p.read_bytes() for p in directory.rglob('*') if p.is_file()}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('ko61', type=Path)
    parser.add_argument('ko66', type=Path)
    parser.add_argument('deb', type=Path)
    args = parser.parse_args()
    expected = {'bin/henged-kvm': (ROOT / 'termux/henged-kvm').read_bytes()}
    for kmi, directory in [('android14-6.1', args.ko61), ('android15-6.6', args.ko66)]:
        data = read_ko(directory / 'henged_kvm.ko', kmi)
        contents = {'kernel': (kmi + '\n').encode(), 'henged_kvm.ko': data}
        manifest = ''.join(f'{hashlib.sha256(contents[k]).hexdigest()}  {k}\n' for k in sorted(contents))
        contents['SHA256SUMS'] = manifest.encode()
        if files(directory) != contents:
            raise ValueError(f'invalid {kmi} bundle or checksums')
        expected[f'lib/henged-kvm/{kmi}.ko'] = data
    with tempfile.TemporaryDirectory() as tmp:
        subprocess.run(['dpkg-deb', '-x', args.deb, tmp], check=True)
        prefix = 'data/data/com.termux/files/usr/'
        if files(Path(tmp)) != {prefix + k: v for k, v in expected.items()}:
            raise ValueError('package contents differ from the verified bundles')
        command = Path(tmp) / prefix / 'bin/henged-kvm'
        if command.stat().st_mode & 0o777 != 0o755:
            raise ValueError('KMI selector is not executable')
        subprocess.run(['bash', '-n', command], check=True)
    print('PASS Henge module bundles, KMI labels, checksums and Termux package')


if __name__ == '__main__':
    main()
