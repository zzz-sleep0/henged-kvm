#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Compare the pinned Henge engine and the module's offline executors on AArch64."""
import hashlib
from pathlib import Path
import platform
import subprocess
import sys
import tempfile

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
PORT = ROOT / 'loader/ko-hosted'
SHA256 = 'aac5470595874aa8bcdd447d9a7de66c7f62beb8207d0a14bc68f154e419fef7'
NAMES = [f'x{i}' for i in range(31)] + [
    'pc', 'nzcv', 'daif', 'tpidr_el0', 'tpidrro_el0', 'tpidr_el1',
    'sp_el0', 'elr_el1', 'spsr_el1', 'vbar_el1']


def run(*args, **kw):
    subprocess.run(args, check=True, **kw)


def results(binary):
    out = subprocess.check_output([binary], text=True, timeout=120)
    rows = [s.split() for s in out.splitlines() if s.startswith('@')]
    assert len(rows) == 2048
    assert all(len(r) == len(NAMES) + 1 and r[0] == '@' + str(i) for i, r in enumerate(rows))
    return rows


def check(patch):
    if platform.machine() not in ('aarch64', 'arm64'):
        sys.exit('AArch64 host required for both native engines')
    if hashlib.sha256(patch.read_bytes()).hexdigest() != SHA256:
        sys.exit('Expected the original 0001-henge-engine.patch from qemu-acce-test 5424d7b')
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        run('git', 'apply', '--whitespace=nowarn', patch.resolve(), cwd=work)
        engine = work / 'accel/henge/engine'
        core = engine / 'core'
        run('clang', '-c', engine / 'host/enter_elf.S', '-o', work / 'entry.o')
        run('clang', '-std=gnu11', '-O2', '-DUPSTREAM_HENGE', '-I.', '-I../compat',
            '-I../host', '-include', '../compat/hv_posix_compat.h', '-fno-strict-aliasing',
            '-ffixed-x18', '-pthread', *sorted(core.glob('*.c')), HERE / 'region.c',
            HERE / 'compare.c', work / 'entry.o', '-lm', '-o', work / 'original', cwd=core)
        original = results(work / 'original')
        for kind in ('reference', 'native'):
            binary = work / kind
            run('make', '-C', PORT, 'build-compare', f'OUT={binary}',
                'A64_TEST=1' if kind == 'native' else 'TEST_FLAGS=-DHENGE_REFERENCE')
            for a, b in zip(original, results(binary)):
                for reg, v, w in zip(NAMES, a[1:], b[1:]):
                    if v != w:
                        sys.exit(f'{a[0]} {reg} upstream={v} {kind}={w}')
            print(f'PASS original Henge vs {kind}, 2048 blocks, 32768 instructions, {len(NAMES)} fields')


if __name__ == '__main__':
    check(Path(sys.argv[1]))
