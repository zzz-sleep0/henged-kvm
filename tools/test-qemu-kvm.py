#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Exercise an already loaded Henge module with unmodified AArch64 QEMU."""
import argparse
import json
import os
from pathlib import Path
import re
import selectors
import shutil
import subprocess
import sys
import tempfile
import time


ROOT = Path(__file__).resolve().parents[1]
FIXTURES = ROOT / 'tests/offline/.build'
CMDLINE = 'nokaslr cma=0 earlycon=pl011,mmio32,0x09000000 console=ttyAMA0'
POWEROFF = b'reboot: Power down'
INIT = b'HENGE: PID 1 Linux syscalls OK'
DISK_READ = b'HENGE_DISK_READ\n'
DISK_WRITE = b'HENGE_DISK_WRITE\n'


def check(condition, message):
    if not condition:
        raise RuntimeError(message)


def probe(command, logs):
    commands = [{'execute': op} for op in ('qmp_capabilities', 'query-kvm', 'quit')]
    p = subprocess.run(command + ['-S', '-qmp', 'stdio'], capture_output=True,
                       input=b''.join(json.dumps(c).encode() + b'\n' for c in commands),
                       timeout=30)
    (logs / 'probe.qmp').write_bytes(p.stdout)
    (logs / 'probe.err').write_bytes(p.stderr)
    check(p.returncode == 0, p.stderr.decode(errors='replace'))
    replies = [json.loads(line) for line in p.stdout.splitlines() if line.strip()]
    check(any(m.get('return') == {'enabled': True, 'present': True} for m in replies),
          'QMP did not confirm an enabled KVM accelerator')
    print('PASS QMP query-kvm', replies[0]['QMP']['version']['qemu'], flush=True)


def run(command, prefix, timeout, steps=()):
    """Read both pipes. QEMU may stop the vCPU without exiting on an error."""
    (prefix.parent / (prefix.name + '.argv.json')).write_text(json.dumps(command, indent=2))
    start = time.monotonic()
    deadline = start + timeout
    steps = list(steps)
    out, err = bytearray(), bytearray()
    sent = 0
    with subprocess.Popen(command, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                          stderr=subprocess.PIPE, bufsize=0) as p:
        try:
            with selectors.DefaultSelector() as sel:
                sel.register(p.stdout, selectors.EVENT_READ, out)
                sel.register(p.stderr, selectors.EVENT_READ, err)
                while sel.get_map():
                    ready = sel.select(max(0, deadline - time.monotonic()))
                    if not ready or time.monotonic() > deadline:
                        raise TimeoutError(f'guest did not shut down in {timeout}s')
                    for key, _ in ready:
                        data = os.read(key.fd, 32768)
                        if not data:
                            sel.unregister(key.fd)
                            continue
                        key.data.extend(data)
                        check(len(out) + len(err) <= 4 << 20, 'excessive console output')
                        check(b'KVM internal error' not in err and b'emulation failure' not in err
                              and b'Kernel panic' not in out, 'guest execution failed')
                        if steps and re.search(rb'(?:^|\n)[~/] # ', out[sent:]):
                            sent = len(out)
                            p.stdin.write(steps.pop(0) + b'\n')
            rc = p.wait(timeout=max(1, deadline - time.monotonic()))
            check(rc == 0 and not steps and POWEROFF in out,
                  f'exit {rc}, {len(steps)} pending commands or missing poweroff')
        finally:
            if p.poll() is None:
                p.terminate()
                try:
                    p.wait(timeout=5)
                except subprocess.TimeoutExpired:
                    p.kill()
                    p.wait()
            (prefix.parent / (prefix.name + '.uart')).write_bytes(out)
            (prefix.parent / (prefix.name + '.err')).write_bytes(err)
            print(f'{prefix.name} finished in {time.monotonic() - start:.1f}s', flush=True)
            if sys.exc_info()[0]:
                print((out[-600:] + err[-1600:]).decode(errors='replace'), file=sys.stderr)
    return bytes(out).replace(b'\r', b'')


def drive(path, writable=False):
    # Escape commas according to QEMU's key-value option syntax.
    name = str(path).replace(',', ',,')
    return ['-drive', f'if=none,id=blk,format=raw,file={name},readonly={"off" if writable else "on"}',
            '-device', 'virtio-blk-pci,drive=blk']


