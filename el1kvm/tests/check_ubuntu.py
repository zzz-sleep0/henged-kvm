#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0
"""Boot a verified ARM64 Ubuntu cloud image with stock EDK2 and real /dev/kvm."""
import argparse
import contextlib
import json
import os
from pathlib import Path
import re
import shutil
import sys
import time

sys.dont_write_bytecode = True
from check import ROOT
from check_device import module_id, task_time
from check_distro import console, disk_io
from check_qemu import guest_shutdown, read_memory, require
from check_smp import statistics
from check_uefi import digest, firmware, flash_args, launch

IMAGE = ROOT.parent / 'artifacts/images/ubuntu-noble-arm64-20261213.qcow2'
SHA256 = 'ea34206e23c020547e9545654f3ac9369bfd6e02b5d29e0686b143a14cbe73a7'
MAC = '52:54:00:53:48:04'

# No password, host port forwarding or guest agent. The guest retrieves one
# short file from QEMU's user-mode network and checks its own root disk on
# the second boot. The backing image and both original pflash files stay RO.
PROBE = r'''#!/bin/sh
set -eu
exec >/dev/ttyAMA0 2>&1
trap 'echo SH-UBUNTU-FAILED' EXIT
echo SH-UBUNTU-START
cat /etc/os-release
uname -a
getconf PAGESIZE
grep MemTotal /proc/meminfo
cat /sys/firmware/efi/systab
findmnt -n -o SOURCE,FSTYPE,OPTIONS /
ip -4 -brief address
ip -4 route
python3 - <<'GUEST'
import os, pathlib, socket, subprocess
assert os.uname().machine == 'aarch64'
assert os.sysconf('SC_PAGE_SIZE') == 4096
# A device job can time out while the rest of cloud-init continues. Report
# each actual mount, including a missing one, and still test the next boot.
mounts = {parts[1]: parts for parts in map(str.split, pathlib.Path('/proc/mounts').read_text().splitlines())}
for mount in ('/', '/boot', '/boot/efi'):
    info = mounts.get(mount)
    print('SH-MOUNT', mount, info[0] + ' ' + info[2] if info else 'missing', flush=True)
assert os.sched_getaffinity(0) == set(range(@CPUS@))
for i in range(@CPUS@):
    os.sched_setaffinity(0, {i})
    assert os.sched_getaffinity(0) == {i}
    print('SH-CPU', i, 'online', flush=True)
s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
s.settimeout(10)
s.sendto(b'\0\1henge\0octet\0', ('10.0.2.2', 69))
data, remote = s.recvfrom(1024)
assert data == b'\0\3\0\1sparse-henge-network-ok', (data, remote)
s.sendto(b'\0\4\0\1', remote)
print('SH-NET DHCP and TFTP OK', flush=True)
boot = pathlib.Path('/proc/sys/kernel/random/boot_id').read_text().strip()
file = pathlib.Path('/var/lib/henge-first-boot')
if file.exists():
    previous = file.read_text()
    assert len(previous) == 36 and previous != boot
    print('SH-DISK persisted', previous, 'current', boot, flush=True)
    event = 'poweroff'
else:
    file.write_text(boot)
    os.sync()
    print('SH-DISK wrote', boot, flush=True)
    event = 'reboot'
subprocess.run(['systemd-run', '--on-active=20s', '/usr/bin/systemctl', event], check=True)
print('SH-UBUNTU-OK', event, flush=True)
if event == 'reboot':
    print('Sparse-Henge [1/2] Scheduled reboot in 20s to verify the disk marker.', flush=True)
else:
    print('Sparse-Henge [2/2] Disk marker verified. Scheduled poweroff in 20s.', flush=True)
GUEST
trap - EXIT
'''


def prepare(case, count):
    seed = case / 'seed'
    seed.mkdir()
    (seed / 'meta-data').write_text('instance-id: iid-sparse-henge\nlocal-hostname: sparse-henge\n')
    files = [{'path': '/var/lib/cloud/scripts/per-boot/10-henge', 'permissions': '0755',
              'content': PROBE.replace('@CPUS@', str(count))}]
    config = dict(write_files=files, ssh_pwauth=False, package_update=False, package_upgrade=False)
    (seed / 'user-data').write_text('#cloud-config\n' + json.dumps(config) + '\n')
    network = dict(version=2, ethernets={'virtio': {'match': {'macaddress': MAC}, 'dhcp4': True}})
    (seed / 'network-config').write_text(json.dumps(network) + '\n')
    (case / 'tftp').mkdir()
    (case / 'tftp/henge').write_bytes(b'sparse-henge-network-ok')


