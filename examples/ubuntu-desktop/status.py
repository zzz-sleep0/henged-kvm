#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Print QMP state from the VM directory. Optionally save a screendump."""
import json
from pathlib import Path
import socket
import sys


def main():
    with socket.socket(socket.AF_UNIX, socket.SOCK_STREAM) as sock:
        sock.settimeout(12)
        sock.connect('qmp.sock')
        with sock.makefile('rb') as stream:
            if 'QMP' not in json.loads(stream.readline()):
                raise ValueError('Missing QMP greeting')

            def command(name, **args):
                msg = {'execute': name, 'arguments': args}
                sock.sendall(json.dumps(msg).encode() + b'\r\n')
                while True:
                    reply = json.loads(stream.readline())
                    if 'event' in reply:
                        continue
                    if 'return' not in reply:
                        raise ValueError(reply)
                    return reply['return']

            command('qmp_capabilities')
            print(command('query-status'), command('query-kvm'))
            print('vCPUs', len(command('query-cpus-fast')), command('query-memory-size-summary'))
            print(command('query-vnc'))
            for block in command('query-block'):
                media = block.get('inserted')
                if media:
                    print(block['device'], media['file'], media['drv'],
                          'ro' if media['ro'] else 'rw', media['image']['virtual-size'])
            print(command('human-monitor-command', **{'command-line': 'info network'}).strip())
            if 'screen' in sys.argv[1:]:
                command('screendump', filename=str(Path('display.ppm').resolve()))


if __name__ == '__main__':
    main()
