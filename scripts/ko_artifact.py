# SPDX-License-Identifier: GPL-2.0-only
"""Check the identity of an already built module before labelling it."""
from pathlib import Path
import runpy

ROOT = Path(__file__).resolve().parents[1]
Module = runpy.run_path(str(ROOT / 'tools/check-ko.py'))['Module']


def read_ko(path, target):
    data = path.read_bytes()
    module = Module(data)
    module.check_symbols()
    branch = target.split('-')[1]
    magic = [s for s in module.section('.modinfo').split(b'\0') if s.startswith(b'vermagic=')]
    if len(magic) != 1 or not magic[0].startswith(f'vermagic={branch}.'.encode()):
        raise ValueError(f'unexpected KMI for {path}, expected {target}')
    return data
