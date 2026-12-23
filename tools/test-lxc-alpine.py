#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Boot the Alpine 3.22 ARM64 LXC VM image through stock EDK2, GRUB and QEMU."""
import argparse
import json
import os
from pathlib import Path
import re
import selectors
import shutil
import subprocess
import time


def check(ok, reason):
    if not ok:
        raise RuntimeError(reason)


def command(args, run):
    # PL011 carries firmware output. Alpine's GRUB config adds console=ttyS0.
    # The Incus growpart service expects /dev/sda2, hence the SCSI controller.
    code = str((args.bios / 'edk2-aarch64-code.fd').resolve(strict=True)).replace(',', ',,')
    return [args.qemu, '-accel', 'kvm', '-M', 'virt', '-cpu', 'host', '-smp', '1', '-m', '768M',
            '-nodefaults', '-display', 'none', '-monitor', 'none', '-no-reboot', '-qmp', 'stdio',
            '-serial', f'file:{run}.pl011', '-chardev', f'file,id=ser,path={run}.ttyS0',
            '-device', 'pci-serial,chardev=ser',
            '-drive', f'if=pflash,unit=0,format=raw,readonly=on,file={code}',
            '-drive', 'if=pflash,unit=1,format=raw,file=vars.fd',
            '-drive', 'if=none,id=os,format=qcow2,file=overlay.qcow2',
            '-device', 'virtio-scsi-pci,id=scsi', '-device', 'scsi-hd,drive=os,bus=scsi.0,bootindex=1',
            '-netdev', 'user,id=lan', '-device', 'virtio-net-pci,netdev=lan,romfile=']


def send(proc, name):
    proc.stdin.write(json.dumps({'execute': name, 'id': name}).encode() + b'\n')
    proc.stdin.flush()


def log(path):
    if not path.exists():
        return b''
    check(path.stat().st_size <= 4 << 20, f'excessive output in {path.name}')
    return path.read_bytes().replace(b'\r', b'')


def boot(args, run):
    state = args.state
    argv = command(args, run)
    (state / f'{run}.argv.json').write_text(json.dumps(argv, indent=2))
    stderr, uart, console = [state / f'{run}.{name}' for name in ('err', 'pl011', 'ttyS0')]
    start = time.monotonic()
    kvm = requested = False
    buf = b''
    with stderr.open('xb') as err, (state / f'{run}.qmp').open('xb') as qmp, \
            subprocess.Popen(argv, cwd=state, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                             stderr=err, bufsize=0) as p, selectors.DefaultSelector() as sel:
        sel.register(p.stdout, selectors.EVENT_READ)
        try:
            while p.poll() is None:
                for key, _ in sel.select(0.5):
                    chunk = os.read(key.fd, 65536)
                    if not chunk:
                        p.wait(timeout=10)
                        break
                    qmp.write(chunk)
                    qmp.flush()
                    buf += chunk
                    while b'\n' in buf:
                        line, buf = buf.split(b'\n', 1)
                        msg = json.loads(line)
                        check('error' not in msg, msg)
                        if 'QMP' in msg:
                            send(p, 'qmp_capabilities')
                        elif msg.get('id') == 'qmp_capabilities':
                            send(p, 'query-kvm')
                        elif msg.get('id') == 'query-kvm':
                            check(msg.get('return') == {'enabled': True, 'present': True}, msg)
                            kvm = True
                elapsed = time.monotonic() - start
                check(elapsed < args.timeout, f'{run} exceeded {args.timeout}s')
                serial, error = log(console), log(stderr)
                check(b'KVM internal error' not in error and b'emulation failure' not in error
                      and b'Kernel panic' not in serial + log(uart), 'guest execution failed')
                if not requested and re.search(rb'(?m)^[^\n]* login: *$', serial):
                    check(kvm, 'missing confirmation of KVM acceleration')
                    print(f'{run} reached serial login in {elapsed:.1f}s', flush=True)
                    send(p, 'system_powerdown')
                    requested = True
            serial, firmware = log(console), log(uart)
            check(p.returncode == 0 and requested, f'early exit {p.returncode}')
            check(all(s in firmware for s in (b'UEFI firmware', b'Alpine Linux v3.22',
                                              b'Loading initial ramdisk', b'EFI stub:')),
                  'missing EDK2 or GRUB handoff')
            check(all(s in serial for s in (b'Linux version', b'EXT4-fs (sda2): mounted',
                                             b'OpenRC ', b'Remounting root filesystem read/write',
                                             b'reboot: Power down')), 'incomplete guest lifecycle')
        except BaseException:
            print((log(uart)[-350:] + log(console)[-800:] + log(stderr)[-1800:]).decode(errors='replace'))
            raise
        finally:
            if p.poll() is None:
                p.terminate()
                try:
                    p.wait(timeout=8)
                except subprocess.TimeoutExpired:
                    p.kill()
                    p.wait()
    print(f'PASS {run} from EDK2 to writable root, login and poweroff in {time.monotonic()-start:.1f}s',
          flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('disk', type=Path, help='trusted base disk, opened via a new overlay')
    parser.add_argument('--bios', type=Path, required=True, help='directory containing both EDK2 images')
    parser.add_argument('--qemu', default='qemu-system-aarch64')
    parser.add_argument('--qemu-img', default='qemu-img')
    parser.add_argument('--state', type=Path, required=True, help='new directory for overlay, NVRAM and logs')
    parser.add_argument('--rounds', type=int, default=1, help='cold starts using the same overlay and NVRAM')
    parser.add_argument('--timeout', type=int, default=1800, help='seconds per round including shutdown')
    args = parser.parse_args()
    if args.timeout < 1 or args.rounds < 1:
        parser.error('timeout and rounds must be positive')
    if '/' in args.qemu:
        args.qemu = str(Path(args.qemu).absolute())
    check(Path('/sys/module/henged_kvm').is_dir() and Path('/dev/kvm').is_char_device(),
          'load the matching Henge module first')
    base = args.disk.resolve(strict=True)
    args.state.mkdir(mode=0o700)
    overlay = args.state / 'overlay.qcow2'
    shutil.copyfile(args.bios / 'edk2-arm-vars.fd', args.state / 'vars.fd')
    subprocess.run([args.qemu_img, 'create', '-f', 'qcow2', '-F', 'qcow2', '-b', base, overlay], check=True)
    for i in range(args.rounds):
        boot(args, f'boot-{i+1:02d}')
        subprocess.run([args.qemu_img, 'check', '-f', 'qcow2', overlay], check=True)


if __name__ == '__main__':
    main()
