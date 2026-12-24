# SPDX-License-Identifier: GPL-2.0-only
"""Run a disposable diskless QEMU and forward real QMP lifecycle events."""
import json
import os
from pathlib import Path
import signal
import subprocess
import sys
import time

home = Path(__file__).resolve().parents[3]
root = home / '.hlg-work'
prefix = 'data/data/com.termux/files/usr'
qemu = root / 'qemu-kvm'
exe = os.environ.get('QEMU') or str(qemu / 'qemu')
env = os.environ.copy()
if not os.environ.get('QEMU'):
    env['LD_LIBRARY_PATH'] = ':'.join(map(str, [
        qemu / 'bin' / prefix / 'lib', root / 'toolchain' / prefix / 'lib',
        Path('/') / prefix / 'lib']))
bios = os.environ.get('BIOS') or str(home / 'henge-alpine/code.fd')
cmd = [exe, '-machine', 'virt', '-cpu', 'max', '-accel', 'tcg', '-S',
       '-nodefaults', '-display', 'none', '-nic', 'none', '-m', '512M',
       '-bios', bios, '-qmp', 'stdio']


def timeout(*_):
    raise TimeoutError('QMP or adapter stalled')


def check(q, adapter):
    greeting = json.loads(q.stdout.readline())
    print('QEMU', greeting['QMP']['version']['qemu'])
    expected = iter([('RESUME', 1, 0, 0), ('STOP', 0, 1, 0),
                     ('RESET', 0, 1, 1), ('RESUME', 1, 0, 1),
                     ('SHUTDOWN', 0, 0, 1)])

    def execute(name, event=None):
        q.stdin.write(json.dumps({'execute': name, 'id': name}) + '\n')
        q.stdin.flush()
        reply = seen = False
        while not reply or (event and not seen):
            msg = json.loads(q.stdout.readline())
            if 'event' in msg:
                kind = msg['event']
                if kind not in ('RESUME', 'STOP', 'RESET', 'SHUTDOWN'):
                    continue
                if kind != event or seen:
                    raise ValueError(msg)
                adapter.stdin.write(kind + '\n')
                adapter.stdin.flush()
                result = adapter.stdout.readline().strip()
                if result != ' '.join(map(str, next(expected))):
                    raise ValueError((msg, result))
                print(result)
                seen = True
            elif msg.get('id') == name and 'return' in msg:
                value = msg['return']
                reply = True
            else:
                raise ValueError(msg)
        return value

    execute('qmp_capabilities')
    for action, event in [('cont', 'RESUME'), ('stop', 'STOP'),
                          ('system_reset', 'RESET'), ('cont', 'RESUME')]:
        execute(action, event)
        status = execute('query-status')
        if status['running'] != (action == 'cont'):
            raise RuntimeError(status)
        if action == 'cont':
            time.sleep(.15)
    execute('quit', 'SHUTDOWN')
    adapter.stdin.close()
    if adapter.wait(timeout=3) or q.wait(timeout=3):
        raise RuntimeError('nonzero exit')
    print('PASS QMP lifecycle, TCG, no disks')


signal.signal(signal.SIGALRM, timeout)
children = []
try:
    for args, environment in [([sys.argv[1]], None), (cmd, env)]:
        children.append(subprocess.Popen(args, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                        text=True, env=environment))
    signal.alarm(20)
    check(children[1], children[0])
finally:
    signal.alarm(0)
    for child in children:
        if child.poll() is None:
            child.kill()
        child.wait()
