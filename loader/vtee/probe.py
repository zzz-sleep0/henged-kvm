#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Check QEMU KVM accelerator negotiation separately from machine boot."""
import argparse
import json
import subprocess

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('--qemu', required=True)
parser.add_argument('--machine', choices=['none', 'virt'], default='none')
args = parser.parse_args()
commands = ['qmp_capabilities', 'query-kvm', 'query-status', 'quit']
requests = ''.join(json.dumps({'execute': name, 'id': name}) + '\n' for name in commands)
result = subprocess.run([args.qemu, '-machine', args.machine, '-accel', 'kvm,kernel-irqchip=off',
                         '-cpu', 'host', '-smp', '1', '-m', '128M', '-S',
                         '-nodefaults', '-display', 'none', '-nic', 'none', '-qmp', 'stdio'],
                        input=requests, text=True, stdout=subprocess.PIPE, timeout=20)
if result.returncode:
    raise SystemExit(f'QEMU machine={args.machine} failed with status {result.returncode}')
answers = {}
for line in result.stdout.splitlines():
    message = json.loads(line)
    if 'error' in message:
        raise SystemExit(str(message))
    if 'QMP' in message:
        print('QEMU', message['QMP']['version']['qemu'])
    if 'id' in message:
        answers[message['id']] = message['return']
if set(answers) != set(commands) or answers['query-status']['running']:
    raise SystemExit(f'Incomplete negotiation or unexpected execution: {answers}')
kvm = answers['query-kvm']
if not (kvm['enabled'] and kvm['present']):
    raise SystemExit(f'KVM disabled: {kvm}')
print(f'PASS machine={args.machine} query-kvm={kvm}, paused, no guest boot')
