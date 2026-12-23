#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""The KMI selector calls only uname. Never run a module loader in CI."""
from pathlib import Path
import shutil
import subprocess
import tempfile

launcher = Path(__file__).with_name('henged-kvm').resolve()
payload = '/data/data/com.termux/files/usr/lib/henged-kvm'
bash = shutil.which('bash')
with tempfile.TemporaryDirectory() as tmp:
    stub = Path(tmp) / 'uname'
    stub.write_text(f'#!{shutil.which("sh")}\nprintf "%s\\n" "$RELEASE"\n')
    stub.chmod(0o700)

    def run(arg, release='', rc=0):
        p = subprocess.run([bash, launcher, arg], env=dict(PATH=tmp, RELEASE=release),
                           capture_output=True, text=True)
        assert p.returncode == rc, p
        return p.stdout

    for release, kmi in [('6.1.157-android14-11-test', 'android14-6.1'),
                         ('6.6.127-android15-8-test', 'android15-6.6')]:
        assert run('ko-path', release) == f'{payload}/{kmi}.ko\n'
    for bad in ('6.1.99-android15-1', '6.6.127', '6.12.0-android16-1', '6.10.0-android14-1'):
        run('ko-path', bad, rc=1)
    assert '-accel kvm -M virt' in run('--help')
    run('--image', rc=2)
print('PASS Termux KMI selection and help')
