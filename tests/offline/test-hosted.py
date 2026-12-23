#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Standalone loader regression without downloaded guest files or root."""
from pathlib import Path
import struct
import subprocess
import sys
import tempfile


def run(*args, code=0, output=b'', status=b''):
    p = subprocess.run([sys.argv[1], *args], capture_output=True, timeout=15)
    if p.returncode != code or output != p.stdout or status not in p.stderr:
        raise RuntimeError((args, p.returncode, p.stdout, p.stderr))


with tempfile.TemporaryDirectory() as temp:
    tmp = Path(temp)
    image, bad = tmp / 'Image', tmp / 'bad'
    # Branch over the AArch64 Image header into a PSCI SYSTEM_OFF call.
    blob = bytearray(76)
    struct.pack_into('<I', blob, 0, 0x14000010)
    struct.pack_into('<QQQ', blob, 8, 0, len(blob), 2)
    blob[56:60] = b'ARM\x64'
    struct.pack_into('<III', blob, 64, 0xd2800100, 0xf2b08000, 0xd4000002)
    image.write_bytes(blob)
    bad.write_bytes(b'bad')
    base = ('--image', image, '--ram', '8')
    run(*base, '--prepare-only', status=b'exit=prepared')
    if sys.argv[2:] == ['1']:
        # The Image header branch and MOVZ + MOVK share a single native entry.
        run(*base, status=b'native_runs=1 native_steps=3 fallback_steps=0 emit_errors=0')
    run(*base, '--slice', '1', '--initrd', '.build/init.cpio', status=b'exit=poweroff')
    run(*base, '--budget', '1', code=2, status=b'exit=budget')
    run(*base, '--until', '0x40000040', status=b'exit=breakpoint')
    run(*base, '--append', 'A' * 1024, code=1, status=b'command line too long')
    for other in (('--vars', bad), ('--disk', bad), ('--ram', '3'),
                  ('--until', '1'), ('--firmware', bad, '--vars', bad)):
        run(*base, *other, code=1, status=b'Usage:')
    for other in (('--budget', '0'), ('--slice', '-1'), ('--ram', '258')):
        run(*base, *other, code=1, status=b'invalid numeric option')
    run('--image', bad, code=1, status=b'uncompressed AArch64')
    run('--firmware', bad, '--vars', bad, code=1, status=b'64 MiB pflash')
    fw, var = tmp / 'code.fd', tmp / 'vars.fd'
    for bank in (fw, var):
        with bank.open('wb') as f:
            f.write(blob[64:])
            f.truncate(64 << 20)
    media = ('--firmware', fw, '--vars', var, '--ram', '8')
    run(*media, '--prepare-only', status=b'exit=prepared pc=0 ')
    run(*media, '--disk', bad, code=1, status=b'512-byte sectors')
    run(*media, status=b'exit=poweroff pc=0x8 ')
print('PASS direct Image and firmware entry, slice controls and invalid options')
