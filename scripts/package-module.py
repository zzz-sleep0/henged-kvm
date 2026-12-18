#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Bundle two verified machine directories into one KernelSU module."""
from pathlib import Path
import argparse
import subprocess
import zipfile

parser = argparse.ArgumentParser()
parser.add_argument('k61', type=Path)
parser.add_argument('k66', type=Path)
parser.add_argument('output', type=Path)
args = parser.parse_args()
module = Path(__file__).resolve().parents[1] / 'module'
files = {str(p.relative_to(module)): p for p in module.rglob('*') if p.is_file()}
for kmi, path in [('android14-6.1', args.k61), ('android15-6.6', args.k66)]:
    subprocess.run(['sha256sum', '-c', 'SHA256SUMS'], cwd=path, check=True)
    if (path / 'kernel').read_text().strip() != kmi:
        parser.error(f'wrong KMI for {path}')
    for name in ('hosted', 'input'):
        if (path / name).read_bytes() != (args.k61 / name).read_bytes():
            parser.error(f'{name} differs across KMIs')
        files[f'common/{name}'] = path / name
    for name in ('kernel', 'hosted_guest.ko', 'SHA256SUMS'):
        files[f'bin/{kmi}/{name}'] = path / name
with zipfile.ZipFile(args.output, 'w', zipfile.ZIP_DEFLATED) as archive:
    for name, path in sorted(files.items()):
        archive.write(path, name)
