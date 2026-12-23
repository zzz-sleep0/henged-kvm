#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Assemble existing components without rebuilding any of them."""
import argparse
import hashlib
from pathlib import Path
from ko_artifact import read_ko

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('ko', type=Path)
parser.add_argument('--kmi', required=True, choices=('android14-6.1', 'android15-6.6'))
parser.add_argument('--output', type=Path, required=True)
args = parser.parse_args()
data = read_ko(args.ko, args.kmi)
out = args.output
out.mkdir(mode=0o700, parents=True)
(out / 'kernel').write_text(args.kmi + '\n')
(out / 'henged_kvm.ko').write_bytes(data)
(out / 'henged_kvm.ko').chmod(0o600)
files = sorted(f for f in out.rglob('*') if f.is_file())
with (out / 'SHA256SUMS').open('w') as manifest:
    for f in files:
        print(hashlib.sha256(f.read_bytes()).hexdigest(), f.relative_to(out), sep='  ', file=manifest)
