#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0
"""Boot a trusted ARM64 distribution on the phone and retain evidence even on failure."""
import argparse
import json
import os
from pathlib import Path
import re
import shutil
import struct
import sys
import time

sys.dont_write_bytecode = True
from check_device import check_vcpu, module_id, task_time
from check_qemu import guest_shutdown, require
from check_uefi import MACHINE, digest, firmware, flash_args, launch, vcpu_stats


# Only for the exact Debian 13 LXC Images build archived with the boot log.
TRIXIE = '31c9a4bb3f295d14553e75557eabb0e61770d332c54c263527afe4b1e097dcad'
LOGIN = re.compile(rb'(?m)(?:^|[\x00-\x20])[\w.-]+ login: ')
OBSERVE_S = 60
FAILURE = re.compile(rb'Kernel panic|Oops:|BUG: |Unable to handle kernel|\[FAILED\]|'
                     rb'Timed out waiting for device|Dependency failed for |Failed to (?:start|mount)|'
                     rb': Failed with result |You are in emergency mode|\(initramfs\) ')


def console(data):
    return re.sub(rb'\x1b\[[0-?]*[ -/]*[@-~]', b'', data).replace(b'\r', b'\n')


def snapshot_file(q, vd):
    """Find only the temporary layer created for this QEMU's vd drive."""
    name = vd['image']['filename']
    if name.startswith('json:'):
        name = json.loads(name[5:])['file']['filename']
    # Linux unlinks the snapshot while QEMU still has it open.
    for fd in Path('/proc', str(q.proc.pid), 'fd').iterdir():
        try:
            if os.readlink(fd) in (name, name + ' (deleted)'):
                return fd
        except FileNotFoundError:
            continue
    raise RuntimeError('cannot find QEMU temporary qcow2 layer')


# This build logs uncompressed systemd MESSAGE fields in its fresh overlay.
# Extract only boot evidence, never mount a guest filesystem on the phone.
# This is a positive check for this image, not a general journal reader.
BOOT_MESSAGE = re.compile(
    rb'^(?:Linux version |efi: EFI |Kernel command line:|CPU: All CPU|CPU features: detected: Kernel page table isolation|'
    rb'printk: legacy console |scsi host0: | sda: |EXT4-fs \(sda2\)|systemd 257\.|Detected |Startup finished|'
    rb'Reached target |Failed |Dependency failed|Timed out|Kernel panic|Oops:|BUG:)|growpart|resize2fs|'
    rb'Serial Getty|boot-efi.mount|ttyS0.device|regulatory\.db|: Failed with result |: Main process exited|'
    rb'start job for default target|NOCHANGE: partition|The filesystem is already')


def boot_journal(fd):
    with fd.open('rb') as snapshot:
        data = snapshot.read(64 << 20)
    require(data.startswith(b'QFI\xfb'), 'expected QEMU temporary qcow2 layer')
    return b''.join(m[1] + b'\n' for m in re.finditer(rb'MESSAGE=([ -~]{5,1024})', data)
                    if BOOT_MESSAGE.search(m[1]))


def check_debian(uart, serial, journal):
    require(b'BdsDxe: starting Boot' in uart and b'/Scsi(' in uart and
            b'Loading Linux 6.12.122+deb13-arm64' in uart, 'wrong EFI boot or kernel')
    require(b'Debian GNU/Linux 13 ' in serial and b' ttyS0' in serial, 'wrong getty')
    for step in (b'Kernel command line: BOOT_IMAGE=', b'ro quiet console=tty1 console=ttyS0\n',
                 b'CPU: All CPU(s) started at EL1', b'Detected virtualization kvm.',
                 b'sda: sda1 sda2', b'EXT4-fs (sda2): mounted filesystem', b'EXT4-fs (sda2): re-mounted',
                 b'Mounted boot-efi.mount', b'Started serial-getty@ttyS0.service',
                 b'Finished incus-growpart.service', b'Reached target multi-user.target',
                 b'Reached target graphical.target', b'Startup finished in '):
        require(step in journal, f'missing Debian journal milestone {step!r}')


