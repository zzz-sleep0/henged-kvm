#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Package the standalone VMM, firmware and both host KO variants for Termux."""
import argparse
import hashlib
from pathlib import Path
import shutil
import subprocess
import tempfile

root = Path(__file__).resolve().parents[1]
parser = argparse.ArgumentParser(description=__doc__)
for name in ('hosted', 'guest', 'ko61', 'ko66', 'output'):
    parser.add_argument(name, type=Path)
parser.add_argument('--version', required=True)
args = parser.parse_args()
subprocess.run(['dpkg', '--validate-version', args.version], check=True)
with tempfile.TemporaryDirectory() as temp:
    tree = Path(temp)
    prefix = tree / 'data/data/com.termux/files/usr'
    lib = prefix / 'lib/hosted'
    lib.mkdir(parents=True)
    (prefix / 'bin').mkdir()
    (tree / 'DEBIAN').mkdir()
    (tree / 'DEBIAN/control').write_text(f"""Package: hosted
Version: {args.version}
Architecture: aarch64
Maintainer: Hosted Linux <noreply@users.noreply.github.com>
Depends: bash, coreutils
Description: Hosted Linux ARM64 VM manager for rooted Android
""")
    lines = []
    for source, name, dest, condition in [
        (args.hosted, 'hosted', 'hosted', 'hosted'),
        (args.guest, 'input', 'input', 'guest'),
        (args.ko61, 'android14-6.1.ko', 'hosted_guest.ko', 'ko'),
        (args.ko66, 'android15-6.6.ko', 'hosted_guest.ko', 'ko'),
    ]:
        if not source.stat().st_size:
            parser.error(f'Empty input: {source}')
        target = lib / name
        shutil.copyfile(source, target)
        mode = '700' if name == 'hosted' else '600'
        target.chmod(0o755 if name == 'hosted' else 0o644)
        digest = hashlib.sha256(target.read_bytes()).hexdigest()
        test = f'[ "$component" = all ] || [ "$component" = {condition} ]'
        if condition == 'ko':
            test = f'[ "$kmi.ko" = {name} ] && {{ {test}; }}'
        lines.append(f'if {test}; then stage {name} {dest} {mode} {digest}; fi')
    setup = (root / 'termux/setup.sh').read_text().replace('# STAGE', '\n        '.join(lines))
    (lib / 'setup.sh').write_text(setup)
    launcher = prefix / 'bin/hosted'
    shutil.copyfile(root / 'termux/hosted', launcher)
    launcher.chmod(0o755)
    subprocess.run(['dpkg-deb', '--root-owner-group', '-Zxz', '-z2', '--build',
                    tree, args.output], check=True)