@contextlib.contextmanager
def live_console(case):
    """Follow both raw UART files while QMP is attached to stdio."""
    offsets = {case / name: 0 for name in ('uart', 'ttyS0')}

    def display():
        for file, offset in offsets.items():
            if not file.exists():
                continue
            with file.open('rb') as src:
                src.seek(offset)
                data = src.read()
                offsets[file] = src.tell()
            if data:
                sys.stdout.buffer.write(data)
                sys.stdout.buffer.flush()

    try:
        yield display
    finally:
        display()


def verify_boots(uart, events, count):
    """Require evidence from each boot and exactly one guest-requested reset."""
    resets = [e.get('data', {}) for e in events if e['event'] == 'RESET']
    require(len(resets) == 1 and resets[0].get('guest') and resets[0].get('reason') == 'guest-reset',
            f'unexpected reset history: {resets}')
    parts = uart.split(b'UEFI firmware')
    require(len(parts) == 3, 'expected two firmware boots')
    for phase, event in zip(parts[1:], (b'reboot', b'poweroff')):
        markers = [b'EFI stub: Booting Linux Kernel', b'Linux version ',
                   f'Brought up 1 node, {count} CPU'.encode(), b'SH-UBUNTU-START',
                   *(f'SH-CPU {i} online'.encode() for i in range(count)),
                   b'SH-NET DHCP and TFTP OK', b'SH-DISK ', b'SH-UBUNTU-OK ' + event]
        pos = 0
        for marker in markers:
            found = phase.find(marker, pos)
            require(found >= 0, f'missing or out-of-order {marker!r} before {event!r}')
            pos = found + len(marker)
        require(phase.count(b'SH-UBUNTU-OK ') == 1 and phase.count(b'SH-NET DHCP and TFTP OK') == 1,
                f'duplicate probe before {event!r}')
    saved = re.search(rb'SH-DISK wrote ([0-9a-f-]{36})', parts[1])
    restored = re.search(rb'SH-DISK persisted ([0-9a-f-]{36}) current ([0-9a-f-]{36})', parts[2])
    require(saved and restored and saved[1] == restored[1] != restored[2], 'disk marker or boot ID mismatch')
    print('PASS guest-requested reset, both CPU and network checks, persisted first boot ID', flush=True)


def host_sample(pid, cpus):
    """Optional host observations. They must never decide guest success."""
    def number(path):
        try:
            return int(Path(path).read_text())
        except (OSError, ValueError):
            return None

    def kib(path, field):
        try:
            match = re.search(rf'^{field}:\s+(\d+) kB$', Path(path).read_text(), re.M)
            return int(match[1]) if match else None
        except OSError:
            return None

    return dict(rss_kib=kib(f'/proc/{pid}/status', 'VmRSS'), available_kib=kib('/proc/meminfo', 'MemAvailable'),
                battery_deci_c=number('/sys/class/power_supply/battery/temp'),
                cpu_khz=[number(f'/sys/devices/system/cpu/cpu{i}/cpufreq/scaling_cur_freq') for i in cpus])


