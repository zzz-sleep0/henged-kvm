#!/usr/bin/env python3
"""Interactive Debian 13 on the phone's EL1 backend."""
import base64
import ctypes
import fcntl
import getpass
import hashlib
import os
from pathlib import Path
import secrets
import selectors
import shutil
import struct
import subprocess
import sys
import tempfile
import time
import zlib

sys.dont_write_bytecode = True
BASE = Path(__file__).resolve().parent
sys.path.insert(0, str(BASE / 'tests'))
from check_distro import TRIXIE, MACHINE, digest, firmware, module_id, require


# Read-only files from the pinned LXC Images build only. Never inspect or edit
# sectors in the player's disk, which may have been repartitioned or upgraded.
GRUB_SHA256 = '17d0c5c79f3f941eabee2d577171021b5ec37dc44b68e3a0a8dd148e43d1146f'
ROOT_UUID = '0d64415a-e764-47f3-946b-a53ff61cf92d'
MAC = '52:54:00:53:48:01'


def debian_grub(source):
    """Extract EFI/BOOT/grubaa64.efi from the verified, compressed qcow2."""
    require(digest(source) == TRIXIE, '原盘 SHA-256 不符')
    # This exact ESP extent is in the first L2 table, with 64 KiB clusters.
    start, length, cluster = 0x390e00, 0x2b95c0, 65536
    with source.open('rb') as image:
        def u64(offset):
            image.seek(offset)
            return struct.unpack('>Q', image.read(8))[0]

        l2 = u64(u64(40)) & 0x00fffffffffffe00
        data = bytearray()
        for index in range(start // cluster, (start + length + cluster - 1) // cluster):
            entry = u64(l2 + index * 8)
            if entry & (1 << 62):
                offset = entry & ((1 << 54) - 1)
                image.seek(offset)
                block = zlib.decompressobj(-12).decompress(image.read(cluster), cluster)
            else:
                image.seek(entry & 0x00fffffffffffe00)
                block = image.read(cluster)
            require(len(block) == cluster, 'GRUB 数据不完整')
            data.extend(block)
    app = data[start % cluster: start % cluster + length]
    require(hashlib.sha256(app).hexdigest() == GRUB_SHA256, 'GRUB SHA-256 不符')
    return app


def boot_volume(staging, source):
    """Use Debian's GRUB with a temporary config, leaving both disks intact."""
    esp = staging / 'esp'
    boot, debian = esp / 'EFI/BOOT', esp / 'EFI/debian'
    boot.mkdir(parents=True)
    debian.mkdir()
    (boot / 'BOOTAA64.EFI').write_bytes(debian_grub(source))
    # Debian updates both symlinks with kernel packages. Fall back to the
    # disk's GRUB configuration if loading a kernel or initramfs fails.
    (debian / 'grub.cfg').write_text(f'''search --no-floppy --fs-uuid --set=root {ROOT_UUID}
echo 'Loading Debian GNU/Linux /vmlinuz ...'
if linux /vmlinuz root=UUID={ROOT_UUID} ro console=tty1 console=ttyAMA0,115200 earlycon=pl011,0x09000000 systemd.show_status=yes udev.children_max=2; then
    echo 'Loading initial ramdisk /initrd.img ...'
    if initrd /initrd.img; then
        boot
    fi
fi
set prefix=($root)/boot/grub
configfile $prefix/grub.cfg
''')
    return esp


def password_hash(password):
    crypt = ctypes.CDLL('libcrypt.so').crypt
    crypt.argtypes = [ctypes.c_char_p, ctypes.c_char_p]
    crypt.restype = ctypes.c_char_p
    salt = b'$6$' + secrets.token_hex(8).encode() + b'$'
    result = crypt(password.encode(), salt)
    require(result and result.startswith(salt), 'libcrypt lacks SHA512-crypt')
    return result


def credentials(directory, values):
    args = []
    for key, val in values.items():
        file = directory / key
        file.write_bytes(b'io.systemd.credential.binary:' + key.encode() + b'=' + base64.b64encode(val))
        args += ['-smbios', f'type=11,path={file}']
    return args


def first_boot(directory, password):
    return credentials(directory, {
        'sysusers.extra': b'u player 1000 "Debian Player" /home/player /bin/bash\nm player sudo\n',
        'tmpfiles.extra': b'd /home/player 0700 player player -\n',
        'systemd.unit-dropin.systemd-sysusers.service': b'[Service]\nImportCredential=passwd.hashed-password.player\n',
        'passwd.hashed-password.player': password_hash(password),
    })


def command(qemu, code, disk, nvram, staging, source):
    esp = boot_volume(staging, source)
    # The image configures enp5s0, but this machine's NIC is on the root bus.
    network = f'[Match]\nMACAddress={MAC}\n\n[Network]\nDHCP=ipv4\n'
    # On a single vCPU, give disk and serial discovery priority over network
    # startup. These runtime drop-ins keep all services and timeouts intact.
    config = {
        'network.network.10-henge': network.encode(),
        'systemd.unit-dropin.systemd-udevd.service': b'[Service]\nNice=-5\n',
        'systemd.unit-dropin.systemd-udev-trigger.service': (
            b'[Service]\nExecStart=\nExecStart=-udevadm trigger --type=all --action=add '
            b'--prioritized-subsystem=block,tty,module,tpmrm,net,input\n'),
    }
    # Every virtio device is on PCI. Avoid coldplugging 32 unused MMIO
    # transports while waiting for the EFI partition on a single vCPU.
    return [qemu, '-no-user-config', '-nodefaults', '-display', 'none',
            '-machine', MACHINE + ',acpi=off,virtio-mmio-transports=0', '-accel', 'kvm,kernel-irqchip=off',
            '-cpu', 'host', '-smp', '1', '-m', '1024M', '-no-reboot',
            '-chardev', 'stdio,id=console,mux=on,signal=off',
            '-object', 'monitor-hmp,id=mon0,chardev=console,readline=on',
            '-serial', 'chardev:console',
            '-device', 'virtio-scsi-pci,id=scsi0', '-device', 'virtio-rng-pci',
            '-drive', f'if=pflash,unit=0,format=raw,readonly=on,file={code}',
            '-drive', f'if=pflash,unit=1,format=raw,file={nvram}',
            '-drive', f'if=none,id=vd,format=qcow2,file={disk}',
            '-device', 'scsi-hd,drive=vd,bus=scsi0.0,bootindex=2',
            '-netdev', 'user,id=net0,ipv6=off',
            '-device', f'virtio-net-pci,netdev=net0,mac={MAC},romfile=',
            '-drive', f'if=none,id=loader,format=raw,readonly=on,file=fat:ro:{esp}',
            '-device', 'virtio-blk-pci,drive=loader,bootindex=1',
            *credentials(staging, config)]


def run_console(args, logs):
    """QEMU owns the terminal input. Copy output only, up to the login prompt."""
    prompt = b' login: '
    tail = b''
    with (logs / 'boot.log').open('xb', buffering=0) as boot, \
            (logs / 'qemu.log').open('xb', buffering=0) as errors, \
            selectors.DefaultSelector() as poll, \
            subprocess.Popen(args, stdout=subprocess.PIPE, stderr=subprocess.PIPE) as proc:
        poll.register(proc.stdout, selectors.EVENT_READ, sys.stdout.buffer)
        poll.register(proc.stderr, selectors.EVENT_READ, sys.stderr.buffer)
        while poll.get_map():
            for key, _ in poll.select():
                chunk = os.read(key.fd, 16384)
                if not chunk:
                    poll.unregister(key.fileobj)
                    continue
                key.data.write(chunk)
                key.data.flush()
                if key.fileobj is proc.stderr:
                    errors.write(chunk)
                elif tail is not None:
                    data = tail + chunk
                    end = data.find(prompt)
                    if end < 0:
                        boot.write(chunk)
                        tail = data[-(len(prompt) - 1):]
                    else:
                        boot.write(chunk[:end + len(prompt) - len(tail)])
                        tail = None
        return proc.wait()


def new_password():
    while True:
        value = getpass.getpass('设置 Debian 用户 player 的密码（输入不回显）: ')
        if len(value) < 8 or not value.isascii() or not value.isprintable():
            print('请用至少 8 个可打印的英文字符、数字或符号，方便在串口输入。')
            continue
        if getpass.getpass('再次输入密码: ') == value:
            return value
        print('两次输入不一致。')


def main(vm=BASE.parent / 'artifacts/debian-player'):
    os.umask(0o077)
    os.environ.pop('LD_PRELOAD', None)
    require(sys.stdin.isatty() and sys.stdout.isatty(), '请直接在 Termux 终端运行。')
    require(Path('/dev/kvm').is_char_device(), '没有找到 /dev/kvm')
    print('Sparse-Henge', module_id(BASE / 'el1kvm.ko'))
    qemu = shutil.which('qemu-system-aarch64')
    require(qemu, '找不到 qemu-system-aarch64')
    code, variables = firmware(qemu)
    images = BASE.parent / 'artifacts' / 'images'
    source = images / 'debian-trixie-arm64-default-20261225.qcow2'
    disk, nvram = vm / 'disk.qcow2', vm / 'vars.fd'
    vm.mkdir(mode=0o700, exist_ok=True)
    with (vm / 'run.lock').open('a') as lock, tempfile.TemporaryDirectory(dir=vm) as tmp:
        try:
            fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
        except BlockingIOError:
            sys.exit('这个 Debian 实例正在运行。')
        staging = Path(tmp)
        args = command(qemu, code, disk, nvram, staging, source)
        if not disk.exists():
            require(not nvram.exists(), '已有 NVRAM 但磁盘缺失，请检查 ' + str(vm))
            args += first_boot(staging, new_password())
            print('正在创建独立的 Debian 磁盘和 UEFI 变量副本。')
            shutil.copyfile(source, staging / disk.name)
            shutil.copyfile(variables, staging / nvram.name)
            (staging / nvram.name).rename(nvram)
            (staging / disk.name).rename(disk)
        require(nvram.is_file(), '缺少本实例的 UEFI 变量文件')
        root = vm / 'logs'
        root.mkdir(mode=0o700, exist_ok=True)
        logs = Path(tempfile.mkdtemp(dir=root, prefix=time.strftime('%Y%m%d-%H%M%S-')))
        print('磁盘', disk)
        print('本次启动日志', logs / 'boot.log', '（记录到首次登录提示）')
        print('QEMU 错误日志', logs / 'qemu.log')
        print('网络使用 virtio 和 IPv4 NAT，未开启入站端口转发。')
        print('Debian 登录名为 player。首次启动约 5 分钟。')
        print('在 Debian 内执行 sudo poweroff 关机。请勿直接关闭 Termux。', flush=True)
        os.sched_setaffinity(0, {7})
        sys.exit(run_console(args, logs))


if __name__ == '__main__':
    main()
