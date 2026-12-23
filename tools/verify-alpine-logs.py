#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Check repeated cold starts of a test disk with the OpenRC diagnostic script."""
import argparse
import json
from pathlib import Path
import re
import uuid


def require(ok, msg):
    if not ok:
        raise ValueError(msg)


def marker(serial, label):
    found = re.findall(r'^HENGE-CHECK ' + label + r' ([0-9a-f-]+)$', serial, re.M)
    require(len(found) == 1, f'expected one {label} record')
    return uuid.UUID(found[0])


def check_round(prefix, first, seen):
    def read(suffix):
        return prefix.with_suffix(suffix).read_text(errors='replace')

    qmp = [json.loads(line) for line in read('.qmp').splitlines() if line]
    require(any(m.get('id') == 'query-kvm' and m.get('return') ==
                {'enabled': True, 'present': True} for m in qmp), 'missing active KVM')
    require(any(m.get('event') == 'SHUTDOWN' and m.get('data', {}).get('guest') is True
                for m in qmp), 'missing guest shutdown')
    require('KVM internal error' not in read('.err'), 'KVM error')
    require('Loading initial ramdisk' in read('.pl011'), 'missing GRUB handoff')
    serial = read('.ttyS0')
    require('Kernel panic' not in serial, 'kernel panic')
    for text in ('OpenRC ', '/dev/sda2 / ext4 rw,', 'eth0: leased ', 'HENGE-CHECK gateway',
                 'HENGE-CHECK dns', 'HENGE-CHECK done', ' login:', 'reboot: Power down'):
        require(text in serial, f'missing {text}')
    irq = {}
    for route in ('request', 'input.0', 'output.0'):
        match = re.search(r'^\s*\d+:\s+([1-9]\d*)\s+ITS-PCI-MSIX-.*virtio\d+-' +
                          re.escape(route) + r'\s*$', serial, re.M)
        require(match, f'missing MSI-X completions for {route}')
        irq[route] = int(match[1])
    require(re.search(r'^Err:\s+0\s*$', serial, re.M), 'interrupt errors')
    current = marker(serial, 'current')
    require(current not in seen, 'repeated boot ID')
    if first is None:
        require(marker(serial, 'created') == current, 'first ID mismatch')
    else:
        require(marker(serial, 'recovered') == first, 'persistent file mismatch')
    print(f'PASS {prefix.name} boot {current}, MSI-X {irq}, DHCP, gateway, DNS and guest poweroff')
    return current


def verify(state):
    logs = sorted(state.glob('boot-*.ttyS0'), key=lambda p: int(p.stem.split('-')[-1]))
    require(len(logs) >= 2, 'at least two boots required')
    seen = set()
    first = None
    for path in logs:
        current = check_round(path.with_suffix(''), first, seen)
        seen.add(current)
        if first is None:
            first = current
    print(f'PASS {len(seen)} distinct boots recovered the original file')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('state', type=Path)
    verify(parser.parse_args().state)
