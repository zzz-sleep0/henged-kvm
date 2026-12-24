# SPDX-License-Identifier: GPL-2.0-only
"""Materialize audited v0.3.0 sources. Only fetch files absent from local history."""
from pathlib import Path
import hashlib
import subprocess
import urllib.request

ROOT = Path(__file__).resolve().parents[2]
HERE = Path(__file__).resolve().parent
PIN = '5b1ce8d6321b36019e7382593b3193b6807720c0'
for line in (HERE / 'hosted-0.3.sha256').read_text().splitlines():
    digest, name = line.split()
    target = HERE / '.build' / name
    if target.exists() and hashlib.sha256(target.read_bytes()).hexdigest() == digest:
        continue
    data = subprocess.run(['git', '-c', f'safe.directory={ROOT}', 'show',
                           '5cd1e96:' + name], cwd=ROOT, capture_output=True).stdout
    if hashlib.sha256(data).hexdigest() != digest:
        url = f'https://raw.githubusercontent.com/zzz-sleep0/henged-kvm/{PIN}/{name}'
        with urllib.request.urlopen(url, timeout=30) as response:
            data = response.read()
    if hashlib.sha256(data).hexdigest() != digest:
        raise ValueError(name)
    target.parent.mkdir(parents=True, exist_ok=True)
    target.write_bytes(data)
print('Verified reference files', PIN)
