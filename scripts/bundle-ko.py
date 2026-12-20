#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Assemble existing components without rebuilding any of them."""
import argparse
import hashlib
from pathlib import Path
import shutil

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('ko', type=Path)
parser.add_argument('input', type=Path)
parser.add_argument('--kmi', required=True)
parser.add_argument('--vmm', type=Path)
parser.add_argument('--output', type=Path, required=True)
args = parser.parse_args()
out = args.output
out.mkdir(mode=0o700, parents=True)
(out / 'kernel').write_text(args.kmi + '\n')
shutil.copyfile(args.ko, out / 'hosted_guest.ko')
if args.vmm:
    shutil.copyfile(args.vmm, out / 'hosted')
    (out / 'hosted').chmod(0o700)
    shutil.copyfile(args.input, out / 'input')
else:
    (out / 'hosted-linux-guest').mkdir()
    shutil.copyfile(args.input, out / 'hosted-linux-guest/input')
files = sorted(f for f in out.rglob('*') if f.is_file())
with (out / 'SHA256SUMS').open('w') as manifest:
    for f in files:
        print(hashlib.sha256(f.read_bytes()).hexdigest(), f.relative_to(out), sep='  ', file=manifest)
