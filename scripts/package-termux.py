#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Package the two Henge modules and the host KMI selector for Termux."""
import argparse
from pathlib import Path
import shutil
import subprocess
import tempfile

from ko_artifact import ROOT, read_ko
parser = argparse.ArgumentParser(description=__doc__)
for name in ('ko61', 'ko66', 'output'):
    parser.add_argument(name, type=Path)
parser.add_argument('--version', required=True)
args = parser.parse_args()
subprocess.run(['dpkg', '--validate-version', args.version], check=True)
with tempfile.TemporaryDirectory() as temp:
    # Keep the outer temporary directory private even with a permissive umask.
    tree = Path(temp) / 'package'
    prefix = tree / 'data/data/com.termux/files/usr'
    lib = prefix / 'lib/henged-kvm'
    lib.mkdir(parents=True)
    (prefix / 'bin').mkdir()
    (tree / 'DEBIAN').mkdir()
    (tree / 'DEBIAN/control').write_text(f"""Package: henged-kvm
Version: {args.version}
Architecture: aarch64
Maintainer: henged-kvm <noreply@users.noreply.github.com>
Depends: bash, coreutils
Recommends: qemu-system-aarch64-headless
Description: henged-kvm software KVM backend for Android GKI
""")
    for source, name in [(args.ko61, 'android14-6.1.ko'),
                         (args.ko66, 'android15-6.6.ko')]:
        if not source.is_file() or not source.stat().st_size:
            parser.error(f'Invalid input {source}')
        target = lib / name
        target.write_bytes(read_ko(source, name[:-3]))
        target.chmod(0o644)
    launcher = prefix / 'bin/henged-kvm'
    shutil.copyfile(ROOT / 'termux/henged-kvm', launcher)
    launcher.chmod(0o755)
    # Set archive modes explicitly, including under Termux's private umask.
    (tree / 'DEBIAN/control').chmod(0o644)
    tree.chmod(0o755)
    for directory in tree.rglob('*'):
        if directory.is_dir():
            directory.chmod(0o755)
    subprocess.run(['dpkg-deb', '--root-owner-group', '-Zxz', '-z2', '--build',
                    tree, args.output], check=True)
