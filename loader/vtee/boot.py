#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Alpine qcow2 boot check. Use a named accelerator and a separate vTEE management session."""
import argparse
import json
from pathlib import Path
import shutil
import signal
import subprocess
import time

here = Path(__file__).resolve().parent
p = argparse.ArgumentParser(description=__doc__)
p.add_argument('--qemu', required=True, type=Path)
p.add_argument('--code', required=True, type=Path)
p.add_argument('--vars', required=True, type=Path)
p.add_argument('--disk', required=True, type=Path)
p.add_argument('--out', required=True, type=Path)
p.add_argument('--accel', choices=['tcg', 'kvm'], required=True)
p.add_argument('--timeout', type=int, default=420)
args = p.parse_args()
if args.timeout <= 0:
    p.error('positive timeout required')
out = args.out.resolve()
out.mkdir(mode=0o700, parents=True, exist_ok=False)
shutil.copyfile(args.vars, out / 'vars.fd')
for name, path in [('code.fd', args.code), ('disk.qcow2', args.disk)]:
    (out / name).symlink_to(path.resolve(strict=True))

cmd = [str(args.qemu.resolve()), '-accel', args.accel, '-M', 'virt',
       '-cpu', 'host' if args.accel == 'kvm' else 'max',
       '-smp', '1', '-m', '768M', '-nodefaults', '-display', 'none', '-no-reboot',
       '-nic', 'none', '-S', '-qmp', 'stdio', '-serial', 'file:uart',
       '-chardev', 'file,id=ser,path=console', '-device', 'pci-serial,chardev=ser',
       '-drive', 'if=pflash,unit=0,format=raw,readonly=on,file=code.fd',
       '-drive', 'if=pflash,unit=1,format=raw,file=vars.fd',
       '-drive', 'if=none,id=os,format=qcow2,file=disk.qcow2,snapshot=on',
       '-device', 'virtio-scsi-pci,id=scsi',
       '-device', 'scsi-hd,drive=os,bus=scsi.0,bootindex=1']


def timeout(*_):
    raise TimeoutError('boot or control operation timed out')


def run(q, ctl):
    def rpc(action):
        q.stdin.write(json.dumps({'execute': action, 'id': action}) + '\n')
        q.stdin.flush()
        while True:
            line = q.stdout.readline()
            if not line:
                raise SystemExit(f'QEMU closed QMP during {action}. See QEMU stderr above.')
            msg = json.loads(line)
            if 'event' in msg:
                print('QMP event', msg['event'], flush=True)
                continue
            if msg.get('id') != action or 'return' not in msg:
                raise RuntimeError(msg)
            return msg['return']

    def transition(action):
        ctl.stdin.write(action + '\n')
        ctl.stdin.flush()
        if ctl.stdout.readline().strip() != action:
            raise RuntimeError('service rejected ' + action)
        rpc(action)
        if action != 'quit' and rpc('query-status')['running'] != (action == 'cont'):
            raise RuntimeError('QEMU state mismatch')
        print('vTEE + QMP', action, flush=True)

    greeting = q.stdout.readline()
    if not greeting:
        raise SystemExit(f'QEMU {args.accel} exited before QMP greeting. See QEMU stderr above.')
    profile = ctl.stdout.readline().strip()
    if not profile.startswith('READY '):
        raise RuntimeError('missing vTEE session')
    print('service', profile, 'QEMU', json.loads(greeting)['QMP']['version'])
    rpc('qmp_capabilities')
    kvm = rpc('query-kvm')
    print('requested', args.accel, 'query-kvm', kvm)
    if kvm['enabled'] != (args.accel == 'kvm'):
        raise RuntimeError('unexpected accelerator')
    transition('stop')
    transition('cont')
    markers = [b'Linux version ', b'Mounting root: ok', b'OpenRC ', b'login:']
    while markers:
        if q.poll() is not None:
            raise RuntimeError('QEMU exited before login')
        data = (out / 'console').read_bytes()
        if markers[0] in data:
            print('guest', markers.pop(0).decode(), flush=True)
        else:
            time.sleep(.5)
    if b'BdsDxe: starting' not in (out / 'uart').read_bytes():
        raise RuntimeError('missing EDK2 boot evidence')
    transition('stop')
    transition('cont')
    transition('quit')
    ctl.stdin.close()
    if ctl.wait(timeout=5) or q.wait(timeout=10):
        raise RuntimeError('unexpected process exit')
    print('PASS Alpine qcow2 login, accelerator', args.accel, 'with separate vTEE management')


signal.signal(signal.SIGALRM, timeout)
children = []
try:
    signal.alarm(args.timeout)
    for command in [[str(here / 'control')], cmd]:
        children.append(subprocess.Popen(command, cwd=out, stdin=subprocess.PIPE,
                                         stdout=subprocess.PIPE, text=True))
    run(children[1], children[0])
finally:
    signal.alarm(0)
    for child in reversed(children):
        if child.poll() is None:
            child.kill()
        child.wait()
