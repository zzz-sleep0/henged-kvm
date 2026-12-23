#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Validate the profile reader without loading a module or reading dmesg."""
from pathlib import Path
import subprocess
import sys


def parse(text, ok=True):
    result = subprocess.run([sys.executable, Path(__file__).with_name('henge-profile.py')],
                            input=text, capture_output=True, text=True)
    assert (result.returncode == 0) == ok, (result.stdout, result.stderr)
    return result.stdout


header = '[1.0] henge-profile pid=22 total=20 fused=6 neon=2 generated=1 fallback=10 exits=1 local=3\n'
first = 'henge-profile pid=22 kind=0 count=4\n'
second = 'henge-profile pid=22 kind=1 count=6\n'
other = 'henge-profile pid=33 total=1 fused=1 neon=0 generated=0 fallback=0 exits=0 local=0\n'
out = parse('unrelated message\n' + header + other + first + second)
assert out.index('OP_MODIFIED_IMM') < out.index('OP_WIDEN')
assert '50.00%' in out and '60.00%' in out
assert parse(other + other).count('pid=33') == 2
for bad in ('', first, header + first, header + first + first + second,
            header.replace('total=20', 'total=19') + first + second):
    parse(bad, False)
print('PASS Henge profile accounting, ordering, multiple VMs and truncated logs')