def boot(case, qemu, cpus, build, files, timeout, vnc=False):
    code, nvram, disk = files
    shutil.copyfile(nvram, case / 'vars.fd')
    prepare(case, len(cpus))
    machine = 'virt,highmem=on,gic-version=2,acpi=off,virtio-mmio-transports=0'
    # Present the firmware's PL011 directly. Adding a GPU can move the guest
    # console away from ttyAMA0. Keep QMP on stdio and record every byte.
    serial_args = ['-serial', 'file:uart']
    if vnc:
        serial_args = ['-vnc', '127.0.0.1:0,share=force-shared',
                       '-chardev', 'vc,id=ttyAMA0,cols=120,rows=36,logfile=uart',
                       '-serial', 'chardev:ttyAMA0']
    options = ['-machine', machine, '-accel', 'kvm,kernel-irqchip=off', '-cpu', 'host',
               '-m', '4G', '-smp', str(len(cpus)), '-no-shutdown', *serial_args,
               '-chardev', 'file,id=s0,path=ttyS0', '-device', 'pci-serial,chardev=s0',
               '-device', 'virtio-rng-pci', '-device', 'virtio-scsi-pci,id=scsi0',
               *flash_args(code, 'vars.fd', disk, snapshot=True, scsi=True),
               '-blockdev', 'driver=vvfat,dir=seed,label=cidata,read-only=on,node-name=seed',
               '-device', 'virtio-blk-pci,drive=seed',
               '-netdev', 'user,id=net0,ipv6=off,tftp=tftp',
               '-device', f'virtio-net-pci,netdev=net0,mac={MAC},romfile=']
    with live_console(case) as display, launch(case, qemu, options) as (q, log):
        require(q.command('query-kvm')['enabled'] and module_id(None) == build, 'wrong KVM backend')
        threads = sorted(q.command('query-cpus-fast'), key=lambda t: t['cpu-index'])
        require(len(threads) == len(cpus) and all(r['el1_entries'] == 0 for r in statistics(q, threads)),
                'unexpected initial vCPU state')
        tids = [t['thread-id'] for t in threads]
        for tid, host in zip(tids, cpus):
            os.sched_setaffinity(tid, {host})
            require(os.sched_getaffinity(tid) == {host}, 'affinity failed')
        vd = next(r['inserted'] for r in q.command('query-block') if r['device'] == 'vd')
        require(not vd['ro'] and vd['backing_file_depth'] == 1 and
                vd['image']['backing-image']['filename'] == str(disk), 'expected disposable snapshot')
        before = [task_time(t) for t in tids]
        meta = dict(build=build, cpus=cpus, qemu=q.version, disk=disk.name, machine=machine,
                    kvm=q.command('query-kvm'), ram=q.command('query-memory-size-summary')['base-memory'])
        if vnc:
            info = q.command('query-vnc')
            require(info['enabled'] and info['host'] == '127.0.0.1' and info['service'] == '5900',
                    'unexpected VNC listener')
            meta['vnc'] = {k: info[k] for k in ('host', 'service', 'auth')}
            print('VNC 127.0.0.1:5900 | ttyAMA0 | recording uart', flush=True)
        print(json.dumps(meta), flush=True)
        start = time.monotonic()
        q.end = start + timeout + 30
        q.command('cont')
        high = None
        failures = []
        while True:
            sample = time.monotonic() + 5
            while time.monotonic() < sample and q.proc.poll() is None:
                display()
                time.sleep(min(0.25, max(0, sample - time.monotonic())))
            display()
            elapsed = time.monotonic() - start
            status = q.command('query-status')
            stats = statistics(q, threads)
            vm_row, = q.command('query-stats', target='vm', providers=[{'provider': 'kvm'}])
            vm = {s['name']: s['value'] for s in vm_row['stats']}
            io = disk_io(q)
            uart = console((case / 'uart').read_bytes())
            serial = console((case / 'ttyS0').read_bytes())
            text = uart + b'\n' + serial
            table = re.search(rb'SMBIOS(?:3| 3.0)=(0x[0-9a-fA-F]+)', uart)
            if table and not high:
                addr = int(table[1], 16)
                if 1 << 32 <= addr < 5 << 30 and read_memory(q, case, 'smbios', addr, 5) == b'_SM3_':
                    high = hex(addr)
            # A failed device job does not necessarily stop systemd. Record
            # it once and let both boots run until shutdown or the deadline.
            for problem in (b'Timed out waiting for device', b'Dependency failed for ', b'[FAILED]',
                            b'You are in emergency mode'):
                if problem in text and problem.decode() not in failures:
                    failures.append(problem.decode())
                    print(f'{elapsed:.1f}s guest reported {problem!r}, continuing observation', flush=True)
            times = [task_time(t) for t in tids]
            result = dict(meta, failures=failures, wall_s=elapsed, status=status, vm=vm, vcpu=stats, io=io, events=q.events,
                          high_smbios=high, vcpu_s=[(a[0]-b[0])/1e9 for a, b in zip(times, before)],
                          runqueue_s=[(a[1]-b[1])/1e9 for a, b in zip(times, before)])
            host = host_sample(q.proc.pid, cpus)
            result['host'] = host
            # An observer may open this file while the VM is running.
            current = case / 'result.json.tmp'
            current.write_text(json.dumps(result, indent=2) + '\n')
            current.replace(case / 'result.json')
            with (case / 'timeline.jsonl').open('a') as timeline:
                timeline.write(json.dumps(dict(wall_s=round(elapsed, 2), uart_bytes=len(uart), vm=vm, io=io,
                                               host=host, vcpu_s=result['vcpu_s'], runqueue_s=result['runqueue_s'],
                                               total={k: sum(row[k] for row in stats) for k in stats[0]})) + '\n')
            causes = ''
            if 'el1_notifier_stale' in vm:
                causes = (f"revoke={vm['el1_notifier_stale']} retry={vm['el1_pin_retries']} "
                          f"pin_reset={vm['el1_pin_stale']} ")
            print(f"\n{elapsed:.1f}s {status['status']} read={io['rd_bytes']} write={io['wr_bytes']} {causes}"
                  f"pins={vm['el1_pinned_pages']} ghost={vm['el1_ghost_pages']} pt={vm['el1_pt_pages']} "
                  f"svc={sum(r['svc_exceptions'] for r in stats)} serial={len(uart)}/{len(serial)} "
                  f"entries={[r['el1_entries'] for r in stats]}", flush=True)
            for problem in (b'SH-UBUNTU-FAILED', b'Kernel panic', b'Oops:', b'BUG: '):
                require(problem not in text, f'Ubuntu reported {problem!r}')
            if not status['running']:
                require(status['status'] == 'shutdown', f'QEMU stopped early: {status}')
                break
            require(elapsed < timeout, 'Ubuntu boot timeout')
        guest_shutdown(q)
        verify_boots(uart, q.events, len(cpus))
        require(all(s['el1_mmu_enables'] and s['irq_injections'] and not s['emulation_failures'] for s in stats),
                'inactive core or emulation error')
        require(high and io['rd_bytes'] and io['wr_bytes'], 'missing high memory or disk activity')
        require(not failures, f'Ubuntu boot errors: {failures}')
        for phase in uart.split(b'UEFI firmware')[1:]:
            for mount in (b'/', b'/boot', b'/boot/efi'):
                require(re.search(rb'SH-MOUNT ' + mount + rb' /dev/\S+ \S+', phase), f'missing mount: {mount!r}')
    require(not log.stat().st_size, 'review QEMU stderr')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--out', type=Path, required=True)
    parser.add_argument('--cpus', nargs='+', type=int, default=[7, 6, 5, 4])
    parser.add_argument('--timeout', type=int, default=2400)
    parser.add_argument('--vnc', action='store_true',
                        help='show ttyAMA0 on local VNC 127.0.0.1:5900 (no password, accepts input)')
    args = parser.parse_args()
    require(1 <= len(args.cpus) <= 8 and len(set(args.cpus)) == len(args.cpus) and
            set(args.cpus) <= os.sched_getaffinity(0), 'invalid CPU list')
    qemu = shutil.which('qemu-system-aarch64')
    require(qemu and args.timeout > 0, 'invalid QEMU path or timeout')
    build = module_id(ROOT / 'el1kvm.ko')
    files = (*firmware(qemu), IMAGE.resolve(strict=True))
    hashes = [digest(f) for f in files]
    require(hashes[2] == SHA256, 'unexpected Ubuntu image')
    case = args.out.resolve()
    case.mkdir(mode=0o700)
    try:
        boot(case, qemu, args.cpus, build, files, args.timeout, args.vnc)
    finally:
        (case / 'vars.fd').unlink(missing_ok=True)
        require(hashes == [digest(f) for f in files], 'original image changed')
        print('Original firmware and Ubuntu qcow2 hashes unchanged', flush=True)
    print('PASS Ubuntu ARM64 boot, SMP, high memory, disk, network, reboot and poweroff')


if __name__ == '__main__':
    main()