def boot_images(args, command, tmp, logs):
    for index, image in enumerate(args.image):
        label = f'{index:02d}-{image.name}'
        kernel = ['-kernel', str(image), '-initrd', str(args.initrd), '-append', CMDLINE]
        uart = run(command + kernel, logs / ('direct-' + label), args.timeout)
        check(INIT in uart and b'Linux version' in uart, f'PID 1 missing for {image}')
        print('PASS direct Linux', image, flush=True)
        if not args.bios:
            continue
        disk, variables = tmp / 'esp.img', tmp / 'vars.fd'
        disk.unlink(missing_ok=True)
        subprocess.run([sys.executable, ROOT / 'scripts/make-efi-disk.py', disk,
                        '--image', image, '--initrd', args.initrd,
                        '--loader', FIXTURES / 'BOOTAA64.EFI'], check=True)
        shutil.copyfile(args.bios / 'edk2-arm-vars.fd', variables)
        code = str(args.bios / 'edk2-aarch64-code.fd').replace(',', ',,')
        varfile = str(variables).replace(',', ',,')
        flash = ['-drive', f'if=pflash,unit=0,format=raw,readonly=on,file={code}',
                 '-drive', f'if=pflash,unit=1,format=raw,file={varfile}']
        efi = command.copy()
        if args.efi_dtb:
            # Android GKI lacks ACPI. Ask stock QEMU/EDK2 to pass a device tree.
            efi[efi.index('-M') + 1] = 'virt,acpi=off'
        uart = run(efi + flash + drive(disk), logs / ('efi-' + label), args.timeout)
        if args.efi_dtb:
            check(b'Using DTB from configuration table' in uart, 'missing firmware DTB')
        check(all(x in uart for x in (b'UEFI firmware', b'EFI stub: Booting Linux',
                                      b'Exiting boot services', b'Linux version', INIT)),
              f'EFI handoff or PID 1 missing for {image}')
        print('PASS EDK2, virtio-blk-pci and Linux', image, flush=True)


def busybox(args, command, tmp, logs):
    image, initrd = args.busybox
    disk = tmp / 'disposable.img'
    with disk.open('xb') as f:
        f.write(DISK_READ)
        f.truncate(8 << 20)
    steps = [b'/bin/busybox uname -a', b'/bin/busybox mount -t proc proc /proc',
             b'/bin/busybox mount -t sysfs sys /sys',
             b'/bin/busybox mount -t devtmpfs devtmpfs /dev',
             b'/bin/busybox modprobe virtio_blk', b'/bin/busybox cat /proc/partitions',
             b'/bin/busybox head -c 16 /dev/vda', b'echo HENGE_DISK_WRITE >/dev/vda',
             b'/bin/busybox sync', b'/bin/busybox cat /proc/interrupts',
             b'/bin/busybox poweroff -f']
    kernel = ['-kernel', str(image), '-initrd', str(initrd), '-append', CMDLINE + ' rdinit=/bin/sh']
    uart = run(command + kernel + drive(disk, writable=True), logs / 'busybox', args.timeout, steps)
    check(b'Run /bin/sh as init process' in uart and DISK_READ in uart, 'guest disk read failed')
    with disk.open('rb') as f:
        check(f.read(len(DISK_WRITE)) == DISK_WRITE, 'guest disk write failed')
    irq = re.search(rb'^\s*\d+:\s+([1-9]\d*)\s+ITS-PCI-MSIX-[^\n]*virtio\d+-req\.0', uart, re.M)
    check(irq and re.search(rb'^Err:\s+0\s*$', uart, re.M), 'missing MSI-X completions or IRQ error')
    print(f'PASS BusyBox, PCI read/write, {int(irq[1])} queue MSI-X interrupts', flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--qemu', default='qemu-system-aarch64')
    parser.add_argument('--image', action='append', default=[], type=Path, help='uncompressed Image')
    parser.add_argument('--bios', type=Path, help='also boot each Image through the EDK2 flash pair')
    parser.add_argument('--efi-dtb', action='store_true', help='use virt,acpi=off for EFI only')
    parser.add_argument('--initrd', type=Path, default=FIXTURES / 'init.cpio')
    parser.add_argument('--busybox', nargs=2, type=Path, metavar=('ALPINE_IMAGE', 'ALPINE_INITRD'))
    parser.add_argument('--timeout', type=int, default=300, help='seconds per guest')
    parser.add_argument('--logs', type=Path, help='new directory for QMP, serial and error logs')
    args = parser.parse_args()
    if args.efi_dtb and not args.bios:
        parser.error('--efi-dtb requires --bios')
    if args.bios and not args.image:
        parser.error('--bios requires at least one --image')
    if args.timeout <= 0:
        parser.error('timeout must be positive')
    check(Path('/sys/module/henged_kvm').exists() and Path('/dev/kvm').is_char_device(),
          'load the matching Henge module before running this test')
    if args.logs:
        args.logs.mkdir(mode=0o700)
    logs = args.logs or Path(tempfile.mkdtemp(prefix='henge-logs-'))
    print('Results in', logs, flush=True)
    command = [args.qemu, '-accel', 'kvm', '-M', 'virt', '-cpu', 'host', '-smp', '1',
               '-m', '512M', '-nodefaults', '-display', 'none', '-monitor', 'none', '-no-reboot']
    probe(command, logs)
    command += ['-serial', 'stdio']
    with tempfile.TemporaryDirectory(prefix='henge-boot-') as tmp:
        boot_images(args, command, Path(tmp), logs)
        if args.busybox:
            busybox(args, command, Path(tmp), logs)


if __name__ == '__main__':
    main()
