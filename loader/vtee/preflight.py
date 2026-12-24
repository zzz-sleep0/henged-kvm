#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Compare a diagnostic module with local Android module metadata, without loading."""
import argparse
import gzip
import hashlib
from pathlib import Path
import os
import runpy

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('--kdir', type=Path, help='also verify Module.symvers and GKI CRCs')
parser.add_argument('--gki', type=Path, help='directory with the arm64 STG snapshot')
args = parser.parse_args()
if args.gki and not args.kdir:
    parser.error('--gki requires --kdir')
here = Path(__file__).resolve().parent
tools = runpy.run_path(str(here.parents[1] / 'tools/check-ko.py'))
Module = tools['Module']
records = tools['version_records']
raw = (here / 'henged_vtee.ko').read_bytes()
candidate = Module(raw)
required = candidate.check_symbols(vtee=True) | {'module_layout'}
expected = dict(records(candidate, False))
if not required <= expected.keys():
    raise SystemExit('Incomplete module version table')


exports = {}
if args.kdir:
    symvers = args.kdir / 'Module.symvers'
    tools['check_versions'](candidate, False, required, symvers)
    tools['check_gki'](args.gki or args.kdir / 'source/android', required, expected)
    for row in symvers.read_text().splitlines():
        fields = row.split()
        if len(fields) >= 4 and fields[1] in required:
            exports[fields[1]] = fields[3]
    print('Verified Module.symvers and GKI CRCs:', len(required))
print('module SHA256:', hashlib.sha256(raw).hexdigest())


def magic(module):
    values = [v[9:].decode('ascii') for v in module.section('.modinfo').split(b'\0')
              if v.startswith(b'vermagic=')]
    if len(values) != 1:
        raise ValueError('missing or ambiguous vermagic')
    return values[0].split()


release = os.uname().release
target = magic(candidate)
print('running:', release, os.uname().machine, 'module:', *target)
if os.uname().machine != 'aarch64':
    raise SystemExit('Expected arm64 Android test device')
if not release.startswith('6.1.') or '-android14-' not in release or not target[0].startswith('6.1.'):
    raise SystemExit('This preflight targets Android 14 / 6.1 only')
if target[0] != release:
    print('WARNING: release differs, local CRC evidence is not a load guarantee')
if Path('/proc/sys/kernel/modules_disabled').read_text().strip() != '0':
    raise SystemExit('Module loading disabled')
if Path('/sys/module/henged_vtee').exists() or Path('/dev/henged-vtee').exists():
    raise SystemExit('Service or device already present')
config = set(gzip.open('/proc/config.gz', 'rt').read().splitlines())
for key in ('MODULES', 'MODULE_UNLOAD', 'MODVERSIONS', 'ARM64_4K_PAGES'):
    if 'CONFIG_' + key + '=y' not in config:
        raise SystemExit('Missing host CONFIG_' + key)
signed = raw.endswith(b'~Module signature appended~\n')
print('signature trailer:', signed, 'signature protection:', 'CONFIG_MODULE_SIG_PROTECT=y' in config)
if 'CONFIG_MODULE_SIG_FORCE=y' in config and not signed:
    raise SystemExit('Host requires signed modules')
seen = {}
checked = skipped = 0
for root in (Path('/system_dlkm/lib/modules') / release, Path('/vendor/lib/modules')):
    for path in root.rglob('*.ko'):
        try:
            ref = Module(path.read_bytes())
            fields = magic(ref)
            if fields[1:] != target[1:] or not fields[0].startswith('6.1.'):
                skipped += 1
                continue
            versions = dict(records(ref, False))
        except (ValueError, OSError):
            skipped += 1
            continue
        checked += 1
        for symbol in required.intersection(versions):
            if versions[symbol] != expected[symbol]:
                raise SystemExit(f'CRC mismatch for {symbol} in {path}')
            seen[symbol] = seen.get(symbol, 0) + 1
if args.kdir:
    print('symbol CRC export local_reference_count')
    for symbol in sorted(required):
        print(symbol, f'{expected[symbol]:#010x}', exports.get(symbol, 'unknown'),
              seen.get(symbol, 0))
print(f'{len(seen)}/{len(required)} CRCs corroborated by installed modules, '
      f'{checked} checked, {skipped} skipped')
missing = required.difference(seen)
if missing:
    raise SystemExit('INCOMPLETE local reference coverage: ' + ', '.join(sorted(missing)))
print('PASS metadata comparison only. Kernel acceptance and device access remain untested.')