def powerdown(q, case):
    start = time.monotonic()
    q.end = start + 180
    q.command('system_powerdown')
    while time.monotonic() < q.end - 5 and q.command('query-status')['running']:
        time.sleep(1)
    result = dict(wall_s=time.monotonic() - start, status=q.command('query-status'),
                  stats=vcpu_stats(q), events=q.events)
    (case / 'powerdown.json').write_text(json.dumps(result, indent=2) + '\n')
    require(not result['status']['running'], 'guest ignored the virtual power button')
    guest_shutdown(q)
    require(result['stats']['system_events'] == 1 and not result['stats']['emulation_failures'],
            'expected one clean guest shutdown')
    print(f"PASS guest shutdown after virtual power button in {result['wall_s']:.2f} s", flush=True)


def disk_io(q):
    io = next(dev['stats'] for dev in q.command('query-blockstats') if dev['device'] == 'vd')
    return {k: io[k] for k in ('rd_bytes', 'wr_bytes', 'rd_operations', 'wr_operations')}


def boot(args, case, qemu, files, hashes, build):
    code, nvram, disk = files
    shutil.copyfile(nvram, case / 'vars.fd')
    options = ['-machine', MACHINE + ',acpi=off', '-accel', 'kvm,kernel-irqchip=off',
               '-cpu', 'host', '-m', str(args.memory) + 'M', '-smp', '1', '-no-reboot',
               '-no-shutdown', '-serial', 'file:uart', '-chardev', 'file,id=s0,path=ttyS0',
               '-device', 'pci-serial,chardev=s0', '-device', 'virtio-rng-pci',
               '-device', 'virtio-scsi-pci,id=scsi0',
               *flash_args(code, 'vars.fd', disk, snapshot=True, scsi=True)]
    with launch(case, qemu, options) as (q, log):
        tid = check_vcpu(q, build, args.cpu)
        vd = next(dev['inserted'] for dev in q.command('query-block') if dev['device'] == 'vd')
        backing = vd['image'].get('backing-image', {})
        require(vd['drv'] == 'qcow2' and not vd['ro'] and vd.get('backing_file_depth') == 1 and
                backing.get('format') == 'qcow2' and backing.get('filename') == str(disk),
                'expected a disposable snapshot over the standalone qcow2')
        snapshot = snapshot_file(q, vd) if hashes[2] == TRIXIE else None
        meta = dict(build_id=build, qemu=q.version, cpu=args.cpu, memory_mib=args.memory,
                    controller='virtio-scsi-pci',
                    disk=disk.name, disk_sha256=hashes[2], disk_bytes=backing['virtual-size'],
                    code_sha256=hashes[0], nvram_sha256=hashes[1], kvm=q.command('query-kvm'),
                    check_journal=bool(snapshot), before=disk_io(q))
        print(json.dumps(meta), flush=True)
        (case / 'boot.json').write_text(json.dumps(meta, indent=2) + '\n')
        start = time.monotonic()
        q.end = start + args.timeout + 20
        before = task_time(tid)
        q.command('cont')
        next_sample, login = 0, None
        journal = b''
        while True:
            time.sleep(1)
            status = q.command('query-status')
            elapsed = time.monotonic() - start
            uart, serial = (console((case / name).read_bytes()) for name in ('uart', 'ttyS0'))
            text = uart + b'\n' + serial
            if login is None and LOGIN.search(serial if snapshot else text):
                login = elapsed
            # getty can accept logins before the final first-boot jobs finish.
            if snapshot and login is not None and elapsed >= next_sample:
                journal = boot_journal(snapshot)
            failure = FAILURE.search(text + b'\n' + journal)
            ready = not snapshot or b'Startup finished in ' in journal
            done = (not status['running'] or failure or elapsed >= args.timeout or
                    (ready and login is not None and elapsed >= login + OBSERVE_S))
            if elapsed >= next_sample or done:
                stats, io = vcpu_stats(q), disk_io(q)
                print(f"{elapsed:.1f}s {status['status']} read={io['rd_bytes']} write={io['wr_bytes']} "
                      f"svc={stats['svc_exceptions']} errors={stats['emulation_failures']} "
                      f"serial={len(text)}", flush=True)
                next_sample = elapsed + 10
            if done:
                break
        after = task_time(tid)
        stats, io = vcpu_stats(q), disk_io(q)
        uart, serial = (console((case / name).read_bytes()) for name in ('uart', 'ttyS0'))
        text = uart + b'\n' + serial
        if snapshot:
            journal = boot_journal(snapshot)
            (case / 'journal-boot.log').write_bytes(journal)
        failure = FAILURE.search(text + b'\n' + journal)
        result = dict(meta, status=status, events=q.events, stats=stats, io=io,
                      vcpu_s=(after[0] - before[0]) / 1e9, login_s=login, wall_s=elapsed,
                      failure=failure.group().decode(errors='replace') if failure else None)
        (case / 'result.json').write_text(json.dumps(result, indent=2) + '\n')
        print(text[-1000:].decode(errors='replace'), flush=True)
        if not status['running'] or failure or login is None:
            regs = q.command('human-monitor-command', **{'command-line': 'info registers'})
            (case / 'registers.log').write_text(regs)

        require(status['running'] and not failure and login is not None and elapsed >= login + OBSERVE_S,
                f"boot incomplete: {status['status']}, serial error={result['failure']}, login={login}")
        require(b'UEFI firmware' in uart and b'Loading Linux ' in uart and b'Loading initial ramdisk' in uart,
                'missing EDK2 or GRUB evidence')
        if snapshot:
            check_debian(uart, serial, journal)
        require(stats['el1_mmu_enables'] >= 2 and stats['svc_exceptions'] and stats['el1_mmu_fetches'] and
                stats['irq_injections'] and not stats['emulation_failures'] and not stats['system_events'] and
                io['rd_bytes'] > meta['before']['rd_bytes'] and io['wr_bytes'] > meta['before']['wr_bytes'],
                'missing kernel/userspace execution or writable filesystem evidence')
        if args.powerdown:
            powerdown(q, case)
        else:
            q.command('stop')
    require(not log.stat().st_size, 'review QEMU stderr in trace.log')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('disk', type=Path, help='standalone qcow2 with UEFI, GRUB and serial login')
    parser.add_argument('--out', type=Path, required=True, help='new directory for this boot')
    parser.add_argument('--sha256', default=TRIXIE, help='expected disk hash (default: archived Debian 13)')
    parser.add_argument('--module', type=Path, default=Path('el1kvm.ko'))
    parser.add_argument('--cpu', type=int)
    parser.add_argument('--memory', type=int, default=1024, help='MiB')
    parser.add_argument('--timeout', type=int, default=1800, help='seconds including login observation')
    parser.add_argument('--powerdown', action='store_true', help='also verify guest shutdown via the power button')
    args = parser.parse_args()
    require(args.memory > 0 and args.timeout > 0, 'invalid RAM size or timeout')
    disk = args.disk.resolve(strict=True)
    require(disk.is_file() and not any(c in str(disk) for c in ',\n'), 'invalid image path')
    with disk.open('rb') as f:
        magic, version, offset, length, cluster, size = struct.unpack('>4sIQIIQ', f.read(32))
    require(magic == b'QFI\xfb' and version in (2, 3) and not offset and not length and size,
            'expected a standalone qcow2')
    require(Path('/dev/kvm').stat().st_rdev == os.makedev(10, 232), 'expected /dev/kvm')
    build = module_id(args.module)
    qemu = shutil.which('qemu-system-aarch64')
    require(qemu, 'missing qemu-system-aarch64')
    files = (*firmware(qemu), disk)
    hashes = [digest(p) for p in files]
    require(hashes[2] == args.sha256.lower(), 'unexpected disk hash')
    case = args.out.resolve()
    case.mkdir(mode=0o700)
    try:
        boot(args, case, qemu, files, hashes, build)
    finally:
        (case / 'vars.fd').unlink(missing_ok=True)
        require(hashes == [digest(p) for p in files], 'original firmware or disk changed')
        print('Original pflash and qcow2 hashes unchanged', flush=True)
    print(f'PASS real EL1 distribution boot, observed for at least {OBSERVE_S} s after serial login prompt')


if __name__ == '__main__':
    main()
